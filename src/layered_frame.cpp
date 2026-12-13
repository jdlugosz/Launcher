// Launcher - src/layered_frame.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "layered_frame.hpp"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace launcher::app {

LayeredFrame::~LayeredFrame()
{
    reset();
}

HRESULT LayeredFrame::present(HWND window, IWICBitmap* image, const WICRect* crop)
{
    UINT width = 0;
    UINT height = 0;
    HRESULT result = image->GetSize(&width, &height);
    if (FAILED(result)) { return result; }
    if (crop) {
        width = static_cast<UINT>(crop->Width);
        height = static_cast<UINT>(crop->Height);
    }
    if (width > LONG_MAX || height > LONG_MAX ||
            static_cast<std::uint64_t>(width) * height * 4 > UINT_MAX) { return E_OUTOFMEMORY; }
    if (!dc_ || width != width_ || height != height_) {
        reset();
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) { return HRESULT_FROM_WIN32(GetLastError()); }
        BITMAPINFO information{};
        information.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        information.bmiHeader.biWidth = static_cast<LONG>(width);
        information.bmiHeader.biHeight = -static_cast<LONG>(height);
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
    }
    result = image->CopyPixels(crop, width_ * 4, width_ * height_ * 4, bits_);
    if (FAILED(result)) { return result; }

    // Use the actual nonzero alpha silhouette for the native region as well
    // as Windows' layered hit testing. A shadow keeps its partial opacity;
    // a transparent gap cannot become an opaque rectangle or catch clicks.
    struct Region final {
        HRGN value = CreateRectRgn(0, 0, 0, 0);
        ~Region() { if (value) { DeleteObject(value); } }
    } region, band, current;
    if (!region.value || !band.value || !current.value) { return E_OUTOFMEMORY; }
    using Run = std::pair<LONG, LONG>;
    std::vector<Run> previous;
    std::vector<Run> runs;
    LONG first_row = 0;
    for (LONG y = 0; y <= static_cast<LONG>(height_); ++y) {
        runs.clear();
        if (y < static_cast<LONG>(height_)) {
            for (LONG x = 0; x < static_cast<LONG>(width_);) {
                const auto alpha = [&](LONG column) {
                    return bits_[(static_cast<std::size_t>(y) * width_ + column) * 4 + 3];
                };
                while (x < static_cast<LONG>(width_) && alpha(x) == 0) { ++x; }
                const LONG first = x;
                while (x < static_cast<LONG>(width_) && alpha(x) != 0) { ++x; }
                if (first != x) { runs.emplace_back(first, x); }
            }
        }
        if (runs == previous) { continue; }
        for (const auto& [left, right] : previous) {
            if (!SetRectRgn(band.value, left, first_row, right, y) ||
                    CombineRgn(region.value, region.value, band.value, RGN_OR) == ERROR) { return E_FAIL; }
        }
        previous.swap(runs);
        first_row = y;
    }
    if (GetWindowRgn(window, current.value) == ERROR || !EqualRgn(current.value, region.value)) {
        if (!SetWindowRgn(window, region.value, FALSE)) { return HRESULT_FROM_WIN32(GetLastError()); }
        region.value = nullptr; // Windows owns the applied region.
    }
    POINT origin{};
    SIZE size{static_cast<LONG>(width_), static_cast<LONG>(height_)};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window, nullptr, nullptr, &size, dc_, &origin, 0, &blend, ULW_ALPHA)
        ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

void LayeredFrame::reset() noexcept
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
