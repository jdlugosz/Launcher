// Launcher - include/launcher/restart.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#endif

#include "launcher/launch.hpp"

namespace launcher {

struct RestartHandles final {
    std::uintptr_t parent = 0;
    std::uintptr_t ready = 0;
    std::uintptr_t cancel = 0;
};

struct SettingsErrorLocation final {
    std::filesystem::path file;
    std::uint32_t line = 0;
    std::uint32_t column = 0;
};

// Success means the replacement initialized while hidden and is waiting for
// this process to exit. Run off the UI thread; cancellation retains the parent.
// An optional cancellation handle transfers to the caller on success. Signal
// and close it to abandon a ready replacement, or just close it when committing.
// Arguments contain the application's synthesized persistent options, without
// argv[0] or private handoff switches. Their interpretation belongs to the caller.
LaunchResult restart_launcher(const std::filesystem::path& executable, std::wstring_view arguments,
    std::stop_token stop = {}, std::uintptr_t* cancellation_handle = nullptr,
    SettingsErrorLocation* settings_error = nullptr);

// Prefix the persistent arguments with argv[0], launch mode and fresh handles.
std::wstring restart_command_line(const std::filesystem::path& executable, std::wstring_view arguments, RestartHandles handles);

} // namespace launcher
