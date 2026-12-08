# Launcher (development tools) - tools/stage-shipping.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Stage', 'Zip')][string] $Action,
    [Parameter(Mandatory)][string] $BuildDirectory,
    [Parameter(Mandatory)][string] $Configuration,
    [Parameter(Mandatory)][string] $PackageName,
    [Parameter(Mandatory)][string] $CMake,
    [Parameter(Mandatory)][ValidatePattern('\A\d+\.\d+\.\d+\.\d+\z')][string] $DropVersion,
    [Parameter(Mandatory)][ValidatePattern('\A\d+\.\d+\.\d+\.\d+\z')][string] $SetupVersion,
    [Parameter(Mandatory)][ValidatePattern('\A\d+\.\d+\.\d+\.\d+\z')][string] $ExtractorVersion,
    [Parameter(Mandatory)][ValidatePattern('\A\d+\.\d+\.\d+\.\d+\z')][string] $IconBrowserVersion,
    [string] $SignedExecutableDirectory,
    [string] $PackingListSignerSha256,
    [switch] $ReleasePackage,
    [string] $Version,
    [string] $Git,
    [string] $ArchiveBuildId,
    [string] $MainVersion,
    [string] $OriginPackageVersion,
    [string] $DistributionKind,
    [string] $ReusedFileDirectory,
    [switch] $Candidate
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
. (Join-Path $PSScriptRoot 'installed-launcher.ps1')
. (Join-Path $PSScriptRoot 'zip-entry-points.ps1')
. (Join-Path $PSScriptRoot 'package-state.ps1')
if ($Configuration -ne 'Release') { throw 'Shipping targets require the Release configuration.' }
if ($PackageName -notmatch '^Launcher-R([0-9]+\.[0-9]+(?:\.[0-9]+){0,2})-windows-x64$') { throw 'Invalid shipping package name.' }
$displayVersion = $Matches[1]
if (!$MainVersion) { $MainVersion = $displayVersion }
$mainName = "Launcher-R$(Get-LauncherShortVersion $MainVersion).exe"
$executableVersions = [ordered]@{
    $mainName = $MainVersion
    'LauncherDrop.exe' = $DropVersion
    'LauncherSvgExtractor.exe' = $ExtractorVersion
    'LauncherIconBrowser.exe' = $IconBrowserVersion
    'Launcher Setup.exe' = $SetupVersion
}
$build = [IO.Path]::GetFullPath($BuildDirectory).TrimEnd('\', '/')
if (!(Test-Path -LiteralPath (Join-Path $build 'CMakeCache.txt') -PathType Leaf)) { throw 'BuildDirectory must be a configured CMake build directory.' }
$binaryDirectory = if ($SignedExecutableDirectory) { [IO.Path]::GetFullPath($SignedExecutableDirectory) } else { Join-Path $build $Configuration }
$repository = Split-Path -Parent $PSScriptRoot
if ($ReleasePackage) {
    & $CMake "-DSOURCE_DIR=$repository" "-DRELEASE_VERSION=$Version" "-DGIT_EXECUTABLE=$Git" -P (Join-Path $PSScriptRoot 'verify-release.cmake')
    if ($LASTEXITCODE -ne 0) { throw 'Public-release prerequisites were not satisfied.' }
    $releaseVersion = [Version]::Parse($Version)
    $verifiedLabel = if ($releaseVersion.Revision -ge 0) { $Version } else { Get-LauncherShortVersion $releaseVersion }
    if ($displayVersion -cne $verifiedLabel) { throw 'Package name does not match the verified release version.' }
}
$output = Join-Path $build ('shipping\' + $Configuration)
$stage = Join-Path $output $PackageName
$archive = Join-Path $output ($PackageName + '.zip')

function Get-ShippingExecutableSource([string] $Name) {
    $sourceName = if ($Name -ceq $mainName) { 'Launcher.exe' } else { $Name }
    if ($ReusedFileDirectory) {
        $reused = Join-Path $ReusedFileDirectory $sourceName
        if (Test-Path -LiteralPath $reused -PathType Leaf) { return $reused }
    }
    return Join-Path $binaryDirectory $sourceName
}

function Test-ShippingExecutableReuse([string] $Path) {
    return $ReusedFileDirectory -and
        [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($Path)) -ieq [IO.Path]::GetFullPath($ReusedFileDirectory).TrimEnd('\', '/')
}

function Assert-ShippingExecutable([string] $File, [string] $VersionLabel, [bool] $Reused) {
    Assert-LauncherNormalBuild $File
    $metadata = [Diagnostics.FileVersionInfo]::GetVersionInfo($File)
    if ($metadata.IsDebug) { throw "Debug executable cannot be shipped: $File" }
    $expected = [version]$VersionLabel
    $fixed = [version]::new($expected.Major, $expected.Minor, [Math]::Max(0, $expected.Build), [Math]::Max(0, $expected.Revision))
    if ($metadata.FileVersion -cne $VersionLabel -or (Get-LauncherExactVersion $metadata -RequireFixed) -ne $fixed) {
        throw "Executable file version does not match its selected version ($VersionLabel): $File"
    }
    $origin = [version]::new($metadata.ProductMajorPart, $metadata.ProductMinorPart, $metadata.ProductBuildPart, $metadata.ProductPrivatePart)
    if ($OriginPackageVersion) {
        if ($metadata.ProductVersion -cnotin @($origin.ToString(), $origin.ToString(2)) -or
            (!$Reused -and ($metadata.ProductVersion -cne $OriginPackageVersion -or $origin -ne [version]$OriginPackageVersion)) -or
            ($Reused -and $origin -gt [version]$OriginPackageVersion)) {
            throw "Executable origin does not match its selected package: $File"
        }
    } elseif ($metadata.ProductVersion -cne "$($expected.Major).$($expected.Minor)" -or
        $origin -ne [version]::new($expected.Major, $expected.Minor, 0, 0)) {
        throw "Executable product version does not match its selected series: $File"
    }
    if ($metadata.Comments -cnotin @('Launcher distribution: Prerelease', 'Launcher distribution: Beta', 'Launcher distribution: Release', 'Launcher distribution: Special')) {
        throw "Executable distribution kind is missing or invalid: $File"
    }
    if ($ReleasePackage) {
        if ($metadata.IsPreRelease -or $metadata.Comments -cne 'Launcher distribution: Release') {
            throw "Executable does not match the verified release version: $File"
        }
    } elseif ($metadata.Comments -ceq 'Launcher distribution: Release') {
        throw 'Final-release executables require the explicit release package gates.'
    }
    if ($DistributionKind -and $metadata.Comments -cne "Launcher distribution: $DistributionKind") { throw "Executable belongs to another distribution: $File" }
    if ($SignedExecutableDirectory) {
        $signature = Get-AuthenticodeSignature -LiteralPath $File
        if ($signature.Status -ne 'Valid') { throw "Shipping executable signature is $($signature.Status): $File" }
    }
    return $metadata.Comments
}

function Assert-NoReparseAncestors([string] $Path) {
    $current = [IO.Path]::GetFullPath($Path)
    while ($current) {
        $entry = Get-Item -LiteralPath $current -Force -ErrorAction SilentlyContinue
        if ($entry -and ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Shipping paths must not cross a reparse point: $current" }
        $current = [IO.Path]::GetDirectoryName($current)
    }
}

function Get-ShippingFiles([string] $Directory) {
    Assert-NoReparseAncestors $Directory
    $pending = [Collections.Generic.Stack[string]]::new()
    $pending.Push($Directory)
    while ($pending.Count) {
        foreach ($entry in Get-ChildItem -LiteralPath $pending.Pop() -Force) {
            if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Shipping folder contains a reparse point: $($entry.FullName)" }
            if ($entry.PSIsContainer) { $pending.Push($entry.FullName) }
            else { $entry }
        }
    }
}

function Remove-OwnedStage([string] $Directory) {
    $full = [IO.Path]::GetFullPath($Directory).TrimEnd('\', '/')
    $parent = [IO.Path]::GetDirectoryName($full)
    $leaf = [IO.Path]::GetFileName($full)
    if ($parent -ne $output -or ($leaf -ne $PackageName -and $leaf -notmatch '^\.stage-[0-9a-f]{32}$')) {
        throw "Refusing to remove a directory outside this build's shipping stage: $full"
    }
    if (Test-Path -LiteralPath $full) {
        $null = @(Get-ShippingFiles $full)
        Remove-Item -LiteralPath $full -Recurse -Force
    }
}

function Assert-CleanPayload([string] $Directory) {
    $files = @(Get-ShippingFiles $Directory)
    foreach ($entry in $files) {
        if ($entry.Name -like '*.runtime.toml' -or $entry.Extension -in @('.log', '.pdb') -or
            ($entry.DirectoryName -eq $Directory -and $entry.Name -eq 'Launcher.toml')) {
            throw "Personal settings or build artifacts cannot be shipped: $($entry.FullName)"
        }
    }
    if (Test-Path -LiteralPath (Join-Path $Directory 'Launcher.exe')) { throw 'The portable package must not contain a Launcher.exe alias.' }
    $required = @($mainName, 'LauncherDrop.exe', 'LauncherSvgExtractor.exe', 'LauncherIconBrowser.exe', 'Launcher.default.toml', 'Launcher.installed.default.toml', 'README.txt', 'LICENSE.txt', 'THIRD-PARTY-NOTICES.txt',
        'Launcher Setup.exe', 'Install.cmd', 'Install.ps1', 'Discovery.ps1', 'Presentation.ps1', 'Deployment.ps1', 'Lifecycle.ps1', 'Processes.ps1', 'Worker.ps1', 'PortableProfile.ps1', 'WindowTextQuery.cs',
        'Maintenance.ps1', 'Uninstall.cmd', 'Registration.ps1',
        'docs\Launcher.md', 'docs\LauncherDrop.md', 'docs\Installer.md', 'docs\SvgExtractor.md', 'docs\advanced-icon-catalog.md',
        'docs\Launcher.html', 'docs\LauncherDrop.html', 'docs\Installer.html', 'docs\SvgExtractor.html', 'docs\advanced-icon-catalog.html', 'docs\FileLocations.html',
        'docs\Configuration.html', 'docs\LaunchTargets.html', 'docs\Appearance.html',
        'examples\basic_colors.toml', 'examples\extra_colors.toml', 'examples\colors-light.toml', 'examples\colors-dark.toml',
        'examples\demo_many_colors.toml', 'examples\demo_many_colors.cmd', 'resources\many-colors.svg')
    $iconFiles = @('examples\Icons\many-colors.svg', 'examples\Icons\desktop.ini', 'examples\Icons\folder-icons.ico')
    $required += $iconFiles
    $packingFiles = @('Launcher.payload.sha256')
    if ($PackingListSignerSha256) { $packingFiles += 'Launcher.payload.p7s' }
    $required += $packingFiles
    if ($OriginPackageVersion) {
        $required += 'Launcher.package.json'
        $manifest = Get-Content -LiteralPath (Join-Path $Directory 'Launcher.package.json') -Raw | ConvertFrom-Json
        if ($manifest.SchemaVersion -ne 1 -or $manifest.Package -cne 'launcher' -or $manifest.Version -cne $OriginPackageVersion -or
            $manifest.Executable -cne $mainName -or $manifest.Distribution -cne $DistributionKind -or
            $manifest.Build -cnotmatch '\A[a-z0-9][a-z0-9_-]{0,63}\z' -or ($ArchiveBuildId -and $manifest.Build -cne $ArchiveBuildId)) {
            throw 'The package identity manifest disagrees with the selected package.'
        }
    }
    if ($ArchiveBuildId) {
        $required += @('ArchiveRecovery.ps1', 'ArchiveRestoreJournal.ps1', 'ArchiveSigner.cer', 'Launcher.archive.json')
        $metadata = Get-Content -LiteralPath (Join-Path $Directory 'Launcher.archive.json') -Raw | ConvertFrom-Json
        if ($metadata.SchemaVersion -ne 1 -or $metadata.Package -cne 'launcher' -or $metadata.Build -cne $ArchiveBuildId -or
            $metadata.Platform -cne 'windows-x64' -or $metadata.Version -cne $displayVersion) {
            throw 'The shipping package has the wrong signed archive metadata.'
        }
    }
    foreach ($entry in $files) {
        $relative = $entry.FullName.Substring($Directory.Length + 1)
        if ($relative -cnotin $required) { throw "Unexpected shipping payload file: $relative" }
    }
    foreach ($name in $required) {
        if (!(Test-Path -LiteralPath (Join-Path $Directory $name) -PathType Leaf)) { throw "Shipping payload is missing $name." }
    }
    foreach ($name in $packingFiles) {
        $generated = Join-Path (Join-Path $build $Configuration) $name
        if ((Get-FileHash -LiteralPath (Join-Path $Directory $name)).Hash -cne (Get-FileHash -LiteralPath $generated).Hash) {
            throw "Staged packing list differs from the generated file: $name"
        }
    }
    $list = Join-Path $Directory 'Launcher.payload.sha256'
    if ($PackingListSignerSha256) {
        & (Join-Path $PSScriptRoot 'sign-packing-list.ps1') -Manifest $list `
            -Signature (Join-Path $Directory 'Launcher.payload.p7s') -SignerSha256 $PackingListSignerSha256
    }
    if ((Get-Content -LiteralPath $list -TotalCount 1) -cne 'Launcher Setup payload v1') { throw 'Shipping packing list has the wrong format.' }
    $records = Get-Content -LiteralPath $list | Select-Object -Skip 1
    $expected = @($required | Where-Object { $_ -cmatch '\.(?:exe|ps1|cmd|cs)$' -and $_ -cne 'Launcher Setup.exe' })
    $expected += $iconFiles
    if ($OriginPackageVersion) { $expected += 'Launcher.package.json' }
    if ($ArchiveBuildId) { $expected += @('ArchiveSigner.cer', 'Launcher.archive.json') }
    foreach ($record in $records) {
        if ($record -cnotmatch '\A([0-9a-f]{64}) \*(.+)\z') { throw 'Malformed shipping packing list record.' }
        $hash, $name = $Matches[1], $Matches[2]
        if ($name -cnotin $expected) { throw "Unexpected or repeated shipping packing list member: $name" }
        $expected = @($expected | Where-Object { $_ -cne $name })
        if ((Get-FileHash -LiteralPath (Join-Path $Directory $name)).Hash.ToLowerInvariant() -cne $hash) {
            throw "Shipping file differs from its packing list hash: $name"
        }
    }
    if ($expected.Count) { throw "Shipping packing list is missing: $($expected -join ', ')" }
    foreach ($name in $executableVersions.Keys) {
        $file = Join-Path $Directory $name
        $original = Get-ShippingExecutableSource $name
        if ((Get-FileHash -LiteralPath $file).Hash -cne (Get-FileHash -LiteralPath $original).Hash -or
            (Assert-ShippingExecutable $file $executableVersions[$name] (Test-ShippingExecutableReuse $original)) -cne $distributionComment) {
            throw "Staged executable distribution differs from Launcher: $file"
        }
    }
    if ((Get-FileHash -LiteralPath (Join-Path $Directory 'LICENSE.txt')).Hash -ne (Get-FileHash -LiteralPath $license).Hash) {
        throw 'Staged license does not match the selected source license.'
    }
}

function Get-ZipEntryPointFiles {
    $contents = Get-LauncherZipEntryPointContents -PackageName $PackageName -MainName $mainName
    $encoding = [Text.UTF8Encoding]::new($false)
    $algorithm = [Security.Cryptography.SHA256]::Create()
    try {
        foreach ($name in $contents.Keys) {
            $path = Join-Path $output $name
            Assert-NoReparseAncestors $path
            $entry = Get-Item -LiteralPath $path -Force -ErrorAction Stop
            if ($entry.PSIsContainer) { throw "ZIP entry point must be a regular file: $path" }
            $expected = [BitConverter]::ToString($algorithm.ComputeHash($encoding.GetBytes($contents[$name]))).Replace('-', '')
            $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
            if ($hash -cne $expected) { throw "ZIP entry point is stale or does not match $PackageName`: $path. Stage this package again." }
            [pscustomobject]@{ Path = $path; Name = $name; Length = $entry.Length; Hash = $hash }
        }
    } finally { $algorithm.Dispose() }
}

function Assert-ArchiveFiles([string] $Path, $Expected) {
    $zip = [IO.Compression.ZipFile]::OpenRead($Path)
    $algorithm = [Security.Cryptography.SHA256]::Create()
    try {
        $names = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        $count = 0
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName
            if (!$names.Add($name)) { throw "Duplicate generated ZIP entry: $name" }
            if ($name -ceq ($PackageName + '/')) { continue }
            if (!$Expected.ContainsKey($name)) { throw "Unexpected generated ZIP entry: $name" }
            $expectedFile = $Expected[$name]
            if ($entry.Length -ne $expectedFile.Length) { throw "Generated ZIP file length differs: $name" }
            $stream = $entry.Open()
            try { $hash = [BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-', '') }
            finally { $stream.Dispose() }
            if ($hash -cne $expectedFile.Hash) { throw "File changed while creating the ZIP: $name" }
            $count++
        }
        if (!$names.Contains($PackageName + '/') -or $count -ne $Expected.Count) { throw 'Generated ZIP is missing its payload folder or an expected file.' }
    } finally { $algorithm.Dispose(); $zip.Dispose() }
}

# Validate binaries before replacing any prior stage, including instrumentation
# recorded from compiler/linker flags rather than just the CMake scenario option.
$distributionComment = ''
foreach ($name in $executableVersions.Keys) {
    $file = Get-ShippingExecutableSource $name
    $kind = Assert-ShippingExecutable $file $executableVersions[$name] (Test-ShippingExecutableReuse $file)
    if ($distributionComment -and $kind -cne $distributionComment) { throw 'Launcher and its companions have different distribution kinds.' }
    $distributionComment = $kind
}
$licenseName = if ($distributionComment -cin @('Launcher distribution: Beta', 'Launcher distribution: Release')) { 'Release.txt' } else { 'Prerelease.txt' }
if ($licenseName -ceq 'Release.txt' -and !$PackingListSignerSha256) {
    throw 'Beta and Release packages require a signed Setup packing list.'
}
$license = Join-Path $repository ('licenses\' + $licenseName)
Assert-NoReparseAncestors $output
[void][IO.Directory]::CreateDirectory($output)
# Managed candidates can refresh their local staging. Handoff records bind
# the exact bytes that are copied out of the build tree.
$immutable = !$Candidate -and ($ReleasePackage -or ([Version]$displayVersion).Revision -gt 0 -or
    $distributionComment -ceq 'Launcher distribution: Special')
if ($immutable -and (Test-Path -LiteralPath $archive)) {
    throw "This distribution archive already exists and will not be replaced: $archive. Run the package driver to reserve another output."
}

if ($Action -eq 'Stage') {
    $fresh = Join-Path $output ('.stage-' + [Guid]::NewGuid().ToString('N'))
    try {
        & $CMake --install $build --config $Configuration --prefix $fresh
        if ($LASTEXITCODE -ne 0) { throw 'Staging the explicit CMake install payload failed.' }
        Assert-CleanPayload $fresh
        foreach ($name in $executableVersions.Keys) {
            $sourceName = $name
            if ($name -ceq $mainName) { $sourceName = 'Launcher.exe' }
            $source = Join-Path $binaryDirectory $sourceName
            if ((Get-FileHash -LiteralPath (Join-Path $fresh $name)).Hash -ne (Get-FileHash -LiteralPath $source).Hash) {
                throw "Staged executable differs from the build: $name"
            }
        }
        Remove-OwnedStage $stage
        Move-Item -LiteralPath $fresh -Destination $stage
        Write-LauncherZipEntryPoints -OutputDirectory $output -PackageName $PackageName -MainName $mainName
        $null = @(Get-ZipEntryPointFiles)
        Write-Output "Extracted-download stage: $stage"
    } finally { Remove-OwnedStage $fresh }
} else {
    Assert-CleanPayload $stage
    # These files are shared by local stages. Never zip a wrapper left pointing
    # at another version, and never enumerate the surrounding shipping folder.
    $entryPoints = @(Get-ZipEntryPointFiles)
    $payloadFiles = @(Get-ShippingFiles $stage)
    $expected = [Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    foreach ($file in $entryPoints) { $expected.Add($file.Name, $file) }
    foreach ($file in $payloadFiles) {
        $relative = $PackageName + '/' + $file.FullName.Substring($stage.Length + 1).Replace('\', '/')
        $expected.Add($relative, [pscustomobject]@{
            Path = $file.FullName; Length = $file.Length; Hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        })
    }
    Assert-NoReparseAncestors $archive
    if (Test-Path -LiteralPath $archive -PathType Container) { throw 'The ZIP output path is a directory.' }
    $temporary = Join-Path $output ('.archive-' + [Guid]::NewGuid().ToString('N') + '.zip')
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [AppContext]::SetSwitch('Switch.System.IO.Compression.ZipFile.UseBackslash', $false)
        $zip = [IO.Compression.ZipFile]::Open($temporary, [IO.Compression.ZipArchiveMode]::Create)
        try {
            [void]$zip.CreateEntry($PackageName + '/')
            foreach ($name in $expected.Keys) {
                [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $expected[$name].Path, $name, [IO.Compression.CompressionLevel]::Optimal)
            }
        } finally { $zip.Dispose() }
        Assert-ArchiveFiles $temporary $expected
        if (Test-Path -LiteralPath $archive) { [IO.File]::Replace($temporary, $archive, [NullString]::Value) }
        else { [IO.File]::Move($temporary, $archive) }
        Write-Output "Download ZIP: $archive"
        Write-Output "SHA-256: $((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash)"
    } finally {
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force }
    }
}
