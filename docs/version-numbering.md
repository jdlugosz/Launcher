<!-- Launcher - docs/version-numbering.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Launcher version numbering

| Value | Identifies |
| --- | --- |
| Package version | One four-part Launcher suite build, including changes confined to documents or other non-executable files. Setup records it with the catalog Build ID and Updater compares it. |
| File Version | One issued set of bytes for a particular executable. Launcher, Drop, Icon Browser, SVG Extractor, and Setup each have their own sequence. |
| Product Version in an executable | The full package version for which those bytes were first issued. A later package can contain that identical file with its original version stamps and signature. |

CMake and vcpkg agree on the three-part source version. An even second component identifies an official Release series. A release package can advance either of the last two components. Compare a legacy `1.2` numerically as `1.2.0.0` and continue using `1.2` when naming or retrieving that historical archive.

## Build context and handoff

Keep numbering records outside the source tree. Linked Git worktrees share the build record unless an explicit state directory is selected. Prefixes 001–300 are chosen randomly and persisted for ordinary independent contexts. John assigns 301–640 when a team needs a coordinated context or a customer variation. A prefixed File Version uses `prefix × 100 + variation` as its second component. Use variation 00 by default. An assigned prefix can allocate variations 00–99, for example 30100 or 30104. An unprefixed context keeps the normal series for official packages and can preserve a pre-existing development ledger. When a fourth component is exhausted, advance the third explicitly. All four Windows resource components fit in an unsigned 16-bit field.

Repeated builds use the pending number. At the first private export, development installation, or package handoff, bind the File Version to the executable's SHA-256. Retrying an export of identical bytes reuses its number. The next distinct executable consumes the next number in its own sequence. A source checkout needs the saved record to continue an existing context. A published build record and the corresponding issued bytes can be kept independently of the source history.

Set the Product Version before signing and issuing an executable. An unpackaged executable can be stamped for its intended origin package. If later packaging needs to change that stamp or add a signature, the resulting bytes need a new File Version. Reuse an unchanged executable directly from the issued artifact. A rebuild can change bytes through signing, build metadata, or tooling even if the component source is unchanged.

To assign a context, configure a new state directory with
`LAUNCHER_DEVELOPMENT_STATE_DIRECTORY`, `LAUNCHER_BUILD_CONTEXT_PREFIX`, and
`LAUNCHER_BUILD_CONTEXT_VARIATION`. To resume an existing context on another
checkout, restore its state directory and configure that path. The record
includes `file-context.json`, the issued EXEs and their checksums, and the
package receipts. Preserve the exported ZIP and detached signature alongside
the record for published packages.

## Installing and reverting a package

The ZIP and its root directory carry the package version. The retained Launcher executable's name follows its File Version. The package describes its identity and payload, covered by the Setup packing list and by the detached signature on a published ZIP. Setup's installed manifest supplies the package version even when no executable originated in that package. The maximum origin stamp among active suite executables can recover the package version when one of those executables first shipped in it.

Example transitions are recorded in [the version numbering fixture](../tests/fixtures/package-versions.json). When reverting an archive, restore the previous full package, its registration, and its owned files. Quick Rollback continues to use the retained Launcher executable. Skip operates on the exact catalog Build ID.
