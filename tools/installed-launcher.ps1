# Launcher (development tools) - tools/installed-launcher.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

# Shared file operations for release installation and development acceptance.

. (Join-Path $PSScriptRoot 'installer\Deployment.ps1')

function Assert-LauncherDirectory([string] $Path) {
    if ($Path.TrimEnd('\') -eq [IO.Path]::GetPathRoot($Path).TrimEnd('\')) {
        throw 'Use a dedicated Launcher directory, not a drive root.'
    }
    $entry = Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    if (!$entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Launcher directory must be a real directory: $Path"
    }
}

function Get-LauncherEntry([string] $Path) {
    Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
}

function Assert-LauncherNormalBuild([string] $Executable) {
    $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($Executable)
    # Build provenance sets VS_FF_SPECIALBUILD and SpecialBuild for scenario,
    # coverage and other instrumentation. Inspect the resource, not the name:
    # renaming a test executable must not make it eligible for installation.
    if ($version.IsSpecialBuild -or $version.IsPrivateBuild -or
        ![string]::IsNullOrWhiteSpace($version.SpecialBuild) -or
        ![string]::IsNullOrWhiteSpace($version.PrivateBuild)) {
        throw "Instrumented or special Launcher builds cannot be installed or accepted for normal use: $Executable"
    }
}

function New-LauncherReleaseLink([string] $Path, [string] $Target, [switch] $RequireHardLink) {
    # Hard links need no symbolic-link privilege. Always create a new entry;
    # copying over an existing alias could overwrite its retained target.
    if (Get-LauncherEntry $Path) { throw "The alias path already exists: $Path" }
    $targetPath = if ([IO.Path]::IsPathRooted($Target)) { $Target } else { Join-Path ([IO.Path]::GetDirectoryName($Path)) $Target }
    $targetEntry = Get-Item -LiteralPath $targetPath -Force -ErrorAction Stop
    if ($targetEntry.PSIsContainer -or ($targetEntry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Alias target must be a regular executable.' }
    $hash = (Get-FileHash -LiteralPath $targetPath -Algorithm SHA256).Hash
    Initialize-LauncherSetupFileApi
    if (![LauncherSetup.PayloadFiles]::CreateHardLinkW($Path, $targetPath, [IntPtr]::Zero)) {
        if ($RequireHardLink) {
            $code = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
            $reason = [ComponentModel.Win32Exception]::new($code).Message
            throw [ComponentModel.Win32Exception]::new($code, "Cannot create the Launcher hard link '$Path': $reason ($code)")
        }
        [IO.File]::Copy($targetPath, $Path, $false)
    }
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $hash -or
        (Get-FileHash -LiteralPath $targetPath -Algorithm SHA256).Hash -ne $hash) { throw 'Active alias failed SHA-256 verification.' }
}

function Get-LauncherExecutableVersionLabel([string] $Executable) {
    Assert-LauncherNormalBuild $Executable
    $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($Executable)
    if ($version.IsDebug) { throw "A normal optimized executable is required: $Executable" }
    return Get-LauncherVersionLabel $version
}

function Test-LauncherFinalRelease([string] $Executable) {
    $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($Executable)
    if ($version.Comments -match '^Launcher distribution: (Release|Prerelease|Special)$') {
        return $version.Comments -ceq 'Launcher distribution: Release'
    }
    # Releases installed before explicit distribution metadata remain usable.
    return !$version.IsDebug -and !$version.IsPreRelease -and ($version.ProductMinorPart % 2 -eq 0)
}

function Get-LauncherReleaseLabel([string] $Executable) {
    $label = Get-LauncherExecutableVersionLabel $Executable
    if (!(Test-LauncherFinalRelease $Executable)) { throw "A release executable is required: $Executable" }
    return $label
}

function Find-LauncherSourceExecutable([string] $Directory) {
    $normal = Join-Path $Directory 'Launcher.exe'
    if (Test-Path -LiteralPath $normal -PathType Leaf) { return $normal }
    $files = @(Get-ChildItem -LiteralPath $Directory -Filter 'Launcher-R*.exe' -File | Where-Object { $_.Name -match '^Launcher-R\d+\.\d+(?:\.\d+){0,2}\.exe$' })
    if ($files.Count -ne 1) { throw "Expected one Launcher executable in $Directory" }
    return $files[0].FullName
}

function Assert-LauncherBundledExtractor([string]$Executable) {
    Assert-LauncherNormalBuild $Executable
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($Executable).IsDebug) { throw "A normal optimized SVG Extractor is required: $Executable" }
    $identity = Get-LauncherExecutableIdentity $Executable { param($Path) [Diagnostics.FileVersionInfo]::GetVersionInfo($Path) }
    if ($identity.State -ne 'Verified' -or $identity.Component -ne 'LauncherSvgExtractor') {
        throw "The bundled SVG Extractor needs manual review: $Executable. $($identity.Reason)"
    }
}

function Assert-LauncherBundledDrop([string]$Executable) {
    $null = Get-LauncherExecutableVersionLabel $Executable
    $identity = Get-LauncherExecutableIdentity $Executable { param($Path) [Diagnostics.FileVersionInfo]::GetVersionInfo($Path) }
    if ($identity.State -ne 'Verified' -or $identity.Component -ne 'LauncherDrop') {
        throw "The bundled Launcher Drop needs manual review: $Executable. $($identity.Reason)"
    }
}

function Assert-LauncherIconBrowser([string]$Executable) {
    $null = Get-LauncherExecutableVersionLabel $Executable
    $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($Executable)
    $product = 'D' + [char]0x0142 + 'ugosz Launcher'
    if ($version.InternalName -cne 'LauncherIconBrowser' -or
        $version.OriginalFilename -cne 'LauncherIconBrowser.exe' -or $version.ProductName -cne $product) {
        throw "The Icon Browser executable needs manual review: $Executable"
    }
}

function Find-LauncherAcceptanceIconBrowser([string]$SourceDirectory) {
    $sidecar = $SourceDirectory.TrimEnd('\', '/') + '.IconBrowser.exe'
    foreach ($path in @((Join-Path $SourceDirectory 'LauncherIconBrowser.exe'), $sidecar)) {
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            Assert-LauncherIconBrowser $path
            return $path
        }
    }
}

function Get-LauncherOptionalCompanionFiles([string]$SourceDirectory) {
    $folderIcon = 'examples\Icons\' + (Get-LauncherIconsFolderIconName $SourceDirectory)
    foreach ($name in @('Launcher.installed.default.toml', 'LauncherSvgExtractor.exe', 'LauncherIconBrowser.exe', 'docs\Launcher.md', 'docs\LauncherDrop.md',
        'docs\Installer.md', 'docs\SvgExtractor.md', 'docs\advanced-icon-catalog.md',
        'docs\Launcher.html', 'docs\LauncherDrop.html', 'docs\Installer.html', 'docs\SvgExtractor.html',
        'docs\advanced-icon-catalog.html', 'docs\FileLocations.html',
        'docs\Configuration.html', 'docs\LaunchTargets.html', 'docs\Appearance.html',
        'examples\Icons\many-colors.svg', 'examples\Icons\desktop.ini', $folderIcon,
        'Maintenance.ps1', 'Uninstall.cmd', 'Discovery.ps1', 'Processes.ps1', 'Lifecycle.ps1', 'Deployment.ps1', 'Registration.ps1', 'WindowTextQuery.cs')) {
        $path = Join-Path $SourceDirectory $name
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { continue }
        if ($name -eq 'LauncherSvgExtractor.exe') { Assert-LauncherBundledExtractor $path }
        if ($name -eq 'LauncherIconBrowser.exe') { Assert-LauncherIconBrowser $path }
        $name
    }
}

function Publish-LauncherDevelopmentVersion([string] $Source, [string] $Directory, [string] $ExpectedHash,
    [scriptblock] $Publish) {
    $label = Get-LauncherExecutableVersionLabel $Source
    $destination = Join-Path $Directory "Launcher-R$label.exe"
    $hash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash
    if ($ExpectedHash -and $hash -cne $ExpectedHash) { throw 'The tested Launcher executable changed before acceptance.' }
    $existing = Get-LauncherEntry $destination
    $legacyAlias = $null
    if ($existing) {
        if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "The numbered Launcher executable must be a regular file: $destination"
        }
        if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $hash) {
            throw "Launcher version $label is already installed with different bytes. Build a new numbered prerelease."
        }
    } else {
        # A legacy installation may still have only the active name for this version.
        $active = Join-Path $Directory 'Launcher.exe'
        if ((Get-LauncherEntry $active) -and (Get-LauncherExecutableVersionLabel $active) -eq $label) {
            if ((Get-FileHash -LiteralPath $active -Algorithm SHA256).Hash -ne $hash) {
                throw "Active Launcher version $label has different bytes. Build a new numbered prerelease."
            }
            $legacyAlias = $active
        }
    }
    if ($Publish) { & $Publish $Source $destination $hash | Out-Null }
    else {
        if ($legacyAlias) { New-LauncherReleaseLink $destination $legacyAlias -RequireHardLink }
        $null = Copy-LauncherImmutable $Source $destination $hash
    }
    return [pscustomobject]@{ Path = $destination; Label = $label; Hash = $hash }
}

