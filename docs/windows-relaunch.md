<!-- Launcher (documentation) - docs/windows-relaunch.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Windows restart and running instances

## Contacting a running dock

A running dock already has a window. The controller posts one invitation to
that window. All commands and replies travel over one local duplex message
pipe. The dock keeps its standard handles, visibility and dialog policy.

The native endpoints are [InstanceConnection and InstanceService](../include/launcher/instance_pipe.hpp).
Setup uses the same protocol. Its [PowerShell client](../tools/installer/Processes.ps1)
opens a connection with `Open-LauncherInstancePipe`. The [Win32 declarations](../tools/installer/WindowTextQuery.cs)
retain their installed filename because the maintenance manifest and Updater
verify that file.

1. Pin the target process and verify that it owns the selected dock window.
   Create the first and only instance of
   `\\.\pipe\Launcher-<controller-pid>-<dock-pid>-<serial>` in message mode.
   All three numbers are unsigned decimal. Restrict it to this logon and
   reject remote connections. Native callers obtain the controller PID
   and serial from `Pipewright::listen(dock_pid)`. The factory builds the
   name and holds the server handle until `wait_for_Alice` succeeds.
2. Post the registered message `Dlugosz.Launcher.Connect.v2` to the dock.
   `wParam` contains the controller PID and `lParam` a nonzero 32-bit serial.
   The dock derives the name from those numbers and its own PID.
3. A dock starts one service loop on the first invitation. The loop uses
   `open_Alice` to open the client endpoint with identification-only access.
   It checks the server PID, user, logon, desktop session and integrity level
   before handling requests. The controller checks the connected client PID
   and the window owner again. An invitation alone grants no access.
4. Send one request and read one reply before sending another request.
   Disconnecting after a query leaves the dock running. The controller's
   deadline covers connection and all exchanges, normally five seconds.
   The dock accepts up to four simultaneous conversations, each limited to
   30 seconds. The `jmd.pipe.service` completion port dispatches one message
   at a time on the service thread. A pending read or reply on one pipe
   leaves other conversations free to progress. Window destruction stops
   the loop, drains cancelled I/O and joins the thread.

If the dock exits before opening the pipe, Windows still has a pending
connection wait in Setup. Once connected, losing the dock closes its end
and an outstanding read can detect the disconnect. If the dock never
connects or stops replying, Setup requests cancellation with `CancelIoEx`
at the deadline and waits for completion before disposing of the pipe.

Connect v2 uses **one UTF-8 write per pipe message**. There is no BOM, NUL
terminator or length prefix. In the table, `\n` represents one LF. The
invitation is still a Windows registered message. Its version keeps earlier
copies from opening a pipe with a different encoding. Neither side tries an
older invitation.

