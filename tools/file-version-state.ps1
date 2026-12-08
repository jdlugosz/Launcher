# Launcher (development tools) - tools/file-version-state.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

. (Join-Path $PSScriptRoot 'package-state.ps1')

$LauncherNumberedFiles = [ordered]@{
    Main = 'Launcher.exe'; Drop = 'LauncherDrop.exe'; Extractor = 'LauncherSvgExtractor.exe'
    IconBrowser = 'LauncherIconBrowser.exe'; Setup = 'Launcher Setup.exe'
}

# These were the last source-managed component versions before the ledger.
# Preserve those identities even when there is no older per-file receipt.
$LauncherLegacyFileHighWater = @{
    Drop = [version]'1.1.0.54'; Extractor = [version]'1.1.0.42'
    IconBrowser = [version]'1.0.0.2'; Setup = [version]'1.1.0.55'
}

function Get-LauncherNumberedComponent([string]$Name) {
    if ($Name -imatch '\ALauncher-R[0-9]+(?:\.[0-9]+){1,3}\.exe\z') { return 'Main' }
    foreach ($component in $LauncherNumberedFiles.Keys) {
        if ($LauncherNumberedFiles[$component] -ieq $Name) { return $component }
    }
}

function Get-LauncherNumberedBuild([string]$Executable, [string]$Component, [version]$Version) {
    $folder = Split-Path -Parent $Executable
    $checked = Get-LauncherCheckedPackage $folder
    if ($checked -and $checked.Schema -eq 2) {
        $file = $checked.Files.$Component
        if (!$file -or $file.Name -cne [IO.Path]::GetFileName($Executable) -or $file.Version -cne "$Version") {
            throw 'The checked package records a different executable or File Version.'
        }
        return [pscustomobject]@{ BuildDirectory = $checked.BuildDirectory; StateDirectory = $checked.StateDirectory; Hash = $file.Sha256 }
    }
    if ((Split-Path -Leaf $folder) -cne 'Release') { return }
    $build = Split-Path -Parent $folder
    $record = Join-Path $build 'Launcher.development-version'
    if (!(Test-Path -LiteralPath $record -PathType Leaf)) { return }
    $lines = @(Get-Content -LiteralPath $record)
    if ($lines.Count -eq 2) { return }
    $index = [array]::IndexOf(@($LauncherNumberedFiles.Keys), $Component)
    if ($lines.Count -ne 7 -or $index -lt 0 -or $lines[$index + 2] -cne "$Version") {
        throw 'The executable does not match the selected development build configuration.'
    }
    return [pscustomobject]@{ BuildDirectory = $build; StateDirectory = $lines[1]; Hash = $null }
}

# Caller holds the package state lock. An imported context includes this file
# and its issued records. Existing unprefixed ledgers keep their numbering.
function Get-LauncherFileContext([string]$State, [int]$Prefix = -1, [int]$Variation = 0) {
    $path = Join-Path $State 'file-context.json'
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        $context = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        if ($context.Schema -ne 1 -or ($Prefix -ge 0 -and ($context.Prefix -ne $Prefix -or $context.Variation -ne $Variation))) {
            throw 'The requested context conflicts with the saved file numbering context.'
        }
    } else {
        if ($Prefix -lt 0) {
            $legacy = Get-ChildItem -LiteralPath $State -Directory | Where-Object Name -Match '^\d+\.\d+\.\d+$' | Select-Object -First 1
            $Prefix = if ($legacy -or (Test-Path -LiteralPath (Join-Path $State 'setup-version.json'))) { 0 } else { Get-Random -Minimum 1 -Maximum 301 }
        }
        $context = [pscustomobject]@{ Schema = 1; Prefix = $Prefix; Variation = $Variation }
    }
    if ("$($context.Prefix)" -cnotmatch '\A[0-9]{1,3}\z' -or "$($context.Variation)" -cnotmatch '\A[0-9]{1,2}\z' -or
        $context.Prefix -gt 640 -or $context.Variation -gt 99 -or ($context.Prefix -lt 301 -and $context.Variation)) {
        throw 'Use a prefix from 001 to 640, with variations 00 to 99 for assigned prefixes only. Zero preserves the unprefixed series.'
    }
    if (!(Test-Path -LiteralPath $path)) { Write-LauncherPackageReceipt $path $context -Create }
    return $context
}

