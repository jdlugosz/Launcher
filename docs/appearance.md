<!-- Launcher (documentation) - docs/appearance.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher appearance and adjustments

## Tabs and labels

Click a tab to show its items. The active tab shows its full `name`. An inactive
tab shows `short_name` when supplied. Each startup selects the first tab. When
tabs occupy several rows, the active row moves next to the panel and the other
rows keep their order.

Set `[appearance]` before the first `[[tabs]]` block to change the default text,
tooltip delay, page thickness, and shadows. This example shows the defaults.

```toml
[appearance]
font_family = "Segoe UI Variable"
font_weight = 600
text_size_pt = 9
tooltip_delay_ms = 700
thickness = 2.0
reverse_thickness = false
reverse_stacking_order = false
tab_shadow_scale = 1.0
outer_shadow_scale = 0.0
sideways_text = "like_top"
```

Launcher uses Segoe UI when the requested family is unavailable. Font weights
run from 1 through 999. Text size in points is converted to DIPs for drawing
and then scaled to the active display. For example, 9 points is 12 DIPs at the
nominal size. Existing `text_size_dip` values are supported. Choose one size
field per profile.

`tooltip_delay_ms` is an integer from 0 through 5000. An icon's label appears
after the pointer rests on its cell. Moving to another icon starts a new delay.
Tooltips stay upright on every edge and disappear during menus, dragging, or a
dock transition. Use `label = ""` to turn off an item's tooltip.

### Thickness and direction

`thickness` accepts 0 through 16 DIPs and determines the depth of the page
walls. The depth snaps to physical pixels at the dock's display scaling. For
example, 2.4 DIPs gives 3 pixels at 125% scaling and 2 pixels at 100%. Zero
removes the walls, directional shadows, and outline. Icon and text scales leave thickness
unchanged. `reverse_thickness = true` shows the opposite side wall.

Set `reverse_stacking_order = true` to reverse which inactive tab covers its
neighbor within each row. The label positions and row order stay the same.
The selected tab remains on top. A click on an overlap selects the visible
tab. This setting is independent of the wall direction and the dock edge.

### Shadow strength

**Tab shadow strength** controls the short directional shadow (key shadow)
that each page casts on the pages below it. It follows the exposed edges
opposite the visible walls and fades around their ends. Its reach depends
on page thickness. It stays visible even when the drawer is retracted.

**Ambient shadow strength** sets the soft, broad shading around the expanded
dock. It fades in as the drawer opens and out as it closes. The shading
follows the outline, with the same darkness at a given distance from a
corner or a straight edge. Its spread scales with the display DPI and is
independent of page thickness. The ambient shadow
lets clicks through to the windows behind it. Both effects stop at the edge
of the monitor work area.

Each control accepts 0–400%. Zero turns that effect off. Start with 100% for
the tabs and 60% for the ambient shadow on a light desktop. The corresponding
TOML settings are `tab_shadow_scale = 1.0` and `outer_shadow_scale = 0.6`.

### Sideways tab text

`sideways_text` applies only on the left and right screen edges. Imagine
turning the drawer until the labels read horizontally from left to right.

- `"like_top"` (default) places the tabs below the icons, with the text
  baseline facing away from them. Read upward on the left, downward on the right.
- `"like_bottom"` places the tabs above the icons, with the baseline facing
  toward them. Read downward on the left, upward on the right.

Changing this setting keeps the tabs in the same order. Labels on the top and
bottom stay horizontal, and icons remain upright on every edge.

## Tab colors

Set `color` inside a `[[tabs]]` block to select a named palette or generate one
from a six-digit hexadecimal color.

```toml
[[tabs]]
name = "General"
color = "salmon" # Or "#EE9696" for a generated gradient.
items = [{ target = "notepad.exe" }]
```

A hexadecimal color seeds a gradient toward a lighter shade. For a solid fill,
set both gradient endpoints to the same color. The active tab uses the page
gradient's first color. The `tab` gradient applies to the inactive tab.

### Load a color set

Launcher loads `basic_colors.toml` followed by `extra_colors.toml`. The basic
set includes salmon, orange, yellow, green, red, rose, teal, cyan, blue,
indigo, violet, and lavender. The extra set adds copper, purple, plum,
gold, lime, emerald, turquoise, silver, and slate.

