# Launcher (development tools) - tools/get-development-revision.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

param([Parameter(Mandatory)][string] $StateDirectory, [Parameter(Mandatory)][string] $SourceVersion)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'package-state.ps1')
$lock = Open-LauncherPackageState $StateDirectory
try {
    $receipts = Get-LauncherVersionReceipts $StateDirectory $SourceVersion
    $revision = Get-LauncherNextPackageRevision $receipts
    # CMake watches this file for successful egress from the build tree.
    if (!(Test-Path -LiteralPath (Join-Path $receipts 'counter.json'))) {
        Set-LauncherPackageHighWater $receipts ($revision - 1)
    }
    $revision
} finally { $lock.Dispose() }
