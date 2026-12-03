// Launcher - src/file_access_open.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "jmd_files.hpp"

#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>

namespace launcher::file_access {

// Configuration lookup retains its selected file handle through the read.
jmd::OpenedFile open_candidate(std::filesystem::path path);
std::string read_open_file(const jmd::OpenedFile& file, std::size_t maximum_bytes = std::numeric_limits<std::size_t>::max());

} // namespace launcher::file_access
