// Launcher - src/config_storage.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <atomic>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#endif

#include "launcher/config_storage.hpp"
#include "file_access.hpp"
#include "launcher/config.hpp"
#include "launcher/file_lookup.hpp"

namespace launcher {
namespace {

namespace fs = std::filesystem;

using jmd::operator+;

[[noreturn]] void storage_error(std::string_view action,
                                const fs::path& path,
                                const std::error_code& error) {
    throw ConfigError(std::format("{} '{}': {} ({})", action, +path.u8string(), error.message(), error.value()));
}

fs::path create_staging_directory(const fs::path& user_directory) {
    static std::atomic<std::uint64_t> sequence = 0;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const auto name = std::format(L".launcher-seed-{}-{}-{}", GetCurrentProcessId(), GetTickCount64(),
            sequence.fetch_add(1, std::memory_order_relaxed));
        const auto path = user_directory / name;
        std::error_code error;
        if (fs::create_directory(path, error)) {
            return path;
        }
        if (error && error != std::errc::file_exists) {
            storage_error("Cannot create configuration staging directory", path, error);
        }
    }
    throw ConfigError(std::format("Cannot allocate a unique configuration staging directory in '{}'",
        +user_directory.u8string()));
}

class OwnedStagingDirectory {
public:
    explicit OwnedStagingDirectory(fs::path directory) : directory_(std::move(directory)) {}
    OwnedStagingDirectory(const OwnedStagingDirectory&) = delete;
    OwnedStagingDirectory& operator=(const OwnedStagingDirectory&) = delete;

    ~OwnedStagingDirectory() {
        // This directory was exclusively created by this invocation. Remove
        // only its known staging file, never the published user configuration.
        std::error_code ignored;
        fs::remove(directory_ / L"Launcher.toml", ignored);
        fs::remove(directory_, ignored);
    }

    fs::path configuration_path() const { return directory_ / L"Launcher.toml"; }

private:
    fs::path directory_;
};

fs::path recovery_file(const fs::path& directory, const FileText& profile) {
    const auto source = profile.source.file_path();
    if (!source || !source->is_absolute() || !directory.is_absolute())
        throw ConfigError("A recovery copy requires an absolute profile path and user directory.");
    // Keep the complete resolved path as the identity, including its case
    // in case-sensitive directories. The file itself may have been replaced.
    return directory / L"Recovery" / (file_access::path_key(source->native()) + L".toml");
}

} // namespace

ConfigurationFiles ProfileRecovery::load(FileText primary, const FileLookup& files, bool allow_recovery) {
    candidate_.reset();
    problem_.reset();
    try {
        auto loaded = load_configuration_files(primary, files);
        candidate_.emplace(std::move(primary));
        return loaded;
    } catch (const ConfigError& original) {
        if (!allow_recovery)  throw;
        try {
            if (auto saved = files.read_optional_text(recovery_file(directory_, primary), FileLookupMode::exact_path)) {
                // Keep the source name, lookup roots and runtime file anchored
                // to the original. Only the input text comes from Recovery.
                primary.text = std::move(saved->text);
                auto loaded = load_configuration_files(std::move(primary), files);
                problem_ = original;
                return loaded;
            }
        } catch (const std::exception& recovery) {
            ConfigError combined(std::format("{}\n\nThe last working copy could not be loaded. {}",
                original.what(), recovery.what()));
            combined.source_file = original.source_file;
            combined.source_line = original.source_line;
            combined.source_column = original.source_column;
            throw combined;
        }
        throw;
    }
}

