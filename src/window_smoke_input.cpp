// Launcher - src/window_smoke_input.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "launcher/hover.hpp"
#include "launcher/png.hpp"
#include "window_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace launcher::app {

HRESULT Window::Impl::verify_icon_tooltips(bool expanded)
{
    const auto fail = [this](const char* message) {
        log_.write(message);
        return E_FAIL;
    };
    if (tooltip_window_ == nullptr) {
        return fail("Smoke icon tooltips failed: native tooltip window unavailable.");
    }
    const auto expected_count = expanded ? std::ranges::count_if(icons_, [this](const IconVisual& icon) {
        const auto rect = tooltip_rect(icon);
        return !icon.tooltip.empty() && !IsRectEmpty(&rect);
    }) : 0;
    const bool expected_active = expanded && expected_count != 0;
    if (!std::cmp_equal(tooltip_tool_count_, expected_count) ||
            SendMessageW(tooltip_window_, TTM_GETTOOLCOUNT, 0, 0) != expected_count ||
            tooltip_active_ != expected_active || (!expected_active && IsWindowVisible(tooltip_window_))) {
        return fail("Smoke icon tooltips failed: tools survived collapse/suppression or did not rebuild.");
    }
    if (!expanded) {
        log_.write("Smoke icon tooltips: inactive tools=0; tooltip hidden.");
        return S_OK;
    }
    const auto style = static_cast<DWORD_PTR>(GetWindowLongPtrW(tooltip_window_, GWL_STYLE));
    const auto extended = static_cast<DWORD_PTR>(GetWindowLongPtrW(tooltip_window_, GWL_EXSTYLE));
    if ((style & TTS_NOPREFIX) == 0 || (extended & WS_EX_NOACTIVATE) == 0 ||
            GetWindow(tooltip_window_, GW_OWNER) != window_ ||
            GetForegroundWindow() == tooltip_window_ || GetFocus() == tooltip_window_ ||
            SendMessageW(tooltip_window_, TTM_GETMAXTIPWIDTH, 0, 0) <= 0 ||
            SendMessageW(tooltip_window_, TTM_GETDELAYTIME, TTDT_INITIAL, 0) !=
                static_cast<LRESULT>(configuration_.appearance.tooltip_delay_ms) ||
            SendMessageW(tooltip_window_, TTM_GETDELAYTIME, TTDT_RESHOW, 0) !=
                static_cast<LRESULT>(configuration_.appearance.tooltip_delay_ms)) {
        return fail("Smoke icon tooltips failed: delay, literal text, wrapping, ownership or activation mismatch.");
    }
    RECT client{};
    if (!GetClientRect(window_, &client)) { return E_FAIL; }
    std::size_t unicode_labels = 0;
    std::size_t literal_ampersands = 0;
    std::size_t long_labels = 0;
    for (std::size_t index = 0; index < icons_.size(); ++index) {
        const auto& icon = icons_[index];
        RECT expected = icon_client_px_rect(icon);
        if (!IntersectRect(&expected, &expected, &client))  continue;
        std::vector<wchar_t> text(icon.tooltip.size() + 1, L'\0');
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.hwnd = window_;
        tool.uId = static_cast<UINT_PTR>(index + 1);
        tool.lpszText = text.data();
        if (icon.tooltip.empty()) {
            TTHITTESTINFOW hit{};
            hit.hwnd = window_;
            hit.pt = {(expected.left + expected.right) / 2, (expected.top + expected.bottom) / 2};
            hit.ti.cbSize = sizeof(hit.ti);
            if (SendMessageW(tooltip_window_, TTM_GETTOOLINFOW, 0, reinterpret_cast<LPARAM>(&tool)) ||
                    SendMessageW(tooltip_window_, TTM_HITTESTW, 0, reinterpret_cast<LPARAM>(&hit))) {
                return fail("Smoke icon tooltips failed: an unnamed icon acquired a tooltip.");
            }
            continue;
        }
        if (!SendMessageW(tooltip_window_, TTM_GETTOOLINFOW, 0, reinterpret_cast<LPARAM>(&tool)) ||
                !EqualRect(&tool.rect, &expected) ||
                (tool.uFlags & (TTF_SUBCLASS | TTF_TRANSPARENT)) != (TTF_SUBCLASS | TTF_TRANSPARENT) ||
                expected.right <= expected.left || expected.bottom <= expected.top ||
                expected.left < client.left || expected.top < client.top ||
                expected.right > client.right || expected.bottom > client.bottom) {
            return fail("Smoke icon tooltips failed: tool flags or rotated physical client bounds differ.");
        }
        tool.lpszText = text.data();
        SendMessageW(tooltip_window_, TTM_GETTEXTW, static_cast<WPARAM>(text.size()),
            reinterpret_cast<LPARAM>(&tool));
        if (std::wstring_view(text.data()) != icon.tooltip) {
            return fail("Smoke icon tooltips failed: complete Unicode label was not retained.");
        }
        TTHITTESTINFOW hit{};
        hit.hwnd = window_;
        hit.pt = {(expected.left + expected.right) / 2, (expected.top + expected.bottom) / 2};
        hit.ti.cbSize = sizeof(hit.ti);
        if (!SendMessageW(tooltip_window_, TTM_HITTESTW, 0, reinterpret_cast<LPARAM>(&hit)) ||
                hit.ti.uId != static_cast<UINT_PTR>(index + 1)) {
            return fail("Smoke icon tooltips failed: native hit test did not match an icon.");
        }
        unicode_labels += std::any_of(icon.label.begin(), icon.label.end(),
            [](wchar_t character) { return character > 127; }) ? 1 : 0;
        literal_ampersands += icon.label.find(L'&') != std::wstring::npos ? 1 : 0;
        long_labels += icon.label.size() > 80 ? 1 : 0;
    }
    // A spacer or an unused cell must not receive its neighbour's label.
    const float step = drawn_icon_size_dip_ + icon_gap_dip_;
    for (std::size_t row = 0; row < layout_.rows; ++row) {
        for (std::size_t column = 0; column < layout_.columns; ++column) {
            const auto point = layout_to_view_dip_point(icon_gap_dip_ + static_cast<float>(column) * step +
                drawn_icon_size_dip_ * 0.5F, tab_depth_dip_ + icon_gap_dip_ +
                static_cast<float>(row) * step + drawn_icon_size_dip_ * 0.5F);
            if (std::any_of(icons_.begin(), icons_.end(),
                    [point](const IconVisual& icon) { return contains(icon.bounds, point); })) { continue; }
            TTHITTESTINFOW hit{};
            hit.hwnd = window_;
            hit.pt = {pixels(point.x, dpi_) - render_offset_px_.x,
                pixels(point.y, dpi_) - render_offset_px_.y};
            hit.ti.cbSize = sizeof(hit.ti);
            if (SendMessageW(tooltip_window_, TTM_HITTESTW, 0, reinterpret_cast<LPARAM>(&hit))) {
                return fail("Smoke icon tooltips failed: a structural or empty cell acquired a label.");
            }
        }
    }
    log_.write("Smoke icon tooltips: tools=", std::to_string(expected_count),
        "; delay-ms=", std::to_string(configuration_.appearance.tooltip_delay_ms),
        "; unicode-labels=", std::to_string(unicode_labels),
        "; literal-ampersands=", std::to_string(literal_ampersands),
        "; long-labels=", std::to_string(long_labels),
        "; native rectangles/text/hit tests verified; no tooltip activation.");
    return S_OK;
}

