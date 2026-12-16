// Launcher - include/launcher/log.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#endif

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

    // Views need only survive this call; deferred records own their text.
    template<class... Parts>
    void write(std::string_view first, const Parts&... rest) noexcept {
        const std::string_view parts[]{first, bytes(rest)...};
        write_parts(parts);
    }

    void result(std::string_view operation, std::int32_t value) noexcept;

private:
    static std::string_view bytes(std::string_view text) noexcept { return text; }
    static std::string_view bytes(std::u8string_view text) noexcept { return jmd::operator+(text); }

    struct CloseHandle final {
        void operator()(void* handle) const noexcept;
    };

    void write_parts(std::span<const std::string_view> parts) noexcept;
    void write_record(std::string_view record) noexcept;

    FileLookup files_{{}, {}};
    std::filesystem::path path_;
    std::unique_ptr<void, CloseHandle> writer_;
    bool deferred_ = true;
    std::vector<std::string> pending_;
};

} // namespace launcher
