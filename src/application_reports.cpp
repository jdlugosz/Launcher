// Launcher - src/application_reports.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <chrono>
#include <format>
#include <fstream>
#include <sstream>
#endif

#include "application_reports.hpp"
#include "application_text.hpp"
#include "launcher/colors.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/jmd_files.hpp"

namespace launcher::app {

void write_color_error_report(const UnknownColorError& error, const std::filesystem::path& profile,
    const std::filesystem::path& destination)
{
    std::filesystem::create_directories(destination.parent_path());
    std::ostringstream output;
    output << "\xEF\xBB\xBF";
    for (std::u8string_view piece : std::string_view(error.what()) | jmd::sanitize) {
        output << jmd::operator+(piece);
    }
    output << '\n';
    if (!profile.empty()) { output << "Settings: " << jmd::operator+(utf8(profile.native())) << '\n'; }
    output << "\nLoaded color definitions:\n";
    for (const auto& source : error.sources) { output << "  " << jmd::operator+(source) << '\n'; }
    output << '\n' << color_library_report(error.sources);
    FileLookup::write_text(destination, output.view());
}

std::filesystem::path write_text_report(std::u8string_view text, std::filesystem::path destination)
{
    auto mode = std::ios::binary | std::ios::trunc;
    if (destination.empty()) {
        // GetTempFileNameW imposes MAX_PATH even on long-path-aware callers.
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        destination = std::filesystem::temp_directory_path() /
            std::format(L"Launcher-{}-{}.txt", GetCurrentProcessId(), stamp);
        mode |= std::ios::noreplace;
    }
    std::ofstream output(destination, mode);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "\xEF\xBB\xBF" << jmd::operator+(text);
    output.close();
    return destination;
}

} // namespace launcher::app
