// Launcher - include/launcher/popup_menu.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

#ifdef __INTELLISENSE__
#include <memory>
#include <string_view>
#endif

namespace launcher {

struct PopupMenuDrawingOptions final {
    std::wstring_view heading_cue;
    std::wstring_view heading_alternate_measure;
    UINT checkbox_first = 0;
    UINT checkbox_end = 0;
};

// Keep this scope inside the borrowed menu's lifetime and on its owner's thread.
// Shell extensions retain their native drawing and message handling.
class PopupMenuDrawing final {
public:
    PopupMenuDrawing(HWND owner, HMENU menu, UINT dpi, ULONG_PTR heading_tag, HMENU native_submenu = nullptr,
        PopupMenuDrawingOptions options = {});
    ~PopupMenuDrawing();

    PopupMenuDrawing(const PopupMenuDrawing&) = delete;
    PopupMenuDrawing& operator=(const PopupMenuDrawing&) = delete;

    bool show_heading_cue(bool visible) noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace launcher
