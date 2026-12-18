// Launcher - include/win32/command_argument.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#endif

namespace win32 {

// Quote one argument for the Windows CommandLineToArgvW parsing rules.
inline std::wstring quote_command_argument(std::wstring_view argument) {
    if (argument.find(L'\0') != argument.npos) { throw std::invalid_argument("A command-line argument cannot contain NUL."); }
    std::wstring quoted = L"\"";
    quoted.reserve(argument.size() + 2);
    std::size_t slashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') { ++slashes; continue; }
        quoted.append(character == L'\"' ? slashes * 2 + 1 : slashes, L'\\');
        quoted.push_back(character);
        slashes = 0;
    }
    quoted.append(slashes * 2, L'\\');
    quoted.push_back(L'\"');
    return quoted;
}

} // namespace win32
