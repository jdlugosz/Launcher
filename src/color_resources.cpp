// Launcher - src/color_resources.cpp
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

#include "launcher/color_resources.hpp"
#include "launcher/config_error.hpp"
#include "launcher_resource.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace launcher {
jmd::TextSource color_resource_source(std::string_view filename) {
    if (filename.empty() || !std::ranges::all_of(filename, [](unsigned char character) { return character >= 32 && character < 127; })) {
        throw ConfigError("Colors resource filename must be nonempty and contain only printable ASCII characters");
    }
    const std::wstring name(filename.begin(), filename.end());
    return jmd::TextSource::from_resource(nullptr, name.c_str(), L"" LAUNCHER_TOML_RESOURCE);
}

} // namespace launcher