function Get-LauncherFileRevision([string]$State, [string]$Component, [version]$Minimum, $Context) {
    $minor = if ($Context.Prefix) { 100 * $Context.Prefix + $Context.Variation } else { $Minimum.Minor }
    $series = "$($Minimum.Major).$minor.$($Minimum.Build)"
    $last = if ($Context.Prefix) { -1 } else { $Minimum.Revision - 1 }
    if (!$Context.Prefix -and $LauncherLegacyFileHighWater.ContainsKey($Component)) {
        $legacyFile = $LauncherLegacyFileHighWater[$Component]
        if ($legacyFile.ToString(3) -ceq $series) { $last = [Math]::Max($last, $legacyFile.Revision) }
    }
    if (!$Context.Prefix -and $Component -ceq 'Main') {
        $legacy = Join-Path $State $series
        if (Test-Path -LiteralPath $legacy -PathType Container) {
            $legacyCounter = Join-Path $legacy 'counter.json'
            if (Test-Path -LiteralPath $legacyCounter -PathType Leaf) {
                $last = [Math]::Max($last, [int](Get-Content -LiteralPath $legacyCounter -Raw | ConvertFrom-Json).LastRevision)
            }
            foreach ($record in Get-ChildItem -LiteralPath $legacy -File -Filter 'prerelease-*.json') {
                if ($record.Name -cmatch '^prerelease-([0-9]+)\.json$') { $last = [Math]::Max($last, [int]$Matches[1]) }
            }
        }
    }
    if (!$Context.Prefix -and $Component -ceq 'Setup') {
        $legacy = Join-Path $State 'setup-version.json'
        if (Test-Path -LiteralPath $legacy -PathType Leaf) {
            $previous = [version](Get-Content -LiteralPath $legacy -Raw | ConvertFrom-Json).LastVersion
            if ($previous.ToString(3) -ceq $series) { $last = [Math]::Max($last, $previous.Revision) }
        }
    }
    $folder = Join-Path $State "issued\$Component"
    if (Test-Path -LiteralPath $folder -PathType Container) {
        foreach ($record in Get-ChildItem -LiteralPath $folder -Directory -Filter "$series.*") {
            if ($record.Name -match '\A[0-9]+\.[0-9]+\.[0-9]+\.([0-9]+)\z') { $last = [Math]::Max($last, [int]$Matches[1]) }
        }
    }
    if ($last -ge 65535) { throw "$Component exhausted its fourth version component. Advance its file version series." }
    return "$series.$($last + 1)"
}

