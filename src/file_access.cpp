// Launcher - src/file_access.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "file_access.hpp"
#include "file_access_open.hpp"
#include "launcher/config_error.hpp"

#include <format>
#include <system_error>
#include <utility>

namespace launcher::file_access {
namespace fs = std::filesystem;

std::string path_text(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

[[noreturn]] void file_error(std::string_view action, const fs::path& path, DWORD code)
{
    const std::error_code error(static_cast<int>(code), std::system_category());
    throw ConfigError(std::format("{} '{}': {} ({})", action, path_text(path), error.message(), code));
}

void validate_name(const fs::path& name)
{
    if (name.empty()) { throw ConfigError("File name must not be empty"); }
    if (!name.is_absolute() && (name.has_root_name() || name.has_root_directory())) {
        throw ConfigError("File path must be fully absolute or relative: '" + path_text(name) + "'");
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
    if (error) { throw ConfigError(std::format("Cannot resolve '{}': {}", path_text(path), error.message())); }
    return full;
}

namespace {

[[noreturn]] void config_file_error(const fs::filesystem_error& error, const fs::path& requested)
{
    const auto message = error.path1() == requested ?
        std::format("Cannot access '{}': {} ({})", path_text(requested), error.code().message(), error.code().value()) :
        std::format("Cannot access '{}' while looking for '{}': {} ({})",
            path_text(error.path1()), path_text(requested), error.code().message(), error.code().value());
    ConfigError diagnostic(message);
    diagnostic.source_file = requested;
    throw diagnostic;
}

} // namespace

jmd::OpenedFile open_candidate(fs::path path) try {
    auto handle = jmd::open_read_file(path);
    return {std::move(path), std::move(handle)};
} catch (const fs::filesystem_error& error) {
    config_file_error(error, path);
}

std::string read_open_file(const jmd::OpenedFile& file, std::size_t maximum_bytes) try {
    return jmd::read_text(file, maximum_bytes);
} catch (const fs::filesystem_error& error) {
    config_file_error(error, file.path);
}

std::string missing_message(const fs::path& path)
{
    return "Cannot find file '" + path_text(path) + "': " +
        std::system_category().message(ERROR_FILE_NOT_FOUND) + " (2)";
}

fs::path require_exact_file(const fs::path& name)
{
    validate_name(name);
    auto file = open_candidate(full_path(name));
    if (!file) { throw ConfigError(missing_message(file.path)); }
    return std::move(file.path);
}

std::string read_exact_file(const fs::path& name, std::size_t maximum_bytes)
{
    auto file = open_candidate(full_path(name));
    if (!file) { file_error("Cannot open file", file.path, ERROR_FILE_NOT_FOUND); }
    return read_open_file(file, maximum_bytes);
}

} // namespace launcher::file_access
