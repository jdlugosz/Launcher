// Launcher - src/application_reports.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.files.factory;
#else
#include <algorithm>
#include <format>
#include <fstream>
#include <jmd/file_factory.hpp>
#endif

#include "application_reports.hpp"
#include "application_text.hpp"
#include "launcher/colors.hpp"
#include "report_file.hpp"

namespace launcher::app {
namespace {

constexpr std::string_view bom = "\xEF\xBB\xBF";

jmd::OpenedFile create_report(jmd::general_file_factory factory, std::wstring prefix)
{
    factory.prefix(std::move(prefix)).suffix(L".txt").access(GENERIC_WRITE | DELETE);
    return factory();
}

} // namespace

// Adobe discovery can call this on a background thread without a UI owner.
ReportFile::ReportFile()
    : file_(create_report(jmd::tempfile_factory{jmd::tempfile_factory::Prompt::never}, L"Launcher-")) {}

ReportFile::ReportFile(const std::filesystem::path& directory, std::wstring prefix)
    : file_(create_report(jmd::general_file_factory{[&directory]() -> jmd::PathSequence {
          co_yield directory;
      }}, std::move(prefix))) {}

ReportFile::~ReportFile()
{
    if (!file_)  return;
    FILE_DISPOSITION_INFO discard{TRUE};
    SetFileInformationByHandle(*file_, FileDispositionInfo, &discard, sizeof(discard));
}

void ReportFile::write(std::string_view bytes)
{
    while (!bytes.empty()) {
        const auto count = static_cast<DWORD>(std::min(bytes.size(), 64 * 1024uz));
        DWORD written = 0;
        if (!WriteFile(*file_, bytes.data(), count, &written, nullptr))  throw jmd::last_error("Cannot write report");
        if (!written)  throw std::runtime_error("No progress writing report");
        bytes.remove_prefix(written);
    }
}

void ReportFile::write_sanitized(std::string_view text)
{
    // The sanitizer yields one character or escape at a time. Keep writes
    // bounded even when the original exception is much larger than the reply.
    std::string buffer;
    for (std::u8string_view piece : text | jmd::sanitize) {
        buffer += jmd::operator+(piece);
        if (buffer.size() >= 8192) {
            write(buffer);
            buffer.clear();
        }
    }
    write(buffer);
}

std::filesystem::path ReportFile::finish()
{
    if (!FlushFileBuffers(*file_))  throw jmd::last_error("Cannot finish writing report");
    file_.handle.reset();
    return std::move(file_.path);
}

std::filesystem::path write_color_error_report(const UnknownColorError& error, const std::filesystem::path& profile,
    const std::filesystem::path& directory)
{
    std::filesystem::create_directories(directory);
    ReportFile output(directory, L"available-colors-");
    output.write(bom);
    output.write_sanitized(error.what());
    output.write("\n");
    if (!profile.empty())  output.write(std::format("Settings: {}\n", jmd::operator+(utf8(profile.native()))));
    output.write("\nLoaded color definitions:\n");
    for (const auto& source : error.sources)  output.write(std::format("  {}\n", jmd::operator+(source)));
    output.write("\n");
    output.write(color_library_report(error.sources));
    return output.finish();
}

std::filesystem::path write_text_report(std::u8string_view text, std::filesystem::path destination)
{
    if (destination.empty()) {
        ReportFile report;
        report.write(bom);
        report.write(jmd::operator+(text));
        return report.finish();
    }
    // --output names the exact file to replace, even if it already exists.
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << bom << jmd::operator+(text);
    output.close();
    return destination;
}

} // namespace launcher::app
