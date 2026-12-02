param([string] $SourceDirectory = (Split-Path -Parent $PSScriptRoot))

$buildTemp = [IO.Directory]::CreateDirectory((Join-Path $SourceDirectory 'build\tmp')).FullName
$env:TEMP = $env:TMP = $env:TMPDIR = $buildTemp
