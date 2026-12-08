# Launcher (development tools) - tools/package-distribution.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Prerelease', 'Beta', 'Release')][string] $Kind,
    [string] $SourceDirectory = (Split-Path -Parent $PSScriptRoot),
    [Parameter(Mandatory)][string] $CallingBuildDirectory,
    [string] $CMake = 'cmake',
    [string] $CTest,
    [string] $Git = 'git',
    [ValidateSet('Prerelease', 'Special')][string] $DistributionKind = 'Prerelease',
    [string] $StateDirectory
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
. (Join-Path $PSScriptRoot 'package-state.ps1')
$CMake = (Get-Command $CMake -ErrorAction Stop).Source
$Git = (Get-Command $Git -ErrorAction Stop).Source
$actualKind = $DistributionKind
if ($Kind -eq 'Beta') { $actualKind = 'Beta' }

function Invoke-PackageTool([string] $Program, [string[]] $Arguments) {
    $previousTemp = $env:TEMP, $env:TMP, $env:TMPDIR
    try {
        & (Join-Path $PSScriptRoot 'set-build-temp.ps1') -SourceDirectory $source
        & $Program @Arguments
        if ($LASTEXITCODE -ne 0) { throw "Package command failed ($LASTEXITCODE): $Program $($Arguments -join ' ')" }
    } finally {
        $env:TEMP, $env:TMP, $env:TMPDIR = $previousTemp
    }
}

