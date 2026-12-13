// Launcher - src/application_text.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/jmd_files.hpp"
#include <string>
#include <string_view>
#include <system_error>

namespace launcher::app {

inline std::wstring utf16(std::string_view text)
{
    return jmd::cvt_UTF16{}(text);
}

inline std::wstring utf16(std::u8string_view text)
{
    return jmd::cvt_UTF16{}(text);
}

inline std::u8string utf8(std::wstring_view text)
{
    try { return jmd::cvt_UTF8{}(text); }
    catch (const std::system_error&) { return u8"[invalid Unicode]"; }
}

} // namespace launcher::app
