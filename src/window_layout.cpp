// Launcher - src/window_layout.cpp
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

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace launcher::app {

namespace {

constexpr float kTabExtraBaselinePaddingEm = 0.2F;

} // namespace

bool Window::Impl::vertical() const noexcept
{
    return configuration_.dock.edge == launcher::Edge::left ||
        configuration_.dock.edge == launcher::Edge::right;
}

bool Window::Impl::tabs_above_page() const noexcept
{
    return configuration_.dock.edge == launcher::Edge::bottom;
}

bool Window::Impl::reverse_tab_text() const noexcept
{
    if (!vertical() || configuration_.appearance.tab_text_direction == launcher::TabTextDirection::automatic) { return false; }
    const bool top_down = configuration_.appearance.tab_text_direction == launcher::TabTextDirection::top_to_bottom;
    return top_down != (configuration_.dock.edge == launcher::Edge::right);
}

D2D1::Matrix3x2F Window::Impl::tab_text_transform(D2D1_RECT_F head) const noexcept
{
    return reverse_tab_text() ? D2D1::Matrix3x2F::Rotation(180.0F,
        D2D1::Point2F((head.left + head.right) * 0.5F, (head.top + head.bottom) * 0.5F))
        : D2D1::Matrix3x2F::Identity();
}

D2D1_POINT_2F Window::Impl::prism_view_direction() const noexcept
{
    const bool reverse = configuration_.appearance.reverse_thickness;
    return D2D1::Point2F(reverse && vertical() ? -1.0F : 1.0F,
        reverse && !vertical() ? -1.0F : 1.0F);
}

D2D1_POINT_2F Window::Impl::view_to_canvas_vector(float x, float y) const noexcept
{
    const auto orientation = canvas_to_view_transform();
    return D2D1::Point2F(x * orientation._11 + y * orientation._12,
        x * orientation._21 + y * orientation._22);
}

// Coordinate spaces are distinct from units:
// - Page grid: configured (column, row) indices; flow is defined here.
// - Layout DIPs: parallel to the dock edge, depth from tabs into the page.
// - Canvas DIPs: upright drawing axes used by tab shapes and text.
// - View DIPs: oriented full view, before fitting and collapsed clipping.
// - Client pixels: native window-local coordinates after the viewport.
// - Screen pixels: desktop coordinates, converted with ClientToScreen.
D2D1_POINT_2F Window::Impl::layout_to_canvas_dip_point(float parallel, float depth) const noexcept
{
    const float total_depth = panel_depth_dip_ + tab_depth_dip_;
    return tabs_above_page()
        ? D2D1::Point2F(parallel, depth)
        : D2D1::Point2F(parallel, total_depth - depth);
}

D2D1::Matrix3x2F Window::Impl::canvas_to_view_transform() const noexcept
{
    const float total_depth = panel_depth_dip_ + tab_depth_dip_;
    switch (configuration_.dock.edge) {
    case launcher::Edge::right:
        return D2D1::Matrix3x2F(0.0F, 1.0F, -1.0F, 0.0F, total_depth, 0.0F);
    case launcher::Edge::left:
        return D2D1::Matrix3x2F(0.0F, -1.0F, 1.0F, 0.0F, 0.0F, parallel_span_dip_);
    case launcher::Edge::top:
    case launcher::Edge::bottom:
        return D2D1::Matrix3x2F::Identity();
    }
    return D2D1::Matrix3x2F::Identity();
}

D2D1_POINT_2F Window::Impl::layout_to_view_dip_point(float parallel, float depth) const noexcept
{
    return canvas_to_view_transform().TransformPoint(layout_to_canvas_dip_point(parallel, depth));
}

D2D1_RECT_F Window::Impl::layout_to_canvas_dip_rect(D2D1_RECT_F logical) const noexcept
{
    const auto first = layout_to_canvas_dip_point(logical.left, logical.top);
    const auto last = layout_to_canvas_dip_point(logical.right, logical.bottom);
    return D2D1::RectF(std::min(first.x, last.x), std::min(first.y, last.y),
        std::max(first.x, last.x), std::max(first.y, last.y));
}

D2D1_RECT_F Window::Impl::layout_to_view_dip_rect(D2D1_RECT_F logical) const noexcept
{
    const auto first = layout_to_view_dip_point(logical.left, logical.top);
    const auto last = layout_to_view_dip_point(logical.right, logical.bottom);
    return D2D1::RectF(std::min(first.x, last.x), std::min(first.y, last.y),
        std::max(first.x, last.x), std::max(first.y, last.y));
}

std::array<D2D1_POINT_2F, 6> Window::Impl::tab_canvas_dip_points(const TabVisual& tab) const noexcept
{
    const auto& bounds = tab.logical_bounds;
    const float slope = std::min(tab_slope_dip_, (bounds.right - bounds.left) * 0.5F);
    return {{layout_to_canvas_dip_point(bounds.left + slope, bounds.top),
        layout_to_canvas_dip_point(bounds.right - slope, bounds.top),
        layout_to_canvas_dip_point(bounds.right, bounds.bottom),
        layout_to_canvas_dip_point(bounds.right, tab_depth_dip_),
        layout_to_canvas_dip_point(bounds.left, tab_depth_dip_),
        layout_to_canvas_dip_point(bounds.left, bounds.bottom)}};
}

D2D1_RECT_F Window::Impl::grid_cell_view_dip_bounds(std::size_t page_column, std::size_t page_row) const noexcept
{
    // A page row appears as a view column on vertical edges. Reflect the
    // Left grid along both layout axes: row zero is the leftmost view column,
    // and its cells fill downward. Tab/text orientation stays independent.
    const bool reflect_left_grid = configuration_.dock.edge == launcher::Edge::left;
    const auto layout_column = reflect_left_grid
        ? layout_.columns - 1 - page_column : page_column;
    const auto layout_row = reflect_left_grid
        ? layout_.rows - 1 - page_row : page_row;
    const float step = drawn_icon_size_dip_ + icon_gap_dip_;
    const float left = icon_gap_dip_ + static_cast<float>(layout_column) * step;
    const float top = tab_depth_dip_ + icon_gap_dip_ + static_cast<float>(layout_row) * step;
    return layout_to_view_dip_rect(D2D1::RectF(left, top,
        left + drawn_icon_size_dip_, top + drawn_icon_size_dip_));
}

float Window::Impl::tab_extra_baseline_padding_dip() const noexcept
{
    if (configuration_.dock.edge == launcher::Edge::left) {
        // Keep the extra room at one physical pixel after DPI and fitting.
        return 96.0F / (static_cast<float>(dpi_) * fit_scale_);
    }
    return tabs_above_page()
        ? kTabExtraBaselinePaddingEm * effective_.text_size_dip : 0.0F;
}

D2D1_RECT_F Window::Impl::tab_label_bounds(D2D1_RECT_F bounds) const noexcept
{
    const float parallel_padding = std::min(tab_label_padding_dip_,
        (bounds.right - bounds.left) * 0.25F);
    return D2D1::RectF(bounds.left + parallel_padding, bounds.top,
        bounds.right - parallel_padding, bounds.bottom - tab_extra_baseline_padding_dip());
}

float Window::Impl::sheet_thickness_dip() const noexcept
{
    // Thickness follows monitor DPI only. Undo the common fit transform so
    // a change in icon/panel size cannot change the final physical width.
    const double density = static_cast<double>(dpi_) / 96.0;
    return static_cast<float>(sheet_thickness_pixels() / (density * fit_scale_));
}

long Window::Impl::sheet_thickness_pixels() const noexcept
{
    return std::lround(effective_.thickness_dip * static_cast<double>(dpi_) / 96.0);
}

int Window::Impl::prism_frame_padding_px() const noexcept
{
    return static_cast<int>(sheet_thickness_pixels()) * 4;
}

launcher::PixelRect Window::Impl::native_destination(launcher::DockState state) const noexcept
{
    return launcher::dock_viewport(state == launcher::DockState::collapsed ? placement_.collapsed : placement_.expanded,
        pixel_rect(monitor_.information.rcWork), prism_frame_padding_px());
}

float Window::Impl::prism_outer_wall_dip() const noexcept
{
    // Reserve the wall's projection toward the outer tab rows, including
    // the reversed view. Text direction is independent of this geometry.
    const auto orientation = canvas_to_view_transform();
    const auto direction = prism_view_direction();
    const float outward = tabs_above_page() ? -1.0F : 1.0F;
    return sheet_thickness_dip() * std::max(0.0F, outward *
        (direction.x * orientation._21 + direction.y * orientation._22));
}

void Window::Impl::create_text_format()
{
    ComPtr<IDWriteFontCollection> classic_collection;
    HRESULT result = write_factory_->GetSystemFontCollection(classic_collection.GetAddressOf());
    if (FAILED(result)) {
        throw std::runtime_error("Cannot read the installed font families.");
    }
    ComPtr<IDWriteFactory6> modern_factory;
    ComPtr<IDWriteFontCollection2> typographic_collection;
    if (SUCCEEDED(write_factory_.As(&modern_factory))) {
        result = modern_factory->GetSystemFontCollection(FALSE,
            DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, typographic_collection.GetAddressOf());
        if (FAILED(result)) {
            log_.result("Typographic font collection unavailable; classic fallback", result);
            typographic_collection.Reset();
        }
    }
    std::vector<std::wstring> candidates{utf16(effective_.font_family)};
    candidates.emplace_back(L"Segoe UI");
    std::wstring selected;
    ComPtr<IDWriteFontCollection> selected_collection;
    bool typographic = false;
    for (const auto& family : candidates) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (typographic_collection) {
            result = typographic_collection->FindFamilyName(family.c_str(), &index, &exists);
            if (SUCCEEDED(result) && exists) {
                selected = family;
                selected_collection = typographic_collection;
                typographic = true;
                break;
            }
        }
        exists = FALSE;
        result = classic_collection->FindFamilyName(family.c_str(), &index, &exists);
        if (SUCCEEDED(result) && exists) {
            selected = family;
            selected_collection = classic_collection;
            break;
        }
    }
    if (selected.empty()) {
        throw launcher::ConfigError("Neither the configured font nor Segoe UI is installed.");
    }
    ComPtr<IDWriteTextFormat> replacement;
    ComPtr<IDWriteTextFormat3> axis_format;
    if (modern_factory) {
        // Leave opsz unspecified. DirectWrite chooses it for the current
        // font size, including each live text-scale adjustment.
        const std::array<DWRITE_FONT_AXIS_VALUE, 4> axes{{
            {DWRITE_FONT_AXIS_TAG_WEIGHT, static_cast<float>(effective_.font_weight)},
            {DWRITE_FONT_AXIS_TAG_WIDTH, 100.0F},
            {DWRITE_FONT_AXIS_TAG_SLANT, 0.0F},
            {DWRITE_FONT_AXIS_TAG_ITALIC, 0.0F}}};
        result = modern_factory->CreateTextFormat(selected.c_str(), selected_collection.Get(),
            axes.data(), static_cast<UINT32>(axes.size()), effective_.text_size_dip,
            L"en-us", axis_format.GetAddressOf());
        if (SUCCEEDED(result)) {
            replacement = axis_format;
        }
    } else {
        result = write_factory_->CreateTextFormat(selected.c_str(), selected_collection.Get(),
            static_cast<DWRITE_FONT_WEIGHT>(effective_.font_weight), DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, effective_.text_size_dip, L"en-us",
            replacement.GetAddressOf());
        if (SUCCEEDED(result)) {
            // Optional on older Windows 10. Keep the configured classic
            // family and weight even when automatic axes are unavailable.
            replacement.As(&axis_format);
        }
    }
    bool automatic_optical = false;
    if (SUCCEEDED(result) && axis_format) {
        result = axis_format->SetAutomaticFontAxes(DWRITE_AUTOMATIC_FONT_AXES_OPTICAL_SIZE);
        automatic_optical = SUCCEEDED(result) &&
            (axis_format->GetAutomaticFontAxes() & DWRITE_AUTOMATIC_FONT_AXES_OPTICAL_SIZE) != 0;
        if (SUCCEEDED(result) && !automatic_optical) {
            result = E_FAIL;
        }
    }
    if (SUCCEEDED(result)) {
        result = replacement->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (SUCCEEDED(result)) {
        result = replacement->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (SUCCEEDED(result)) {
        result = replacement->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (SUCCEEDED(result)) {
        ComPtr<IDWriteInlineObject> ellipsis;
        result = write_factory_->CreateEllipsisTrimmingSign(replacement.Get(), ellipsis.GetAddressOf());
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        if (SUCCEEDED(result)) { result = replacement->SetTrimming(&trimming, ellipsis.Get()); }
    }
    if (FAILED(result)) {
        throw std::runtime_error("Cannot create the configured tab font.");
    }
    text_format_ = std::move(replacement);
    if (selected != resolved_font_family_ || typographic != typographic_font_family_ ||
            automatic_optical != automatic_optical_size_) {
        log_.write("Tab font family: ", utf8(selected), "; weight=",
            std::to_string(effective_.font_weight), "; collection=",
            (typographic ? "typographic" : "classic"), "; automatic-optical-size=",
            (automatic_optical ? "enabled" : "unavailable"), ".");
    }
    resolved_font_family_ = std::move(selected);
    typographic_font_family_ = typographic;
    automatic_optical_size_ = automatic_optical;
}

void Window::Impl::calculate_layout(bool strict_fit)
{
    // Native tools retain pointers to the owned labels in icons_. Unregister
    // every tool before releasing or moving the corresponding drawing view.
    clear_icon_tooltips();
    icons_.clear();
    // Derive every tab dimension from the effective font em, so changing
    // the configured points and adjusting text at runtime behave alike.
    const float em = effective_.text_size_dip;
    tab_slope_dip_ = 0.5F * em;
    tab_label_padding_dip_ = 0.75F * em;
    std::vector<float> label_widths;
    float line_height = effective_.text_size_dip;
    for (std::size_t index = 0; index < configuration_.tabs.size(); ++index) {
        const auto& tab = configuration_.tabs[index];
        const auto label = utf16(index == active_tab_ || tab.short_name.empty()
            ? tab.name : tab.short_name);
        ComPtr<IDWriteTextLayout> text;
        HRESULT result = write_factory_->CreateTextLayout(label.c_str(),
            static_cast<UINT32>(label.size()), text_format_.Get(), 4096.0F,
            4096.0F, text.GetAddressOf());
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(result)) {
            result = text->GetMetrics(&metrics);
        }
        if (FAILED(result)) {
            throw std::runtime_error("Cannot measure the tab labels.");
        }
        label_widths.push_back(metrics.widthIncludingTrailingWhitespace);
        line_height = std::max(line_height, metrics.height);
    }
    const float row_overlap = 0.25F * em;
    const float horizontal_overlap = tab_slope_dip_;
    const float active_rise = kTabActiveRiseEm * em;
    const RECT work = monitor_.information.rcWork;
    const float pixel_to_dip = 96.0F / static_cast<float>(dpi_);
    const float available_parallel = static_cast<float>(vertical()
        ? work.bottom - work.top : work.right - work.left) * pixel_to_dip;
    const float available_depth = static_cast<float>(vertical()
        ? work.right - work.left : work.bottom - work.top) * pixel_to_dip;
    const float gap_dip = static_cast<float>(effective_.icon_spacing_px) * pixel_to_dip;
    if ((static_cast<float>(layout_.columns) + 1.0F) * gap_dip +
            static_cast<float>(layout_.columns) * pixel_to_dip > available_parallel ||
        (static_cast<float>(layout_.rows) + 1.0F) * gap_dip +
            static_cast<float>(layout_.rows) * pixel_to_dip >= available_depth) {
        throw launcher::ConfigError("The fixed icon spacing does not fit this display. "
            "Reduce spacing or the grid dimensions.");
    }
    const auto build = [&](float candidate_scale) {
        fit_scale_ = candidate_scale;
        tab_label_padding_dip_ = 0.75F * em + sheet_thickness_dip();
        const float baseline_inset = tab_extra_baseline_padding_dip();
        const float depth = line_height + kTabVerticalPaddingEm * em + baseline_inset;
        // Grow the Left heads below the text, preserving the row pitch and
        // label positions even when multiple rows overlap.
        const float left_inset = configuration_.dock.edge == launcher::Edge::left ? baseline_inset : 0.0F;
        const float wall = prism_outer_wall_dip();
        // Later rows must not spend the earlier row's capital-letter room
        // on a visible side wall. Reserve its projection plus one pixel of
        // separation in the pitch, keeping the font and head depth intact.
        const float edge_clearance = wall > 0.0F ? wall + pixel_to_dip / candidate_scale : 0.0F;
        // Reversing the label puts descenders on the overlapping side.
        // Retain the full line box there instead of borrowing its cap gap.
        const float row_step = depth - (reverse_tab_text() ? 0.0F : row_overlap + left_inset) + edge_clearance;
        tabs_.clear();
        tab_draw_order_.clear();
        // The drawing still uses its common fit transform. Inflate the
        // canonical gap by its inverse, leaving an exact physical-pixel
        // gap after fitting. Snap icon sizes and the panel/tab boundary
        // to physical pixels so every cell edge shares that pixel grid.
        const float rendered_icon_pixels = std::max(1.0F, std::floor(
            effective_.icon_size_dip * candidate_scale / pixel_to_dip + 0.5F));
        drawn_icon_size_dip_ = rendered_icon_pixels * pixel_to_dip / candidate_scale;
        icon_gap_dip_ = gap_dip / candidate_scale;
        parallel_span_dip_ = static_cast<float>(layout_.columns) * drawn_icon_size_dip_ +
            (static_cast<float>(layout_.columns) + 1.0F) * icon_gap_dip_;
        panel_depth_dip_ = static_cast<float>(layout_.rows) * drawn_icon_size_dip_ +
            (static_cast<float>(layout_.rows) + 1.0F) * icon_gap_dip_;
        float parallel = 0.0F;
        std::size_t row = 0;
        for (std::size_t index = 0; index < configuration_.tabs.size(); ++index) {
            const auto& tab = configuration_.tabs[index];
            const std::wstring visible_label = utf16(index == active_tab_ || tab.short_name.empty()
                ? tab.name : tab.short_name);
            const float tab_span = std::min(parallel_span_dip_, std::max(3.75F * em,
                label_widths[index] + 2.0F * tab_label_padding_dip_ + pixel_to_dip / candidate_scale));
            if (parallel > 0.0F && parallel + tab_span > parallel_span_dip_) {
                ++row;
                parallel = 0.0F;
            }
            tabs_.push_back(TabVisual{visible_label, &tab.colors,
                {}, D2D1::RectF(parallel, active_rise + static_cast<float>(row) * row_step,
                    parallel + tab_span, active_rise + static_cast<float>(row) * row_step + depth), row});
            parallel += std::max(tab_span - horizontal_overlap, tab_span * 0.5F);
        }
        // One rise accommodates the taller active head; a second adds
        // visible leading before its first overflow row. Further overflow
        // rows retain the regular pitch instead of accumulating this gap.
        const float inner_row_leading = row > 0 ? 2.0F * active_rise : 0.0F;
        const float raw_tab_depth = active_rise + static_cast<float>(row) * row_step +
            inner_row_leading + depth;
        tab_depth_dip_ = std::ceil(raw_tab_depth * candidate_scale / pixel_to_dip) *
            pixel_to_dip / candidate_scale;
        const auto selected_row = tabs_[active_tab_].row;
        for (std::size_t index = 0; index < tabs_.size(); ++index) {
            auto& tab = tabs_[index];
            // Lift the selected row against the panel while keeping all
            // other rows in their original relative order.
            tab.row = tab.row == selected_row ? row :
                tab.row - (tab.row > selected_row ? 1 : 0);
            tab.logical_bounds.top = active_rise + static_cast<float>(tab.row) * row_step +
                (tab.row == row ? inner_row_leading : 0.0F);
            tab.logical_bounds.bottom = tab.logical_bounds.top + depth;
            if (tab.row == row) {
                tab.logical_bounds.bottom = tab_depth_dip_;
            }
            if (index == active_tab_) {
                tab.logical_bounds.top -= active_rise;
            }
        }
        // Stagger rows away from the page by half a sloped end per row.
        // Preserve label widths and use one step that fits every row.
        float row_stagger = tab_slope_dip_ * 0.5F;
        for (const auto& tab : tabs_) {
            const auto rows_from_page = row - tab.row;
            if (rows_from_page > 0) {
                row_stagger = std::min(row_stagger,
                    std::max(0.0F, parallel_span_dip_ - tab.logical_bounds.right) /
                        static_cast<float>(rows_from_page));
            }
        }
        for (auto& tab : tabs_) {
            const float offset = static_cast<float>(row - tab.row) * row_stagger;
            tab.logical_bounds.left += offset;
            tab.logical_bounds.right += offset;
        }
        // Inner rows cover the outer stems. Reverse only the overlap within
        // each row, keeping the selected page in front and the labels in place.
        const bool reverse = configuration_.appearance.reverse_stacking_order;
        for (std::size_t index = 0; index < tabs_.size(); ++index) {
            tab_draw_order_.push_back(reverse ? tabs_.size() - 1 - index : index);
        }
        std::stable_sort(tab_draw_order_.begin(), tab_draw_order_.end(),
            [this](std::size_t first, std::size_t second) {
                if (tabs_[first].row != tabs_[second].row) {
                    return tabs_[first].row < tabs_[second].row;
                }
                return second == active_tab_ && first != active_tab_;
            });
        return parallel_span_dip_ * candidate_scale <= available_parallel + 0.001F &&
            (panel_depth_dip_ + tab_depth_dip_) * candidate_scale <= available_depth + 0.001F;
    };
    if (!build(1.0F)) {
        if (strict_fit) {
            throw launcher::ConfigError("The configured grid and tabs do not fit this display. "
                "Reduce icon size, spacing or the grid dimensions.");
        }
        float lower = std::min(1.0F, pixel_to_dip / effective_.icon_size_dip);
        float upper = 1.0F;
        if (!build(lower)) {
            throw launcher::ConfigError("The fixed icon spacing and tab strip do not fit this "
                "display even with one-pixel icons. Reduce spacing or the grid dimensions.");
        }
        for (unsigned iteration = 0; iteration < 24; ++iteration) {
            const float middle = (lower + upper) * 0.5F;
            if (build(middle)) { lower = middle; }
            else { upper = middle; }
        }
        build(lower);
    }
    const float total_depth = tab_depth_dip_ + panel_depth_dip_;
    width_dip_ = vertical() ? total_depth : parallel_span_dip_;
    height_dip_ = vertical() ? parallel_span_dip_ : total_depth;
    panel_bounds_ = layout_to_view_dip_rect(D2D1::RectF(0.0F, tab_depth_dip_,
        parallel_span_dip_, total_depth));
    for (auto& tab : tabs_) {
        auto full_bounds = tab.logical_bounds;
        full_bounds.bottom = tab_depth_dip_;
        tab.bounds = layout_to_view_dip_rect(full_bounds);
    }
    if (!configuration_.tabs.empty()) {
        const auto& active_tab = configuration_.tabs[active_tab_];
        for (const auto& placement : layout_.tabs[active_tab_].placements) {
            const auto& item = active_tab.items.at(placement.item_index);
            if (item.kind != launcher::ItemKind::icon) {
                continue;
            }
            icons_.push_back(IconVisual{item.icon_source, utf16(item.label),
                grid_cell_view_dip_bounds(placement.column, placement.row), {}, {}, placement.item_index,
                utf16(item.label)});
        }
    }
}

} // namespace launcher::app
