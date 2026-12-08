# Launcher (testing) - tests/package-workflow.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [string] $OutputDirectory = (Join-Path ([IO.Path]::GetTempPath()) ('Launcher-package-tests-' + [Guid]::NewGuid().ToString('N'))),
    [Parameter(Mandatory)][string] $CMake
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
$repository = Split-Path -Parent $PSScriptRoot
. (Join-Path $repository 'tools\file-version-state.ps1')
$script:checks = 0
function Check([bool] $Condition, [string] $Message) {
    if (!$Condition) { throw $Message }
    $script:checks++
}
function Invoke-FixtureGit([string[]] $Arguments) {
    & git.exe -C $fixture @Arguments
    if ($LASTEXITCODE -ne 0) { throw 'Fixture Git operation failed.' }
}

$root = [IO.Path]::GetFullPath($OutputDirectory)
[void][IO.Directory]::CreateDirectory($root)
$state = Join-Path $root 'state'
$held = Open-LauncherPackageState $state
try {
    $blocked = $false
    try { $other = Open-LauncherPackageState $state; $other.Dispose() } catch { $blocked = $_.Exception.Message -like '*state lock*' }
    Check $blocked 'Concurrent packaging must fail before reserving another number.'
    $dogfood = Get-LauncherVersionReceipts $state '1.2.0'
    Set-LauncherPackageHighWater $dogfood 56
    Check ((Get-LauncherNextPackageRevision $dogfood) -eq 57 -and
        (Get-LauncherNextPackageRevision $dogfood) -eq 57) 'Repeated in-tree builds must get the same pending number.'
} finally { $held.Dispose() }

$candidateExe = Join-Path $root 'tested.exe'
$issuedExe = Join-Path $root 'installed.exe'
[IO.File]::WriteAllText($candidateExe, 'original tested bytes')
$hash = (Get-FileHash -LiteralPath $candidateExe -Algorithm SHA256).Hash
$failed = $false
try { Publish-LauncherHandoff $state ([version]'1.2.0.57') $candidateExe (Join-Path $root 'absent\file.exe') $hash }
catch { $failed = $true }
Check ($failed -and (Get-LauncherNextPackageRevision $dogfood) -eq 57) 'A failed copy must leave the number pending.'
Publish-LauncherHandoff $state ([version]'1.2.0.57') $candidateExe $issuedExe $hash
Publish-LauncherHandoff $state ([version]'1.2.0.57') $candidateExe $issuedExe $hash
Check ((Get-LauncherNextPackageRevision $dogfood) -eq 58 -and (Get-FileHash -LiteralPath $issuedExe).Hash -ceq $hash) 'A successful handoff must advance exactly once and preserve the tested bytes.'
$rejected = $false
try { Publish-LauncherHandoff $state ([version]'1.2.0.57') $candidateExe $issuedExe ('B' * 64) }
catch { $rejected = $_.Exception.Message -like '*already been issued*' }
Check $rejected 'A handoff must reject new bytes under an issued number.'
$counter = Join-Path $dogfood 'counter.json'
$receipt = Join-Path $dogfood 'prerelease-57.json'
Remove-Item -LiteralPath $counter
Check ((Get-LauncherNextPackageRevision $dogfood) -eq 58) 'The handoff receipt prevents reuse if the high-water counter is lost.'
Set-LauncherPackageHighWater $dogfood 57
Remove-Item -LiteralPath $receipt
Check ((Get-LauncherNextPackageRevision $dogfood) -eq 58) 'The high-water counter prevents reuse if a handoff receipt is lost.'

