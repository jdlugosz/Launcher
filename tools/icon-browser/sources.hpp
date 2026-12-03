// Launcher (Icon Browser) - tools/icon-browser/sources.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "catalog.hpp"

#include <optional>
#include <span>

namespace launcher::browser {

std::optional<Source> source_from_item(IShellItem* item);
std::optional<Source> source_from_address(const std::wstring& address);
bool same_source_location(const Source& a, const Source& b);
std::optional<Source> edit_source(HWND parent, std::span<const Source> sources, std::size_t selected);

} // namespace launcher::browser
