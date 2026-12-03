# Launcher (SVG Extractor) - tools/advanced-icon-catalog/package-svg-extractor-icon.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param([string] $ImageMagickPath = 'magick')

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$source = Join-Path $PSScriptRoot 'svg-extractor-icon.svg'
$outputDirectory = Join-Path $projectRoot 'build\svg-extractor-icon'
[void](New-Item -ItemType Directory -Path $outputDirectory -Force)

$frames = foreach ($size in @(16, 20, 24, 32, 40, 48, 64, 128, 256)) {
    $svg = [xml](Get-Content -LiteralPath $source -Raw)
    $handles = $svg.SelectSingleNode('//*[@id="tangent-handles"]')
    if ($size -lt 128) {
        [void]$handles.ParentNode.RemoveChild($handles)
    } else {
        # The source viewBox is 256 px. Keep the stroke one pixel in the output frame.
        $handles.SetAttribute('stroke-width', [string](256 / $size))
    }
    $frameSource = Join-Path $outputDirectory "svg-extractor-$size.svg"
    $svg.Save($frameSource)
    $frame = Join-Path $outputDirectory "svg-extractor-$size.png"
    & $ImageMagickPath -background none -density 384 $frameSource -resize "${size}x${size}" -depth 8 "PNG32:$frame"
    if ($LASTEXITCODE -ne 0) { throw "Could not render the $size px SVG Extractor icon." }
    $frame
}

& $ImageMagickPath @frames -type TrueColorAlpha (Join-Path $PSScriptRoot 'svg-extractor.ico')
if ($LASTEXITCODE -ne 0) { throw 'Could not package the SVG Extractor icon.' }
