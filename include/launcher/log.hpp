// Launcher - include/launcher/log.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#endif

#include "launcher/diagnostics.hpp"
#include "launcher/config.hpp"
#include "launcher/file_lookup.hpp"

namespace launcher {

class Log final {
public:
    explicit Log(std::filesystem::path default_path);
    Log(const Log&) = delete;
    Log& operator=(const Log&) = delete;

    void configure(const LoggingOptions& options, const std::filesystem::path& config_directory, const FileLookup& files = FileLookup({}, {}));
    std::filesystem::path filesystem_error_path() const;
    const FileLookup& files() const { return files_; }
    // Choose the destination before the window captures its journal path.
    void prepare() noexcept;
    void resume() noexcept;

    // Capture the call site before entering the common diagnostic firewall.
    struct Message {
        template<class T> requires std::is_nothrow_constructible_v<std::string_view, const T&>
        Message(const T& value, std::source_location site = std::source_location::current()) noexcept
            : text(value), where(site) {}
        std::string_view text;
        std::source_location where;
    };

    // Pass numbers and wide text directly. All rendering happens inside the
    // firewall. Deferred records own their text before this call returns.
    template<class... Parts>
    void write(Message first, const Parts&... rest) noexcept {
        jmd::try_diagnostic([&] { write_text(first, render(rest)...); }, first.where);
    }

    void result(Message operation, std::int32_t value) noexcept;

private:
    static std::string_view render(std::string_view text) noexcept { return text; }
    static std::u8string_view render(std::u8string_view text) noexcept { return text; }
    static std::u8string render(std::wstring_view text);
    template<class Number> requires std::is_arithmetic_v<Number>
    static std::string render(Number value) { return std::to_string(value); }
    template<class Number> requires std::is_arithmetic_v<Number>
    static std::string render(const std::optional<Number>& value) { return value ? std::to_string(*value) : "none"; }

    static std::string_view bytes(std::string_view text) noexcept { return text; }
    static std::string_view bytes(std::u8string_view text) noexcept { return jmd::operator+(text); }

    template<class... Text>
    void write_text(Message first, const Text&... rest) {
        const std::string_view parts[]{first.text, bytes(rest)...};
        write_parts(parts, first.where);
    }

    struct CloseHandle final {
        void operator()(void* handle) const noexcept;
    };

    void write_parts(std::span<const std::string_view> parts, std::source_location where);
    void write_record(std::string_view record, std::source_location where = std::source_location::current()) noexcept;

    FileLookup files_{{}, {}};
    std::filesystem::path path_;
    std::unique_ptr<void, CloseHandle> writer_;
    bool deferred_ = true;
    std::vector<std::string> pending_;
};

} // namespace launcher
