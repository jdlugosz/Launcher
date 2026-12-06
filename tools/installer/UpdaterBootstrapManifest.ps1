# Launcher (support tools) - tools/installer/UpdaterBootstrapManifest.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

function Get-UpdaterBootstrapSha256($Value) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try { [BitConverter]::ToString($hash.ComputeHash($Value)).Replace('-', '') }
    finally { $hash.Dispose() }
}

function Assert-UpdaterBootstrapHttps([uri] $Uri) {
    if (!$Uri.IsAbsoluteUri -or $Uri.Scheme -cne 'https' -or !$Uri.Host -or $Uri.UserInfo -or $Uri.Query -or $Uri.Fragment) {
        throw 'Use a direct HTTPS download URL without credentials, a query, or a fragment.'
    }
}

function Read-UpdaterBootstrapProjectCertificate([string] $LauncherPath, [string] $ExpectedSha256) {
    if (![IO.Path]::IsPathRooted($LauncherPath)) { throw 'Use the full path to the Launcher executable.' }
    if (!('LauncherBootstrap.ProjectCertificate' -as [type])) {
        Add-Type @'
using System;
using System.IO;
using System.Runtime.InteropServices;
namespace LauncherBootstrap {
    public static class ProjectCertificate {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern IntPtr FindResourceW(IntPtr module, string name, IntPtr type);
        [DllImport("kernel32.dll", ExactSpelling=true)]
        static extern uint SizeofResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32.dll", ExactSpelling=true)]
        static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32.dll", ExactSpelling=true)]
        static extern IntPtr LockResource(IntPtr data);
        [DllImport("kernel32.dll")]
        static extern bool FreeLibrary(IntPtr module);

        public static byte[] Read(string path) {
            IntPtr module = LoadLibraryExW(path, IntPtr.Zero, 0x60); // Image resource and exclusive data mapping.
            if (module == IntPtr.Zero) throw new IOException("Cannot open the Launcher resource module.");
            try {
                IntPtr resource = FindResourceW(module, "UPDATER_BOOTSTRAP_PROJECT_CERTIFICATE", new IntPtr(10));
                uint size = resource == IntPtr.Zero ? 0 : SizeofResource(module, resource);
                if (size == 0 || size > 16384) throw new IOException("Invalid bootstrap project certificate resource.");
                IntPtr loaded = LoadResource(module, resource);
                IntPtr data = loaded == IntPtr.Zero ? IntPtr.Zero : LockResource(loaded);
                if (data == IntPtr.Zero) throw new IOException("Cannot read the bootstrap project certificate.");
                byte[] certificate = new byte[size];
                Marshal.Copy(data, certificate, 0, certificate.Length);
                return certificate;
            } finally { FreeLibrary(module); }
        }
    }
}
'@
    }
    $certificate = [LauncherBootstrap.ProjectCertificate]::Read($LauncherPath)
    if ((Get-UpdaterBootstrapSha256 $certificate) -ine $ExpectedSha256) {
        throw 'The bootstrap project certificate does not match the Launcher build.'
    }
    return ,$certificate
}

function Read-UpdaterBootstrapManifest([byte[]] $Content, [byte[]] $Certificate,
        [DateTimeOffset] $Now = [DateTimeOffset]::UtcNow) {
    if ($Content.Length -lt 1 -or $Content.Length -gt 16KB) { throw 'Invalid bootstrap manifest size.' }
    $utf8 = [Text.UTF8Encoding]::new($false, $true)
    $envelope = ConvertFrom-Json -InputObject $utf8.GetString($Content)
    $payload = [Convert]::FromBase64String($envelope.Payload)
    $signature = [Convert]::FromBase64String($envelope.Signature)
    $publisher = [Security.Cryptography.X509Certificates.X509Certificate2]::new($Certificate)
    try {
        $key = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPublicKey($publisher)
        if (!$key) { throw 'The bootstrap project certificate must contain an RSA key.' }
        try {
            if (!$key.VerifyData($payload, $signature, [Security.Cryptography.HashAlgorithmName]::SHA256,
                    [Security.Cryptography.RSASignaturePadding]::Pkcs1)) {
                throw 'The bootstrap manifest signature could not be verified.'
            }
        } finally { $key.Dispose() }
    } finally { $publisher.Dispose() }

    $manifest = ConvertFrom-Json -InputObject $utf8.GetString($payload)
    $schema = $manifest.SchemaVersion
    $size = $manifest.Size
    $expires = $manifest.Expires
    if (($schema -isnot [int] -and $schema -isnot [long]) -or $schema -ne 1 -or
        $manifest.Package -cne 'shared-updater' -or
        $manifest.Version -cnotmatch '\A[0-9]{1,5}(?:\.[0-9]{1,5}){3}\z' -or
        ($size -isnot [int] -and $size -isnot [long]) -or $size -lt 1 -or $size -gt 64MB -or
        $manifest.Sha256 -cnotmatch '\A[0-9A-F]{64}\z' -or
        $manifest.SignerSha256 -cnotmatch '\A[0-9A-F]{64}\z' -or
        ($expires -isnot [int] -and $expires -isnot [long])) {
        throw 'The bootstrap manifest has invalid fields.'
    }
    if ($expires -le $Now.ToUnixTimeSeconds()) { throw 'The bootstrap manifest has expired.' }
    Assert-UpdaterBootstrapHttps ([uri] $manifest.Url)
    return $manifest
}

function Confirm-UpdaterBootstrapSetup([IO.Stream] $Setup, $Manifest) {
    if ($Setup.Length -ne $Manifest.Size -or (Get-UpdaterBootstrapSha256 $Setup) -cne $Manifest.Sha256) {
        throw 'Updater Setup does not match the signed bootstrap manifest.'
    }
}

function Assert-UpdaterBootstrapCompatibleVersion([version] $Version) {
    if ($Version -lt [version]'1.0.29') {
        throw 'Updater Setup does not support the publisher command line.'
    }
}
