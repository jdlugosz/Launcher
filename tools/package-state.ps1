# Launcher (development tools) - tools/package-state.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

# Issued versions live in Git's common directory so cleaning build/ never
# reuses a distributed number, including across linked worktrees.
Set-StrictMode -Version 2.0

function Open-LauncherPackageState([string] $Directory) {
    $full = [IO.Path]::GetFullPath($Directory)
    $ancestor = $full
    while ($ancestor) {
        $entry = Get-Item -LiteralPath $ancestor -Force -ErrorAction SilentlyContinue
        if ($entry -and ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Package state cannot cross a reparse point: $ancestor" }
        $ancestor = [IO.Path]::GetDirectoryName($ancestor)
    }
    [void][IO.Directory]::CreateDirectory($full)
    try { return [IO.File]::Open((Join-Path $full 'packaging.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None) }
    catch { throw "Another package operation holds the state lock, or it is inaccessible: $full. $($_.Exception.Message)" }
}

function Write-LauncherPackageReceipt([string] $Path, [object] $Receipt, [switch] $Create) {
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes(($Receipt | ConvertTo-Json -Depth 8) + "`n")
    $temporary = $Path + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
    $stream = $null
    try {
        $stream = [IO.File]::Open($temporary, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush($true)
        $stream.Dispose()
        $stream = $null
        if ($Create) { [IO.File]::Move($temporary, $Path) }
        else { [IO.File]::Replace($temporary, $Path, [NullString]::Value) }
    } finally {
        if ($stream) { $stream.Dispose() }
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force }
    }
}

# Protected by the same lock as package reservations. Setup embeds the exact
# package payload and needs a new identity even across distribution kinds.
function New-LauncherSetupVersion([string] $StateDirectory, [version] $MinimumVersion) {
    $path = Join-Path $StateDirectory 'setup-version.json'
    $exists = Test-Path -LiteralPath $path -PathType Leaf
    $latest = $MinimumVersion
    if ($exists) {
        $state = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $previous = [version]$state.LastVersion
        if ($state.Schema -ne 1 -or $previous.Revision -lt 0 -or $previous.Revision -gt 65535) {
            throw "Invalid Setup version state: $path"
        }
        if ($previous -gt $latest) { $latest = $previous }
    }
    if ($latest.Revision -ge 65535) { throw 'Setup exhausted its fourth version component. Advance LAUNCHER_SETUP_VERSION.' }
    $next = '{0}.{1}.{2}.{3}' -f $latest.Major, $latest.Minor, $latest.Build, ($latest.Revision + 1)
    Write-LauncherPackageReceipt $path ([ordered]@{ Schema = 1; LastVersion = $next }) -Create:(!$exists)
    return $next
}

function Get-LauncherVersionReceipts([string] $StateDirectory, [string] $Version) {
    if ($Version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+$') { throw 'Package source version must contain three numeric components.' }
    $receipts = Join-Path ([IO.Path]::GetFullPath($StateDirectory)) $Version
    $existing = Get-Item -LiteralPath $receipts -Force -ErrorAction SilentlyContinue
    if ($existing -and ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Package receipts cannot cross a reparse point: $receipts" }
    [void][IO.Directory]::CreateDirectory($receipts)
    return $receipts
}

function Get-LauncherNextPackageRevision([string] $Receipts) {
    $revision = 0
    $counterPath = Join-Path $Receipts 'counter.json'
    if (Test-Path -LiteralPath $counterPath) {
        $counter = Get-Content -LiteralPath $counterPath -Raw | ConvertFrom-Json
        if ("$($counter.LastRevision)" -notmatch '^(0|[1-9][0-9]*)$') { throw "Invalid durable package counter: $counterPath" }
        $revision = [int]$counter.LastRevision
    }
    foreach ($file in Get-ChildItem -LiteralPath $Receipts -Filter 'prerelease-*.json' -File) {
        if ($file.Name -notmatch '^prerelease-([1-9][0-9]*)\.json$') { throw "Unrecognized package reservation: $($file.Name)" }
        $revision = [Math]::Max($revision, [int]$Matches[1])
    }
    foreach ($file in Get-ChildItem -LiteralPath $Receipts -Filter 'package-*.json' -File) {
        if ($file.Name -cmatch '^package-([0-9]+)\.json$') { $revision = [Math]::Max($revision, [int]$Matches[1]) }
    }
    if ($revision -ge 65535) { throw 'The fourth version component is exhausted; advance the source version.' }
    return $revision + 1
}

function Set-LauncherPackageHighWater([string] $Receipts, [int] $Revision) {
    $path = Join-Path $Receipts 'counter.json'
    Write-LauncherPackageReceipt $path ([ordered]@{ Schema = 1; LastRevision = $Revision }) -Create:(!(Test-Path -LiteralPath $path))
}

function Get-LauncherCheckedPackage([string]$Stage) {
    $path = "$Stage.handoff.json"
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return }
    $candidate = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    if ($candidate.Schema -notin 1, 2 -or $candidate.Status -cne 'Checked' -or $candidate.Archive -ine "$Stage.zip" -or
        $candidate.Sha256 -cnotmatch '\A[0-9A-F]{64}\z' -or $candidate.ExecutableSha256 -cnotmatch '\A[0-9A-F]{64}\z') {
        throw "Package must pass its checks before handoff: $path"
    }
    return $candidate
}

function Get-LauncherHandoffContext([string]$SourceExecutable, [version]$Version) {
    $folder = Split-Path -Parent $SourceExecutable
    $package = Get-LauncherCheckedPackage $folder
    if ($package) {
        if ($Version.ToString() -cne $package.Version) { throw 'The checked package records a different Launcher File Version.' }
        return [pscustomobject]@{
            BuildDirectory = $package.BuildDirectory; StateDirectory = $package.StateDirectory
            Hash = $package.ExecutableSha256
        }
    }

    $build = Split-Path -Parent $folder
    if ((Split-Path -Leaf $build) -ceq 'Release') {
        $shipping = Split-Path -Parent $build
        if ((Split-Path -Leaf $shipping) -ceq 'shipping') { $build = Split-Path -Parent $shipping }
    } elseif ((Split-Path -Leaf $folder) -cne 'Release') { return }
    $path = Join-Path $build 'Launcher.development-version'
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        $cache = Join-Path $build 'CMakeCache.txt'
        if ((Test-Path -LiteralPath $cache -PathType Leaf) -and
            (Select-String -LiteralPath $cache -Pattern '^LAUNCHER_PACKAGE_CANDIDATE:BOOL=ON$' -Quiet)) {
            throw 'Use the checked distribution stage for this package handoff.'
        }
        return
    }
    $context = @(Get-Content -LiteralPath $path)
    if ($context.Count -ne 2 -or $Version.Revision -lt 1 -or $Version.ToString(3) -cne $context[0]) {
        throw 'The tested executable does not match the development build context. Build and test the pending version first.'
    }
    return [pscustomobject]@{ BuildDirectory = $build; StateDirectory = $context[1]; Hash = $null }
}

function Publish-LauncherHandoff {
    param([string]$StateDirectory, [version]$Version, [string]$Source, [string]$Destination,
        [string]$ExecutableHash, [string]$ArchiveHash, $Candidate)
    if ($Version.Revision -lt 0 -or $Version.Revision -gt 65535 -or $ExecutableHash -cnotmatch '\A[0-9A-F]{64}\z' -or
        ($ArchiveHash -and $ArchiveHash -cnotmatch '\A[0-9A-F]{64}\z')) { throw 'Invalid Launcher handoff identity.' }
    $expected = if ($ArchiveHash) { $ArchiveHash } else { $ExecutableHash }
    $lock = Open-LauncherPackageState $StateDirectory
    try {
        $receipts = Get-LauncherVersionReceipts $StateDirectory $Version.ToString(3)
        $receiptPath = Join-Path $receipts "prerelease-$($Version.Revision).json"
        if (!$Version.Revision) { $receiptPath = Join-Path $receipts 'issued-zero.json' }
        $existing = $null
        if (Test-Path -LiteralPath $receiptPath) {
            $existing = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
            $issuedHash = if ($existing.PSObject.Properties['ExecutableSha256']) { $existing.ExecutableSha256 }
                elseif ($existing.Kind -ceq 'Dogfood') { $existing.Sha256 }
            $issuedArchive = if ($existing.PSObject.Properties['ArchiveSha256']) { $existing.ArchiveSha256 }
            if ($existing.Version -cne $Version.ToString() -or $issuedHash -cne $ExecutableHash -or
                ($ArchiveHash -and $issuedArchive -and $ArchiveHash -cne $issuedArchive)) {
                throw "Launcher $Version has already been issued with different bytes."
            }
        } elseif ($Version.Revision -gt 0 -and $Version.Revision -ne (Get-LauncherNextPackageRevision $receipts)) {
            throw "Launcher $Version is no longer the pending version. Build and test the current number before handing it off."
        }
        $entry = Get-Item -LiteralPath $Destination -Force -ErrorAction SilentlyContinue
        $temporary = $null
        try {
            if ($entry) {
                if ($entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                    (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -cne $expected) {
                    throw "The handoff destination already contains different bytes: $Destination"
                }
                if (!$ArchiveHash) { Unblock-File -LiteralPath $Destination -ErrorAction Stop }
            } else {
                $temporary = Join-Path ([IO.Path]::GetDirectoryName($Destination)) ('.launcher-handoff-' + [guid]::NewGuid().ToString('N'))
                [IO.File]::Copy($Source, $temporary)
                if ((Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash -cne $expected) {
                    throw "The staged handoff differs from the checked artifact: $Source"
                }
                if (!$ArchiveHash) { Unblock-File -LiteralPath $temporary -ErrorAction Stop }
            }

            $writeReceipt = !$existing -or ($ArchiveHash -and !$issuedArchive)
            $advance = !$existing -and $Version.Revision -gt 0
            if ($writeReceipt) {
                $receipt = [ordered]@{
                    Schema = 1; Kind = 'Handoff'; Status = 'Issued'; Version = $Version.ToString()
                    ExecutableSha256 = $ExecutableHash; ArchiveSha256 = $ArchiveHash
                    FirstIssuedUtc = if ($existing -and $existing.PSObject.Properties['FirstIssuedUtc']) { $existing.FirstIssuedUtc }
                        else { [DateTime]::UtcNow.ToString('o') }
                    Package = $Candidate
                }
                # Bind the bytes before the atomic rename. If the process dies
                # at the boundary, the same bytes can complete the handoff.
                Write-LauncherPackageReceipt $receiptPath $receipt -Create:(!$existing)
            }
            try {
                if ($advance) { Set-LauncherPackageHighWater $receipts $Version.Revision }
                if ($temporary) { [IO.File]::Move($temporary, $Destination) }
            } catch {
                if ($temporary -and [IO.File]::Exists($temporary) -and ![IO.File]::Exists($Destination)) {
                    if ($advance) { Set-LauncherPackageHighWater $receipts ($Version.Revision - 1) }
                    if ($writeReceipt) {
                        if ($existing) { Write-LauncherPackageReceipt $receiptPath $existing }
                        else { [IO.File]::Delete($receiptPath) }
                    }
                }
                throw
            }
        } finally {
            if ($temporary -and [IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
        }
    } finally { $lock.Dispose() }
}
