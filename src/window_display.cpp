// Launcher - src/window_display.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "window_geometry.hpp"
#include "launcher/jmd_files.hpp"
#include "adjustments_resource.h"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <tuple>

namespace launcher::app {

namespace {

struct SettingsDisplay final {
    DisplayTarget target;
    std::wstring adapter_path;
    int connector_priority{};
    UINT32 connector_instance{};
    std::wstring source_name; // A connected but inactive target has no desktop source.
};

int display_connector_priority(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology) noexcept
{
    switch (technology) {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
        return 0;
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
        return 1;
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
        return 2;
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EXTERNAL:
        return 3;
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
        return 4;
    default:
        return 5;
    }
}

std::vector<SettingsDisplay> enumerate_settings_displays()
{
    constexpr UINT32 flags = QDC_ALL_PATHS | QDC_VIRTUAL_MODE_AWARE;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        UINT32 path_count = 0;
        UINT32 mode_count = 0;
        if (GetDisplayConfigBufferSizes(flags, &path_count, &mode_count) != ERROR_SUCCESS || !path_count) {
            return {};
        }
        paths.resize(path_count);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
        const LONG result = QueryDisplayConfig(flags, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            paths.clear();
            continue;
        }
        if (result != ERROR_SUCCESS) { return {}; }
        paths.resize(path_count);
        break;
    }

    std::vector<SettingsDisplay> displays;
    std::map<std::pair<LONG, DWORD>, std::wstring> adapter_paths;
    for (const auto& path : paths) {
        const bool active = (path.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
        const DisplayTarget target{path.targetInfo.adapterId, path.targetInfo.id};
        // Active paths precede their inactive alternatives. Give each connected
        // physical target one number, even if it has no active desktop source.
        if ((!active && !path.targetInfo.targetAvailable) ||
                std::ranges::any_of(displays, [&](const SettingsDisplay& display) { return display.target == target; })) {
            continue;
        }
        DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(name), target.adapter, target.id};
        if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) { return {}; }
        const auto [adapter, inserted] = adapter_paths.try_emplace({target.adapter.HighPart, target.adapter.LowPart});
        if (inserted) {
            DISPLAYCONFIG_ADAPTER_NAME device{};
            device.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME, sizeof(device), target.adapter, 0};
            if (DisplayConfigGetDeviceInfo(&device.header) != ERROR_SUCCESS) { return {}; }
            adapter->second = device.adapterDevicePath;
        }
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        if (active) {
            source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                path.sourceInfo.adapterId, path.sourceInfo.id};
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) { return {}; }
        }
        displays.push_back({target, adapter->second, display_connector_priority(name.outputTechnology),
            name.connectorInstance, source.viewGdiDeviceName});
    }
    // Windows exposes the connector information, but no public API returns
    // the Settings labels themselves. Recover their order from the outputs.
    std::ranges::sort(displays, [](const SettingsDisplay& first, const SettingsDisplay& second) {
        return std::tie(first.adapter_path, first.connector_priority, first.connector_instance, first.target.id) <
            std::tie(second.adapter_path, second.connector_priority, second.connector_instance, second.target.id);
    });
    return displays;
}


