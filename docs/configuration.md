<!-- Launcher (documentation) - docs/configuration.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher configuration

## Edit the current profile

Right-click a tab or an empty part of the panel and choose **Edit configuration**.
Launcher opens the active TOML file in your [preferred editor](#choose-a-preferred-editor).
By default it tries registered Notepad++, then Windows Notepad.
**Open configuration folder** opens the same file's parent in Explorer and selects
the file. The submenu labeled with the active filename, such as **Launcher.toml file**,
contains the file's Windows commands, including **Open with** and any installed
Git commands available for that file.

Save TOML files as UTF-8. If Launcher reports **Invalid UTF-8**, the line
and column identify the start of the malformed sequence. Both count from
one, with one column per Unicode code point. The byte offset counts from
zero and includes any initial UTF-8 byte order mark. If your editor opened
the file using the wrong encoding, reopen it with the original encoding
before saving as UTF-8.

Save the active TOML file to reload that drawer automatically. Launcher groups
quick saves together and waits for you to close any open menu or dialog,
including **Adjust sizes**. It then reads the latest saved version.

To reload manually, put this line at the top level, before the first table.

```toml
auto_reload = false
```

The default is `true`. Saving `false` takes effect on that reload. To turn
watching back on, remove the line or set it to `true`, save, then choose
**Restart / Reload** once.

Only the active profile triggers a reload. Use **Restart / Reload** after
editing a separate palette, icon or runtime file. Both automatic and manual
reloads start a replacement while the current dock stays available. A
configuration error leaves the current dock running and shows the error.
Choose **Edit** there to open the failing file. Notepad++ can jump to the
reported line and column. **Quit** cancels a restart in progress.

The starter has **Launcher**, **Windows**, and **Examples** tabs. They open the
bundled tools and guides, standard Windows apps and folders, and the color demo.
**Hide** minimizes the dock to the Windows taskbar until restored. Use its taskbar
button or open the same profile again to restore it on the same tab.

### Recover from a bad edit

After a successful start or reload, Launcher saves one working copy of the
primary TOML under `%LOCALAPPDATA%\Długosz\Launcher\Recovery`. Each resolved
profile path has its own copy. It contains the same settings and comments as
the file Launcher read, including any private information in that file.
This also applies to portable profiles. To discard saved copies, close the
docks and remove the corresponding files in that directory.

If the drawer is still running, opening that profile again reveals it. Use
**Restart / Reload** to try the edited file. If the drawer has closed and
you start Launcher with an invalid profile whose saved copy works, the
dock opens with the previous settings. Choose **Edit** on the warning to fix
the original file. The editor can jump to the error. Save to reload as usual,
or choose **Restart / Reload** if the working profile disables automatic
reload. Launcher leaves the broken file untouched. A successful correction
replaces the saved copy.

A missing profile still follows the normal file selection and creation rules.
Recovery uses the original file's folder for relative paths and shares its
runtime settings. It does not save external palettes, icons or runtime files.
If the copy also fails, Launcher reports the original error and the recovery
failure. An unsuccessful live reload always leaves the current dock running.

### Choose a preferred editor

Uncomment the editor example near the top of the starter profile, or add one
or both tables below to an existing profile above `%STOP`. This example uses
Visual Studio Code. If `Code.exe` does not resolve, give `target` its full path.

```toml
[configuration_editor.edit]
target = 'Code.exe'
arguments = ['--reuse-window', '{file}']

[configuration_editor.edit_at]
target = 'Code.exe'
arguments = ['--reuse-window', '--goto', '{file}:{line}:{column}']
```

`edit` opens configuration files, available-color reports, Adobe CC lists,
drawer reports and filesystem error logs. The running dock uses its active profile. A startup
error about an unknown color uses the editor from the profile being loaded.
The standalone `--adobe-cc-list` and `--show-all-report` commands and a notification
opened after Launcher exits look for the editor in the existing default
`Launcher.toml`.
If that profile is absent or unreadable, Launcher uses the built-in choices.

`edit_at` applies when a reload or recovery warning includes a line and column. If that action is
omitted or there are no coordinates, Launcher uses `edit` when configured.
During a failed Reload, Launcher uses the editor settings from the last
successful load. A failed editor launch falls back to the built-in choices.

Each `arguments` entry is one command-line argument. Omit the array to pass
the filename alone. `{file}` is the full path. `{line}` and `{col}` (also
`{column}`) are one-based. `{line0}` and `{col0}` (also `{column0}`) are zero-based.
Write `{{` or `}}` to pass a literal brace. The position fields belong in `edit_at`.

## Select a different profile

With no filename, Launcher selects the usual `Launcher.toml`. To keep a
second drawer, make a copy of your profile under a different name and point
a shortcut at it. For example, append the quoted filename to the executable
in the shortcut's **Target** field.

```cmd
Launcher.exe "D:\Layouts\Studio.toml"
```

The positional filename and `--config "D:\Layouts\Studio.toml"` select the
same profile. Relative names use the portable executable directory when
applicable, then your Launcher AppData folder. An explicitly named file must
already exist.

Opening a file already in use brings back that drawer, even if you originally
opened it by starting Launcher with no arguments. The other drawers stay as
you left them. **Restart / Reload** rereads just the selected drawer's files.

### Find all your drawers

Add `--show-all` to a shortcut to reveal every drawer in this installation.
Use `--show-all-report` to also open a list of their full TOML paths in the
[preferred editor](#choose-a-preferred-editor). The list identifies the
editable original even when a drawer is using a recovery copy. Neither
command opens a new drawer. The [file-location guide](file-locations.md#selecting-and-creating-the-main-configuration)
also explains how to save that list from a script.

### Setup backups

Setup preserves existing settings and can update exact stock guide or demo
entries. Its configuration backups are named
`Backups\Launcher.before-setup-<date>-<unique-id>.toml`. Use the
[file-location guide](file-locations.md) for starter creation, the complete
search order, and profile and runtime filenames.

## Add tabs and items

Add a `[[tabs]]` block with a `name`, `color`, and `items` array. The optional
`short_name` appears when the tab is inactive. An item can launch a target,
display artwork, or make room in the grid. `spacer` occupies one cell and
`break` advances to the next row or column when the current one has entries.

```toml
[[tabs]]
name = "Workspace"
short_name = "Work"
color = "teal"
items = [
    { target = "notepad.exe" },
    { kind = "spacer" },
    { label = "Projects", target = 'D:\Projects' },
    { kind = "break" },
    { label = "Settings", target = "ms-settings:" },
]
```

See [launch targets and icons](launch-targets.md) for item fields and examples,
and [appearance and adjustments](appearance.md) for colors and labels.

The starter's annotated examples follow `%STOP ===========examples below`.
Copy an item line with its trailing comma into an `items` array above that
marker, or copy a complete `[[tabs]]` block to add a tab. To browse the starter
again, open `Launcher.default.toml` beside the executable.

### The `%STOP` marker

Launcher reads only the text before `%STOP`. The directive starts in column
one, uses uppercase letters, and ends at a space, tab, or the end of the line.
Keep it outside strings and arrays so the text before it remains complete TOML.
The marker is recognized before TOML parsing, including inside a multiline
string. It works in the main configuration, color files, and runtime settings.
The text after the marker can contain notes, unfinished edits, or examples.

## Set the page grid

```toml
[grid]
columns = 6
rows = "auto"
flow = "row-major"
icon_size_dip = "desktop"
icon_spacing_dip = 4.0
```

Put the `[grid]` table before the first `[[tabs]]` block. Each dimension can be
an integer from 1 through 128 or `"auto"`. Launcher sizes automatic dimensions
across all tabs so their panels share one grid. `"row-major"` fills each row in
turn and `"column-major"` fills each column in turn. Breaks end the current run
early and spacers leave an empty cell.

Rows and columns follow the top-edge layout. On a vertical edge the layout
rotates and the icon artwork stays upright. For example, on the left edge the
first row in a row-major grid becomes the leftmost visual column, farthest from
the tabs. Its items fill from top to bottom, then the next row fills the column
nearer the tabs. Bottom-edge labels remain horizontal.

Set `icon_size_dip` to `"desktop"` to use the desktop's nominal icon size, or
enter a positive size through 256 DIPs. Set `icon_spacing_dip` to a number
from 0 through 1024 for the gap between icons and along the panel edge.
Launcher rounds the gap to whole pixels at the monitor's scale. If the
drawer exceeds the work area, [scroll the drawer](appearance.md#scroll-a-large-drawer)
with the red arrows. The grid keeps its dimensions, spacing and icon size.

## Place the dock and set its motion

```toml
[dock]
edge = "right"
display = "primary"
auto_hide = true
hover_delay_ms = 180
hide_delay_ms = 350
reveal_duration_ms = 220
suppress_fullscreen = true
position = 0.5
```

`edge` accepts `"top"`, `"bottom"`, `"left"`, or `"right"`. Set `display`
to an unquoted positive integer such as `1` for the number in Windows
**Settings → System → Display → Identify**, a Windows device name such as
`'\\.\DISPLAY2'`, or `"primary"`. The startup log shows how numbers resolve to
device names, along with the screen and work areas. Windows exposes the
connector information used to derive these numbers. If a display driver orders
its outputs differently from Settings, use the device name from the log.

`position` is a fraction of the usable edge travel, with 0 at the start, 0.5
at the center, and 1 at the end. The dock uses the display work area so it can
stay clear of the taskbar. On a shared monitor edge the collapsed portion is
clipped away. You can also [drag the dock along the edge](appearance.md#position-along-the-edge).

The hover and departure delays control when the panel moves. Set
`reveal_duration_ms` for the slide outward and optionally `hide_duration_ms`
for its return. If the return duration is omitted, it follows the reveal
duration. Delays and durations take integer milliseconds from 0 through 5000.
Set a duration to zero for immediate movement. Hover preserves keyboard focus.

With `suppress_fullscreen` enabled, Launcher hides while the top main window on
its display is full-screen. A normal maximized window with a caption leaves it
available. Transparent overlays may be skipped so their underlying main window
determines whether the dock appears.

If an ordinary window covers the dock, Launcher restores the dock above it
without taking keyboard focus. Other always-on-top windows can still cover
the dock. This behavior applies with either value of `suppress_fullscreen`.