Commands fit in 64 bytes. Replies fit in 98,429 bytes including the header,
allowing three bytes per UTF-16 unit of the longest Windows path plus 128
bytes for framing. A surrogate pair needs only four bytes. After decoding,
paths must contain 1 to 32,767 UTF-16 units and no CR or LF. Arguments may
be empty and are limited to 32,766 units. Odd byte counts are valid.
Reject partial or oversized messages, embedded NULs, malformed UTF-8 and
unexpected replies. A malformed command ends the conversation without a
reply. The inherited [supervised protocol](#supervised-protocol-2) uses
the same encoding with its own size limit and independent version.

| Command | Reply | Meaning |
| --- | --- | --- |
| `get-profile` | `profile\nrecovered: no\nsource: <path>` | Resolved editable TOML path. A recovered dock reports `yes` and still names the original file. |
| `get-restart-arguments` | `restart-arguments\narguments: <text>` | Exact argument tail, possibly empty, up to 32,766 UTF-16 code units. |
| `reveal` | `revealing` or `refused` | The dock reports whether it queued a reveal on its UI thread. The conversation stays open. |
| `close` | `closed` | End this duplex conversation and release its handle. The drawer stays running and can accept new invitations. |
| `shutdown` | `closing` or `refused` | The dock reports whether it queued a normal close on its UI thread. The conversation ends. |
| Unknown command | `unsupported` | The dock ends this conversation. |

After querying a drawer, send `close` and release the controller's endpoint.
A dropped connection also ends the conversation. The supervised replacement
protocol uses a separate pipe and has no such command.

A controller must wait for the pinned process to exit before replacing its
files, even after `closing`. If a reply is lost, check the process before
deciding what closed. `Launcher +stop` targets docks running from that
same executable path. Ordinary Setup and maintenance use the pipe too.
Elevated maintenance can run under another logon. It sends `WM_CLOSE` directly
to each reverified window and waits for exit. It never requests profile
data through that close operation.

### A typical query

On a normal start, the new process is the controller. It holds the startup
mutex while it looks for an existing drawer. For each participating window
it issues one invitation and uses the resulting connection for the whole
conversation.

```text
New Launcher                               Running drawer
    |--- posted invitation -------------------->|
    |<-- client opens the named pipe -----------|
    |--- get-profile -------------------------->|
    |<-- profile, recovery flag, editable path -|
    |--- reveal (only on a match) ------------->|
    |<-- revealing (queued on the UI thread) ---|
    |--- close -------------------------------->|
    |<-- closed --------------------------------|
    |                                           | continues running
```

After a nonmatch the controller closes that conversation and tries the next
window. After a match it exits. A vanished window can be skipped. If a live
drawer cannot answer, the controller reports failure because that drawer
might own the requested file. An explicit show-all command instead continues
through the remaining windows and reports any unresponsive drawers.

## Restart arguments

The response excludes the executable name. The updater chooses the replacement
executable. The transport preserves the final field verbatim.

Launcher configures its response after successful initialization. It includes
the resolved absolute `--config` path when the configuration was explicitly
named, plus persistent test/scenario options when applicable. Implicit default
configuration selection remains implicit. Relative application paths must be
resolved when synthesizing arguments so the response can be used from a new
working directory. Logging follows the selected configuration's `[logging].file`.

Setup keeps the original arguments for failure recovery. After a successful
[portable profile transfer](installer.md), Finish changes only the leading
`--config "absolute path"` of a drawer from the extracted package whose root
TOML was copied or verified identical in AppData. It preserves the remaining
options and leaves implicit defaults, external paths and upgrades alone.

The Restart menu uses exactly the same configured string. Its process handoff
adds a fresh `+supervised(0x...)` first argument. The saved restart text
omits the launch mode, process handle and one-shot commands such as stop,
preview and smoke test. Restart closes only its own instance after its
replacement is ready and the running dock has committed the handoff.

## Launch mode and early errors

The command line has three parts, in order.

```text
Launcher.exe [+supervised] [+operation] [options and profile]
```

Only the first argument can select supervision. It routes errors to the
caller even if parsing later fails. An ordinary malformed command line gets
a message box, even for an otherwise unattended operation. A restarting
parent can supply `+supervised(0x...)` to delay a dock's reveal until it exits.

An operation must precede its options. Omitting it selects ordinary dock
startup. A bare filename such as `stop` names a profile. Only `+stop` requests
shutdown. Use a path such as `.\+work.toml` or `.\--stop` to name a file that
looks like an operation or switch, including after `--config` or `--output`.

### Operation selection

[Arguments](../src/arguments.cpp) validates the entire command before
dispatch. A second operation, unknown switch or option from another
operation is an error. The former operation switches such as `--stop` and
`--render-preview` have been retired. Update existing shortcuts and scripts.

| Operation | Options and effect |
| --- | --- |
| Ordinary dock (no operation) | Start or reveal a drawer. Accepts a profile and `--test-ui`. |
| `+stop` | Shut down every drawer at the same executable path and wait for exit. Accepts `--test-ui` for test logging. A profile is an error. |
| `+show-all` | Reveal all participating drawers for this installation, user and session. Add `--report` to open a list of editable filenames in the preferred editor or `--output <file>` to save it as UTF-8. These two options are mutually exclusive. |
| `+adobe-list` | Open the [Adobe CC report](launch-targets.md#adobe-creative-cloud) in the editor, or use `--output <file>` to save it. |
| `+preview` | Render a [preview](preview-images.md) and exit. Requires `--output <file>`. Accepts a profile, `--edge`, zero-based `--page` (default 0), and `--isolated` for disposable log and profile lookup directories. |
| `+smoke-test` | Run the [native checks](build.md#automated-checks) with disposable storage and exit. Accepts a profile, `--edge` and `--test-ui`. |
| `+notification-activated` | Run the COM notification activator. Windows can append `-Embedding`. |

Supply one profile as a bare filename, `--config <file>`, or
[`--color-demo`](file-locations.md#file-operations-and-exact-destinations).
Omit it to use normal lookup. The last valid `--edge`, `--page` or `--output`
wins. Every occurrence needs a valid operand. Repeating a flag has no
additional effect. The edge names are `top`, `right`, `bottom` and `left`.

```text
Launcher.exe work.toml
Launcher.exe +show-all --report
Launcher.exe +supervised +preview work.toml --edge left --page 1 --output left.png
Launcher.exe +supervised +adobe-list --output AdobeCC.toml
```

The instrumented dock requires [`--version-scenario`](../tests/version-scenarios.md)
and an explicit configuration, both absolute paths. Test UI and scenario
docks stay out of ordinary discovery. A monitored update or restart
requires a regular dock. Standalone scripts can use `+supervised` without
a protocol pipe to suppress error dialogs.

### Supervised protocol 2

The `VERSIONINFO` string `\\StringFileInfo\\040904b0\\SupervisedProtocol`
has value `2`. The product version is independent. Updater checks this
value in the verified executable before starting the group. If the field
is absent or unsupported, Updater asks the user to open Launcher manually.
Updater sends no startup commands to a v1 executable. The Setup plan
remains JSON schema version 1. Connect invitations are versioned separately.

| Controller | First argument | Queued request | Successful exchange |
| --- | --- | --- | --- |
| Running dock | `+supervised(0x1a4)` | `restart` | Replacement sends `ready` while hidden, then reads `proceed` or `cancel`. |
| Updater | `+supervised` | `monitor` | The dock sends `ready` from its running message pump. |
| Command-line automation | `+supervised` | None | The command runs normally. Failure can write to standard error. |

The optional hexadecimal value names an inherited process handle. It means
only **wait for that process to exit before revealing the dock**. It can
accompany either request or a standalone invocation. An operation without
a visible dock has no need to wait. The controller supplies `SYNCHRONIZE`
and `PROCESS_QUERY_LIMITED_INFORMATION` so that Launcher can wait and check
the process identity. A malformed handle still receives supervised error
handling. The request determines the conversation independently.

Each controller creates a private duplex message pipe for each child and
queues the request **before** `CreateProcessW`. One synchronous child
endpoint occupies all three standard slots in `STARTUPINFOEXW` and appears
once in the inheritance list. Only Restart also passes a process handle.
The controller closes its copy of the child endpoint after launch. There
are no inherited readiness or cancellation events.

The child recognizes a protocol connection by the shared standard handles
and message-read mode. A missing, malformed or unknown initial request
fails startup. Ordinary redirection and standalone supervision require no
initial read. A command-line failure can write a diagnostic through standard
error even before adopting the channel. Keep all other output off this
channel. The child clears the three slots and closes their shared handle
once. The controller drains any outstanding read before releasing its buffer.

The restart worker waits up to 15 seconds for the first reply. A newer save
can supersede a ready child until the UI commits. Cancellation, disconnection
or any decision except `proceed` abandons that hidden child. An exited child
or failed commit leaves the old dock running. After `proceed` the child
still waits for the optional process handle before revealing. The process
exiting on its own cannot authorize a restart.

Each message is a single UTF-8 write without a BOM, terminal NUL or
length prefix. Commands and `ready` consist of exactly the lower-case word.
Windows message boundaries frame records in both directions. This includes
`restart`, `monitor`, `proceed`, `cancel` and any diagnostic sent through
standard error before the child recognizes the startup pipe.

### Startup failure record

Instead of `ready`, a failing child can send one diagnostic of up to
4,096 bytes. Its first line is `startup` for a general failure or `settings`
for a configuration failure. Remaining fields use a name, colon and space.
For example, this is one message with LF line endings.

```text
settings
source: D:\Work\Launcher.toml
position: 7:12
details: Invalid TOML.
Check the closing bracket.
```

* `source` is the complete absolute path of the offending file when known.
* `position` is an optional one-based line and column, each 1 to 2147483647
  with no leading zeros. Coordinates require a usable source.
* Both metadata fields are optional, appear at most once in either order
  and apply only to `settings`. Omit unused fields. Readers ignore unfamiliar
  optional names made of lower-case ASCII letters and hyphens. The name
  `report` is rejected in version 2. A saved report is announced in `details`.
* `details` is required and consumes all remaining text, including line
  breaks. No line within it can supply an editor target.

The sender reserves at least 512 bytes for the explanation and omits
metadata that cannot fit whole. If the message fits, even at exactly 4,096
bytes, it needs no report. When details or valid metadata overflow, Launcher
tries to save a [complete UTF-8 report](file-locations.md#startup-error-reports)
before replying. The same single message carries a short summary and the
full path. A typical reply looks like this.

```text
settings
source: D:\Work\Launcher.toml
position: 7:12
details: Invalid TOML.
Full details saved in:
C:\Users\John\AppData\Local\Temp\Launcher-report-2a71983ef4014677851137ccc4424c49.txt
```

The caller displays the notice as ordinary text. **Edit** still uses only
the original source and coordinates if available. If both save attempts
fail, the original bounded reply remains available. It truncates details
at a complete UTF-8 character with a three-byte ellipsis when necessary.

Both controllers discard malformed UTF-8, embedded NULs and
partial or oversized records. Odd byte counts are valid.
Invalid coordinates leave the file editable. A standalone caller using a
byte pipe must collect the write itself. Without a usable pipe Launcher
can log a parse error silently.

Launcher creates its logger on first use. Early entries wait in memory
until the profile selects the log file. An ordinary fatal error before that
point flushes them to `%LOCALAPPDATA%\Długosz\Launcher\launcher.log` or the
isolated test destination. A staged restart keeps the previous dock's log
undisturbed until the previous process has exited.

## Installer lifecycle

Before starting its file worker, the wizard pins and verifies every affected
process, then collects all argument strings. A failed or unsupported query
stops the operation before any instance is closed. The wizard ends each
successful query with `close` and requires `closed`. Close drawers that
predate Connect v2 manually before running the new Setup.

Immediately before committing files, the worker rechecks the process identity
against the captured PID, executable path, owner, session and creation time.
A new or changed affected instance blocks shutdown before any close. Processes
that have already exited are skipped. The worker reports which processes it
actually stopped, including completed closes preceding a later failure.

If installation fails after a close, the ordinary wizard attempts to restore
those instances from their original paths. It first checks each executable
against the SHA-256 recorded before shutdown, so an incomplete rollback cannot
silently launch different bytes. Other recovery attempts continue if one fails.
Unresolved recovery leaves the saved request and result files in place and the
error dialog identifies their directory.

On successful installation, Finish requests one replacement for each stopped
instance, using the saved argument string unchanged and the installed executable.
It never merges instances just because they use the same EXE. If no instances
were stopped, the checked Start option starts one default instance. Clearing
that option leaves them stopped. When Setup launches directly, each successful
launch is removed from the pending list so retrying Finish after another launch
fails cannot duplicate it.

Source and selected-destination processes remain the only affected instances;
other installations and portable copies are not closed. `Launcher.exe +stop`
continues to close every matching instance from its own executable path and
does not select instances by configuration.

## Serializing drawer startup

Ordinary launches take a named mutex before resolving the configuration
and keep it until the new window can accept invitations and dispatch them.
A second launch waits up to 15 seconds. An abandoned mutex gives the next
caller ownership and it enumerates the windows afresh. A timeout is an
error, since starting another drawer could duplicate a live one.

The name is `Local\<scope>-Launcher`. Windows supplies the session scope.
The 64 hex digits encode the SHA-256 of the user's SID, a vertical bar and
the canonical uppercased installation directory, in UTF-16LE. The entire
name takes 79 characters, even for a directory longer than `MAX_PATH`.
The access list restricts the mutex to the current user. The 15-second
mutex wait bounds acquisition. Each pipe conversation has its own deadline.

Installed and portable copies use the same rule. Changing Updater's
`Anonymous` setting or installation UUID leaves both the startup mutex and
the window property unchanged. Different installation directories remain
independent even when they open the same configuration file. When migrating
from a build with the former UUID-based property, stop the old drawers
before switching binaries. Setup and development acceptance do this for
the affected processes.

A participating dock puts this name on its window as a property after
enabling the pipe service. The next launch enumerates those windows and
asks each for its editable profile. On a match it requests a reveal and
exits. An in-progress Restart can create its replacement while its parent
is still alive. Test windows, previews and smoke tests are outside this
selection. The [show-all commands](file-locations.md#selecting-and-creating-the-main-configuration)
use the same enumeration and release the mutex before writing or opening
the report. A monitored update that encounters an existing matching profile
reports that the requested profile is already running.

## First launch after an Updater install

Updater can opt in to the Finish handoff by writing
`.launcher-updater-watch-startup` next to the staged `Install.cmd`, with the
same transaction ID as `.launcher-updater-transaction`. After a version change
commits under that ID, the ordinary wizard publishes a UTF-8 JSON file named
`.launcher-updater-startup-plan.json` in the same directory. Schema version 1
carries the transaction, selected scope, and exact ordered restart arguments.
An empty array leaves Launcher stopped. An array containing one empty string
requests a default launch. Updater derives the executable path from the verified
installation receipt. Standalone Setup and older Updaters launch directly.

Updater requests `monitor` before spawning each child. Launcher sends
`ready` when its message pump processes the startup notification after
rendering. A hidden drawer can be ready. [Recovery from a saved
profile](configuration.md#recover-from-a-bad-edit) also counts as ready.
The new dock offers **Edit** after reporting success. A staged restart
never falls back to a saved profile, so its parent can stay open when
the edited settings are invalid. Updater drains a queued reply even if
the child has exited. **Review update** ends observation and lets a slow
dock finish starting without a supervising connection.

For a failed start, Updater's **Edit** uses the verified source and coordinates
in the [startup failure record](#startup-failure-record). It tries registered
Notepad++ and falls back to Windows Notepad. A running drawer instead uses
its [configured editor](configuration.md#choose-a-preferred-editor). Other instances
continue to be monitored while **Keep waiting** is open. **Start again**
retries only the failed launches of the same verified update. An instance
still starting prevents a duplicate retry. Ordinary launches continue to report their own errors.
