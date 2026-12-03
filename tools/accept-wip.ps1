# Launcher (development tools) - tools/accept-wip.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [string] $InstallDirectory = (Join-Path $env:ProgramFiles ('D' + [char]0x0142 + 'ugosz\Launcher')),
    [string] $SourceDirectory,
    [string] $UserDataDirectory = (Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) ('D' + [char]0x0142 + 'ugosz\Launcher')),
    [string] $ConfigurationPath,
    [switch] $NoStart
)

# Compatibility entry point. New commands and documentation use accept-build.
& (Join-Path $PSScriptRoot 'accept-build.ps1') @PSBoundParameters