function Copy-LauncherImmutable([string] $Source, [string] $Destination, [string] $ExpectedHash) {
    $hash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash
    if ($ExpectedHash -and $hash -cne $ExpectedHash) { throw 'The source file changed before it could be copied.' }
    $existing = Get-LauncherEntry $Destination
    if ($existing) {
        if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -ne $hash) {
            throw "Preserved file already exists with different contents: $Destination"
        }
    } else { [IO.File]::Copy($Source, $Destination, $false) }
    try {
        if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -ne $hash) {
            throw "Copied file failed verification: $Destination"
        }
        if ([IO.Path]::GetExtension($Destination) -in @('.exe', '.cmd', '.ps1')) {
            Unblock-File -LiteralPath $Destination -ErrorAction Stop
        }
    } catch {
        if (!$existing) { [IO.File]::Delete($Destination) }
        throw
    }
    return $hash
}

function Get-LauncherInstalledRelease([string] $Directory) {
    $active = Join-Path $Directory 'Launcher.exe'
    $releases = @(Get-ChildItem -LiteralPath $Directory -Filter 'Launcher-R*.exe' -File | ForEach-Object {
        if ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Preserved release must be a regular file: $($_.FullName)" }
        if ($_.Name -notmatch '^Launcher-R\d+\.\d+(?:\.\d+){0,2}\.exe$' -or !(Test-LauncherFinalRelease $_.FullName)) { return }
        $label = Get-LauncherReleaseLabel $_.FullName
        if ($_.Name -ne "Launcher-R$label.exe") { throw "Release filename does not match its resource version: $($_.Name)" }
        [pscustomobject]@{ Path = $_.FullName; Label = $label; Version = [version]$label;
            Hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash }
    } | Sort-Object Version -Descending)
    if (!$releases.Count) {
        # Migrate the former convention, where Launcher.exe was the release.
        $entry = Get-LauncherEntry $active
        if (!$entry -or $entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            return $null
        }
        if (!(Test-LauncherFinalRelease $active)) { return $null }
        $label = Get-LauncherReleaseLabel $active
        $releasePath = Join-Path $Directory "Launcher-R$label.exe"
        New-LauncherReleaseLink $releasePath $active -RequireHardLink
        $hash = (Get-FileHash -LiteralPath $releasePath -Algorithm SHA256).Hash
        return [pscustomobject]@{ Path = $releasePath; Label = $label; Version = [version]$label; Hash = $hash }
    }
    if (Test-Path -LiteralPath $active -PathType Leaf) {
        $activeHash = (Get-FileHash -LiteralPath $active -Algorithm SHA256).Hash
        $matching = @($releases | Where-Object { $_.Hash -eq $activeHash })
        if ($matching.Count) { return $matching[0] }
    }
    return $releases[0]
}