function Get-LauncherIssuedFile([string]$State, [string]$Component, [version]$Version) {
    if (!$LauncherNumberedFiles.Contains($Component) -or $Version.Revision -lt 0) { throw 'Invalid issued executable identity.' }
    $folder = Join-Path $State "issued\$Component\$Version"
    if (!(Test-Path -LiteralPath $folder -PathType Container)) { return }
    $record = Get-Content -LiteralPath (Join-Path $folder 'identity.json') -Raw | ConvertFrom-Json
    $file = Join-Path $folder $LauncherNumberedFiles[$Component]
    if ($record.Schema -ne 1 -or $record.Version -cne "$Version" -or $record.Sha256 -cnotmatch '\A[0-9A-F]{64}\z' -or
        (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -cne $record.Sha256) { throw "Invalid issued executable record: $folder" }
    return [pscustomobject]@{ File = $file; Sha256 = $record.Sha256 }
}

function Save-LauncherIssuedFile([string]$State, [string]$Component, [version]$Version, [string]$Source, [string]$Hash) {
    $issued = Get-LauncherIssuedFile $State $Component $Version
    if ($issued) {
        if ($issued.Sha256 -cne $Hash) { throw "$Component $Version has already been issued with different bytes." }
        return
    }
    if ($Hash -cnotmatch '\A[0-9A-F]{64}\z') { throw 'An executable handoff requires its SHA-256.' }
    $parent = Join-Path $State "issued\$Component"
    $temporary = Join-Path $parent ('.issuing-' + [Guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($temporary)
    $file = Join-Path $temporary $LauncherNumberedFiles[$Component]
    try {
        [IO.File]::Copy($Source, $file)
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -cne $Hash) { throw "The checked executable changed: $Source" }
        Write-LauncherPackageReceipt (Join-Path $temporary 'identity.json') ([ordered]@{ Schema = 1; Version = "$Version"; Sha256 = $Hash }) -Create
        [IO.Directory]::Move($temporary, (Join-Path $parent "$Version"))
        [IO.File]::WriteAllText((Join-Path $State 'issued-change.txt'), [Guid]::NewGuid().ToString('N'))
    } finally {
        if ([IO.Directory]::Exists($temporary)) {
            [IO.File]::Delete($file)
            [IO.File]::Delete((Join-Path $temporary 'identity.json'))
            [IO.Directory]::Delete($temporary)
        }
    }
}

function Get-LauncherPendingFiles([string]$State, [version]$SourceVersion, $Minimums, [switch]$Official) {
    $context = if ($Official) { @{ Prefix = 0; Variation = 0 } } else { Get-LauncherFileContext $State }
    $versions = [ordered]@{}
    foreach ($component in $LauncherNumberedFiles.Keys) {
        $minimum = [version]$Minimums[$component]
        if ($Official -and $SourceVersion.ToString(2) -ne $minimum.ToString(2)) {
            $minimum = [version]"$($SourceVersion.ToString(2)).0.0"
        }
        $versions[$component] = Get-LauncherFileRevision $State $component $minimum $context
    }
    return $versions
}

# The destination and source hash are checked before binding the number. A
# failure after binding can be retried with the same bytes from the ledger.
function Publish-LauncherNumberedFile([string]$State, [string]$Component, [version]$Version, [string]$Source, [string]$Destination, [string]$Hash) {
    $lock = Open-LauncherPackageState $State
    $temporary = $null
    try {
        $existing = Get-Item -LiteralPath $Destination -Force -ErrorAction SilentlyContinue
        if ($existing) {
            if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -cne $Hash) { throw "Different bytes already occupy $Destination" }
        } else {
            $temporary = Join-Path ([IO.Path]::GetDirectoryName($Destination)) ('.launcher-handoff-' + [Guid]::NewGuid().ToString('N'))
            [IO.File]::Copy($Source, $temporary)
            if ((Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash -cne $Hash) { throw 'The executable changed while staging the handoff.' }
            Unblock-File -LiteralPath $temporary -ErrorAction Stop
        }
        Save-LauncherIssuedFile $State $Component $Version $Source $Hash
        if ($temporary) { [IO.File]::Move($temporary, $Destination) }
    } finally {
        $lock.Dispose()
        if ($temporary -and [IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}

function Publish-LauncherNumberedPackage($Candidate, [string]$Destination) {
    $state = $Candidate.StateDirectory
    $version = [version]$Candidate.Version
    $stage = [IO.Path]::ChangeExtension($Candidate.Archive, $null)
    $lock = Open-LauncherPackageState $state
    $temporary = $null
    try {
        $receipts = Get-LauncherVersionReceipts $state $version.ToString(3)
        $receipt = Join-Path $receipts "package-$($version.Revision).json"
        $alreadyIssued = Test-Path -LiteralPath $receipt -PathType Leaf
        if ($alreadyIssued) {
            $previous = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
            if ($previous.Sha256 -cne $Candidate.Sha256) { throw "Package $version has already been issued with different bytes." }
        } else {
            $legacy = if ($version.Revision) { "prerelease-$($version.Revision).json" } else { 'issued-zero.json' }
            if (Test-Path -LiteralPath (Join-Path $receipts $legacy)) { throw "Package number $version belongs to an earlier handoff." }
            if ($Candidate.Kind -in 'Prerelease', 'Beta' -and $version.Revision -ne (Get-LauncherNextPackageRevision $receipts)) {
                throw "Package $version is no longer the pending package. Check the current version before exporting."
            }
        }
        if ([IO.File]::Exists($Destination)) {
            if ((Get-Item -LiteralPath $Destination -Force).Attributes -band [IO.FileAttributes]::ReparsePoint -or
                (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -cne $Candidate.Sha256) { throw "Different bytes already occupy $Destination" }
        } else {
            $temporary = Join-Path ([IO.Path]::GetDirectoryName($Destination)) ('.launcher-package-' + [Guid]::NewGuid().ToString('N'))
            [IO.File]::Copy($Candidate.Archive, $temporary)
            if ((Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash -cne $Candidate.Sha256) { throw 'The ZIP changed after it passed its package checks.' }
        }
        foreach ($component in $LauncherNumberedFiles.Keys) {
            $file = $Candidate.Files.$component
            if ((Get-LauncherNumberedComponent $file.Name) -cne $component -or $file.Name -cne [IO.Path]::GetFileName($file.Name)) {
                throw "The checked record has an invalid file name for $component."
            }
            $issued = Get-LauncherIssuedFile $state $component ([version]$file.Version)
            if ($issued) {
                if ($issued.Sha256 -cne $file.Sha256) { throw "$component $($file.Version) is already issued with different bytes." }
            } elseif ((Get-FileHash -LiteralPath (Join-Path $stage $file.Name) -Algorithm SHA256).Hash -cne $file.Sha256) {
                throw "The checked $component bytes changed after the ZIP passed its checks."
            }
        }
        foreach ($component in $LauncherNumberedFiles.Keys) {
            $file = $Candidate.Files.$component
            Save-LauncherIssuedFile $state $component ([version]$file.Version) (Join-Path $stage $file.Name) $file.Sha256
        }
        if (!$alreadyIssued) {
            $Candidate.Status = 'Issued'
            Write-LauncherPackageReceipt $receipt $Candidate -Create
            [IO.File]::WriteAllText((Join-Path $state 'issued-change.txt'), [Guid]::NewGuid().ToString('N'))
        }
        if ($temporary) { [IO.File]::Move($temporary, $Destination) }
    } finally {
        $lock.Dispose()
        if ($temporary -and [IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}