HRESULT Window::Impl::verify_icon_clicks(bool expanded)
{
    const auto send = [this](UINT message, POINT point, bool shift = false) {
        SendMessageW(window_, message, (message == WM_LBUTTONDOWN ? MK_LBUTTON : 0) | (shift ? MK_SHIFT : 0),
            MAKELPARAM(point.x, point.y));
    };
    const POINT outside{-1, -1};
    for (std::size_t index = 0; index < icons_.size(); ++index) {
        const auto bounds = icon_client_px_rect(icons_[index]);
        const POINT point{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
        if (!drawer_point(point)) {
            if (icon_at(point))  return E_FAIL;
            continue;
        }
        const auto item_index = icons_[index].item_index;
        const auto& item = configuration_.tabs[active_tab_].items[item_index];
        const bool enabled = expanded && item.launch.has_value();
        auto count = smoke_launch_count_;
        send(WM_LBUTTONUP, point); // An unmatched release must do nothing.
        send(WM_LBUTTONDOWN, point);
        if (smoke_launch_count_ != count) { return E_FAIL; }
        send(WM_LBUTTONUP, point);
        if (smoke_launch_count_ != count + (enabled ? 1U : 0U) ||
                (enabled && smoke_last_launch_ != std::pair{active_tab_, item_index})) {
            return E_FAIL;
        }
        count = smoke_launch_count_;
        send(WM_LBUTTONDOWN, point);
        send(WM_LBUTTONUP, outside);
        send(WM_LBUTTONDOWN, point);
        SendMessageW(window_, WM_MOUSELEAVE, 0, 0);
        send(WM_LBUTTONUP, point);
        if (smoke_launch_count_ != count || pressed_icon_ || drag_ ||
                GetCapture() == window_ || GetForegroundWindow() == window_) { return E_FAIL; }
        // The release determines the action, even if Shift changed after
        // the press. Missing actions chirp without falling back.
        for (const bool shift : {false, true}) {
            const auto& action = shift ? item.shift_launch : item.launch;
            count = smoke_launch_count_;
            const auto chirps = smoke_chirp_count_;
            send(WM_LBUTTONDOWN, point, !shift);
            send(WM_LBUTTONUP, point, shift);
            if (smoke_launch_count_ != count + (expanded && action ? 1U : 0U) ||
                    smoke_chirp_count_ != chirps + (expanded && !action ? 1U : 0U) ||
                    (expanded && action && smoke_cached_launch_ != action)) { return E_FAIL; }
        }
        // Inspect the same native menu commands used by right-click.
        const auto menu = CreatePopupMenu();
        if (!menu) { return E_FAIL; }
        append_activation_commands(menu, item, true);
        const int commands = item.launch.has_value() + item.shift_launch.has_value();
        const bool valid_menu = GetMenuItemCount(menu) == commands &&
            (GetMenuState(menu, kIconOpenCommand, MF_BYCOMMAND) != static_cast<UINT>(-1)) == item.launch.has_value() &&
            (GetMenuState(menu, kIconAlternateCommand, MF_BYCOMMAND) != static_cast<UINT>(-1)) == item.shift_launch.has_value();
        DestroyMenu(menu);
        if (!valid_menu) { return E_FAIL; }
        // Menu choices are explicit and do not follow keyboard modifiers.
        count = smoke_launch_count_;
        const auto chirps = smoke_chirp_count_;
        launch_icon(index, {}, true, false, nullptr, nullptr, true);
        if (smoke_launch_count_ != count + (item.shift_launch ? 1U : 0U) ||
                smoke_chirp_count_ != chirps + (item.shift_launch ? 0U : 1U) ||
                (item.shift_launch && smoke_cached_launch_ != item.shift_launch)) { return E_FAIL; }
    }
    log_.write("Smoke icon clicks: page=", std::to_string(active_tab_),
        "; expanded=", (expanded ? "yes" : "no"),
        "; matched releases route configured actions; placeholders, unmatched releases, "
        "outside releases and departed presses are inert; Shift release selects alternate, missing actions chirp; "
        "Open/Alternate menu presence and alternate dispatch verified; no real launches.");
    return S_OK;
}

HRESULT Window::Impl::verify_tab_selection()
{
    const auto saved_controller = peek_;
    const auto saved_tab = active_tab_;
    const auto columns = layout_.columns;
    const auto rows = layout_.rows;
    const auto position = effective_.edge_position;
    const auto client_point = [&](D2D1_POINT_2F point) {
        return POINT{pixels(point.x, dpi_) - render_offset_px_.x,
            pixels(point.y, dpi_) - render_offset_px_.y};
    };
    const auto tab_center = [&](std::size_t index) {
        const auto& bounds = tabs_[index].logical_bounds;
        return client_point(layout_to_view_dip_point((bounds.left + bounds.right) * 0.5F,
            (bounds.top + bounds.bottom) * 0.5F));
    };
    const auto click = [&](std::size_t index) {
        const auto point = tab_center(index);
        SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y));
        SendMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y));
    };
    const auto verify_page = [&](bool expanded) -> HRESULT {
        // Test-only settling includes optional presentation preparation;
        // selecting a collapsed page still does not activate discovery.
        if (!settle_version_discovery()) { return E_FAIL; }
        if (layout_.columns != columns || layout_.rows != rows ||
                effective_.edge_position != position || GetCapture() == window_ ||
                GetForegroundWindow() == window_) {
            log_.write("Smoke page check failed, dock captured=", std::to_string(GetCapture() == window_),
                ", foreground=", std::to_string(GetForegroundWindow() == window_), ".");
            return E_FAIL;
        }
        for (std::size_t index = 0; index < configuration_.tabs.size(); ++index) {
            const auto& tab = configuration_.tabs[index];
            const auto expected = utf16(index == active_tab_ || tab.short_name.empty()
                ? tab.name : tab.short_name);
            if (tabs_[index].label != expected) { return E_FAIL; }
        }
        if (FAILED(verify_tab_stacking())) { return E_FAIL; }
        std::size_t icon_index = 0;
        for (const auto& item : configuration_.tabs[active_tab_].items) {
            if (item.kind != launcher::ItemKind::icon) { continue; }
            if (icon_index >= icons_.size() || icons_[icon_index].source != item.icon_source ||
                    icons_[icon_index].label != resolved_item_label(item)) { return E_FAIL; }
            ++icon_index;
        }
        if (icon_index != icons_.size()) { return E_FAIL; }
        HRESULT result = render();
        if (result == D2DERR_RECREATE_TARGET) { result = render(); }
        if (SUCCEEDED(result) && std::any_of(icons_.begin(), icons_.end(),
                [](const IconVisual& icon) { return !icon.image || !icon.bitmap; })) {
            return E_FAIL;
        }
        if (SUCCEEDED(result)) { result = verify_grid_spacing(); }
        if (SUCCEEDED(result)) { result = verify_grid_screen_order(); }
        if (SUCCEEDED(result)) { result = verify_tab_metrics(); }
        if (SUCCEEDED(result)) { result = verify_icon_tooltips(expanded); }
        if (SUCCEEDED(result)) { result = verify_icon_clicks(expanded); }
        if (SUCCEEDED(result) && !verify_native_state(expanded
                ? launcher::DockState::expanded : launcher::DockState::collapsed)) {
            return E_FAIL;
        }
        return result;
    };
    HRESULT result = S_OK;
    for (const bool expanded : {true, false}) {
        peek_ = launcher::PeekController(true);
        peek_.set_menu_open(expanded);
        apply_state(true);
        for (std::size_t index = 0; index < configuration_.tabs.size(); ++index) {
            const auto center = tab_center(index);
            if (!drawer_point(center)) {
                if (tab_at(center))  return E_FAIL;
                // All pages are reachable when expanded. A retracted drawer
                // offers only the visible part of the strip for direct clicks.
                if (!expanded)  continue;
                RECT client{};
                if (!GetClientRect(window_, &client))  return E_FAIL;
                placement_.scroll_by(center.x - client.right / 2, center.y - client.bottom / 2);
                apply_state(true);
                if (!drawer_point(tab_center(index)))  return E_FAIL;
            }
            click(index);
            if (active_tab_ != index || FAILED(result = verify_page(expanded))) {
                result = E_FAIL;
                break;
            }
            const auto old_placement = placement_;
            const auto* old_icons = icons_.data();
            const auto* old_target = drawing_target_.Get();
            click(index);
            if (active_tab_ != index || icons_.data() != old_icons || drawing_target_.Get() != old_target ||
                    placement_.expanded != old_placement.expanded ||
                    placement_.collapsed_tabs != old_placement.collapsed_tabs) {
                result = E_FAIL;
                break;
            }
            // Use the leftmost face in the outermost row: neighbouring
            // overlaps can legitimately fill another tab's sloped cutout.
            const auto& outer = *std::min_element(tabs_.begin(), tabs_.end(),
                [](const TabVisual& first, const TabVisual& second) {
                    return first.row != second.row ? first.row < second.row :
                        first.logical_bounds.left < second.logical_bounds.left;
                });
            const auto& first = outer.logical_bounds;
            const float slope = std::min(tab_slope_dip_,
                (first.right - first.left) * 0.5F);
            // Stay inside the rectangular bounds while outside the slope.
            // An exact corner can be excluded by rectangle hit testing alone.
            // Skip only when this cutout is too small to sample
            // reliably with native integer mouse coordinates.
            if (slope * static_cast<float>(dpi_) / 96.0F >= 4.0F) {
                const auto corner = client_point(layout_to_view_dip_point(first.left + slope * 0.25F,
                    first.top + (first.bottom - first.top) * 0.25F));
                if (!drawer_point(corner))  continue;
                bool gap = true;
                if (window_bitmap_) {
                    // An extruded wall can fill the former flat-face cutout.
                    // A truly transparent pixel must still reject a tab hit.
                    WICRect sample{corner.x, corner.y, 1, 1};
                    std::array<BYTE, 4> pixel{};
                    if (FAILED(window_bitmap_->CopyPixels(&sample, 4, 4, pixel.data()))) { return E_FAIL; }
                    gap = pixel[3] == 0;
                }
                if (!contains(outer.bounds, client_px_to_view_dip_point(corner)) || (gap && tab_at(corner))) {
                    result = E_FAIL;
                    break;
                }
            }
        }
        if (FAILED(result)) { break; }
    }
    if (SUCCEEDED(result)) {
        // Adjustment success and failure must retain the page and its tools.
        std::wstring error;
        const auto selected = active_tab_;
        if (!rebuild_view(runtime_, selected, error)) { result = E_FAIL; }
        auto invalid = runtime_;
        invalid.text_scale = 0.0;
        if (SUCCEEDED(result) && (rebuild_view(invalid, selected, error) ||
                active_tab_ != selected || FAILED(verify_page(false)))) { result = E_FAIL; }
        if (select_tab(configuration_.tabs.size())) { result = E_FAIL; }
    }
    select_tab(saved_tab);
    peek_ = saved_controller;
    apply_state(true);
    if (SUCCEEDED(result)) {
        log_.write("Smoke tab selection: pages=", std::to_string(configuration_.tabs.size()),
            "; expanded/collapsed clicks, full/short names, selected icons/tooltips, "
            "shared grid, active-row adjacency, long stems/overlaps, no-op clicks, "
            "sloped corners, preview rollback and no activation verified.");
    } else {
        log_.write("Smoke tab selection failed: selected page, native geometry, resources or hit testing differ.");
    }
    return result;
}

