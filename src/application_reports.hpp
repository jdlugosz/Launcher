// Launcher - src/application_reports.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#include <string_view>
#endif

#include "launcher/launch.hpp"

namespace launcher::app {

launcher::NativeLaunchAction filesystem_log_action(const std::filesystem::path& journal);
std::filesystem::path write_adobe_cc_report(std::u8string_view text, std::filesystem::path destination = {});

} // namespace launcher::app
