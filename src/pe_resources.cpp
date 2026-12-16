// Launcher (icons) - src/pe_resources.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef __INTELLISENSE__
module;
#endif

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
module launcher.icons;
import std;
#else
#include <system_error>

#include "launcher/pe_resources.hpp"
#endif

// These declarations are shared with ordinary translation units.
extern "C++" {
#include "launcher/resource_module.hpp"
#include "file_access.hpp"
}

namespace launcher::inline icons {

void resolve_icon_path(std::filesystem::path& path, const std::filesystem::path& directory)
{
    if (path.is_relative() && !directory.empty()) { path = directory / path; }
    path = path.lexically_normal();
}

std::vector<BYTE> read_pe_resource(const PeResourceIcon& source)
{
    ResourceModule module(file_access::require_exact_file(source.path));
    const auto bytes = module.FetchBin(source.type, source.name, source.language);
    if (bytes.size() > 32 * 1024 * 1024) { throw std::system_error(ERROR_FILE_TOO_LARGE, std::system_category(), "PE icon resource"); }
    return {bytes.begin(), bytes.end()};
}

} // namespace launcher::icons
