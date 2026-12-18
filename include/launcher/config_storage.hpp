// Launcher - include/launcher/config_storage.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#endif

#include "launcher/config.hpp"
#include "launcher/config_error.hpp"
#include "launcher/file_lookup.hpp"

namespace launcher {

// One dock startup. Keep the bytes we actually parsed until the window
// and any handoff have succeeded. Destruction alone never publishes them.
class ProfileRecovery final {
public:
    explicit ProfileRecovery(std::filesystem::path user_directory) : directory_(std::move(user_directory)) {}
    ConfigurationFiles load(FileText primary, const FileLookup& files, bool allow_recovery);
    void publish(const FileLookup& files) const;
    [[nodiscard]] const std::optional<ConfigError>& problem() const noexcept { return problem_; }

private:
    std::filesystem::path directory_;
    std::optional<FileText> candidate_;
    std::optional<ConfigError> problem_;
};

// Selects and reads the base configuration once. Empty means creation was declined.
// Explicit files must exist. A missing implicit portable default is seeded
// beside the executable. Installed first use requires the supplied UI choice;
// omitting the callback reports the missing configuration without creating it.
std::optional<FileText> resolve_configuration_source(const std::filesystem::path& argument, const FileLookup& files,
    const std::function<bool(const std::filesystem::path&)>& offer_creation = {});
// Selects a filename for consumers such as Launcher Drop's external editor.
// Shares the creation policy, but releases the probe before returning the path.
std::filesystem::path resolve_configuration_path(const std::filesystem::path& argument, const FileLookup& files,
    const std::function<bool(const std::filesystem::path&)>& offer_creation = {});
// Copies the selected configuration beside the original under a local timestamp.
// The complete backup is published without replacing any existing file.
std::filesystem::path backup_configuration(const std::filesystem::path& source);
FileText resolve_color_demo_source(const std::filesystem::path& bundled_demo_path, const FileLookup& files);

// Returns user_directory/Launcher.toml. Existing files are never overwritten or
// validated here; their normal load errors must reach the caller unchanged.
// A newly seeded bundled default is validated before atomic publication.
// Throws ConfigError for storage or bundled-default validation failures.
std::filesystem::path ensure_user_configuration(
    const std::filesystem::path& user_directory,
    const std::filesystem::path& bundled_default_path, const FileLookup& files = FileLookup({}, {}));

// Portable demos use the exact bundled file. Installed demos seed a separate
// Demos/demo_many_colors.toml in the user's directory, preserving existing
// edits and sibling runtime settings. The caller identifies the bundled source.
std::filesystem::path resolve_color_demo_configuration(const std::filesystem::path& bundled_demo_path, const FileLookup& files);

} // namespace launcher
