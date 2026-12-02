#pragma once

#include "jmd_files.hpp"

#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

namespace launcher::file_access {

// Native file operations shared by the configuration search and icon loaders.
// Every operation takes a single path. The caller owns any search policy.
std::string path_text(const std::filesystem::path& path);
[[noreturn]] void file_error(std::string_view action, const std::filesystem::path& path, DWORD code);
void validate_name(const std::filesystem::path& name);
std::filesystem::path full_path(const std::filesystem::path& path);
jmd::OpenedFile open_candidate(std::filesystem::path path);
std::string read_open_file(const jmd::OpenedFile& file, std::size_t maximum_bytes = std::numeric_limits<std::size_t>::max());
std::string missing_message(const std::filesystem::path& path);
std::filesystem::path require_exact_file(const std::filesystem::path& name);
std::string read_exact_file(const std::filesystem::path& name, std::size_t maximum_bytes);

} // namespace launcher::file_access
