# Launcher (testing) - tests/instance-pipe.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#requires -Version 5.1
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$Probe, [string]$ClientSource)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$ClientSource) { $ClientSource = Join-Path $PSScriptRoot '..\tools\installer\Processes.ps1' }
. $ClientSource
Initialize-LauncherLifecycleNative
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class InstanceProbeWindows {
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr word, IntPtr data);
}
'@
$script:checks = 0
function Check([bool]$Condition, [string]$Message) { $script:checks++; if (!$Condition) { throw $Message } }
function Reject([scriptblock]$Action, [string]$Reason) {
    $message = ''
    try { & $Action | Out-Null } catch { $message = $_.Exception.Message }
    Check ($message -like ('*' + $Reason + '*')) ('Expected rejection containing "' + $Reason + '"; got "' + $message + '".')
}
function Quote-Argument([string]$Value) {
    $quoted = [Text.StringBuilder]::new()
    [void]$quoted.Append('"')
    $slashes = 0
    foreach ($character in $Value.ToCharArray()) {
        if ($character -eq '\') { $slashes++; continue }
        if ($character -eq '"') { [void]$quoted.Append(('\' * ($slashes * 2 + 1))) }
        else { [void]$quoted.Append(('\' * $slashes)) }
        $slashes = 0
        [void]$quoted.Append($character)
    }
    [void]$quoted.Append(('\' * ($slashes * 2)))
    [void]$quoted.Append('"')
    $quoted.ToString()
}

$children = [Collections.Generic.List[object]]::new()
function Start-Probe([string]$Mode, [string]$Text = '') {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = [IO.Path]::GetFullPath($Probe)
    $start.Arguments = ((@($Mode, $Text) | ForEach-Object { Quote-Argument $_ }) -join ' ')
    $start.UseShellExecute = $false; $start.CreateNoWindow = $true; $start.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($start)
    $child = [pscustomobject]@{ Process = $process; Window = [IntPtr]::Zero }
    $children.Add($child)
    $ready = $process.StandardOutput.ReadLineAsync()
    if (!$ready.Wait(5000)) { throw 'The isolated reply probe did not publish its window.' }
    $value = 0L
    if (![long]::TryParse($ready.Result, [ref]$value) -or $value -eq 0) { throw 'The isolated reply probe returned no valid window.' }
    $child.Window = [IntPtr]::new($value)
    $child
}
function Stop-Probe($Child) {
    if (!$Child.Process.HasExited) {
        [void][InstanceProbeWindows]::PostMessage($Child.Window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
        if (!$Child.Process.WaitForExit(5000)) {
            # Only the exact child created by this fixture may be terminated.
            $Child.Process.Kill()
            [void]$Child.Process.WaitForExit(5000)
            throw 'The isolated reply probe did not close normally.'
        }
    }
}
try {
    $text = '--config "C:\profiles\' + [char]0x03b4 + [char]0x03bf + [char]0x03ba + [char]0x03b9 + [char]0x03bc + [char]0x03ae + '.toml" --log "D:\logs\first dock.log" tail\'
    $normal = Start-Probe 'reply' $text
    function Connect-Probe($Child, [int]$Timeout = 3000) {
        Open-LauncherInstancePipe $Child.Window $Child.Process.Id $Timeout
    }
    function Read-Arguments($Child) {
        $pipe = Connect-Probe $Child
        try { $pipe.ReadRestartArguments() } finally { $pipe.Dispose() }
    }

    $client = Connect-Probe $normal
    try {
        Check ($client.ReadRestartArguments() -ceq $text) 'Restart arguments must preserve Unicode, quotes and backslashes.'
        $profile = $client.ReadProfile()
        Check (!$profile.Recovered -and $profile.Path -ceq ('D:\' + [char]0x8CC7 + [char]0x6599 + '\profile.toml')) 'Unexpected profile.'
        Check ($client.ReadRestartArguments() -ceq $text) 'The same connection can serve another request.'
        Reject { Open-LauncherInstancePipe $normal.Window $PID 100 } 'different process than expected'
        $client.Reveal()
        $client.Close()
        Check (!$normal.Process.HasExited) 'Closing the conversation must leave the dock alive.'
        $client = Connect-Probe $normal
        $client.Shutdown()
        Check ($normal.Process.WaitForExit(3000) -and $normal.Process.ExitCode -eq 0) 'Expected orderly process exit.'
    } finally { $client.Dispose() }
    Check ((Read-Arguments (Start-Probe 'reply')) -ceq '') 'A default profile returns an empty argument string.'
    $wire = [string][char]0x8CC7 + [char]0x6599 + [char]::ConvertFromUtf32(0x1F600)
    Check ((Read-Arguments (Start-Probe 'wire')) -ceq $wire) 'Unexpected wire bytes.'
    $client = Connect-Probe (Start-Probe 'max')
    try {
        $unit = [string][char]0x754C
        Check ($client.ReadRestartArguments() -ceq ($unit * 32766)) 'Maximum length arguments failed.'
        $profile = $client.ReadProfile()
        Check ($profile.Recovered -and $profile.Path -ceq ($unit * 32767)) 'Maximum length path failed.'
        $client.Close()
    } finally { $client.Dispose() }
    $client = Connect-Probe (Start-Probe 'unsupported-close')
    Reject { $client.Close() } 'Unexpected Launcher reply'
    $client = Connect-Probe (Start-Probe 'bad-profile')
    try { Reject { $client.ReadProfile() } 'Invalid profile' } finally { $client.Dispose() }
    foreach ($mode in 'wrong-kind','surrogate','overlong','truncated','bom','utf16','nul','oversize','long','long-pair','disconnect') {
        $child = Start-Probe $mode
        $failed = $false
        try { Read-Arguments $child | Out-Null } catch { $failed = $true }
        Check $failed "Accepted invalid reply for $mode"
    }
    $silent = Start-Probe 'ignore'
    Reject { Connect-Probe $silent 150 } 'timed out'
    Reject { Connect-Probe $silent 0 } '1 through 30000'
    Reject { Connect-Probe $silent 30001 } '1 through 30000'
    # Before connection, Windows has no association between the posted invitation
    # and the pending pipe wait. After connection, losing the peer ends the read.
    $early = Start-Probe 'exit-before-connect'
    Reject { Connect-Probe $early 500 } 'timed out'
    Check ($early.Process.WaitForExit(3000) -and $early.Process.ExitCode -eq 0) 'The invited process did not exit.'
    $gone = Start-Probe 'exit-after-read'
    $client = Connect-Probe $gone
    $failure = ''
    try { $client.ReadRestartArguments() | Out-Null } catch { $failure = $_.Exception.Message } finally { $client.Dispose() }
    Check ($gone.Process.WaitForExit(3000) -and $gone.Process.ExitCode -eq 0) 'The connected process did not exit.'
    Check ($failure.Length -gt 0 -and $failure -notlike '*timed out*') 'Expected a disconnected pipe before the deadline.'
    $stalled = Start-Probe 'stall'
    $client = Connect-Probe $stalled 500
    try { Reject { $client.ReadRestartArguments() } 'timed out' } finally { $client.Dispose() }
    Check (!$stalled.Process.HasExited) 'Read cancellation must leave the peer alive.'
    Check ((Read-Arguments (Start-Probe 'reply' 'after-timeout')) -ceq 'after-timeout') 'A fresh request failed after cancellation.'
    Write-Output ("Instance pipe passed {0} checks using isolated native processes." -f $script:checks)
} finally {
    $cleanupFailure = $null
    foreach ($child in $children) {
        try { Stop-Probe $child }
        catch { if ($null -eq $cleanupFailure) { $cleanupFailure = $_ } }
        finally { $child.Process.Dispose() }
    }
    if ($null -ne $cleanupFailure) { throw $cleanupFailure }
}
