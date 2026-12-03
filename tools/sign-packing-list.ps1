# Launcher (development tools) - tools/sign-packing-list.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Manifest,
    [Parameter(Mandatory)][string] $Signature,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{64}\z')][string] $SignerSha256,
    [string] $Signer
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
if ($PSVersionTable.PSEdition -eq 'Desktop') { Add-Type -AssemblyName System.Security }
else { Add-Type -AssemblyName System.Security.Cryptography.Pkcs }

function Read-PackingListBytes([string] $Path) {
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        if ($stream.Length -lt 1 -or $stream.Length -gt 64KB) { throw "Packing list or signature has an invalid size: $Path" }
        $bytes = [byte[]]::new([int]$stream.Length)
        $read = 0
        while ($read -lt $bytes.Length) {
            $count = $stream.Read($bytes, $read, $bytes.Length - $read)
            if ($count -eq 0) { throw "Incomplete packing list or signature: $Path" }
            $read += $count
        }
        return ,$bytes
    } finally { $stream.Dispose() }
}

function Confirm-PackingListSignature([byte[]] $Content, [string] $Path) {
    $encoded = Read-PackingListBytes $Path
    $container = [Security.Cryptography.Pkcs.SignedCms]::new()
    $container.Decode($encoded)
    if ($container.ContentInfo.Content.Length -ne 0 -or $container.ContentInfo.ContentType.Value -cne '1.2.840.113549.1.7.1') {
        throw 'Use detached CMS SignedData with data content for the packing list.'
    }
    $info = [Security.Cryptography.Pkcs.ContentInfo]::new($Content)
    $cms = [Security.Cryptography.Pkcs.SignedCms]::new($info, $true)
    $cms.Decode($encoded)
    if ($cms.SignerInfos.Count -ne 1 -or $cms.SignerInfos[0].DigestAlgorithm.Value -cne '2.16.840.1.101.3.4.2.1') {
        throw 'The packing list must have exactly one CMS signer using SHA-256.'
    }
    $cms.CheckSignature($true)
    $certificate = $cms.SignerInfos[0].Certificate
    if (!$certificate) { throw 'The CMS signature must include its signer certificate.' }
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $actual = [BitConverter]::ToString($hash.ComputeHash($certificate.RawData)).Replace('-', '')
        if ($actual -ine $SignerSha256) { throw 'The packing-list signer does not match the configured certificate.' }
    } finally { $hash.Dispose() }
}

$manifestPath = [IO.Path]::GetFullPath($Manifest)
$signaturePath = [IO.Path]::GetFullPath($Signature)
if ($manifestPath -ieq $signaturePath) { throw 'The packing list and its detached signature must have different paths.' }
$contents = Read-PackingListBytes $manifestPath
if (!$Signer) {
    Confirm-PackingListSignature $contents $signaturePath
    return
}
if (Test-Path -LiteralPath $signaturePath -PathType Leaf) {
    try {
        Confirm-PackingListSignature $contents $signaturePath
        return
    } catch [System.Security.Cryptography.CryptographicException] {
        # A previously generated signature will fail when the manifest changes.
    } catch {
        # A change of publishing certificate also requires a new signature.
    }
}
$temporary = $signaturePath + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
try {
    $global:LASTEXITCODE = 0
    & $Signer $manifestPath $temporary
    if (!$? -or $LASTEXITCODE -ne 0) { throw 'The packing-list signing command failed.' }
    $current = Read-PackingListBytes $manifestPath
    if ([Convert]::ToBase64String($current) -cne [Convert]::ToBase64String($contents)) {
        throw 'The packing list changed while it was being signed.'
    }
    Confirm-PackingListSignature $contents $temporary
    if (Test-Path -LiteralPath $signaturePath -PathType Leaf) {
        [IO.File]::Replace($temporary, $signaturePath, [NullString]::Value)
    } else { [IO.File]::Move($temporary, $signaturePath) }
} finally { [IO.File]::Delete($temporary) }
