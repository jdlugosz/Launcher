// Launcher (icons) - src/pe_resources.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

module;

#include "launcher/windows_pch.hpp"
#include "launcher/resource_module.hpp"
#include "file_access.hpp"

#include <system_error>

module launcher.icons;

#ifdef __INTELLISENSE__
#include "launcher/pe_resources.hpp"
#endif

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