$lock = Open-LauncherPackageState $state
try {
    $fileContext = Get-LauncherFileContext $state
    Check ($fileContext.Prefix -eq 0) 'An existing ledger must retain its unprefixed context.'
    Check ((Get-LauncherFileRevision $state Main ([version]'1.2.0.0') $fileContext) -ceq '1.2.0.58') 'File numbering must continue beyond legacy issues.'
    Check ((Get-LauncherFileRevision $state Extractor ([version]'1.1.0.42') $fileContext) -ceq '1.1.0.43') 'Migration cannot reuse a historical companion version that predates the ledger.'
} finally { $lock.Dispose() }
$assigned = Join-Path $root 'assigned'
$lock = Open-LauncherPackageState $assigned
try {
    $fileContext = Get-LauncherFileContext $assigned 640 99
    Check ((Get-LauncherFileRevision $assigned Drop ([version]'1.2.0.0') $fileContext) -ceq '1.64099.0.0') 'Assigned prefixes and variations must fit in VERSIONINFO.'
    Check ((Get-LauncherFileContext $assigned).Variation -eq 99) 'Reopening a context must preserve its variation.'
} finally { $lock.Dispose() }
$random = Join-Path $root 'random'
$lock = Open-LauncherPackageState $random
try {
    $randomContext = Get-LauncherFileContext $random
    Check ($randomContext.Prefix -in 1..300 -and (Get-LauncherFileContext $random).Prefix -eq $randomContext.Prefix) 'Random contexts must persist a prefix in the allocation pool.'
} finally { $lock.Dispose() }
$drop = [version]'1.64099.0.0'
$issuedDrop = Join-Path $root 'exported-drop.exe'
$failed = $false
try { Publish-LauncherNumberedFile $assigned Drop $drop $candidateExe (Join-Path $root 'absent\drop.exe') $hash }
catch { $failed = $true }
Check ($failed -and (Get-LauncherFileRevision $assigned Drop $drop $fileContext) -ceq "$drop") 'A failed export must leave the companion number pending.'
Publish-LauncherNumberedFile $assigned Drop $drop $candidateExe $issuedDrop $hash
Publish-LauncherNumberedFile $assigned Drop $drop $candidateExe $issuedDrop $hash
Check ((Get-LauncherIssuedFile $assigned Drop $drop).Sha256 -ceq $hash -and (Get-LauncherFileRevision $assigned Drop $drop $fileContext) -ceq '1.64099.0.1' -and
    (Get-LauncherFileRevision $assigned IconBrowser $drop $fileContext) -ceq "$drop") 'Retrying a Drop export must leave only Drop advanced.'
$altered = Join-Path $root 'altered.exe'
[IO.File]::WriteAllText($altered, 'changed bytes')
$rejected = $false
try { Publish-LauncherNumberedFile $assigned Drop $drop $altered (Join-Path $root 'altered-export.exe') (Get-FileHash -LiteralPath $altered).Hash }
catch { $rejected = $_.Exception.Message -like '*already been issued*' }
Check $rejected 'Companion handoff must reject a version that identifies different bytes.'

$fixture = Join-Path $root 'source'
$callingBuild = Join-Path $fixture 'build\calling'
[void][IO.Directory]::CreateDirectory($callingBuild)
Set-Content -LiteralPath (Join-Path $fixture 'CMakeLists.txt') -Value 'project(Launcher VERSION 1.1.0 LANGUAGES NONE)'
Set-Content -LiteralPath (Join-Path $fixture 'vcpkg.json') -Value '{"version-semver":"1.1.0"}'
Set-Content -LiteralPath (Join-Path $callingBuild 'CMakeCache.txt') -Value @("CMAKE_HOME_DIRECTORY:INTERNAL=$fixture",
    'LAUNCHER_VERSION_TEST_HOOKS:BOOL=OFF', 'LAUNCHER_BUILD_INSTRUMENTATION:STRING=', 'VCPKG_MANIFEST_FEATURES:STRING=extra',
    'LAUNCHER_SETUP_VERSION:STRING=1.5.0.10', 'LAUNCHER_DROP_VERSION:STRING=1.3.0.4', 'LAUNCHER_EXTRACTOR_VERSION:STRING=1.2.0.5',
    'LAUNCHER_ICON_BROWSER_VERSION:STRING=1.0.0.1')
Invoke-FixtureGit @('init', '--quiet')
Invoke-FixtureGit @('config', 'user.name', 'Launcher package test')
Invoke-FixtureGit @('config', 'user.email', 'test@example.invalid')
Invoke-FixtureGit @('config', 'commit.gpgsign', 'false')
Invoke-FixtureGit @('add', 'CMakeLists.txt', 'vcpkg.json')
Invoke-FixtureGit @('commit', '--quiet', '-m', 'fixture')
$fixtureState = Join-Path $fixture '.git\launcher-packages'
$lock = Open-LauncherPackageState $fixtureState
try { $null = Get-LauncherFileContext $fixtureState 0 } finally { $lock.Dispose() }
$mock = Join-Path $root 'mock-cmake.ps1'
[IO.File]::WriteAllText((Join-Path $root 'fixture.cer'), 'Packing-list signer fixture bytes.')
Add-Content -LiteralPath (Join-Path $callingBuild 'CMakeCache.txt') -Value @(
    'LAUNCHER_SIGN_PACKING_LIST_SCRIPT:FILEPATH=fixture-signer.ps1',
    "LAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE:FILEPATH=$root\fixture.cer")
