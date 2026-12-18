// Launcher - src/file_access.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#endif

namespace launcher::file_access {

// Native file operations shared by the configuration search and icon loaders.
// Every operation takes a single path. The caller owns any search policy.
void validate_name(const std::filesystem::path& name);
std::filesystem::path full_path(const std::filesystem::path& path);
// A stable SHA-256 name for a path whose normalization is chosen by the caller.
std::wstring path_key(std::wstring path);
std::string missing_message(const std::filesystem::path& path);
std::filesystem::path require_exact_file(const std::filesystem::path& name);
// Only absence returns nullopt. The size limit applies to the bytes as stored.
std::optional<std::u8string> try_read_file(const std::filesystem::path& path,
    std::size_t maximum_bytes = std::numeric_limits<std::size_t>::max());
std::u8string read_exact_file(const std::filesystem::path& name, std::size_t maximum_bytes);

} // namespace launcher::file_access
