// Launcher - include/win32/ordinal.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>

#ifdef __INTELLISENSE__
#include <string_view>
#include <utility>
#endif

namespace win32 {

// Keep the explicit view length. A negative count would make Windows scan for a terminator.
inline bool equal_insensitive(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size() || !std::in_range<int>(left.size()))  return false;
    if (left.empty())  return true;
    const auto length = static_cast<int>(left.size());
    return CompareStringOrdinal(left.data(), length, right.data(), length, TRUE) == CSTR_EQUAL;
}

inline bool starts_with_insensitive(std::wstring_view value, std::wstring_view prefix) noexcept {
    return equal_insensitive(value.substr(0, prefix.size()), prefix);
}

} // namespace win32
