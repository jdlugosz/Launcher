// Launcher - src/ambient_shadow.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "layered_frame.hpp"

namespace launcher::app {

// A mouse-transparent popup immediately behind the dock. A child would
// lose hits with its parent. Ownership interferes with modal Z-order changes.
class AmbientShadow final : private LayeredBitmap {
public:
    ~AmbientShadow();
    void follow(HWND dock) const noexcept;
    HWND window() const noexcept { return window_; }
    void hide() noexcept;
    void invalidate() noexcept { valid_ = false; }
    static int padding(UINT dpi) noexcept;
    HRESULT prepare(IWICBitmap* frame, UINT dpi, double strength);
    HRESULT present(HWND dock, const RECT& work, const WICRect* crop, double expansion);
    HRESULT composite(IWICBitmap* image, const WICRect* crop, double expansion) const;

    // Coordinates relative to the uncut foreground bitmap.
    BYTE alpha_at(int x, int y) const noexcept;
    unsigned builds() const noexcept { return builds_; }

private:
    HWND window_{};
    int padding_ = 0;
    bool valid_ = false;
    unsigned builds_ = 0;
    RECT displayed_{};
    POINT source_{};
    BYTE opacity_ = 0;
};

} // namespace launcher::app