void ProfileRecovery::publish(const FileLookup& files) const {
    if (!candidate_)  return;
    const auto destination = recovery_file(directory_, *candidate_);
    const auto directory = destination.parent_path();
    fs::create_directories(directory);
    const OwnedStagingDirectory staging(create_staging_directory(directory));
    const auto pending = staging.configuration_path();
    files.write_text(pending, candidate_->text);
    if (!MoveFileExW(pending.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        storage_error("Cannot publish the last working profile", destination,
            {static_cast<int>(GetLastError()), std::system_category()});
}

namespace {
fs::path seed_file(const fs::path& configuration_path, const std::function<std::u8string()>& contents,
    const FileLookup& lookup, bool configuration = true, const std::function<void()>& before_publish = {}) {
    if (lookup.find(configuration_path, FileLookupMode::exact_path)) {
        return configuration_path;
    }
    const auto user_directory = configuration_path.parent_path();
    std::error_code error;
    fs::create_directories(user_directory, error);
    if (error) {
        storage_error("Cannot create user configuration directory", user_directory, error);
    }
    if (!fs::is_directory(user_directory, error)) {
        if (error) {
            storage_error("Cannot access user configuration directory", user_directory, error);
        }
        throw ConfigError(std::format("User configuration directory '{}' must be a directory",
            +user_directory.u8string()));
    }

    // Another first launch may have finished while the directory was created.
    if (lookup.find(configuration_path, FileLookupMode::exact_path)) {
        return configuration_path;
    }

    const OwnedStagingDirectory staging(create_staging_directory(user_directory));
    const auto staging_path = staging.configuration_path();
    // A new ordinary file is editable even if the source template is read-only.
    // Neither the bundled source nor an existing configuration is modified.
    lookup.write_text(staging_path, contents());
    if (before_publish) { before_publish(); }
    if (configuration) {
        const auto loaded = load_configuration_files(staging_path, lookup);
        (void)layout_configuration(loaded.configuration);
    }

    // Staging beneath the destination keeps publication on the same volume.
    // No replacement is allowed. A concurrent winner becomes the user's
    // configuration without being read.
    if (MoveFileExW(staging_path.c_str(), configuration_path.c_str(), 0)) {
        return configuration_path;
    }
    const std::error_code publish_error(static_cast<int>(GetLastError()), std::system_category());
    if (lookup.find(configuration_path, FileLookupMode::exact_path)) {
        return configuration_path;
    }
    storage_error("Cannot publish user configuration", configuration_path, publish_error);
}

std::u8string starter_resource(const wchar_t* name) {
    return jmd::TextSource::from_resource(nullptr, name).load();
}

DWORD icon_attributes(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            storage_error("Cannot inspect starter icon path", path, {static_cast<int>(error), std::system_category()});
        }
    } else if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        throw ConfigError(std::format("Starter icon path must not be a reparse point: {}", +path.u8string()));
    }
    return attributes;
}

void create_icon_directory(const fs::path& path) {
    std::error_code error;
    fs::create_directories(path, error);
    if (error) storage_error("Cannot create starter icon directory", path, error);
    const DWORD attributes = icon_attributes(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        throw ConfigError(std::format("Starter icon path must be a directory: {}", +path.u8string()));
    }
}

bool matches_bundled_icon(const fs::path& source, const fs::path& destination) try {
    const jmd::OpenedFile bundled{source, jmd::open_read_file(source)};
    const jmd::OpenedFile existing{destination, jmd::open_read_file(destination)};
    if (!bundled || !existing) return false;
    const auto contents = jmd::read_text(bundled);
    return jmd::read_text(existing, contents.size()) == contents;
} catch (const fs::filesystem_error&) {
    return false;
}

void complete_starter_icon_folder(const fs::path& directory) {
    const DWORD attributes = icon_attributes(directory);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        storage_error("Cannot set starter icon folder attributes", directory, {ERROR_PATH_NOT_FOUND, std::system_category()});
    }
    if (!(attributes & FILE_ATTRIBUTE_READONLY) &&
        !SetFileAttributesW(directory.c_str(), attributes | FILE_ATTRIBUTE_READONLY)) {
        storage_error("Cannot set starter icon folder attributes", directory, {static_cast<int>(GetLastError()), std::system_category()});
    }
}

