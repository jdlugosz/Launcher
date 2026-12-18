// Launcher - src/startup_handoff.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <windows.h>
#include <memory>
#endif

#include "launcher/restart.hpp"

namespace launcher {

// A controller queues its request before spawning the child. Plain supervised
// commands need no pipe. The optional process wait is independent of the request.
class StartupHandoff final {
public:
    StartupHandoff() = default;
    StartupHandoff(std::uintptr_t wait_before_reveal, HANDLE channel);
    static HANDLE standard_channel();

    [[nodiscard]] bool restarting() const noexcept { return channel_ && request_ == Request::restart; }
    [[nodiscard]] bool updating() const noexcept { return channel_ && request_ == Request::monitor; }
    [[nodiscard]] bool delay_reveal() const noexcept { return restarting() || wait_; }
    [[nodiscard]] LaunchResult complete_restart();
    [[nodiscard]] LaunchResult complete_update();
    void wait_before_reveal();
    bool report_failure(bool settings, std::wstring_view detail, std::wstring_view file = {},
        std::uint32_t line = 0, std::uint32_t column = 0) noexcept;

private:
    struct CloseChannel {
        void operator()(HANDLE channel) const noexcept;
    };

    enum class Request { none, restart, monitor };
    Request request_ = Request::none;
    jmd::OwnedHandle wait_;
    std::unique_ptr<void, CloseChannel> channel_;
    bool terminal_ = false;
};

} // namespace launcher
