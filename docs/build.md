<!-- Launcher (documentation) - docs/build.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Build and test Launcher

Use a Windows x64 desktop to build Launcher from source, test changes, and try
them locally. The build and local evaluation package use tools and dependencies
available to contributors. Signing and publication are covered in the release
procedure at the end of this guide.

## Prerequisites

- Git for Windows and Visual Studio or Build Tools with **Desktop development
  with C++**, the Windows SDK, CMake, and Ninja. Use MSVC 14.51 or later with support
  for the compiler option `/std:c++23preview`.
- CMake 4.3 for the MSVC standard-library module build.
- PowerShell 7 (`pwsh`) for HTML guide generation. Setup itself runs on the
  Windows PowerShell 5.1 included with Windows.
- A bootstrapped vcpkg checkout. The [vcpkg manifest](../vcpkg.json) pins the
  registry baseline and includes toml++, LunaSVG, and PlutoVG. The checked-in
  presets enable the feature that installs Catch2 for tests.

## Get the source and dependencies

From the parent directory where you keep your source checkouts, run the commands
below. Launcher pins the JMDlib.Cpp revision in the submodule. Run the update
again after switching to a Launcher revision with a different pin.

```powershell
git clone https://github.com/jdlugosz/Launcher.git
Set-Location Launcher
git submodule update --init -- vendor/JMDlib.Cpp
```

If you cloned your GitHub fork directly, the relative submodule URL points to
your GitHub account. To use upstream JMDlib.Cpp, set the URL in your local Git
configuration before updating the submodule.

```powershell
git config --local submodule.vendor/JMDlib.Cpp.url https://github.com/jdlugosz/JMDlib.Cpp.git
git submodule update --init -- vendor/JMDlib.Cpp
```

Both compiler modes use JMDlib.Cpp. A source archive needs a copy of that
dependency at `vendor/JMDlib.Cpp` or an explicit path supplied with
`LAUNCHER_JMDLIB_CPP_SOURCE_DIR`. Configuration reads the dependency locally.
A source build can proceed without Launcher Git metadata. Formal release
packaging needs Git for version verification.

If you do not have vcpkg, use a location you can write to, for example
`C:\src\vcpkg`. Run this once in PowerShell from its parent directory.

```powershell
git clone https://github.com/microsoft/vcpkg.git
.\vcpkg\bootstrap-vcpkg.bat
```

