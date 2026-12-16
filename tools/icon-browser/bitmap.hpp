// Launcher (Icon Browser) - tools/icon-browser/bitmap.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <type_traits>
#endif

#include "catalog.hpp"

namespace launcher::browser {

struct DeleteGdi final {
    void operator()(HGDIOBJ handle) const noexcept { DeleteObject(handle); }
};
using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, DeleteGdi>;

inline Bitmap image_bitmap(Catalog& catalog, const IconRecord& record, int pixels)
{
    // The shared renderer returns premultiplied BGRA at the requested size.
    const auto size = static_cast<UINT>(pixels);
    const auto image = catalog.render(record, size);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = pixels;
    info.bmiHeader.biHeight = -pixels;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    Bitmap bitmap(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!bitmap || FAILED(image->CopyPixels(nullptr, size * 4, size * size * 4, static_cast<BYTE*>(bits)))) { return {}; }
    return bitmap;
}

inline void draw_bitmap(HDC dc, HBITMAP bitmap, int left, int top, int size)
{
    if (!bitmap) { return; }
    const HDC memory = CreateCompatibleDC(dc);
    if (!memory) { return; }
    const auto old = SelectObject(memory, bitmap);
    constexpr BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, left, top, size, size, memory, 0, 0, size, size, blend);
    SelectObject(memory, old);
    DeleteDC(memory);
}

} // namespace launcher::browser