HRESULT Window::Impl::verify_tab_gap_hover()
{
    if (configuration_.tabs.size() < 3) {
        log_.write("Smoke tab gap hover: skipped; fewer than three pages.");
        return S_OK;
    }
    const auto saved_controller = peek_;
    const auto saved_tab = active_tab_;
    const bool required_sample = configuration_.tabs.size() == 4 &&
        ((configuration_.tabs[0].name == u8"General" &&
          configuration_.tabs[1].name == u8"Documents and References" &&
          configuration_.tabs[2].name == u8"Links") ||
         (configuration_.tabs[0].name == u8"General utilities" &&
          configuration_.tabs[1].name == u8"Documents and reference material" &&
          configuration_.tabs[2].name == u8"An empty page"));
    const auto verify = [&]() -> HRESULT {
        struct Region final {
            HRGN value = CreateRectRgn(0, 0, 0, 0);
            ~Region() { if (value) { DeleteObject(value); } }
        } before_region, after_region;
        if (!before_region.value || !after_region.value) { return E_FAIL; }
        peek_ = launcher::PeekController(true);
        peek_.pointer_changed(true);
        peek_.timer_elapsed();
        apply_state(true);
        if (!select_tab(1)) { return E_FAIL; }
        RECT before{};
        if (!GetWindowRect(window_, &before) ||
                GetWindowRgn(window_, before_region.value) == ERROR) { return E_FAIL; }
        if (!select_tab(2)) { return E_FAIL; }
        RECT after{};
        RECT common{};
        if (!GetWindowRect(window_, &after) ||
                GetWindowRgn(window_, after_region.value) == ERROR) { return E_FAIL; }
        std::optional<POINT> gap;
        if (IntersectRect(&common, &before, &after)) {
            // Find an actual native pixel lost when the former active tab
            // shrinks/reflows, while remaining inside both window frames.
            // This avoids assumptions about fonts, DPI or orientation.
            for (LONG y = common.top; y < common.bottom && !gap; ++y) {
                for (LONG x = common.left; x < common.right; ++x) {
                    if (PtInRegion(before_region.value, x - before.left, y - before.top) &&
                            !PtInRegion(after_region.value, x - after.left, y - after.top)) {
                        gap = POINT{x, y};
                        break;
                    }
                }
            }
        }
        if (!gap) {
            log_.write(required_sample
                ? "Smoke tab gap hover failed: the sample did not exercise a shrinking-tab gap."
                : "Smoke tab gap hover: skipped; this page transition creates no native gap.");
            return required_sample ? E_FAIL : S_OK;
        }
        // Inject geometry, never the desktop cursor. Hidden smoke windows
        // cannot use the production visibility/WindowFromPoint wrapper.
        const bool gap_inside = pointer_inside_at(*gap, nullptr);
        peek_.pointer_changed(gap_inside);
        peek_.timer_elapsed();
        if (!gap_inside || peek_.state() != launcher::DockState::expanded ||
                peek_.pending() != launcher::Pending::none) {
            log_.write("Smoke tab gap hover failed: expanded native gap scheduled hiding.");
            return E_FAIL;
        }
        const POINT outside{after.right, after.top + (after.bottom - after.top) / 2};
        const bool outside_inside = pointer_inside_at(outside, nullptr);
        peek_.pointer_changed(outside_inside);
        if (outside_inside || peek_.pending() != launcher::Pending::hide) {
            log_.write("Smoke tab gap hover failed: point outside expanded frame did not schedule hiding.");
            return E_FAIL;
        }
        peek_.timer_elapsed();
        apply_state(true);
        RECT collapsed{};
        if (peek_.state() != launcher::DockState::collapsed ||
                !GetWindowRect(window_, &collapsed) ||
                GetWindowRgn(window_, after_region.value) == ERROR) {
            log_.write("Smoke tab gap hover failed: hide expiry did not produce collapsed native geometry.");
            return E_FAIL;
        }
        // Collapse repositions the strip. Probe its current native region,
        // rather than reusing an expanded screen coordinate.
        std::optional<POINT> collapsed_gap;
        for (LONG y = collapsed.top; y < collapsed.bottom && !collapsed_gap; ++y) {
            for (LONG x = collapsed.left; x < collapsed.right; ++x) {
                if (!PtInRegion(after_region.value, x - collapsed.left, y - collapsed.top)) {
                    collapsed_gap = POINT{x, y};
                    break;
                }
            }
        }
        if (!collapsed_gap) {
            log_.write("Smoke tab gap hover failed: collapsed strip provided no transparent native sample.");
            return E_FAIL;
        }
        const bool collapsed_inside = pointer_inside_at(*collapsed_gap, nullptr);
        peek_.pointer_changed(collapsed_inside);
        peek_.timer_elapsed();
        if (collapsed_inside || peek_.state() != launcher::DockState::collapsed ||
                peek_.pending() != launcher::Pending::none) {
            log_.write("Smoke tab gap hover failed: transparent collapsed pixel scheduled revealing.");
            return E_FAIL;
        }
        log_.write("Smoke tab gap hover: sample=1; page 1->2 native gap retains expanded hover, "
            "real exit schedules hide, and collapsed gaps do not reveal; desktop cursor unchanged.");
        return S_OK;
    };
    HRESULT result = verify();
    if (!select_tab(saved_tab)) { result = E_FAIL; }
    peek_ = saved_controller;
    apply_state(true);
    if (FAILED(result)) {
        log_.write("Smoke tab gap hover failed: native geometry or delayed hide/reveal ownership differs.");
    }
    return result;
}

