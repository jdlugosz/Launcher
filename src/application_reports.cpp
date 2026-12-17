// Launcher - src/application_reports.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <array>
#include <fstream>
#include <sstream>
#endif

#include "application_reports.hpp"
#include "application_text.hpp"
#include "launcher/colors.hpp"
#include "launcher/jmd_files.hpp"

namespace launcher::app {

void write_color_error_report(const UnknownColorError& error, const std::filesystem::path& profile,
    const std::filesystem::path& destination, const FileLookup& files)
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
    files.write_text(destination, output.view());
}

std::filesystem::path write_adobe_cc_report(std::u8string_view text, std::filesystem::path destination)
{
    if (destination.empty()) {
        const auto temporary = std::filesystem::temp_directory_path();
        std::array<wchar_t, MAX_PATH> name{};
        if (!GetTempFileNameW(temporary.c_str(), L"LAC", 0, name.data())) {
            throw jmd::last_error("Cannot create the AdobeCC report");
        }
        destination = name.data();
    }
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "\xEF\xBB\xBF" << jmd::operator+(text);
    output.close();
    return destination;
}

} // namespace launcher::app