BOOL CALLBACK collect_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM parameter)
{
    auto& monitors = *reinterpret_cast<std::vector<Monitor>*>(parameter);
    Monitor entry;
    entry.handle = monitor;
    entry.information.cbSize = sizeof(entry.information);
    if (!GetMonitorInfoW(monitor, &entry.information)) {
        return FALSE;
    }
    try {
        monitors.push_back(entry);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

std::string rect_text(RECT rectangle)
{
    return std::to_string(rectangle.left) + "," + std::to_string(rectangle.top) + "," +
        std::to_string(rectangle.right) + "," + std::to_string(rectangle.bottom);
}

} // namespace

std::optional<Monitor> Window::Impl::select_monitor(bool initial, bool allow_fallback)
{
    std::vector<Monitor> monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, collect_monitor,
            reinterpret_cast<LPARAM>(&monitors)) || monitors.empty()) {
        if (initial) { throw std::runtime_error("Cannot enumerate the connected displays."); }
        return std::nullopt;
    }
    const auto* requested_number = std::get_if<std::int64_t>(&configuration_.dock.display);
    const auto displays = (initial || requested_number) ? enumerate_settings_displays() : std::vector<SettingsDisplay>{};
    if (initial) {
        if (displays.empty()) { log_.write("Windows Settings display numbers are unavailable."); }
        for (std::size_t index = 0; index < displays.size(); ++index) {
            const auto& name = displays[index].source_name;
            log_.write("Windows Settings display ", std::to_string(index + 1), ": ",
                name.empty() ? u8"connected but inactive" : utf8(name), ".");
        }
    }
    const SettingsDisplay* numbered_display = nullptr;
    std::wstring requested;
    if (requested_number) {
        if (*requested_number > 0 && static_cast<std::uint64_t>(*requested_number) <= displays.size()) {
            numbered_display = &displays[static_cast<std::size_t>(*requested_number - 1)];
            requested = numbered_display->source_name;
        }
    } else {
        requested = utf16(std::get<std::u8string>(configuration_.dock.display));
    }
    if (numbered_display && monitor_.numbered_target && !initial && !allow_fallback &&
            numbered_display->target != *monitor_.numbered_target) {
        // A partial topology during wake can temporarily give this number
        // to another output. Keep the old dock until the topology settles.
        return std::nullopt;
    }
    const Monitor* primary = nullptr;
    const Monitor* selected = nullptr;
    for (auto& entry : monitors) {
        if ((entry.information.dwFlags & MONITORINFOF_PRIMARY) != 0) {
            primary = &entry;
        }
        if (!requested.empty() && _wcsicmp(requested.c_str(), entry.information.szDevice) == 0) {
            if (numbered_display) { entry.numbered_target = numbered_display->target; }
            selected = &entry;
        }
        if (initial) {
            log_.write("Display ", utf8(entry.information.szDevice),
                "; screen=", rect_text(entry.information.rcMonitor),
                "; work=", rect_text(entry.information.rcWork),
                ((entry.information.dwFlags & MONITORINFOF_PRIMARY) != 0
                    ? "; primary." : "."));
        }
    }
    if (primary == nullptr) {
        primary = &monitors.front();
    }
    if (_wcsicmp(requested.c_str(), L"primary") == 0) {
        selected = primary;
    }
    if (selected == nullptr) {
        if (initial) {
            const std::string description = requested_number ? "number " + std::to_string(*requested_number)
                : "'" + std::string(jmd::operator+(std::get<std::u8string>(configuration_.dock.display))) + "'";
            throw launcher::ConfigError("Configured display " + description +
                " is unavailable. Use a display number from Windows Settings, " +
                "a device name listed in launcher.log, or 'primary'.");
        }
        if (!allow_fallback) { return std::nullopt; }
        selected = primary;
        log_.write("Configured display unavailable; falling back to primary display.");
    }
    return *selected;
}

void Window::Impl::update_placement(bool strict_fit, bool log_placement)
{
    const RECT work = monitor_.information.rcWork;
    if (strict_fit && fit_scale_ < 0.999F) {
        throw launcher::ConfigError("The configured grid and tabs do not fit the selected "
            "display at its current DPI. Reduce the grid dimensions or icon size.");
    }
    const int parallel = std::max(1, pixels(parallel_span_dip_ * fit_scale_, dpi_));
    int panel_depth = std::max(1, pixels(panel_depth_dip_ * fit_scale_, dpi_));
    const int tab_depth = std::max(1, pixels(tab_depth_dip_ * fit_scale_, dpi_));
    const int available_depth_pixels = vertical()
        ? work.right - work.left : work.bottom - work.top;
    panel_depth = std::min(panel_depth, available_depth_pixels - tab_depth);
    placement_ = launcher::place_dock(configuration_.dock.edge, pixel_rect(work),
        parallel, panel_depth, tab_depth, effective_.edge_position);
    if (log_placement) {
        log_.write("Dock placement: display=", utf8(monitor_.information.szDevice),
            "; edge=", edge_name(configuration_.dock.edge), "; dpi=",
            std::to_string(dpi_), "; fit-scale=", std::to_string(fit_scale_),
            std::format("; icon spacing={} DIP ({} px).", effective_.icon_spacing_dip, effective_.icon_gap_px));
    }
}

void Window::Impl::cancel_motion() noexcept
{
    KillTimer(window_, kMotionTimer);
    motion_active_ = false;
    if (motion_frame_) { discard_device_resources(); }
    motion_frame_.Reset();
}

void Window::Impl::cache_motion_frame()
{
    if (motion_frame_) { return; }
    // Draw the full sheet once. Animation only crops and transfers these
    // pixels, so icon decoding and Direct2D shading stay off the timer path.
    discard_device_resources();
    const auto saved_offset = render_offset_px_;
    const int padding = prism_frame_padding_px();
    render_offset_px_ = {-padding, -padding};
    const UINT width = static_cast<UINT>(placement_.expanded.right - placement_.expanded.left + 2 * padding);
    const UINT height = static_cast<UINT>(placement_.expanded.bottom - placement_.expanded.top + 2 * padding);
    HRESULT result = wic_factory_->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
        WICBitmapCacheOnLoad, preview_bitmap_.ReleaseAndGetAddressOf());
    if (SUCCEEDED(result)) { result = render(); }
    if (SUCCEEDED(result) && effective_.outer_shadow_scale > 0) {
        // Compute the ambient mask once, before starting the animation clock.
        result = ambient_.prepare(preview_bitmap_.Get(), dpi_, effective_.outer_shadow_scale);
    }
    motion_frame_ = std::move(preview_bitmap_);
    render_offset_px_ = saved_offset;
    if (FAILED(result)) {
        cancel_motion();
        throw std::runtime_error("Cannot prepare the sliding dock frame.");
    }
}

