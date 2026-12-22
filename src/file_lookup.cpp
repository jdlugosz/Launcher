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

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <ranges>
#include <string_view>
#include <system_error>
#include <utility>
#endif

#include "launcher/file_lookup.hpp"
#include "launcher/config_error.hpp"
#include "file_access.hpp"
#include "file_access_open.hpp"

namespace launcher {

const std::filesystem::path& user_data_directory()
{
    static const auto directory = jmd::known_folder(FOLDERID_LocalAppData, KF_FLAG_CREATE) / L"D\u0142ugosz" / L"Launcher";
    return directory;
}

namespace {
namespace fs = std::filesystem;
using file_access::full_path;
using file_access::open_candidate;
using file_access::validate_name;

using jmd::same_directory;
using jmd::operator+;

fs::path known_folder(REFKNOWNFOLDERID id) try {
    return jmd::known_folder(id, KF_FLAG_DONT_VERIFY);
} catch (const std::system_error& error) {
    throw ConfigError("Cannot locate a Windows application folder: " + error.code().message());
}

InstallationScope scope_for_directory(const fs::path& directory) {
    static const auto local = known_folder(FOLDERID_LocalAppData) / LR"(Programs\Długosz\Launcher)";
    static const auto machine = known_folder(FOLDERID_ProgramFiles) / LR"(Długosz\Launcher)";
    if (same_directory(directory, machine)) { return InstallationScope::all_users; }
    if (same_directory(directory, local)) { return InstallationScope::current_user; }
    return InstallationScope::portable;
}

template<class TryCandidate>
auto find_candidate(const FileLookup& files, const fs::path& name, FileLookupMode mode, TryCandidate try_candidate)
{
    validate_name(name);
    if (name.is_absolute() || mode == FileLookupMode::exact_path) {
        return try_candidate(full_path(name));
    }
    for (const auto& directory : files.directories()) {
        if (auto result = try_candidate(directory / name)) { return result; }
    }
    return decltype(try_candidate(name)){};
}

std::optional<FileText> try_read_text(fs::path path) {
    if (auto text = file_access::try_read_file(path)) {
        return FileText{jmd::TextSource::from_file(std::move(path)), std::move(*text)};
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

std::optional<fs::path> FileLookup::find(const fs::path& name, FileLookupMode mode) const {
    if (auto file = find_candidate(*this, name, mode, open_candidate)) { return std::move(file.path); }
    return std::nullopt;
}

fs::path FileLookup::require(const fs::path& name, FileLookupMode mode) const {
    if (mode == FileLookupMode::exact_path) { return file_access::require_exact_file(name); }
    if (const auto path = find(name, mode)) { return *path; }
    throw ConfigError(missing_message(name, mode));
}

std::string FileLookup::missing_message(const fs::path& name, FileLookupMode mode) const {
    if (mode == FileLookupMode::exact_path) { return file_access::missing_message(exact_path(name)); }
    if (name.is_absolute()) { return file_access::missing_message(name); }
    auto message = std::format("Cannot find file '{}'; searched:", +name.u8string());
    for (const auto& directory : directories_) { message.append("\n  ").append(+(directory / name).u8string()); }
    return message + ": " + std::system_category().message(ERROR_FILE_NOT_FOUND) + " (2)";
}

FileText FileLookup::read_text(const fs::path& name, FileLookupMode mode) const {
    if (auto source = read_optional_text(name, mode)) { return std::move(*source); }
    throw ConfigError(missing_message(name, mode));
}

std::optional<FileText> FileLookup::read_optional_text(const fs::path& name, FileLookupMode mode) const {
    return find_candidate(*this, name, mode, try_read_text);
}

fs::path FileLookup::exact_path(const fs::path& name) {
    validate_name(name);
    return full_path(name);
}

fs::path FileLookup::runtime_path(const fs::path& configuration) const {
    auto result = configuration;
    result.replace_extension(L".runtime.toml");
    return result;
}

std::ofstream FileLookup::open_output(const fs::path& name, bool append) {
    const auto path = exact_path(name);
    std::ofstream output(path, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!output) {
        const std::error_code error(errno ? errno : EIO, std::generic_category());
        throw ConfigError(std::format("Cannot open output file '{}': {} ({})", +path.u8string(), error.message(), error.value()));
    }
    return output;
}

void FileLookup::write_text(const fs::path& name, std::string_view text) {
    const auto path = exact_path(name);
    auto output = open_output(path);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) {
        throw ConfigError(std::format("Cannot finish writing file '{}': {}", +path.u8string(),
            std::generic_category().message(errno ? errno : EIO)));
    }
}

void FileLookup::write_text(const fs::path& name, std::u8string_view text) {
    write_text(name, +text);
}

std::u8string FileLookup::read_file(const fs::path& filename, std::size_t maximum_bytes) {
    return file_access::read_exact_file(filename, maximum_bytes);
}

} // namespace launcher
