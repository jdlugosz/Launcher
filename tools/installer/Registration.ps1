# Launcher (support tools) - tools/installer/Registration.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.
#
# Updates both Programs and Features and the Updater suite registration.
# Restores their previous values if a file transaction fails. Current-user
# operations use the initiating account. Machine-wide changes use the elevated
# file worker.

#requires -Version 5.1

function Initialize-LauncherTomlFileType {
    $mergedExtension = 'Registry::HKEY_CLASSES_ROOT\.toml'
    $userChoice = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.toml\UserChoice'
    if ((Test-Path -LiteralPath $mergedExtension) -or (Test-Path -LiteralPath $userChoice)) { return }

    if (!('LauncherSetup.FileTypeNotifications' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

namespace LauncherSetup {
    public static class FileTypeNotifications {
        [DllImport("shell32.dll")]
        public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
    }
}
'@
    }

    $extension = 'HKCU:\Software\Classes\.toml'
    try {
        # Create without -Force so a concurrent registration is preserved.
        New-Item -Path $extension -ErrorAction Stop | Out-Null
    } catch [IO.IOException] {
        if (Test-Path -LiteralPath $mergedExtension) { return }
        throw
    }
    New-ItemProperty -LiteralPath $extension -Name 'PerceivedType' -PropertyType String -Value 'text' | Out-Null
    $icon = Join-Path ([Environment]::GetFolderPath('Windows')) 'System32\imageres.dll,-69'
    New-Item -Path "$extension\DefaultIcon" -Value $icon | Out-Null
    [LauncherSetup.FileTypeNotifications]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
}

function Set-LauncherInstallUpdateTrack {
    param(
        [Parameter(Mandatory)][ValidateSet('Prerelease', 'Beta', 'Special', 'Release')][string]$DistributionKind,
        [Microsoft.Win32.RegistryKey]$CurrentUser
    )
    if ($DistributionKind -eq 'Release') { return }
    $target = if ($DistributionKind -eq 'Beta') { 'beta' } else { 'development' }
    $updaterPath = 'Software\D' + [char]0x0142 + 'ugosz\Updater'
    $publisherPath = $updaterPath + '\Publishers\dlugosz'
    $suitePath = $publisherPath + '\launcher'
    # The wizard calls this in the initiating account after deployment, including
    # when the separate program-file worker ran under another administrator.
    $ownsRoot = $null -eq $CurrentUser
    if ($ownsRoot) {
        $CurrentUser = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
            [Microsoft.Win32.RegistryHive]::CurrentUser, [Microsoft.Win32.RegistryView]::Registry64)
    }
    $suite = $null
    $updater = $null
    $publisher = $null
    try {
        $literal = [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames
        $suite = $CurrentUser.OpenSubKey($suitePath)
        $track = $null
        if ($suite) { $track = $suite.GetValue('Track', $null, $literal) }
        if ($null -eq $track -and (!$suite -or $suite.GetValue('PublisherStateMigrated') -ne 1)) {
            $legacySuite = $CurrentUser.OpenSubKey($updaterPath + '\launcher')
            if ($legacySuite) {
                try { $track = $legacySuite.GetValue('Track', $null, $literal) }
                finally { $legacySuite.Dispose() }
            }
        }
        if ($null -eq $track) {
            $publisher = $CurrentUser.OpenSubKey($publisherPath)
            if ($publisher) { $track = $publisher.GetValue('Track', $null, $literal) }
        }
        if ($null -eq $track -and (!$publisher -or $publisher.GetValue('PublisherStateMigrated') -ne 1)) {
            $updater = $CurrentUser.OpenSubKey($updaterPath)
            if ($updater) { $track = $updater.GetValue('Track', $null, $literal) }
        }
        # Unset defaults to Release. All other labels are peers of Development.
        $followsRelease = $null -eq $track -or ($track -is [string] -and $track -ceq 'release')
        $followsBeta = $track -is [string] -and $track -ceq 'beta'
        if (!$followsRelease -and !($target -ceq 'development' -and $followsBeta)) { return }

        $writable = $CurrentUser.CreateSubKey($suitePath)
        try { $writable.SetValue('Track', $target, [Microsoft.Win32.RegistryValueKind]::String) }
        finally { $writable.Dispose() }
        return $target
    } finally {
        if ($updater) { $updater.Dispose() }
        if ($publisher) { $publisher.Dispose() }
        if ($suite) { $suite.Dispose() }
        if ($ownsRoot) { $CurrentUser.Dispose() }
    }
}

function Get-LauncherRegistrationContext {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    try {
        [pscustomobject]@{
            UserSid = $identity.User.Value
            IsElevated = [Security.Principal.WindowsPrincipal]::new($identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
        }
    } finally { $identity.Dispose() }
}

function Assert-LauncherRegistrationContext {
    param([ValidateSet('AllUsers', 'CurrentUser')][string]$Scope, [string]$UserSid,
        $Context = (Get-LauncherRegistrationContext), [switch]$ReadOnly)
    if ($Scope -eq 'CurrentUser' -and (!$UserSid -or $UserSid -cne $Context.UserSid)) {
        throw 'Personal installation registration must run in the original user account; another administrator account cannot use its own HKCU.'
    }
    if ($Scope -eq 'AllUsers' -and !$ReadOnly -and !$Context.IsElevated) {
        $failure = [UnauthorizedAccessException]::new('Administrator approval is required to register or remove an all-users installation in Windows Programs and Features.')
        $failure.Data['LauncherPermissionDenied'] = $true
        throw $failure
    }
}

function Get-LauncherUninstallCommand([string]$Directory, [string]$Scope) {
    $setup = Join-Path $Directory 'Launcher Setup.exe'
    $entry = Get-Item -LiteralPath $setup -Force -ErrorAction SilentlyContinue
    if ($entry -and !$entry.PSIsContainer -and !($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        return '"{0}" --uninstall {1}' -f $setup, $Scope
    }
    $powershell = Join-Path ([Environment]::GetFolderPath('Windows')) 'System32\WindowsPowerShell\v1.0\powershell.exe'
    return '"{0}" -NoLogo -NoProfile -STA -ExecutionPolicy Bypass -File "{1}" -Action Uninstall -InstallDirectory "{2}" -Scope {3} -Interactive' -f
        $powershell, (Join-Path $Directory 'Maintenance.ps1'), $Directory, $Scope
}

function Get-LauncherRegistrationPlan {
    param([Parameter(Mandatory)][string]$Directory,
        [Parameter(Mandatory)][ValidateSet('AllUsers', 'CurrentUser')][string]$Scope,
        [string]$UserSid, [string]$Version = '', [int]$EstimatedSize = 0,
        [string]$PackageVersion = '', [string]$Build = '')
    $install = [IO.Path]::GetFullPath($Directory).TrimEnd('\', '/')
    if ($install -ieq [IO.Path]::GetPathRoot($install).TrimEnd('\', '/') -or $install.Contains('"') -or
        $install.Contains([string][char]0) -or $install.Contains("`r") -or $install.Contains("`n")) {
        throw 'Programs and Features requires an exact dedicated installation directory.'
    }
    if ($Scope -eq 'CurrentUser') { $null = [Security.Principal.SecurityIdentifier]::new($UserSid) }
    if ($Version) { $null = [version]::Parse($Version) }
    $publisher = 'D' + [char]0x0142 + 'ugosz'
    $values = [ordered]@{
        DisplayName = $publisher + ' Launcher'; DisplayVersion = $Version; Publisher = 'John ' + $publisher
        InstallLocation = $install; DisplayIcon = '"' + (Join-Path $install 'Launcher.exe') + '",0'
        UninstallString = Get-LauncherUninstallCommand $install $Scope
        NoModify = 1; NoRepair = 1; EstimatedSize = [Math]::Max(0, $EstimatedSize)
        InstallDate = [DateTime]::Now.ToString('yyyyMMdd')
        LauncherRegistrationSchema = 1; LauncherInstallScope = $Scope
        LauncherRegistrationIdentity = $Scope + '|' + $(if ($Scope -eq 'CurrentUser') { $UserSid } else { '' }) + '|' + $install
    }
    if ($Scope -eq 'CurrentUser') { $values.LauncherUserSid = $UserSid }
    [pscustomobject]@{
        Directory = $install; Scope = $Scope; UserSid = $UserSid
        SubKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\Dlugosz.Launcher'
        Values = $values; PackageVersion = $PackageVersion; Build = $Build
    }
}

function Get-LauncherFullPackageVersion([string]$Version) {
    $number = [version]$Version
    return [version]::new($number.Major, $number.Minor, [Math]::Max(0, $number.Build), [Math]::Max(0, $number.Revision)).ToString()
}

function Get-LauncherSuiteRegistrationPlan($Plan) {
    $executable = Join-Path $Plan.Directory 'Launcher.exe'
    $values = [ordered]@{
        LauncherRegistrationIdentity = $Plan.Values.LauncherRegistrationIdentity
        Package = 'launcher'; ExecutablePath = $executable
    }
    $number = if ($Plan.PackageVersion) { $Plan.PackageVersion } else { $Plan.Values.DisplayVersion }
    if ($number) {
        $values.Version = Get-LauncherFullPackageVersion $number
        $values.Build = if ($Plan.Build) { $Plan.Build } else { 'launcher-local-' + $values.Version.Replace('.', '-') }
        if ($values.Build -cnotmatch '\A[a-z0-9][a-z0-9_-]{0,63}\z') { throw 'Invalid Launcher catalog build identifier.' }
    }
    [pscustomobject]@{
        Scope = $Plan.Scope; UserSid = $Plan.UserSid
        SubKey = 'Software\D' + [char]0x0142 + 'ugosz\Updater\Publishers\dlugosz\Suites\launcher'
        Values = $values
    }
}

function Assert-LauncherRegistrationOwned {
    param($Plan, $Snapshot)
    if (!$Snapshot.Exists) { return }
    $values = $Snapshot.Values
    if (!$values.Contains('LauncherRegistrationIdentity') -or
        [string]$values['LauncherRegistrationIdentity'].Value -ine $Plan.Values.LauncherRegistrationIdentity) {
        throw 'The Programs and Features entry belongs to another or unrecognized installation; it was left unchanged.'
    }
}

function Assert-LauncherQuickRollbackRegistration {
    param($Plan, $Snapshot, [string]$Version)
    Assert-LauncherRegistrationOwned $Plan $Snapshot
    if (!$Snapshot.Exists) { throw 'The registered Launcher installation no longer exists.' }
    $required = @('DisplayName', 'InstallLocation', 'LauncherRegistrationSchema', 'LauncherInstallScope')
    if ($Plan.Scope -ceq 'CurrentUser') { $required += 'LauncherUserSid' }
    foreach ($name in $required) {
        if (!$Snapshot.Values.Contains($name) -or $Snapshot.Values[$name].Value -ine $Plan.Values[$name]) {
            throw 'The installed Launcher registration no longer matches this scope and directory.'
        }
    }
    if (!$Snapshot.Values.Contains('DisplayVersion') -or [string]$Snapshot.Values['DisplayVersion'].Value -cne $Version) {
        throw 'The registered Launcher version changed before rollback could be verified.'
    }
}

function Invoke-LauncherRegistrationStore {
    param([ValidateSet('Read', 'AssertWritable', 'Write', 'Restore', 'Remove')][string]$Operation, $Plan, $Snapshot,
        [Microsoft.Win32.RegistryKey]$RegistryRoot)
    Assert-LauncherRegistrationContext -Scope $Plan.Scope -UserSid $Plan.UserSid -ReadOnly:($Operation -eq 'Read')
    $hive = if ($Plan.Scope -eq 'AllUsers') { [Microsoft.Win32.RegistryHive]::LocalMachine } else { [Microsoft.Win32.RegistryHive]::CurrentUser }
    $ownsRoot = $null -eq $RegistryRoot
    if ($ownsRoot) { $RegistryRoot = [Microsoft.Win32.RegistryKey]::OpenBaseKey($hive, [Microsoft.Win32.RegistryView]::Registry64) }
    try {
        $suite = Get-LauncherSuiteRegistrationPlan $Plan
        if ($Operation -eq 'Read') {
            $before = Invoke-LauncherRegistrationKey 'Read' $Plan $RegistryRoot
            $before | Add-Member -NotePropertyName Suite -NotePropertyValue (Invoke-LauncherRegistrationKey 'Read' $suite $RegistryRoot)
            return $before
        }
        if ($Operation -eq 'Write') {
            $metadata = [Diagnostics.FileVersionInfo]::GetVersionInfo($suite.Values.ExecutablePath)
            $suite.Values.ExecutableFileVersion = (Get-LauncherExactVersion $metadata -RequireFixed).ToString()
        }
        $suiteBefore = if ($Snapshot) { $Snapshot.Suite }
        try { Invoke-LauncherRegistrationKey $Operation $suite $RegistryRoot $suiteBefore }
        finally {
            # Attempt both restores even if one key is inaccessible.
            if ($Operation -eq 'Restore') { Invoke-LauncherRegistrationKey $Operation $Plan $RegistryRoot $Snapshot }
        }
        if ($Operation -ne 'Restore') { Invoke-LauncherRegistrationKey $Operation $Plan $RegistryRoot }
    } finally {
        if ($ownsRoot) { $RegistryRoot.Dispose() }
    }
}

function Invoke-LauncherRegistrationKey {
    param([string]$Operation, $Plan, [Microsoft.Win32.RegistryKey]$Base, $Snapshot)
    $key = $null
    try {
        $key = $base.OpenSubKey($Plan.SubKey, $Operation -ne 'Read')
        $before = [pscustomobject]@{ Exists = $null -ne $key; Values = [ordered]@{} }
        if ($key) {
            if ($key.SubKeyCount -ne 0) { throw 'The Launcher registration contains unexpected subkeys; it was left unchanged.' }
            foreach ($name in $key.GetValueNames()) {
                $before.Values[$name] = [pscustomobject]@{
                    Value = $key.GetValue($name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                    Kind = $key.GetValueKind($name)
                }
            }
        }
        if (!($Operation -eq 'Restore' -and !$Snapshot.Exists -and $before.Values.Count -eq 0)) {
            Assert-LauncherRegistrationOwned $Plan $before
        }
        if ($Operation -eq 'Read') { return $before }
        if ($Operation -eq 'AssertWritable') {
            if (!$key) {
                $parentPath = $Plan.SubKey.Substring(0, $Plan.SubKey.LastIndexOf('\'))
                $parent = $null
                while ($parentPath -and !$parent) {
                    $parent = $base.OpenSubKey($parentPath, $true)
                    $parentPath = if ($parentPath.Contains('\')) { $parentPath.Substring(0, $parentPath.LastIndexOf('\')) } else { '' }
                }
                if (!$parent) { throw 'The Launcher registration parent key is unavailable.' }
                $parent.Dispose()
            }
            return
        }
        if ($key) { $key.Dispose(); $key = $null }
        if ($Operation -eq 'Remove' -or ($Operation -eq 'Restore' -and !$Snapshot.Exists)) {
            $base.DeleteSubKey($Plan.SubKey, $false)
            return
        }
        if ($Operation -eq 'Restore') { $base.DeleteSubKey($Plan.SubKey, $false) }
        $key = $base.CreateSubKey($Plan.SubKey, $true)
        if ($Operation -eq 'Restore') {
            foreach ($name in $Snapshot.Values.Keys) { $key.SetValue($name, $Snapshot.Values[$name].Value, $Snapshot.Values[$name].Kind) }
        } else {
            # Establish ownership in one value before writing the remaining
            # metadata, so a partial update can safely restore its snapshot.
            $key.SetValue('LauncherRegistrationIdentity', $Plan.Values.LauncherRegistrationIdentity, [Microsoft.Win32.RegistryValueKind]::String)
            foreach ($name in $Plan.Values.Keys) {
                $kind = if ($Plan.Values[$name] -is [int]) { [Microsoft.Win32.RegistryValueKind]::DWord } else { [Microsoft.Win32.RegistryValueKind]::String }
                $key.SetValue($name, $Plan.Values[$name], $kind)
            }
        }
        $key.Flush()
    } finally {
        if ($key) { $key.Dispose() }
    }
}

function New-LauncherRegistrationTransaction {
    param([Parameter(Mandatory)]$Plan, $Context = (Get-LauncherRegistrationContext),
        [scriptblock]$Store = { param($Operation, $Registration, $Snapshot) Invoke-LauncherRegistrationStore $Operation $Registration $Snapshot })
    Assert-LauncherRegistrationContext -Scope $Plan.Scope -UserSid $Plan.UserSid -Context $Context
    try {
        & $Store 'AssertWritable' $Plan $null | Out-Null
        $snapshot = & $Store 'Read' $Plan $null
    } catch {
        for ($cause = $_.Exception; $cause; $cause = $cause.InnerException) {
            if ($cause -is [UnauthorizedAccessException]) { $_.Exception.Data['LauncherPermissionDenied'] = $true }
        }
        throw
    }
    Assert-LauncherRegistrationOwned $Plan $snapshot
    [pscustomobject]@{ Plan = $Plan; Snapshot = $snapshot; Store = $Store; Applied = $false }
}

function Set-LauncherRegistrationTransaction {
    param([Parameter(Mandatory)]$Transaction)
    # Activation may have installed Setup or restored a package that predates it.
    $plan = $Transaction.Plan
    $plan.Values.UninstallString = Get-LauncherUninstallCommand $plan.Directory $plan.Scope
    $Transaction.Applied = $true
    & $Transaction.Store 'Write' $Transaction.Plan $null | Out-Null
}

function Restore-LauncherRegistrationTransaction {
    param($Transaction)
    if ($Transaction -and $Transaction.Applied) {
        & $Transaction.Store 'Restore' $Transaction.Plan $Transaction.Snapshot | Out-Null
        $Transaction.Applied = $false
    }
}

function Remove-LauncherRegistrationTransaction {
    param([Parameter(Mandatory)]$Transaction)
    $Transaction.Applied = $true
    & $Transaction.Store 'Remove' $Transaction.Plan $null | Out-Null
}