[IO.File]::WriteAllText((Join-Path $root 'real-cmake.txt'), $CMake)
@'
$ErrorActionPreference = 'Stop'
$arguments = @($args)
if ($arguments -ccontains '-P') {
    $binary = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'real-cmake.txt'))
    & $binary @arguments
    return
}
if ($arguments[0] -eq '-S') {
    $build = $arguments[3]
    if ($build -like '*\calling') { throw 'Packaging recursed into its calling Ninja tree.' }
    $revisionArgument = @($arguments | Where-Object { $_ -like '-DLAUNCHER_PACKAGE_REVISION=*' })[0]
    $revision = [int]($revisionArgument -replace '^.*=', '')
    $fixtureRoot = $arguments[1]
    $expectedTemp = Join-Path $fixtureRoot 'build\tmp'
    if ($env:TEMP -ne $expectedTemp -or $env:TMP -ne $expectedTemp -or $env:TMPDIR -ne $expectedTemp -or
        !(Test-Path -LiteralPath $expectedTemp -PathType Container)) {
        throw 'Package tools must inherit a temporary directory inside the source build folder.'
    }
    if ($arguments -cnotcontains '-DLAUNCHER_PACKAGE_CANDIDATE=ON') { throw 'Packaging must build an unissued candidate.' }
    [void][IO.Directory]::CreateDirectory($build)
    Set-Content -LiteralPath (Join-Path $build 'configured.txt') -Value $arguments
    $sourceVersion = [regex]::Match((Get-Content -LiteralPath (Join-Path $fixtureRoot 'CMakeLists.txt') -Raw), 'VERSION ([0-9.]+)').Groups[1].Value
    $parsed = [Version]$sourceVersion
    $display = "$($parsed.Major).$($parsed.Minor)"
    if ($revision -gt 0) { $display = "$sourceVersion.$revision" }
    elseif ($parsed.Build -ne 0) { $display += ".$($parsed.Build)" }
    $release = ($arguments | Where-Object { $_ -like '-DLAUNCHER_RELEASE_VERSION=*' }) -replace '^.*?=', ''
    if ($release) { $display = $release }
    Set-Content -LiteralPath (Join-Path $build 'display.txt') -Value $display
    if (Test-Path -LiteralPath (Join-Path $fixtureRoot 'fail-next')) { throw 'Intentional configure failure.' }
} elseif ($arguments[0] -eq '--build') {
    if ($arguments[-1] -ne 'LauncherShippingCheck') { throw 'Packaging must check the final archive and installer.' }
    $build = $arguments[1]
    $configuration = Get-Content -LiteralPath (Join-Path $build 'configured.txt')
    if ($configuration -contains '-DLAUNCHER_DISTRIBUTION_KIND=Beta' -and $arguments[-2] -cne 'all') {
        throw 'Beta must build its full test suite together with the shipping archive.'
    }
    $display = (Get-Content -LiteralPath (Join-Path $build 'display.txt') -Raw).Trim()
    $output = Join-Path $build 'shipping\Release'
    [void][IO.Directory]::CreateDirectory($output)
    $stage = Join-Path $output "Launcher-R$display-windows-x64"
    [void][IO.Directory]::CreateDirectory($stage)
    $files = [ordered]@{ MAIN_FILE = 'Launcher.exe'; DROP = 'LauncherDrop.exe'; EXTRACTOR = 'LauncherSvgExtractor.exe'; ICON_BROWSER = 'LauncherIconBrowser.exe'; SETUP = 'Launcher Setup.exe' }
    $reused = ($configuration | Where-Object { $_ -like '-DLAUNCHER_REUSED_FILE_DIRECTORY=*' }) -replace '^.*?=', ''
    foreach ($component in $files.Keys) {
        $option = ($configuration | Where-Object { $_ -like "-DLAUNCHER_${component}_VERSION=*" }) -replace '^.*?=', ''
        if (!$option) { throw "Missing $component version." }
        $original = Join-Path $reused $files[$component]
        $name = if ($component -ceq 'MAIN_FILE') {
            $fileVersion = [version]$option
            $parts = if ($fileVersion.Revision) { 4 } elseif ($fileVersion.Build) { 3 } else { 2 }
            'Launcher-R' + $fileVersion.ToString($parts) + '.exe'
        } else { $files[$component] }
        $file = Join-Path $stage $name
        if ([IO.File]::Exists($original)) { [IO.File]::Copy($original, $file, $true) }
        else { Set-Content -LiteralPath $file -Value "$component $option origin $display" }
    }
    Set-Content -LiteralPath "$stage.zip" -Value "unique package $display"
} else { throw 'Unexpected packaging command.' }
$global:LASTEXITCODE = 0
'@ | Set-Content -LiteralPath $mock
$driver = Join-Path $repository 'tools\package-distribution.ps1'
$callerTemp = $env:TEMP, $env:TMP, $env:TMPDIR -join "`n"
& $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock
Check (($env:TEMP, $env:TMP, $env:TMPDIR -join "`n") -ceq $callerTemp) 'Packaging must restore the caller temporary directory after success.'
$durable = Join-Path $fixture '.git\launcher-packages\1.1.0'
$receipts = Get-LauncherVersionReceipts (Split-Path -Parent $durable) '1.1.0'
$firstPath = Join-Path $fixture 'build\packages\Prerelease-1.1.0.1\shipping\Release\Launcher-R1.1.0.1-windows-x64.handoff.json'
$first = Get-Content -LiteralPath $firstPath -Raw | ConvertFrom-Json
Check ($first.Status -eq 'Checked' -and $first.Version -eq '1.1.0.1' -and (Get-LauncherNextPackageRevision $receipts) -eq 1) 'A checked package in the build tree must leave its number pending.'
Check ($first.Sha256 -ceq (Get-FileHash -LiteralPath $first.Archive -Algorithm SHA256).Hash) 'A checked candidate must identify its exact archive bytes.'
Check ($first.Files.IconBrowser.Version -ceq '1.0.0.3') 'The receipt must record the Icon Browser version beyond the migration floor.'
$firstHash = $first.Sha256
Set-Content -LiteralPath (Join-Path $fixture 'fail-next') -Value 'fail'
$failed = $false
try { & $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock } catch { $failed = $_.Exception.Message -like '*Intentional configure failure*' }
Check $failed 'An underlying packaging error must propagate.'
Check (($env:TEMP, $env:TMP, $env:TMPDIR -join "`n") -ceq $callerTemp) 'Packaging must restore the caller temporary directory after failure.'
$failure = Get-Content -LiteralPath $firstPath -Raw | ConvertFrom-Json
Check ($failure.Status -eq 'Failed' -and (Get-LauncherNextPackageRevision $receipts) -eq 1) 'A failed build must leave its Launcher number pending.'
Remove-Item -LiteralPath (Join-Path $fixture 'fail-next')
& $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock
$third = Get-Content -LiteralPath $firstPath -Raw | ConvertFrom-Json
Check ($third.Status -eq 'Checked' -and $third.Version -eq '1.1.0.1') 'The retry must use the same Launcher number.'
Check ($first.Files.Setup.Version -ceq '1.5.0.10' -and $failure.Files.Setup.Version -ceq '1.5.0.10' -and $third.Files.Setup.Version -ceq '1.5.0.10') 'Setup keeps its pending number until a handoff, including failed attempts.'
Check ($third.Files.Drop.Version -ceq $first.Files.Drop.Version -and $third.Files.Extractor.Version -ceq $first.Files.Extractor.Version) 'Companions must retain their pending versions while building the package.'
$configured = Get-Content -LiteralPath (Join-Path $third.BuildDirectory 'configured.txt')
foreach ($componentOption in @('-DLAUNCHER_DISTRIBUTION_KIND=Prerelease', '-DLAUNCHER_SETUP_VERSION=1.5.0.10',
        '-DLAUNCHER_DROP_VERSION=1.3.0.4', '-DLAUNCHER_EXTRACTOR_VERSION=1.2.0.5', '-DLAUNCHER_ICON_BROWSER_VERSION=1.0.0.3')) {
    Check ($configured -ccontains $componentOption) "The isolated build did not receive $componentOption."
}
Check ($firstHash -ceq $third.Sha256) 'Unchanged fixture bytes should retain their hash on retry.'
Check ($third.BuildDirectory -eq $first.BuildDirectory -and $third.BuildDirectory -ne $callingBuild) 'Retries must reuse the isolated candidate compilation tree.'
$export = Join-Path $repository 'tools\export-launcher-build.ps1'
$handoff = Join-Path $root 'handoff'
[void][IO.Directory]::CreateDirectory($handoff)
$published = & $export -SourcePath $third.Archive -DestinationDirectory $handoff
$null = & $export -SourcePath $third.Archive -DestinationDirectory $handoff
$issued = Get-Content -LiteralPath (Join-Path $durable 'package-1.json') -Raw | ConvertFrom-Json
Check ($issued.Status -ceq 'Issued' -and $issued.ExecutableSha256 -ceq $third.ExecutableSha256 -and
    $issued.Sha256 -ceq (Get-FileHash -LiteralPath $published -Algorithm SHA256).Hash -and
    (Get-LauncherNextPackageRevision $receipts) -eq 2) 'ZIP handoff must bind both hashes and advance exactly once.'
