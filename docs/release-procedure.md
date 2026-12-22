<!-- Launcher (documentation) - docs/release-procedure.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher release procedure

Start with [Build and test Launcher](build.md) to configure the x64 build and
run the application tests. Use the configured Release build for the packaging
commands below.

The two license sources stay in version control:

- `licenses/Prerelease.txt`: restricted evaluation terms, selected by default.
- `licenses/Release.txt`: community terms for the official Beta and Release tracks
  and their corresponding source.

Every binary download contains the selected document under the common name
`LICENSE.txt`, alongside the unchanged `THIRD-PARTY-NOTICES.txt`. The source-root
`LICENSE.txt` identifies the current source terms; it is not the file copied
into binary downloads. Both canonical documents remain in source control.

The build configuration `Release` means optimized binaries.
`LAUNCHER_DISTRIBUTION_KIND` is required and sets the distribution stamp and
legal terms. The Windows development presets explicitly select `Prerelease`.
The package targets pass the requested kind, including `Release` for a final
package.

## Choose a package

| Goal | Build target | Inputs beyond the normal build |
| --- | --- | --- |
| Test your changes in a locally installable ZIP | `LauncherPackagePrerelease` | A Git checkout. The default build can create this package without a signing key. |
| Create a numbered Beta for distribution | `LauncherPackageBeta` | A packing-list signer and its public certificate. The target runs CTest on the numbered build. |
| Create a final Release | `LauncherPackageRelease` | A packing-list signer and its public certificate, an even minor source version, and a clean checkout at its trusted signed tag. |

Use the local prerelease for a contribution or to learn the packaging flow.
Check the terms in the resulting ZIP before sharing it. The community license
for the public source and the evaluation notice generated for a local
prerelease package are described in the [source license notice](../LICENSE.txt).
Use your own package identities and signing credentials when distributing a
modified build under the community terms. The official Launcher download and
Updater tracks are managed by the Launcher publisher.

## Packaging entry points

In the initialized x64 PowerShell from the build guide, run this from the
repository root for a first package:

```powershell
cmake --build --preset release --target LauncherPackagePrerelease
```

Wait for `Checked Prerelease ZIP`, `SHA-256`, and the handoff record in the
output. On success, the ZIP and its extracted
stage are siblings under `build/packages/Prerelease-<version>/shipping/Release`.
The ZIP contains `Install.cmd`, `Portable.txt`, and the versioned payload folder.
Extract the complete ZIP and start with the [Setup guide](installer.md). A
separate Windows test account or VM lets you try a clean Setup and uninstall
without using your daily installation. For a portable trial, an adjacent
`Launcher.toml` gives the copy a separate configuration.

`LauncherStage` builds the package executables and stages the explicit payload
under `build/windows-x64/shipping/Release` for the default Release preset.
`LauncherZip` depends on that stage and creates the ZIP beside it.
`LauncherShippingCheck` depends on the ZIP and runs package, isolated installer
and wizard checks. Run the application test suite separately with CTest. These
targets call
`tools/stage-shipping.ps1` with `-Action Stage|Zip`. The `Release` distribution
kind also supplies the final-release checks.

The stage is regenerated from the install payload. Store personal configuration
and any edits from a trial run in a separate directory before restaging. Stage
and ZIP builds require the Release configuration and reject instrumentation.

The explicit distribution targets are `LauncherPackagePrerelease`,
`LauncherPackageBeta`, and `LauncherPackageRelease`, with a shared driver taking
`-Kind Prerelease|Beta|Release`.
These names distinguish distribution type from the optimized `Release` compiler
configuration used by all three. Release builds compile the in-tree C++ code
with MSVC `/GL` and link the C++ executables with `/LTCG` for whole-program
optimization. The targets call `tools/package-distribution.ps1`, which
uses the pending number in a separate tree under `build/packages`. Retrying
the same candidate reuses that tree and number.
The driver uses the checkout's `build/tmp` for temporary files during the build,
staging, and installer checks. It prints the completed ZIP path and SHA-256.
The invoking Ninja build tree is not reconfigured recursively. The source's
three-part version stays in CMake and vcpkg. Numbered Prerelease and Beta
packages share the package sequence. Each executable uses its own File Version
sequence. The signed ZIP identifies the exact files that ship together, and
each reused executable retains the Git provenance of its original build.

Use the export command to copy the checked ZIP to an existing directory outside
the build tree. For a standalone handoff, pass the compiled suite executable.

