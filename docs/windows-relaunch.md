<!-- Launcher (documentation) - docs/windows-relaunch.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# Windows restart arguments and window text replies

`include/win32/window_text_reply.hpp` and `src/window_text_reply.cpp` provide a
small Windows transport independent of Launcher configuration, window classes,
process discovery, or shutdown policy. They depend only on the Windows SDK and
the C++ standard library. `WindowTextReply` is configured with a registered
message name and an owned, immutable response string. Other applications can use
the same code with their own response. `tools/installer/WindowTextQuery.cs` is an
independent managed client for the same protocol.

## Request and response

The requesting thread creates a temporary message-only receiver window and
sends the registered request to a particular application window:

* `wParam`: the receiver HWND.
* `lParam`: a nonzero correlation cookie.

The application sends a second, synchronous message back to that receiver:

* Message: `WM_COPYDATA`.
* `wParam`: the responding application HWND.
* `COPYDATASTRUCT.dwData`: the request's cookie, echoed unchanged.
* `COPYDATASTRUCT.cbData`: the UTF-16 string's byte count, including its NUL.
* `COPYDATASTRUCT.lpData`: the string, without embedded NUL characters.

The maximum payload is 32,767 UTF-16 code units including the terminating NUL.
An empty response is valid. The receiver matches the window, process and cookie,
validates the byte count and terminator, and copies the text before returning
`TRUE`. The application returns `1` from the original request after an accepted
reply, or `-1` if the reply failed. An unsupported request normally returns `0`.

These cross-process sends use timeouts. Windows does not enforce the timeout
when a window shares the caller's input queue. The query deliberately omits
`SMTO_BLOCK`: the requesting thread must dispatch the reverse sent message while waiting inside
its original send. No text or pointer is returned through `LRESULT`, and the
receiver never retains the system-owned `WM_COPYDATA` buffer.

Query and response run between the ordinary application and ordinary setup
wizard. The elevated file worker does not receive replies or launch programs.
The window/cookie checks associate a reply with its outstanding query; they are
not a security boundary against other processes running as the same user.

## Application policy

The shared request name for restart arguments is
`Dlugosz.RestartArguments.v1`. Its response is the complete synthesized argument
string, **without the executable name**. The updater chooses the replacement
executable. The transport does not parse or alter this string.

Launcher configures its response after successful initialization. It includes
the resolved absolute `--config` path when the configuration was explicitly
named, plus persistent test/scenario options when applicable. Implicit default
configuration selection remains implicit. Relative application paths must be
resolved when synthesizing arguments so the response can be used from a new
working directory. Logging follows the selected configuration's `[logging].file`.

The Restart menu uses exactly the same configured string. Its process handoff
adds a fresh `+supervised(0x...)` first argument. The saved restart text
omits the launch mode, process handle and one-shot commands such as stop,
preview and smoke test. Restart closes only its own instance after its
replacement is ready and the running dock has committed the handoff.

## Launch mode and early errors

Only the first argument after the executable can select a launch mode. A
leading `+` reserves that argument for a mode name. The only defined name is
`supervised`. Launcher consumes `+supervised` before reading the ordinary
arguments. The marker is local to this launch and never goes in a saved
restart string. Use `.\+work.toml` or `--config +work.toml` for a profile
whose name begins with a plus sign.

An ordinary command line error gets a message box, even if the command
included `--smoke-test` or another unattended operation. A required operand
must be nonempty and cannot begin with `--` or be `-Embedding`. Use an explicit
path such as `.\--stop` for a literal filename. Valid unattended commands
retain their usual behavior.

### Supervised protocol 1

The `VERSIONINFO` string `\\StringFileInfo\\040904b0\\SupervisedProtocol`
has value `1`. The product version is independent. Updater checks this
value in the verified executable before starting the group. If the field
is absent or unsupported, Updater asks the user to open Launcher manually.
The first advertised revision supports the following conversations.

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

Each message is a single write of UTF-16LE without a BOM, terminal NUL or
length prefix. Commands and `ready` consist of exactly the lower-case word.
Windows message boundaries frame records in both directions.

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
  `report` is reserved for a future file transfer and rejected in version 1.
* `details` is required and consumes all remaining text, including line
  breaks. No line within it can supply an editor target.

The sender reserves 512 UTF-16 code units for the explanation, drops
metadata that cannot fit whole, and truncates at a character boundary with
an ellipsis. Both controllers discard malformed or oversized records.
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
stops the operation before any instance is closed. Older versions that do not
implement this request must be closed manually before upgrading.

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
other installations and portable copies are not closed. `Launcher.exe --stop`
continues to close every matching instance from its own executable path and
does not select instances by configuration.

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
For a failed start, **Edit** uses the verified source and coordinates in
the [startup failure record](#startup-failure-record). Other instances
continue to be monitored while **Keep waiting** is open. **Start again**
retries only the failed launches of the same verified update. An instance
still starting prevents a duplicate retry. Ordinary launches continue to report their own errors.