function Stop-LauncherExecutables([string[]] $Paths) {
    $candidates = @($Paths | Where-Object { $_ } | ForEach-Object { [IO.Path]::GetFullPath($_) } | Select-Object -Unique)
    $directories = @($candidates | ForEach-Object { [IO.Path]::GetDirectoryName($_) } | Select-Object -Unique)
    # Do not start an executable just to discover that no copy was running.
    $running = @(Get-CimInstance Win32_Process -Filter "Name like 'Launcher%.exe'" -ErrorAction Stop)
    foreach ($process in $running) {
        if (!$process.ExecutablePath -or $directories -inotcontains [IO.Path]::GetDirectoryName($process.ExecutablePath)) { continue }
        $name = [IO.Path]::GetFileName($process.ExecutablePath)
        if ($name -ieq 'LauncherSvgExtractor.exe') {
            Assert-LauncherBundledExtractor $process.ExecutablePath
            throw "Close SVG Extractor in '$([IO.Path]::GetDirectoryName($process.ExecutablePath))' before updating Launcher."
        }
        if ($name -ieq 'LauncherIconBrowser.exe') {
            Assert-LauncherIconBrowser $process.ExecutablePath
            throw "Close Launcher Icon Browser in '$([IO.Path]::GetDirectoryName($process.ExecutablePath))' before updating Launcher."
        }
    }
    foreach ($process in $running) {
        if (!$process.ExecutablePath -or $candidates -notcontains $process.ExecutablePath) { continue }
        $stopped = Start-Process -FilePath $process.ExecutablePath -ArgumentList '+supervised','+stop' -WindowStyle Hidden -Wait -PassThru
        if ($stopped.ExitCode -ne 0) { throw "Launcher could not close cleanly: $($process.ExecutablePath)" }
    }
}