foreach ($component in $LauncherNumberedFiles.Keys) {
    Check ((Get-LauncherIssuedFile $fixtureState $component ([version]$issued.Files.$component.Version)).Sha256 -ceq
        $issued.Files.$component.Sha256) "The handoff must durably store the checked $component bytes."
}

$mockCTest = Join-Path $root 'mock-ctest.ps1'
@'
$ErrorActionPreference = 'Stop'
if ($args.Count -ne 6 -or $args[0] -cne '--test-dir' -or ($args[2..5] -join ' ') -cne '-C Release --output-on-failure --no-tests=error') {
    throw 'Beta must run unfiltered Release CTest and require discovered tests.'
}
$build = $args[1]
$configuration = Get-Content -LiteralPath (Join-Path $build 'configured.txt')
foreach ($option in @('-DLAUNCHER_DISTRIBUTION_KIND=Beta', '-DBUILD_TESTING=ON', '-DVCPKG_MANIFEST_FEATURES=extra;tests')) {
    if ($configuration -cnotcontains $option) { throw "Missing Beta configuration option: $option" }
}
$display = (Get-Content -LiteralPath (Join-Path $build 'display.txt') -Raw).Trim()
if (!(Test-Path -LiteralPath (Join-Path $build "shipping\Release\Launcher-R$display-windows-x64.zip"))) { throw 'Beta tested before building the candidate.' }
$source = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $build))
$global:LASTEXITCODE = if (Test-Path -LiteralPath (Join-Path $source 'fail-beta')) { 7 } else { 0 }
'@ | Set-Content -LiteralPath $mockCTest
$failed = $false
Set-Content -LiteralPath (Join-Path $fixture 'fail-beta') -Value 'fail'
try { & $driver -Kind Beta -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock -CTest $mockCTest } catch { $failed = $_.Exception.Message -like '*Package command failed (7)*' }
Check $failed 'A failed Beta CTest run must fail the distribution.'
$betaPath = Join-Path $fixture 'build\packages\Beta-1.1.0.2\shipping\Release\Launcher-R1.1.0.2-windows-x64.handoff.json'
$failedBeta = Get-Content -LiteralPath $betaPath -Raw | ConvertFrom-Json
Check ($failedBeta.Status -ceq 'Failed' -and $failedBeta.Kind -ceq 'Beta' -and !$failedBeta.Archive -and
    (Get-LauncherNextPackageRevision $receipts) -eq 2) 'An unverified Beta keeps its number and cannot be handed off.'
