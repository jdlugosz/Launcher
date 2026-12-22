// Launcher - src/running_drawers.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#include <string>
#include <vector>
#endif

namespace launcher {
class StartupMutex;

struct DrawerReport {
    std::vector<std::wstring> paths;
    int unavailable = 0;
};

bool reveal_matching_drawer(const StartupMutex& startup, const std::filesystem::path& profile);
DrawerReport reveal_all_drawers(const StartupMutex& startup);

} // namespace launcher
