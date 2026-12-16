// Launcher - include/launcher/version_discovery_runtime.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifdef __INTELLISENSE__
#include <cstddef>
#include <memory>
#endif

#include "launcher/version_discovery.hpp"

namespace launcher {

// The application shares this executor across version discovery, item
// preparation and Shell operations. All public methods run on the owner
// thread. start() creates one std::thread per accepted job. Callers decide
// what to queue and how many jobs to start.
//
// Jobs can outlive the submitting window or service. Workers retain only the
// callable and the shared completion event. Each job must own its inputs and
// publish its result or failure without calling back into the owner.
//
// The worker catches any escaping C++ exception, releases the callable and
// its captures, then signals the manual-reset event. One signal can cover
// several jobs. Only the native thread handle confirms that a worker exited.
//
// After application cleanup, call finish_process_if_busy() before destruction.
// It joins exited workers and ends the process if any workers are still live.
class NativeBackgroundExecutor final : public BackgroundExecutor {
public:
    NativeBackgroundExecutor();
    ~NativeBackgroundExecutor() override;
    NativeBackgroundExecutor(const NativeBackgroundExecutor&) = delete;
    NativeBackgroundExecutor& operator=(const NativeBackgroundExecutor&) = delete;
    NativeBackgroundExecutor(NativeBackgroundExecutor&&) = delete;
    NativeBackgroundExecutor& operator=(NativeBackgroundExecutor&&) = delete;

    void start(Work work) override;
    void stop_admission() noexcept;

    // Borrowed handle: keep this owner alive throughout every UI wait. Reset
    // BEFORE inspecting published jobs, never after the collection pass.
    HANDLE completion_event() const noexcept;
    void reset_completion();

    // A published job need not have exited its native thread yet. Reap only
    // handles already observed signaled; no method waits for a live worker.
    std::size_t reap_exited();
    std::size_t worker_count() const noexcept;
    bool shutdown_ready();

    // Call after settings, restart bookkeeping, UI/COM owners and logging have
    // received their explicit cleanup. With live workers this ends the entire
    // process before CRT/static teardown; it does not terminate one thread or
    // promise bounded kernel/provider reaping. Returns only when none remain;
    // an exit-observation failure uses a distinct emergency exit code. Safe to
    // call from the application's final noexcept scope guard.
    void finish_process_if_busy(unsigned int exit_code) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace launcher
