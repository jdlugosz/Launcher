<!-- Launcher - README.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher

Launcher is a native Windows 10 and 11 app for x64 PCs. It keeps your
shortcuts on a tabbed dock along a screen edge. Shortcuts can open apps,
documents, folders, and links, or let you choose among installed versions
of an app.

## Download and run

Get Launcher from the [downloads page](https://updates.dlugosz.enterprises/downloads/launcher/index.html)
and extract the entire ZIP.

- **Install or update.** Open **Launcher Setup.exe** inside the versioned folder
  or run the outer **Install.cmd**. See the [Setup and maintenance guide](docs/installer.md)
  for installation scope, sign-in startup, and recovery options.
- **Try it without installing.** Read **Portable.txt**, then run
  `Launcher-R<version>.exe` inside the versioned folder.

To check for updates from Launcher, choose **About… → Check now**.

The download includes Launcher Drop, Launcher Icon Browser, and Launcher SVG
Extractor. The starter configuration opens the offline documentation from its
**Launcher guide** icon.

## Use the dock

- Point at the tabs to reveal the dock. Click a tab to select its page.
- With the dock open, drag a blank area to move it along its assigned edge.
- Let the pointer rest on an icon to see its label. Click to open its target.
  An icon with no target is a placeholder.
- Right-click a tab or an empty part of the dock for **Adjust sizes...**,
  **Edit configuration**, **Open configuration folder**, **About…**,
  **Hide**, **Restart / Reload**, or **Quit**.
- After **Hide**, click the taskbar button or open the same configuration
  again. Launcher brings back the drawer on its current tab.

Each configuration gets one drawer in this installation. Starting Launcher
again opens or reveals the default `Launcher.toml`. To keep a second drawer,
give a shortcut the path to a different TOML file. To find all your drawers,
use a shortcut to `Launcher.exe +show-all --report`. It reveals them and opens
a list of their configuration files. See [choosing a profile](docs/configuration.md#select-a-different-profile).

The starter's **Examples** page includes **Try the many-colors demo**. It opens
a separate dock with its own settings. Choosing it again reveals that dock.

## Configure Launcher

Choose **Edit configuration** to open the active TOML file in your
[preferred editor](docs/configuration.md#choose-a-preferred-editor). By default
Launcher tries registered Notepad++, then Windows Notepad. The same setting
opens reports and filesystem error logs. Saving the active profile reloads it automatically.
Set `auto_reload = false` before the first table to use **Restart / Reload**
manually. The [starter configuration](Launcher.toml)
contains examples below its `%STOP` line. Copy an example into the active
settings above that line before editing it.

A page is a `[[tabs]]` section. Each entry in its `items` array defines a shortcut.

```toml
[[tabs]]
name = "Tools"
color = "green"
items = [
    { label = "Notepad", target = "notepad.exe" },
    { label = "Project files", target = 'C:\Work\Projects' },
]
```

<div class="tool-links">

<img src="tools/drop-target/drop-icon.svg" alt="" width="52" height="52" /> **[Launcher Drop](tools/drop-target/README.md)**<br />
Collect filenames and build item entries.

<img src="tools/icon-browser/icon-browser.svg" alt="" width="52" height="52" /> **[Launcher Icon Browser](docs/launch-targets.md#launcher-icon-browser)**<br />
Browse icon files and Windows resources, preview icons at different sizes, and copy Launcher TOML snippets.

<img src="tools/advanced-icon-catalog/svg-extractor-icon.svg" alt="" width="52" height="52" /> **[Launcher SVG Extractor](docs/svg-extractor.md)**<br />
Find SVG artwork for icons.

</div>

## Documentation

- [Configuration](docs/configuration.md) covers profiles, TOML, dock behavior,
  and grid layout.
- [Launch targets](docs/launch-targets.md) covers shortcut fields, icon sources,
  path substitutions, and version selection, including Adobe Creative Cloud.
- [Appearance](docs/appearance.md) covers tabs, colors, labels, sizes, and
  positioning.
- [Configuration and file locations](docs/file-locations.md) explains where
  Launcher reads and saves each kind of file.

## Troubleshooting

If a save fails to reload, the current drawer remains usable. Choose **Edit**
in the error dialog, correct the file and save again. On a later start,
Launcher can [recover the last working profile](docs/configuration.md#recover-from-a-bad-edit)
without overwriting your edits.

Choose **About… → Copy details** when reporting a problem. By default,
`%LOCALAPPDATA%\Długosz\Launcher` contains `launcher.log` and the separate
`launcher.filesystem-errors.log` journal for version discovery. A profile can
[choose a different log file](docs/file-locations.md#diagnostic-files).
See the [file search order](docs/file-locations.md#read-search-order) to locate your profile.

## Development

See [Build and test Launcher](docs/build.md) for Windows toolchain prerequisites,
the pinned JMDlib.Cpp dependency, and build and test commands. That guide links
to the dogfooding and release procedures.

## Licensing

This public source and official Beta and Release distributions use the
[Długosz Software Community License](licenses/Release.txt).
Prerelease and Special binary distributions use the
[evaluation terms](licenses/Prerelease.txt). Each download includes its
applicable [license](LICENSE.txt) and [third-party notices](THIRD-PARTY-NOTICES.txt).

The [public source repository](https://github.com/jdlugosz/Launcher) is on GitHub.
