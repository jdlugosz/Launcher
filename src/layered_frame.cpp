// Launcher - src/layered_frame.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "layered_frame.hpp"

#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace launcher::app {

namespace {

struct Region final {
    HRGN value = CreateRectRgn(0, 0, 0, 0);
    ~Region() { if (value) { DeleteObject(value); } }
};

} // namespace

LayeredBitmap::~LayeredBitmap()
{
    reset();
}

HRESULT LayeredFrame::present(HWND window, IWICBitmap* image, const WICRect* crop)
{
    int width;
    int height;
    if (crop) {
        width = crop->Width;
        height = crop->Height;
        // Even when collapsed, the dock keeps its tabs in the viewport.
        assert(width > 0 && height > 0);
        [[assume(width > 0 && height > 0)]];
    } else {
        UINT image_width = 0;
        UINT image_height = 0;
        const HRESULT result = image->GetSize(&image_width, &image_height);
        if (FAILED(result)) { return result; }
        if (image_width > INT_MAX || image_height > INT_MAX) { return E_OUTOFMEMORY; }
        width = static_cast<int>(image_width);
        height = static_cast<int>(image_height);
    }
    HRESULT result = resize(width, height);
    if (FAILED(result)) { return result; }
    const UINT stride = 4u * width;
    result = image->CopyPixels(crop, stride, stride * height, bits_);
    if (FAILED(result)) { return result; }

    Region region, current;
    if (!region.value || !current.value) { return E_OUTOFMEMORY; }
    result = build_alpha_region(region.value);
    if (FAILED(result)) { return result; }
    if (GetWindowRgn(window, current.value) == ERROR || !EqualRgn(current.value, region.value)) {
        if (!SetWindowRgn(window, region.value, FALSE)) { return HRESULT_FROM_WIN32(GetLastError()); }
        region.value = nullptr; // Windows owns the applied region.
    }
    POINT origin{};
    SIZE size{width_, height_};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window, nullptr, nullptr, &size, dc_, &origin, 0, &blend, ULW_ALPHA)
        ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

// Fill an empty region with all pixels whose alpha is nonzero. This includes
// translucent shadows and lets clicks pass through fully transparent gaps.
HRESULT LayeredFrame::build_alpha_region(HRGN region) const
{
    assert(width_ >= 0 && height_ >= 0);
    [[assume(width_ >= 0 && height_ >= 0)]];

    Region band;
    if (!band.value) { return E_OUTOFMEMORY; }
    struct Pixel { BYTE blue, green, red, alpha; };
    static_assert(sizeof(Pixel) == 4);
    const Pixel* p = std::start_lifetime_as_array<Pixel>(bits_, width_ * height_);

    using Run = std::pair<int, int>;
    std::vector<Run> previous;
    std::vector<Run> runs;
    int first_row = 0;
    for (int y = 0; y <= height_; ++y) {
        runs.clear();
        const auto column = [row_begin = p](const Pixel* pixel) {
            return static_cast<int>(pixel - row_begin);
        };
        // An extra empty row flushes the last band of matching runs.
        const auto row_end = y == height_ ? p : p + width_;
        while (p != row_end) {
            p = std::ranges::find_if(p, row_end, &Pixel::alpha);
            if (p == row_end)  break;
            const auto first = p;
            p = std::ranges::find_if_not(first, row_end, &Pixel::alpha);
            runs.emplace_back(column(first), column(p));
        }
        if (runs == previous) { continue; }
        for (const auto& [left, right] : previous) {
            if (!SetRectRgn(band.value, left, first_row, right, y) ||
                    CombineRgn(region, region, band.value, RGN_OR) == ERROR) { return E_FAIL; }
        }
        previous.swap(runs);
        first_row = y;
    }
    return S_OK;
}

HRESULT LayeredBitmap::resize(int width, int height)
{
    if (dc_ && width == width_ && height == height_) { return S_OK; }
    if (static_cast<std::uint64_t>(width) * height > UINT_MAX / 4u) { return E_OUTOFMEMORY; }
    reset();
    dc_ = CreateCompatibleDC(nullptr);
    if (!dc_) { return E_OUTOFMEMORY; }
    BITMAPINFO information{};
    information.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    information.bmiHeader.biWidth = width;
    information.bmiHeader.biHeight = -height;
    information.bmiHeader.biPlanes = 1;
    information.bmiHeader.biBitCount = 32;
    information.bmiHeader.biCompression = BI_RGB;
    void* storage = nullptr;
    bitmap_ = CreateDIBSection(dc_, &information, DIB_RGB_COLORS, &storage, nullptr, 0);
    if (!bitmap_) { reset(); return E_OUTOFMEMORY; }
    original_ = SelectObject(dc_, bitmap_);
    if (!original_ || original_ == HGDI_ERROR) { reset(); return E_FAIL; }
    bits_ = static_cast<BYTE*>(storage);
    width_ = width;
    height_ = height;
    return S_OK;
}

void LayeredBitmap::reset() noexcept
{
    if (dc_ && original_ && original_ != HGDI_ERROR) { SelectObject(dc_, original_); }
    if (bitmap_) { DeleteObject(bitmap_); }
    if (dc_) { DeleteDC(dc_); }
    dc_ = nullptr;
    bitmap_ = nullptr;
    original_ = nullptr;
    bits_ = nullptr;
    width_ = height_ = 0;
}

} // namespace launcher::app