$rejected = $false
$failedZip = Join-Path (Split-Path -Parent $betaPath) 'Launcher-R1.1.0.2-windows-x64.zip'
try { $null = & $export -SourcePath $failedZip -DestinationDirectory $handoff }
catch { $rejected = $_.Exception.Message -like 'Package must pass its checks*' }
Check ($rejected -and (Get-LauncherNextPackageRevision $receipts) -eq 2) 'The archive left by a failed Beta test must be blocked at export.'
Remove-Item -LiteralPath (Join-Path $fixture 'fail-beta')
& $driver -Kind Beta -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock -CTest $mockCTest
$beta = Get-Content -LiteralPath $betaPath -Raw | ConvertFrom-Json
Check ($beta.Status -ceq 'Checked' -and $beta.Kind -ceq 'Beta' -and $beta.Version -ceq '1.1.0.2') 'Beta must complete only after full CTest passes.'

# The real release gate must reject this odd development version before any
# release reservation is created. This test never creates or signs a tag.
$rejected = $false
try { & $driver -Kind Release -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $CMake } catch { $rejected = $_.Exception.Message -like '*Package command failed*' }
Check $rejected 'The final package target must enforce the existing release gate.'
Check (@(Get-ChildItem -LiteralPath $durable -Filter 'release-*.json').Count -eq 0) 'A rejected release must not reserve or build a final package.'

