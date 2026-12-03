// Launcher (icons) - src/launcher.icons.ixx
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

module;

#include "launcher/windows_pch.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

export module launcher.icons;

export import launcher.icon_source;

// These renderer declarations belong to the module. The headers also give
// IntelliSense a textual view of the same API.
export {
#include "launcher/icons.hpp"
}
