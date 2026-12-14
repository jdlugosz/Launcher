// Launcher - src/layered_frame.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

namespace launcher::app {

// Reusable top-down 32-bit DIB for UpdateLayeredWindow.
class LayeredBitmap {
protected:
    LayeredBitmap() = default;
    LayeredBitmap(const LayeredBitmap&) = delete;
    LayeredBitmap& operator=(const LayeredBitmap&) = delete;
    ~LayeredBitmap();
    HRESULT resize(int width, int height);
    void reset() noexcept;

    HDC dc_{};
    BYTE* bits_{};
    // Both dimensions are zero after reset and positive while a bitmap is cached.
    int width_ = 0;
    int height_ = 0;

private:
    HBITMAP bitmap_{};
    HGDIOBJ original_{};
};

// Transfer the dock's WIC drawing and keep its native region in sync.
class LayeredFrame final : private LayeredBitmap {
public:
    HRESULT present(HWND window, IWICBitmap* image, const WICRect* crop = nullptr);

private:
    HRESULT build_alpha_region(HRGN region) const;
};

} // namespace launcher::app
