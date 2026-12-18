// Launcher - src/startup_diagnostic.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <charconv>
#include <iterator>
#include <limits>
#include <span>
#endif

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

bool high_surrogate(wchar_t ch) noexcept { return ch >= 0xd800 && ch <= 0xdbff; }

bool valid_text(std::wstring_view text) noexcept {
    bool needs_low = false;
    for (const auto ch : text) {
        if (!ch || needs_low != (ch >= 0xdc00 && ch <= 0xdfff))  return false;
        needs_low = high_surrogate(ch);
    }
    return !needs_low;
}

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

} // namespace

std::wstring_view StartupDiagnostic::encode(Buffer& buffer) const noexcept {
    std::span<wchar_t> room = buffer;
    const auto append = [&room](auto text) {
        std::ranges::copy(text, room.begin());
        room = room.subspan(text.size());
    };
    append(settings ? settings_error : startup);
    append(L"\n"sv);
    // Reserve space for a complete details label and at least 512 code units.
    constexpr auto reserved = details_label.size() + 512uz;
    const bool include_source = settings && source.size() <= room.size() - reserved - source_label.size() - 1 &&
        valid_source(source) && valid_text(source);
    if (include_source) {
        append(source_label);
        append(source);
        append(L"\n"sv);
    }
    if (include_source && line && column && line <= max_coordinate && column <= max_coordinate) {
        char digits[21]; // Two ten-digit positive integers and the colon.
        const auto end = std::end(digits);
        auto colon = std::to_chars(digits, end, line).ptr;
        *colon = ':';
        const std::string_view position{digits, std::to_chars(colon + 1, end, column).ptr};
        if (position_label.size() + position.size() + 1 <= room.size() - reserved) {
            append(position_label);
            append(position);
            append(L"\n"sv);
        }
    }
    append(details_label);

    auto body = detail;
    const bool truncate = body.size() > room.size();
    if (truncate) {
        body.remove_suffix(body.size() - room.size() + 1);
        if (high_surrogate(body.back()))  body.remove_suffix(1);
    }
    if (body.empty() || !valid_text(body)) {
        append(std::wstring_view(fallback));
    } else {
        append(body);
        if (truncate)  append(L"\u2026"sv);
    }
    return {buffer.data(), room.data()};
}

std::optional<StartupDiagnostic> StartupDiagnostic::decode(std::wstring_view message) noexcept {
    if (message.size() > byte_limit / sizeof(wchar_t) || !valid_text(message))  return {};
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
