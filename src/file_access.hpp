// Launcher - src/file_access.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace launcher::file_access {

// Native file operations shared by the configuration search and icon loaders.
// Every operation takes a single path. The caller owns any search policy.
std::string path_text(const std::filesystem::path& path);
[[noreturn]] void file_error(std::string_view action, const std::filesystem::path& path, DWORD code);
[[noreturn]] void config_file_error(const std::filesystem::filesystem_error& error, const std::filesystem::path& requested);
void validate_name(const std::filesystem::path& name);
std::filesystem::path full_path(const std::filesystem::path& path);
std::string missing_message(const std::filesystem::path& path);
std::filesystem::path require_exact_file(const std::filesystem::path& name);
std::string read_exact_file(const std::filesystem::path& name, std::size_t maximum_bytes);

} // namespace launcher::file_access
