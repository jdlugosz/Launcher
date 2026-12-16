// Launcher - src/file_access_open.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <filesystem>
#endif

#include "launcher/jmd_files.hpp"

namespace launcher::file_access {

jmd::OpenedFile open_candidate(std::filesystem::path path);

} // namespace launcher::file_access