void seed_icon_file(const fs::path& source, const fs::path& destination) {
    const auto directory = destination.parent_path();
    const bool desktop_ini = CompareStringOrdinal(destination.filename().c_str(), -1, L"desktop.ini", -1, TRUE) == CSTR_EQUAL;
    constexpr DWORD ini_attributes = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    auto keep_existing = [&] {
        const DWORD attributes = icon_attributes(destination);
        if (attributes == INVALID_FILE_ATTRIBUTES) return false;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
            throw ConfigError(std::format("Starter icon path must be a regular file: {}", +destination.u8string()));
        }
        // Explorer also marks custom desktop.ini files hidden and system. Only
        // a matching bundled copy qualifies for finishing our folder setup.
        if (desktop_ini && (attributes & ini_attributes) == ini_attributes
            && !(icon_attributes(directory) & FILE_ATTRIBUTE_READONLY) && matches_bundled_icon(source, destination)) {
            complete_starter_icon_folder(directory);
        }
        return true;
    };
    if (keep_existing()) return;

    const OwnedStagingDirectory staging(create_staging_directory(directory));
    const auto path = staging.configuration_path();
    if (!CopyFileW(source.c_str(), path.c_str(), TRUE) ||
        !SetFileAttributesW(path.c_str(), desktop_ini ? ini_attributes : FILE_ATTRIBUTE_NORMAL)) {
        storage_error("Cannot stage starter icon", source, {static_cast<int>(GetLastError()), std::system_category()});
    }
    if (!MoveFileExW(path.c_str(), destination.c_str(), 0)) {
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
        if (keep_existing()) return;
        storage_error("Cannot publish starter icon", destination, error);
    }
    if (desktop_ini) complete_starter_icon_folder(directory);
}

void seed_starter_icons(const fs::path& examples, const fs::path& user_directory) {
    const auto source = examples / L"Icons";
    const DWORD source_attributes = icon_attributes(source);
    if (source_attributes == INVALID_FILE_ATTRIBUTES) return;
    if (!(source_attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        throw ConfigError(std::format("Bundled Icons path must be a directory: {}", +source.u8string()));
    }
    const auto destination = user_directory / L"Icons";
    create_icon_directory(destination);
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
        const auto relative = entry.path().lexically_relative(source);
        const auto target = destination / relative;
        const DWORD attributes = icon_attributes(entry.path());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            throw ConfigError(std::format("Bundled starter icon disappeared: {}", +entry.path().u8string()));
        }
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) create_icon_directory(target);
        else seed_icon_file(entry.path(), target);
    }
}
fs::path create_default_configuration(const FileLookup& files,
    const std::function<bool(const fs::path&)>& offer_creation) {
    const auto directory = files.portable() ? files.executable().parent_path() : files.user_directory();
    if (directory.empty()) { throw ConfigError("No directory is available for the default configuration"); }
    if (!files.portable() && !offer_creation) {
        throw ConfigError("Launcher configuration was not created; choose an existing file with --config or create Launcher.toml in the Launcher settings folder");
    }
    if (!files.portable() && !offer_creation(directory / L"Launcher.toml")) { return {}; }
    return ensure_user_configuration(directory, files.executable().parent_path() / L"Launcher.default.toml", files);
}

} // namespace

fs::path backup_configuration(const fs::path& source) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const auto timestamp = std::format(L"{:04}-{:02}-{:02}_{:02}-{:02}-{:02}.{:03}",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    const auto directory = source.parent_path();
    const auto stem = source.stem().wstring() + L"." + timestamp;
    const auto extension = source.extension().wstring();

    const OwnedStagingDirectory staging(create_staging_directory(directory));
    const auto staged = staging.configuration_path();
    if (!CopyFileW(source.c_str(), staged.c_str(), TRUE)) {
        storage_error("Cannot copy the configuration", source, {static_cast<int>(GetLastError()), std::system_category()});
    }
    if (!SetFileAttributesW(staged.c_str(), FILE_ATTRIBUTE_NORMAL)) {
        storage_error("Cannot prepare the configuration backup", source, {static_cast<int>(GetLastError()), std::system_category()});
    }

    // Rapid clicks, a second instance, or a clock change can reuse a timestamp.
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const auto suffix = attempt == 0 ? std::wstring{} : L"." + std::to_wstring(attempt + 1);
        const auto destination = directory / (stem + suffix + extension);
        if (MoveFileExW(staged.c_str(), destination.c_str(), 0)) { return destination; }
        const DWORD error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS &&
            !(error == ERROR_ACCESS_DENIED && GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES)) {
            storage_error("Cannot save the configuration backup", destination, {static_cast<int>(error), std::system_category()});
        }
    }
    throw ConfigError(std::format("Cannot find a free backup name beside '{}'", +source.u8string()));
}

