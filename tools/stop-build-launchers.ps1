# Launcher (development tools) - tools/stop-build-launchers.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param([ValidateSet('Debug', 'Release', 'RelWithDebInfo')]
    [string[]] $Configuration = @('Debug', 'Release', 'RelWithDebInfo'))

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'installed-launcher.ps1')

# Only ask a running build to stop. An idle executable may predate +stop.
$build = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\windows-x64'
$executables = foreach ($name in $Configuration) { Join-Path $build "$name\Launcher.exe" }
Stop-LauncherExecutables $executables
