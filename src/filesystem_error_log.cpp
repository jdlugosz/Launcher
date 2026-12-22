// Launcher - src/filesystem_error_log.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.log;
#else
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <jmd/log.hpp>
#endif

#include "launcher/jmd_text.hpp"

#include "launcher/filesystem_error_log.hpp"

namespace launcher {
bool is_external_filesystem_error(const TargetScanDiagnostic& diagnostic) noexcept {
    if (!diagnostic.error || diagnostic.limit != TargetScanLimit::none ||
        (diagnostic.operation != TargetScanOperation::probe && diagnostic.operation != TargetScanOperation::enumerate &&
            diagnostic.operation != TargetScanOperation::metadata)) { return false; }
    return diagnostic.error.category() == std::system_category() || diagnostic.error.category() == std::generic_category();
}

namespace {

struct LocalMemoryDeleter {
    void operator()(wchar_t* value) const noexcept { LocalFree(value); }
};

void append_json_string(std::string& output, std::wstring_view value) {
    output += '"';
    auto characters = value | jmd::decode_utf16;
    auto out = jmd::encode_utf8(std::back_inserter(output));
    for (auto it = characters.begin(); it != characters.end(); ++it) {
        const auto c = *it;
        // Preserve unpaired Windows path units as JSON escapes.
        if (jmd::is_decode_error(c) || c < 0x20 || (c >= 0x7f && c <= 0x9f)) {
            const auto unit = jmd::is_decode_error(c) ? it.bad_unit() : c;
            std::format_to(std::back_inserter(output), "\\u{:04x}", static_cast<unsigned>(unit));
        } else {
            if (c == U'"' || c == U'\\')  output += '\\';
            *out++ = c;
        }
    }
    output += '"';
}

std::wstring generic_message(const std::error_code& error) {
    const auto text = error.message();
    if (text.empty()) { return L"No generic error description is available."; }
    if (!std::in_range<int>(text.size())) { throw std::length_error("Generic error message is too long."); }
    try { return jmd::cvt_UTF16{}(text); }
    catch (const std::system_error& failure) {
        if (failure.code().value() != ERROR_NO_UNICODE_TRANSLATION) { throw; }
        // Native CRT generic messages can use the active Windows ANSI page.
        return jmd::windows_ansi_to_utf16(text);
    }
}

std::wstring windows_message(DWORD code) {
    wchar_t* allocation = nullptr;
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&allocation), 0, nullptr);
    const std::unique_ptr<wchar_t, LocalMemoryDeleter> buffer(allocation);
    if (size == 0) { return std::format(L"Windows has no message text for error {}.", code); }
    std::wstring message(buffer.get(), size);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) { message.pop_back(); }
    return message;
}

std::string record_for(const TargetScanDiagnostic& diagnostic) {
    SYSTEMTIME now{};
    GetSystemTime(&now);
    auto record = std::format(R"({{"timestamp":"{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z","path":)",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    append_json_string(record, diagnostic.path.native());
    const bool native = diagnostic.error.category() == std::system_category();
    const auto native_code = static_cast<DWORD>(diagnostic.error.value());
    const auto code = native ? std::to_string(native_code) : std::to_string(diagnostic.error.value());
    std::format_to(std::back_inserter(record), R"(,"error_category":"{}","error_code":{},"error_text":)",
        native ? "Win32" : "generic", code);
    append_json_string(record, native ? windows_message(native_code) : generic_message(diagnostic.error));
    record += "}\n";
    return record;
}

} // namespace

FilesystemErrorLog::FilesystemErrorLog(std::filesystem::path absolute_path, std::uint64_t maximum_bytes, FileLookup files)
    : files_(std::move(files)), path_(std::move(absolute_path)), maximum_bytes_(maximum_bytes) {
    if (!path_.is_absolute() || path_.filename().empty() || path_.native().find(L'\0') != std::wstring::npos || maximum_bytes_ == 0) {
        throw std::invalid_argument("Filesystem error log requires an absolute file path and a positive size budget.");
    }
}

bool FilesystemErrorLog::append(std::span<const TargetScanDiagnostic> diagnostics) noexcept {
    try {
        // A healthy scan must not queue behind another worker's slow journal I/O.
        if (std::none_of(diagnostics.begin(), diagnostics.end(), is_external_filesystem_error)) { return true; }
        const std::lock_guard lock(mutex_);
        const auto path = files_.exact_path(path_);
        for (const auto& diagnostic : diagnostics) {
            if (is_external_filesystem_error(diagnostic)
                && !jmd::append_rotating_log(path, record_for(diagnostic), {.maximum_bytes = maximum_bytes_})) { return false; }
        }
        return true;
    } catch (...) { return false; }
}

} // namespace launcher
