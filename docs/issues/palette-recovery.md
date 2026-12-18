<!-- Launcher (documentation) - docs/issues/palette-recovery.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Keep Launcher running when a referenced palette fails

**Deferred.** The accepted backup plan covers the primary profile only.
Both the working profile and its saved copy can reference the same faulty
palette file.

## Expected behavior

1. Report the failing palette file, the problem and the line and column when
   available. Skip the entire file and continue loading subsequent palettes.
   None of its definitions or overrides take effect.
2. Resolve each color against the definitions that survived. If a rejected
   override left an earlier definition intact, keep using that definition.
3. If a requested color is still unknown, identify the reference and make
   the list of available colors accessible. Render the affected surface in
   **solid light gray with no gradient**. Keep the dock usable and leave
   other colors alone.

For example, suppose an earlier palette defines `Ocean`. A faulty file tries
to redefine `Ocean` and introduce `Mist`. Report the bad file once. Keep the
original `Ocean`. If the profile uses `Mist` and no later palette defines it,
report that missing color and display solid light gray in its place.

## Implementation notes

[read_colors](../../src/colors.cpp) already validates a file's definitions
before applying them. Handle a rejected file at the individual palette load
in [read_configuration_files](../../src/config.cpp). Resolve missing names
after all usable palettes have loaded. Reuse the [available-colors report](../../src/application_reports.cpp)
and keep the placeholder out of the list of defined colors.

Check a file whose final entry is invalid, a later palette supplying a
missing name, and a profile with both known and unknown colors. Verify
that correcting the palette and choosing **Restart / Reload** restores the
intended colors and clears both warnings.