HRESULT Window::Impl::verify_tab_stacking()
{
    const auto innermost_row = std::max_element(tabs_.begin(), tabs_.end(),
        [](const TabVisual& first, const TabVisual& second) { return first.row < second.row; })->row;
    if (tabs_[active_tab_].row != innermost_row ||
            std::abs(tabs_[active_tab_].logical_bounds.bottom - tab_depth_dip_) > 0.001F ||
            tab_draw_order_.size() != tabs_.size() || tab_draw_order_.back() != active_tab_) {
        log_.write("Smoke stacked tabs failed: selected row is not adjacent to the panel.");
        return E_FAIL;
    }
    for (auto i = 1uz; i < tab_draw_order_.size(); ++i) {
        const auto previous = tab_draw_order_[i - 1];
        const auto current = tab_draw_order_[i];
        if (tabs_[previous].row == tabs_[current].row && current != active_tab_ &&
                (previous > current) != configuration_.appearance.reverse_stacking_order) {
            log_.write("Smoke stacked tabs failed: wrong overlap within a row.");
            return E_FAIL;
        }
    }
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (!region || GetWindowRgn(window_, region) == ERROR) {
        if (region) { DeleteObject(region); }
        return E_FAIL;
    }
    // Probe the native region and click ownership in the short heads and
    // down the long bodies. Reference ownership follows row depth, then
    // selected page, then the configured overlap within the row.
    std::size_t exposed_stems = 0;
    bool valid = true;
    for (std::size_t index = 0; index < tabs_.size() && valid; ++index) {
        const auto& bounds = tabs_[index].logical_bounds;
        for (const float fraction : {0.1F, 0.5F, 0.9F}) {
            const float parallel = bounds.left + (bounds.right - bounds.left) * fraction;
            for (const float depth : {(bounds.top + bounds.bottom) * 0.5F,
                    (bounds.bottom + tab_depth_dip_) * 0.5F}) {
                const auto physical = layout_to_view_dip_point(parallel, depth);
                const POINT client{pixels(physical.x, dpi_) - render_offset_px_.x,
                    pixels(physical.y, dpi_) - render_offset_px_.y};
                if (!drawer_point(client)) {
                    if (tab_at(client))  valid = false;
                    continue;
                }
                // Convert the rounded native mouse coordinate back into
                // logical space before computing reference ownership.
                D2D1::Matrix3x2F inverse = canvas_to_view_transform();
                inverse.Invert();
                const auto canvas = inverse.TransformPoint(client_px_to_view_dip_point(client));
                const auto logical = tabs_above_page()
                    ? canvas : D2D1::Point2F(canvas.x, panel_depth_dip_ + tab_depth_dip_ - canvas.y);
                std::optional<std::size_t> expected;
                bool near_boundary = false;
                const float wall_allowance = static_cast<float>(sheet_thickness_pixels()) * 1.5F;
                const float tolerance = (1.5F + wall_allowance) * 96.0F / static_cast<float>(dpi_);
                for (std::size_t candidate = 0; candidate < tabs_.size(); ++candidate) {
                    const auto& head = tabs_[candidate].logical_bounds;
                    const float slope = std::min(tab_slope_dip_, (head.right - head.left) * 0.5F);
                    const float inset = slope * std::clamp((head.bottom - logical.y) /
                        (head.bottom - head.top), 0.0F, 1.0F);
                    const float left = head.left + inset;
                    const float right = head.right - inset;
                    if (logical.y >= head.top - tolerance && logical.y <= tab_depth_dip_ + tolerance &&
                            logical.x >= left - tolerance && logical.x <= right + tolerance &&
                            (std::abs(logical.x - left) < tolerance ||
                             std::abs(logical.x - right) < tolerance ||
                             std::abs(logical.y - head.top) < tolerance ||
                             std::abs(logical.y - tab_depth_dip_) < tolerance)) {
                        near_boundary = true;
                    }
                    if (logical.y < head.top || logical.y >= tab_depth_dip_ ||
                            logical.x < left || logical.x >= right) { continue; }
                    if (!expected || tabs_[candidate].row > tabs_[*expected].row ||
                            (tabs_[candidate].row == tabs_[*expected].row &&
                             (candidate == active_tab_ || (*expected != active_tab_ &&
                                (configuration_.appearance.reverse_stacking_order
                                    ? candidate < *expected : candidate > *expected))))) {
                        expected = candidate;
                    }
                }
                // Raster rounding at an outline is deliberately excluded.
                if (near_boundary) { continue; }
                const auto actual = tab_at(client);
                const bool visible = PtInRegion(region, client.x, client.y) != FALSE;
                if (actual != expected || (expected && !visible)) {
                    valid = false;
                    break;
                }
                if (expected == index && logical.y > bounds.bottom + tolerance) { ++exposed_stems; }
            }
            if (!valid) { break; }
        }
    }
    DeleteObject(region);
    if (!valid) {
        log_.write("Smoke stacked tabs failed: visible head/stem overlap and native click region differ.");
        return E_FAIL;
    }
    log_.write("Smoke stacked tabs: rows=", std::to_string(innermost_row + 1),
        "; active-row=", std::to_string(tabs_[active_tab_].row),
        "; exposed-stem-samples=", std::to_string(exposed_stems),
        "; head/stem ownership and native regions verified.");
    return S_OK;
}

