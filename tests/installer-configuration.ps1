# Launcher (testing) - tests/installer-configuration.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#requires -Version 5.1
[CmdletBinding()]
param([string]$InstallerDirectory,
    [string]$OutputDirectory = [IO.Path]::GetTempPath())

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (!$InstallerDirectory) { $InstallerDirectory = Join-Path $PSScriptRoot '..\tools\installer' }
. (Join-Path $InstallerDirectory 'PortableProfile.ps1')
. (Join-Path $InstallerDirectory 'Discovery.ps1')
. (Join-Path $InstallerDirectory 'Registration.ps1')
. (Join-Path $InstallerDirectory 'Worker.ps1')

# Exercise the production completion function with real profile operations and
# isolated paths, without opening the wizard or reading any personal profile.
$tokens = $null; $errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $InstallerDirectory 'Install.ps1'), [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw 'The installer could not be parsed.' }
$completion = $ast.Find({ param($node)
    $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Complete-Installation'
}, $true)
if (!$completion) { throw 'The installer completion function is missing.' }
. ([scriptblock]::Create($completion.Extent.Text))

$script:checks = 0
function Check([bool]$Condition, [string]$Message) { $script:checks++; if (!$Condition) { throw $Message } }
function Text([string]$Path, [string]$Value) {
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Path))
    [IO.File]::WriteAllText($Path, $Value, [Text.UTF8Encoding]::new($false))
}
function Hash([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
function Clear-InstallWorker { }
function Show-WizardPage([int]$Page) { $script:completedPage = $Page }
function Test-RecoveryShortcutAvailable($Request) { $Request.Scope -eq 'AllUsers' }
function Initialize-LauncherTomlFileType { $script:tomlFileTypeInitializations++ }
function Set-LauncherStartupOption {
    param($Discovery, [string]$Destination, [bool]$StartOnSignIn)
    Check ($Destination -eq $script:installRequest.DestinationDirectory) 'Startup used another installation.'
}

$run = Join-Path ([IO.Path]::GetFullPath($OutputDirectory)) ('launcher-configuration-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($run)
$script:progressTimer = [pscustomobject]@{}
$script:progressTimer | Add-Member ScriptMethod Stop { }
$script:cancelButton = [pscustomobject]@{ Enabled = $false }
$script:finishLabel = [pscustomobject]@{ Text = '' }
$script:finishDetails = [pscustomobject]@{ Text = ''; Visible = $false }
$script:recoveryHint = [pscustomobject]@{ Visible = $false }
$script:launchCheck = [pscustomobject]@{ Text = ''; Checked = $true }
$script:startupCheck = [pscustomobject]@{ Checked = $false }
$script:restartQueue = [Collections.Generic.List[object]]::new()
$script:reviewedDiscovery = [pscustomobject]@{}
$result = [pscustomobject]@{ StoppedProcessIds = @(); Deployment = $null }

$installedSource = @'
schema_version = 1
[[tabs]]
name = "Launcher"
items = [
    { label = "Launcher guide", icon = { stock = "information" }, target = '$EXE\docs\Launcher.html' },
    { label = "Setup and maintenance guide", icon = { stock = "document" }, target = '$EXE\docs\Installer.html' },
]
[[tabs]]
name = "Examples"
items = [
    { label = "Try the many-colors demo", icon = { stock = "image" }, target = '$SELF', arguments = '"$USERDATA\Demos\demo_many_colors.toml"' },
    { kind = "edit", label = "Read the color demo configuration", icon = { file = '%SystemRoot%\System32\imageres.dll', index = 62 }, target = '$EXE\examples\demo_many_colors.toml' },
]
'@
$installedSource = ConvertTo-LauncherInstalledStarterText -Text $installedSource
$legacyStockSource = @'
schema_version = 1
# Keep this personal comment and unrelated item.
[[tabs]]
name = "Launcher"
items = [
    { label = "Launcher guide", icon = { stock = "information" }, target = "notepad.exe", arguments = '"$EXE\docs\Launcher.md"' },
    { label = "Setup and maintenance guide", icon = { stock = "document" }, target = "notepad.exe", arguments = '"$EXE\docs\Installer.md"' },
    { label = "My own item", target = 'C:\Custom\Utility.exe' },
]
[[tabs]]
name = "Examples"
items = [
    { label = "Try the many-colors demo", icon = { stock = "image" }, target = '$EXE\examples\demo_many_colors.cmd' },
    { label = "Read the color demo configuration", icon = { stock = "document" }, target = "notepad.exe", arguments = '"$EXE\examples\demo_many_colors.toml"' },
]
'@

foreach ($scenario in @('clean', 'portable', 'existing', 'upgrade', 'repeat', 'stock-links', 'failed-demo', 'failed-icon', 'failed')) {
    $case = Join-Path $run $scenario
    $script:packageDirectory = Join-Path $case 'download'
    $install = Join-Path $case 'Program Files\Launcher'
    $script:userDataDirectory = Join-Path $case 'initiating user\AppData\Launcher'
    $template = Join-Path $install 'Launcher.installed.default.toml'
    $demoTemplate = Join-Path $script:packageDirectory 'examples\demo_many_colors.toml'
    $configuration = Join-Path $script:userDataDirectory 'Launcher.toml'
    $demo = Join-Path $script:userDataDirectory 'Demos\demo_many_colors.toml'
    $demoRuntime = Join-Path $script:userDataDirectory 'Demos\demo_many_colors.runtime.toml'
    $icon = Join-Path $script:userDataDirectory 'Icons\many-colors.svg'
    $installedIcons = Join-Path $install 'examples\Icons'
    $profileIcons = Join-Path $script:userDataDirectory 'Icons'
    Text (Join-Path $script:packageDirectory 'Launcher.default.toml') 'download template must not seed the installed profile'
    Text (Join-Path $script:packageDirectory 'Launcher.installed.default.toml') 'download installed-template decoy must not seed the profile'
    Text (Join-Path $install 'examples\demo_many_colors.toml') 'installed demo decoy must not seed the working copy'
    if ($scenario -ne 'failed-icon') {
        Text (Join-Path $installedIcons 'many-colors.svg') '<svg/>'
        Text (Join-Path $installedIcons 'desktop.ini') "[.ShellClassInfo]`nIconFile=folder-icons.ico`nIconIndex=0`n"
        Text (Join-Path $installedIcons 'folder-icons.ico') 'sample-icon-bytes'
        Text (Join-Path $installedIcons 'nested\example.svg') '<svg><!-- nested --></svg>'
    }
    Text (Join-Path $install 'Launcher.default.toml') 'portable template must not seed the installed profile'
    Text $template $installedSource
    Text $demoTemplate "schema_version = 1`n# installed demo for $scenario`n[[tabs]]`nname='Many colors'`n"
    if ($scenario -in @('portable', 'upgrade', 'repeat')) { Text (Join-Path $script:packageDirectory 'Launcher.toml') 'edited portable configuration' }
    if ($scenario -eq 'existing') { Text $configuration 'existing user configuration' }
    if ($scenario -eq 'repeat') { Text $configuration 'existing repeated personal configuration' }
    if ($scenario -eq 'repeat') { Text $icon '<svg><!-- My edited demo icon --></svg>' }
    if ($scenario -eq 'repeat') { Text (Join-Path $profileIcons 'desktop.ini') 'my own folder appearance' }
    if ($scenario -eq 'stock-links') { Text $configuration $legacyStockSource }
    if ($scenario -in @('upgrade', 'repeat')) {
        Text $demo '# Preserve my edited demo working copy.'
        Text $demoRuntime "[dock]`nposition=0.42`n"
        $demoHash = Hash $demo
        $demoRuntimeHash = Hash $demoRuntime
    }
    if ($scenario -eq 'failed-demo') { [IO.File]::Delete($demoTemplate) }
    if ($scenario -eq 'failed') { [IO.File]::Delete($template) }
    $script:installRequest = [pscustomobject]@{
        DestinationDirectory = $install; RestartInstances = @()
        QuickRollbackEligible = $false
        Action = if ($scenario -in @('upgrade', 'repeat', 'stock-links')) { 'Upgrade' } else { 'Install' }
        Scope = if ($scenario -in @('clean', 'upgrade')) { 'AllUsers' } else { 'CurrentUser' }
    }
    $script:completedPage = -1
    $script:tomlFileTypeInitializations = 0
    $script:launchCheck.Checked = $true
    $completed = $result
    if ($scenario -in @('portable', 'existing', 'upgrade')) {
        $name = 'Studio [' + [char]0x0141 + '] $1.toml'
        $source = Join-Path $script:packageDirectory $name
        $destination = Join-Path $script:userDataDirectory $name
        Text $source 'named portable configuration'
        $portableExe = Join-Path $script:packageDirectory 'Launcher-R1.1.3.exe'
        $named = '--config "' + $source + '" --test-ui'
        $external = '--config "' + (Join-Path $case $name) + '"'
        $script:installRequest.RestartInstances = @(
            [pscustomobject]@{ ProcessId = 1; Path = $portableExe; Arguments = '' }
            [pscustomobject]@{ ProcessId = 2; Path = $portableExe; Arguments = $named }
            [pscustomobject]@{ ProcessId = 3; Path = $portableExe; Arguments = $external }
            [pscustomobject]@{ ProcessId = 4; Path = (Join-Path $install 'Launcher.exe'); Arguments = $named }
            [pscustomobject]@{ ProcessId = 5; Path = $portableExe; Arguments = $named }
        )
        $completed = [pscustomobject]@{ StoppedProcessIds = @(1, 2, 3, 4); Deployment = $null }
    }
    if ($scenario -eq 'upgrade') {
        $completed | Add-Member -NotePropertyName RecoveryShortcutWarning -NotePropertyValue 'Fixture shortcut warning.'
    }
    Complete-Installation $completed
    if ($scenario -in @('portable', 'existing', 'upgrade')) {
        $queue = $script:restartQueue
        Check ($queue.Count -eq 4 -and $queue[0].Arguments -ceq '') 'Finish lost the implicit default or included a drawer Setup did not stop.'
        Check ($queue[2].Arguments -ceq $external -and $queue[3].Arguments -ceq $named) 'Finish redirected an unrelated file or an installed drawer.'
        Check ($script:installRequest.RestartInstances[1].Arguments -ceq $named) 'Finish changed the original arguments needed for recovery.'
        if ($scenario -eq 'portable') {
            Check ($queue[1].Arguments -ceq ('--config "' + $destination + '" --test-ui')) 'Finish did not restart the named portable drawer from AppData with its remaining options.'
            [IO.File]::Move($source, $source + '.removed')
            Check ([IO.File]::ReadAllText($destination) -ceq 'named portable configuration') 'The named configuration depends on the extracted original.'
        } else {
            Check ($queue[1].Arguments -ceq $named -and ![IO.File]::Exists($destination)) "Finish redirected an uncopied configuration during $scenario."
        }
    }
    Check ($script:completedPage -eq 5) 'Setup did not finish after profile preparation.'
    Check ($script:tomlFileTypeInitializations -eq [int]($script:installRequest.Action -eq 'Install')) 'Setup must only seed the TOML file type on a new installation.'
    Check ($script:recoveryHint.Visible -eq ($script:installRequest.Scope -eq 'AllUsers')) 'Finish did not follow the scoped Recovery shortcut result.'
    if ($scenario -eq 'upgrade') {
        Check ($script:finishLabel.Text.Contains('WARNING: Fixture shortcut warning.')) 'Setup did not display the recovery shortcut warning.'
    }
    if ($scenario -in @('failed', 'failed-demo', 'failed-icon')) {
        Check (!$script:launchCheck.Checked -and $script:finishLabel.Text.Contains('configuration could not be prepared')) 'A preparation failure did not explain the problem and suppress automatic launch.'
        Check (!(Test-Path -LiteralPath $configuration)) 'A missing template left a personal configuration behind.'
        if ($scenario -eq 'failed-demo') { Check (!(Test-Path -LiteralPath $demo)) 'A missing installed demo left a partial working copy.' }
        continue
    }
    Check $script:launchCheck.Checked 'Successful profile preparation unexpectedly disabled launch.'
    Check (Test-Path -LiteralPath $configuration -PathType Leaf) 'Setup finished without creating the initiating user configuration.'
    Check (Test-Path -LiteralPath $demo -PathType Leaf) 'Setup enabled launch before installing the personal demo.'
    Check (Test-Path -LiteralPath $icon -PathType Leaf) 'Setup enabled launch before installing the demo icon.'
    foreach ($name in @('folder-icons.ico', 'nested\example.svg')) {
        Check ((Hash (Join-Path $profileIcons $name)) -ceq (Hash (Join-Path $installedIcons $name))) "Setup did not seed the bundled icon file: $name"
    }
    $ini = Join-Path $profileIcons 'desktop.ini'
    if ($scenario -eq 'repeat') {
        Check ([IO.File]::ReadAllText($ini) -ceq 'my own folder appearance') 'Setup replaced the existing folder appearance.'
    } else {
        Check ((Hash $ini) -ceq (Hash (Join-Path $installedIcons 'desktop.ini'))) 'Setup changed the bundled folder customization bytes.'
        $iniFlags = [IO.FileAttributes]'Hidden, System'
        Check (([IO.File]::GetAttributes($ini) -band $iniFlags) -eq $iniFlags) 'Desktop.ini lacks the Windows folder customization attributes.'
        Check (([IO.File]::GetAttributes($profileIcons) -band [IO.FileAttributes]::ReadOnly) -ne 0) 'Icons lacks the Windows folder customization attribute.'
    }
    if ($scenario -eq 'repeat') { Check ([IO.File]::ReadAllText($icon).Contains('My edited demo icon')) 'Setup replaced an edited personal icon.' }
    if ($scenario -in @('upgrade', 'repeat')) {
        Check ((Hash $demo) -ceq $demoHash -and (Hash $demoRuntime) -ceq $demoRuntimeHash) 'An upgrade refreshed existing demo edits or saved runtime settings.'
    } else {
        Check ((Hash $demo) -ceq (Hash $demoTemplate)) 'Setup did not use the bundled demo source.'
        Check (!(Test-Path -LiteralPath $demoRuntime)) 'Setup copied or invented runtime settings for a fresh demo.'
    }
    if ($scenario -eq 'portable') {
        Check ((Hash $configuration) -eq (Hash (Join-Path $script:packageDirectory 'Launcher.toml'))) 'Default seeding replaced the transferred portable profile.'
    } elseif ($scenario -eq 'existing') {
        Check ([IO.File]::ReadAllText($configuration) -eq 'existing user configuration') 'Setup changed an existing personal profile.'
    } elseif ($scenario -eq 'repeat') {
        Check ([IO.File]::ReadAllText($configuration) -eq 'existing repeated personal configuration') 'An upgrade changed a customized existing main configuration.'
    } elseif ($scenario -eq 'stock-links') {
        $updated = [IO.File]::ReadAllText($configuration)
        Check ($updated.Contains('$EXE\docs\Launcher.html') -and $updated.Contains('$EXE\docs\Installer.html') -and !$updated.Contains('$EXE\docs\Launcher.md')) 'Setup did not migrate old stock guide links to HTML.'
        Check ($updated.Contains("target = '" + '$SELF' + "'") -and
            $updated.Contains('"$USERDATA\Demos\demo_many_colors.toml"') -and
            !$updated.Contains('$EXE\examples\demo_many_colors.cmd')) 'Setup did not redirect old stock demo launch/read links into AppData.'
        Check ($updated.Contains('# Keep this personal comment and unrelated item.') -and $updated.Contains("target = 'C:\Custom\Utility.exe'")) 'Stock-link migration changed unrelated personal content.'
    } else {
        Check ((Hash $configuration) -eq (Hash $template)) 'Setup seeded from the download rather than the installed template.'
        $installed = [IO.File]::ReadAllText($configuration)
        Check ($installed.Contains('$EXE\docs\Launcher.html') -and $installed.Contains('$EXE\docs\Installer.html') -and
            $installed.Contains("target = '" + '$SELF' + "'") -and
            $installed.Contains('"$USERDATA\Demos\demo_many_colors.toml"') -and
            $installed.Contains('{ kind = "edit", label = "Read the color demo configuration"') -and
            $installed.Contains("target = '" + '$USERDATA\Demos\demo_many_colors.toml' + "'")) 'Fresh installed configuration lacks HTML and AppData demo links.'
    }
    if ($scenario -in @('upgrade', 'repeat')) {
        Check ($script:finishLabel.Text.Contains('NOT copied during upgrades')) 'Default seeding hid the upgrade portable-file warning.'
    }
    Check (!(Test-Path -LiteralPath (Join-Path $install 'Launcher.toml'))) 'Setup created the editable profile inside Program Files.'
    Check (!(Test-Path -LiteralPath (Join-Path $script:userDataDirectory 'Launcher.installed.default.toml'))) 'Setup imported a program-owned installed template as personal profile data.'
}

# Exercise Setup completion before Updater exists, using isolated keys in the
# same registry view. A missing track is the client's Release default.
$script:realTrackSetter = (Get-Command Set-LauncherInstallUpdateTrack).ScriptBlock
function Set-LauncherInstallUpdateTrack([string]$DistributionKind) {
    & $script:realTrackSetter -DistributionKind $DistributionKind -CurrentUser $script:trackRegistry
}
$hive = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
    [Microsoft.Win32.RegistryHive]::CurrentUser, [Microsoft.Win32.RegistryView]::Registry64)
$registryFixture = 'Software\LauncherSetupTrackTest-' + [Guid]::NewGuid().ToString('N')
$updaterPath = 'Software\D' + [char]0x0142 + 'ugosz\Updater'
$suitePath = $updaterPath + '\Publishers\dlugosz\launcher'
$scenarios = @(
    @{ Name = 'fresh-beta'; Kind = 'Beta'; Scope = 'AllUsers'; Expected = 'beta' }
    @{ Name = 'release-to-beta'; Kind = 'Beta'; Track = 'release'; Expected = 'beta' }
    @{ Name = 'beta-to-development'; Kind = 'Prerelease'; Track = 'beta'; Expected = 'development' }
    @{ Name = 'release-to-special'; Kind = 'Special'; Track = 'release'; Expected = 'development' }
    @{ Name = 'keep-custom'; Kind = 'Prerelease'; Track = 'alpha'; Expected = 'alpha' }
    @{ Name = 'keep-case-sensitive-custom'; Kind = 'Beta'; Track = 'Release'; Expected = 'Release' }
    @{ Name = 'keep-development-on-beta'; Kind = 'Beta'; Track = 'development'; Expected = 'development' }
    @{ Name = 'keep-beta-on-release'; Kind = 'Release'; Track = 'beta'; Expected = 'beta' }
    @{ Name = 'fresh-release'; Kind = 'Release' }
    @{ Name = 'same-build-repair'; Kind = 'Beta'; Track = 'release'; Expected = 'release'; Repair = $true }
    @{ Name = 'updater-handoff'; Kind = 'Beta'; Track = 'release'; Expected = 'release'; Handoff = $true }
    @{ Name = 'respect-legacy-other'; Kind = 'Beta'; Global = 'alpha' }
    @{ Name = 'prefer-suite-over-legacy'; Kind = 'Beta'; Track = 'release'; Global = 'alpha'; Expected = 'beta' }
    @{ Name = 'advance-legacy-beta'; Kind = 'Prerelease'; Global = 'beta'; Expected = 'development' }
)
try {
    foreach ($scenario in $scenarios) {
        $script:trackRegistry = $hive.CreateSubKey("$registryFixture\$($scenario.Name)")
        try {
            $stringKind = [Microsoft.Win32.RegistryValueKind]::String
            $updater = $script:trackRegistry.CreateSubKey($updaterPath)
            try {
                if ($scenario['Global']) { $updater.SetValue('Track', $scenario['Global'], $stringKind) }
            } finally { $updater.Dispose() }
            if ($scenario['Track']) {
                $suite = $script:trackRegistry.CreateSubKey($suitePath)
                try {
                    $suite.SetValue('Track', $scenario['Track'], $stringKind)
                    $suite.SetValue('CadenceDays', 0, [Microsoft.Win32.RegistryValueKind]::DWord)
                } finally { $suite.Dispose() }
            }
            $script:installRequest = [pscustomobject]@{
                DestinationDirectory = $install; RestartInstances = @()
                Scope = if ($scenario['Scope']) { $scenario['Scope'] } else { 'CurrentUser' }
                UpdaterTransactionId = if ($scenario['Handoff']) { [Guid]::NewGuid().ToString('N') } else { [Guid]::Empty.ToString('N') }
                QuickRollbackEligible = $true
            }
            $script:completedPage = -1
            Complete-Installation ([pscustomobject]@{
                StoppedProcessIds = @()
                Deployment = [pscustomobject]@{ ActivatedNewBuild = !$scenario['Repair']; DistributionKind = $scenario.Kind }
            })
            $suite = $script:trackRegistry.OpenSubKey($suitePath)
            try {
                $actual = if ($suite) { $suite.GetValue('Track') }
                Check ($actual -ceq $scenario['Expected'] -and $script:completedPage -eq 5) "Incorrect track after $($scenario.Name)."
                if ($actual) { Check ($suite.GetValueKind('Track') -eq $stringKind) 'Setup must use REG_SZ for Track.' }
                if ($scenario['Track']) { Check ($suite.GetValue('CadenceDays') -eq 0) 'Setup modified the automatic check cadence.' }
            } finally { if ($suite) { $suite.Dispose() } }
            $updater = $script:trackRegistry.OpenSubKey($updaterPath)
            try { Check ($updater.GetValue('Track') -ceq $scenario['Global']) 'Setup changed the legacy user-wide track.' }
            finally { $updater.Dispose() }
            if ($scenario.Name -eq 'fresh-beta') {
                Check ($script:finishLabel.Text.Contains('follow the beta update track')) 'Setup did not report the new enrollment.'
            }
        } finally { $script:trackRegistry.Dispose() }
    }
} finally {
    $hive.DeleteSubKeyTree($registryFixture, $false)
    $hive.Dispose()
}
Write-Output "Installer configuration passed: $script:checks checks. Isolated profiles: $run"