void Window::Impl::position_dock_frame(double expansion)
{
    expansion_ = expansion;
    const auto canvas = launcher::dock_canvas(placement_, expansion);
    const auto destination = launcher::dock_viewport(canvas,
        pixel_rect(monitor_.information.rcWork), prism_frame_padding_px());
    render_offset_px_ = {destination.left - canvas.left, destination.top - canvas.top};
    const int padding = prism_frame_padding_px();
    motion_crop_ = {render_offset_px_.x + padding, render_offset_px_.y + padding,
        destination.right - destination.left, destination.bottom - destination.top};
    // Every intermediate viewport stays inside the selected display's work area.
    arranging_ = true;
    const bool topmost = (GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    const BOOL moved = SetWindowPos(window_, topmost ? HWND_TOPMOST : nullptr,
        destination.left, destination.top, destination.right - destination.left,
        destination.bottom - destination.top, SWP_NOACTIVATE | SWP_NOCOPYBITS | (topmost ? 0U : SWP_NOZORDER));
    arranging_ = false;
    if (!moved) { throw std::runtime_error("Cannot position the dock window."); }
    HRESULT result = render();
    if (result == D2DERR_RECREATE_TARGET) { result = render(); }
    if (FAILED(result)) {
        log_.result("Interactive dock frame", result);
        throw std::runtime_error("Cannot draw the dock window.");
    }
    if (!smoke_mode_ && !restart_pending_) { ShowWindow(window_, SW_SHOWNOACTIVATE); }
    InvalidateRect(window_, nullptr, FALSE);
}

void Window::Impl::advance_motion(std::uint64_t now)
{
    if (!motion_active_) { return; }
    const double expansion = motion_.value(now);
    const bool finished = !motion_.running(now);
    if (finished) { cancel_motion(); }
    position_dock_frame(expansion);
    if (finished) {
        sync_icon_tooltips();
        if (!smoke_mode_) { pointer_changed(pointer_inside()); sync_hover(); }
    }
}

void Window::Impl::apply_state(bool force)
{
    // Manual hiding owns the native window until the user restores it.
    // Fullscreen suppression and stale hover messages must not reveal it.
    if (hidden_to_taskbar_ || taskbar_transition_) { sync_version_activation(); return; }
    // A settings dialog, context menu, or drag needs a stationary owner,
    // including when its logical target already says 'expanded'.
    if (motion_active_ && (interaction_hold_ || menu_active_ || drag_)) { force = true; }
    const auto state = peek_.state();
    const bool changed = !applied_state_ || *applied_state_ != state;
    if (!force && applied_state_ && *applied_state_ == state) {
        sync_version_activation();
        return;
    }
    if (diagnostics_enabled_) {
        ++diagnostics_.state_applications;
    }
    if (state != launcher::DockState::expanded) {
        cancel_gap_tracking();
    }
    clear_icon_tooltips();
    if (state == launcher::DockState::suppressed) {
        cancel_motion();
        motion_.reset(false);
        cancel_pointer_tracking();
        ShowWindow(window_, SW_HIDE);
    } else {
        const bool expanded = state == launcher::DockState::expanded;
        const auto duration = expanded ? configuration_.dock.reveal_duration_ms : configuration_.dock.hide_duration_ms;
        const bool animate = changed && !force && !smoke_mode_ && !restart_pending_ &&
            !interaction_hold_ && !menu_active_ && applied_state_ &&
            *applied_state_ != launcher::DockState::suppressed && duration != 0;
        if (animate) {
            cache_motion_frame();
            motion_.start(expanded, duration, GetTickCount64());
            motion_active_ = true;
            if (!SetTimer(window_, kMotionTimer, 15, nullptr)) {
                throw std::runtime_error("Cannot start the dock movement timer.");
            }
        } else {
            cancel_motion();
            motion_.reset(expanded);
        }
        const double expansion = motion_.value(GetTickCount64());
        position_dock_frame(expansion);
    }
    const char* description = state == launcher::DockState::collapsed ? "collapsed"
        : state == launcher::DockState::expanded ? "expanded" : "suppressed";
    if (changed) {
        log_.write("Dock state: ", description, ".");
    }
    applied_state_ = state;
    sync_version_activation();
    sync_icon_tooltips();
    if (!smoke_mode_) { sync_hover(); }
}

void Window::Impl::cancel_timer() noexcept
{
    if (timer_id_ != 0) {
        KillTimer(window_, timer_id_);
        timer_id_ = 0;
    }
    timer_pending_ = launcher::Pending::none;
}

void Window::Impl::sync_timer()
{
    sync_gap_tracking();
    const auto pending = peek_.pending();
    if (smoke_mode_ || hidden_to_taskbar_ || pending == launcher::Pending::none) {
        cancel_timer();
        return;
    }
    if (timer_id_ != 0 && pending == timer_pending_) {
        return;
    }
    cancel_timer();
    // Unique IDs reject previously queued WM_TIMER messages after cancellation.
    ++timer_generation_;
    const UINT_PTR requested_id = 100 + timer_generation_;
    UINT delay = pending == launcher::Pending::reveal
        ? configuration_.dock.hover_delay_ms : configuration_.dock.hide_delay_ms;
    const auto now = GetTickCount64();
    if (pending == launcher::Pending::hide && now < launch_reveal_until_) {
        delay = std::max(delay, static_cast<UINT>(launch_reveal_until_ - now));
    }
    timer_id_ = SetTimer(window_, requested_id, std::max<UINT>(10, delay), nullptr);
    if (timer_id_ == 0) {
        throw std::runtime_error("Cannot start the dock hover timer.");
    }
    timer_pending_ = pending;
    if (diagnostics_enabled_) {
        ++diagnostics_.timer_starts;
    }
}

bool Window::Impl::pointer_inside_at(POINT cursor, HWND target) const noexcept
{
    if (hidden_to_taskbar_) { return false; }
    if (target == window_) { return true; }
    if (!ScreenToClient(window_, &cursor)) { return false; }
    // A native tooltip can cover the hovered icon near a screen edge.
    // Treat only its overlap with an actual icon as owner hover. The tip
    // extending outside the launcher cannot keep the launcher revealed.
    const auto point = client_px_to_view_dip_point(cursor);
    if (target == tooltip_window_ && tooltip_active_ && icon_tooltips_permitted() &&
            std::any_of(icons_.begin(), icons_.end(),
                [point](const IconVisual& icon) { return contains(icon.bounds, point); })) {
        return true;
    }
    RECT client{};
    if (peek_.state() != launcher::DockState::expanded ||
            !GetClientRect(window_, &client) || !PtInRect(&client, cursor)) {
        return false;
    }
    // A lower window can own this point only through a native cutout.
    // Keep those gaps, including rasterized sloping edges, within the
    // expanded hover footprint. An overlay above Launcher still owns hover.
    const HWND root = target == nullptr ? nullptr : GetAncestor(target, GA_ROOT);
    for (HWND above = GetWindow(window_, GW_HWNDPREV); root != nullptr && above != nullptr;
            above = GetWindow(above, GW_HWNDPREV)) {
        if (above == root) { return false; }
    }
    return true;
}

bool Window::Impl::pointer_inside() const noexcept
{
    POINT cursor{};
    return IsWindowVisible(window_) && GetCursorPos(&cursor) &&
        pointer_inside_at(cursor, WindowFromPoint(cursor));
}

void Window::Impl::cancel_gap_tracking() noexcept
{
    if (gap_tracking_) { KillTimer(window_, kGapPointerTimer); }
    gap_tracking_ = false;
}

void Window::Impl::sync_gap_tracking()
{
    POINT cursor{};
    const bool enabled = !smoke_mode_ && configuration_.dock.auto_hide &&
        !hidden_to_taskbar_ &&
        peek_.state() == launcher::DockState::expanded && !interaction_hold_ &&
        !menu_active_ && !drag_ && !display_layout_failed_ &&
        IsWindowVisible(window_) && GetCursorPos(&cursor);
    const HWND target = enabled ? WindowFromPoint(cursor) : nullptr;
    if (!enabled || target == window_ || !pointer_inside_at(cursor, target)) {
        cancel_gap_tracking();
    } else if (!gap_tracking_) {
        if (SetTimer(window_, kGapPointerTimer, 75, nullptr) == 0) {
            throw std::runtime_error("Cannot track departure from the transparent tab area.");
        }
        gap_tracking_ = true;
        if (diagnostics_enabled_) { ++diagnostics_.timer_starts; }
    }
}

void Window::Impl::track_pointer()
{
    if (mouse_tracked_ || hidden_to_taskbar_) {
        return;
    }
    TRACKMOUSEEVENT tracking{};
    tracking.cbSize = sizeof(tracking);
    tracking.dwFlags = TME_LEAVE;
    tracking.hwndTrack = window_;
    mouse_tracked_ = TrackMouseEvent(&tracking) != FALSE;
}

void Window::Impl::cancel_pointer_tracking() noexcept
{
    if (mouse_tracked_) {
        TRACKMOUSEEVENT tracking{};
        tracking.cbSize = sizeof(tracking);
        tracking.dwFlags = TME_CANCEL | TME_LEAVE;
        tracking.hwndTrack = window_;
        TrackMouseEvent(&tracking);
    }
    mouse_tracked_ = false;
}

void Window::Impl::pointer_changed(bool inside)
{
    if (display_layout_failed_ || hidden_to_taskbar_) { return; }
    peek_.pointer_changed(inside);
    // Re-entering a retreating sheet returns from its current position
    // immediately, without another hover dwell or a jump to either end.
    if (inside && motion_active_ && peek_.pending() == launcher::Pending::reveal) { peek_.timer_elapsed(); }
    apply_state();
    sync_timer();
}

BOOL CALLBACK Window::Impl::inspect_display_window(HWND window, LPARAM parameter)
{
    auto& search = *reinterpret_cast<DisplaySearch*>(parameter);
    ++search.visits;
    // Walk front to back. Reaching the dock first rules out an obstruction,
    // even if we still need to find the display's foremost main window.
    if (window == search.dock) {
        search.dock = nullptr;
        return search.seek_main_window;
    }
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    const auto extended_style = static_cast<DWORD_PTR>(GetWindowLongPtrW(window, GWL_EXSTYLE));
    if (process == GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) ||
        (extended_style & WS_EX_TOOLWINDOW) != 0) {
        return TRUE;
    }
    std::array<wchar_t, 128> name{};
    GetClassNameW(window, name.data(), static_cast<int>(name.size()));
    if (wcscmp(name.data(), L"Progman") == 0 || wcscmp(name.data(), L"WorkerW") == 0 ||
        wcscmp(name.data(), L"Shell_TrayWnd") == 0 ||
        wcscmp(name.data(), L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(name.data(), L"#32768") == 0) {
        return TRUE;
    }
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked,
            sizeof(cloaked))) && cloaked) {
        return TRUE;
    }
    RECT bounds{};
    const HRESULT bounds_result = DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
        &bounds, sizeof(bounds));
    const bool native_bounds = FAILED(bounds_result) ||
        bounds.right <= bounds.left || bounds.bottom <= bounds.top;
    if (native_bounds) {
        if (!GetWindowRect(window, &bounds) || bounds.right <= bounds.left ||
            bounds.bottom <= bounds.top) {
            return TRUE;
        }
    }
    RECT intersection{};
    if (!IntersectRect(&intersection, &bounds, &search.monitor)) {
        return TRUE;
    }
    launcher::WindowTransparency transparency;
    transparency.layered = (extended_style & WS_EX_LAYERED) != 0;
    transparency.click_through = (extended_style & WS_EX_TRANSPARENT) != 0;
    if (transparency.layered) {
        COLORREF color_key = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        transparency.attributes_known =
            GetLayeredWindowAttributes(window, &color_key, &alpha, &flags) != FALSE;
        if (transparency.attributes_known) {
            transparency.color_key = (flags & LWA_COLORKEY) != 0;
            transparency.alpha_blend = (flags & LWA_ALPHA) != 0;
            transparency.alpha = alpha;
        }
    }
    if (launcher::is_transparent_overlay(transparency)) {
        if (search.seek_main_window && search.overlay.window == nullptr) {
            search.overlay = SkippedOverlay{window, process, name, transparency};
        }
        // A transparent overlay does not make the display fullscreen and
        // must not hide the opaque main window beneath it from this search.
        return TRUE;
    }
    // Windows can leave WS_EX_TOPMOST set on a dock that is actually below
    // an ordinary window. Respect other topmost windows and their ordering.
    if (search.dock && IntersectRect(&intersection, &bounds, &search.dock_bounds)) {
        search.state.dock_covered = (extended_style & WS_EX_TOPMOST) == 0;
        search.dock = nullptr;
    }
    if (!search.seek_main_window) { return search.dock != nullptr; }

    search.seek_main_window = false;
    const auto style = static_cast<DWORD_PTR>(GetWindowLongPtrW(window, GWL_STYLE));
    const bool ordinary_maximized = IsZoomed(window) && (style & WS_CAPTION) == WS_CAPTION;
    search.candidate = window;
    search.process = process;
    search.bounds = bounds;
    search.class_name = name;
    search.ordinary_maximized = ordinary_maximized;
    search.native_bounds = native_bounds;
    search.state.fullscreen = !ordinary_maximized &&
        bounds.left <= search.monitor.left + 1 && bounds.top <= search.monitor.top + 1 &&
        bounds.right >= search.monitor.right - 1 && bounds.bottom >= search.monitor.bottom - 1;
    // Only the first main window decides suppression. A smaller window
    // elsewhere on the monitor can precede both the dock and its obstruction.
    return search.dock && !search.state.fullscreen;
}

