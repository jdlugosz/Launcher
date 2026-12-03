# Launcher (Icon Browser) - tools/icon-browser/package-icon.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param([string] $ImageMagickPath = 'magick')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outputDirectory = Join-Path $root 'build\icon-browser-icon'
[void][IO.Directory]::CreateDirectory($outputDirectory)
$source = Join-Path $PSScriptRoot 'icon-browser.svg'
$frames = foreach ($size in @(16, 20, 24, 32, 40, 48, 64, 128, 256)) {
    $frame = Join-Path $outputDirectory "planet-$size.png"
    & $ImageMagickPath -background none -density 384 $source -resize "${size}x${size}" -depth 8 "PNG32:$frame"
    if ($LASTEXITCODE -ne 0) { throw "Could not render the $size px planet icon." }
    $frame
}

& $ImageMagickPath @frames -type TrueColorAlpha (Join-Path $PSScriptRoot 'icon-browser.ico')
if ($LASTEXITCODE -ne 0) { throw 'Could not package the planet icon.' }
