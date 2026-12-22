<!-- Launcher (Drop) - tools/drop-target/README.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher Drop

`LauncherDrop.exe` turns dropped programs, documents, folders, shortcuts, and
reusable Windows Shell objects into editable entries for `Launcher.toml`.
The starter layout opens it with `target = '$EXE\LauncherDrop.exe'`; `$EXE`
locates the bundled helper beside the running Launcher in any installation folder.
It is a separate native Windows utility with its own version and red target
icon. The larger drop zone uses a pale Windows accent tint,
a large Launcher icon on the left, and red target rings on the right. It follows
accent/theme changes, uses system colors in high contrast, and strengthens its
highlight when a supported drop is over the zone.

1. Drop one or more items onto the top zone, or use **Add files...**.
2. Repeat as needed. New entries always append at the end of the text.
3. Edit the text if desired, then **Copy All** or select and cut/copy normally.
4. Click **Back up Launcher.toml** to save a dated copy beside the selected
   configuration. The red exclamation mark changes to a green check when
   the backup succeeds, and the status area shows the copy's path. Scroll the
   status area if the path takes more than three lines.
5. Use **Open Launcher.toml in Notepad** or **Other editors**, and paste inside
   the desired tab's `items = [ ... ]` array above `%STOP`. Save the file.
   Launcher reloads the matching drawer automatically by default. If you set
   `auto_reload = false`, choose **Restart / Reload** on that drawer. If no
   drawer has that file open, [launch the selected profile](../../docs/configuration.md#select-a-different-profile).

Backup names use the local date and time, for example
`Launcher.2026-11-27_14-49-25.123.toml`. Each click creates a new copy.
When using `--config`, the button backs up the selected file with its own name
and extension.

The blue **?** button between **Clear** and **Back up** opens **About Launcher Drop**, with
the version, author, a short reminder of this workflow, and a link to this guide.
Hover over it to see the version, or press **F1** to open About. The bundled
`docs/LauncherDrop.html` guide is self-contained and works offline.

```toml
    { target = 'C:\Program Files\Example\Example.exe' },
    { target = 'D:\Documents\Notes.pdf' },
```

Launcher supplies the icon and label when those fields are omitted. For a
Windows `.lnk` file, Drop writes two alternatives. Paste the entry you want.

```toml
    # The shortcut itself
    { target = 'C:\Users\Example\Desktop\Editor.lnk' },
    # What the shortcut referred to
    { target = 'C:\Apps\Editor.exe', arguments = '-load "Work Profile"', working_directory = 'C:\Work', icon = { file = 'C:\Apps\Editor.dll', id = 102 } },
```

The shortcut entry keeps the original Windows behavior. The direct entry can
copy the target, arguments, **Start in** directory, shortcut description as a
tooltip, and a custom icon selected with **Change Icon**. Drop adds warning
comments for settings it cannot reproduce, such as a shortcut key, a maximized
window, **Run as administrator**, or a compatibility shim stored in the link.
If Windows cannot read a reusable direct target, Drop still writes the shortcut
entry and explains why it could not write the second one. **Add files...** also
keeps the selected `.lnk` available for this conversion.

The framed **Start Menu combines these three sources** section opens Explorer:
**All applications** opens the virtual Applications folder; **Your shortcuts**
and **All users' shortcuts** open the two physical Start menu shortcut folders.
These shortcut folders contain only part of the Start menu. Drag shortcuts
from either folder, or applications from Applications, Start, or search results.
**Add files...** and **Copy All** use standard Windows open-file and copy icons.
**Copy All** is pale green and **Clear** is pale warm orange; high contrast uses
system colors.
Registered applications use their Windows application identity; no desktop
shortcut or manually located executable is needed.

Folders can be dragged to the zone. Virtual items use their absolute Shell
parsing name when Windows can reopen that name as the same item. Temporary
file-content transfers without a persistent Shell identity are unsupported.

The text area supports selection, cut/copy/paste, Ctrl+A, Ctrl+Z, and horizontal
and vertical scrolling. **Clear** can be undone with Ctrl+Z. Drops never move
or open their source items. The helper never inserts generated entries into the
configuration; you paste and save them in your editor.
TOML quoting, Unicode, and Launcher's `$$` and `$/` escapes are handled
automatically. Every literal dollar becomes `$$`, and every literal percent
becomes `$/`, so names such as `%WINDIR%.txt` remain filenames. These generated
percent escapes require a Launcher build with `$/` support.

The helper shares Launcher's [file-location policy](../../docs/file-locations.md),
independent of the working directory. In portable mode it first looks for
`Launcher.toml` beside its executable, then in
`%LOCALAPPDATA%\Długosz\Launcher`. Installed copies search AppData without an
automatic fallback to their program directory. If no default exists, a portable
copy creates it beside the executable from `Launcher.default.toml`; an installed copy offers
to create it in AppData or exit. Existing files are preserved.

An explicit `--config` uses an absolute filename exactly, or searches a relative
filename through those same locations. An explicitly named missing configuration
is an error and is never created. Read/access/network errors report the failing
source rather than selecting another configuration. Both tools select the same
profile for the same executable location and configuration argument.

The dedicated Notepad button opens the selected configuration. The **Other editors** dropdown
below it opens the same file in an installed editor: Notepad++, Visual Studio
Code, Sublime Text, Notepad3, or Notepad4. It checks per-user and machine-wide
Windows App Paths in both registry views, ignores missing executables, and also
checks PATH and the editors' usual Program Files and per-user Programs folders.
The list refreshes each time it opens. A portable editor in an arbitrary folder
must be on PATH or registered in App Paths to be discovered.
TOML highlighting depends on the editor's version and configuration; VS Code
needs a TOML extension such as Even Better TOML. No editors or extensions are
installed by this helper. If no supported editors are found, the dropdown says
so; the Notepad button remains available independently.

To edit a different configuration:

```text
LauncherDrop.exe --config "D:\My Launcher\Launcher.toml"
```

Paths or Shell parsing names can also be supplied as positional arguments,
including by dropping files on the helper's executable icon.

Build in Launcher's initialized x64 developer environment:

```text
cmake --build --preset release --target LauncherDrop LauncherDropTests
ctest --preset release -R "Dropped targets|Drop feedback|Shell drop conversion|Dropped shortcuts|Drop configuration|Editor "
```

The application is `build\windows-x64\Release\LauncherDrop.exe`. It uses the
static C++ runtime and Windows system DLLs, with no Launcher graphics or SVG
dependencies. CMake installation includes the helper beside `Launcher.exe`.

`drop-icon.svg` is the editable source for the paddle icon. The executable
embeds it as the language-neutral `SVG` resource `APP_ICON` for Launcher's
vector display. Regenerate the nine-size Windows `drop.ico` with
`tools/drop-target/package-icon.ps1` (ImageMagick).
The drop-zone artwork is drawn at the window's DPI using Windows GDI/GDI+.
