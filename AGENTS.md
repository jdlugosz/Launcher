# Launcher development installs

Use [Build and test Launcher](docs/build.md) for toolchain setup and the build
checks. Use the [Launcher release procedure](docs/release-procedure.md) for
packaging, signing, and publication.

Read [Dogfooding Launcher](docs/dogfooding.md)
before delivering a Launcher build to the desktop installation. Use a checked,
newly numbered prerelease and the repository's `tools/accept-build.ps1`.
In `C:\Program Files\Długosz\Launcher`, `Launcher-R<version>.exe` is the
retained build and `Launcher.exe` is its hard link. Switch only the hard-link
entry. Keep earlier numbered files for comparison and rollback, and never
make a backup copy of the active `Launcher.exe` during development acceptance.
Verify the active hard link, then check the expected version and profile for
each of the restarted Launcher instances in the interactive desktop session.
