# Launcher (testing) - tests/updater-bootstrap-manifest.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#requires -Version 5.1
param([string] $Launcher, [string] $ProjectCertificate)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\tools\installer\UpdaterBootstrapManifest.ps1')

function Assert-Rejected([scriptblock] $Case, [string] $Expected) {
    try { & $Case | Out-Null }
    catch {
        if ($_.Exception.Message -notlike "*$Expected*") { throw }
        return
    }
    throw "Expected rejection: $Expected"
}

function New-Envelope($Manifest, [Security.Cryptography.RSA] $Key) {
    $content = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $Manifest -Compress))
    $signature = $Key.SignData($content, [Security.Cryptography.HashAlgorithmName]::SHA256,
        [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $envelope = @{ Payload = [Convert]::ToBase64String($content); Signature = [Convert]::ToBase64String($signature) }
    return ,([Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $envelope -Compress)))
}

if ($Launcher -and $ProjectCertificate) {
    $expected = [IO.File]::ReadAllBytes($ProjectCertificate)
    $actual = Read-UpdaterBootstrapProjectCertificate $Launcher (Get-UpdaterBootstrapSha256 $expected)
    if ([Convert]::ToBase64String($actual) -cne [Convert]::ToBase64String($expected)) {
        throw 'Launcher did not embed the configured project certificate.'
    }
    Assert-Rejected { Read-UpdaterBootstrapProjectCertificate $Launcher ('0' * 64) } 'does not match the Launcher build'
}

$now = [DateTimeOffset]::UtcNow
$key = [Security.Cryptography.RSA]::Create(2048)
$otherKey = [Security.Cryptography.RSA]::Create(2048)
$request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=Bootstrap test key', $key,
    [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pkcs1)
# The DER certificate carries the pinned key. Its certificate dates do not define project trust.
$certificate = $request.CreateSelfSigned($now.AddDays(-10), $now.AddDays(-1))
try {
    $setup = [byte[]]@(1, 2, 3, 4, 5)
    $manifest = [ordered]@{
        SchemaVersion = 1
        Package = 'shared-updater'
        Version = '1.0.27.0'
        Url = 'https://example.invalid/setup/1.0.27.exe'
        Size = $setup.Length
        Sha256 = Get-UpdaterBootstrapSha256 $setup
        SignerSha256 = 'A' * 64
        Expires = $now.AddDays(1).ToUnixTimeSeconds()
    }
    $first = New-Envelope $manifest $key
    $accepted = Read-UpdaterBootstrapManifest $first $certificate.RawData $now
    Assert-Rejected { Assert-UpdaterBootstrapCompatibleVersion ([version]$accepted.Version) } 'does not support the publisher'
    Assert-UpdaterBootstrapCompatibleVersion ([version]'1.0.29')
    Assert-UpdaterBootstrapCompatibleVersion ([version]'1.0.29.0')
    Assert-UpdaterBootstrapCompatibleVersion ([version]'1.1.0.0')
    $setupStream = [IO.MemoryStream]::new($setup)
    $wrongSetup = [IO.MemoryStream]::new([byte[]]@(1, 2, 3, 4, 6))
    try {
        Confirm-UpdaterBootstrapSetup $setupStream $accepted
        Assert-Rejected { Confirm-UpdaterBootstrapSetup $wrongSetup $accepted } 'does not match'
    } finally {
        $wrongSetup.Dispose()
        $setupStream.Dispose()
    }

    $manifest.SignerSha256 = 'B' * 64
    $renewed = New-Envelope $manifest $key
    $accepted = Read-UpdaterBootstrapManifest $renewed $certificate.RawData $now
    if ($accepted.SignerSha256 -cne ('B' * 64)) { throw 'The new Setup signer was not accepted.' }
    Assert-Rejected { Read-UpdaterBootstrapManifest (New-Envelope $manifest $otherKey) $certificate.RawData $now } 'signature could not be verified'

    $changed = ConvertFrom-Json -InputObject ([Text.Encoding]::UTF8.GetString($first))
    $changed.Payload = (ConvertFrom-Json -InputObject ([Text.Encoding]::UTF8.GetString($renewed))).Payload
    $changedBytes = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $changed -Compress))
    Assert-Rejected { Read-UpdaterBootstrapManifest $changedBytes $certificate.RawData $now } 'signature could not be verified'
    Assert-Rejected { Read-UpdaterBootstrapManifest $first $certificate.RawData $now.AddDays(2) } 'has expired'

    $manifest.Url = 'http://example.invalid/setup.exe'
    Assert-Rejected { Read-UpdaterBootstrapManifest (New-Envelope $manifest $key) $certificate.RawData $now } 'direct HTTPS'
    $manifest.Url = 'https://example.invalid/setup.exe'
    $manifest.Size = 64MB + 1
    Assert-Rejected { Read-UpdaterBootstrapManifest (New-Envelope $manifest $key) $certificate.RawData $now } 'invalid fields'
} finally {
    $certificate.Dispose()
    $otherKey.Dispose()
    $key.Dispose()
}
