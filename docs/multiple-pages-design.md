<!-- Launcher (documentation) - docs/multiple-pages-design.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Multiple pages per tab

**Future release proposal · December 15, 2026.** The controls and TOML syntax
below are design ideas. See [Set the page grid](configuration.md#set-the-page-grid)
for the settings Launcher accepts today.

## Requirements and conventions

- Let one large collection occupy several pages under a single tab. Keep
  the drawer compact for the other tabs.
- Preserve the author's grid, item order, spacers and explicit breaks. A page
  turn should leave the tab strip and the drawer's outer dimensions stationary.
- A **tab** owns a name, optional short name, color scheme and ordered items.
  A **page** holds one grid of those items. Every tab has at least one page.
  A **viewport** is the portion of the drawer visible on the monitor.
- Keep the existing behavior and appearance for single-page tabs. Keep page
  selection in memory for the session, like tab selection.

With six columns and three rows, General can have 12 icons, Text eight and
Hardware 15. Graphics can have 43 icons under one tab. With no breaks or
spacers, its three pages hold 18, 18 and 7 icons. All four tabs use the same
18-cell panel.

## Turning a page

Place previous and next arrows immediately after the active tab's full name.
The number between them shows the current page and the total.

```text
    General      Text      Graphics  ◀ 2/3 ▶      Hardware
```

Clicking an arrow changes only the contents of Graphics. Reserve room for
both arrows and the widest page count when measuring the tab, so going from
9/12 to 10/12 cannot move the next arrow or rewrap the tabs. On a side dock,
keep the controls with the label in its reading direction.

An inactive tab can use its usual short name with a small mark indicating
more pages. Selecting it returns to the page last visited on that tab.
Collapsing and reopening the drawer preserves that choice. A new session
starts each tab on page one, with no write to the profile or runtime file.

The mouse wheel over the active tab head could turn pages. If pages acquire
names later, clicking the counter could open a menu for jumping directly to
a named page. Decide whether the arrows stop at the ends or wrap around.

## Where a page ends

**Explicit page breaks** let an author keep related tools together even
when there are empty cells on the preceding page. This proposed example
puts the two drawing programs and InDesign on page one and the 3D tools
on page two.

```toml
[[tabs]]
name = "Graphics"
short_name = "Art"
color = "teal"
items = [
    { target = 'Photoshop.exe' },
    { target = 'Illustrator.exe' },
    { kind = "break" },
    { target = 'InDesign.exe' },
    { kind = "page_break" },
    { target = 'Blender.exe' },
    { target = 'SketchUp.exe' },
]
```

A spacer consumes one cell. A regular break ends a partial row in row-major
flow or a partial column in column-major flow. A page break starts the next
group at the first cell of a fresh grid. With automatic dimensions, measure
the largest individual page across all tabs after splitting explicit groups.

**Automatic pagination** could continue onto a new page when the next item
would exceed the grid. Use the actual placements to decide when a page is
full. Counting icons alone misses spacers and the cells skipped by breaks.
Explicit and automatic breaks can coexist. A reasonable default is to open
the next page only when another cell is needed, so a break immediately after
a full page or at the end of the list cannot create an accidental blank page.

The main policy choice is how to establish capacity. Today a fixed grid that
overflows produces a configuration error, and an automatic dimension grows
to accommodate the largest tab. Two options for a first release are open.

- Enable automatic pagination only with both dimensions fixed. Decide
  whether authors opt in or whether overflow always starts another page.
- Allow a ceiling such as `max_rows` with `rows = "auto"` and fixed columns.
  If every collection fits in fewer rows, the shared grid can stay smaller.
  Consider the corresponding case for automatic columns.

## Implementation sketch

Keep the single `Tab::items` sequence in [config.hpp](../include/launcher/config.hpp).
Represent pages in the layout. Each visible tab head still corresponds to
one configured tab, regardless of how many pages it has.

```text
Layout                 shared columns and rows
  └─ TabLayout         one per configured tab
       └─ PageLayout   one per page within the tab
            ├─ used_columns, used_rows
            └─ placements → original item index, column, row
```

[The placement code](../src/config.cpp) already tracks the row and column
used by each item. On a page boundary, finish the current placement list
and reset the grid cursor. Keep the original item indices. Repaginating
then preserves the tab and item keys used by the [icon cache](../src/window_items.cpp)
and leaves [saved version choices](../src/settings.cpp) independent of page number.

Keep a current page index for each tab. Today [select_tab](../src/window_input.cpp)
returns immediately when the tab is already selected. Test the arrows before
the ordinary tab hit test. A page turn must cancel a pressed icon, dismiss stale tooltips,
register the new icons and refresh [version discovery](../src/window_versions.cpp)
even though the active tab index stayed the same. A late result for page
one must never replace the icon occupying the same cell on page two.

## Flexible rows and scrolling

**Flexible rows** would let a short tab use less space. Launcher already
records each tab's used rows before taking the maximum for the shared grid.
The interaction needs more thought than the counting. When the panel changes
depth, the tab strip can move out from under the pointer. A second click
at the same spot might launch an icon. Explore this independently after
paging, with particular attention to keeping repeated tab clicks safe.

**Scrolling** addresses a different constraint. Even a single page can
exceed a monitor's work area at the requested icon size and spacing. In the
[scrolling design](appearance.md#scroll-a-large-drawer), the viewport moves over the whole drawer, tabs
included. Red stripes and arrows at clipped edges move the viewport.
Arrows inside the tab head change the page. Moving to a smaller monitor
should preserve which items belong together on a page.

## Checks for a prototype

- Exercise both flow directions with spacers, partial runs, exact fills,
  consecutive breaks and a final break. Verify every icon appears once.
- Switch between two multipage tabs, collapse and reopen, then restart.
  Check independent page recall and session reset.
- Turn from page 9 to 10 with long names, short names, wrapped tabs and all
  four dock edges. Verify the arrow stays under the pointer.
- Switch pages while a tooltip or background icon lookup is pending. Check
  that the visible artwork, tooltip and launch action all refer to the same item.
- Scroll a large page and use the tab arrows. Verify the two sets of controls
  have separate hit targets and neither starts a drag or launches an icon.
