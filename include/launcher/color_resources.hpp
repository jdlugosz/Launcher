// Launcher - include/launcher/color_resources.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/jmd_files.hpp"

#include <string_view>

namespace launcher {

// The resource uses its visible TOML filename as its name.
jmd::TextSource color_resource_source(std::u8string_view filename);

} // namespace launcher