Put the optional `colors` setting before the first TOML table. Use
`colors = "light"` or `colors = "dark"` for a bundled set, or specify several
as `colors = ["light", "custom"]`. Later files replace matching colors. Each
selected name looks up `colors-<name>.toml` using the shared
[file search order](file-locations.md#read-search-order). Omit `colors` or use
an empty array to keep just the two fixed sets. The fixed names are looked up
literally, in the same search locations.

Find readable copies of the bundled palettes in `examples` beside the executable.
Copy one to your profile's color-file search location as `colors-custom.toml`,
edit it, and select `"custom"`. An edited copy of `basic_colors.toml` or
`extra_colors.toml` in the same location loads when the profile loads. Choose
**Restart / Reload** after editing a palette file alone. The log records the
file or embedded resource loaded.

### Define and override colors

Palette names are ASCII and compare without regard to case. Each name may occur
once in a file. Define `tab`, `page`, and `outline` for a new color. A gradient
needs 2–16 strictly increasing stops, starting at 0 and ending at 1. `text` is
optional and defaults to `#131313`.

```toml
[colors.copper]
tab.gradient = [{ at = 0, color = "#FFE0C1" }, { at = 1, color = "#E39954" }]
tab.hover = "#FFE0C1"
page.gradient = [{ at = 0, color = "#E39954" }, { at = 1, color = "#F6C995" }]
page.hover = "#CC8A4C"
outline = "#80502B"
text = "#131313"
```

`tab.hover` colors an inactive tab under the pointer. `page.hover` colors a
launchable icon's cell, including while its menu is open. Existing array forms
`tab = [...]` and `page = [...]` use default hover shades. The full form above
can customize them.

Use `partial = true` to change selected properties of an existing color.
Unspecified properties retain their previous values. A supplied gradient
replaces all its stops.

```toml
[colors.orange]
partial = true
outline = "#84520A"
tab.hover = "#000000"
```

If a tab uses an unknown color, correct the spelling or supply the missing
definition. A failed reload leaves the current drawer running. On a fresh
start Launcher can [recover the last working profile](configuration.md#recover-from-a-bad-edit)
and offer **Edit**. If startup fails with an unknown color, interactive
Launcher opens a new `available-colors-<UTC>-<counter>.txt` report in the
profile's preferred editor. Each report stays in `%LOCALAPPDATA%\Długosz\Launcher`
and lists the missing name, loaded sources and available choices.

Save the active profile to retry with automatic reload enabled. If you
changed only a separate palette, choose **Restart / Reload**.

## Icon size and spacing

`grid.icon_size_dip = "desktop"` follows Explorer's desktop icon size, including
changes made with Ctrl+wheel on the desktop. Launcher updates the layout in
place after scrolling or display changes settle, using the active icon
multiplier and the dock's own display scaling. For example, 48 DIPs draws as
60 physical pixels at 125%. A numeric value sets the nominal size directly.
The nominal size and the size after applying both icon scale factors must
each be positive and at most 256 DIPs.

The **Icons** line in **Adjust sizes** says **follows desktop** when Launcher
tracks Explorer and **set at** when the profile specifies a numeric size.
It shows the scaled size alongside the desktop size for comparison.

Use `grid.icon_spacing_dip` for both the gap between icons and the margin
at the panel edge. The default is 4 DIPs. Values from 0 through 1024 can
include fractions. Zero puts the icon canvases flush with each other and
the panel.

Launcher rounds the gap to the nearest pixel on the dock's monitor, with
half pixels rounding up. For example, 4.5 DIPs gives 5 pixels at 100%,
6 at 125%, and 9 at 200%. The gap is independent of text and icon scale.
Moving to another monitor recalculates the gap from the saved DIP value.

## Scroll a large drawer

If the expanded drawer extends beyond the monitor's work area, a red stripe
marks each edge with more content beyond it. Click the arrow or the stripe
to move one grid cell in that direction. The last step stops at the end.
For a cell larger than the visible area, each step leaves some overlap.

The tabs and icons move together. For example, on a top dock, scroll up
to see the far rows of icons and back down to see the tabs. Retracting the
drawer brings the selected tab back into view. Scrolling leaves your
settings unchanged. To see more at once, reduce icon size or spacing in
**Adjust sizes...**. Enlarging icons keeps the tab text at its chosen size.

## Save live adjustments

Choose **Adjust sizes...** to preview text scale, icon and panel scale, spacing
in DIPs, page thickness, and both shadow strengths. Text and icon scales
accept 25–400%. The spacing arrows move in tenths of a DIP. Type a more
precise value directly. The summary shows the gap in DIPs and pixels.

**Preview changes** below the size summary starts checked. Clear it to see
the saved dock while keeping your edits in the dialog. Check it again to see
the edited dock.
**Apply** saves the edits even with preview off and sets the new comparison
point. **OK** saves and closes. **Cancel** returns to the last applied
settings. **Reset sizes** restores 100% scales and the base
spacing, thickness, and shadows. It leaves the base file and the dock position as they
were. The summary indicates when the drawer needs scrolling.

Settings are saved beside the selected profile. `Studio.toml`, for example,
uses `Studio.runtime.toml`. The runtime text and icon scales multiply the base
`[adjustments]` scales. To absorb a saved scale into the base file, multiply
the two factors and remove the corresponding runtime key. Spacing, thickness,
and shadow strengths are absolute overrides, so copy the saved value into the base key and remove
the runtime key. See [runtime settings and file locations](file-locations.md#runtime-settings).

### Size and position presets

Define named slots at the end of the runtime file before opening the dialog.
Use distinct nonempty names. The dialog reloads them each time you choose
**Store...** or **Recall...**.

```toml
[[preset]]
name = "Normal"

[[preset]]
name = "Larger icons"
```

Select a slot and press Enter, double-click it, or press the same button again.
Escape returns to the size notes. **Store...** immediately saves the current
preview in that slot. **Recall...** shows a preview of that slot's settings
and edge position. **Apply** or **OK** makes the preview active for future
launches. **Cancel** returns to the last applied settings and leaves stored
slots intact. Older presets inherit missing shadow settings from the base
profile. Runtime files are rewritten as TOML with a standard header.

### Position along the edge

With the panel open, drag a blank area along the edge. Releasing saves the
position. Escape cancels. Position runs from 0 at the left or top through 0.5
at the center to 1 at the right or bottom. To make the saved position part of
the base profile, copy it into `dock.position` and remove the runtime override.
