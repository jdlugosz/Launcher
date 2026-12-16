// Launcher - include/launcher/resource_identifier.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstdint>
#include <string>
#include <variant>
#endif

namespace launcher {

// Numeric resource identifiers and literal UTF-8 names retain their identity.
using ResourceIdentifier = std::variant<std::uint16_t, std::u8string>;

} // namespace launcher
