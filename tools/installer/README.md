<!-- Launcher (support tools) - tools/installer/README.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher Setup maintainer notes

For portable use, installation, upgrades, repair, and removal, see the
[Launcher Setup guide](../../docs/installer.md). The same guide ships as
`docs\Installer.html` and `docs\Installer.md`.

## Which entry point to use

- Test a download through the generated outer `Install.cmd` or the native
  `Launcher Setup.exe` inside its payload. The root wrapper finds the exact
  versioned folder and waits for Setup. The native launcher starts the
  `Install.ps1` wizard in the initiating user's context.
- For an all-users install, the wizard starts the native Setup worker with
  elevation. The native worker authenticates the packing list, verifies and
  holds the referenced payload files open, then starts `Worker.ps1`. A personal
  install uses a PowerShell worker under the initiating account.
- Use the repository's `tools/accept-build.ps1` for the local workflow in
  [Dogfooding](../../docs/dogfooding.md). `tools/install-release.ps1` is a
  checkout helper for putting release files in a developer installation. It
  can retain the currently active build with `-KeepActive`. Use the shipped
  Setup for a normal install or upgrade with Windows registration and recovery.
- Use the installed `Uninstall.cmd` or Windows **Installed apps** to remove
  a registered installation. Both reach `Maintenance.ps1` for the selected
  installation.

## Read-only checks and layout

`Install.cmd -DiscoveryOnly` prints real discovery as JSON without opening a
window or changing anything. `Install.cmd -ValidateUi` constructs all six pages
with synthetic findings, checks the choices and DPI layout, and disposes the
controls without displaying a window or installing files.

`-RenderDirectory <absolute-folder>` exports six PNG pages and `dpi-layout.json`.
`-RenderDetails` expands discovery. `-RenderDpi 96|120|144|192` exercises scaled
layout; the report distinguishes simulated layout DPI from actual window DPI.
Only the explicit render option writes those validation artifacts.

Run `cmake --build --preset release --target LauncherShippingCheck` from the
configured repository to exercise the actual staged scripts, ZIP contents,
file operations, process and shortcut behavior, worker decisions, and wizard
pages. The checks use isolated fixtures and run without UAC or changes to a
normal installation or personal profile.

## Querying and closing drawers

`Open-LauncherInstancePipe` in [Processes.ps1](Processes.ps1) opens a Connect v2
conversation. The PowerShell class `LauncherInstancePipe` sends and receives
strict UTF-8, one message per write. [WindowTextQuery.cs](WindowTextQuery.cs)
supplies Win32 bindings and a process-wide serial counter. Setup and Updater
verify that installed filename.

Collect each verified drawer's restart arguments and end the conversation
with `Close()`, which requires `closed`.
Dispose the client even if a request fails. Close older drawers before
upgrading across the protocol change.

Only after collecting all arguments does Setup revalidate the processes and
request `Shutdown()` on fresh connections. Elevated maintenance can run under
a different logon and sends a bounded `WM_CLOSE` to each reverified window.
Wait for process exit before replacing files. See the
[installer lifecycle](../../docs/windows-relaunch.md#installer-lifecycle).

## Where to make a change

| Area | Source |
| --- | --- |
| Scope selection, wizard, and worker coordination | [`Install.ps1`](Install.ps1), [`Presentation.ps1`](Presentation.ps1), [`Worker.ps1`](Worker.ps1) |
| Native entry points and packing-list verification | [`LauncherSetup.cpp`](LauncherSetup.cpp), [`CMakeLists.txt`](CMakeLists.txt) |
| Installation discovery and process inspection | [`Discovery.ps1`](Discovery.ps1), [`Processes.ps1`](Processes.ps1) |
| File deployment, Windows registration, and track enrollment | [`Deployment.ps1`](Deployment.ps1), [`Registration.ps1`](Registration.ps1) |
| [Running instance pipe](../../docs/windows-relaunch.md#contacting-a-running-dock), graceful shutdown, restart, and shortcuts | [`Lifecycle.ps1`](Lifecycle.ps1), [`Processes.ps1`](Processes.ps1), [`WindowTextQuery.cs`](WindowTextQuery.cs) |
| Portable profile transfer | [`PortableProfile.ps1`](PortableProfile.ps1) |
| Repair, rollback, and uninstall | [`Maintenance.ps1`](Maintenance.ps1) |
| Signed archive verification and interrupted-restore handling | [`ArchiveRecovery.ps1.in`](ArchiveRecovery.ps1.in), [`ArchiveRestoreJournal.ps1`](ArchiveRestoreJournal.ps1) |
| Download and verification of the missing Shared Updater Client | [`UpdaterBootstrap.ps1.in`](UpdaterBootstrap.ps1.in) |

`Lifecycle.ps1` provides PowerShell help for its functions. When editing a
shipped helper, follow the corresponding entry point through the table above,
then run the shipping checks against the rebuilt payload.
