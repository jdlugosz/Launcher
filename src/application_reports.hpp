// Launcher - src/application_reports.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#include <string_view>
#endif

#include "launcher/config_error.hpp"

namespace launcher::app {

std::filesystem::path write_color_error_report(const UnknownColorError& error, const std::filesystem::path& profile,
    const std::filesystem::path& directory);
std::filesystem::path write_text_report(std::u8string_view text, std::filesystem::path destination = {});

} // namespace launcher::app
