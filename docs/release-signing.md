<!-- Launcher (documentation) - docs/release-signing.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Configure Launcher release signing

Start with the [release procedure](release-procedure.md) to choose a package.
A local prerelease can use the unsigned defaults. A Beta or Release requires
a signed Setup packing list. An official download also uses Authenticode on
all shipped EXEs and a detached signature on the final ZIP when offered through
Shared Updater.

Use signing identities you control for your own packages. The release tag
is signed by Git independently of the Windows and archive signatures. Keep
private keys, operator scripts, and the reusable signed EXE store outside
the source checkout. The CMake certificate inputs are public DER `.cer` files.

## Sign the Setup packing list

The example below uses an RSA certificate in the signing operator’s Windows
Current User Personal store (`Cert:\CurrentUser\My`). Set
`LAUNCHER_PACKING_CERT_THUMBPRINT` in the packaging terminal to that
certificate’s thumbprint. Export its public certificate to `PackingList.cer`.
For example, once the signing directory exists:

```powershell
$signingDirectory = 'C:\release\launcher'
$env:LAUNCHER_PACKING_CERT_THUMBPRINT = 'YOUR_CERTIFICATE_THUMBPRINT'
$packingCert = Get-Item -LiteralPath ('Cert:\CurrentUser\My\' + $env:LAUNCHER_PACKING_CERT_THUMBPRINT)
Export-Certificate -Cert $packingCert -FilePath "$signingDirectory\PackingList.cer" -Type CERT
```

Save the following as `Sign-PackingList.ps1` in the same directory.

```powershell
param([string]$Manifest, [string]$Signature)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Security
$certPath = 'Cert:\CurrentUser\My\' + $env:LAUNCHER_PACKING_CERT_THUMBPRINT
$cert = Get-Item -LiteralPath $certPath
if (!$cert.HasPrivateKey) { throw 'The packing-list signing key is unavailable.' }
$content = [Security.Cryptography.Pkcs.ContentInfo]::new([IO.File]::ReadAllBytes($Manifest))
$cms = [Security.Cryptography.Pkcs.SignedCms]::new($content, $true)
$signer = [Security.Cryptography.Pkcs.CmsSigner]::new($cert)
$signer.IncludeOption = [Security.Cryptography.X509Certificates.X509IncludeOption]::EndCertOnly
$signer.DigestAlgorithm = [Security.Cryptography.Oid]::new('2.16.840.1.101.3.4.2.1')
$cms.ComputeSignature($signer, $false)
[IO.File]::WriteAllBytes($Signature, $cms.Encode())
```

The build calls this script with Windows PowerShell 5.1 and verifies the
detached CMS signature against `PackingList.cer`. If you substitute your own
signer, keep the argument order and output format.

## Sign the executables

For a Windows-trusted download, set `LAUNCHER_EXE_CERT_THUMBPRINT` to the
code-signing certificate’s thumbprint and `LAUNCHER_TIMESTAMP_URL` to its
RFC 3161 timestamp service. Use the Windows SDK `signtool.exe` from the
x64 developer terminal. If it is outside `PATH`, use the full SDK path in the
script. See the [SignTool reference](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool).
Save this example as `Sign-Executable.ps1`.

```powershell
param([string]$Executable)
$ErrorActionPreference = 'Stop'
$tool = (Get-Command signtool.exe -CommandType Application).Source
& $tool sign /s My /sha1 $env:LAUNCHER_EXE_CERT_THUMBPRINT /fd SHA256 `
    /tr $env:LAUNCHER_TIMESTAMP_URL /td SHA256 $Executable
if ($LASTEXITCODE -ne 0) { throw "SignTool could not sign $Executable." }
& $tool verify /pa /tw $Executable
if ($LASTEXITCODE -ne 0) { throw "SignTool could not verify $Executable." }
```

Keep the certificate or hardware token available during the build. The build
signs a copy of each EXE, checks its version and signature, and caches its
signed bytes by component and version. The payload EXEs are signed before
Setup’s packing list is generated.

## Configure the build

In the x64 developer terminal, configure the normal build tree with your local
paths. Omit the EXE signing pair when rehearsing with only a packing-list signer
in a fresh build tree.

```powershell
$signingDirectory = 'C:\release\launcher'
$signingOptions = @(
    "-DLAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE:FILEPATH=$signingDirectory\PackingList.cer"
    "-DLAUNCHER_SIGN_PACKING_LIST_SCRIPT:FILEPATH=$signingDirectory\Sign-PackingList.ps1"
    "-DLAUNCHER_SIGN_EXE_SCRIPT:FILEPATH=$signingDirectory\Sign-Executable.ps1"
    "-DLAUNCHER_SIGNED_EXE_DIRECTORY:PATH=$signingDirectory\SignedExecutables"
)
cmake --preset windows-x64 @signingOptions
```

For Updater publication, include the archive certificate and any second
recovery certificate in this configure command. See the
[Shared Updater Client settings](release-procedure.md#shared-updater-client).
The package targets inherit the signing paths from this configured tree.
Run the chosen package target from the [release procedure](release-procedure.md#choose-a-package).

The signed EXE cache rejects different input bytes under an existing component
version. If a component changed, advance its version in the calling build as
described in the release procedure. For a package already published, preserve
the original ZIP and signature so an archived build remains byte-for-byte
reproducible.

## Sign the ZIP for Shared Updater

After `Checked … ZIP` appears, sign the complete ZIP with the RSA key
corresponding to the configured archive certificate. The sidecar is a raw
RSA PKCS#1 v1.5 signature over the ZIP using SHA-256. Name it by appending
`.sig` to the ZIP filename. The Setup packing-list `.p7s` is a separate
signature inside the ZIP.

For a publisher using OpenSSL with a PEM private key and the corresponding
PEM public key, run these commands with your ZIP and key paths.

```powershell
openssl dgst -sha256 -sign publisher-private.pem -out "$zip.sig" $zip
openssl dgst -sha256 -verify publisher-public.pem -signature "$zip.sig" $zip
```

Set `$zip` to the final checked archive path before running these commands.
For a non-exportable key, use the key provider to produce and verify the same
signature format. Publish only the ZIP, sidecar, and public release information.
The [release publication checklist](release-procedure.md#publish-to-shared-updater)
continues from the verified pair.