void Window::Impl::log_overlay_change(const SkippedOverlay& overlay) const noexcept
{
    const auto& current = overlay.transparency;
    const auto& previous = logged_overlay_.transparency;
    if (overlay.window == logged_overlay_.window && overlay.process == logged_overlay_.process &&
        current.layered == previous.layered && current.click_through == previous.click_through &&
        current.attributes_known == previous.attributes_known && current.color_key == previous.color_key &&
        current.alpha_blend == previous.alpha_blend && current.alpha == previous.alpha) {
        return;
    }
    logged_overlay_ = overlay;
    try {
        if (overlay.window == nullptr) {
            log_.write("No transparent overlay skipped before the display main window.");
            return;
        }
        const char* reason = current.click_through ? "click-through"
            : current.color_key ? "color-key" : "global-alpha";
        log_.write("Skipped transparent overlay: class=", utf8(overlay.class_name.data()),
            "; pid=", std::to_string(overlay.process), "; reason=", reason,
            "; layered=", std::to_string(current.layered), "; click-through=", std::to_string(current.click_through),
            "; attributes-known=", std::to_string(current.attributes_known),
            "; color-key=", std::to_string(current.color_key), "; alpha-enabled=", std::to_string(current.alpha_blend),
            "; alpha=", std::to_string(static_cast<unsigned>(current.alpha)), ".");
    } catch (...) {
        // This diagnostic has no effect on candidate selection.
    }
}

