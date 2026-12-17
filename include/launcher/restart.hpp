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
    std::uintptr_t error = 0;
};

struct UpdateStartupHandles final {
    std::uintptr_t ready = 0;
    std::uintptr_t error = 0;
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

// The child calls this after hidden initialization and before opening the shared
// log or showing its window. Both child helpers consume the inherited handles.
LaunchResult complete_restart_handoff(RestartHandles handles);
void report_restart_failure(RestartHandles handles, std::wstring_view message,
    std::wstring_view settings_file = {}, std::uint32_t line = 0, std::uint32_t column = 0) noexcept;

// Post-update startup uses the same event and diagnostic pipe as Restart,
// without a previous process to wait for. Each helper consumes both handles.
LaunchResult complete_update_startup(UpdateStartupHandles handles);
void report_update_startup_failure(UpdateStartupHandles handles, bool settings_error, std::wstring_view message,
    std::wstring_view settings_file = {}, std::uint32_t line = 0, std::uint32_t column = 0) noexcept;

// A supervised command line can fail before the numeric handles are usable.
bool report_supervised_failure(std::wstring_view message) noexcept;

// Prefix the persistent arguments with argv[0], launch mode and fresh handles.
std::wstring restart_command_line(const std::filesystem::path& executable, std::wstring_view arguments, RestartHandles handles);

} // namespace launcher
