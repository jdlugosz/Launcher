# Launcher (development tools) - tools/sign-updater-bootstrap.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Setup,
    [Parameter(Mandatory)][uri] $SetupUrl,
    [Parameter(Mandatory)][ValidatePattern('\A[0-9A-Fa-f]{40}\z')][string] $ProjectSignerThumbprint,
    [Parameter(Mandatory)][string] $Output,
    [ValidateRange(1, 400)][int] $ValidDays = 365
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'installer\UpdaterBootstrapManifest.ps1')

Assert-UpdaterBootstrapHttps $SetupUrl
$setupPath = (Get-Item -LiteralPath $Setup).FullName
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if ($setupPath -ieq $outputPath) { throw 'Choose a separate path for the signed manifest.' }

$file = [IO.File]::Open($setupPath, 'Open', 'Read', 'Read')
try {
    $signature = Get-AuthenticodeSignature -LiteralPath $setupPath
    if ($signature.Status -ne 'Valid' -or !$signature.SignerCertificate) {
        throw 'Updater Setup must have a valid Authenticode signature.'
    }
    $versionInfo = [Diagnostics.FileVersionInfo]::GetVersionInfo($setupPath)
    if ($versionInfo.ProductName -cne 'Shared Updater Client Setup') {
        throw 'Choose the final, signed Shared Updater Client Setup executable.'
    }
    $version = '{0}.{1}.{2}.{3}' -f $versionInfo.ProductMajorPart, $versionInfo.ProductMinorPart,
        $versionInfo.ProductBuildPart, $versionInfo.ProductPrivatePart
    $payload = [ordered]@{
        SchemaVersion = 1
        Package = 'shared-updater'
        Version = $version
        Url = $SetupUrl.AbsoluteUri
        Size = $file.Length
        Sha256 = Get-UpdaterBootstrapSha256 $file
        SignerSha256 = Get-UpdaterBootstrapSha256 $signature.SignerCertificate.RawData
        Expires = [DateTimeOffset]::UtcNow.AddDays($ValidDays).ToUnixTimeSeconds()
    }
} finally { $file.Dispose() }

$certificate = Get-Item -LiteralPath "Cert:\CurrentUser\My\$ProjectSignerThumbprint"
try {
    $key = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($certificate)
    if (!$key) { throw 'The project signing certificate must have its RSA private key available.' }
    $utf8 = [Text.UTF8Encoding]::new($false)
    $payloadBytes = $utf8.GetBytes((ConvertTo-Json -InputObject $payload -Compress))
    try {
        $signatureBytes = $key.SignData($payloadBytes, [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    } finally { $key.Dispose() }
    $envelope = [ordered]@{
        Payload = [Convert]::ToBase64String($payloadBytes)
        Signature = [Convert]::ToBase64String($signatureBytes)
    }
    $contents = $utf8.GetBytes((ConvertTo-Json -InputObject $envelope -Compress) + [Environment]::NewLine)
    [void](Read-UpdaterBootstrapManifest $contents $certificate.RawData)
} finally { $certificate.Dispose() }

$temporary = $outputPath + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
try {
    [IO.File]::WriteAllBytes($temporary, $contents)
    if ([IO.File]::Exists($outputPath)) {
        [IO.File]::Replace($temporary, $outputPath, [NullString]::Value)
    } else {
        [IO.File]::Move($temporary, $outputPath)
    }
} finally { [IO.File]::Delete($temporary) }
Write-Output $outputPath