Window::Impl::DisplayState Window::Impl::display_state() const noexcept
{
    DisplaySearch search{};
    search.monitor = monitor_.information.rcMonitor;
    search.seek_main_window = configuration_.dock.suppress_fullscreen;
    if (!menu_active_ && IsWindowVisible(window_) && IsWindowEnabled(window_) &&
            !IsIconic(window_) && GetWindowRect(window_, &search.dock_bounds)) {
        search.dock = window_;
    }
    if (!search.seek_main_window && !search.dock) { return {}; }
    EnumWindows(inspect_display_window, reinterpret_cast<LPARAM>(&search));
    if (diagnostics_enabled_) {
        ++diagnostics_.fullscreen_scans;
        diagnostics_.windows_visited += search.visits;
    }
    if (!configuration_.dock.suppress_fullscreen) { return search.state; }
    log_overlay_change(search.overlay);
    last_display_window_ = search.candidate;
    if (!candidate_log_initialized_ || search.candidate != logged_candidate_ ||
        search.process != logged_candidate_process_ ||
        search.state.fullscreen != logged_candidate_fullscreen_ ||
        search.ordinary_maximized != logged_candidate_maximized_ ||
        search.native_bounds != logged_candidate_native_bounds_) {
        candidate_log_initialized_ = true;
        logged_candidate_ = search.candidate;
        logged_candidate_process_ = search.process;
        logged_candidate_fullscreen_ = search.state.fullscreen;
        logged_candidate_maximized_ = search.ordinary_maximized;
        logged_candidate_native_bounds_ = search.native_bounds;
        try {
            const char* classification = search.candidate == nullptr ? "none"
                : search.state.fullscreen ? "fullscreen"
                : search.ordinary_maximized ? "ordinary-maximized" : "ordinary";
            log_.write("Fullscreen candidate: class=", utf8(search.class_name.data()),
                "; pid=", std::to_string(search.process),
                "; bounds=", rect_text(search.bounds),
                "; classification=", classification,
                "; bounds-source=", (search.native_bounds ? "native" : "dwm"), ".");
        } catch (...) {
            // Diagnostic formatting must not alter suppression behavior.
        }
    }
    return search.state;
}

