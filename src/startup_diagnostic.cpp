// Launcher - src/startup_diagnostic.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#endif

#include "launcher/diagnostics.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/jmd_text.hpp"
#include "startup_diagnostic.hpp"

namespace launcher {
namespace {

using namespace std::literals;
constexpr auto startup = L"startup"sv;
constexpr auto settings_error = L"settings"sv;
constexpr auto source_label = L"source: "sv;
constexpr auto position_label = L"position: "sv;
constexpr auto details_label = L"details: "sv;
constexpr auto max_coordinate = std::numeric_limits<std::int32_t>::max();

bool valid_source(std::wstring_view path) noexcept {
    if (path.size() < 4)  return false;
    const auto drive = path.front();
    const bool letter = (drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z');
    if (!(letter && path[1] == L':' && path[2] == L'\\') && !path.starts_with(L"\\\\"))  return false;
    return std::ranges::none_of(path, [](wchar_t ch) { return ch < 32 || (ch >= 127 && ch <= 159); });
}

std::uint32_t coordinate(std::wstring_view text) noexcept {
    if (text.empty() || text.front() == L'0' || text.size() > 10)  return 0;
    std::uint64_t value = 0;
    for (const auto digit : text) {
        if (digit < L'0' || digit > L'9')  return 0;
        value = 10 * value + (digit - L'0');
    }
    return value <= max_coordinate ? static_cast<std::uint32_t>(value) : 0;
}

// Bounded copies normally replace decoder errors. The protocol forbids both
// malformed text and NUL, so ask the encoder to stop with copy_status::invalid.
constexpr auto strict_text = std::views::transform([](char32_t c) -> char32_t {
    if (!c || jmd::is_decode_error(c))  return 0x110000; // Outside the Unicode scalar range.
    return c;
});

auto put_text(std::span<char8_t> room, std::wstring_view text) noexcept {
    auto characters = text | jmd::decode_utf16 | strict_text;
    const auto result = jmd::copy_utf8(characters.begin(), characters.end(), room);
    return std::pair{result.written, result.status};
}

struct DetailSize {
    std::size_t bytes;
    bool truncated;
};

DetailSize put_details(std::span<char8_t> room, std::wstring_view detail) noexcept {
    const auto [written, status] = put_text(room, detail);
    if (!written || status == jmd::copy_status::invalid)
        return {put_text(room, StartupDiagnostic::fallback).first, false};
    if (status == jmd::copy_status::done)  return {written, false};

    // Preserve an exact fit. Only a truncated record needs a three-byte ellipsis.
    constexpr auto ellipsis = u8"\u2026"sv;
    auto end = room.size() - ellipsis.size();
    while (end < written && (room[end] & 0xc0) == 0x80)  --end;
    std::ranges::copy(ellipsis, room.data() + end);
    return {end + ellipsis.size(), true};
}

// Give the file a fresh name and require exclusive creation, even on collision.
std::wstring report_filename()
{
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))  throw std::runtime_error("Cannot name a startup report.");
    std::wstring name = L"Launcher-report-";
    for (auto octet : std::as_bytes(std::span(&id, 1)))
        std::format_to(std::back_inserter(name), L"{:02x}", std::to_integer<unsigned>(octet));
    return name + L".txt";
}

void write_report(const std::filesystem::path& path, const StartupDiagnostic& error, std::string_view original)
{
    std::ofstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    // Opening is outside the cleanup guard. A file we couldn't create isn't ours.
    output.open(path, std::ios::binary | std::ios::noreplace);
    try {
        output << "\xEF\xBB\xBF" << (error.settings ? "Launcher settings error\n" : "Launcher startup error\n");
        if (error.settings && valid_source(error.source) && jmd::valid_utf16_without_nul(error.source)) {
            output << "Source: " << jmd::operator+(jmd::cvt_UTF8{}(error.source)) << '\n';
            if (error.line && error.column && error.line <= max_coordinate && error.column <= max_coordinate)
                output << "Position: " << error.line << ':' << error.column << '\n';
        }
        output << '\n';
        // The dialog rendering is already bounded. Stream the original exception
        // through the same sanitizer so even its last invalid byte is visible.
        for (std::u8string_view piece : original | jmd::sanitize)  output << jmd::operator+(piece);
        output << '\n';
        output.close();
    } catch (...) {
        output.exceptions(std::ios::goodbit);
        if (output.is_open())  output.close();
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        throw;
    }
}

std::u8string save_report(const std::filesystem::path& path, const StartupDiagnostic& error,
        std::string_view original, std::size_t budget)
{
    // Compose the whole notice before creating the file. A long folder name
    // can never displace the filename or cut through a UTF-8 character.
    if (!path.is_absolute() || !valid_source(path.native()))  throw std::runtime_error("Invalid startup report path.");
    const auto note = u8"\nFull details saved in:\n" + jmd::cvt_UTF8{}(path.native());
    if (note.size() + 128 > budget)  throw std::length_error("Startup report path too long.");

    std::u8string summary;
    const auto limit = std::min(240uz, budget - note.size() - 3);
    const auto first_line = original.find_first_of("\r\n");
    const std::string_view heading{original.data(), std::min(first_line, original.size())};
    for (std::u8string_view piece : heading | jmd::sanitize) {
        if (summary.size() + piece.size() > limit) {
            summary += u8"\u2026";
            break;
        }
        summary += piece;
    }
    if (summary.empty())  summary = error.settings ? u8"Launcher could not load settings." : u8"Launcher could not start.";
    summary += note;
    write_report(path, error, original);
    return summary;
}

std::u8string report_notice(const StartupDiagnostic& error, std::string_view original, std::size_t budget,
        const std::filesystem::path& data_directory)
{
    const auto name = report_filename();
    try {
        return save_report(jmd::temp_directory() / name, error, original, budget);
    } catch (...) {
        // A startup failure can precede discovery or creation of the profile directory.
        const auto& directory = data_directory.empty() ? user_data_directory() : data_directory;
        std::filesystem::create_directories(directory);
        return save_report(directory / name, error, original, budget);
    }
}

} // namespace