fs::path ensure_user_configuration(const fs::path& user_directory,
    const fs::path& bundled_default_path, const FileLookup& lookup) {
    if (user_directory.empty()) { throw ConfigError("User configuration directory must not be empty"); }
    const auto destination = user_directory / L"Launcher.toml";
    if (lookup.find(destination, FileLookupMode::exact_path)) { return destination; }
    auto template_path = bundled_default_path;
    if (!lookup.portable() && bundled_default_path.filename() == L"Launcher.default.toml") {
        const auto installed = bundled_default_path.parent_path() / L"Launcher.installed.default.toml";
        if (lookup.find(installed, FileLookupMode::exact_path)) { template_path = installed; }
    }
    const auto files = lookup.executable().empty() ? FileLookup(bundled_default_path.parent_path() / L"Launcher.exe", user_directory) : lookup;
    return seed_file(destination, [&] { return files.read_text(template_path, FileLookupMode::exact_path).text; }, files, true, [&] {
        if (template_path != bundled_default_path) {
            (void)resolve_color_demo_configuration(bundled_default_path.parent_path() / L"examples" / L"demo_many_colors.toml", files);
        }
    });
}

std::filesystem::path resolve_configuration_path(const fs::path& argument, const FileLookup& files,
    const std::function<bool(const fs::path&)>& offer_creation) {
    if (files.explicitly_named() && argument.empty()) { throw ConfigError("An explicitly named configuration must not be empty"); }
    if (!argument.empty()) { return files.require(argument); }
    if (const auto found = files.find(L"Launcher.toml")) { return *found; }
    return create_default_configuration(files, offer_creation);
}

std::optional<FileText> resolve_configuration_source(const fs::path& argument, const FileLookup& files,
    const std::function<bool(const fs::path&)>& offer_creation) {
    if (files.explicitly_named() && argument.empty()) { throw ConfigError("An explicitly named configuration must not be empty"); }
    if (!argument.empty()) { return files.read_text(argument); }
    if (auto source = files.read_optional_text(L"Launcher.toml")) { return source; }
    const auto created = create_default_configuration(files, offer_creation);
    if (created.empty()) { return std::nullopt; }
    return files.read_text(created, FileLookupMode::exact_path);
}

FileText resolve_color_demo_source(const fs::path& bundled_demo_path, const FileLookup& files) {
    if (files.portable()) { return files.read_text(bundled_demo_path, FileLookupMode::exact_path); }
    if (files.user_directory().empty()) { throw ConfigError("No user directory is available for the color demo"); }
    const auto destination = files.user_directory() / L"Demos" / L"demo_many_colors.toml";
    if (auto source = files.read_optional_text(destination, FileLookupMode::exact_path)) {
        seed_starter_icons(bundled_demo_path.parent_path(), files.user_directory());
        return std::move(*source);
    }
    const auto created = resolve_color_demo_configuration(bundled_demo_path, files);
    return files.read_text(created, FileLookupMode::exact_path);
}

std::filesystem::path resolve_color_demo_configuration(const fs::path& bundled_demo_path, const FileLookup& files) {
    if (files.portable()) { return files.require(bundled_demo_path, FileLookupMode::exact_path); }
    if (files.user_directory().empty()) { throw ConfigError("No user directory is available for the color demo"); }
    const auto user = files.user_directory();
    const auto destination = user / L"Demos" / L"demo_many_colors.toml";
    const auto legacy = user / L"Demos" / L"ManyColors" / L"Launcher.toml";
    const bool migrating = !files.find(destination, FileLookupMode::exact_path) && files.find(legacy, FileLookupMode::exact_path).has_value();
    const auto result = seed_file(destination, [&] {
        return migrating ? files.read_text(legacy, FileLookupMode::exact_path).text : starter_resource(L"DEMO_CONFIGURATION");
    }, files, !migrating, [&] {
        if (migrating) {
            const auto runtime = files.runtime_path(legacy);
            if (files.find(runtime, FileLookupMode::exact_path)) {
                (void)seed_file(files.runtime_path(destination), [&] { return files.read_text(runtime, FileLookupMode::exact_path).text; }, files, false);
            }
        }
    });
    seed_starter_icons(bundled_demo_path.parent_path(), user);
    return result;
}

} // namespace launcher
