// Launcher - src/window_scroll.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "window_geometry.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace launcher::app {

// Painting and hit testing share physical client rectangles. Keep the bars
// on the clipped face, stopping at the margins reserved for exterior shadows.
std::array<Window::Impl::ScrollControl, 4> Window::Impl::scroll_controls() const noexcept
{
    std::array<ScrollControl, 4> controls{};
    if (placement_.limit == PixelOffset{} || motion_active_ || expansion_ != 1 ||
            peek_.state() != DockState::expanded)  return controls;

    const auto viewport = native_destination(DockState::expanded);
    const auto face = placement_.expanded;
    const int left = face.left - viewport.left, right = face.right - viewport.left;
    const int top = face.top - viewport.top, bottom = face.bottom - viewport.top;
    const int stroke = pixels(3, dpi_);
    const int length = pixels(32, dpi_);
    const int reach = pixels(21, dpi_);
    const int w = std::min(length, right - left), h = std::min(length, bottom - top);
    const int x = left + (right - left - w) / 2, y = top + (bottom - top - h) / 2;
    const int dx = std::min(reach, (right - left) / 2);
    const int dy = std::min(reach, (bottom - top) / 2);
    const auto [sx, sy] = placement_.origin;
    if (sx > 0) {
        controls[0] = {Edge::left, {left, top, left + stroke, bottom}, {left, y, left + dx, y + h}};
    }
    if (sx < placement_.limit.x) {
        controls[1] = {Edge::right, {right - stroke, top, right, bottom}, {right - dx, y, right, y + h}};
    }
    if (sy > 0) {
        controls[2] = {Edge::top, {left, top, right, top + stroke}, {x, top, x + w, top + dy}};
    }
    if (sy < placement_.limit.y) {
        controls[3] = {Edge::bottom, {left, bottom - stroke, right, bottom}, {x, bottom - dy, x + w, bottom}};
    }
    return controls;
}

std::optional<Edge> Window::Impl::scroll_at(POINT client) const noexcept
{
    if (placement_.limit == PixelOffset{})  return std::nullopt;
    for (const auto& control : scroll_controls()) {
        if (PtInRect(&control.button, client) || PtInRect(&control.bar, client))  return control.edge;
    }
    return std::nullopt;
}

// Mouse releases and hover probes can lie outside the window but still
// land inside a scrolled-off icon when mapped to full drawing coordinates.
bool Window::Impl::drawer_point(POINT client) const noexcept
{
    if (placement_.limit == PixelOffset{})  return true;
    RECT viewport{};
    return GetClientRect(window_, &viewport) && PtInRect(&viewport, client) && !scroll_at(client);
}

// The end of a wide page can extend far beyond the last tab. Returning
// only along the depth axis could leave a completely transparent handle.
void Window::Impl::reveal_active_tab() noexcept
{
    placement_.reveal_tabs(configuration_.dock.edge);
    if (placement_.limit == PixelOffset{} || tabs_.empty())  return;
    const auto head = layout_to_view_dip_rect(tabs_[active_tab_].logical_bounds);
    const auto& view = placement_.expanded;
    const auto shift = [](int start, int end, int origin, int extent) {
        if (end - start > extent)  return start - origin;
        return std::clamp(origin, end - extent, start) - origin;
    };
    placement_.scroll_by(
        shift(pixels(head.left, dpi_), pixels(head.right, dpi_), placement_.origin.x, view.right - view.left),
        shift(pixels(head.top, dpi_), pixels(head.bottom, dpi_), placement_.origin.y, view.bottom - view.top));
}

void Window::Impl::scroll_drawer(Edge direction)
{
    if (!icon_tooltips_permitted() || drag_)  return;
    const auto before = placement_.origin;
    const int step = pixels(drawn_icon_size_dip_, dpi_) + effective_.icon_gap_px;
    // A single cell could exceed the viewport. Keep some overlap in that case.
    const auto& view = placement_.expanded;
    const int dx = std::min(step, std::max(1, view.right - view.left - pixels(48, dpi_)));
    const int dy = std::min(step, std::max(1, view.bottom - view.top - pixels(48, dpi_)));
    switch (direction) {
    case Edge::left:   placement_.scroll_by(-dx, 0); break;
    case Edge::right:  placement_.scroll_by(dx, 0); break;
    case Edge::top:    placement_.scroll_by(0, -dy); break;
    case Edge::bottom: placement_.scroll_by(0, dy); break;
    }
    if (before == placement_.origin)  return;
    clear_icon_tooltips();
    render_offset_px_.x += placement_.origin.x - before.x;
    render_offset_px_.y += placement_.origin.y - before.y;
    ambient_.invalidate();
    if (FAILED(render())) {
        recover_drawing();
        return;
    }
    sync_icon_tooltips();
    if (!smoke_mode_)  sync_hover();
}

void Window::Impl::draw_scroll_controls()
{
    if (placement_.limit == PixelOffset{})  return;
    const float dip = 96.0F / static_cast<float>(dpi_);
    const auto rect = [dip](RECT r) {
        return D2D1::RectF(r.left * dip, r.top * dip, r.right * dip, r.bottom * dip);
    };
    drawing_target_->SetTransform(D2D1::Matrix3x2F::Identity());
    for (const auto& control : scroll_controls()) {
        if (IsRectEmpty(&control.bar))  continue;
        outline_->SetColor(D2D1::ColorF(0xD51A25));
        drawing_target_->FillRectangle(rect(control.bar), outline_.Get());
        auto button = rect(control.button);
        const float x = (button.left + button.right) / 2;
        const float y = (button.top + button.bottom) / 2;
        // Extend the outer pair of rounded corners beyond the viewport.
        const float radius = 5.0F;
        float dx = 0, dy = 0;
        switch (control.edge) {
        case Edge::left:   dx = -1; button.left -= radius; break;
        case Edge::right:  dx = 1; button.right += radius; break;
        case Edge::top:    dy = -1; button.top -= radius; break;
        case Edge::bottom: dy = 1; button.bottom += radius; break;
        }
        drawing_target_->FillRoundedRectangle(D2D1::RoundedRect(button, radius, radius), outline_.Get());
        outline_->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        const auto tip = D2D1::Point2F(x + 3 * dx, y + 3 * dy);
        for (float side : {-5.0F, 5.0F}) {
            const auto tail = D2D1::Point2F(x - 2 * dx + side * dy, y - 2 * dy + side * dx);
            drawing_target_->DrawLine(tip, tail, outline_.Get(), 2);
        }
    }
}

} // namespace launcher::app
