// Launcher (icons) - include/launcher/pe_resources.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

// Part of module launcher.icons. See src/launcher.icons.ixx for prerequisites.

#pragma once

#include "launcher/windows_pch.hpp"

#ifdef __INTELLISENSE__
#include <vector>

#include "launcher/icon_source.hpp"
#endif

namespace launcher::inline icons {

// Configuration paths have already completed substitutions. Resolve only their
// filesystem location, also used for decoding and extraction probes.
void resolve_icon_path(std::filesystem::path& path, const std::filesystem::path& directory = {});

// Reads data without executing the module. The output owns its bytes after the
// module is released; no decoder or cache borrows mapped resource storage.
// Explicit languages must exist, including language-neutral 0.
// The file is opened at its exact path; missing/unreadable files
// throw ConfigError, and native resource/decoder failures throw system_error.
std::vector<BYTE> read_pe_resource(const PeResourceIcon& source);

} // namespace launcher::icons
