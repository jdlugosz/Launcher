// Launcher - src/window_input.cpp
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
#include "launcher/adjustments_dialog.hpp"
#include "launcher/jmd_files.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace launcher::app {

RECT Window::Impl::icon_client_px_rect(const IconVisual& icon) const noexcept
{
    // Icons have already been rotated back upright within their cells.
    // Native tools use those same physical client-pixel bounds; their text
    // is drawn by Windows and therefore remains upright on every edge.
    return {pixels(icon.bounds.left * fit_scale_, dpi_) - render_offset_px_.x,
        pixels(icon.bounds.top * fit_scale_, dpi_) - render_offset_px_.y,
        pixels(icon.bounds.right * fit_scale_, dpi_) - render_offset_px_.x,
        pixels(icon.bounds.bottom * fit_scale_, dpi_) - render_offset_px_.y};
}

bool Window::Impl::icon_tooltips_permitted() const noexcept
{
    return window_ != nullptr && peek_.state() == launcher::DockState::expanded &&
        !hidden_to_taskbar_ && !interaction_hold_ && !menu_active_ && !display_layout_failed_ && !arranging_ && !motion_active_;
}

void Window::Impl::clear_icon_tooltips(bool clear_interaction) noexcept
{
    if (clear_interaction) { pressed_icon_.reset(); clear_hover(); }
    tooltip_active_ = false;
    if (tooltip_window_ == nullptr) { return; }
    SendMessageW(tooltip_window_, TTM_ACTIVATE, FALSE, 0);
    SendMessageW(tooltip_window_, TTM_POP, 0, 0);
    // Unnamed icons leave gaps in tool IDs. Remove the registered tools,
    // rather than assuming IDs 1 through the count are consecutive.
    for (std::size_t index = tooltip_tool_count_; index > 0; --index) {
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        if (SendMessageW(tooltip_window_, TTM_ENUMTOOLSW, index - 1, reinterpret_cast<LPARAM>(&tool))) {
            SendMessageW(tooltip_window_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
    tooltip_tool_count_ = 0;
}

void Window::Impl::destroy_icon_tooltips() noexcept
{
    clear_icon_tooltips();
    const HWND tooltip = std::exchange(tooltip_window_, nullptr);
    if (tooltip != nullptr && IsWindow(tooltip)) { DestroyWindow(tooltip); }
}

void Window::Impl::create_icon_tooltips()
{
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
    if (!InitCommonControlsEx(&controls)) {
        log_.result("Icon tooltips unavailable: common controls", HRESULT_FROM_WIN32(GetLastError()));
        return;
    }
    tooltip_window_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window_, nullptr, instance_, nullptr);
    if (tooltip_window_ == nullptr) {
        log_.result("Icon tooltips unavailable: create window", HRESULT_FROM_WIN32(GetLastError()));
        return;
    }
    SetWindowPos(tooltip_window_, HWND_TOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // A fresh dwell is required after moving to another icon, even when
    // the preceding tooltip was already visible. Windows owns the timers.
    const LPARAM delay = static_cast<LPARAM>(configuration_.appearance.tooltip_delay_ms);
    SendMessageW(tooltip_window_, TTM_SETDELAYTIME, TTDT_INITIAL, delay);
    SendMessageW(tooltip_window_, TTM_SETDELAYTIME, TTDT_RESHOW, delay);
    SendMessageW(tooltip_window_, TTM_SETDELAYTIME, TTDT_AUTOPOP, 10000);
    SendMessageW(tooltip_window_, TTM_ACTIVATE, FALSE, 0);
    log_.write("Native icon label tooltips initialized.");
}

void Window::Impl::sync_icon_tooltips()
{
    clear_icon_tooltips(false);
    if (tooltip_window_ == nullptr || !icon_tooltips_permitted()) { return; }
    // A positive width enables multiline labels, including labels longer
    // than the native single-line tooltip limit. It follows monitor DPI.
    SendMessageW(tooltip_window_, TTM_SETMAXTIPWIDTH, 0, pixels(320.0F, dpi_));
    for (std::size_t index = 0; index < icons_.size(); ++index) {
        auto& icon = icons_[index];
        if (icon.tooltip.empty()) { continue; }
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_SUBCLASS | TTF_TRANSPARENT;
        tool.hwnd = window_;
        tool.uId = static_cast<UINT_PTR>(index + 1);
        tool.rect = icon_client_px_rect(icon);
        tool.hinst = instance_;
        tool.lpszText = icon.tooltip.data();
        if (!SendMessageW(tooltip_window_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool))) {
            clear_icon_tooltips(false);
            log_.write("Icon tooltips unavailable: native tool registration failed.");
            return;
        }
        ++tooltip_tool_count_;
    }
    tooltip_active_ = tooltip_tool_count_ != 0;
    SendMessageW(tooltip_window_, TTM_ACTIVATE, tooltip_active_, 0);
}

// Undo viewport clipping/fitting and DPI scaling; leave orientation applied
// because icon and tab hit bounds are stored in full-view DIPs.
D2D1_POINT_2F Window::Impl::client_px_to_view_dip_point(POINT client) const noexcept
{
    const float scale = 96.0F / static_cast<float>(dpi_) / fit_scale_;
    return D2D1::Point2F(static_cast<float>(client.x + render_offset_px_.x) * scale,
        static_cast<float>(client.y + render_offset_px_.y) * scale);
}

std::optional<std::size_t> Window::Impl::tab_at(POINT client) const noexcept
{
    if (hidden_to_taskbar_ || peek_.state() == launcher::DockState::suppressed || tabs_.empty()) {
        return std::nullopt;
    }
    auto point = client_px_to_view_dip_point(client);
    // Native regions and alpha coverage describe pixels. Test their
    // centers so a one-pixel wall does not fall on a rounded face edge.
    const float half_pixel = 0.5F * 96.0F / static_cast<float>(dpi_) / fit_scale_;
    point.x += half_pixel;
    point.y += half_pixel;
    if (contains(panel_bounds_, point)) { return std::nullopt; }
    const auto hit = [&](std::size_t index) {
        if (index < surfaces_.size() && surfaces_[index].brush) {
            const auto orientation = canvas_to_view_transform();
            auto inverse = orientation;
            inverse.Invert();
            const auto canvas = inverse.TransformPoint(point);
            const auto& outline = surfaces_[index].outline;
            const auto inside = [canvas](std::span<const D2D1_POINT_2F> polygon) {
                bool enclosed = false;
                for (std::size_t edge = 0; edge < polygon.size(); ++edge) {
                    const auto a = polygon[edge];
                    const auto b = polygon[(edge + 1) % polygon.size()];
                    if ((a.y > canvas.y) != (b.y > canvas.y) &&
                            canvas.x < a.x + (canvas.y - a.y) * (b.x - a.x) / (b.y - a.y)) {
                        enclosed = !enclosed;
                    }
                }
                return enclosed;
            };
            if (inside(outline)) { return true; }
            const float thickness = sheet_thickness_dip();
            if (thickness == 0.0F) { return false; }
            float area = 0.0F;
            for (std::size_t edge = 0; edge < outline.size(); ++edge) {
                const auto a = orientation.TransformPoint(outline[edge]);
                const auto b = orientation.TransformPoint(outline[(edge + 1) % outline.size()]);
                area += a.x * b.y - b.x * a.y;
            }
            const auto direction = prism_view_direction();
            const auto extrusion = view_to_canvas_vector(direction.x * thickness, direction.y * thickness);
            for (std::size_t edge = 0; edge < outline.size(); ++edge) {
                const auto a = outline[edge];
                const auto b = outline[(edge + 1) % outline.size()];
                const auto first = orientation.TransformPoint(a);
                const auto last = orientation.TransformPoint(b);
                const float dx = last.x - first.x;
                const float dy = last.y - first.y;
                if ((area > 0.0F ? 1.0F : -1.0F) * (dy * direction.x - dx * direction.y) <=
                        0.001F * std::hypot(dx, dy)) { continue; }
                const std::array<D2D1_POINT_2F, 4> wall{{a, b,
                    D2D1::Point2F(b.x + extrusion.x, b.y + extrusion.y),
                    D2D1::Point2F(a.x + extrusion.x, a.y + extrusion.y)}};
                if (inside(wall)) { return true; }
            }
            return false;
        }
        return false;
    };
    // The foremost painted face owns the click, including outer stems
    // exposed beside partial rows or behind dog-eared corners.
    for (auto entry = tab_draw_order_.rbegin(); entry != tab_draw_order_.rend(); ++entry) {
        if (hit(*entry)) { return *entry; }
    }
    return std::nullopt;
}

bool Window::Impl::select_tab(std::size_t index)
{
    if (index >= configuration_.tabs.size() || hidden_to_taskbar_ || interaction_hold_ || menu_active_ || drag_ ||
            version_gesture_dispatch_ || version_adopting_ ||
            peek_.state() == launcher::DockState::suppressed) {
        return false;
    }
    if (index == active_tab_) {
        return true;
    }
    std::wstring error;
    if (!rebuild_view(runtime_, index, error)) { return false; }
    sync_version_activation();
    log_.write("Tab selected: index=", std::to_string(active_tab_),
        "; name=", configuration_.tabs[active_tab_].name,
        "; icon-count=", std::to_string(icons_.size()), ".");
    return true;
}

bool Window::Impl::blank_panel_point(POINT client) const noexcept
{
    if (peek_.state() != launcher::DockState::expanded) {
        return false;
    }
    const auto point = client_px_to_view_dip_point(client);
    return contains(panel_bounds_, point) && std::none_of(icons_.begin(), icons_.end(),
        [point](const IconVisual& icon) { return contains(icon.bounds, point); });
}

std::optional<std::size_t> Window::Impl::icon_at(POINT client) const noexcept
{
    if (!icon_tooltips_permitted()) { return std::nullopt; }
    const auto point = client_px_to_view_dip_point(client);
    for (std::size_t index = 0; index < icons_.size(); ++index) {
        if (contains(icons_[index].bounds, point)) { return index; }
    }
    return std::nullopt;
}

void Window::Impl::clear_hover() noexcept
{
    const bool changed = hovered_icon_.has_value() || hovered_tab_.has_value();
    hovered_icon_.reset();
    hovered_tab_.reset();
    if (changed && window_) { InvalidateRect(window_, nullptr, FALSE); }
}

void Window::Impl::update_hover(POINT client)
{
    if (hidden_to_taskbar_ || interaction_hold_ || menu_active_ || display_layout_failed_ ||
            arranging_ || motion_active_ || drag_ || peek_.state() == launcher::DockState::suppressed) {
        clear_hover();
        return;
    }
    auto tab = tab_at(client);
    if (tab == active_tab_) { tab.reset(); }
    auto icon = icon_at(client);
    if (icon) {
        const auto& item = configuration_.tabs[active_tab_].items[icons_[*icon].item_index];
        if (!item.launch && !item.shift_launch) { icon.reset(); }
    }
    if (tab != hovered_tab_ || icon != hovered_icon_) {
        hovered_tab_ = tab;
        hovered_icon_ = icon;
        if (icon) { request_item_versions(configuration_.tabs[active_tab_].items[icons_[*icon].item_index]); }
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void Window::Impl::sync_hover()
{
    POINT point{};
    if (GetCursorPos(&point)) {
        const auto owner = WindowFromPoint(point);
        if ((owner == window_ || (owner == tooltip_window_ && tooltip_active_)) &&
                ScreenToClient(window_, &point)) {
            update_hover(point);
            return;
        }
    }
    clear_hover();
}

bool Window::Impl::rebuild_view(const launcher::RuntimeAdjustments& candidate,
    std::size_t selected_tab, std::wstring& error)
{
    if (window_ == nullptr) {
        error = L"The launcher has closed.";
        return false;
    }
    // Candidate layout/drawing may still roll back. Its temporary tab must
    // not start discovery or replace an interaction's adopted presentation.
    struct RebuildHold final {
        bool& value;
        bool previous;
        ~RebuildHold() { value = previous; }
    } hold{version_view_rebuilding_, std::exchange(version_view_rebuilding_, true)};
    clear_icon_tooltips();
    // Keep all resources and geometry belonging to the last working view.
    // A bad composed size or a native drawing failure can then roll back.
    const auto old_runtime = runtime_;
    const auto old_active_tab = active_tab_;
    const std::string operation = selected_tab == old_active_tab
        ? "Adjustment preview" : "Tab selection";
    const auto old_effective = effective_;
    const auto old_format = text_format_;
    const auto old_family = resolved_font_family_;
    const bool old_typographic = typographic_font_family_;
    const bool old_automatic_optical = automatic_optical_size_;
    const std::array<float, 10> old_dimensions{{width_dip_, height_dip_,
        parallel_span_dip_, panel_depth_dip_, tab_depth_dip_, fit_scale_,
        tab_slope_dip_, tab_label_padding_dip_, drawn_icon_size_dip_, icon_gap_dip_}};
    const auto old_panel = panel_bounds_;
    const auto old_placement = placement_;
    auto old_tabs = std::move(tabs_);
    auto old_tab_draw_order = std::move(tab_draw_order_);
    auto old_icons = std::move(icons_);
    try {
        effective_ = launcher::resolve_effective_settings(configuration_, candidate,
            desktop_icons_.size_dip, dpi_);
        runtime_ = candidate;
        active_tab_ = selected_tab;
        create_text_format();
        calculate_layout();
        update_placement(false);
        load_icons();
        if (std::any_of(icons_.begin(), icons_.end(),
                [](const IconVisual& icon) { return !icon.image; })) {
            throw std::runtime_error("An icon and its fallback could not be loaded.");
        }
        discard_device_resources();
        cancel_pointer_tracking();
        apply_state(true);
        HRESULT result = render();
        if (result == D2DERR_RECREATE_TARGET) {
            result = render();
        }
        if (FAILED(result)) {
            log_.result(operation + " drawing failed", result);
            throw std::runtime_error("Windows could not draw the requested sizes.");
        }
        log_.write(operation, ": text-dip=", std::to_string(effective_.text_size_dip),
            "; icon-dip=", std::to_string(effective_.icon_size_dip),
            "; icon-and-edge-gap-px=", std::to_string(effective_.icon_spacing_px), ".");
        return true;
    } catch (const std::exception& failure) {
        error = utf16(failure.what());
        log_.write(operation, " rejected: ", failure.what());
    }
    clear_icon_tooltips();
    discard_device_resources();
    runtime_ = old_runtime;
    active_tab_ = old_active_tab;
    effective_ = old_effective;
    text_format_ = old_format;
    resolved_font_family_ = old_family;
    typographic_font_family_ = old_typographic;
    automatic_optical_size_ = old_automatic_optical;
    width_dip_ = old_dimensions[0];
    height_dip_ = old_dimensions[1];
    parallel_span_dip_ = old_dimensions[2];
    panel_depth_dip_ = old_dimensions[3];
    tab_depth_dip_ = old_dimensions[4];
    fit_scale_ = old_dimensions[5];
    tab_slope_dip_ = old_dimensions[6];
    tab_label_padding_dip_ = old_dimensions[7];
    drawn_icon_size_dip_ = old_dimensions[8];
    icon_gap_dip_ = old_dimensions[9];
    panel_bounds_ = old_panel;
    placement_ = old_placement;
    tabs_ = std::move(old_tabs);
    tab_draw_order_ = std::move(old_tab_draw_order);
    icons_ = std::move(old_icons);
    discard_device_resources();
    if (window_ != nullptr) {
        load_icons(); // Supersede a rejected candidate's size generation.
        apply_state(true);
        InvalidateRect(window_, nullptr, FALSE);
    }
    return false;
}

std::wstring Window::Impl::adjustment_description() const
{
    std::wostringstream text;
    text << std::fixed << std::setprecision(1)
        << L"Text: " << effective_.text_size_dip * 0.75F << L" pt, " << resolved_font_family_
        << L"\r\nIcons: " << effective_.icon_size_dip << L" DIP"
        << L" (desktop: " << desktop_icons_.size_dip << L" DIP)";
    const float drawn_icon_dip = drawn_icon_size_dip_ * fit_scale_;
    if (pixels(drawn_icon_dip, dpi_) < pixels(effective_.icon_size_dip, dpi_)) {
        const double fitted_percent = 100.0 * runtime_.icon_scale * drawn_icon_dip / effective_.icon_size_dip;
        text << L"\r\nIcon scale clamped at " << std::setprecision(fitted_percent < 1.0 ? 2 : 0)
            << fitted_percent << L"% to fit on this monitor.";
    }
    text << L"\r\nIcon/edge spacing: " << effective_.icon_spacing_px << L" px"
        << L"\r\nThickness: " << std::defaultfloat << std::setprecision(6) << effective_.thickness_dip
        << L" DIP; drawn: " << sheet_thickness_pixels() << L" px at "
        << std::lround(static_cast<double>(dpi_) * 100.0 / 96.0) << L"%";
    return text.str();
}

bool Window::Impl::persist_adjustments(const launcher::RuntimeAdjustments& candidate,
    std::wstring& error)
{
    if (window_ == nullptr || smoke_mode_) {
        error = L"The launcher cannot save adjustments in its current state.";
        return false;
    }
    try {
        launcher::save_runtime_adjustments(runtime_path_, candidate, files_);
        log_.write("Runtime adjustments saved.");
        return true;
    } catch (const std::exception& failure) {
        error = utf16(failure.what());
        log_.write("Runtime adjustments could not be saved: ", failure.what());
        return false;
    }
}

void Window::Impl::adjust_sizes()
{
    if (interaction_hold_ || smoke_mode_ || window_ == nullptr) {
        return;
    }
    set_interaction_hold(true);
    launcher::AdjustmentCallbacks callbacks;
    callbacks.preview = [this](const launcher::RuntimeAdjustments& candidate,
        std::wstring& error) { return rebuild_view(candidate, active_tab_, error); };
    callbacks.commit = [this](const launcher::RuntimeAdjustments& candidate,
        std::wstring& error) { return persist_adjustments(candidate, error); };
    callbacks.describe = [this] { return adjustment_description(); };
    callbacks.default_icon_spacing_px = [this] {
        return launcher::resolve_effective_settings(configuration_, {}, desktop_icons_.size_dip,
            dpi_).icon_spacing_px;
    };
    callbacks.default_thickness_dip = [this] { return configuration_.appearance.thickness_dip; };
    callbacks.load_presets = [this] { return launcher::load_adjustment_presets(runtime_path_, files_); };
    callbacks.store_preset = [this](std::u8string_view name, const launcher::RuntimeAdjustments& candidate, std::wstring& error) {
        try {
            auto snapshot = candidate;
            snapshot.edge_position = effective_.edge_position;
            launcher::store_adjustment_preset(runtime_path_, name, snapshot, files_);
            return true;
        } catch (const std::exception& failure) {
            error = utf16(failure.what());
            return false;
        }
    };
    callbacks.dialog_window = [this](HWND dialog) {
        adjustment_dialog_ = dialog;
        if (dialog != nullptr && test_ui_mode_) {
            // Match the main window's opt-in automation visibility while
            // preserving the normal owned-dialog presentation.
            const LONG_PTR style = GetWindowLongPtrW(dialog, GWL_EXSTYLE);
            SetWindowLongPtrW(dialog, GWL_EXSTYLE,
                (style | WS_EX_APPWINDOW) & ~static_cast<LONG_PTR>(WS_EX_TOOLWINDOW));
            SetWindowPos(dialog, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    };
    const INT_PTR result = launcher::show_adjustments_dialog(instance_, window_, runtime_, callbacks);
    if (result == -1) {
        log_.result("Adjustment dialog creation failed", HRESULT_FROM_WIN32(GetLastError()));
    }
    adjustment_dialog_ = nullptr;
    set_interaction_hold(false);
}

void Window::Impl::begin_drag(POINT client)
{
    if (interaction_hold_ || smoke_mode_ || !blank_panel_point(client)) {
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        return;
    }
    const RECT work = monitor_.information.rcWork;
    const int usable_span = vertical()
        ? work.bottom - work.top - (placement_.expanded.bottom - placement_.expanded.top)
        : work.right - work.left - (placement_.expanded.right - placement_.expanded.left);
    drag_ = DragState{runtime_, cursor, effective_.edge_position, std::max(0, usable_span)};
    set_interaction_hold(true);
    // This explicit click starts an interaction, unlike hover. Foreground
    // activation gives native capture its full scope and enables Escape.
    SetForegroundWindow(window_);
    SetFocus(window_);
    SetCapture(window_);
    if (GetCapture() != window_) {
        drag_.reset();
        set_interaction_hold(false);
        return;
    }
    log_.write("Edge drag started.");
}

void Window::Impl::update_drag()
{
    if (!drag_) {
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        return;
    }
    const long delta = vertical() ? cursor.y - drag_->initial_pointer.y
        : cursor.x - drag_->initial_pointer.x;
    const double position = drag_->usable_span == 0 ? drag_->initial_position
        : std::clamp(drag_->initial_position + static_cast<double>(delta) /
            drag_->usable_span, 0.0, 1.0);
    if (position == effective_.edge_position) {
        return;
    }
    runtime_.edge_position = position;
    effective_.edge_position = position;
    update_placement(false, false);
    apply_state(true);
}

void Window::Impl::finish_drag(bool commit)
{
    if (!drag_) {
        return;
    }
    // Clear the state before ReleaseCapture synchronously delivers
    // WM_CAPTURECHANGED, so a successful release cannot cancel itself.
    const auto original = drag_->original;
    drag_.reset();
    if (GetCapture() == window_) {
        ReleaseCapture();
    }
    std::wstring error;
    if (commit && !persist_adjustments(runtime_, error)) {
        commit = false;
    }
    if (!commit) {
        runtime_ = original;
        effective_.edge_position = runtime_.edge_position.value_or(configuration_.dock.position);
        update_placement(false);
        apply_state(true);
    }
    log_.write(commit ? "Edge drag saved." : "Edge drag canceled.");
    if (!error.empty() && window_ != nullptr) {
        MessageBoxW(window_, error.c_str(), L"Launcher", MB_OK | MB_ICONERROR);
    }
    set_interaction_hold(false);
}

} // namespace launcher::app
