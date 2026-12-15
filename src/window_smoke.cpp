// Launcher - src/window_smoke.cpp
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
#include "launcher/popup_menu.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher_resource.h"
#include "adjustments_resource.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace launcher::app {

namespace {

// Used only by --smoke-test. Inspect the face chosen by actual text layout,
// rather than merely trusting the requested format's automatic-axis flag.
class FontAxisInspector final : public IDWriteTextRenderer {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** value) override
    {
        if (value == nullptr) { return E_POINTER; }
        *value = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteTextRenderer) ||
                id == __uuidof(IDWritePixelSnapping)) {
            *value = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (remaining == 0) { delete this; }
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override
    {
        if (disabled == nullptr) { return E_POINTER; }
        *disabled = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override
    {
        if (transform == nullptr) { return E_POINTER; }
        *transform = {1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* scale) override
    {
        if (scale == nullptr) { return E_POINTER; }
        *scale = 1.0F;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT, FLOAT, DWRITE_MEASURING_MODE,
        const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override
    {
        if (run == nullptr || run->fontFace == nullptr) { return E_POINTER; }
        if (examined_) { return S_OK; }
        examined_ = true;
        ComPtr<IDWriteFontFace5> face;
        if (FAILED(run->fontFace->QueryInterface(IID_PPV_ARGS(face.GetAddressOf())))) {
            return S_OK; // Optional on older Windows 10.
        }
        std::array<DWRITE_FONT_AXIS_VALUE, 32> axes{};
        const UINT32 count = face->GetFontAxisValueCount();
        if (count == 0 || count > axes.size()) { return S_OK; }
        HRESULT result = face->GetFontAxisValues(axes.data(), count);
        if (FAILED(result)) { return result; }
        for (UINT32 index = 0; index < count; ++index) {
            if (axes[index].axisTag == DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE) {
                optical_size = axes[index].value;
            }
            if (axes[index].axisTag == DWRITE_FONT_AXIS_TAG_WEIGHT) {
                weight = axes[index].value;
            }
        }
        ComPtr<IDWriteFontResource> resource;
        result = face->GetFontResource(resource.GetAddressOf());
        if (FAILED(result)) { return result; }
        std::array<DWRITE_FONT_AXIS_RANGE, 32> ranges{};
        const UINT32 range_count = resource->GetFontAxisCount();
        if (range_count > ranges.size()) { return S_OK; }
        result = resource->GetFontAxisRanges(ranges.data(), range_count);
        if (FAILED(result)) { return result; }
        for (UINT32 index = 0; index < range_count; ++index) {
            if (ranges[index].axisTag == DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE) {
                optical_range = ranges[index];
            }
            if (ranges[index].axisTag == DWRITE_FONT_AXIS_TAG_WEIGHT) {
                weight_range = ranges[index];
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT,
        const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT,
        const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT,
        IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }

    std::optional<float> optical_size;
    std::optional<float> weight;
    std::optional<DWRITE_FONT_AXIS_RANGE> optical_range;
    std::optional<DWRITE_FONT_AXIS_RANGE> weight_range;

private:
    virtual ~FontAxisInspector() = default;
    LONG references_ = 1;
    bool examined_ = false;
};

} // namespace

HRESULT Window::Impl::smoke_test()
{
    const auto saved_controller = peek_;
    peek_ = launcher::PeekController(true);
    peek_.set_menu_open(true);
    apply_state(true);
    if (!settle_version_discovery()) { return E_FAIL; }
    if (!verify_native_state(launcher::DockState::expanded)) {
        return E_FAIL;
    }
    HRESULT result = render();
    if (result == D2DERR_RECREATE_TARGET) {
        result = render();
    }
    if (SUCCEEDED(result) && std::any_of(icons_.begin(), icons_.end(),
            [](const IconVisual& icon) { return !icon.image || !icon.bitmap; })) {
        log_.write("Smoke test failed: an icon and its fallback could not be drawn.");
        result = E_FAIL;
    }
    if (SUCCEEDED(result)) {
        result = verify_font_axes();
    }
    if (SUCCEEDED(result)) { result = verify_window_icons(); }
    if (SUCCEEDED(result)) { result = verify_surface_cache(); }
    if (SUCCEEDED(result)) { result = verify_snapshot_copy(); }
    if (SUCCEEDED(result)) { result = verify_scrolling(); }
    if (SUCCEEDED(result)) {
        result = verify_tab_metrics();
    }
    if (SUCCEEDED(result)) {
        result = verify_grid_spacing();
    }
    if (SUCCEEDED(result)) {
        result = verify_grid_screen_order();
    }
    if (SUCCEEDED(result)) {
        result = verify_icon_tooltips(true);
    }
    if (SUCCEEDED(result)) { result = verify_hover(); }
    if (SUCCEEDED(result)) { result = verify_installed_versions(); }
    if (SUCCEEDED(result)) { result = verify_version_discovery(); }
    if (SUCCEEDED(result)) { result = verify_item_presentations(); }
    if (SUCCEEDED(result)) { result = verify_pending_overlay(); }
    if (SUCCEEDED(result)) { result = verify_version_menu_pagination(); }
    if (SUCCEEDED(result)) {
        result = verify_tab_selection();
    }
    if (SUCCEEDED(result)) {
        result = verify_tab_gap_hover();
    }
    if (SUCCEEDED(result)) {
        peek_.set_menu_open(false);
        peek_.pointer_changed(false);
        peek_.timer_elapsed();
        apply_state();
        if (!verify_native_state(launcher::DockState::collapsed)) {
            result = E_FAIL;
        }
        if (SUCCEEDED(result)) { result = verify_icon_tooltips(false); }
        if (SUCCEEDED(result)) { result = verify_hover(false); }
    }
    if (SUCCEEDED(result)) {
        result = render();
        peek_.set_suppressed(true);
        apply_state();
        if (!verify_native_state(launcher::DockState::suppressed)) {
            result = E_FAIL;
        }
        if (SUCCEEDED(result)) { result = verify_icon_tooltips(false); }
    }
    if (SUCCEEDED(result)) {
        peek_.set_suppressed(false);
        apply_state();
        if (!verify_native_state(launcher::DockState::collapsed) ||
            GetForegroundWindow() == window_) {
            result = E_FAIL;
        }
    }
    if (SUCCEEDED(result)) { result = verify_dock_motion(); }
    if (SUCCEEDED(result)) { result = verify_drawing_recovery(); }
    // EndDialog can activate its owner. Exercise all of the non-activating
    // mouse and drawing paths before opening the modal adjustments dialog.
    if (SUCCEEDED(result)) {
        peek_.set_menu_open(true);
        apply_state(true);
        result = verify_thickness_dialog();
        peek_.set_menu_open(false);
        apply_state(true);
    }
    if (SUCCEEDED(result)) { result = verify_taskbar_hide(); }
    if (SUCCEEDED(result)) { result = verify_display_refresh(); }
    peek_ = saved_controller;
    apply_state(true);
    if (GetForegroundWindow() != initial_foreground_) {
        log_.write("Smoke test: foreground changed during testing.");
    }
    if (SUCCEEDED(result)) {
        log_.write("Smoke test passed: graphics/icons/font axes/tab metrics/pixel spacing/icon label tooltips/tab selection, native expanded/collapsed clips, "
            "selected monitor/DPI, suppression/restoration, drawing recovery, taskbar Hide/restore, no activation on tab or icon clicks.");
    } else {
        log_.result("Smoke test draw failed", result);
    }
    return result;
}

HRESULT Window::Impl::verify_scrolling()
{
    if (pixels(drawn_icon_size_dip_, dpi_) != std::max(1, pixels(effective_.icon_size_dip, dpi_))) {
        log_.write("Smoke scroll failed: icon size changed to fit the window.");
        return E_FAIL;
    }
    if (placement_.limit == PixelOffset{})  return S_OK;
    const auto original = placement_;
    const auto launches = smoke_launch_count_;
    const auto chirps = smoke_chirp_count_;
    const auto tab = active_tab_;
    const auto frame = window_bitmap_;
    const auto fail = [this](const char* detail) {
        log_.write("Smoke scroll failed: ", detail);
        return E_FAIL;
    };
    const auto click = [&](POINT pt) {
        SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
        SendMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    };
    const auto red = [&](LONG x, LONG y) {
        std::array<BYTE, 4> pixel{};
        WICRect sample{x, y, 1, 1};
        return SUCCEEDED(window_bitmap_->CopyPixels(&sample, 4, 4, pixel.data())) &&
            pixel == std::array<BYTE, 4>{0x25, 0x1A, 0xD5, 255};
    };
    int moves = 0;
    const auto controls = scroll_controls();
    for (const auto& control : controls) {
        const auto& bar = control.bar;
        if (IsRectEmpty(&bar))  continue;
        const auto& button = control.button;
        const POINT center{(button.left + button.right) / 2, (button.top + button.bottom) / 2};
        if (!red(bar.left, bar.top) || !red(bar.right - 1, bar.bottom - 1) ||
                scroll_at(center) != control.edge || icon_at(center) || tab_at(center) ||
                blank_panel_point(center))  return fail("stripe endpoints or control ownership");
        const auto before = placement_.origin;
        const auto previous = render_offset_px_;
        click(center);
        const auto dx = placement_.origin.x - before.x, dy = placement_.origin.y - before.y;
        const bool horizontal = control.edge == Edge::left || control.edge == Edge::right;
        const bool forwards = control.edge == Edge::right || control.edge == Edge::bottom;
        const auto extent = horizontal ? original.expanded.right - original.expanded.left :
            original.expanded.bottom - original.expanded.top;
        const auto start = horizontal ? before.x : before.y;
        const auto limit = horizontal ? original.limit.x : original.limit.y;
        const int step = pixels(drawn_icon_size_dip_, dpi_) + effective_.icon_gap_px;
        const auto moved = (horizontal ? dx : dy) * (forwards ? 1 : -1);
        const auto remaining = forwards ? limit - start : start;
        if ((horizontal ? dy : dx) != 0 || moved <= 0 || moved > step ||
                (step + pixels(48, dpi_) <= extent && moved != std::min(step, remaining)) ||
                render_offset_px_.x - previous.x != dx ||
                render_offset_px_.y - previous.y != dy || frame.Get() != window_bitmap_.Get() ||
                !verify_native_state(DockState::expanded) || FAILED(verify_icon_tooltips(true))) {
            return fail("button did not translate the existing viewport and tooltip rectangles");
        }
        ++moves;
    }
    if (!moves || launches != smoke_launch_count_ || chirps != smoke_chirp_count_ ||
            active_tab_ != tab || pressed_icon_ || drag_)  return fail("unexpected action");
    // Visit the opposite corner directly, including the unlabelled stretch
    // beyond the final tab. Retraction must restore a reachable tab head.
    placement_.origin = {placement_.limit.x - original.origin.x, placement_.limit.y - original.origin.y};
    position_dock_frame(1);
    const auto expanded = peek_;
    peek_ = PeekController(true);
    apply_state(true);
    const auto& head = tabs_[tab].logical_bounds;
    const auto point = layout_to_view_dip_point((head.left + head.right) / 2, (head.top + head.bottom) / 2);
    const POINT handle{pixels(point.x, dpi_) - render_offset_px_.x, pixels(point.y, dpi_) - render_offset_px_.y};
    RECT client{};
    if (!GetClientRect(window_, &client) || !PtInRect(&client, handle) || tab_at(handle) != tab ||
            scroll_at(handle) || !verify_native_state(DockState::collapsed))  return fail("lost collapsed handle");
    placement_ = original;
    peek_ = expanded;
    apply_state(true);
    log_.write("Smoke scroll passed: requested size, continuous bars, screen-axis buttons, tooltip translation, tab recovery.");
    return S_OK;
}

HRESULT Window::Impl::verify_dock_motion()
{
    const auto original = peek_;
    peek_ = launcher::PeekController(true);
    apply_state(true);
    peek_.set_menu_open(true);
    cache_motion_frame();
    motion_.reset(false);
    motion_.start(true, 400, 1000);
    motion_active_ = true;
    applied_state_ = launcher::DockState::expanded;
    bool valid = true;
    const auto sample = [&](std::uint64_t now) {
        const auto progress = motion_.value(now);
        const auto expected_canvas = launcher::dock_canvas(placement_, progress);
        const auto expected = launcher::dock_viewport(expected_canvas,
            pixel_rect(monitor_.information.rcWork), prism_frame_padding_px());
        advance_motion(now);
        if (expansion_ != progress) { return false; }
        RECT actual{};
        if (!GetWindowRect(window_, &actual) || pixel_rect(actual) != expected) { return false; }
        if (!motion_frame_) { return true; }
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        if (!region) { return false; }
        bool matches = GetWindowRgn(window_, region) != ERROR;
        // Compare transferred alpha and the native silhouette at samples
        // throughout the clipped window, rather than just its rectangle.
        for (LONG y = 0; matches && y < motion_crop_.Height; y += 7) {
            for (LONG x = 0; matches && x < motion_crop_.Width; x += 7) {
                WICRect source{motion_crop_.X + x, motion_crop_.Y + y, 1, 1};
                std::array<BYTE, 4> pixel{};
                matches = SUCCEEDED(motion_frame_->CopyPixels(&source, 4, 4, pixel.data())) &&
                    (PtInRegion(region, x, y) != FALSE) == (pixel[3] != 0);
            }
        }
        DeleteObject(region);
        return matches;
    };
    for (const auto now : {1000ULL, 1100ULL, 1200ULL}) { valid &= sample(now); }
    valid &= SUCCEEDED(verify_snapshot_copy());
    const double before = motion_.value(1200);
    peek_ = launcher::PeekController(true);
    applied_state_ = launcher::DockState::collapsed;
    motion_.start(false, 800, 1200);
    valid &= motion_.value(1200) == before;
    for (const auto now : {1200ULL, 1400ULL, 1600ULL}) { valid &= sample(now); }
    valid &= !motion_active_ && !motion_frame_ && verify_native_state(launcher::DockState::collapsed);
    peek_.set_menu_open(true);
    cache_motion_frame();
    motion_.start(true, 400, 2000);
    motion_active_ = true;
    applied_state_ = launcher::DockState::expanded;
    valid &= sample(2200);
    interaction_hold_ = true;
    apply_state();
    valid &= !motion_active_ && !motion_frame_ && verify_native_state(launcher::DockState::expanded);
    interaction_hold_ = false;
    motion_.reset(false);
    cache_motion_frame();
    motion_.start(true, 400, 3000);
    motion_active_ = true;
    valid &= sample(3200);
    peek_.set_suppressed(true);
    apply_state();
    valid &= !motion_active_ && !motion_frame_ && verify_native_state(launcher::DockState::suppressed);
    peek_ = original;
    apply_state(true);
    log_.write(valid ? "Smoke dock motion passed: clipped intermediate frames, cached alpha/native region, continuous reversal, dialog/menu settling, suppression cancellation."
        : "Smoke dock motion failed: intermediate placement, alpha region, reversal, or suppression.");
    return valid ? S_OK : E_FAIL;
}

HRESULT Window::Impl::verify_prism_frame()
{
    if (!window_bitmap_) { return E_FAIL; }
    if ((GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_LAYERED) == 0) { return E_FAIL; }
    // Probe a straight visible page wall, away from tabs, corners and their
    // shadows. Its opaque pixels must stop at the snapped extrusion width.
    const auto page = panel_bounds_;
    const int edge = vertical() ? pixels(page.bottom, dpi_) - render_offset_px_.y
        : pixels(page.right, dpi_) - render_offset_px_.x;
    const int middle = vertical() ? pixels((page.left + page.right) * 0.5F, dpi_) - render_offset_px_.x
        : pixels((page.top + page.bottom) * 0.5F, dpi_) - render_offset_px_.y;
    const int thickness = sheet_thickness_pixels();
    UINT width = 0;
    UINT height = 0;
    HRESULT result = window_bitmap_->GetSize(&width, &height);
    if (FAILED(result)) { return result; }
    // A dock filling the monitor can legitimately meet the work-area clip.
    if (edge < 0 || middle < 0 || std::cmp_greater_equal(edge + thickness, vertical() ? height : width) ||
            std::cmp_greater_equal(middle, vertical() ? width : height)) { return S_OK; }
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (!region) { return E_OUTOFMEMORY; }
    if (GetWindowRgn(window_, region) == ERROR) { DeleteObject(region); return E_FAIL; }
    for (int offset = 0; offset <= thickness; ++offset) {
        const int x = vertical() ? middle : edge + offset;
        const int y = vertical() ? edge + offset : middle;
        WICRect sample{x, y, 1, 1};
        std::array<BYTE, 4> pixel{};
        result = window_bitmap_->CopyPixels(&sample, 4, 4, pixel.data());
        const bool wall = offset < thickness;
        // The ambient layer stays out of the foreground's hit region.
        const auto alpha = pixel[3];
        const bool expect_shadow = expansion_ > 0 && effective_.outer_shadow_scale >= 0.25;
        if (FAILED(result) || alpha != (wall ? 255 : 0) ||
                (!wall && expect_shadow && !ambient_.alpha_at(x, y)) ||
                (PtInRegion(region, x, y) != FALSE) != (alpha != 0) ||
                (wall && tab_at(POINT{x, y}) != active_tab_)) {
            log_.write("Smoke prism frame failed: offset=", std::to_string(offset),
                "; thickness-px=", std::to_string(thickness), "; alpha=", std::to_string(pixel[3]),
                "; native-region=", std::to_string(PtInRegion(region, x, y) != FALSE),
                "; hit=", (tab_at(POINT{x, y}) ? std::to_string(*tab_at(POINT{x, y})) : "none"), ".");
            DeleteObject(region);
            return E_FAIL;
        }
    }
    DeleteObject(region);
    return S_OK;
}

bool Window::Impl::verify_adjustment_fields(HWND dialog)
{
    constexpr std::array<std::pair<int, int>, 6> controls{{
        {IDC_TEXT_SCALE, IDC_TEXT_SPIN}, {IDC_ICON_SCALE, IDC_ICON_SPIN},
        {IDC_ICON_SPACING, IDC_SPACING_SPIN}, {IDC_THICKNESS, IDC_THICKNESS_SPIN},
        {IDC_TAB_SHADOW, IDC_TAB_SHADOW_SPIN}, {IDC_OUTER_SHADOW, IDC_OUTER_SHADOW_SPIN}}};
    POINT origin{};
    ClientToScreen(dialog, &origin);
    LONG previous_bottom = origin.y;
    for (const auto [edit_id, spin_id] : controls) {
        const HWND field = GetDlgItem(dialog, edit_id);
        RECT edit{}, spinner{}, client{};
        GetWindowRect(field, &edit);
        GetWindowRect(GetDlgItem(dialog, spin_id), &spinner);
        GetClientRect(field, &client);
        const HDC field_dc = GetDC(field);
        if (!field_dc)  return false;
        const auto old = SelectObject(field_dc, reinterpret_cast<HFONT>(SendMessageW(field, WM_GETFONT, 0, 0)));
        SIZE text{};
        GetTextExtentPoint32W(field_dc, L"399.9", 5, &text);
        SelectObject(field_dc, old);
        ReleaseDC(field, field_dc);
        const auto dpi = GetDpiForWindow(field);
        if (spinner.left > edit.right || edit.right - spinner.left > MulDiv(3, dpi, 96) ||
            spinner.top != edit.top || spinner.bottom != edit.bottom || spinner.right <= spinner.left ||
            client.bottom < text.cy || client.right < text.cx || text.cy == 0 ||
            edit.bottom - edit.top > text.cy + MulDiv(6, dpi, 96) ||
            edit.top <= previous_bottom || (edit_id == IDC_TEXT_SCALE && edit.top - origin.y > text.cy)) {
            log_.write("Smoke spinner layout failed: dpi=", std::to_string(dpi),
                "; edit=", std::to_string(edit_id), "; height=", std::to_string(edit.bottom - edit.top),
                "; client=", std::to_string(client.right), "x", std::to_string(client.bottom),
                "; text=", std::to_string(text.cx), "x", std::to_string(text.cy),
                "; gap=", std::to_string(spinner.left - edit.right),
                "; top/bottom differences=", std::to_string(spinner.top - edit.top), "/",
                std::to_string(spinner.bottom - edit.bottom), ".");
            return false;
        }
        previous_bottom = edit.bottom;
    }
    RECT sizes{}, presets{}, preview{}, status{}, buttons{};
    GetWindowRect(GetDlgItem(dialog, IDC_EFFECTIVE_SIZES), &sizes);
    GetWindowRect(GetDlgItem(dialog, IDC_PRESET_LIST), &presets);
    GetWindowRect(GetDlgItem(dialog, IDC_PREVIEW_CHANGES), &preview);
    GetWindowRect(GetDlgItem(dialog, IDC_ADJUSTMENT_STATUS), &status);
    GetWindowRect(GetDlgItem(dialog, IDOK), &buttons);
    // Adjacent dialog units may round independently by one pixel.
    if (previous_bottom > sizes.top || sizes.bottom > preview.top || presets.bottom > preview.top ||
        preview.bottom > status.top + 1 || status.bottom > buttons.top) {
        log_.write("Smoke failed: adjustment fields, preview checkbox or status overlap.");
        return false;
    }
    return true;
}

HRESULT Window::Impl::verify_thickness_dialog()
{
    const auto original = runtime_;
    unsigned commits = 0;
    bool saw_fraction = false;
    bool saw_tenth_step = false;
    bool saw_spacing_step = false;
    bool saw_zero = false;
    bool saw_reset = false;
    bool saw_shadow_step = false;
    bool saw_saved = false;
    bool saw_edits = false;
    bool saw_legacy_shadows = false;
    bool saw_preset_position = false;
    bool stored_preset = false;
    bool saw_status_error = false;
    bool saw_status_recovery = false;
    unsigned preset_loads = 0;
    std::vector<launcher::AdjustmentPreset> presets{
        {u8"Empty", std::nullopt}, {u8"Normal", launcher::RuntimeAdjustments{1.5, 1.25, 0.15, 3.512345678901234, 1.6}}};
    bool failed = false;
    HWND test_dialog = nullptr;
    const auto status_border = [](HWND label) -> COLORREF {
        // Paint off-screen so the status test works even when another
        // window covers the dialog.
        const HDC window_dc = GetDC(label);
        if (!window_dc) { return CLR_INVALID; }
        const HDC paint = CreateCompatibleDC(window_dc);
        const HBITMAP sample = CreateCompatibleBitmap(window_dc, 1, 1);
        ReleaseDC(label, window_dc);
        COLORREF color = CLR_INVALID;
        if (paint && sample) {
            const auto previous = SelectObject(paint, sample);
            SetPixelV(paint, 0, 0, RGB(23, 26, 29));
            SendMessageW(label, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(paint), PRF_CLIENT);
            color = GetPixel(paint, 0, 0);
            if (color == RGB(23, 26, 29)) { color = CLR_INVALID; }
            SelectObject(paint, previous);
        }
        if (sample) { DeleteObject(sample); }
        if (paint) { DeleteDC(paint); }
        return color;
    };
    launcher::AdjustmentCallbacks callbacks{configuration_};
    callbacks.preview = [&](const launcher::RuntimeAdjustments& candidate, std::wstring& error) {
        if (test_dialog && commits == 1) {
            const bool enabled = IsDlgButtonChecked(test_dialog, IDC_PREVIEW_CHANGES) == BST_CHECKED;
            const auto edit = GetDlgItemInt(test_dialog, IDC_OUTER_SHADOW, nullptr, FALSE);
            if (!enabled && edit == 85 && candidate.outer_shadow_scale == 0.6) { saw_saved = true; }
            if (!enabled && edit == 75 && candidate.outer_shadow_scale == 0.75) { failed = true; }
            if (enabled && edit == 75 && candidate.outer_shadow_scale == 0.75) { saw_edits = true; }
        }
        if (test_dialog && candidate.icon_scale == 1.25 && !saw_status_recovery) {
            const HWND label = GetDlgItem(test_dialog, IDC_ADJUSTMENT_STATUS);
            std::array<wchar_t, 100> text{};
            const auto length = GetWindowTextW(label, text.data(), static_cast<int>(text.size()));
            const std::wstring_view status(text.data(), static_cast<std::size_t>(length));
            if (status.starts_with(L"Icon/panel scale must be")) {
                const auto color = status_border(label);
                saw_status_error = color != CLR_INVALID && color != GetSysColor(COLOR_3DFACE);
            } else if (saw_status_error && status.starts_with(L"Previewing.")) {
                saw_status_recovery = status_border(label) == GetSysColor(COLOR_3DFACE);
            }
        }
        if (!rebuild_view(candidate, active_tab_, error)) { failed = true; return false; }
        if (FAILED(verify_prism_frame()) || FAILED(verify_tab_metrics())) {
            failed = true;
            error = L"The preview crowds or clips the tab glyphs.";
            return false;
        }
        const double value = candidate.thickness_dip.value_or(-1);
        const double physical = sheet_thickness_dip() * static_cast<float>(dpi_) / 96.0F;
        if (std::abs(physical - std::round(value * static_cast<double>(dpi_) / 96.0)) > 0.001) {
            failed = true;
        }
        saw_fraction |= value == 1.6 && candidate.icon_scale == 1.25;
        saw_tenth_step |= value == 1.7;
        if (candidate.icon_spacing_dip == 4.6) {
            saw_spacing_step = true;
            if (FAILED(verify_grid_spacing()))  failed = true;
        }
        saw_zero |= value == 0;
        const auto& base = configuration_.appearance;
        saw_reset |= commits == 2 && value == base.thickness_dip && candidate.icon_scale == 1 &&
            candidate.icon_spacing_dip == configuration_.grid.icon_spacing_dip &&
            candidate.tab_shadow_scale == base.tab_shadow_scale && candidate.outer_shadow_scale == base.outer_shadow_scale;
        saw_shadow_step |= effective_.tab_shadow_scale == 1.5 && effective_.outer_shadow_scale == 0.61;
        saw_legacy_shadows |= candidate.edge_position == 0.15 && !candidate.outer_shadow_scale &&
            effective_.tab_shadow_scale == base.tab_shadow_scale && effective_.outer_shadow_scale == base.outer_shadow_scale;
        saw_preset_position |= candidate.edge_position == 0.15;
        return true;
    };
    callbacks.commit = [&](const launcher::RuntimeAdjustments& candidate, std::wstring&) {
        if (candidate.icon_spacing_dip != 4.5 || candidate.thickness_dip != 1.6 || candidate.icon_scale != 1.25 ||
                candidate.tab_shadow_scale != 1.5 || candidate.outer_shadow_scale != (commits ? 0.65 : 0.6) ||
                effective_.outer_shadow_scale != candidate.outer_shadow_scale) { failed = true; }
        ++commits;
        return true; // Exercise Apply without writing any fixture or personal settings.
    };
    callbacks.describe = [this, &failed, &test_dialog, checked_dpi = 0U]() mutable {
        const auto description = adjustment_description();
        const auto expected = L"drawn: " + std::to_wstring(sheet_thickness_pixels()) + L" px at " +
            std::to_wstring(std::lround(static_cast<double>(dpi_) * 100.0 / 96.0)) + L"%";
        if (description.find(expected) == std::wstring::npos) { failed = true; }
        const auto gap = L" DIP; drawn: " + std::to_wstring(effective_.icon_gap_px) + L" px\r\nThickness:";
        if (!description.contains(gap))  failed = true;
        const bool fixed = configuration_.grid.icon_size_dip.has_value();
        if (description.contains(L"\r\nIcons: set at ") != fixed ||
            !description.contains(fixed ? L" (desktop: " : L" (follows desktop: ")) {
            log_.write("Smoke failed: icon size tracking label disagrees with the profile.");
            failed = true;
        }
        if (description.contains(L"red arrows") != (placement_.limit != PixelOffset{})) { failed = true; }
        if (test_dialog) {
            if (checked_dpi != GetDpiForWindow(test_dialog)) {
                checked_dpi = GetDpiForWindow(test_dialog);
                if (!verify_adjustment_fields(test_dialog))  failed = true;
            }
            const HWND label = GetDlgItem(test_dialog, IDC_EFFECTIVE_SIZES);
            RECT available{};
            GetClientRect(label, &available);
            RECT measured{0, 0, available.right, 0};
            const HDC dc = GetDC(label);
            if (!dc) { failed = true; return description; }
            const auto font = reinterpret_cast<HFONT>(SendMessageW(label, WM_GETFONT, 0, 0));
            const auto previous = SelectObject(dc, font);
            DrawTextW(dc, description.c_str(), static_cast<int>(description.size()), &measured,
                DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, previous);
            ReleaseDC(label, dc);
            if (measured.bottom > available.bottom) {
                log_.write("Smoke failed: size summary needs ", std::to_string(measured.bottom),
                    " pixels, available height is ", std::to_string(available.bottom), ".");
                failed = true;
            }
            int minimum = -1;
            int maximum = -1;
            SendDlgItemMessageW(test_dialog, IDC_THICKNESS_SPIN, UDM_GETRANGE32,
                reinterpret_cast<WPARAM>(&minimum), reinterpret_cast<LPARAM>(&maximum));
            if (minimum != 0 || maximum != 160) { failed = true; }
        }
        return description;
    };
    callbacks.load_presets = [&] { ++preset_loads; return presets; };
    callbacks.store_preset = [&](std::u8string_view name, const launcher::RuntimeAdjustments& candidate, std::wstring&) {
        if (name != u8"Empty" || candidate.text_scale != 1.5 || candidate.icon_scale != 1.25 ||
            candidate.icon_spacing_dip != 3.512345678901234 || candidate.thickness_dip != 0.6 || candidate.edge_position != 0.15 ||
            candidate.tab_shadow_scale != configuration_.appearance.tab_shadow_scale ||
            candidate.outer_shadow_scale != configuration_.appearance.outer_shadow_scale) {
            failed = true;
        }
        presets[0].values = candidate;
        stored_preset = true;
        return true;
    };
    callbacks.dialog_window = [&](HWND dialog) {
        test_dialog = dialog;
        if (!dialog) { return; }
        if (!SetTimer(dialog, 1, 1, [](HWND window, UINT, UINT_PTR timer, DWORD) {
                KillTimer(window, timer);
                SetDlgItemTextW(window, IDC_THICKNESS, L"1.6");
                NMUPDOWN step{};
                step.hdr.hwndFrom = GetDlgItem(window, IDC_THICKNESS_SPIN);
                step.hdr.idFrom = IDC_THICKNESS_SPIN;
                step.hdr.code = UDN_DELTAPOS;
                step.iDelta = 1;
                SendMessageW(window, WM_NOTIFY, IDC_THICKNESS_SPIN, reinterpret_cast<LPARAM>(&step));
                step.iDelta = -1;
                SendMessageW(window, WM_NOTIFY, IDC_THICKNESS_SPIN, reinterpret_cast<LPARAM>(&step));
                SetDlgItemTextW(window, IDC_ICON_SPACING, L"4.5");
                step.hdr.hwndFrom = GetDlgItem(window, IDC_SPACING_SPIN);
                step.hdr.idFrom = IDC_SPACING_SPIN;
                step.iDelta = 1;
                SendMessageW(window, WM_NOTIFY, IDC_SPACING_SPIN, reinterpret_cast<LPARAM>(&step));
                step.iDelta = -1;
                SendMessageW(window, WM_NOTIFY, IDC_SPACING_SPIN, reinterpret_cast<LPARAM>(&step));
                SetDlgItemTextW(window, IDC_TAB_SHADOW, L"150");
                SetDlgItemTextW(window, IDC_OUTER_SHADOW, L"60");
                step.hdr.hwndFrom = GetDlgItem(window, IDC_OUTER_SHADOW_SPIN);
                step.hdr.idFrom = IDC_OUTER_SHADOW_SPIN;
                step.iDelta = 1;
                SendMessageW(window, WM_NOTIFY, IDC_OUTER_SHADOW_SPIN, reinterpret_cast<LPARAM>(&step));
                step.iDelta = -1;
                SendMessageW(window, WM_NOTIFY, IDC_OUTER_SHADOW_SPIN, reinterpret_cast<LPARAM>(&step));
                SetDlgItemTextW(window, IDC_ICON_SCALE, L"600");
                SetDlgItemTextW(window, IDC_ICON_SCALE, L"125");
                SendMessageW(window, WM_COMMAND, IDC_APPLY_ADJUSTMENTS, 0);
                SetDlgItemTextW(window, IDC_OUTER_SHADOW, L"85");
                SendDlgItemMessageW(window, IDC_PREVIEW_CHANGES, BM_CLICK, 0, 0);
                SetDlgItemTextW(window, IDC_OUTER_SHADOW, L"75");
                SendDlgItemMessageW(window, IDC_PREVIEW_CHANGES, BM_CLICK, 0, 0);
                // Applying with preview off still saves the edited values.
                SendDlgItemMessageW(window, IDC_PREVIEW_CHANGES, BM_CLICK, 0, 0);
                SetDlgItemTextW(window, IDC_OUTER_SHADOW, L"65");
                SendMessageW(window, WM_COMMAND, IDC_APPLY_ADJUSTMENTS, 0);
                SendDlgItemMessageW(window, IDC_PREVIEW_CHANGES, BM_CLICK, 0, 0);
                SetDlgItemTextW(window, IDC_THICKNESS, L"0");
                SendMessageW(window, WM_COMMAND, IDC_RESET_SIZES, 0);
                SetDlgItemTextW(window, IDC_THICKNESS, L"0.4");
                // An empty Recall remains in the picker; Escape dismisses only that picker.
                SendMessageW(window, WM_COMMAND, IDC_RECALL_PRESET, 0);
                SendDlgItemMessageW(window, IDC_PRESET_LIST, LB_SETCURSEL, 0, 0);
                SendMessageW(window, WM_COMMAND, IDOK, 0);
                SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
                SendMessageW(window, WM_COMMAND, IDC_RECALL_PRESET, 0);
                SendDlgItemMessageW(window, IDC_PRESET_LIST, LB_SETCURSEL, 1, 0);
                SendMessageW(window, WM_COMMAND, IDOK, 0);
                SetDlgItemTextW(window, IDC_THICKNESS, L"0.6");
                SendMessageW(window, WM_COMMAND, IDC_STORE_PRESET, 0);
                SendDlgItemMessageW(window, IDC_PRESET_LIST, LB_SETCURSEL, 0, 0);
                SendMessageW(window, WM_COMMAND, IDOK, 0);
                SendMessageW(window, WM_COMMAND, IDC_RECALL_PRESET, 0);
                SendDlgItemMessageW(window, IDC_PRESET_LIST, LB_SETCURSEL, 0, 0);
                SendMessageW(window, WM_COMMAND, IDOK, 0);
                SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
            })) {
            failed = true;
            PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        }
    };
    const auto result = launcher::show_adjustments_dialog(instance_, window_, original, callbacks);
    // Give up any activation returned by the modal dialog.
    if (GetActiveWindow() == window_) { SetActiveWindow(nullptr); }
    const bool restored_apply = runtime_.icon_spacing_dip == 4.5 && runtime_.thickness_dip == 1.6 &&
        runtime_.icon_scale == 1.25 &&
        runtime_.tab_shadow_scale == 1.5 && runtime_.outer_shadow_scale == 0.65 &&
        runtime_.edge_position == original.edge_position && runtime_.text_scale == original.text_scale;
    std::wstring error;
    const bool restored_original = rebuild_view(original, active_tab_, error);
    if (!saw_status_error || !saw_status_recovery) {
        log_.write("Smoke adjustments dialog failed: the validation border did not draw and clear on recovery.");
        return E_FAIL;
    }
    if (result != IDCANCEL || failed || commits != 2 || !saw_fraction || !saw_tenth_step || !saw_zero || !saw_reset ||
            !saw_saved || !saw_edits || !saw_shadow_step || !saw_legacy_shadows || !restored_apply || !restored_original ||
            !saw_spacing_step || !saw_preset_position || !stored_preset || preset_loads != 4) {
        log_.write("Smoke thickness/presets dialog failed: preview, shadows, Reset, Apply, Cancel, Store, Recall, or position rollback.");
        return E_FAIL;
    }
    log_.write("Smoke thickness/presets dialog passed: compact arrows, preview comparison, Apply with preview on/off, pixel snapping, Reset, empty slots, picker Escape/Enter, Store without Apply, Recall with position, and Cancel rollback.");
    return S_OK;
}

HRESULT Window::Impl::verify_surface_cache()
{
    const auto builds = surface_builds_;
    const auto shadows = ambient_.builds();
    const HRESULT result = render();
    if (FAILED(result)) { return result; }
    if (surface_builds_ != builds || shadows != ambient_.builds()) {
        log_.write("Smoke surface cache failed: an unchanged repaint regenerated a surface.");
        return E_FAIL;
    }
    log_.write("Smoke surface cache passed: surfaces=", std::to_string(surfaces_.size()),
        "; unchanged repaint reused all surfaces; initial-generation-ms=", std::to_string(surface_build_elapsed_ms_), ".");
    return S_OK;
}

HRESULT Window::Impl::verify_window_icons()
{
    const auto module = GetModuleHandleW(nullptr);
    const auto ding = FindResourceW(module, MAKEINTRESOURCEW(IDW_NO_ACTION_DING), L"WAVE");
    if (!ding || SizeofResource(module, ding) <= 44) {
        log_.write("Smoke application resources failed: embedded no-action ding is missing.");
        return E_FAIL;
    }
    for (const bool use_small : {true, false}) {
        const auto icon = reinterpret_cast<HICON>(SendMessageW(window_, WM_GETICON,
            use_small ? ICON_SMALL : ICON_BIG, 0));
        ICONINFO information{};
        if (icon == nullptr || !GetIconInfo(icon, &information)) { return E_FAIL; }
        BITMAP bitmap{};
        constexpr int bitmap_bytes = sizeof(bitmap);
        const bool valid = information.hbmColor != nullptr &&
            GetObjectW(information.hbmColor, bitmap_bytes, &bitmap) == bitmap_bytes &&
            bitmap.bmWidth == GetSystemMetricsForDpi(use_small ? SM_CXSMICON : SM_CXICON, dpi_) &&
            bitmap.bmHeight == GetSystemMetricsForDpi(use_small ? SM_CYSMICON : SM_CYICON, dpi_);
        if (information.hbmColor != nullptr) { DeleteObject(information.hbmColor); }
        if (information.hbmMask != nullptr) { DeleteObject(information.hbmMask); }
        if (!valid) {
            log_.write("Smoke application icon failed: resource dimensions differ from the window DPI metrics.");
            return E_FAIL;
        }
    }
    log_.write("Smoke application icons passed: embedded small/large icons match the current window DPI.");
    return S_OK;
}

bool Window::Impl::verify_native_state(launcher::DockState expected)
{
    if (peek_.state() != expected) {
        log_.write("Smoke test failed: unexpected dock controller state.");
        return false;
    }
    if (expected == launcher::DockState::suppressed) {
        return !IsWindowVisible(window_);
    }
    RECT actual{};
    if (!GetWindowRect(window_, &actual)) {
        return false;
    }
    const auto desired = native_destination(expected);
    if (pixel_rect(actual) != desired ||
        MonitorFromWindow(window_, MONITOR_DEFAULTTONULL) != monitor_.handle ||
        GetDpiForWindow(window_) != dpi_ ||
        GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window_)) !=
            DPI_AWARENESS_PER_MONITOR_AWARE) {
        log_.write("Smoke test failed: native position, monitor, DPI, or awareness mismatch.");
        return false;
    }
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (region == nullptr) {
        return false;
    }
    RECT clipped{};
    const int kind = GetWindowRgn(window_, region);
    const int box_kind = GetRgnBox(region, &clipped);
    DeleteObject(region);
    if (kind == ERROR || kind == NULLREGION || box_kind == ERROR || box_kind == NULLREGION) {
        return false;
    }
    OffsetRect(&clipped, actual.left, actual.top);
    const RECT work = monitor_.information.rcWork;
    const bool inside = clipped.left >= work.left && clipped.top >= work.top &&
        clipped.right <= work.right && clipped.bottom <= work.bottom;
    const bool compact = expected != launcher::DockState::collapsed ||
        (clipped.left >= desired.left && clipped.top >= desired.top &&
            clipped.right <= desired.right && clipped.bottom <= desired.bottom);
    if (!inside || !compact) {
        log_.write("Smoke test failed: visible dock region leaks outside selected work area.");
    }
    return inside && compact;
}

HRESULT Window::Impl::verify_grid_spacing()
{
    const double to_pixels = static_cast<double>(dpi_) / 96.0;
    const double expected_gap = std::round(effective_.icon_spacing_dip * dpi_ / 96.0);
    const auto cell = [&](std::size_t column, std::size_t row) {
        return grid_cell_view_dip_bounds(column, row);
    };
    const auto grid = layout_to_view_dip_rect(D2D1::RectF(icon_gap_dip_, tab_depth_dip_ + icon_gap_dip_,
        parallel_span_dip_ - icon_gap_dip_,
        tab_depth_dip_ + panel_depth_dip_ - icon_gap_dip_));
    double maximum_error = 0.0;
    const auto check_gap = [&](double gap) {
        maximum_error = std::max(maximum_error, std::abs(gap * to_pixels - expected_gap));
    };
    check_gap(grid.left - panel_bounds_.left);
    check_gap(panel_bounds_.right - grid.right);
    check_gap(grid.top - panel_bounds_.top);
    check_gap(panel_bounds_.bottom - grid.bottom);
    const auto first = cell(0, 0);
    if (layout_.columns > 1) {
        const auto next = cell(1, 0);
        check_gap(vertical() ? std::max(next.top - first.bottom, first.top - next.bottom)
            : std::max(next.left - first.right, first.left - next.right));
    }
    if (layout_.rows > 1) {
        const auto next = cell(0, 1);
        check_gap(vertical() ? std::max(next.left - first.right, first.left - next.right)
            : std::max(next.top - first.bottom, first.top - next.bottom));
    }
    const auto check_bounds = [&](D2D1_RECT_F bounds) {
        for (const float value : {bounds.left, bounds.top, bounds.right, bounds.bottom}) {
            const double actual = value * to_pixels;
            maximum_error = std::max(maximum_error, std::abs(actual - std::round(actual)));
        }
    };
    check_bounds(panel_bounds_);
    std::size_t icon_index = 0;
    if (!configuration_.tabs.empty()) {
        for (const auto& placement : layout_.tabs[active_tab_].placements) {
            if (configuration_.tabs[active_tab_].items.at(placement.item_index).kind != launcher::ItemKind::icon) {
                continue;
            }
            if (icon_index >= icons_.size()) { return E_FAIL; }
            const auto expected = cell(placement.column, placement.row);
            const auto actual = icons_[icon_index++].bounds;
            const std::array<double, 4> differences{{actual.left - expected.left,
                actual.top - expected.top, actual.right - expected.right,
                actual.bottom - expected.bottom}};
            for (const auto difference : differences) {
                maximum_error = std::max(maximum_error, std::abs(difference * to_pixels));
            }
            check_bounds(actual);
        }
    }
    log_.write("Smoke pixel spacing: gap-px=", std::to_string(effective_.icon_gap_px),
        "; gap-dip=", std::to_string(effective_.icon_spacing_dip),
        "; dpi=", std::to_string(dpi_), "; scroll-x=", std::to_string(placement_.origin.x), "; scroll-y=", std::to_string(placement_.origin.y),
        "; maximum-error-px=", std::to_string(maximum_error), ".");
    if (maximum_error > 0.01 || icon_index != icons_.size()) {
        log_.write("Smoke pixel spacing failed: cell/edge gaps or native pixel alignment differ.");
        return E_FAIL;
    }
    return S_OK;
}

HRESULT Window::Impl::verify_grid_screen_order()
{
    if (!vertical()) { return S_OK; }
    const double to_pixels = static_cast<double>(dpi_) / 96.0;
    const float step = drawn_icon_size_dip_ + icon_gap_dip_;
    const auto& items = configuration_.tabs[active_tab_].items;
    std::vector<std::optional<std::pair<std::size_t, float>>> previous(layout_.rows);
    std::size_t count = 0;
    for (const auto& placement : layout_.tabs[active_tab_].placements) {
        // Spacers occupy their grid slot but have no hit target or tooltip.
        if (items.at(placement.item_index).kind != launcher::ItemKind::icon) { continue; }
        const auto icon = std::find_if(icons_.begin(), icons_.end(), [&](const IconVisual& entry) {
            return entry.item_index == placement.item_index;
        });
        if (icon == icons_.end() || placement.row >= previous.size()) { return E_FAIL; }
        const float center_x = (icon->bounds.left + icon->bounds.right) * 0.5F;
        const float center_y = (icon->bounds.top + icon->bounds.bottom) * 0.5F;
        // This expected position uses screen geometry directly. It does not
        // reuse the production rotation or mirrored-cell mapping helper.
        const float expected_y = panel_bounds_.top + icon_gap_dip_ + drawn_icon_size_dip_ * 0.5F +
            static_cast<float>(placement.column) * step;
        if (std::abs(static_cast<double>(center_y - expected_y) * to_pixels) > 0.01) {
            log_.write("Smoke vertical grid order failed: logical column did not occupy its top-down screen slot.");
            return E_FAIL;
        }
        const float expected_x = panel_bounds_.left + icon_gap_dip_ + drawn_icon_size_dip_ * 0.5F +
            static_cast<float>(placement.row) * step;
        if (std::abs(static_cast<double>(center_x - expected_x) * to_pixels) > 0.01) {
            log_.write("Smoke vertical grid order failed: logical row did not occupy its left-to-right screen slot.");
            return E_FAIL;
        }
        auto& preceding = previous[placement.row];
        if (preceding && placement.column > preceding->first && center_y <= preceding->second) {
            log_.write("Smoke vertical grid order failed: consecutive row icons run upward.");
            return E_FAIL;
        }
        preceding = std::pair{placement.column, center_y};
        if (peek_.state() == launcher::DockState::expanded) {
            const POINT center{pixels(center_x, dpi_) - render_offset_px_.x,
                pixels(center_y, dpi_) - render_offset_px_.y};
            const auto hit = icon_at(center);
            if (hit.has_value() != drawer_point(center) || (hit && icons_[*hit].item_index != placement.item_index)) {
                log_.write("Smoke vertical grid order failed: native icon center selected a different item.");
                return E_FAIL;
            }
        }
        ++count;
    }
    if (count != icons_.size()) { return E_FAIL; }
    log_.write("Smoke vertical grid order: edge=", edge_name(configuration_.dock.edge),
        "; icons=", std::to_string(count), "; top-down, left-to-right slots, partial-row anchoring and item hit targets verified.");
    return S_OK;
}

HRESULT Window::Impl::verify_font_axes()
{
    ComPtr<IDWriteTextFormat3> format;
    if (automatic_optical_size_ && (FAILED(text_format_.As(&format)) ||
            (format->GetAutomaticFontAxes() & DWRITE_AUTOMATIC_FONT_AXES_OPTICAL_SIZE) == 0)) {
        log_.write("Smoke font axes failed: automatic optical size was not retained.");
        return E_FAIL;
    }
    ComPtr<IDWriteTextLayout> text;
    HRESULT result = write_factory_->CreateTextLayout(L"General", 7,
        text_format_.Get(), 4096.0F, 4096.0F, text.GetAddressOf());
    if (FAILED(result)) { return result; }
    if (automatic_optical_size_) {
        ComPtr<IDWriteTextLayout4> axis_layout;
        if (FAILED(text.As(&axis_layout)) ||
                (axis_layout->GetAutomaticFontAxes() & DWRITE_AUTOMATIC_FONT_AXES_OPTICAL_SIZE) == 0) {
            log_.write("Smoke font axes failed: automatic optical size did not reach text layout.");
            return E_FAIL;
        }
    }
    ComPtr<FontAxisInspector> inspector;
    inspector.Attach(new FontAxisInspector());
    result = text->Draw(nullptr, inspector.Get(), 0.0F, 0.0F);
    if (FAILED(result)) { return result; }
    const float points = effective_.text_size_dip * 0.75F;
    log_.write("Smoke font axes: family=", utf8(resolved_font_family_),
        "; point-size=", std::to_string(points), "; automatic-optical-size=",
        (automatic_optical_size_ ? "enabled" : "unavailable"),
        "; actual-opsz=", (inspector->optical_size
            ? std::to_string(*inspector->optical_size) : "none"),
        "; actual-wght=", (inspector->weight ? std::to_string(*inspector->weight) : "none"), ".");
    if (automatic_optical_size_ && typographic_font_family_ &&
            _wcsicmp(resolved_font_family_.c_str(), L"Segoe UI Variable") == 0) {
        if (!inspector->optical_size || !inspector->optical_range ||
                !inspector->weight || !inspector->weight_range) {
            log_.write("Smoke font axes failed: Segoe UI Variable did not expose its actual axes.");
            return E_FAIL;
        }
        const float expected_optical = std::clamp(points,
            inspector->optical_range->minValue, inspector->optical_range->maxValue);
        const float expected_weight = std::clamp(static_cast<float>(effective_.font_weight),
            inspector->weight_range->minValue, inspector->weight_range->maxValue);
        if (std::abs(*inspector->optical_size - expected_optical) > 0.01F ||
                std::abs(*inspector->weight - expected_weight) > 0.01F) {
            log_.write("Smoke font axes failed: actual optical size or weight differs from the request.");
            return E_FAIL;
        }
    }
    return S_OK;
}

HRESULT Window::Impl::verify_tab_metrics()
{
    if (tabs_.empty()) { return E_FAIL; }
    float line_height = effective_.text_size_dip;
    for (const auto& tab : tabs_) {
        ComPtr<IDWriteTextLayout> text;
        HRESULT result = write_factory_->CreateTextLayout(tab.label.c_str(),
            static_cast<UINT32>(tab.label.size()), text_format_.Get(),
            4096.0F, 4096.0F, text.GetAddressOf());
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(result)) { result = text->GetMetrics(&metrics); }
        if (FAILED(result)) { return result; }
        line_height = std::max(line_height, metrics.height);
    }
    const auto edge = configuration_.dock.edge;
    const bool like_bottom = configuration_.appearance.sideways_text == SidewaysText::like_bottom;
    const bool toward_page = vertical() ? like_bottom : edge == Edge::bottom;
    const float baseline_inset = toward_page ? kTabRowOverlapEm * effective_.text_size_dip : 0.0F;
    const float padding = kTabVerticalPaddingEm * effective_.text_size_dip + baseline_inset;
    const float nominal_depth = line_height + padding;
    const float active_rise = kTabActiveRiseEm * effective_.text_size_dip;
    const double to_pixels = static_cast<double>(dpi_) / 96.0;
    // Only the panel-facing row gains the fractional pixel needed to
    // align the strip boundary. Every label must retain its line box and
    // font-relative breathing room through DPI changes.
    const float snap_allowance = 1.0F / static_cast<float>(to_pixels);
    float minimum_cap_gap = std::numeric_limits<float>::infinity();
    float minimum_descender_gap = std::numeric_limits<float>::infinity();
    for (std::size_t index = 0; index < tabs_.size(); ++index) {
        const auto& tab = tabs_[index];
        const float depth = tab.logical_bounds.bottom - tab.logical_bounds.top;
        const float expected_depth = nominal_depth + (index == active_tab_ ? active_rise : 0.0F);
        if (depth + 0.001F < expected_depth ||
                depth > expected_depth + snap_allowance + 0.001F || tab.logical_bounds.top < -0.001F) {
            log_.write("Smoke tab metrics failed: line height and font-relative padding do not fit the tab.");
            return E_FAIL;
        }
        const auto head = layout_to_canvas_dip_rect(tab.logical_bounds);
        const auto label = tab_label_bounds(head);
        ComPtr<IDWriteTextLayout> bounded_text;
        HRESULT text_result = write_factory_->CreateTextLayout(tab.label.c_str(), static_cast<UINT32>(tab.label.size()),
            text_format_.Get(), label.right - label.left, label.bottom - label.top, bounded_text.GetAddressOf());
        DWRITE_LINE_METRICS line{};
        UINT32 line_count = 0;
        if (SUCCEEDED(text_result)) { text_result = bounded_text->GetLineMetrics(&line, 1, &line_count); }
        if (FAILED(text_result) || line_count != 1) { return FAILED(text_result) ? text_result : E_FAIL; }
        ComPtr<IDWriteTextLayout> natural_text;
        text_result = write_factory_->CreateTextLayout(tab.label.c_str(), static_cast<UINT32>(tab.label.size()),
            text_format_.Get(), 100000.0F, 4096.0F, natural_text.GetAddressOf());
        DWRITE_TEXT_METRICS natural_metrics{};
        if (SUCCEEDED(text_result)) { text_result = natural_text->GetMetrics(&natural_metrics); }
        if (FAILED(text_result)) { return text_result; }
        const bool needs_ellipsis = natural_metrics.widthIncludingTrailingWhitespace > label.right - label.left + 0.01F;
        if (needs_ellipsis && !line.isTrimmed) {
            log_.write("Smoke tab metrics failed: an overlong label did not acquire an ellipsis.");
            return E_FAIL;
        }
        if (!needs_ellipsis && line.isTrimmed) {
            log_.write("Smoke tab metrics failed: a fitting label was unnecessarily truncated.");
            return E_FAIL;
        }
        if (line.isTrimmed) { log_.write("Smoke tab label: ellipsis applied to ", utf8(tab.label), "."); }
        // Check the actual glyph ink, including descenders and the
        // ellipsis, against the face left visible by later rows.
        DWRITE_OVERHANG_METRICS ink{};
        text_result = bounded_text->GetOverhangMetrics(&ink);
        if (FAILED(text_result)) { return text_result; }
        const float border = sheet_thickness_dip() > 0.0F ? snap_allowance * 0.5F : 0.0F;
        float covered = 0.0F;
        for (const auto& front : tabs_) {
            if (front.row <= tab.row) { continue; }
            covered = std::max(covered, tab.logical_bounds.bottom - front.logical_bounds.top + prism_outer_wall_dip());
        }
        // In the text's own coordinates, caps are always at the top.
        const float visible_top = head.top + border + (toward_page ? 0.0F : covered);
        const float visible_bottom = head.bottom - border - (toward_page ? covered : 0.0F);
        const float cap_gap = (label.top - ink.top) - visible_top;
        const float descender_gap = visible_bottom - (label.bottom + ink.bottom);
        minimum_cap_gap = std::min(minimum_cap_gap, cap_gap);
        minimum_descender_gap = std::min(minimum_descender_gap, descender_gap);
        if (cap_gap < -0.01F || descender_gap < -0.01F) {
            log_.write("Smoke tab ink failed: label=", utf8(tab.label),
                "; cap-gap-px=", std::to_string(cap_gap * to_pixels),
                "; descender-gap-px=", std::to_string(descender_gap * to_pixels), ".");
            return E_FAIL;
        }
        const float label_height = label.bottom - label.top;
        const float centered_line_padding = (label_height - line_height) * 0.5F;
        const float bottom_padding = head.bottom - label.bottom + centered_line_padding;
        const float base_padding = kTabVerticalPaddingEm * effective_.text_size_dip;
        if (label_height + 0.001F < line_height + base_padding ||
                bottom_padding + 0.001F < base_padding * 0.5F + baseline_inset) {
            log_.write("Smoke tab metrics failed: the label line box lacks internal baseline padding.");
            return E_FAIL;
        }
        // Trace the bottom edge of the text box in screen order. Verify the
        // actual reading direction as well as which side receives the inset.
        const auto physical_head = layout_to_view_dip_rect(tab.logical_bounds);
        const auto orientation = tab_text_transform(head) * canvas_to_view_transform();
        const auto start = orientation.TransformPoint(D2D1::Point2F(label.left, label.bottom));
        const auto end = orientation.TransformPoint(D2D1::Point2F(label.right, label.bottom));
        float advance = end.x - start.x;
        float inset = physical_head.bottom - start.y;
        if (vertical()) {
            const bool downward = edge == Edge::left ? like_bottom : !like_bottom;
            advance = downward ? end.y - start.y : start.y - end.y;
            inset = downward ? start.x - physical_head.left : physical_head.right - start.x;
        }
        if (std::abs(advance - (label.right - label.left)) > 0.001F || std::abs(inset - baseline_inset) > 0.001F) {
            log_.write("Smoke tab metrics failed: incorrect label orientation or baseline inset.");
            return E_FAIL;
        }
    }
    const auto& first = tabs_.front().logical_bounds;
    log_.write("Smoke tab ink: minimum cap-gap-px=", std::to_string(minimum_cap_gap * to_pixels),
        "; minimum descender-gap-px=", std::to_string(minimum_descender_gap * to_pixels), ".");
    log_.write("Smoke tab metrics: point-size=",
        std::to_string(effective_.text_size_dip * 0.75F),
        "; em-dip=", std::to_string(effective_.text_size_dip),
        "; line-height-dip=", std::to_string(line_height),
        "; vertical-padding-dip=", std::to_string(padding),
        "; baseline-inset-dip=", std::to_string(baseline_inset),
        "; active-rise-dip=", std::to_string(active_rise),
        "; nominal-row-px=", std::to_string(nominal_depth * to_pixels),
        "; first-tab-px=", std::to_string((first.bottom - first.top) * to_pixels),
        "; dpi=", std::to_string(dpi_),
        "; scroll-x=", std::to_string(placement_.origin.x), "; scroll-y=", std::to_string(placement_.origin.y), ".");
    return S_OK;
}

HRESULT Window::Impl::verify_drawing_recovery()
{
    const auto saved_controller = peek_;
    const auto selected_tab = active_tab_;
    for (const bool accepted : {true, false}) {
        peek_ = launcher::PeekController(true);
        if (!accepted) { peek_.set_menu_open(true); }
        apply_state(true);
        HRESULT result = render();
        if (FAILED(result)) { return result; }
        RECT client{};
        GetClientRect(window_, &client);
        const auto size = drawing_target_->GetPixelSize();
        // Simulate the stale backbuffer that would stretch page artwork
        // into the narrow collapsed strip after a desktop transition.
        const auto stale_size = D2D1::SizeU(size.width + 17, size.height + 9);
        result = wic_factory_->CreateBitmap(stale_size.width, stale_size.height, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapCacheOnLoad, window_bitmap_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(result)) {
            const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                static_cast<float>(dpi_), static_cast<float>(dpi_));
            result = d2d_factory_->CreateWicBitmapRenderTarget(window_bitmap_.Get(), properties,
                drawing_target_.ReleaseAndGetAddressOf());
        }
        if (FAILED(result)) { return result; }
        result = render();
        if (FAILED(result)) { return result; }
        const auto repaired = drawing_target_->GetPixelSize();
        if (!std::cmp_equal(repaired.width, client.right - client.left) ||
                !std::cmp_equal(repaired.height, client.bottom - client.top)) {
            log_.write("Smoke drawing recovery failed: stale backbuffer did not match the native client.");
            return E_FAIL;
        }
        const auto stale_target = drawing_target_; // Keep the old object alive to verify replacement.
        auto completion = std::make_shared<LaunchCompletion>();
        completion->label = accepted ? L"Test accepted elevation" : L"Test canceled elevation";
        completion->result = {accepted,
            static_cast<std::uint32_t>(accepted ? ERROR_SUCCESS : ERROR_CANCELLED), {}};
        completion->ready.store(true, std::memory_order_release);
        launch_completions_.push_back(completion);
        finish_launch(); // Exercise the actual UI completion path; no program is started.
        result = render();
        if (FAILED(result)) { return result; }
        const auto expected = accepted ? launcher::DockState::collapsed : launcher::DockState::expanded;
        if (drawing_target_.Get() == stale_target.Get() || active_tab_ != selected_tab ||
                !verify_native_state(expected) || GetForegroundWindow() == window_ ||
                std::any_of(icons_.begin(), icons_.end(), [](const IconVisual& icon) { return !icon.bitmap; })) {
            log_.write("Smoke drawing recovery failed: completion did not rebuild the current dock presentation.");
            return E_FAIL;
        }
    }
    peek_ = saved_controller;
    apply_state(true);
    log_.write("Smoke drawing recovery passed: mismatched surface, accepted/canceled elevation, collapsed/expanded frames.");
    return S_OK;
}