```powershell
.\tools\export-launcher-build.ps1 -SourcePath $checkedZip -DestinationDirectory $handoffFolder
```

The copy issues the executable or package number and records the exact hashes.
An identical repeat uses the existing record. Failed builds and checks leave
the numbers pending.
Back up `launcher-packages` in Git's common directory when moving the
packaging role to another machine. Linked worktrees share those records. The
direct driver accepts `-StateDirectory` for a separately preserved location.
A special update uses `-Kind Prerelease -DistributionKind Special` with an explicit
third-component source version; it uses evaluation terms and retains the old EXE.

Packaging is one step in the release process. It does not decide that a candidate
is final, change source versions, create a tag, publish a download or advance
development to the next version.

## Executable versions and signing

Each shipped executable has an independent four-part File Version. Its Product
Version is the full version of its origin package. The checked handoff record
lists each executable's File Version and SHA-256. The retained Launcher EXE is
named using its File Version, with trailing zero build components omitted.

Select `-Rebuild` for every executable affected by changed inputs, including
shared code, embedded distribution metadata, and signing changes. Reuse the
issued bytes of each unchanged executable. Rebuild Setup when changing its
packing-list signer. See [Version numbering](version-numbering.md) for context
prefixes and recovery of an issued record.

To enable Authenticode signing for Release builds, set `LAUNCHER_SIGN_EXE_SCRIPT` to the
path to a local PowerShell script. The script receives the executable path as
its only positional argument, signs the file in place, and reports failures.
Set `LAUNCHER_SIGNED_EXE_DIRECTORY` to a durable directory and back it up with
the package state. The build reuses the exact signed file from this directory
when its component version and unsigned hash match. A different executable
under an existing component version fails the signing step. For a previously
signed package, keep the original checked ZIP for redistribution.

Configure `LAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE` with a DER public RSA
certificate and `LAUNCHER_SIGN_PACKING_LIST_SCRIPT` with a local PowerShell
script. The script receives the packing list path and the output signature path
as positional arguments. It writes DER CMS `SignedData` with detached `id-data`
content and one SHA-256 signer, including the signer certificate. The signature
covers the exact list bytes. The build verifies the signature
against the configured certificate before staging. Authenticode signing and
Beta or Release packaging require these settings.

See [Configure release signing](release-signing.md) for the first-time signer
setup, a CMake command, and examples of the two local signing scripts.

`Launcher.payload.sha256` identifies the exact executable and script inputs to
the extracted package, including the final signed bytes of Launcher, Drop, and
Extractor. `Launcher.payload.p7s` authenticates the list. Both files stay in the
download. Setup pins the certificate and can be reused across packages carrying
different lists signed by that certificate. For unsigned development builds,
Setup embeds one digest authenticating the external list.

Fast rollback still requires byte-identical installed companion files. Sign the
completed ZIP separately when publishing it for archive recovery.

## Shared Updater Client

