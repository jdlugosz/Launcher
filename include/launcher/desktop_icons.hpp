// Launcher - include/launcher/desktop_icons.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifdef __INTELLISENSE__
#include <memory>
#endif

namespace launcher {

struct NativeDesktopIconSize {
    float size_dip = 32.0F;
    int size_px = 32;
    UINT desktop_dpi = 96;
    bool shell_sample = false;

    bool operator==(const NativeDesktopIconSize&) const = default;
};

// Queries the desktop Shell view without changing it. Call on the UI thread
// with its COM apartment already initialized.
// The Shell view's nominal size is used as DIPs; size_px applies its HWND's DPI.
// Shell/COM failures fall back to the primary desktop's system icon metric.
// That fallback returns physical pixels, which are normalized to DIPs.
NativeDesktopIconSize sample_desktop_icon_size() noexcept;

// Owns the desktop Shell view's event connection on the caller's COM
// apartment. Icon size notifications are posted to the supplied window.
class DesktopIconSizeSubscription final {
public:
    DesktopIconSizeSubscription() noexcept;
    ~DesktopIconSizeSubscription();
    DesktopIconSizeSubscription(const DesktopIconSizeSubscription&) = delete;
    DesktopIconSizeSubscription& operator=(const DesktopIconSizeSubscription&) = delete;

    HRESULT connect(HWND window, UINT notification) noexcept;
    void reset() noexcept;

private:
    struct Connection;
    std::unique_ptr<Connection> connection_;
};

} // namespace launcher