HRESULT Window::Impl::verify_display_refresh()
{
    const auto original_monitor = monitor_.handle;
    const auto original_tab = active_tab_;
    const auto original_window = window_;
    SendMessageW(window_, WM_DISPLAYCHANGE, 0, 0);
    if (!display_change_at_) {
        log_.write("Smoke display refresh failed: display change did not schedule a refresh.");
        return E_FAIL;
    }

    // Simulate the wake interval when Windows hasn't reported the
    // configured monitor yet, without changing the host display setup.
    auto display = std::exchange(configuration_.dock.display, u8"Launcher smoke test: missing display");
    display_change_at_ = GetTickCount64() - kDisplaySettleMs;
    SendMessageW(window_, WM_TIMER, kDisplayRefreshTimer, 0);
    configuration_.dock.display = std::move(display);
    if (!display_change_at_ || monitor_.handle != original_monitor) {
        log_.write("Smoke display refresh failed: unavailable monitor did not defer layout.");
        return E_FAIL;
    }

    // Substitute a stale sample, then allow the timer to complete with a
    // fresh Shell sample or its system fallback after an icon size event.
    stop_display_refresh();
    desktop_icons_ = {1.0F, 1, 96, false};
    SendMessageW(window_, kDesktopIconSizeChangedMessage, 0, 0);
    if (!display_change_at_) {
        log_.write("Smoke display refresh failed: desktop icon change did not schedule a refresh.");
        return E_FAIL;
    }
    display_change_at_ = GetTickCount64() - kDisplayRefreshTimeoutMs;
    SendMessageW(window_, WM_TIMER, kDisplayRefreshTimer, 0);
    const auto expected = launcher::resolve_effective_settings(configuration_, runtime_, desktop_icons_.size_dip, dpi_);
    if (display_change_at_ || window_ != original_window || monitor_.handle != original_monitor ||
            active_tab_ != original_tab || dpi_ != GetDpiForWindow(window_) || desktop_icons_.size_dip <= 1.0F ||
            expected.icon_size_dip != effective_.icon_size_dip) {
        log_.write("Smoke display refresh failed: desktop baseline and dock layout were not refreshed in place.");
        return E_FAIL;
    }
    log_.write("Smoke display refresh passed: waited for the configured monitor and refreshed desktop size and DPI in place.");
    return S_OK;
}