StartupDiagnostic::InlineRecord StartupDiagnostic::encode_inline(Buffer& buffer) const noexcept {
    std::span<char8_t> room = buffer;
    const auto append_ascii = [&room](auto text) {
        std::ranges::transform(text, room.begin(), [](auto c) { return static_cast<char8_t>(c); });
        room = room.subspan(text.size());
    };
    append_ascii(settings ? settings_error : startup);
    append_ascii("\n"sv);

    // Stage the complete path after its label. Commit neither if it doesn't fit.
    constexpr auto reserved = details_label.size() + 512uz;
    const bool have_source = settings && valid_source(source);
    bool include_source = false;
    if (have_source && source.size() <= room.size() - reserved - source_label.size() - 1) {
        const auto path = room.subspan(source_label.size(), room.size() - reserved - source_label.size() - 1);
        const auto [written, status] = put_text(path, source);
        if (status == jmd::copy_status::done) {
            append_ascii(source_label);
            room = room.subspan(written);
            append_ascii("\n"sv);
            include_source = true;
        }
    }
    bool overflow = have_source && !include_source && jmd::valid_utf16_without_nul(source);
    if (include_source && line && column && line <= max_coordinate && column <= max_coordinate) {
        char digits[21]; // Two ten-digit positive integers and the colon.
        const auto end = std::end(digits);
        auto colon = std::to_chars(digits, end, line).ptr;
        *colon = ':';
        const std::string_view position{digits, std::to_chars(colon + 1, end, column).ptr};
        if (position_label.size() + position.size() + 1 <= room.size() - reserved) {
            append_ascii(position_label);
            append_ascii(position);
            append_ascii("\n"sv);
        } else {
            overflow = true;
        }
    }
    append_ascii(details_label);
    const auto [count, truncated] = put_details(room, detail);
    return {{buffer.data(), room.data() + count}, buffer.size() - room.size(), overflow || truncated};
}

std::u8string_view StartupDiagnostic::encode(Buffer& buffer) const noexcept {
    return encode_inline(buffer).bytes;
}

std::u8string_view StartupDiagnostic::prepare_for_delivery(Buffer& buffer, std::string_view original_error,
        const std::filesystem::path& data_directory) const noexcept {
    const auto record = encode_inline(buffer);
    if (!record.overflow || original_error.empty())  return record.bytes;

    // Retain the original bytes until a complete, closed report is available.
    auto message = record.bytes;
    jmd::try_diagnostic([&] {
        const auto notice = report_notice(*this, original_error, buffer.size() - record.details_offset, data_directory);
        const auto end = std::ranges::copy(notice, buffer.data() + record.details_offset).out;
        message = std::u8string_view(buffer.data(), end);
    });
    return message;
}

std::optional<StartupDiagnostic> StartupDiagnostic::decode(std::u8string_view bytes, TextBuffer& storage) noexcept {
    if (bytes.size() > byte_limit)  return {};
    auto characters = bytes | jmd::decode_utf8 | strict_text;
    const auto decoded = jmd::copy_utf16(characters.begin(), characters.end(), std::span(storage));
    if (decoded.status != jmd::copy_status::done)  return {};
    std::wstring_view message(storage.data(), decoded.written);
    const auto take_line = [&message]() noexcept {
        const auto end = message.find(L'\n');
        if (end == message.npos)  return std::wstring_view{};
        const std::wstring_view text{message.data(), end};
        message.remove_prefix(end + 1);
        return text;
    };
    const auto kind = take_line();
    if (kind != startup && kind != settings_error)  return {};
    std::wstring_view source, position;
    while (!message.starts_with(details_label)) {
        const auto field = take_line();
        const auto colon = field.find(L": "sv);
        if (!colon || colon == field.npos)  return {};
        const std::wstring_view name{field.data(), colon};
        if (name == L"report")  return {}; // Reserved for a future file transfer.
        if (field.starts_with(source_label)) {
            if (kind != settings_error || source.data())  return {};
            source = field;
            source.remove_prefix(source_label.size());
        } else if (field.starts_with(position_label)) {
            if (kind != settings_error || position.data())  return {};
            position = field;
            position.remove_prefix(position_label.size());
        } else if (!std::ranges::all_of(name, [](wchar_t c) { return (L'a' <= c && c <= L'z') || c == L'-'; })) {
            return {};
        }
    }
    message.remove_prefix(details_label.size());
    if (message.empty())  return {};
    StartupDiagnostic result{kind == settings_error, message};
    if (!valid_source(source))  return result;
    result.source = source;
    const auto colon = position.find(L':');
    if (colon == position.npos)  return result;
    const auto line = coordinate({position.data(), colon});
    const auto column = coordinate({position.data() + colon + 1, position.data() + position.size()});
    if (line && column) {
        result.line = line;
        result.column = column;
    }
    return result;
}

} // namespace launcher