void Window::Impl::check_fullscreen()
{
    if (diagnostics_enabled_) {
        ++diagnostics_.fullscreen_messages;
    }
    fullscreen_message_pending_ = false;
    if (interaction_hold_ || display_layout_failed_ || hidden_to_taskbar_) {
        // A settings dialog or an edge drag keeps its owner available even
        // if another application becomes full screen during the interaction.
        return;
    }
    const auto state = display_state();
    peek_.set_suppressed(state.fullscreen);
    apply_state();
    if (!state.fullscreen) {
        if (state.dock_covered) {
            // The drawer may already be collapsed. Restore just its Z order
            // without waiting for a mouse event that cannot reach the tabs.
            if (SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER)) {
                log_.write("Restored dock above an overlapping ordinary window.");
            } else {
                log_.result("Restoring dock Z order", HRESULT_FROM_WIN32(GetLastError()));
            }
        }
        pointer_changed(pointer_inside());
    } else {
        sync_timer();
    }
}

bool Window::Impl::fullscreen_event_relevant(DWORD event, HWND window, LONG object, LONG child) const noexcept
{
    // Foreground changes can uncover a window on this display even when
    // the new foreground belongs to another display.
    if (event == EVENT_SYSTEM_FOREGROUND) { return true; }
    if (std::find(kFullscreenObjectEvents.begin(), kFullscreenObjectEvents.end(), event) == kFullscreenObjectEvents.end() ||
            child != CHILDID_SELF) { return false; }
    // Reordering top-level windows may be reported against their desktop
    // parent/client container rather than any one affected main window.
    if (event == EVENT_OBJECT_REORDER && (window == nullptr || window == GetDesktopWindow())) {
        return object == OBJID_WINDOW || object == OBJID_CLIENT;
    }
    if (object != OBJID_WINDOW) { return false; }
    // The selected window may already be destroyed, hidden, minimized or
    // moved away. Its old identity is enough to invalidate the selection.
    if (window != nullptr && window == last_display_window_) { return true; }
    // Removing a window that was not the first eligible one cannot change
    // which main window controls this display. In particular, do not turn
    // unrelated helper-window destruction into desktop enumeration.
    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) { return false; }
    if (window == nullptr || (GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD) != 0 ||
            GetAncestor(window, GA_ROOT) != window || !IsWindowVisible(window) || IsIconic(window)) { return false; }
    RECT bounds{};
    RECT intersection{};
    return GetWindowRect(window, &bounds) && IntersectRect(&intersection, &bounds, &monitor_.information.rcMonitor);
}

