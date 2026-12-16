// Launcher - include/launcher/environment_text.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <string>
#include <string_view>
#endif

namespace launcher {

std::u8string expand_environment_text(std::u8string_view text);

} // namespace launcher