function Backup-LauncherConfiguration([string] $Directory, [string] $ReleaseLabel) {
    $source = Join-Path $Directory 'Launcher.toml'
    $backup = Join-Path $Directory "Launcher-R$ReleaseLabel.toml"
    $existing = Get-LauncherEntry $backup
    if ($existing) {
        if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Configuration snapshot must be a regular file: $backup"
        }
        return $backup # This release's first snapshot is never refreshed.
    }
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) { return $null }
    $stage = Join-Path $Directory ('.launcher-config-' + [Guid]::NewGuid().ToString('N') + '.tmp')
    $hash = Copy-LauncherImmutable $source $stage
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $hash) {
        throw "Configuration changed while making the snapshot; staged copy retained: $stage"
    }
    # A versioned configuration uses a sibling runtime file. Preserve both so
    # explicitly launching this snapshot never applies today's saved controls.
    $runtime = Join-Path $Directory 'Launcher.runtime.toml'
    $runtimeBackup = Join-Path $Directory "Launcher-R$ReleaseLabel.runtime.toml"
    if (Test-Path -LiteralPath $runtime -PathType Leaf) { $null = Copy-LauncherImmutable $runtime $runtimeBackup }
    [IO.File]::Move($stage, $backup) # Never replace a prior/concurrent snapshot.
    return $backup
}

function Set-LauncherActiveEntry([string] $Directory, [string] $Stage) {
    $active = Join-Path $Directory 'Launcher.exe'
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($Stage)) -ne $Directory) {
        throw 'The staged entry must be directly inside the resolved install directory.'
    }
    $backup = $null
    if (Get-LauncherEntry $active) {
        $backup = Join-Path $Directory ('Launcher.' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.' + [Guid]::NewGuid().ToString('N') + '.backup.exe')
        # Rename the entry itself. Copying over Launcher.exe writes through a link.
        Move-Item -LiteralPath $active -Destination $backup -ErrorAction Stop
    }
    try { Move-Item -LiteralPath $Stage -Destination $active -ErrorAction Stop }
    catch {
        if ($backup -and !(Get-LauncherEntry $active)) { Move-Item -LiteralPath $backup -Destination $active -ErrorAction Stop }
        throw
    }
    return $backup
}