& $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock -ReusePackage '1.1.0.1' -Rebuild Drop
$signedPath = Join-Path $fixture 'build\packages\Prerelease-1.1.0.2\shipping\Release\Launcher-R1.1.0.2-windows-x64.handoff.json'
$signedList = Get-Content -LiteralPath $signedPath -Raw | ConvertFrom-Json
Check ($signedList.Files.Setup.Version -ceq $first.Files.Setup.Version -and $signedList.Files.Setup.Sha256 -ceq $first.Files.Setup.Sha256) 'Explicitly reused Setup uses exact issued bytes.'
Check ($signedList.Files.Main.Sha256 -ceq $first.Files.Main.Sha256 -and $signedList.Files.Drop.Version -ceq '1.3.0.5' -and
    $signedList.Files.Drop.Sha256 -cne $first.Files.Drop.Sha256) 'A Drop-only package must preserve the previously issued Launcher bytes.'
$null = & $export -SourcePath $signedList.Archive -DestinationDirectory $handoff
& $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock -ReusePackage '1.1.0.2'
$docPath = Join-Path $fixture 'build\packages\Prerelease-1.1.0.3\shipping\Release\Launcher-R1.1.0.3-windows-x64.handoff.json'
$doc = Get-Content -LiteralPath $docPath -Raw | ConvertFrom-Json
Check ($doc.Version -ceq '1.1.0.3') 'A documentation-only package has an independent package version.'
foreach ($component in $LauncherNumberedFiles.Keys) {
    Check ($doc.Files.$component.Sha256 -ceq $signedList.Files.$component.Sha256) "Documentation changes must reuse the issued $component bytes."
}
$signedConfiguration = Get-Content -LiteralPath (Join-Path $signedList.BuildDirectory 'configured.txt')
Check ($signedConfiguration -ccontains '-DLAUNCHER_SIGN_PACKING_LIST_SCRIPT=fixture-signer.ps1' -and
    $signedConfiguration -ccontains "-DLAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE=$root\fixture.cer") 'The isolated build must receive the packing-list signer settings.'
[IO.File]::WriteAllText((Join-Path $root 'fixture.cer'), 'A different packing-list signer.')
& $driver -Kind Prerelease -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock -ReusePackage '1.1.0.2'
$changedSigner = Get-Content -LiteralPath $docPath -Raw | ConvertFrom-Json
Check ($changedSigner.Files.Setup.Version -cne $doc.Files.Setup.Version -and
    $changedSigner.Files.Main.Sha256 -ceq $doc.Files.Main.Sha256) 'Changing the packing-list certificate must rebuild only Setup.'

Set-Content -LiteralPath (Join-Path $fixture 'CMakeLists.txt') -Value 'project(Launcher VERSION 1.2.3 LANGUAGES NONE)'
Set-Content -LiteralPath (Join-Path $fixture 'vcpkg.json') -Value '{"version-semver":"1.2.3"}'
# Special updates retain their source patch version in the ZIP label.
& $driver -Kind Prerelease -DistributionKind Special -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock
$specialPath = Join-Path $fixture 'build\packages\Special-1.2.3\shipping\Release\Launcher-R1.2.3-windows-x64.handoff.json'
$firstSpecial = Get-Content -LiteralPath $specialPath -Raw | ConvertFrom-Json
Check ($firstSpecial.Version -eq '1.2.3.0' -and $firstSpecial.Kind -eq 'Special') 'Special driver output must keep the patch version and explicit kind.'
Check ((Split-Path -Leaf $firstSpecial.Archive) -eq 'Launcher-R1.2.3-windows-x64.zip') 'A special update filename must use three components.'
$null = & $export -SourcePath $firstSpecial.Archive -DestinationDirectory $handoff
$specialReceipt = Join-Path (Split-Path -Parent $durable) '1.2.3\package-0.json'
Check ((Get-Content -LiteralPath $specialReceipt -Raw | ConvertFrom-Json).Version -ceq '1.2.3.0') 'A special handoff must bind revision zero to its exact bytes.'

