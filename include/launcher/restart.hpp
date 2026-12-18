// Launcher - include/launcher/restart.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef __INTELLISENSE__
import jmd.handle;
#else
#include <jmd/handle.hpp>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#endif

#include "launcher/launch.hpp"

namespace launcher {

struct SettingsErrorLocation final {
    std::filesystem::path file;
    std::uint32_t line = 0;
    std::uint32_t column = 0;
};

// The worker waits for a hidden replacement. The UI decides whether that
// particular save is still current. Dropping the decision cancels the restart.
class PendingRestart final {
public:
    PendingRestart() = default;
    PendingRestart(const PendingRestart&) = delete;
    PendingRestart& operator=(const PendingRestart&) = delete;
    ~PendingRestart() { cancel(); }

    [[nodiscard]] LaunchResult start(const std::filesystem::path& executable,
        std::wstring_view arguments, std::stop_token stop = {}, SettingsErrorLocation* settings_error = nullptr);
    [[nodiscard]] LaunchResult commit();
    void cancel() noexcept;

private:
    jmd::OwnedHandle channel_;
    jmd::OwnedHandle child_;
};

std::wstring restart_command_line(const std::filesystem::path& executable,
    std::wstring_view arguments, std::uintptr_t wait_before_reveal);

} // namespace launcher
