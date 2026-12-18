// Launcher - src/startup_handoff.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef __INTELLISENSE__
import jmd.handle;
#else
#include <windows.h>
#include <memory>
#include <jmd/handle.hpp>
#endif

#include "launcher/restart.hpp"

namespace launcher {

// The child adopts a complete set of inherited handles only after parsing.
// A failed handoff retains its channel for the application-level error handler.
class StartupHandoff final {
public:
    StartupHandoff() = default;
    StartupHandoff(RestartHandles restart, std::uintptr_t update_ready, HANDLE channel);

    [[nodiscard]] bool restarting() const noexcept { return bool(parent_); }
    [[nodiscard]] bool updating() const noexcept { return ready_ && !parent_; }
    [[nodiscard]] LaunchResult complete_restart();
    [[nodiscard]] LaunchResult complete_update();
    bool report_failure(bool settings, std::wstring_view detail, std::wstring_view file = {},
        std::uint32_t line = 0, std::uint32_t column = 0) noexcept;

private:
    struct CloseChannel {
        void operator()(HANDLE channel) const noexcept;
    };

    jmd::OwnedHandle parent_, ready_, cancel_;
    std::unique_ptr<void, CloseChannel> channel_;
    bool terminal_ = false;
};

} // namespace launcher