The bootstrap downloads `vcpkg.exe`. The first CMake configure uses it to
download and build dependencies for `x64-windows-static`. Allow access to the
vcpkg checkout and its cache as well as the Launcher build directory. See the
[vcpkg setup guide](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started-vs#1---set-up-vcpkg)
for the tool installation.

The repository's [vcpkg configuration](../vcpkg-configuration.json) selects
a [toml++ overlay port](../vcpkg-overlays/tomlplusplus/portfile.cmake) built from
version 3.4.0. The port sets Meson's `cpp_std` to `c++20` so the compiled library
provides `toml::parse(std::u8string_view)`. The same recipe applies to fresh
checkouts, developer builds, and packaging builds. For a build tree previously
configured to skip dependency installation, run
`cmake --preset windows-x64 -DVCPKG_MANIFEST_INSTALL=ON` to pick up the overlay.

## Build from the command line

Open a dedicated **Developer PowerShell for Visual Studio** with the x64 host
and target selected, then return to the Launcher repository root. In the
commands below, use the path to your bootstrapped vcpkg checkout. In a regular
PowerShell terminal, set `VCPKG_ROOT` first, then run `. .\tools\enter-x64-dev.ps1`
from the repository root to initialize the developer environment and temporary
directory.

```powershell
$env:VCPKG_ROOT = 'C:\src\vcpkg'
& .\tools\set-build-temp.ps1
Get-Command cl.exe, cmake.exe, ninja.exe, pwsh.exe
cmake --preset windows-x64
cmake --build --preset release
ctest --preset release
```

For a full rebuild, use `cmake --build --preset release --clean-first` in place
of the build command above, then run the full CTest suite. The numbered
packaging target later creates its own fresh build tree.

Build tools and their child processes use the checkout's `build\tmp` for
`TEMP`, `TMP`, and `TMPDIR`. CTest sets the same directory for its tests, even
when invoked directly. `build.cmd` sets it for the build run, and the x64
PowerShell setup sets it for the dedicated build shell. When running a test
executable directly from another shell, call `tools\set-build-temp.ps1` first.
The directory is created on demand.

Run each command after the previous one succeeds. `VCPKG_ROOT` set this way
applies to the current terminal. Set it again in a new terminal or configure it
as a Windows user environment variable. If configure reports that it cannot
enter the vcpkg directory, check that the build process can access the full
checkout. If package installation fails, read
`build\windows-x64\vcpkg-manifest-install.log` for the underlying error.

The executable is `build\windows-x64\Release\Launcher.exe`. To build the
application target alone, use `cmake --build --preset release --target Launcher`.
For focused testing, give CTest a pattern, for example
`ctest --preset release -R '^Launcher\.HtmlGuides$'`.

To build the standalone Icon Browser, run
`cmake --build --preset release --target LauncherIconBrowser`. It writes
`LauncherIconBrowser.exe` to the same Release directory as Launcher. Build the
`Launcher` and `LauncherDrop` targets there to populate the full stock collection.

Run native tests from a normal Windows desktop session: their isolated fixtures
use temporary registry entries and test windows. Install-layout validation runs
in Release, RelWithDebInfo, and MinSizeRel because deployment requires an
optimized executable.

The `build.cmd` wrapper finds Visual Studio, initializes the x64 environment,
closes Launcher copies running from the standard build directory, then configures,
builds, and runs the selected configuration's full test suite. It defaults
to Release and accepts `Debug` and `RelWithDebInfo`.

To build against a separate JMDlib.Cpp checkout, configure with its path.
Clear the cached path with `-DLAUNCHER_JMDLIB_CPP_SOURCE_DIR=` to return to
the pinned checkout.

```powershell
cmake --preset windows-x64 '-DLAUNCHER_JMDLIB_CPP_SOURCE_DIR=C:/path/to/JMDlib.Cpp'
```

The `Release` compiler configuration selects optimized binaries.

For a contribution, keep the CTest result and any focused reproduction steps.
Include the build identity from **About… → Copy details** when reporting behavior
from a running copy. Use the [Setup guide](installer.md#portable-first-run) to
try a packaged copy with its own configuration, or the dogfooding procedure
below to accept it into an existing development installation.

## Build from VS Code

Open the repository folder. On a fresh checkout, run **Launcher: Configure x64**
from **Terminal → Run Build Task**. **Ctrl+Shift+B** runs **Launcher: Build
Release**, which builds the application. Both tasks initialize the MSVC x64
environment and preserve your chosen vcpkg checkout.

The **Launcher x64 PowerShell** terminal opens in `build\windows-x64`. There,
`ninja Launcher` builds the Release application. If using CMake Tools, select
the `windows-x64` configure preset and the `release` build preset.
The optional [Launcher TOML extension](../tools/vscode-launcher-toml/README.md)
highlights the application's `%` pragmas. Use standard TOML mode when you need
TOML language-server validation or formatting.

## Generate the guides

A normal build renders the bundled guides as standalone HTML in the build
configuration's `docs` folder. You can generate the guides with PowerShell 7
before compiling Launcher.

```powershell
pwsh -NoProfile -File tools/build-html-guides.ps1 -OutputDirectory build/html-guides
```

See [Generate PNG illustrations](preview-images.md) for the screenshot shortcut
and command-line rendering.

## Diagnostics

### Build identity and logs

**About… → Copy details** provides the full Git commit when available, version,
compiler configuration, UTC build time, and any recorded instrumentation. A
`+` after the short commit identifies a build from a modified tree. About uses
an exact, trusted signed version tag on the commit when one is available. See
the [release procedure](release-procedure.md#prepare-and-verify-the-release-commit)
for the tag checks.

The build stamp refreshes during compilation. CMake detects common sanitizer,
coverage, and profiling flags. If you instrument the executable with other
tools, set `-DLAUNCHER_BUILD_INSTRUMENTATION="Code coverage"` or another
descriptive label in the configure command. This option records a label in build
details and the Windows resource. Configure the instrumentation separately.
Instrumented builds cannot be packaged.

For installed and portable copies, the default logs are in
`%LOCALAPPDATA%\Długosz\Launcher`. The application log records startup, graphics,
and window activity. The filesystem journal records external version-discovery
errors as UTF-8 JSON lines with the timestamp, affected path, error code, and
diagnostic text. If you redirect the application log, the journal follows its
directory and filename stem.

```toml
[logging]
file = 'logs/launcher.log'
```

An explicit log path may be absolute or relative to the selected configuration.
Each application log entry occupies one line. Backslashes are doubled, line
breaks appear as `\r` and `\n`, and invisible characters can appear as
`\<NBSP>`, `\u{0}`, or `\u{1F}`. A malformed byte is shown as `\x` and exactly two
hexadecimal digits. The 4,096-byte message budget applies after escaping.
Launcher stops between complete characters or escapes and marks truncation.
The separate filesystem journal retains its JSON encoding.

The first logging request creates the logger. Early messages stay buffered
until the profile supplies the destination. An ordinary startup failure
before that point uses the initial log. A staged replacement reports failure
to the running drawer over the [startup pipe](windows-relaunch.md#supervised-protocol-2).
If a diagnostic itself throws, the fallback uses `OutputDebugStringW` with
the source location of the failed reporting call. Look in the debugger's
output window. This location identifies the reporting code. A TOML file,
line and column in a settings error identify the user's input.

Logs rotate at 256 KiB per segment. The latest backup has a `.1` suffix,
and older timestamped segments are retained for at least 48 hours. See
[Configuration and file locations](file-locations.md) for profile paths and
[External errors and useful diagnostics](manual/version-discovery/chapters/08-errors.md)
for journal retention and notification behavior.

### Automated checks

To exercise [startup, recovery and running-drawer commands](windows-relaunch.md)
after a Release build, run the following from the checkout.

```powershell
ctest --preset release -R 'Launcher\.(RestartHandoffNative|InstancePipe)|Startup diagnostics|Startup rejects|Connect v2|instance repl|Closing the conversation|A close reply|Show-all' --output-on-failure
```

The native fixture uses isolated profiles and temporary executable copies.
It checks simultaneous launches, hard links, installation boundaries, long
paths and the preferred editor. The pipe tests check the v2 invitation, exact
UTF-8 bytes, malformed messages and maximum-size replies with native and
Setup callers. They also distinguish ending a query from shutting down the
application. Startup tests cover UTF-8 diagnostics, message boundaries and
restart decisions. For a cross-language check, set `LAUNCHER_TEST_EXECUTABLE`
to the absolute path of the Release EXE and run the Shared Updater Client
test project. The version-scenario preset is separate and uses an instrumented
executable.

- Launcher calls its native integration checks **smoke tests**.
  `Launcher.exe +supervised --smoke-test --config <path>` initializes and draws a dock,
  then checks native geometry, icons, tooltips, input handling, tab selection,
  and drawing recovery. CTest runs it against dedicated or generated TOML
  fixtures and the repository's starter, examples, and color demo. These
  checks run under CTest. The [launch mode](windows-relaunch.md#launch-mode-and-early-errors)
  keeps malformed test invocations from opening a modal dialog. The build
  itself compiles and links the executable.
- `Launcher.TabStackingSmoke` checks page selection, exposed tab areas, and click
  ownership across multiple rows. Drawing recovery checks cover backbuffer
  recovery and simulate returning to the desktop from elevation.
- `Launcher.DisplayEdges` tests two orientations on each connected monitor.
  It uses isolated configurations and checks only their own logs. Its report
  identifies whether secondary-monitor and different-DPI coverage were available.
  The `LauncherNativeSmoke` CTest resource lock serializes desktop checks.
- CTest cleans up generated `*.runtime.toml` files in test locations. After a
  separate interactive test with a repository sample, run
  `cmake --build --preset release --target LauncherCleanTestRuntime`.
- Direct CTest smoke cases write to
  `<build>/test-logs/<configuration>/<test>/launcher.log`. Scripted cases
  that supply their own diagnostic filename keep their logs beside their
  generated fixtures. Smoke tests also use a separate settings fallback
  directory. For a standalone `--smoke-test` run, set
  `LAUNCHER_TEST_LOG_DIRECTORY` to an absolute output directory to choose
  the log explicitly. Without a configured log, a standalone run uses a
  per-process directory under `%TEMP%\Launcher-test-logs`.
- The native default-drawer test needs a real no-argument start. Its fixture
  sets `LAUNCHER_TEST_RECOVERY_DIRECTORY` to an absolute temporary directory
  so that recovery copies stay out of the developer's profile. Without
  that override, `--test-ui` uses the initial test log directory for recovery.

### Interactive probes

- `Launcher.exe --test-ui` gives the window a taskbar entry for automation and
  logs event counts after five seconds and on exit. `Launcher.exe --stop`
  closes running copies from the same executable path. The test UI, version
  scenarios, smoke tests and previews bypass normal profile matching.
- `LauncherFullscreenProbe.exe --display primary --duration-ms 2000` creates a
  temporary fullscreen window. Add `--focus-other-display` or `--cover` for
  those cases. Use `--color-key-overlay` separately to test a transparent
  overlay. Escape closes the probe early. Pass `--inspect-windows <output-path>`
  for a read-only UTF-8 report of foreground, taskbar, and visible ruler-overlay
  window metadata without window titles.
- `LauncherFullscreenEventsProbe.exe <Launcher.exe> <evidence-directory>`
  checks dock hit testing under ordinary and topmost windows, fullscreen
  transitions, and event routing with temporary configurations. It exercises
  cross-display behavior when another display is connected. Append
  `--no-suppression` to run just the ordering checks with fullscreen
  suppression disabled. This tool and the
  fullscreen probe are separate from the CTest suite.

## C++ modules and rendering dependencies

Launcher requires C++ modules. In each translation unit that uses the standard
library, import `std` before project headers. Put the corresponding standard
headers in the `#else` of `#ifndef __INTELLISENSE__`. Keep the JMD and Launcher
module imports alongside their header equivalents for IntelliSense. Both
paths use the same implementation.

Native targets use private precompiled headers for Windows SDK declarations.
Project code, imports, and third-party headers stay outside those PCHs.
`std_header_macros.hh` provides required C wrappers and standard
feature macros before import. When including a third-party library such as
toml++, Catch2 or LunaSVG, use the generated `seenthemall.hh` after the import
to prevent the library's standard headers from redeclaring imported names.
The [standalone compiler probe](../experiments/seenthemall/README.md)
reproduces this combination.

CMake runs the [adapter generator](../tools/generate-seenthemall.ps1) against
the selected compiler and dependencies, then tracks input changes during
builds. It writes the adapter under `generated/launcher` in the build directory.
The adapter depends on MSVC's header guards. Code that needs a new
standard-header macro should acquire the real definition before import.

Win32 manages the dock and menus, Direct2D draws shapes and bitmaps,
DirectWrite draws text, WIC decodes images, and the Windows Shell supplies
stock icons. The C++ runtime and vcpkg libraries link statically. Windows
system DLLs remain runtime dependencies.

## Implementation notes

- [Design notes](design-notes.md) record implementation decisions.
- The [version-discovery manual](manual/version-discovery/README.md) explains
  scanning, presentation, exact-file actions, and testing.

## Dogfooding

Use [Dogfooding Launcher](dogfooding.md) to put a checked build into daily use
and verify the running executable.

## Building a release

Use the [Launcher release procedure](release-procedure.md) to choose a
distribution kind, build and verify the package, and prepare it for publication.
