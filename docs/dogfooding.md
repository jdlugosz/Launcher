<!-- Launcher (documentation) - docs/dogfooding.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Dogfooding Launcher

Start with [Build and test Launcher](build.md) to configure the x64 build and
run the relevant checks. This is the personal experience CI/CD procedure for
putting a checked build into daily use.

## Use an installed development build

Start with an existing installation on an NTFS volume. The acceptance script
defaults to the **All users** installation at
`C:\Program Files\Długosz\Launcher`. Routine acceptance works from your regular
desktop session when an administrator has granted your account Modify
permission on that Launcher folder and its contents.

For a per-user installation, select **Just me** in [Setup](installer.md) and
pass its directory with `-InstallDirectory`. The usual path is
`%LOCALAPPDATA%\Programs\Długosz\Launcher`.

Build a checked numbered prerelease from the initialized x64 developer terminal.
This is the local package for the Development track. For a full rebuild, use
the clean build and full test sequence in [Build and test Launcher](build.md#build-from-the-command-line)
before running the package target.

```powershell
cmake --build --preset release --target LauncherPackagePrerelease
```

The package driver prints the path to the checked ZIP. Use the staged payload
folder next to that ZIP, with the same name minus `.zip`. It contains the exact
checked executable and companion files, including signed copies when EXE signing
is configured. To keep the ZIP as a deliverable, copy it outside the build tree
and compare the copy's SHA-256 with the package driver's output. Keep the original
ZIP filename and record the matching package receipt or source commit.

The prerelease build also writes a matching `.IconBrowser.exe` file beside
the ZIP for desktop use. Leave it beside the staged folder so
`accept-build.ps1` can install it as `LauncherIconBrowser.exe`. Close the
installed Icon Browser before accepting a build that includes it.

In your regular desktop session, run the acceptance script from
the source checkout. For package `1.1.0.50`, the command is

```powershell
.\tools\accept-build.ps1 -SourceDirectory '.\build\packages\Prerelease-1.1.0.50\shipping\Release\Launcher-R1.1.0.50-windows-x64'
```

For a per-user installation, add
`-InstallDirectory "$env:LOCALAPPDATA\Programs\Długosz\Launcher"`. Double-check
the installation path before replacing the active build.

The script publishes the checked executable under its own
`Launcher-R<version>.exe` name. It verifies the SHA-256 hash, stages a hard
link, and atomically replaces the `Launcher.exe` directory entry. Older
numbered executables remain runnable under their original names. Use those
files for rollback or comparison. Development acceptance creates no
`Launcher.*.backup.exe` copy of the active executable. If an existing version
has different bytes, reserve another build number. Reaccepting identical bytes
uses the existing numbered executable.

Acceptance saves the restart arguments for every affected running instance
before requesting a graceful close. It waits for each process to exit, then
starts one replacement per stopped instance with its saved arguments. Two
instances of the same `Launcher.exe` keep their individual configurations.
If the replacement fails, acceptance tries to restore already stopped instances
from their verified original executables. An instance that cannot report its
arguments needs to be closed manually before acceptance can proceed.

Omit `-ConfigurationPath` to preserve the running instances' configurations.
Use `-NoStart` when you want a successful acceptance to leave them stopped.
With no affected instance running, acceptance normally starts one default copy.

Personal settings are preserved. The first transition from a preserved
release saves a configuration snapshot and its runtime file when present,
and keeps any existing snapshot.

`Run-Launcher.cmd` starts the accepted installation. Pass a configuration path
to test with a separate profile. The scripts request startup through the
desktop Explorer so Launcher uses the interactive user's profile. For the
installed and portable paths, see [Configuration and file locations](file-locations.md).

## Verify the running instances

After acceptance, confirm the expected File version is running in the
interactive desktop session. Run `fsutil hardlink list` on the installed
`Launcher.exe` to confirm the matching numbered name, and compare the active
file's SHA-256 to the staged EXE with `Get-FileHash -Algorithm SHA256`.
**About… → Copy details** shows the version and commit. The startup log records
the selected configuration. The acceptance script prints the active path,
numbered path, SHA-256, and number of stopped instances for comparison.

For a scripted check from the desktop session, the same installer helpers
can read each initialized instance's PID and restart arguments. Set `$install`
to the selected installation.

```powershell
. .\tools\installer\Discovery.ps1
. .\tools\installer\Lifecycle.ps1
$install = 'C:\Program Files\Długosz\Launcher'
$active = Join-Path $install 'Launcher.exe'
$restartContext = @{
    PackageDirectory = $install; DestinationDirectory = $install
    UserSid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    SessionId = [Diagnostics.Process]::GetCurrentProcess().SessionId
}
function Read-DogfoodInstances {
    $found = Get-LauncherDiscovery -PackageDirectory $install
    $found.Processes = @($found.Processes | Where-Object { $_.Path -ieq $active })
    Get-LauncherInstallationRestartPlan -Discovery $found @restartContext
}
```

Read this list before acceptance and again once the restarted drawers have
initialized. For an existing set of instances, check for the same count, new
PIDs, and the same restart strings including duplicates. An implicit default
configuration has no `--config` argument. Check the new processes' File versions
with `Get-Process -Id <pid>` and `MainModule.FileVersionInfo.FileVersion`.

Development acceptance switches the active EXE without rewriting the Windows
uninstall registration, Setup's recovery receipt, or your chosen update track.
Verify the active hard link and running images directly. Use Setup or Shared
Updater when testing their registration and recovery workflow.

The ordinary development build has revision zero. Accepting it over a numbered
prerelease of the same source version would make the updater consider the older
package an upgrade. The acceptance script refuses that replacement. Automatic
updates can stay enabled. See the [release procedure](release-procedure.md#packaging-entry-points)
for how prerelease and Beta packages reserve increasing numbers.

## Compare or switch back to a retained build

To compare versions, run their numbered executables directly. Use separate
configuration paths for concurrent comparisons. To make an earlier version
active again, stage a new hard link to its numbered file and replace only the
`Launcher.exe` entry. For the manual switch below, close all affected instances
first and reopen each one using its usual shortcut or configuration afterward.
For a registered update with a recovery record, see the
[Setup guide](installer.md#recover-an-earlier-version).

```powershell
. .\tools\installed-launcher.ps1
$install = 'C:\Program Files\Długosz\Launcher'
$active = Join-Path $install 'Launcher.exe'
$target = Join-Path $install 'Launcher-R1.1.0.50.exe' # Choose the retained version.
$stage = Join-Path $install ('.launcher-switch-' + [Guid]::NewGuid().ToString('N') + '.exe')
$lock = Enter-LauncherInstallationLock $install
try {
    $previous = Get-LauncherDevelopmentPredecessor $install
    New-LauncherReleaseLink $stage $target -RequireHardLink
    Move-LauncherSetupFile $stage $active ($null -ne $previous)
} finally {
    try {
        if (Get-LauncherEntry $stage) { [IO.File]::Delete($stage) }
    } finally {
        Exit-LauncherInstallationLock $lock
    }
}
```
