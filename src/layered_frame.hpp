// Launcher - src/layered_frame.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

namespace launcher::app {

// The live prism uses the same premultiplied WIC drawing as PNG export. Keep
// its transfer bitmap between paints, including the soft exterior shadows.
class LayeredFrame final {
public:
    LayeredFrame() = default;
    LayeredFrame(const LayeredFrame&) = delete;
    LayeredFrame& operator=(const LayeredFrame&) = delete;

    ~LayeredFrame();

    HRESULT present(HWND window, IWICBitmap* image, const WICRect* crop = nullptr);

private:
    void reset() noexcept;

    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ original_{};
    BYTE* bits_{};
    UINT width_ = 0;
    UINT height_ = 0;
};

} // namespace launcher::app