HRESULT Window::Impl::verify_hover(bool expanded)
{
    // Earlier page changes may still have optional image work.
    // A hover test starts after preparation, so pointer motion is the only
    // change whose drawing/cache effects are being measured here.
    if (!settle_version_discovery()) { return E_FAIL; }
    const auto fail = [this](const char* message) { log_.write(message); clear_hover(); return E_FAIL; };
    const auto client = [this](float x, float y) {
        return POINT{pixels(x, dpi_) - render_offset_px_.x,
            pixels(y, dpi_) - render_offset_px_.y};
    };
    const auto move = [this](POINT point) {
        SendMessageW(window_, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
    };
    const auto pixel = [this](POINT point, std::array<BYTE, 4>& value) {
        const WICRect rectangle{point.x, point.y, 1, 1};
        return window_bitmap_->CopyPixels(&rectangle, 4, 4, value.data());
    };
    const auto hover_bgra = [this]() -> std::array<BYTE, 4> {
        const auto rgb = configuration_.tabs[active_tab_].colors.page.hover;
        return {static_cast<BYTE>(rgb), static_cast<BYTE>(rgb >> 8), static_cast<BYTE>(rgb >> 16), 255};
    };
    // Optional artifact output for visual inspection; ordinary smoke runs
    // neither export files nor write to the desktop user's Pictures folder.
    const auto export_frame = [this, expanded](const wchar_t* name) -> HRESULT {
        if (!expanded) { return S_OK; }
        std::array<wchar_t, MAX_PATH> directory{};
        const auto length = GetEnvironmentVariableW(L"LAUNCHER_HOVER_SMOKE_DIR", directory.data(),
            static_cast<DWORD>(directory.size()));
        if (!length) { return S_OK; }
        if (length >= directory.size()) { return E_INVALIDARG; }
        return launcher::write_png(wic_factory_.Get(), window_bitmap_.Get(),
            std::filesystem::path(directory.data()) / name, dpi_, files_);
    };
    clear_hover();
    HRESULT result = render();
    if (FAILED(result)) { return result; }
    const auto builds = surface_builds_;
    bool version_hover_exported = false;
    for (std::size_t index = 0; expanded && index < icons_.size(); ++index) {
        const auto& icon = icons_[index];
        const auto& bounds = icon.bounds;
        const auto& item = configuration_.tabs[active_tab_].items[icon.item_index];
        const bool launchable = item.launch || item.shift_launch;
        auto* image = icon.image.Get();
        auto* bitmap = icon.bitmap.Get();
        const auto center = client((bounds.left + bounds.right) * 0.5F, (bounds.top + bounds.bottom) * 0.5F);
        const auto gap = client(bounds.left - icon_gap_dip_ * 0.25F, (bounds.top + bounds.bottom) * 0.5F);
        const float padding = launcher::icon_hover_padding_px(effective_.icon_gap_px) *
            96.0F / static_cast<float>(dpi_);
        const auto frame_pixel = client(bounds.left - padding, (bounds.top + bounds.bottom) * 0.5F);
        RECT viewport{};
        GetClientRect(window_, &viewport);
        if (!PtInRect(&viewport, center) || !PtInRect(&viewport, frame_pixel) ||
                scroll_at(center) || scroll_at(frame_pixel) || scroll_at(gap))  continue;
        const bool test_gap = effective_.icon_gap_px >= 4;
        std::array<BYTE, 4> before{}, during{}, after{};
        if (test_gap && FAILED(pixel(frame_pixel, before))) { return E_FAIL; }
        move(center);
        if (hovered_icon_ != (launchable ? std::optional(index) : std::nullopt) || hovered_tab_) {
            return fail("Smoke hover failed: launchable or decorative cell mismatch.");
        }
        result = render();
        if (FAILED(result)) { return result; }
        if (launchable) {
            if (test_gap) {
                if (FAILED(pixel(frame_pixel, during)) || during != hover_bgra()) {
                    return fail("Smoke hover failed: palette color did not reach the requested frame width.");
                }
            }
            if (index == 0 && FAILED(export_frame(L"icon-hover.png"))) { return E_FAIL; }
            if (icon.versions.multiple() && !version_hover_exported) {
                if (FAILED(export_frame(L"version-choices-hover.png"))) { return E_FAIL; }
                version_hover_exported = true;
            }
        }
        if (test_gap) {
            move(gap);
            if (hovered_icon_ || hovered_tab_ || icon_at(gap) || !blank_panel_point(gap)) {
                return fail("Smoke hover failed: gap acquired an icon action or lost page context.");
            }
            if (FAILED(render()) || FAILED(pixel(frame_pixel, after)) || before != after) {
                return fail("Smoke hover failed: leaving the cell did not restore the background.");
            }
        }
        if (icon.image.Get() != image || icon.bitmap.Get() != bitmap || surface_builds_ != builds) {
            return fail("Smoke hover failed: pointer movement rebuilt image or gradient resources.");
        }
    }
    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        const auto& bounds = tabs_[index].logical_bounds;
        const auto point = layout_to_view_dip_point((bounds.left + bounds.right) * 0.5F,
            (bounds.top + bounds.bottom) * 0.5F);
        const auto hit = client(point.x, point.y);
        if (!drawer_point(hit))  continue;
        move(hit);
        auto expected_tab = tab_at(hit);
        if (expected_tab == active_tab_) { expected_tab.reset(); }
        if (hovered_tab_ != expected_tab || hovered_icon_) {
            return fail("Smoke hover failed: tab hover differed from visible foreground hit testing.");
        }
        if (FAILED(render())) { return E_FAIL; }
        if (index == active_tab_ && FAILED(export_frame(L"active-tab.png"))) { return E_FAIL; }
        if (index == 1 && FAILED(export_frame(L"tab-hover.png"))) { return E_FAIL; }
    }
    menu_active_ = true;
    update_hover(POINT{});
    menu_active_ = false;
    if (hovered_icon_ || hovered_tab_) { return fail("Smoke hover failed: context menu retained a highlight."); }
    const auto source = std::find_if(icons_.begin(), icons_.end(), [&](const auto& icon) {
        const auto& item = configuration_.tabs[active_tab_].items[icon.item_index];
        if (!item.launch && !item.shift_launch)  return false;
        const auto& b = icon.bounds;
        const auto padding = launcher::icon_hover_padding_px(effective_.icon_gap_px) * 96.0F / static_cast<float>(dpi_);
        return drawer_point(client((b.left + b.right) * 0.5F, (b.top + b.bottom) * 0.5F)) &&
            drawer_point(client(b.left - padding, (b.top + b.bottom) * 0.5F));
    });
    if (expanded && source != icons_.end()) {
        const auto index = static_cast<std::size_t>(source - icons_.begin());
        menu_icon_ = index;
        menu_active_ = true;
        clear_icon_tooltips();
        update_hover(POINT{});
        sync_hover();
        const bool retained = !hovered_icon_ && !hovered_tab_ && highlighted_icon() == index;
        result = render();
        if (SUCCEEDED(result) && effective_.icon_gap_px >= 4) {
            const float padding = launcher::icon_hover_padding_px(effective_.icon_gap_px) *
                96.0F / static_cast<float>(dpi_);
            const auto point = client(source->bounds.left - padding, (source->bounds.top + source->bounds.bottom) * 0.5F);
            std::array<BYTE, 4> actual{};
            if (FAILED(pixel(point, actual)) || actual != hover_bgra()) { result = E_FAIL; }
        }
        if (SUCCEEDED(result)) { result = export_frame(L"icon-menu-highlight.png"); }
        menu_icon_.reset();
        menu_active_ = false;
        sync_icon_tooltips();
        if (!retained || highlighted_icon() || FAILED(result)) {
            return fail("Smoke hover failed: icon menu lost its source highlight or retained it after dismissal.");
        }
    }
    if (surface_builds_ != builds) { return fail("Smoke hover failed: tab hover rebuilt gradient resources."); }
    result = render();
    if (SUCCEEDED(result)) { result = export_frame(L"normal.png"); }
    log_.write("Smoke hover passed: launchable/decorative cells, pixel-sized frame, unchanged gap/page hit tests, "
        "inactive tab faces, neutral active tab, menu source highlight retention/dismissal, cached icons/gradients; no activation or real launch.");
    return result;
}

} // namespace launcher::app
