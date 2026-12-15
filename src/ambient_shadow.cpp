// Launcher - src/ambient_shadow.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "ambient_shadow.hpp"
#include "launcher/jmd_numeric.hpp"
#include "shadow_masks.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace launcher::app {
namespace {

BYTE opacity(double expansion) noexcept
{
    return static_cast<BYTE>(std::lround(255 * expansion));
}

} // namespace

void AmbientShadow::follow(HWND dock) const noexcept
{
    if (opacity_) {
        SetWindowPos(window_, dock, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

AmbientShadow::~AmbientShadow()
{
    if (window_) { DestroyWindow(window_); }
}

void AmbientShadow::hide() noexcept
{
    if (opacity_) { ShowWindow(window_, SW_HIDE); }
    opacity_ = 0;
}

int AmbientShadow::padding(UINT dpi) noexcept
{
    // Three standard deviations of the 18 DIP falloff, plus a clear pixel.
    return MulDiv(54, dpi, 96) + 1;
}

HRESULT AmbientShadow::prepare(IWICBitmap* frame, UINT dpi, double strength)
{
    if (valid_) { return S_OK; }
    UINT width = 0, height = 0;
    HRESULT result = frame->GetSize(&width, &height);
    if (FAILED(result)) { return result; }
    padding_ = padding(dpi);
    int padded_width, padded_height;
    const int border = 2 * padding_;
    if (jmd::ckd_add(&padded_width, width, border) || jmd::ckd_add(&padded_height, height, border)) {
        return E_OUTOFMEMORY;
    }
    result = resize(padded_width, padded_height);
    if (FAILED(result)) { return result; }

    // Use the DIB as scratch space while extracting the opaque silhouette.
    // Exclude the short directional shadows already painted on the dock.
    result = frame->CopyPixels(nullptr, width * 4, width * height * 4, bits_);
    if (FAILED(result)) { return result; }
    std::vector<BYTE> mask(width_ * height_);
    auto alpha = bits_ + 3;
    for (UINT y = 0; y < height; ++y) {
        auto row = mask.data() + (padding_ + y) * width_ + padding_;
        for (UINT x = 0; x < width; ++x, alpha += 4) { row[x] = *alpha >= 240 ? 255 : 0; }
    }
    shade_ambient(mask, width_, padding_ - 1, strength);
    std::fill_n(bits_, mask.size() * 4, BYTE{});
    for (auto i = 0uz; i < mask.size(); ++i)  bits_[4 * i + 3] = mask[i];
    ++builds_;
    valid_ = true;
    displayed_ = {};
    return S_OK;
}

HRESULT AmbientShadow::present(HWND dock, const RECT& work, const WICRect* crop, double expansion)
{
    const BYTE intensity = opacity(expansion);
    if (!intensity || !IsWindowVisible(dock) || IsIconic(dock)) { hide(); return S_OK; }
    if (!window_) {
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
            L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window_) { return HRESULT_FROM_WIN32(GetLastError()); }
    }
    RECT bounds{};
    if (!GetWindowRect(dock, &bounds)) { return HRESULT_FROM_WIN32(GetLastError()); }
    bounds.left -= padding_ + (crop ? crop->X : 0);
    bounds.top -= padding_ + (crop ? crop->Y : 0);
    bounds.right = bounds.left + width_;
    bounds.bottom = bounds.top + height_;
    RECT clipped{};
    if (!IntersectRect(&clipped, &bounds, &work)) { hide(); return S_OK; }
    POINT origin{clipped.left - bounds.left, clipped.top - bounds.top};
    if (opacity_ == intensity && EqualRect(&clipped, &displayed_) &&
            origin.x == source_.x && origin.y == source_.y) { return S_OK; }
    POINT position{clipped.left, clipped.top};
    SIZE size{clipped.right - clipped.left, clipped.bottom - clipped.top};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, intensity, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(window_, nullptr, &position, &size, dc_, &origin, 0, &blend, ULW_ALPHA)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (!opacity_ && !SetWindowPos(window_, dock, 0, 0, 0, 0,
            SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    opacity_ = intensity;
    displayed_ = clipped;
    source_ = origin;
    return S_OK;
}

BYTE AmbientShadow::alpha_at(int x, int y) const noexcept
{
    x += padding_;
    y += padding_;
    if (!valid_ || x < 0 || y < 0 || x >= width_ || y >= height_) { return 0; }
    return bits_[4uz * (y * width_ + x) + 3];
}

HRESULT AmbientShadow::composite(IWICBitmap* image, const WICRect* crop, double expansion) const
{
    if (!valid_ || !opacity(expansion)) { return S_OK; }
    Microsoft::WRL::ComPtr<IWICBitmapLock> lock;
    HRESULT result = image->Lock(nullptr, WICBitmapLockRead | WICBitmapLockWrite, lock.GetAddressOf());
    UINT width = 0, height = 0, stride = 0, size = 0;
    BYTE* data = nullptr;
    if (SUCCEEDED(result)) { result = lock->GetSize(&width, &height); }
    if (SUCCEEDED(result)) { result = lock->GetStride(&stride); }
    if (SUCCEEDED(result)) { result = lock->GetDataPointer(&size, &data); }
    if (FAILED(result)) { return result; }
    const int left = crop ? crop->X : 0;
    const int top = crop ? crop->Y : 0;
    const int intensity = opacity(expansion);
    // Black behind premultiplied BGRA changes only the output alpha.
    // Normalize the two 8-bit factors together and round once.
    constexpr int denominator = 255 * 255;
    for (UINT y = 0; y < height; ++y) {
        auto row = data + y * stride;
        for (UINT x = 0; x < width; ++x) {
            auto& a = row[x * 4 + 3];
            const int shadow = alpha_at(left + x, top + y);
            a = static_cast<BYTE>(a + ((255 - a) * shadow * intensity + denominator / 2) / denominator);
        }
    }
    return S_OK;
}

} // namespace launcher::app