Check [startup protocol compatibility](windows-relaunch.md#supervised-protocol-2)
when changing either side of the Launcher handoff. The EXE advertises
`SupervisedProtocol` value `2` in its version resource independently of the product
version. The running-drawer query protocol and the Setup startup-plan schema
are separate contracts.

For a release that changes startup communication, test the signed client
upgrade from the version users already have. Include a real Setup upgrade
with a default drawer and a second, explicitly named profile. Check that
both restart with the correct editable TOML and that clearing the Start
checkbox leaves them stopped. Exercise a bad profile, a corrected retry
and a slow startup. Verify that a successful drawer stays running when
another needs a retry. See [installer behavior](installer.md#when-updater-watches-the-first-start)
and the [Finish handoff](windows-relaunch.md#first-launch-after-an-updater-install).
A development hard-link switch skips Setup and cannot verify that handoff.

**About → Check now** uses the installed updater in Launcher's scope. For
missing-helper downloads, set `LAUNCHER_UPDATER_BOOTSTRAP_MANIFEST_URL` to
`https://updates.dlugosz.enterprises/downloads/shared-updater/bootstrap.json` and
`LAUNCHER_UPDATER_BOOTSTRAP_SIGNING_CERTIFICATE` with the project's public RSA
certificate in DER format. The package driver forwards both values.

The project certificate can be self-signed with a long validity period.
Launcher embeds the public DER certificate as the named
`UPDATER_BOOTSTRAP_PROJECT_CERTIFICATE` resource. The bootstrap script reads
that resource from the Launcher executable and verifies signatures using
its public key directly. Keep the private key in the release operator's
signing environment, with a protected backup.

Run [`sign-updater-bootstrap.ps1`](../tools/sign-updater-bootstrap.ps1) using
the final Authenticode-signed Shared Updater Setup and its versioned HTTPS URL.
Pass the project certificate's thumbprint in `-ProjectSignerThumbprint` and
the local manifest destination in `-Output`. The Production bootstrap selects
the latest Release Setup, or the latest approved Public Beta before the first
Release. Publish the exact Setup at its versioned URL on Production first,
verify the public download against the signed manifest, then atomically replace
`bootstrap.json` on Production. The manifest contains
the exact Setup size and SHA-256, the current Authenticode signer fingerprint,
and an expiry date. The tool defaults to 365 days. Refresh the manifest
before it expires, and sign a new one whenever Setup or its signer changes.
Keep the versioned Setup downloads used by older Launcher builds available.

Builds can still use a fixed Setup URL and signer fingerprint through
`LAUNCHER_UPDATER_SETUP_URL` and `LAUNCHER_UPDATER_SIGNER_SHA256`. A configured
manifest takes precedence.

To include archive recovery, set `LAUNCHER_ARCHIVE_SIGNING_CERTIFICATE` to the
DER public certificate used to verify Launcher ZIP signatures. The package
includes its immutable catalog build ID and publisher pin. By default a
prerelease ZIP uses `launcher-development-` followed by the version with
hyphens in place of dots. Set `LAUNCHER_ARCHIVE_BUILD_ID` for a directly
configured package when using a different catalog ID. Publish the same ID in
the Atom feed, and sign the completed ZIP with the matching private key.
Keep its detached `.zip.sig` available for recovery.
Set `LAUNCHER_ARCHIVE_ADDITIONAL_SIGNING_CERTIFICATE` to a second DER RSA
public certificate if the current and previous archives can have different
signers. The package driver forwards both files to its isolated build.
Configure both approved archive signers in Launcher packages that participate
in cross-signer recovery.

`LAUNCHER_UPDATER_INFO_URL` sets the HTTPS page to open when the bootstrap is
blocked or fails. With the download settings empty, Check now opens this page
directly when the updater is missing. The current default is the published
Shared Updater downloads page. Portable Launcher opens the Launcher downloads
page defined in `src/updater_integration.cpp`. Review both destinations when
preparing an independent distribution.

Installed Launcher looks for the updater about one second after startup and
normally invokes it every 24 hours and 15 minutes while it stays open. Launcher
requires Updater Client 1.0.29 or later for the publisher command line. If the
Client is missing or older and automatic checks are enabled, Launcher offers
setup once per Windows user and install scope. Accepting the embedded bootstrap
starts the first automatic check as soon as Setup succeeds. The bootstrap verifies
that Setup supports the publisher command line before launching it. Builds without an embedded bootstrap
offer the download page and look for the installed Client every five minutes
after opening it. **About → Check now** remains available after dismissal.

The updater decides whether a scheduled network check is due. If the request
fails, Launcher uses a one-hour retry or the longer delay requested by the
server.

## Candidate iteration

1. Build a candidate from the reviewed source. Run the full CTest suite and
   shipping checks, including the relevant native and installer scenarios.
   See [Build and test Launcher](build.md#automated-checks).
2. Use `LauncherPackagePrerelease` for evaluation packages. Numbered package
   identities have a fourth component, such as `1.1.0.8`. The build carries
   that pending number until the first handoff.
3. For the official public Beta track, build the numbered package using
   `cmake --build --preset release --target LauncherPackageBeta`. The target
   runs the full Release test suite and shipping checks against that numbered
   build before reporting its package as complete. Verify the ZIP includes the
   community `LICENSE.txt`, preserve its SHA-256, and publish the corresponding
   source alongside the signed artifact. Assign the resulting build to `beta`
   in the catalog.
4. When the candidate is accepted, perform the final version/commit/tag steps
   below. Full testing and beta feedback precede this promotion; the rebuilt
   final distribution still needs artifact and final-mode validation.

## Prepare and verify the release commit

1. Confirm the community terms in `licenses/Release.txt` and identify the source
   corresponding to the Release package.
2. Set the same three-part source version in `CMakeLists.txt` and `vcpkg.json`
   when moving to a new series. An official release uses an even minor version,
   such as `1.2` after development `1.1`. Choose the four-part package version
   independently. `1.2.0.3` and `1.2.1.0` can both use the `1.2.0` source series.

   The mechanical source-version step is:

   ```powershell
   .\tools\set-release-version.ps1 -Action PrepareRelease
   ```

   This selects the next even minor and updates both files together. Package
   revisions within that series use the release driver and its package ledger.
3. Confirm the candidate testing and any beta feedback are complete. Keep
   `LAUNCHER_DISTRIBUTION_KIND=Prerelease` during candidate preparation. If code changes
   are needed, return to candidate iteration before designating the final release.
4. Commit the approved version, license, source, and documentation changes.
   Ensure the working tree is clean, including untracked source files. Preserve
   other work separately rather than discarding it to satisfy this check.
5. Create an annotated, signed tag on that exact commit using the authorized
   release signing identity. Configure Git to use that key before tagging.
   For the example version, create and verify the tag from the release checkout:

   ```powershell
   git status --porcelain --untracked-files=normal
   git tag -s v1.2.0.3 -m "Launcher 1.2.0.3"
   git -c gpg.minTrustLevel=fully verify-tag v1.2.0.3
   git rev-parse HEAD 'v1.2.0.3^{commit}'
   ```

   The status command should print nothing, and `rev-parse` should print the same
   commit twice. For an OpenPGP setup, choose your signing key with
   `git config --local user.signingkey <key-fingerprint>` and make sure the build
   machine's GPG keyring trusts the release signer. Git tag signing is independent
   of the Windows signing certificates used for the package. See the
   [Git tag reference](https://git-scm.com/docs/git-tag) for signing backends.

   Use the exact four-component package version in its tag. Git signature
   verification must succeed at minimum trust `fully` on the build machine.
   A lightweight tag, unsigned tag, untrusted signature, older commit's tag,
   differently named alias, or unrelated version tag is insufficient.

## Build the public distribution

In the initialized x64 developer terminal, select the release package and
build it after the tag exists:

```powershell
.\tools\package-distribution.ps1 -Kind Release -PackageVersion 1.2.0.3 `
    -CallingBuildDirectory build\windows-x64 -ReusePackage 1.2.0.0 -Rebuild Drop
```

The driver selects `licenses/Release.txt`, prepares matching download README text,
builds Launcher with the tagged commit identity, stages the explicit
CMake install payload, makes the ZIP, and verifies it. Packaging checks the
final license, even minor version, matching source/manifest versions, clean
tree, and exact trusted signed tag again before replacing any prior output.
The example builds a changed Drop for package `1.2.0.3` and reuses issued
executables from `1.2.0.0`. Omit `-ReusePackage` for a fresh set of executables.
For a documentation-only package, use `-ReusePackage` with no `-Rebuild` list.
Setup can be reused when it accepts the configured packing-list signer. An
unsigned Setup pins its specific packing list and is rebuilt. Verify each EXE
against the checked handoff record before publishing.

Run the appropriate automated checks against this final rebuilt mode, including
startup, version/Git provenance and final-release installer behavior. Candidate
beta results do not by themselves verify the changed final metadata and
installation policy. A metadata-only promotion need not repeat external beta
testing. If final validation finds a code problem, return to the candidate cycle;
do not move or reuse a published release tag for different contents.

The driver reports the ZIP under its isolated build's
`shipping/Release/Launcher-R<package-version>-windows-x64.zip`. The EXE inside
is named for its File Version. `Launcher.package.json` supplies the package
number, catalog Build ID, and executable name. The Setup packing list covers
that file alongside the corresponding EXE hashes.

Publish the compatible Shared Updater Client before marking numbered Launcher
packages as offered. Set `requires = ["launcher-package-version"]` on those
catalog entries so earlier clients can filter them. Keep that capability off
historical packages. See [Version numbering](version-numbering.md).

Set `$payload` to the versioned payload directory next to that ZIP. Inspect
the executable versions and signatures from the actual shipping files.

```powershell
Get-ChildItem -LiteralPath $payload -Filter '*.exe' | ForEach-Object {
    [pscustomobject]@{
        File = $_.Name
        FileVersion = $_.VersionInfo.FileVersion
        FirstPackage = $_.VersionInfo.ProductVersion
        Signature = (Get-AuthenticodeSignature -LiteralPath $_.FullName).Status
    }
}
```

Expect `Valid` for each executable in an Authenticode-signed distribution.
Extract the checked ZIP in a test account or VM. Run the portable EXE with
its own adjacent config, then exercise Setup on a clean test installation.
Confirm **About… → Copy details** reports the expected version, distribution,
and release commit. Test an upgrade from the intended previous build, confirm
that Setup preserves the profile and starts the new application, and check
repair and uninstall in the test installation.

The ZIP opens onto the versioned payload folder plus the generated outer
`Install.cmd` and `Portable.txt`. Check that both outer files name the packaged
version and that setup still resolves its helpers inside the payload folder.
Explicit compiled distribution status
controls installer retention; neither the optimized build configuration nor an
even minor number by itself authorizes deleting an earlier executable.
After successful activation, a final release removes verified older Launcher
executables in the selected installation. Registered Setup retains one exact
copy of the previous executable recorded in the scoped update receipt when its
numeric version and SHA-256 match. A matching same-byte repair also retains that
copy if it is still present. After **Keep this version**, Updater can retire
that copy if both exact signed ZIPs remain available in the catalog. Launcher
maintenance verifies both ZIPs again before removing the retained executable.
**Launcher Update History and Recovery** can then restore the previous version
from the signed archives. Setup preserves equal or newer versions and personal
settings.
Confirm the downloaded-layout license and build details, retain its SHA-256,
and export the verified ZIP with `tools/export-launcher-build.ps1` before
publishing it. Publish the intended commit and signed tag together under the
authorized repository/release workflow. Packaging does not create tags, push
commits, or publish releases on its own.

## Publish to Shared Updater

The publisher needs access to the download host and the catalog repository.
The Client and Server guides below live in sibling source checkouts.

1. Read `Launcher.archive.json` in the checked payload folder. Use its `Build`,
   `Version`, and `Platform` in the catalog. Keep the exact version label from
   that record, including the original short label for historical archives.
   The executable name follows its File Version independently.
2. [Sign and verify the completed ZIP](release-signing.md#sign-the-zip-for-shared-updater).
   For the official **archive signatures**, Development uses the self-signed
   Development key, Release uses the Certum key, and Beta may use either.
   This is a publishing rule. The Client accepts either configured archive
   signer independently of track, so verify the selected key before upload.
   Keep the original ZIP and `.zip.sig` together. Use `Get-Item` to record
   the ZIP's `Length` and `Get-FileHash -Algorithm SHA256` for its catalog hash.
3. Put the ZIP, `.zip.sig`, and build information at their final HTTPS URLs.
   Attach or link the matching source for public Beta and Release. Add the
   `launcher` installer build and its `windows-x64` ZIP artifact to the catalog,
   using the version, build ID, byte count, and SHA-256 you recorded. Set
   `requires = ["launcher-package-version"]` when the ZIP contains
   `Launcher.package.json`. Assign the intended
   `development`, `beta`, or `release` track separately from the build entry.
   See [Launcher Setup and recovery](../../Shared-Updater-Client/INTEGRATION.md#launcher-setup-and-recovery)
   for the client handoff.
4. Publish a staging or targeted test catalog using the Server's
   [catalog publication procedure](../../Shared-Updater-Server/docs/catalog.md#staging-and-production-publication).
   Check that the resulting feed gives the intended track the exact build ID,
   version, URL, size, and hash. Fetch the hosted ZIP and `.zip.sig` and verify
   them as a pair with the published signer. Preserve prior artifacts and
   catalog entries needed for recovery when moving a track to a new build.
5. Rehearse with a test installation following the selected build. Upgrade
   from the intended previous build.
   Confirm Setup targets the right scope, preserves the profile, and relaunches
   the expected version. Test **Keep this version** and **Revert** in separate
   runs where the archive pair supports recovery. If companion files changed,
   verify archive Revert restores those files as well as the previous EXE.
6. Activate the reviewed production catalog and repeat the live feed and hosted
   artifact checks from step 4.

## Resume development

After preserving the release, advance both project version files to the next
odd minor series, such as `1.3.0`, and explicitly restore the default mode:

```text
.\tools\set-release-version.ps1 -Action NextDevelopment
cmake --preset windows-x64 -DLAUNCHER_DISTRIBUTION_KIND=Prerelease
```

Then return to [Dogfooding Launcher](dogfooding.md). This restores
the prerelease evaluation document in generated builds and distributions.
Do not rewrite or reuse the release tag for later development commits.