void CALLBACK Window::Impl::winevent(HWINEVENTHOOK, DWORD event, HWND window,
    LONG object, LONG child, DWORD, DWORD)
{
    auto* self = event_target_;
    if (self == nullptr || self->window_ == nullptr) {
        return;
    }
    // Desktop-switch events need not identify a window or object. Handle
    // them before the fullscreen filters, and rebuild only on the UI thread.
    if (event == EVENT_SYSTEM_DESKTOPSWITCH) {
        if (!self->desktop_redraw_message_pending_) {
            self->desktop_redraw_message_pending_ =
                PostMessageW(self->window_, kDesktopSwitchMessage, 0, 0) != FALSE;
        }
        return;
    }
    if (self->diagnostics_enabled_) {
        ++self->diagnostics_.winevents;
        switch (event) {
        case EVENT_SYSTEM_FOREGROUND: ++self->diagnostics_.foreground_events; break;
        case EVENT_OBJECT_LOCATIONCHANGE: ++self->diagnostics_.location_events; break;
        case EVENT_OBJECT_SHOW: ++self->diagnostics_.show_events; break;
        case EVENT_OBJECT_HIDE: ++self->diagnostics_.hide_events; break;
        case EVENT_OBJECT_DESTROY: ++self->diagnostics_.destroy_events; break;
        case EVENT_OBJECT_REORDER: ++self->diagnostics_.reorder_events; break;
        default: break;
        }
    }
    if (self->interaction_hold_ || self->display_layout_failed_ || self->hidden_to_taskbar_) {
        if (self->diagnostics_enabled_) { ++self->diagnostics_.fullscreen_filtered; }
        return;
    }
    if (self->fullscreen_message_pending_) {
        if (self->diagnostics_enabled_) { ++self->diagnostics_.fullscreen_coalesced; }
        return;
    }
    if (!self->fullscreen_event_relevant(event, window, object, child)) {
        if (self->diagnostics_enabled_) { ++self->diagnostics_.fullscreen_filtered; }
        return;
    }
    self->fullscreen_message_pending_ = true;
    if (!PostMessageW(self->window_, kFullscreenMessage, 0, 0)) {
        self->fullscreen_message_pending_ = false;
    }
}

void Window::Impl::install_hooks()
{
    event_target_ = this;
    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    desktop_hook_ = SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH,
        nullptr, winevent, 0, 0, flags);
    if (desktop_hook_ == nullptr) {
        // Shell completion still provides recovery for Launcher-initiated UAC.
        log_.write("Desktop-switch redraw hook unavailable; launch-completion recovery remains enabled.");
    }
    // The same events detect a covered dock even with suppression disabled.
    foreground_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, winevent, 0, 0, flags);
    if (foreground_hook_ == nullptr) { throw std::runtime_error("Cannot monitor foreground full-screen windows."); }
    for (std::size_t index = 0; index < object_hooks_.size(); ++index) {
        const auto event = kFullscreenObjectEvents[index];
        object_hooks_[index] = SetWinEventHook(event, event, nullptr, winevent, 0, 0, flags);
        if (object_hooks_[index] == nullptr) { throw std::runtime_error("Cannot monitor full-screen window changes."); }
    }
}

void Window::Impl::remove_hooks() noexcept
{
    if (desktop_hook_ != nullptr) {
        UnhookWinEvent(desktop_hook_);
        desktop_hook_ = nullptr;
    }
    if (foreground_hook_ != nullptr) {
        UnhookWinEvent(foreground_hook_);
        foreground_hook_ = nullptr;
    }
    for (auto& hook : object_hooks_) {
        if (hook != nullptr) { UnhookWinEvent(hook); hook = nullptr; }
    }
    if (event_target_ == this) {
        event_target_ = nullptr;
    }
}

void Window::Impl::log_desktop_icon_baseline()
{
    log_.write("Desktop icon baseline: pixels=", std::to_string(desktop_icons_.size_px),
        "; desktop-dpi=", std::to_string(desktop_icons_.desktop_dpi),
        "; nominal-dip=", std::to_string(desktop_icons_.size_dip),
        "; source=", (desktop_icons_.shell_sample ? "shell" : "fallback"), ".");
}

void Window::Impl::connect_desktop_icon_events()
{
    reconnect_desktop_icon_events_ = false;
    const HRESULT result = desktop_icon_events_.connect(window_, kDesktopIconSizeChangedMessage);
    if (FAILED(result)) {
        reconnect_desktop_icon_events_ = true;
        log_.result("Desktop icon size event subscription unavailable", result);
    } else {
        log_.write("Desktop icon size event subscription active.");
    }
}

void Window::Impl::stop_display_refresh() noexcept
{
    KillTimer(window_, kDisplayRefreshTimer);
    display_change_at_.reset();
}

void Window::Impl::schedule_display_refresh()
{
    // Each notification starts another quiet period. Retry on the same
    // timer if Explorer or the configured monitor is still unavailable.
    display_change_at_ = GetTickCount64();
    if (!SetTimer(window_, kDisplayRefreshTimer, kDisplaySettleMs, nullptr)) {
        stop_display_refresh();
        PostMessageW(window_, kReconfigureMessage, 0, 0);
    }
}

