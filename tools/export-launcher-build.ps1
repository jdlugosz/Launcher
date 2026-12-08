# Launcher (development tools) - tools/export-launcher-build.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $SourcePath,
    [Parameter(Mandatory)][string] $DestinationDirectory
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'installed-launcher.ps1')
. (Join-Path $PSScriptRoot 'file-version-state.ps1')
$source = [IO.Path]::GetFullPath($SourcePath)
$entry = Get-LauncherEntry $source
if (!$entry -or $entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw "A regular build artifact is required: $source"
}
$destination = [IO.Path]::GetFullPath($DestinationDirectory).TrimEnd('\', '/')
Assert-LauncherDirectory $destination

$candidate = $null
$archiveHash = ''
$numbered = $null
if ($entry.Extension -ieq '.zip') {
    $stage = Join-Path $entry.DirectoryName $entry.BaseName
    $candidate = Get-LauncherCheckedPackage $stage
    if (!$candidate) { throw 'Use a ZIP checked by the distribution target before exporting it.' }
    $version = [version]$candidate.Version
    $context = $candidate
    $executableHash = $candidate.ExecutableSha256
    $archiveHash = $candidate.Sha256
} else {
    $component = Get-LauncherNumberedComponent $entry.Name
    if (!$component) { throw 'Select a built Launcher suite executable or a checked Launcher package ZIP.' }
    Assert-LauncherNormalBuild $source
    $version = Get-LauncherExactVersion ([Diagnostics.FileVersionInfo]::GetVersionInfo($source))
    $numbered = Get-LauncherNumberedBuild $source $component $version
    $context = if ($numbered) { $numbered } elseif ($component -ceq 'Main') { Get-LauncherHandoffContext $source $version }
    if (!$context) { throw 'Use the build context that produced this executable.' }
    $executableHash = if (!$numbered -and $context.Hash) { $context.Hash } else { (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash }
}

$build = [IO.Path]::GetFullPath($context.BuildDirectory).TrimEnd('\', '/')
$sourceTree = $build
for ($ancestor = $build; $ancestor; $ancestor = [IO.Path]::GetDirectoryName($ancestor)) {
    if ([IO.Path]::GetFileName($ancestor) -ieq 'build') { $sourceTree = $ancestor; break }
}
if (($destination + '\').StartsWith($sourceTree + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Use an outside destination for handoff. Build-tree copies keep the pending number.'
}
$output = Join-Path $destination $entry.Name
if ($numbered) { Publish-LauncherNumberedFile $context.StateDirectory $component $version $source $output $executableHash }
elseif ($candidate -and $candidate.Schema -eq 2) { Publish-LauncherNumberedPackage $candidate $output }
else { Publish-LauncherHandoff $context.StateDirectory $version $source $output $executableHash $archiveHash $candidate }
Write-Output $output
