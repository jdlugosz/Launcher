# Launcher (development tools) - tools/accept-build.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [string] $InstallDirectory = (Join-Path $env:ProgramFiles ('D' + [char]0x0142 + 'ugosz\Launcher')),
    [string] $SourceDirectory,
    [string] $UserDataDirectory = (Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) ('D' + [char]0x0142 + 'ugosz\Launcher')),
    [string] $ConfigurationPath,
    [switch] $NoStart
)

# Run after focused Release checks, using the ordinary desktop user's context.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
. (Join-Path $PSScriptRoot 'installed-launcher.ps1')
. (Join-Path $PSScriptRoot 'installer\Lifecycle.ps1')
. (Join-Path $PSScriptRoot 'file-version-state.ps1')
if (!$SourceDirectory) { $SourceDirectory = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\windows-x64\Release' }
$install = [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$source = [IO.Path]::GetFullPath($SourceDirectory)
$data = [IO.Path]::GetFullPath($UserDataDirectory)
Assert-LauncherDirectory $install
$examples = Join-Path $install 'examples'
if (Get-LauncherEntry $examples) { Assert-LauncherDirectory $examples }
$sourceExe = Find-LauncherSourceExecutable $source
if (!(Test-Path -LiteralPath $sourceExe -PathType Leaf)) { throw "Missing development executable: $sourceExe" }
Assert-LauncherNormalBuild $sourceExe
$browserSource = Find-LauncherAcceptanceIconBrowser $source
$installedBrowser = Join-Path $install 'LauncherIconBrowser.exe'
if ($ConfigurationPath -and $ConfigurationPath.Contains('"')) { throw 'ConfigurationPath cannot contain a double quote.' }
foreach ($name in @('Launcher.default.toml', 'LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'examples\basic_colors.toml', 'examples\extra_colors.toml', 'examples\colors-light.toml', 'examples\colors-dark.toml')) {
    if (!(Test-Path -LiteralPath (Join-Path $source $name) -PathType Leaf)) { throw "Missing bundled file: $name" }
}
$active = Join-Path $install 'Launcher.exe'
$legacy = Join-Path $install 'Launcher-WIP.exe'
function Write-LauncherDevelopmentOverride([string]$Directory, [string]$Sha256) {
    $manifest = Get-LauncherEntry (Join-Path $Directory 'Launcher.install-manifest.json')
    if (!$manifest -or $manifest.PSIsContainer -or ($manifest.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        $manifest.Length -gt 1MB) { return }
    try { $saved = [IO.File]::ReadAllText($manifest.FullName) | ConvertFrom-Json -ErrorAction Stop }
    catch { return } # No readable Setup receipt to supersede.
    $update = Get-LauncherDiscoveryProperty $saved 'LastUpdate'
    if ((Get-LauncherDiscoveryProperty $update 'SchemaVersion') -ne 1) { return }
    $transaction = [Guid]::Empty
    $id = [string](Get-LauncherDiscoveryProperty $update 'TransactionId')
    if (![Guid]::TryParseExact($id, 'N', [ref]$transaction) -or $transaction -eq [Guid]::Empty) { return }
    $current = Get-LauncherDiscoveryProperty $update 'Current'
    $setupHash = [string](Get-LauncherDiscoveryProperty $current 'Sha256')
    if ($setupHash -notmatch '\A[0-9A-Fa-f]{64}\z' -or $setupHash -eq $Sha256) { return }

    # Marker-aware Updaters suppress automatic reminders only for this exact
    # executable and Setup transaction. This is separate from the user's Keep decision.
    $marker = Join-Path $Directory 'Launcher.development-override.txt'
    $entry = Get-LauncherEntry $marker
    if ($entry -and ($entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint))) {
        throw "Development override marker must be a regular file: $marker"
    }
    $stage = Join-Path $Directory ('.launcher-override-' + [Guid]::NewGuid().ToString('N'))
    try {
        $expected = "1|$($transaction.ToString('N'))|$Sha256"
        [IO.File]::WriteAllText($stage, $expected, [Text.Encoding]::ASCII)
        Move-LauncherSetupFile $stage $marker ($null -ne $entry)
        if ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($marker)) -cne $expected) {
            throw "Development override failed verification: $marker"
        }
        return $marker
    } finally {
        [IO.File]::Delete($stage)
    }
}
function Get-AcceptanceDiscovery {
    $found = Get-LauncherDiscovery -PackageDirectory $source -LocalDestination $install -MachineDestination $source
    if ($browserSource -and ($found.Processes | Where-Object {
        $_.Path -ieq $installedBrowser -or (!$_.Path -and $_.Name -ieq 'LauncherIconBrowser.exe')
    })) {
        throw "Close Launcher Icon Browser in '$install' before accepting a new build."
    }
    $found.Processes = @($found.Processes | Where-Object {
        $_.Path -in $affectedPaths -or (!$_.Path -and $_.Name -in $affectedNames)
    })
    if ($found.Processes | Where-Object { $_.Name -ieq 'Launcher-WIP.exe' }) {
        throw 'Close Launcher-WIP.exe in the selected installation before accepting a new build.'
    }
    return $found
}
$restartContext = @{
    PackageDirectory = $source; DestinationDirectory = $install
    UserSid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    SessionId = [Diagnostics.Process]::GetCurrentProcess().SessionId
}
$restartPlan = @()
$stoppedIds = [Collections.Generic.List[int]]::new()
$accepted = $false
$lock = Enter-LauncherInstallationLock $install
try {
    Assert-LauncherSetupActiveEntry $active
    $affectedPaths = @($active, $legacy, $sourceExe, (Join-Path $install 'LauncherSvgExtractor.exe'),
        (Join-Path $source 'LauncherSvgExtractor.exe'))
    $dropSource = Join-Path $source 'LauncherDrop.exe'
    if (Test-Path -LiteralPath $dropSource -PathType Leaf) {
        Assert-LauncherBundledDrop $dropSource
        $affectedPaths += @($dropSource, (Join-Path $install 'LauncherDrop.exe'))
    }
    if (Get-LauncherEntry $active) {
        $activeLabel = Get-LauncherExecutableVersionLabel $active
        $affectedPaths += Join-Path $install "Launcher-R$activeLabel.exe"
    }
    $affectedNames = @($affectedPaths | ForEach-Object { [IO.Path]::GetFileName($_) })
    # An ordinary build has revision zero. Installing it over a numbered build
    # of the same source version makes an older package look like an upgrade.
    if (Test-Path -LiteralPath $active -PathType Leaf) {
        $candidateVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($sourceExe)
        $activeVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($active)
        if ($candidateVersion.FilePrivatePart -eq 0 -and $activeVersion.FilePrivatePart -gt 0 -and
            $candidateVersion.FileMajorPart -eq $activeVersion.FileMajorPart -and
            $candidateVersion.FileMinorPart -eq $activeVersion.FileMinorPart -and
            $candidateVersion.FileBuildPart -eq $activeVersion.FileBuildPart) {
            throw 'Cannot accept an unnumbered build over a numbered build of the same version: the updater could reinstall the older package. Build a numbered prerelease and accept that build instead.'
        }
    }
    $release = Get-LauncherInstalledRelease $install
    $transition = $release -and (Test-Path -LiteralPath $active -PathType Leaf) -and
        (Get-FileHash -LiteralPath $active -Algorithm SHA256).Hash -eq $release.Hash
    $restartPlan = @(Get-LauncherInstallationRestartPlan -Discovery (Get-AcceptanceDiscovery) @restartContext)
    if (!$NoStart -and $ConfigurationPath -and $restartPlan.Count -gt 1) {
        throw 'Several Launcher instances are running. Omit -ConfigurationPath to preserve each instance configuration.'
    }
    $version = Get-LauncherExactVersion ([Diagnostics.FileVersionInfo]::GetVersionInfo($sourceExe))
    $numbered = Get-LauncherNumberedBuild $sourceExe Main $version
    $context = if (!$numbered) { Get-LauncherHandoffContext $sourceExe $version }
    if ($numbered) {
        $published = Publish-LauncherDevelopmentVersion $sourceExe $install $numbered.Hash -Publish {
            param($executable, $destination, $hash)
            Publish-LauncherNumberedFile $numbered.StateDirectory Main $version $executable $destination $hash
        }
    } elseif ($context) {
        $published = Publish-LauncherDevelopmentVersion $sourceExe $install $context.Hash -Publish {
            param($executable, $destination, $hash)
            Publish-LauncherHandoff $context.StateDirectory $version $executable $destination $hash
        }
    } else {
        $published = Publish-LauncherDevelopmentVersion $sourceExe $install
    }
    $null = Stop-LauncherInstallationProcesses -Discovery (Get-AcceptanceDiscovery) @restartContext `
        -RestartInstances $restartPlan -StoppedProcessIds $stoppedIds
    Assert-LauncherInstallationStopped -Discovery (Get-AcceptanceDiscovery) @restartContext
    $snapshot = if ($release) { Join-Path $data "Launcher-R$($release.Label).toml" } else { $null }
    if ($transition) { $snapshot = Backup-LauncherConfiguration $data $release.Label }
    elseif (!$snapshot -or !(Test-Path -LiteralPath $snapshot -PathType Leaf)) { $snapshot = $null }

    $hash = $published.Hash
    $developmentOverride = $null
    $verifyAcceptance = {
        if ($release -and (Get-FileHash -LiteralPath $release.Path -Algorithm SHA256).Hash -ne $release.Hash) {
            throw 'Preserved release failed verification during development acceptance.'
        }
        $script:developmentOverride = Write-LauncherDevelopmentOverride $install $hash
    }
    $prior = Install-LauncherAcceptedBuild -Directory $install -SourceDirectory $source `
        -VersionedExecutable $published.Path -Sha256 $hash -IconBrowserExecutable $browserSource `
        -VerifyActive $verifyAcceptance -CopySupport {
            param($supportFile, $stagedFile)
            $component = Get-LauncherNumberedComponent ([IO.Path]::GetFileName($supportFile))
            if ($numbered -and $component) {
                $supportVersion = Get-LauncherExactVersion ([Diagnostics.FileVersionInfo]::GetVersionInfo($supportFile)) -RequireFixed
                $supportContext = Get-LauncherNumberedBuild $supportFile $component $supportVersion
                if (!$supportContext -or $supportContext.StateDirectory -ine $numbered.StateDirectory) {
                    throw 'Use a tested companion from the same numbered build context.'
                }
                $supportHash = if ($supportContext.Hash) { $supportContext.Hash } else { (Get-FileHash -LiteralPath $supportFile -Algorithm SHA256).Hash }
                Publish-LauncherNumberedFile $supportContext.StateDirectory $component $supportVersion $supportFile $stagedFile $supportHash
                $supportHash
            } else { Copy-LauncherImmutable $supportFile $stagedFile }
        } -BeforeActivation {
            Assert-LauncherInstallationStopped -Discovery (Get-AcceptanceDiscovery) @restartContext
        }
    $accepted = $true
    $legacyBackup = $null
    if (Get-LauncherEntry $legacy) {
        $legacyDestination = Join-Path $install ('Launcher-WIP.legacy.' + [Guid]::NewGuid().ToString('N') + '.backup.exe')
        try {
            Move-Item -LiteralPath $legacy -Destination $legacyDestination -ErrorAction Stop
            $legacyBackup = $legacyDestination
        } catch { Write-Warning "Launcher was accepted, but its legacy WIP file could not be retired: $($_.Exception.Message)" }
    }
    [pscustomobject]@{ ActiveExecutable = $active; ReleaseExecutable = $(if ($release) { $release.Path } else { $null }); ConfigurationBackup = $snapshot;
        VersionedExecutable = $published.Path; PreviousExecutable = $prior; LegacyExecutableBackup = $legacyBackup;
        Sha256 = $hash; StoppedInstanceCount = $stoppedIds.Count; DevelopmentOverride = $developmentOverride }
} catch {
    if (!$accepted -and $stoppedIds.Count) {
        $recovery = @(Restore-LauncherInstallationInstances -Instances $restartPlan -StoppedProcessIds $stoppedIds.ToArray() `
            -ProcessStart { param($Path, $Arguments)
                & (Join-Path $PSScriptRoot 'start-desktop-launcher.ps1') -ExecutablePath $Path -Arguments $Arguments
            })
        foreach ($warning in $recovery) { Write-Warning $warning }
    }
    throw
} finally {
    Exit-LauncherInstallationLock $lock
}
if (!$NoStart) {
    $restart = @($restartPlan | Where-Object { $_.ProcessId -in $stoppedIds })
    if (!$restart.Count) { $restart = @([pscustomobject]@{ ProcessId = $null; Arguments = '' }) }
    $failures = [Collections.Generic.List[string]]::new()
    foreach ($instance in $restart) {
        $arguments = if ($ConfigurationPath) { '"' + $ConfigurationPath + '"' } else { $instance.Arguments }
        try {
            & (Join-Path $PSScriptRoot 'start-desktop-launcher.ps1') -ExecutablePath $active -Arguments $arguments -WorkingDirectory $install
        } catch {
            $label = if ($instance.ProcessId) { "former process $($instance.ProcessId)" } else { 'default instance' }
            $failures.Add("${label}: $($_.Exception.Message)")
        }
    }
    if ($failures.Count) { throw ('Launcher was accepted, but startup failed for ' + ($failures -join ' | ')) }
}
