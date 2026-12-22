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

Build and test in the standard Windows build tree. Configure the preset once
when migrating an existing tree. Rebuilds keep the pending revision until the
build leaves the tree through acceptance.

```powershell
cmake --preset windows-x64
cmake --build --preset release
ctest --preset release
```

Before switching away from a Setup installation, [check the pending
review](#check-the-setup-review). Updater can offer **Keep this version** only
while the active EXE matches the Setup receipt. Acceptance also updates
Launcher Drop, SVG Extractor and Icon Browser when present in the build.
Copy any unsaved text from Launcher Drop and close the companion tools
before running the script from the source checkout in your regular desktop
session. Running drawers restart with their original arguments.

```powershell
.\tools\accept-build.ps1
```

For a per-user installation, add
`-InstallDirectory "$env:LOCALAPPDATA\Programs\Długosz\Launcher"`. Double-check
the installation path before replacing the active build.

The script copies the checked executable from `build\windows-x64\Release` under its own
`Launcher-R<version>.exe` name. It verifies the SHA-256 hash, stages a hard
link, and atomically replaces the `Launcher.exe` directory entry. Older
numbered executables remain runnable under their original names. Use those
files for rollback or comparison. Development acceptance creates no
`Launcher.*.backup.exe` copy of the active executable. If an existing version
has different bytes, build the pending revision before accepting it. Reaccepting
identical bytes uses the existing numbered executable. The first handoff records
the version and hash under Git's common directory, outside the tracked source.
The next build picks up the next revision automatically. Acceptance itself
performs no build. For a separately checked ZIP, pass its staged payload folder
with `-SourceDirectory`.

The preset uses the same durable sequence as numbered prerelease and Beta
packages. Custom build contexts with numbering disabled can still produce
revision-zero builds. The acceptance script refuses to replace a numbered build
of that same source version with revision zero.

For a loose copy to share, give the tested EXE to
`tools/export-launcher-build.ps1` with an outside destination directory. The
export records the same handoff as a dogfood install.

Acceptance saves the restart arguments for every affected running instance
before requesting a graceful close. It waits for each process to exit, then
starts one replacement per stopped instance with its saved arguments. Each
distinct profile keeps its own drawer. If two saved argument strings select
the same file, ordinary startup can reveal the drawer already using it.
If the replacement fails, acceptance tries to restore already stopped instances
from their verified original executables. An instance that cannot report its
arguments needs to be closed manually before acceptance can proceed.
When crossing the Connect v2 boundary, close the old drawers with their
matching build first. The new tools only invite UTF-8 peers. Reopen any
explicit profiles after switching and verify them with the matching tools.

Omit `-ConfigurationPath` to preserve the running instances' configurations.
Use `-NoStart` when you want a successful acceptance to leave them stopped.
With no affected instance running, acceptance normally starts one default copy.

Personal settings are preserved. The first transition from a preserved
release saves a configuration snapshot and its runtime file when present,
and keeps any existing snapshot.

`Run-Launcher.cmd` starts the accepted installation. Pass a configuration path
to test with a different profile. Passing the active file reveals its drawer. The scripts request startup through the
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
initialized. For ordinary drawers, check for one new PID per distinct editable
profile and compare the restart arguments. An implicit default configuration
has no `--config` argument. Check the new processes' File versions
with `Get-Process -Id <pid>` and `MainModule.FileVersionInfo.FileVersion`.

To check the exact editable TOML even for the default dock, query the verified
process over its [instance pipe](windows-relaunch.md#contacting-a-running-dock).
The returned `Recovered` flag identifies a dock using its last working copy.
`Close()` ends the query and leaves the drawer running. Always dispose the
local handles, including on failure. For an interactive check that also
reveals every drawer, use `Launcher.exe +show-all --report`.

```powershell
foreach ($entry in Read-DogfoodInstances) {
    $dock = [LauncherSetup.RunningProcess]::Pin($entry.ProcessId)
    if (!$dock) { continue }
    try {
        if ($dock.Path -ine $active -or $dock.CreationTimeUtc.ToString('o') -cne $entry.CreationTimeUtc) { continue }
        $pipe = [LauncherSetup.InstancePipe]::new($dock.MainWindow, $dock.ProcessId, 5000)
        try {
            $profile = $pipe.ReadProfile()
            $pipe.Close()
            $profile
        } finally { $pipe.Dispose() }
    } finally { $dock.Dispose() }
}
```

## Check the Setup review

Development acceptance preserves the Windows uninstall registration, Setup's
recovery receipt and your update track. The version in the review window is
the **package** version. The EXE in that package can have a different file
version. In `Launcher.install-manifest.json`, use `LastUpdate.Current.Version`
to locate `Launcher-R<version>.exe` and verify its SHA-256 against
`LastUpdate.Current.Sha256`.

Run this offline check before and after acceptance in the desktop user's
session. For **Just me**, use `$env:LOCALAPPDATA\Programs` as the base
directory and change `machine` to `user`.

```powershell
$updater = Join-Path $env:ProgramFiles 'Długosz\Updater\Updater.exe'
$status = Start-Process -FilePath $updater -WindowStyle Hidden -Wait -PassThru `
    -ArgumentList 'Dlugosz Launcher --review-status --scope machine'
$status.ExitCode
```

Exit code `0` means no review is pending. Code `3` means Setup still awaits a
decision from this account. Treat any other result as unverified. If you want
to keep the Setup update, select **Keep this version** in **Launcher Update
History and Recovery** while `Launcher.exe` links to that verified build,
then check for `0`. If you have already switched away, use the retained-build procedure
below to restore that exact link for the review, then reaccept the checked
development build. Never edit the receipt to claim Setup installed a local EXE.

When the active EXE differs from a recorded Setup update, the script returns
the verified `DevelopmentOverride` path. `Launcher.development-override.txt`
binds the Setup transaction ID to the accepted EXE's SHA-256. Shared Updater
Client builds with change `14e98cd` suppress automatic reminders for that
exact pair. Manual review can still report `3`. **Updater 1.2.1.0 predates
this support** and can remind again while the review is pending. Reaccepting
the same build or choosing **Review later** won't settle that review.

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
