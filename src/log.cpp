// Launcher - src/log.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <system_error>
#include <utility>
#endif

#include "launcher/log.hpp"

namespace launcher {
namespace {

constexpr std::size_t kMessageLimit = 4096;
constexpr std::size_t kPendingLimit = 256;
constexpr std::string_view kTruncated = " [truncated]";

// Leave space after the byte budget for a complete truncation marker.
char* render_message(char* out, auto&& input) {
    using jmd::operator+;
    const auto limit = out + kMessageLimit;
    for (std::u8string_view piece : input | jmd::sanitize) {
        if (piece.size() > static_cast<std::size_t>(limit - out)) {
            return std::ranges::copy(kTruncated, out).out;
        }
        out = std::ranges::copy(+piece, out).out;
    }
    return out;
}

bool writer_busy(DWORD error) noexcept {
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION;
}

} // namespace

std::wstring diagnostic_text(std::string_view message) {
    std::array<char, kMessageLimit + kTruncated.size()> buffer;
    const auto end = render_message(buffer.data(), message);
    return jmd::cvt_UTF16{}(std::string_view(buffer.data(), end));
}

void assign_diagnostic(std::wstring& output, const std::exception& error, std::source_location where) noexcept {
    output.clear();
    jmd::try_diagnostic([&] { output = diagnostic_text(error.what()); }, where);
}

Log::Log(std::filesystem::path default_path) : path_(std::move(default_path)) {}

void Log::CloseHandle::operator()(void* handle) const noexcept {
    ::CloseHandle(handle);
}

void Log::configure(const LoggingOptions& options, const std::filesystem::path& config_directory, const FileLookup& files) {
    files_ = files;
    if (options.file) { path_ = config_directory / *options.file; }
}

std::filesystem::path Log::filesystem_error_path() const {
    return path_.parent_path() / (path_.stem().native() + L".filesystem-errors.log");
}

void Log::prepare() noexcept try {
    if (writer_) { return; }
    const auto base = files_.exact_path(path_);
    std::filesystem::create_directories(base.parent_path());
    for (unsigned number = 1; number != 0; ++number) {
        auto candidate = number == 1 ? base :
            base.parent_path() / (base.stem().native() + L"-" + std::to_wstring(number) + base.extension().native());
        std::error_code error;
        const auto link = std::filesystem::read_symlink(candidate, error);
        const auto destination = error ? candidate : std::filesystem::weakly_canonical(candidate.parent_path() / link);

        // Keep ownership across rotations, which replace the log itself.
        // The empty marker is reusable as soon as Windows closes its handle.
        auto marker = destination;
        marker += L".writer.lock";
        const auto handle = CreateFileW(marker.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            if (writer_busy(GetLastError())) { continue; }
            return;
        }
        decltype(writer_) reservation(handle);

        // Also recognize a writer that opened the log without our marker.
        const auto probe = CreateFileW(destination.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (probe == INVALID_HANDLE_VALUE) {
            const auto failure = GetLastError();
            if (writer_busy(failure)) { continue; }
            if (failure != ERROR_FILE_NOT_FOUND) { return; }
        } else {
            ::CloseHandle(probe);
        }
        path_ = std::move(candidate);
        writer_ = std::move(reservation);
        return;
    }
} catch (...) {
    jmd::diagnostic_failure();
}

void Log::resume() noexcept {
    if (!deferred_) { return; }
    deferred_ = false;
    prepare();
    if (!writer_) { jmd::diagnostic_failure(); }
    write_record({});
    for (const auto& record : pending_) { write_record(record); }
    pending_.clear();
}

std::u8string Log::render(std::wstring_view text) try {
    return jmd::cvt_UTF8{}(text);
} catch (const std::system_error&) {
    return u8"[invalid UTF-16]";
}

void Log::write_parts(std::span<const std::string_view> parts, std::source_location where) {
    if (deferred_ && pending_.size() >= kPendingLimit) { return; }

    SYSTEMTIME time{};
    GetSystemTime(&time);
    constexpr auto prefix_limit = 64uz;
    std::array<char, prefix_limit + kMessageLimit + kTruncated.size() + 1> record;
    const auto prefix = std::format_to_n(record.data(), prefix_limit, "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z pid={} ",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, GetCurrentProcessId());
    // A UTF-8 character may straddle adjacent fragments.
    auto out = render_message(prefix.out, parts | std::views::join);
    *out++ = '\n';
    const std::string_view line(record.data(), out);
    if (deferred_) { pending_.emplace_back(line); }
    else { write_record(line, where); }
}

void Log::write_record(std::string_view record, std::source_location where) noexcept {
    if (writer_ && !jmd::append_rotating_log(path_, record, {.fit_record_before_rotation = false})) {
        jmd::diagnostic_failure(where);
    }
}

void Log::result(Message operation, std::int32_t value) noexcept {
    jmd::try_diagnostic([&] {
        std::array<char, 8> hexadecimal;
        const auto formatted = std::format_to_n(hexadecimal.data(), hexadecimal.size(), "{:X}", static_cast<std::uint32_t>(value));
        write_text(operation, " HRESULT=0x", std::string_view(hexadecimal.data(), formatted.out));
    }, operation.where);
}

} // namespace launcher
