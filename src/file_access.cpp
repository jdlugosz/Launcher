// Launcher - src/file_access.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"
#include <bcrypt.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <array>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#endif

#include "file_access.hpp"
#include "file_access_open.hpp"
#include "launcher/config_error.hpp"

namespace launcher::file_access {
namespace fs = std::filesystem;

using jmd::operator+;

std::wstring path_key(std::wstring path) {
    std::array<std::uint8_t, 32> hash;
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(path.data()),
            static_cast<ULONG>(path.size() * sizeof(wchar_t)), hash.data(), static_cast<ULONG>(hash.size())) < 0)
        throw std::runtime_error("Cannot compute a Launcher path identifier.");
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name;
    name.reserve(hash.size() * 2);
    for (const auto byte : hash) {
        name += hex[byte >> 4];
        name += hex[byte & 15];
    }
    return name;
}

[[noreturn]] static void file_error(std::string_view action, const fs::path& path, DWORD code)
{
    const std::error_code error(static_cast<int>(code), std::system_category());
    throw ConfigError(std::format("{} '{}': {} ({})", action, +path.u8string(), error.message(), code));
}

void validate_name(const fs::path& name)
{
    if (name.empty()) { throw ConfigError("File name must not be empty"); }
    if (!name.is_absolute() && (name.has_root_name() || name.has_root_directory())) {
        throw ConfigError(std::format("File path must be fully absolute or relative: '{}'", +name.u8string()));
    }
}

fs::path full_path(const fs::path& path)
{
    if (path.empty()) { return {}; }
    // filesystem::absolute may otherwise pass a truncated name to Windows.
    if (path.native().find(L'\0') != std::wstring::npos) {
        throw ConfigError("File path must not contain NUL");
    }
    std::error_code error;
    const auto full = fs::absolute(path, error);
    if (error) { throw ConfigError(std::format("Cannot resolve '{}': {}", +path.u8string(), error.message())); }
    return full;
}

[[noreturn]] static void config_file_error(const fs::filesystem_error& error, const fs::path& requested)
{
    const auto message = error.path1() == requested ?
        std::format("Cannot access '{}': {} ({})", +requested.u8string(), error.code().message(), error.code().value()) :
        std::format("Cannot access '{}' while looking for '{}': {} ({})",
            +error.path1().u8string(), +requested.u8string(), error.code().message(), error.code().value());
    ConfigError diagnostic(message);
    diagnostic.source_file = requested;
    throw diagnostic;
}

jmd::OpenedFile open_candidate(fs::path path) try {
    auto handle = jmd::open_read_file(path);
    return {std::move(path), std::move(handle)};
} catch (const fs::filesystem_error& error) {
    config_file_error(error, path);
}

std::string missing_message(const fs::path& path)
{
    return std::format("Cannot find file '{}': {} (2)", +path.u8string(),
        std::system_category().message(ERROR_FILE_NOT_FOUND));
}

fs::path require_exact_file(const fs::path& name)
{
    validate_name(name);
    auto file = open_candidate(full_path(name));
    if (!file) { throw ConfigError(missing_message(file.path)); }
    return std::move(file.path);
}

std::optional<std::u8string> try_read_file(const fs::path& path, std::size_t maximum_bytes)
{
    const auto file = open_candidate(path);
    if (!file) { return std::nullopt; }
    try { return jmd::read_text(file, maximum_bytes); }
    catch (const fs::filesystem_error& error) { config_file_error(error, path); }
}

std::u8string read_exact_file(const fs::path& name, std::size_t maximum_bytes)
{
    const auto path = full_path(name);
    if (auto text = try_read_file(path, maximum_bytes)) { return std::move(*text); }
    file_error("Cannot open file", path, ERROR_FILE_NOT_FOUND);
}

} // namespace launcher::file_access