HRESULT Window::Impl::verify_taskbar_hide()
{
    const auto original_tab = active_tab_;
    const auto dock_style = [this] {
        const auto extended = GetWindowLongPtrW(window_, GWL_EXSTYLE);
        const bool taskbar_style = test_ui_mode_ ? (extended & WS_EX_APPWINDOW) != 0
            : (extended & WS_EX_TOOLWINDOW) != 0 && (extended & WS_EX_APPWINDOW) == 0;
        return !hidden_to_taskbar_ && !IsIconic(window_) && taskbar_style &&
            (extended & (WS_EX_TOPMOST | WS_EX_NOACTIVATE)) == (WS_EX_TOPMOST | WS_EX_NOACTIVATE);
    };
    const auto minimized_style = [this] {
        const auto extended = GetWindowLongPtrW(window_, GWL_EXSTYLE);
        return hidden_to_taskbar_ && IsIconic(window_) && IsWindowVisible(window_) &&
            (extended & WS_EX_APPWINDOW) != 0 &&
            (extended & (WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) == 0 &&
            timer_id_ == 0 && !gap_tracking_ && !mouse_tracked_ && !tooltip_active_;
    };
    if (!dock_style()) {
        log_.write("Smoke taskbar initial dock style mismatch, extended style=",
            std::to_string(GetWindowLongPtrW(window_, GWL_EXSTYLE)), ", iconic=", std::to_string(IsIconic(window_)), ".");
        return E_FAIL;
    }
    hide_to_taskbar();
    // Late pointer/timer and fullscreen/display events cannot resurrect it.
    pointer_changed(true);
    sync_timer();
    apply_state(true);
    SendMessageW(window_, WM_TIMER, 100 + timer_generation_, 0);
    SendMessageW(window_, kFullscreenMessage, 0, 0);
    SendMessageW(window_, kReconfigureMessage, 0, 0);
    SendMessageW(window_, kDesktopSwitchMessage, 0, 0);
    if (!minimized_style()) {
        log_.write("Smoke taskbar Hide failed: minimized state/styles did not survive background events.");
        return E_FAIL;
    }
    SendMessageW(window_, WM_SYSCOMMAND, SC_RESTORE, 0);
    const auto expected = configuration_.dock.auto_hide
        ? launcher::DockState::collapsed : launcher::DockState::expanded;
    if (!dock_style() || !verify_native_state(expected) || active_tab_ != original_tab) {
        log_.write("Smoke taskbar restore failed: the dock state/styles or selected tab changed.");
        return E_FAIL;
    }
    // Some Shell restoration paths call ShowWindow instead of SC_RESTORE.
    hide_to_taskbar();
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    if (!dock_style() || !verify_native_state(expected) || active_tab_ != original_tab) {
        log_.write("Smoke direct taskbar restore failed.");
        return E_FAIL;
    }
    if (effective_.outer_shadow_scale > 0) {
        // Display refresh normally hides the smoke fixture. Show it to test
        // the real shadow window and the Z-order changes of a modal dialog.
        ShowWindow(window_, SW_SHOWNOACTIVATE);
        peek_.set_menu_open(true);
        apply_state(true);
        const auto shadow = ambient_.window();
        const auto follows = [&] {
            const auto style = GetWindowLongPtrW(shadow, GWL_EXSTYLE);
            constexpr auto required = WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE;
            const auto dock = GetWindowLongPtrW(window_, GWL_EXSTYLE);
            const bool match = IsWindowVisible(shadow) && (style & required) == required &&
                !((style ^ dock) & WS_EX_TOPMOST);
            if (!match) {
                log_.write("Smoke ambient styles, dock=", std::to_string(dock), ", shadow=",
                    std::to_string(style), ", visible=", std::to_string(IsWindowVisible(shadow)), ".");
            }
            return match;
        };
        bool valid = follows();
        for (const auto order : {HWND_NOTOPMOST, HWND_TOPMOST}) {
            SetWindowPos(window_, order, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
            valid &= follows();
        }
        peek_.set_suppressed(true);
        apply_state(true);
        if (!valid || IsWindowVisible(shadow)) {
            log_.write("Smoke ambient shadow failed: visibility, input transparency or Z order.");
            return E_FAIL;
        }
    }
    log_.write("Smoke taskbar Hide/restore passed: manual hiding, background events, both restore paths, preserved selection.");
    return S_OK;
}

HRESULT Window::Impl::verify_snapshot_copy()
{
    ComPtr<IWICBitmap> snapshot;
    HRESULT result = copy_window_image(snapshot);
    if (FAILED(result)) { return result; }
    UINT width = 0;
    UINT height = 0;
    result = snapshot->GetSize(&width, &height);
    if (FAILED(result)) { return result; }
    RECT client{};
    if (!GetClientRect(window_, &client) || !std::cmp_equal(width, client.right) ||
            !std::cmp_equal(height, client.bottom) || !width || height > UINT_MAX / 4 / width) { return E_FAIL; }
    const UINT size = width * height * 4;
    std::vector<BYTE> copied(size);
    std::vector<BYTE> expected(size);
    result = snapshot->CopyPixels(nullptr, width * 4, size, copied.data());
    if (SUCCEEDED(result)) {
        result = motion_active_ && motion_frame_
            ? motion_frame_->CopyPixels(&motion_crop_, width * 4, size, expected.data())
            : window_bitmap_->CopyPixels(nullptr, width * 4, size, expected.data());
    }
    if (effective_.outer_shadow_scale > 0 && expansion_ > 0) {
        const int intensity = std::lround(expansion_ * 255);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                auto& a = expected[(y * width + x) * 4 + 3];
                const int shadow = ambient_.alpha_at(x + (motion_active_ ? motion_crop_.X : 0),
                    y + (motion_active_ ? motion_crop_.Y : 0));
                a = static_cast<BYTE>(a + std::lround((255 - a) * shadow * intensity / 65025.0));
            }
        }
    }
    if (SUCCEEDED(result) && copied != expected) { result = E_FAIL; }
    log_.result("Smoke window snapshot pixels and dimensions", result);
    return result;
}

} // namespace launcher::app
