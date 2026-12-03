# Launcher (development tools) - tools/set-build-temp.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

param([string] $SourceDirectory = (Split-Path -Parent $PSScriptRoot))

$buildTemp = [IO.Directory]::CreateDirectory((Join-Path $SourceDirectory 'build\tmp')).FullName
$env:TEMP = $env:TMP = $env:TMPDIR = $buildTemp
