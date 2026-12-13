// Launcher - src/application_reports.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "application_reports.hpp"
#include "launcher/jmd_files.hpp"
#include <array>
#include <fstream>

namespace launcher::app {

launcher::NativeLaunchAction filesystem_log_action(const std::filesystem::path& journal)
{
    launcher::NativeLaunchAction action;
    action.target = (jmd::system_directory() / L"notepad.exe").native();
    action.arguments = L"\"" + journal.native() + L"\"";
    return action;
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
