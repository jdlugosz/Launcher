<!-- Launcher (documentation) - docs/manual/version-discovery/chapters/09-shutdown.md
     <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt. -->

# 9. Shutdown, restart, and providers that never return

Shared ownership solves the lifetime of a job's inputs and result. It does not by itself make process shutdown safe. A blocked worker can still be executing C++ or a provider after its window, service, and logging owners have gone away. Ordinary CRT and static teardown must not run concurrently with that worker merely because no application object still wants its answer.

@figure shutdown | Normal cleanup finishes first. Native exit observation then decides whether ordinary process teardown is safe.

## Publication is earlier than thread exit

A worker publishes its result before the executor's thread function finishes. The executor clears the `Work` object and its arbitrary captures, signals the completion Event, and then returns. Even after collection sees ready and releases a service slot, Windows may not yet have marked that thread handle signaled.

The runtime therefore keeps every accepted `std::thread` registered. Reaping uses a zero-time native wait and joins only a thread already observed exited. It never joins live provider work on the UI thread. Scheduling counts active discovery jobs, not a strict instantaneous count of native thread handles; finished threads can briefly remain registered while their exits are observed.

@source src/version_discovery_runtime.cpp | std::size_t NativeBackgroundExecutor::reap_exited()
@source include/launcher/version_discovery_runtime.hpp | // A published job need not have exited its native thread yet.

## Explicit cleanup, then a process boundary

Closing the window first stops new admission, cancels pending launch intentions, deactivates discovery, and releases UI-owned work. The window removes its hooks, tooltips, graphics, notification registration, and other native owners. The application also performs its normal persistence, logging, COM, and restart cleanup before the final runtime decision.

`BackgroundLifetime` is constructed before these owners and destroyed after them, including when the outer exception boundary unwinds. After handling the requested operation or reporting a C++ exception, `LauncherApplication::run` records the signed exit code with `remember_exit_code`. Its final call reaps exited threads; if none remain, ordinary C++ and process teardown can proceed.

@source src/main.cpp | class BackgroundLifetime final
@source src/window.cpp | case WM_DESTROY:

If native work is still live, the runtime instead terminates its own entire process with `TerminateProcess`. This intentionally skips later CRT/static teardown. It neither detaches threads and hopes for the best nor forcibly terminates one worker while continuing to use its process. The explicit cleanup boundary is the reason settings and owned UI resources can still be handled before that final choice.

@code src/version_discovery_runtime.cpp | void NativeBackgroundExecutor::finish_process_if_busy | 11 | The final process decision runs after explicit application-owner cleanup.

Completion infrastructure failures have their own emergency exit codes. A failed `SetEvent`, for example, cannot silently leave a permanently pending icon. That emergency worker path has no promise to flush logs or execute the normal UI cleanup. Destruction of a runtime still owning live threads without first using the explicit final boundary is an invariant failure.

@source src/version_discovery_runtime.cpp | [[noreturn]] void end_process

## Restart and reload

A file change and **Restart / Reload** use the same handoff. The current drawer remains available while a dedicated `std::jthread` starts a hidden replacement. The parent queues `restart` on a duplex message pipe before creating the child. The replacement inherits one synchronous endpoint for its three standard handles. The process handle in `+supervised(0x...)` delays reveal until the parent exits.

@source include/launcher/restart.hpp | class PendingRestart final
@source src/window.cpp | void Window::Impl::start_restart()

The child replies with `ready` or a settings or startup diagnostic. The worker publishes its result and signals the shared completion event. The outer message loop makes the decision after modal UI returns. A newer save can supersede a pending restart. The parent sends `cancel` to abandon the attempt or `proceed` to commit and close. A lost pipe never authorizes a reveal.

After `proceed`, the replacement waits for the parent's process to exit before resuming its log and revealing. A failed reload leaves the old dock running. The restart worker observes stop requests and joins during window cleanup. The [supervised protocol](../../../windows-relaunch.md#supervised-protocol-2) describes this handoff. The separate running-drawer command `close` ends a query without quitting the application.

@source src/restart.cpp | LaunchResult StartupHandoff::complete_restart()
@source src/window.cpp | void Window::Impl::finish_restart()

## What the bounds do not promise

Sixteen admitted discovery jobs are finite protection against blocked providers, not a recovery mechanism for them. If all slots are held, further work remains honestly queued. Hiding a tab cannot cancel an in-progress `FindNext`, metadata operation, image decoder, or Shell call. The thread-local critical-error policy helps removed drives return errors without Windows critical-error dialogs, but cannot make every network provider respond.

The final process boundary avoids racing language-runtime teardown; it does not promise bounded kernel or provider reaping time. A future requirement to recover capacity from a permanently stuck provider while continuing the same application would call for a stronger isolation boundary, such as a helper process. That is a different architecture from the delivered worker design.

@source src/version_discovery_runtime.cpp | struct ThreadFilesystemErrorMode final
@source include/launcher/version_discovery_runtime.hpp | // process before CRT/static teardown; it does not terminate one thread or