$git = (Get-Command git.exe).Source
$keygen = (Get-Command ssh-keygen.exe).Source
$key = Join-Path $root 'tag-signing-key'
$keygenStart = [Diagnostics.ProcessStartInfo]::new($keygen, ('-q -t ed25519 -N "" -f "' + $key + '"'))
$keygenStart.UseShellExecute = $false
$keygenProcess = [Diagnostics.Process]::Start($keygenStart)
try {
    $keygenProcess.WaitForExit()
    if ($keygenProcess.ExitCode) { throw 'Could not generate the disposable Git signing key.' }
} finally { $keygenProcess.Dispose() }
Set-Content -LiteralPath (Join-Path $fixture 'CMakeLists.txt') -Value 'project(Launcher VERSION 1.2.0 LANGUAGES NONE)'
Set-Content -LiteralPath (Join-Path $fixture 'vcpkg.json') -Value '{"version-semver":"1.2.0"}'
Set-Content -LiteralPath (Join-Path $fixture '.gitignore') -Value '/build/'
$licenses = Join-Path $fixture 'licenses'
[void][IO.Directory]::CreateDirectory($licenses)
Set-Content -LiteralPath (Join-Path $licenses 'Release.txt') -Value 'License fixture for verification tests.'
Invoke-FixtureGit @('add', 'CMakeLists.txt', 'vcpkg.json', '.gitignore', 'licenses/Release.txt')
Invoke-FixtureGit @('commit', '--quiet', '-m', 'even series')
$allowed = Join-Path $root 'allowed-signers'
$publicKey = (Get-Content -LiteralPath "$key.pub" -Raw).Trim()
[IO.File]::WriteAllText($allowed, "test@example.invalid $publicKey`n")
Invoke-FixtureGit @('config', 'gpg.format', 'ssh')
Invoke-FixtureGit @('config', 'gpg.ssh.allowedSignersFile', $allowed)
Invoke-FixtureGit @('config', 'user.signingkey', $key)
$verifyRelease = Join-Path $repository 'tools\verify-release.cmake'
foreach ($patch in '1.2.0.3', '1.2.1.0') {
    $null = Invoke-FixtureGit @('tag', '-s', "v$patch", '-m', "Fixture $patch")
    & $CMake "-DSOURCE_DIR=$fixture" "-DRELEASE_VERSION=$patch" "-DGIT_EXECUTABLE=$git" -P $verifyRelease
    Check ($LASTEXITCODE -eq 0) "The exact signed patch tag must work with the unchanged source series: $patch."
    & $driver -Kind Release -PackageVersion $patch -SourceDirectory $fixture -CallingBuildDirectory $callingBuild -CMake $mock
    $receipt = Join-Path $fixture "build\packages\Release-$patch\shipping\Release\Launcher-R$patch-windows-x64.handoff.json"
    $result = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
    Check ($result.Version -ceq $patch -and $result.Status -ceq 'Checked') "The package target must preserve the full signed version: $patch."
}
$null = Invoke-FixtureGit @('tag', '-s', 'v1.2', '-m', 'Historical tag')
& $CMake "-DSOURCE_DIR=$fixture" '-DRELEASE_VERSION=1.2.0.0' "-DGIT_EXECUTABLE=$git" -P $verifyRelease
Check ($LASTEXITCODE -ne 0) 'A short historical version tag cannot authorize a differently named four-part archive.'
& $CMake "-DSOURCE_DIR=$fixture" '-DRELEASE_VERSION=1.2.0.65536' "-DGIT_EXECUTABLE=$git" -P $verifyRelease
Check ($LASTEXITCODE -ne 0) 'Reject a package revision too large for the Windows resource fields.'
[IO.File]::Delete($key)
Write-Output "Package workflow passed: $script:checks checks. Evidence: $root"
