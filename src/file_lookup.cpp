// Launcher - src/file_lookup.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/file_lookup.hpp"
#include "launcher/color_resources.hpp"
#include "launcher/config_error.hpp"
#include "file_access.hpp"
#include "file_access_open.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <ranges>
#include <string_view>
#include <system_error>
#include <utility>

namespace launcher {
namespace {
namespace fs = std::filesystem;
using file_access::file_error;
using file_access::full_path;
using file_access::open_candidate;
using file_access::path_text;
using file_access::validate_name;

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

template<class TryCandidate>
auto find_candidate(const FileLookup& files, const fs::path& name, FileFallback fallback, TryCandidate try_candidate)
{
    validate_name(name);
    if (name.is_absolute() || fallback == FileFallback::exact_file) {
        return try_candidate(full_path(name));
    }
    for (const auto& directory : files.directories()) {
        if (auto result = try_candidate(directory / name)) { return result; }
    }
    return decltype(try_candidate(name)){};
}

std::optional<FileText> try_read_text(fs::path path) {
    auto source = jmd::TextSource::from_file(std::move(path));
    try {
        if (auto text = source.try_load()) { return FileText{std::move(source), std::move(*text)}; }
    } catch (const fs::filesystem_error& error) {
        file_access::config_file_error(error, *source.file_path());
    }
    return std::nullopt;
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
    if (auto file = find_candidate(*this, name, fallback, open_candidate)) { return std::move(file.path); }
    return std::nullopt;
}

fs::path FileLookup::require(const fs::path& name, FileFallback fallback) const {
    if (fallback == FileFallback::exact_file) { return file_access::require_exact_file(name); }
    if (const auto path = find(name, fallback)) { return *path; }
    throw ConfigError(missing_message(name, fallback));
}

std::string FileLookup::missing_message(const fs::path& name, FileFallback fallback) const {
    if (fallback == FileFallback::exact_file) { return file_access::missing_message(exact_path(name)); }
    if (name.is_absolute()) { return file_access::missing_message(name); }
    std::string message = "Cannot find file '" + path_text(name) + "'; searched:";
    for (const auto& directory : directories_) { message += "\n  " + path_text(directory / name); }
    return message + ": " + std::system_category().message(ERROR_FILE_NOT_FOUND) + " (2)";
}

FileText FileLookup::read_text(const fs::path& name, FileFallback fallback) const {
    if (auto source = read_optional_text(name, fallback)) { return std::move(*source); }
    throw ConfigError(missing_message(name, fallback));
}

std::optional<FileText> FileLookup::read_optional_text(const fs::path& name, FileFallback fallback) const {
    if (auto loaded = find_candidate(*this, name, fallback, try_read_text)) { return loaded; }
    if (fallback == FileFallback::embedded_resource && !name.is_absolute()) {
        const auto filename = path_text(name);
        try {
            auto source = color_resource_source(filename);
            auto text = source.load();
            return FileText{std::move(source), std::move(text)};
        } catch (const std::exception& error) {
            throw ConfigError(path_text(module_filename()) + "!resource:" + filename + ": " + error.what());
        }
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
    return file_access::read_exact_file(filename, maximum_bytes);
}

} // namespace launcher
