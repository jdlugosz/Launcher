# Launcher (development tools) - tools/sign-executable.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Source,
    [Parameter(Mandatory)][string] $Output,
    [Parameter(Mandatory)][version] $Version,
    [Parameter(Mandatory)][string] $Signer,
    [Parameter(Mandatory)][string] $Store,
    [ValidateSet('Release')][string] $Configuration = 'Release',
    [switch] $Candidate
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Get-BinaryVersion([string] $Path) {
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($Path)
    return [version]::new($info.FileMajorPart, $info.FileMinorPart, $info.FileBuildPart, $info.FilePrivatePart)
}

function Get-Sha256([string] $Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

function Assert-SignedExecutable([string] $Path) {
    if ((Get-BinaryVersion $Path) -ne $Version) { throw "Incorrect EXE version: $Path (expected $Version)" }
    $signature = Get-AuthenticodeSignature -LiteralPath $Path
    if ($signature.Status -ne 'Valid') { throw "Executable signature is $($signature.Status): $Path" }
}

$sourcePath = [IO.Path]::GetFullPath($Source)
$outputPath = [IO.Path]::GetFullPath($Output)
$name = [IO.Path]::GetFileName($outputPath)
if ($name -cnotin @('Launcher.exe', 'LauncherDrop.exe', 'LauncherSvgExtractor.exe', 'LauncherIconBrowser.exe', 'Launcher Setup.exe') -or
    [IO.Path]::GetFileName($sourcePath) -cne $name -or $outputPath -ieq $sourcePath) {
    throw 'Signing requires separate input and output paths for a shipping EXE.'
}
if ($Version.Revision -lt 0 -or (Get-BinaryVersion $sourcePath) -ne $Version) {
    throw "Incorrect unsigned EXE version: $Source (expected $Version)"
}
$unsignedHash = Get-Sha256 $sourcePath
$versions = Join-Path ([IO.Path]::GetFullPath($Store)) ([IO.Path]::GetFileNameWithoutExtension($name))
[void][IO.Directory]::CreateDirectory($versions)
$key = if ($Candidate) { "$Version-$unsignedHash" } else { $Version.ToString() }
$entry = Join-Path $versions $key
$storedExe = Join-Path $entry $name
$lock = [IO.File]::Open($entry + '.lock', [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::Write, [IO.FileShare]::None)
$temporary = $null
$staged = $null
try {
    if (Test-Path -LiteralPath $entry) {
        $record = Get-Content -LiteralPath (Join-Path $entry 'hashes.json') -Raw | ConvertFrom-Json
        if ($record.Unsigned -cne $unsignedHash) {
            throw "$name $Version already identifies different bytes. Rebuild with the original inputs or advance this executable's version."
        }
        if ((Get-Sha256 $storedExe) -cne $record.Signed) { throw "Stored signed EXE failed its hash check: $storedExe" }
        Assert-SignedExecutable $storedExe
    } else {
        $temporary = $entry + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
        [void][IO.Directory]::CreateDirectory($temporary)
        $temporaryExe = Join-Path $temporary $name
        [IO.File]::Copy($sourcePath, $temporaryExe)
        if ((Get-Sha256 $temporaryExe) -cne $unsignedHash) { throw 'The unsigned executable changed while signing was starting.' }
        $global:LASTEXITCODE = 0
        & $Signer $temporaryExe
        if (!$? -or $LASTEXITCODE -ne 0) { throw "Signing failed: $name $Version" }
        Assert-SignedExecutable $temporaryExe
        $record = [ordered]@{ Unsigned = $unsignedHash; Signed = Get-Sha256 $temporaryExe }
        [IO.File]::WriteAllText((Join-Path $temporary 'hashes.json'), ($record | ConvertTo-Json))
        [IO.Directory]::Move($temporary, $entry)
        $temporary = $null
    }
    if ((Test-Path -LiteralPath $outputPath -PathType Leaf) -and (Get-Sha256 $outputPath) -ceq $record.Signed) { return }
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($outputPath))
    $staged = $outputPath + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
    [IO.File]::Copy($storedExe, $staged)
    if ((Get-Sha256 $staged) -cne $record.Signed) { throw 'The stored executable changed during copying.' }
    if ([IO.File]::Exists($outputPath)) { [IO.File]::Replace($staged, $outputPath, [NullString]::Value) }
    else { [IO.File]::Move($staged, $outputPath) }
} finally {
    try {
        if ($staged) { [IO.File]::Delete($staged) }
        if ($temporary -and [IO.Directory]::Exists($temporary)) {
            [IO.File]::Delete((Join-Path $temporary $name))
            [IO.File]::Delete((Join-Path $temporary 'hashes.json'))
            [IO.Directory]::Delete($temporary)
        }
    } finally { $lock.Dispose() }
}
