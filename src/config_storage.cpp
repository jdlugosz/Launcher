// Launcher - src/config_storage.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/config_storage.hpp"
#include "launcher/config.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/resource_module.hpp"

#include <atomic>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace launcher {
namespace {

namespace fs = std::filesystem;

std::string path_text(const fs::path& path) {
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

[[noreturn]] void storage_error(std::string_view action,
                                const fs::path& path,
                                const std::error_code& error) {
    throw ConfigError(std::format("{} '{}': {} ({})", action, path_text(path), error.message(), error.value()));
}

fs::path create_staging_directory(const fs::path& user_directory) {
    static std::atomic<std::uint64_t> sequence = 0;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const auto name = ".launcher-seed-" + std::to_string(GetCurrentProcessId()) + "-" +
                          std::to_string(GetTickCount64()) + "-" +
                          std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
        const auto path = user_directory / name;
        std::error_code error;
        if (fs::create_directory(path, error)) {
            return path;
        }
        if (error && error != std::errc::file_exists) {
            storage_error("Cannot create configuration staging directory", path, error);
        }
    }
    throw ConfigError("Cannot allocate a unique configuration staging directory in '" +
                      path_text(user_directory) + "'");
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
        fs::remove(directory_ / "Launcher.toml", ignored);
        fs::remove(directory_, ignored);
    }

    fs::path configuration_path() const { return directory_ / "Launcher.toml"; }

private:
    fs::path directory_;
};

} // namespace

namespace {
fs::path seed_file(const fs::path& configuration_path, const std::function<std::string()>& contents,
    const FileLookup& lookup, bool configuration = true, const std::function<void()>& before_publish = {}) {
    if (lookup.find(configuration_path, FileFallback::exact_file)) {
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
        throw ConfigError("User configuration directory '" + path_text(user_directory) +
                          "' must be a directory");
    }

    // Another first launch may have finished while the directory was created.
    if (lookup.find(configuration_path, FileFallback::exact_file)) {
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
    if (lookup.find(configuration_path, FileFallback::exact_file)) {
        return configuration_path;
    }
    storage_error("Cannot publish user configuration", configuration_path, publish_error);
}

std::string starter_resource(const char* name) {
    ResourceModule module(nullptr);
    return std::string(module.FetchText(std::uint16_t{10}, std::string(name)));
}

DWORD icon_attributes(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            storage_error("Cannot inspect starter icon path", path, {static_cast<int>(error), std::system_category()});
        }
    } else if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        throw ConfigError("Starter icon path must not be a reparse point: " + path_text(path));
    }
    return attributes;
}

void create_icon_directory(const fs::path& path) {
    std::error_code error;
    fs::create_directories(path, error);
    if (error) storage_error("Cannot create starter icon directory", path, error);
    const DWORD attributes = icon_attributes(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        throw ConfigError("Starter icon path must be a directory: " + path_text(path));
    }
}

void seed_icon_file(const fs::path& source, const fs::path& destination) {
    auto missing = [&] {
        const DWORD attributes = icon_attributes(destination);
        if (attributes == INVALID_FILE_ATTRIBUTES) return true;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
            throw ConfigError("Starter icon path must be a regular file: " + path_text(destination));
        }
        return false;
    };
    if (!missing()) return;

    const auto directory = destination.parent_path();
    const OwnedStagingDirectory staging(create_staging_directory(directory));
    const auto path = staging.configuration_path();
    const bool desktop_ini = CompareStringOrdinal(destination.filename().c_str(), -1, L"desktop.ini", -1, TRUE) == CSTR_EQUAL;
    if (!CopyFileW(source.c_str(), path.c_str(), TRUE) ||
        !SetFileAttributesW(path.c_str(), desktop_ini ? FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM : FILE_ATTRIBUTE_NORMAL)) {
        storage_error("Cannot stage starter icon", source, {static_cast<int>(GetLastError()), std::system_category()});
    }
    if (!MoveFileExW(path.c_str(), destination.c_str(), 0)) {
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
        if (!missing()) return;
        storage_error("Cannot publish starter icon", destination, error);
    }
    if (desktop_ini && !SetFileAttributesW(directory.c_str(), icon_attributes(directory) | FILE_ATTRIBUTE_READONLY)) {
        storage_error("Cannot set starter icon folder attributes", directory, {static_cast<int>(GetLastError()), std::system_category()});
    }
}

