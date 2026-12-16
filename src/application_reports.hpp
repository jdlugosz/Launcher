// Launcher - src/application_reports.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#include <string_view>
#endif

#include "launcher/config_error.hpp"
#include "launcher/file_lookup.hpp"

namespace launcher::app {

void write_color_error_report(const UnknownColorError& error, const std::filesystem::path& profile,
    const std::filesystem::path& destination, const FileLookup& files);
std::filesystem::path write_adobe_cc_report(std::u8string_view text, std::filesystem::path destination = {});

} // namespace launcher::app