$source = [IO.Path]::GetFullPath($SourceDirectory).TrimEnd('\', '/')
$callingBuild = [IO.Path]::GetFullPath($CallingBuildDirectory).TrimEnd('\', '/')
$cacheFile = Join-Path $callingBuild 'CMakeCache.txt'
if (!(Test-Path -LiteralPath $cacheFile -PathType Leaf)) { throw 'CallingBuildDirectory must be a configured CMake build tree.' }
$cache = @{}
foreach ($line in Get-Content -LiteralPath $cacheFile) {
    if ($line -match '^([^#/:][^:]*):[^=]+=(.*)$') { $cache[$Matches[1]] = $Matches[2] }
}
if (!$cache.ContainsKey('CMAKE_HOME_DIRECTORY') -or [IO.Path]::GetFullPath($cache.CMAKE_HOME_DIRECTORY).TrimEnd('\', '/') -ne $source) {
    throw 'The calling build tree belongs to another source directory.'
}
if ($cache.LAUNCHER_VERSION_TEST_HOOKS -eq 'ON' -or ($cache.ContainsKey('LAUNCHER_BUILD_INSTRUMENTATION') -and $cache.LAUNCHER_BUILD_INSTRUMENTATION)) {
    throw 'Instrumented build trees cannot produce distributions.'
}
$cmakeText = Get-Content -LiteralPath (Join-Path $source 'CMakeLists.txt') -Raw
if ($cmakeText -notmatch '(?m)^project\(Launcher VERSION ([0-9]+\.[0-9]+\.[0-9]+)\s') { throw 'Cannot read the three-part source version.' }
$version = $Matches[1]
$manifest = Get-Content -LiteralPath (Join-Path $source 'vcpkg.json') -Raw | ConvertFrom-Json
if ($manifest.'version-semver' -cne $version) { throw 'CMake and vcpkg source versions disagree.' }
$commit = (& $Git -C $source rev-parse --verify HEAD | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or $commit -notmatch '^[0-9a-f]{40,64}$') { throw 'Packaging requires an identifiable Git commit.' }
if ($Kind -eq 'Release') {
    Invoke-PackageTool $CMake @("-DSOURCE_DIR=$source", "-DRELEASE_VERSION=$version", "-DGIT_EXECUTABLE=$Git", '-P', (Join-Path $PSScriptRoot 'verify-release.cmake'))
    $actualKind = 'Release'
}
$buildTesting = 'OFF'
if ($actualKind -eq 'Beta') {
    if (!$CTest) { $CTest = Join-Path (Split-Path -Parent $CMake) 'ctest.exe' }
    $CTest = (Get-Command $CTest -ErrorAction Stop).Source
    $features = @($cache['VCPKG_MANIFEST_FEATURES'] -split ';' | Where-Object { $_ })
    if ($features -notcontains 'tests') { $features += 'tests' }
    $cache.VCPKG_MANIFEST_FEATURES = $features -join ';'
    $buildTesting = 'ON'
}
if (!$StateDirectory) {
    $common = (& $Git -C $source rev-parse --path-format=absolute --git-common-dir | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or !$common) { throw 'Cannot locate the durable Git package state directory.' }
    $StateDirectory = Join-Path $common 'launcher-packages'
}
$stateLock = Open-LauncherPackageState $StateDirectory
$candidate = $null
$candidatePath = $null
try {
    $revision = if ($actualKind -in @('Prerelease', 'Beta')) {
        Get-LauncherNextPackageRevision (Get-LauncherVersionReceipts $StateDirectory $version)
    } else { 0 }
    $candidate = [ordered]@{
        Schema = 1; Status = 'Building'; Version = "$version.$revision"
        Kind = $actualKind; Commit = $commit; StateDirectory = [IO.Path]::GetFullPath($StateDirectory)
        BuildDirectory = ''; Archive = ''; Sha256 = ''; ExecutableSha256 = ''
    }
    # In signed mode Setup is bound to the packing-list signer rather than to this package.
    $setupVersion = if ($cache['LAUNCHER_SIGN_PACKING_LIST_SCRIPT']) { $cache.LAUNCHER_SETUP_VERSION }
        else { New-LauncherSetupVersion $StateDirectory ([version]$cache.LAUNCHER_SETUP_VERSION) }
    $candidate.SetupVersion = $setupVersion
    $candidate.DropVersion = $cache.LAUNCHER_DROP_VERSION
    $candidate.ExtractorVersion = $cache.LAUNCHER_EXTRACTOR_VERSION
    $candidate.IconBrowserVersion = $cache.LAUNCHER_ICON_BROWSER_VERSION
    $display = "$(([Version]$version).Major).$(([Version]$version).Minor)"
    if ($revision -gt 0) { $display = "$version.$revision" }
    elseif (([Version]$version).Build -ne 0) { $display += ".$(([Version]$version).Build)" }
    $buildName = "$actualKind-$display"
    $build = Join-Path $source ('build\packages\' + $buildName)
    $output = Join-Path $build 'shipping\Release'
    $stage = Join-Path $output "Launcher-R$display-windows-x64"
    $archive = "$stage.zip"
    $candidate.BuildDirectory = $build
    $candidatePath = "$stage.handoff.json"
    [void][IO.Directory]::CreateDirectory($output)
    Write-LauncherPackageReceipt $candidatePath $candidate -Create:(!(Test-Path -LiteralPath $candidatePath))
    Write-Output "Preparing $actualKind $($candidate.Version); no number is issued during the build."
    $arguments = @('-S', $source, '-B', $build, '-G', 'Ninja Multi-Config', '-DCMAKE_CONFIGURATION_TYPES=Release', '-DCMAKE_DEFAULT_BUILD_TYPE=Release',
        "-DBUILD_TESTING=$buildTesting", "-DLAUNCHER_PACKAGE_REVISION=$revision", "-DLAUNCHER_SETUP_VERSION=$setupVersion",
        '-DLAUNCHER_PACKAGE_CANDIDATE=ON',
        '-DLAUNCHER_BUILD_INSTRUMENTATION=', '-DLAUNCHER_VERSION_TEST_HOOKS=OFF')
    foreach ($name in @('CMAKE_CXX_COMPILER', 'CMAKE_MAKE_PROGRAM', 'CMAKE_TOOLCHAIN_FILE', 'VCPKG_TARGET_TRIPLET', 'VCPKG_HOST_TRIPLET',
        'VCPKG_INSTALLED_DIR', 'VCPKG_EXECUTABLE', 'VCPKG_MANIFEST_FEATURES', 'LAUNCHER_USE_STD_MODULE',
        'LAUNCHER_UPDATER_INFO_URL', 'LAUNCHER_UPDATER_SETUP_URL', 'LAUNCHER_UPDATER_SIGNER_SHA256',
        'LAUNCHER_UPDATER_BOOTSTRAP_MANIFEST_URL', 'LAUNCHER_UPDATER_BOOTSTRAP_SIGNING_CERTIFICATE',
        'LAUNCHER_ARCHIVE_SIGNING_CERTIFICATE', 'LAUNCHER_ARCHIVE_ADDITIONAL_SIGNING_CERTIFICATE',
        'LAUNCHER_DROP_VERSION', 'LAUNCHER_EXTRACTOR_VERSION', 'LAUNCHER_ICON_BROWSER_VERSION',
        'LAUNCHER_SIGN_EXE_SCRIPT', 'LAUNCHER_SIGNED_EXE_DIRECTORY',
        'LAUNCHER_SIGN_PACKING_LIST_SCRIPT', 'LAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE')) {
        if ($cache.ContainsKey($name) -and $cache[$name]) { $arguments += "-D$name=$($cache[$name])" }
    }
    $arguments += "-DLAUNCHER_DISTRIBUTION_KIND=$actualKind"
    Invoke-PackageTool $CMake $arguments
    $buildArguments = @('--build', $build, '--config', 'Release', '--target')
    # Build once so CTest exercises the same stamped binaries that go in the ZIP.
    if ($actualKind -eq 'Beta') { $buildArguments += 'all' }
    Invoke-PackageTool $CMake ($buildArguments + 'LauncherShippingCheck')
    if ($actualKind -eq 'Beta') {
        Invoke-PackageTool $CTest @('--test-dir', $build, '-C', 'Release', '--output-on-failure', '--no-tests=error')
    }
    if (!(Test-Path -LiteralPath $archive -PathType Leaf)) { throw "Checked package archive is missing: $archive" }
    $candidate.Status = 'Checked'
    $candidate.Archive = $archive
    $candidate.Sha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
    $candidate.ExecutableSha256 = (Get-FileHash -LiteralPath (Join-Path $stage "Launcher-R$display.exe") -Algorithm SHA256).Hash
    $candidate.CompletedUtc = [DateTime]::UtcNow.ToString('o')
    Write-LauncherPackageReceipt $candidatePath $candidate
    Write-Output "Checked $actualKind ZIP: $archive"
    Write-Output "SHA-256: $($candidate.Sha256)"
    Write-Output "Handoff record: $candidatePath"
} catch {
    if ($candidatePath -and (Test-Path -LiteralPath $candidatePath)) {
        $candidate.Status = 'Failed'
        $candidate.Failure = $_.Exception.Message
        try { Write-LauncherPackageReceipt $candidatePath $candidate } catch { Write-Warning "Could not update the candidate record: $_" }
    }
    throw
} finally { $stateLock.Dispose() }