void Window::Impl::refresh_display()
{
    // Restore refreshes the selected display, including changes while hidden.
    if (arranging_ || refreshing_display_ || display_layout_failed_ || taskbar_transition_) { return; }
    const auto change_at = display_change_at_;
    const auto elapsed = change_at ? GetTickCount64() - *change_at : kDisplayRefreshTimeoutMs;
    if (elapsed < kDisplaySettleMs) { return; }
    const bool settling = elapsed < kDisplayRefreshTimeoutMs;
    if (hidden_to_taskbar_) {
        if (change_at && !settling) { stop_display_refresh(); }
        return;
    }
    const auto target = select_monitor(false, !settling);
    if (!target) {
        if (settling) { return; }
        if (change_at) { stop_display_refresh(); }
        log_.write("Cannot enumerate the connected displays; current dock layout retained.");
        return;
    }

    struct RefreshGuard final {
        bool& active;
        ~RefreshGuard() { active = false; }
    } guard{refreshing_display_};
    refreshing_display_ = true;
    auto baseline = launcher::sample_desktop_icon_size();
    // Explorer COM calls can dispatch messages. Honor a new quiet period
    // or a close/hide that arrived during the query.
    if (window_ == nullptr || hidden_to_taskbar_ || change_at != display_change_at_) { return; }
    if (!baseline.shell_sample && settling) { return; }
    if (reconnect_desktop_icon_events_) {
        connect_desktop_icon_events();
        if (window_ == nullptr || hidden_to_taskbar_ || change_at != display_change_at_) { return; }
    }
    if (change_at) { stop_display_refresh(); }
    if (diagnostics_enabled_) { ++diagnostics_.reconfigurations; }
    const auto previous_baseline = desktop_icons_;
    if (!baseline.shell_sample && previous_baseline.shell_sample) { baseline = previous_baseline; }

    if (drag_) {
        finish_drag(false);
    }
    cancel_motion();
    cancel_timer();
    cancel_gap_tracking();
    cancel_pointer_tracking();
    clear_icon_tooltips();
    ShowWindow(window_, SW_HIDE);
    monitor_ = *target;
    arranging_ = true;
    SetWindowPos(window_, nullptr, monitor_.information.rcWork.left + 1,
        monitor_.information.rcWork.top + 1, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
    arranging_ = false;
    dpi_ = GetDpiForWindow(window_);
    update_window_icons();
    try {
        try {
            effective_ = launcher::resolve_effective_settings(configuration_, runtime_, baseline.size_dip, dpi_);
        } catch (const launcher::ConfigError& error) {
            if (baseline.size_dip == previous_baseline.size_dip) { throw; }
            // Keep the last usable baseline if the new sample and the
            // current multiplier do not compose to a supported size.
            log_.write("Desktop icon baseline rejected: ", error.what());
            baseline = previous_baseline;
            effective_ = launcher::resolve_effective_settings(configuration_, runtime_, baseline.size_dip, dpi_);
        }
        calculate_layout();
        update_placement(false);
    } catch (const launcher::ConfigError& error) {
        // A valid fixed gap may become impossible after losing a display or
        // receiving a smaller work area. Explain this before closing rather
        // than silently exiting or reducing the requested spacing.
        display_layout_failed_ = true;
        cancel_timer();
        cancel_pointer_tracking();
        remove_hooks();
        log_.write("Display layout cannot fit; showing restart guidance: ", error.what());
        if (!smoke_mode_ && window_ != nullptr) {
            const std::wstring text = L"The launcher cannot fit on the selected display after "
                L"the display or work area changed.\n\nIcon and panel-edge spacing is fixed at " +
                std::format(L"{} DIPs ({} pixels).\n", effective_.icon_spacing_dip, effective_.icon_gap_px) +
                utf16(error.what()) +
                L"\n\nChoose another display or reduce the grid dimensions in:\n" +
                config_path_.wstring() +
                L"\n\nTo reduce spacing, edit icon_spacing_dip in the runtime adjustments "
                L"file if it contains a saved override:\n" + runtime_path_.wstring() +
                L"\nOtherwise edit icon_spacing_dip in the configuration above."
                L"\n\nRestart Launcher after editing.";
            // The hidden 1x1 owner is already on the selected display.
            // Activation is limited to this actual failure notification.
            MessageBoxW(window_, text.c_str(), L"Launcher display layout",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        }
        throw;
    }
    if (baseline != previous_baseline) {
        desktop_icons_ = baseline;
        log_desktop_icon_baseline();
    }
    discard_device_resources();
    load_icons();
    peek_.pointer_changed(false);
    peek_.set_suppressed(!smoke_mode_ && !interaction_hold_ && display_state().fullscreen);
    apply_state(true);
    sync_timer();
    if (adjustment_dialog_ != nullptr) {
        SetDlgItemTextW(adjustment_dialog_, IDC_EFFECTIVE_SIZES, adjustment_description().c_str());
    }
}

} // namespace launcher::app
