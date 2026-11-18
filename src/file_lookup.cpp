#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/file_lookup.hpp"
#include "launcher/color_resources.hpp"
#include "launcher/config_error.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <ranges>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef __INTELLISENSE__
#include <jmd/files.hpp>
#else
import jmd.files;
#endif

namespace launcher {
namespace {
namespace fs = std::filesystem;

std::string path_text(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

[[noreturn]] void file_error(std::string_view action, const fs::path& path, DWORD code) {
    const std::error_code error(static_cast<int>(code), std::system_category());
    throw ConfigError(std::format("{} '{}': {} ({})", action, path_text(path), error.message(), code));
}

fs::path full_path(const fs::path& path) {
    if (path.empty()) { return {}; }
    // filesystem::absolute calls a NUL-terminated Windows API and can otherwise
    // turn an invalid name into a different, valid pathname.
    if (path.native().find(L'\0') != std::wstring::npos) {
        throw ConfigError("File path must not contain NUL");
    }
    std::error_code error;
    const auto full = fs::absolute(path, error);
    if (error) { throw ConfigError(std::format("Cannot resolve '{}': {}", path_text(path), error.message())); }
    return full;
}

using jmd::same_directory;

fs::path known_folder(REFKNOWNFOLDERID id) try {
    return jmd::known_folder(id, KF_FLAG_DONT_VERIFY);
} catch (const std::system_error& error) {
    throw ConfigError("Cannot locate a Windows application folder: " + error.code().message());
}

fs::path module_filename() try {
    return jmd::module_filename();
} catch (const std::system_error& error) {
    file_error("Cannot locate executable", {}, static_cast<DWORD>(error.code().value()));
}

InstallationScope scope_for_directory(const fs::path& directory) {
    static const auto local = known_folder(FOLDERID_LocalAppData) / L"Programs" / L"Długosz" / L"Launcher";
    static const auto machine = known_folder(FOLDERID_ProgramFiles) / L"Długosz" / L"Launcher";
    if (same_directory(directory, machine)) { return InstallationScope::all_users; }
    if (same_directory(directory, local)) { return InstallationScope::current_user; }
    return InstallationScope::portable;
}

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

jmd::OpenedFile open_candidate(fs::path path) try {
    auto handle = jmd::open_read_file(path);
    return {std::move(path), std::move(handle)};
} catch (const fs::filesystem_error& error) {
    config_file_error(error, path);
}

std::string read_open_file(const jmd::OpenedFile& file, std::size_t maximum_bytes = std::numeric_limits<std::size_t>::max()) try {
    return jmd::read_text(file, maximum_bytes);
} catch (const fs::filesystem_error& error) {
    config_file_error(error, file.path);
}

void validate_name(const fs::path& name) {
    if (name.empty()) { throw ConfigError("File name must not be empty"); }
    if (!name.is_absolute() && (name.has_root_name() || name.has_root_directory())) {
        throw ConfigError("File path must be fully absolute or relative: '" + path_text(name) + "'");
    }
}

jmd::OpenedFile find_open_file(const FileLookup& files, const fs::path& name, FileFallback fallback)
{
    validate_name(name);
    if (name.is_absolute() || fallback == FileFallback::exact_file) {
        return open_candidate(full_path(name));
    }
    for (const auto& directory : files.directories()) {
        if (auto file = open_candidate(directory / name)) { return file; }
    }
    return {};
}

} // namespace

FileLookup::FileLookup(fs::path executable, fs::path user_directory, fs::path configuration_directory, bool explicitly_named)
    : executable_(full_path(executable)), user_directory_(full_path(user_directory)), explicitly_named_(explicitly_named) {
    if (!executable_.empty()) { installation_scope_ = scope_for_directory(executable_.parent_path()); }
    if (explicitly_named_ && !configuration_directory.empty()) { directories_.push_back(full_path(configuration_directory)); }
    if (portable()) { directories_.push_back(executable_.parent_path()); }
    if (!user_directory_.empty()) { directories_.push_back(user_directory_); }

    std::vector<fs::path> unique;
    for (const auto& directory : directories_ | std::views::reverse) {
        if (std::ranges::none_of(unique, [&](const auto& existing) { return same_directory(directory, existing); })) {
            unique.push_back(directory);
        }
    }
    std::ranges::reverse(unique);
    directories_ = std::move(unique);
}

std::optional<fs::path> FileLookup::find(const fs::path& name, FileFallback fallback) const {
    if (auto file = find_open_file(*this, name, fallback)) { return std::move(file.path); }
    return std::nullopt;
}

fs::path FileLookup::require(const fs::path& name, FileFallback fallback) const {
    if (const auto path = find(name, fallback)) { return *path; }
    throw ConfigError(missing_message(name, fallback));
}

std::string FileLookup::missing_message(const fs::path& name, FileFallback fallback) const {
    std::string message = "Cannot find file '" + path_text(fallback == FileFallback::exact_file ? exact_path(name) : name) + "'";
    if (!name.is_absolute() && fallback != FileFallback::exact_file) {
        message += "; searched:";
        for (const auto& directory : directories_) { message += "\n  " + path_text(directory / name); }
    }
    return message + ": " + std::system_category().message(ERROR_FILE_NOT_FOUND) + " (2)";
}

FileText FileLookup::read_text(const fs::path& name, FileFallback fallback) const {
    if (auto source = read_optional_text(name, fallback)) { return std::move(*source); }
    throw ConfigError(missing_message(name, fallback));
}

std::optional<FileText> FileLookup::read_optional_text(const fs::path& name, FileFallback fallback) const {
    if (auto file = find_open_file(*this, name, fallback)) {
        auto text = read_open_file(file);
        auto source = path_text(file.path);
        return FileText{std::move(text), std::move(source), std::move(file.path)};
    }
    if (fallback == FileFallback::embedded_resource && !name.is_absolute()) {
        const auto filename = path_text(name);
        const auto source = path_text(module_filename()) + "!resource:" + filename;
        try { return FileText{std::string(color_resource_text(filename)), source, {}}; }
        catch (const std::exception& error) { throw ConfigError(source + ": " + error.what()); }
    }
    return std::nullopt;
}

fs::path FileLookup::exact_path(const fs::path& name) const {
    validate_name(name);
    return full_path(name);
}

fs::path FileLookup::runtime_path(const fs::path& configuration) const {
    auto result = configuration;
    result.replace_extension(L".runtime.toml");
    return result;
}

std::ofstream FileLookup::open_output(const fs::path& name, bool append) const {
    const auto path = exact_path(name);
    std::ofstream output(path, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!output) {
        const std::error_code error(errno ? errno : EIO, std::generic_category());
        throw ConfigError("Cannot open output file '" + path_text(path) + "': " + error.message() + " (" + std::to_string(error.value()) + ")");
    }
    return output;
}

void FileLookup::write_text(const fs::path& name, std::string_view text) const {
    const auto path = exact_path(name);
    auto output = open_output(path);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) { throw ConfigError("Cannot finish writing file '" + path_text(path) + "': " + std::generic_category().message(errno ? errno : EIO)); }
}

std::string FileLookup::read_file(const fs::path& filename, std::size_t maximum_bytes) {
    auto file = open_candidate(full_path(filename));
    if (!file) { file_error("Cannot open file", file.path, ERROR_FILE_NOT_FOUND); }
    return read_open_file(file, maximum_bytes);
}

} // namespace launcher