void seed_starter_icons(const fs::path& examples, const fs::path& user_directory) {
    const auto source = examples / L"Icons";
    const DWORD source_attributes = icon_attributes(source);
    if (source_attributes == INVALID_FILE_ATTRIBUTES) return;
    if (!(source_attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        throw ConfigError("Bundled Icons path must be a directory: " + path_text(source));
    }
    const auto destination = user_directory / L"Icons";
    create_icon_directory(destination);
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
        const auto relative = entry.path().lexically_relative(source);
        const auto target = destination / relative;
        const DWORD attributes = icon_attributes(entry.path());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            throw ConfigError("Bundled starter icon disappeared: " + path_text(entry.path()));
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
    throw ConfigError("Cannot find a free backup name beside '" + path_text(source) + "'");
}

fs::path ensure_user_configuration(const fs::path& user_directory,
    const fs::path& bundled_default_path, const FileLookup& lookup) {
    if (user_directory.empty()) { throw ConfigError("User configuration directory must not be empty"); }
    const auto destination = user_directory / L"Launcher.toml";
    if (lookup.find(destination, FileFallback::exact_file)) { return destination; }
    auto template_path = bundled_default_path;
    if (!lookup.portable() && bundled_default_path.filename() == L"Launcher.default.toml") {
        const auto installed = bundled_default_path.parent_path() / L"Launcher.installed.default.toml";
        if (lookup.find(installed, FileFallback::exact_file)) { template_path = installed; }
    }
    const auto files = lookup.executable().empty() ? FileLookup(bundled_default_path.parent_path() / L"Launcher.exe", user_directory) : lookup;
    return seed_file(destination, [&] { return files.read_text(template_path, FileFallback::exact_file).text; }, files, true, [&] {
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
    return files.read_text(created, FileFallback::exact_file);
}

FileText resolve_color_demo_source(const fs::path& bundled_demo_path, const FileLookup& files) {
    if (files.portable()) { return files.read_text(bundled_demo_path, FileFallback::exact_file); }
    if (files.user_directory().empty()) { throw ConfigError("No user directory is available for the color demo"); }
    const auto destination = files.user_directory() / L"Demos" / L"demo_many_colors.toml";
    if (auto source = files.read_optional_text(destination, FileFallback::exact_file)) {
        seed_starter_icons(bundled_demo_path.parent_path(), files.user_directory());
        return std::move(*source);
    }
    const auto created = resolve_color_demo_configuration(bundled_demo_path, files);
    return files.read_text(created, FileFallback::exact_file);
}

std::filesystem::path resolve_color_demo_configuration(const fs::path& bundled_demo_path, const FileLookup& files) {
    if (files.portable()) { return files.require(bundled_demo_path, FileFallback::exact_file); }
    if (files.user_directory().empty()) { throw ConfigError("No user directory is available for the color demo"); }
    const auto user = files.user_directory();
    const auto destination = user / L"Demos" / L"demo_many_colors.toml";
    const auto legacy = user / L"Demos" / L"ManyColors" / L"Launcher.toml";
    const bool migrating = !files.find(destination, FileFallback::exact_file) && files.find(legacy, FileFallback::exact_file).has_value();
    const auto result = seed_file(destination, [&] {
        return migrating ? files.read_text(legacy, FileFallback::exact_file).text : starter_resource("DEMO_CONFIGURATION");
    }, files, !migrating, [&] {
        if (migrating) {
            const auto runtime = files.runtime_path(legacy);
            if (files.find(runtime, FileFallback::exact_file)) {
                (void)seed_file(files.runtime_path(destination), [&] { return files.read_text(runtime, FileFallback::exact_file).text; }, files, false);
            }
        }
    });
    seed_starter_icons(bundled_demo_path.parent_path(), user);
    return result;
}

} // namespace launcher