function Get-LauncherDevelopmentPredecessor([string] $Directory) {
    $active = Join-Path $Directory 'Launcher.exe'
    if (!(Get-LauncherEntry $active)) { return }
    Assert-LauncherSetupActiveEntry $active
    $label = Get-LauncherExecutableVersionLabel $active
    $path = Join-Path $Directory "Launcher-R$label.exe"
    $hash = (Get-FileHash -LiteralPath $active -Algorithm SHA256).Hash
    $retained = Get-LauncherEntry $path
    if (!$retained) {
        # Give a legacy active executable its versioned name once.
        New-LauncherReleaseLink $path $active -RequireHardLink
    } elseif ($retained.PSIsContainer -or ($retained.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $hash) {
        throw "The active Launcher does not match its numbered executable '$path'. Resolve that conflict before switching versions."
    }
    return [pscustomobject]@{ Path = $path; Hash = $hash }
}

function Install-LauncherAcceptedBuild {
    [CmdletBinding()]
    param([Parameter(Mandatory)][string]$Directory, [Parameter(Mandatory)][string]$SourceDirectory,
        [Parameter(Mandatory)][string]$VersionedExecutable, [Parameter(Mandatory)][string]$Sha256,
        [string]$IconBrowserExecutable,
        [scriptblock]$VerifyActive = {},
        [scriptblock]$CopySupport = { param($Source, $Destination) Copy-LauncherImmutable $Source $Destination },
        [scriptblock]$BeforeActivation = {})

    $install = [IO.Path]::GetFullPath($Directory).TrimEnd('\')
    Assert-LauncherDirectory $install
    $active = Join-Path $install 'Launcher.exe'
    $examples = Join-Path $install 'examples'
    $transaction = Join-Path $install ('.launcher-accept-' + [Guid]::NewGuid().ToString('N'))
    $alias = Join-Path $install ('.launcher-accept-' + [Guid]::NewGuid().ToString('N') + '.staging.exe')
    $payload = [Collections.Generic.List[object]]::new()
    $prior = Get-LauncherDevelopmentPredecessor $install
    $activated = $false
    $committed = $false
    $createdDirectories = [Collections.Generic.List[string]]::new()
    [void][IO.Directory]::CreateDirectory($transaction)
    try {
        $supportNames = @('Launcher.default.toml', 'LICENSE.txt', 'THIRD-PARTY-NOTICES.txt',
            'examples\basic_colors.toml', 'examples\extra_colors.toml', 'examples\colors-light.toml',
            'examples\colors-dark.toml') + @(Get-LauncherOptionalCompanionFiles $SourceDirectory)
        $drop = Join-Path $SourceDirectory 'LauncherDrop.exe'
        if (Test-Path -LiteralPath $drop -PathType Leaf) {
            Assert-LauncherBundledDrop $drop
            $supportNames += 'LauncherDrop.exe'
        }
        if ($IconBrowserExecutable -and 'LauncherIconBrowser.exe' -notin $supportNames) {
            Assert-LauncherIconBrowser $IconBrowserExecutable
            $supportNames += 'LauncherIconBrowser.exe'
        }
        foreach ($name in $supportNames) {
            $destination = Join-Path $install $name
            $existing = Get-LauncherEntry $destination
            if ($existing -and $name.StartsWith('examples\')) { continue }
            if ($existing -and ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint))) {
                throw "Installed supporting file must be a regular file: $destination"
            }
            if ($existing -and $name -eq 'LauncherSvgExtractor.exe') { Assert-LauncherBundledExtractor $destination }
            if ($existing -and $name -eq 'LauncherDrop.exe') { Assert-LauncherBundledDrop $destination }
            if ($existing -and $name -eq 'LauncherIconBrowser.exe') { Assert-LauncherIconBrowser $destination }
            $entry = [pscustomobject]@{ Destination = $destination; Stage = Join-Path $transaction ([IO.Path]::GetFileName($name));
                Backup = Join-Path $transaction ([IO.Path]::GetFileName($name) + '.previous');
                Hash = $null; BackedUp = $false; Published = $false }
            $payload.Add($entry)
            $sourcePath = if ($name -eq 'LauncherIconBrowser.exe' -and $IconBrowserExecutable) { $IconBrowserExecutable }
                else { Join-Path $SourceDirectory $name }
            $entry.Hash = & $CopySupport $sourcePath $entry.Stage
        }
        New-LauncherReleaseLink $alias $VersionedExecutable -RequireHardLink
        if ((Get-FileHash -LiteralPath $alias -Algorithm SHA256).Hash -ne $Sha256) { throw 'Staged development alias failed verification.' }
        foreach ($entry in $payload) {
            $parent = [IO.Path]::GetDirectoryName($entry.Destination)
            if ($parent -ne $install) {
                if (!(Get-LauncherEntry $parent)) { [void][IO.Directory]::CreateDirectory($parent); $createdDirectories.Add($parent) }
                Assert-LauncherDirectory $parent
            }
            if (Get-LauncherEntry $entry.Destination) {
                Move-Item -LiteralPath $entry.Destination -Destination $entry.Backup -ErrorAction Stop
                $entry.BackedUp = $true
            }
            Move-Item -LiteralPath $entry.Stage -Destination $entry.Destination -ErrorAction Stop
            $entry.Published = $true
            if ((Get-FileHash -LiteralPath $entry.Destination -Algorithm SHA256).Hash -ne $entry.Hash) {
                throw "Installed supporting file failed verification: $($entry.Destination)"
            }
        }
        # A same-volume rename replaces the name atomically. The old inode
        # remains available through the verified numbered executable.
        & $BeforeActivation | Out-Null
        Move-LauncherSetupFile $alias $active ($null -ne $prior)
        $activated = $true
        if ((Get-FileHash -LiteralPath $active -Algorithm SHA256).Hash -ne $Sha256) { throw 'Installed development executable failed verification.' }
        & $VerifyActive $active | Out-Null
        $committed = $true
    } catch {
        $failure = $_
        $rollbackErrors = [Collections.Generic.List[string]]::new()
        if ($activated) {
            try {
                if ($prior) {
                    New-LauncherReleaseLink $alias $prior.Path -RequireHardLink
                    if ((Get-FileHash -LiteralPath $alias -Algorithm SHA256).Hash -ne $prior.Hash) {
                        throw 'The prior numbered Launcher executable changed during acceptance.'
                    }
                    Move-LauncherSetupFile $alias $active $true
                } else { [IO.File]::Delete($active) }
            } catch { $rollbackErrors.Add($_.Exception.Message) }
        }
        for ($index = $payload.Count - 1; $index -ge 0; --$index) {
            $entry = $payload[$index]
            try {
                if ($entry.Published) { Remove-Item -LiteralPath $entry.Destination -Force -ErrorAction Stop }
                if ($entry.BackedUp) { Move-Item -LiteralPath $entry.Backup -Destination $entry.Destination -ErrorAction Stop }
            } catch { $rollbackErrors.Add($_.Exception.Message) }
        }
        for ($index = $createdDirectories.Count - 1; $index -ge 0; --$index) {
            try { [IO.Directory]::Delete($createdDirectories[$index]) } catch { $rollbackErrors.Add($_.Exception.Message) }
        }
        if ($rollbackErrors.Count) {
            throw "Build acceptance failed: $($failure.Exception.Message) Recovery files retained in $transaction. Rollback: $($rollbackErrors -join '; ')"
        }
        throw $failure
    } finally {
        foreach ($path in @($alias) + @($payload | ForEach-Object { $_.Stage; if ($committed) { $_.Backup } })) {
            if (Get-LauncherEntry $path) {
                try {
                    if ($path -eq $alias) { [IO.File]::Delete($path) }
                    else { Remove-Item -LiteralPath $path -Force -ErrorAction Stop }
                }
                catch { Write-Warning "Acceptance staging entry retained: $path" }
            }
        }
        try { [IO.Directory]::Delete($transaction) } catch { Write-Warning "Acceptance recovery directory retained: $transaction" }
    }
    if ($prior) { return $prior.Path }
}
