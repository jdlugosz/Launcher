// Launcher (Drop) - tools/drop-target/status-edit.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>

#ifdef __INTELLISENSE__
#include <algorithm>
#include <cwctype>
#endif

namespace launcher::drop {

inline constexpr int status_lines = 3;
inline constexpr DWORD status_edit_style = WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY;

inline int CALLBACK status_word_break(wchar_t* text, int position, int length, int action) {
    const auto whitespace = [](wchar_t ch) { return std::iswspace(ch) != 0; };
    if (action == WB_ISDELIMITER) {
        return position >= 0 && position < length && whitespace(text[position]);
    }

    // A backslash stays with its directory name. A run of whitespace
    // (including CR/LF) separates words as a unit.
    const auto word_start = [&](int index) {
        return index == 0 || index == length || text[index - 1] == L'\\' ||
            (whitespace(text[index - 1]) && !whitespace(text[index]));
    };
    position = std::clamp(position, 0, length);
    switch (action) {
    case WB_LEFT:
        while (position > 0 && !word_start(--position)) {}
        break;
    case WB_RIGHT:
        while (position < length && !word_start(++position)) {}
        break;
    }
    return position;
}

inline void configure_status_edit(HWND edit) {
    SendMessageW(edit, EM_SETWORDBREAKPROC, 0, reinterpret_cast<LPARAM>(status_word_break));
}

inline void fit_status_scrollbar(HWND edit) {
    // Measure against the full width, since a scrollbar can add a wrapped line.
    ShowScrollBar(edit, SB_VERT, FALSE);
    if (SendMessageW(edit, EM_GETLINECOUNT, 0, 0) > status_lines) {
        ShowScrollBar(edit, SB_VERT, TRUE);
    }
}

} // namespace launcher::drop
