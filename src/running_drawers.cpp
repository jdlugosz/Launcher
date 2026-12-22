// Launcher - src/running_drawers.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#endif

#include "running_drawers.hpp"
#include "window.hpp"
#include "startup_mutex.hpp"
#include "launcher/instance_pipe.hpp"
#include "launcher/jmd_files.hpp"

namespace launcher {
namespace {

struct Drawer {
    HWND window;
    DWORD process_id;
};

struct Search {
    const std::wstring& scope;
    std::vector<Drawer> found;
};

BOOL CALLBACK collect_drawer(HWND window, LPARAM parameter) try
{
    auto& search = *reinterpret_cast<Search*>(parameter);
    if (GetPropW(window, search.scope.c_str()) != window)  return TRUE;
    const auto pid = app::Window::drawer_process(window);
    if (pid && pid != GetCurrentProcessId())
        search.found.push_back({window, pid});
    return TRUE;
} catch (...) {
    SetLastError(ERROR_OUTOFMEMORY);
    return FALSE;
}

std::vector<Drawer> drawers(const StartupMutex& startup)
{
    Search search{startup.name(), {}};
    if (!EnumWindows(collect_drawer, reinterpret_cast<LPARAM>(&search)))
        throw jmd::last_error("Enumerate Launcher drawers");
    return std::move(search.found);
}

bool same_profile(const std::filesystem::path& left, const std::filesystem::path& right)
{
    // An editor can replace a file under a running dock. Compare the live
    // names first, then resolve aliases and hard links at the time of launch.
    if (left == right)  return true;
    std::error_code error;
    return std::filesystem::equivalent(left, right, error);
}

bool still_running(const Drawer& drawer, const StartupMutex& startup)
{
    return app::Window::drawer_process(drawer.window) == drawer.process_id &&
        GetPropW(drawer.window, startup.name().c_str()) == drawer.window;
}

} // namespace

bool reveal_matching_drawer(const StartupMutex& startup, const std::filesystem::path& profile)
{
    for (const auto& drawer : drawers(startup)) {
        try {
            InstanceConnection channel(drawer.window, drawer.process_id);
            const bool match = same_profile(profile, channel.profile().path);
            if (match)  channel.reveal();
            channel.close();
            if (match)  return true;
        } catch (const std::system_error&) {
            // A disappearing dock is harmless. A live, unresponsive dock
            // might own this profile, so never start a duplicate on timeout.
            if (still_running(drawer, startup))  throw;
        }
    }
    return false;
}

DrawerReport reveal_all_drawers(const StartupMutex& startup)
{
    DrawerReport report;
    for (const auto& drawer : drawers(startup)) {
        try {
            InstanceConnection channel(drawer.window, drawer.process_id);
            channel.reveal();
            report.paths.push_back(channel.profile().path);
            channel.close();
        } catch (const std::system_error&) {
            if (still_running(drawer, startup))  ++report.unavailable;
        }
    }
    std::ranges::sort(report.paths);
    return report;
}

} // namespace launcher
