# Launcher (development tools) - tools/get-file-versions.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

param([string]$State, [version]$SourceVersion, [version]$Main, [version]$Drop, [version]$Extractor,
    [version]$IconBrowser, [version]$Setup, [int]$Prefix = -1, [int]$Variation = 0)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'file-version-state.ps1')
$lock = Open-LauncherPackageState $State
try {
    $null = Get-LauncherFileContext $State $Prefix $Variation
    $change = Join-Path $State 'issued-change.txt'
    if (![IO.File]::Exists($change)) { [IO.File]::WriteAllText($change, '') }
    $versions = Get-LauncherPendingFiles $State $SourceVersion @{
        Main = $Main; Drop = $Drop; Extractor = $Extractor; IconBrowser = $IconBrowser; Setup = $Setup
    }
    (@($versions.Values) -join ';')
} finally { $lock.Dispose() }
