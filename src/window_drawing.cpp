// Launcher - src/window_drawing.cpp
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
#include "shadow_masks.hpp"
#include "launcher/hover.hpp"
#include "launcher/png.hpp"
#include "launcher/jmd_files.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <system_error>

namespace launcher::app {

namespace {

D2D1_COLOR_F color_rgb(std::uint32_t color)
{
    const auto component = [](std::uint32_t value) {
        return static_cast<float>(value) / 255.0F;
    };
    return D2D1::ColorF(component((color >> 16) & 0xffU),
        component((color >> 8) & 0xffU), component(color & 0xffU));
}

} // namespace

HRESULT Window::Impl::render_preview(const std::filesystem::path& path, std::size_t page)
{
    if (std::filesystem::exists(path)) { return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS); }
    if (page >= tabs_.size() || !select_tab(page)) { return E_INVALIDARG; }
    peek_ = launcher::PeekController(true);
    peek_.set_menu_open(true);
    apply_state(true);
    if (!settle_version_discovery()) { return E_FAIL; }
    discard_device_resources();
    // Export the full silhouette, including walls and exterior shadows.
    const int padding = prism_frame_padding_px() +
        (effective_.outer_shadow_scale > 0 ? AmbientShadow::padding(dpi_) : 0);
    render_offset_px_ = {-padding, -padding};
    const auto size = bitmap_size(pixels(width_dip_, dpi_), pixels(height_dip_, dpi_), padding);
    // Preview exports include the complete page, unlike the monitor-sized
    // live frame. Reject impractically large exports before WIC allocates.
    constexpr UINT max_pixels = 64u * 1024 * 1024;
    if (size.width > max_pixels / size.height)  return E_OUTOFMEMORY;
    HRESULT result = wic_factory_->CreateBitmap(size.width, size.height, GUID_WICPixelFormat32bppPBGRA,
        WICBitmapCacheOnLoad, preview_bitmap_.GetAddressOf());
    if (SUCCEEDED(result)) { result = render(); }
    if (SUCCEEDED(result) && effective_.outer_shadow_scale > 0) {
        result = ambient_.prepare(preview_bitmap_.Get(), dpi_, effective_.outer_shadow_scale);
        if (SUCCEEDED(result)) { result = ambient_.composite(preview_bitmap_.Get(), nullptr, 1.0); }
    }
    if (SUCCEEDED(result)) { result = launcher::write_png(wic_factory_.Get(), preview_bitmap_.Get(), path, dpi_, files_); }
    log_.result("Drawing preview export", result);
    return result;
}

HRESULT Window::Impl::create_device_resources()
{
    if (preview_bitmap_ && drawing_target_) { return S_OK; }
    RECT client{};
    if (!GetClientRect(window_, &client)) { return HRESULT_FROM_WIN32(GetLastError()); }
    const auto size = bitmap_size(client.right - client.left, client.bottom - client.top);
    if (!preview_bitmap_) {
        if (window_bitmap_ && drawing_target_) {
            const auto cached = drawing_target_->GetPixelSize();
            if (cached.width == size.width && cached.height == size.height) { return S_OK; }
            discard_device_resources();
        }
        HRESULT result = wic_factory_->CreateBitmap(size.width, size.height, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapCacheOnLoad, window_bitmap_.ReleaseAndGetAddressOf());
        if (FAILED(result)) { return result; }
    }
    IWICBitmap* bitmap = preview_bitmap_ ? preview_bitmap_.Get() : window_bitmap_.Get();
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_), static_cast<float>(dpi_));
    HRESULT result = d2d_factory_->CreateWicBitmapRenderTarget(bitmap, properties, drawing_target_.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    result = drawing_target_->CreateSolidColorBrush(D2D1::ColorF(0xC98084),
        outline_.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = drawing_target_->CreateSolidColorBrush(D2D1::ColorF(0x131313),
            text_brush_.GetAddressOf());
    }
    if (FAILED(result)) {
        discard_device_resources();
        return result;
    }
    for (auto& icon : icons_) {
        if (icon.image) {
            result = drawing_target_->CreateBitmapFromWicBitmap(icon.image.Get(), nullptr,
                icon.bitmap.GetAddressOf());
            if (FAILED(result)) {
                log_.result("Direct2D icon bitmap failed", result);
                discard_device_resources();
                return result;
            }
        }
    }
    if (pending_overlay_image_) {
        const HRESULT overlay = drawing_target_->CreateBitmapFromWicBitmap(pending_overlay_image_.Get(), nullptr, pending_overlay_bitmap_.GetAddressOf());
        if (FAILED(overlay)) { log_.result("Pending version overlay bitmap unavailable", overlay); }
    }
    return S_OK;
}

void Window::Impl::discard_device_resources()
{
    for (auto& icon : icons_) {
        icon.bitmap.Reset();
    }
    pending_overlay_bitmap_.Reset();
    outline_.Reset();
    text_brush_.Reset();
    ambient_.invalidate();
    surfaces_.clear();
    drawing_target_.Reset();
    window_bitmap_.Reset();
}

HRESULT Window::Impl::gradient(std::span<const D2D1_GRADIENT_STOP> stops,
    D2D1_POINT_2F first, D2D1_POINT_2F last,
    ComPtr<ID2D1LinearGradientBrush>& brush)
{
    ComPtr<ID2D1GradientStopCollection> collection;
    HRESULT result = drawing_target_->CreateGradientStopCollection(stops.data(),
        static_cast<UINT32>(stops.size()), collection.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = drawing_target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(first, last),
            collection.Get(), brush.GetAddressOf());
    }
    return result;
}

HRESULT Window::Impl::polygon_geometry(std::span<const D2D1_POINT_2F> points, ComPtr<ID2D1PathGeometry>& geometry)
{
    HRESULT result = d2d_factory_->CreatePathGeometry(geometry.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    ComPtr<ID2D1GeometrySink> sink;
    result = geometry->Open(sink.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    sink->BeginFigure(points.front(),
        D2D1_FIGURE_BEGIN_FILLED);
    for (std::size_t index = 1; index < points.size(); ++index) {
        sink->AddLine(points[index]);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    result = sink->Close();
    return result;
}

// Bound the mask before allocation. Casters live in unrotated canvas pixels,
// so map the visible rectangle back through the quarter turn on side docks.
PixelRect Window::Impl::shadow_clip() const noexcept
{
    const auto size = drawing_target_->GetPixelSize();
    const int x = render_offset_px_.x, y = render_offset_px_.y;
    const int right = x + static_cast<int>(size.width), bottom = y + static_cast<int>(size.height);
    const int depth = pixels(panel_depth_dip_ + tab_depth_dip_, dpi_);
    const int span = pixels(parallel_span_dip_, dpi_);
    switch (configuration_.dock.edge) {
    case Edge::left:  return {span - bottom, x, span - y, right};
    case Edge::right: return {y, depth - right, bottom, depth - x};
    default:          return {x, y, right, bottom};
    }
}

HRESULT Window::Impl::prepare_surface(std::size_t index)
{
    const auto& tab = tabs_[index];
    const bool active = index == active_tab_;
    const auto points = tab_canvas_dip_points(tab);
    std::vector<D2D1_POINT_2F> outline(points.begin(), points.end());
    if (active) {
        // The active head and page share one face, without an internal edge.
        const float far_edge = tab_depth_dip_ + panel_depth_dip_;
        outline = {points[0], points[1], points[2], points[3],
            layout_to_canvas_dip_point(parallel_span_dip_, tab_depth_dip_),
            layout_to_canvas_dip_point(parallel_span_dip_, far_edge),
            layout_to_canvas_dip_point(0.0F, far_edge), layout_to_canvas_dip_point(0.0F, tab_depth_dip_), points[4], points[5]};
    }
    surfaces_.resize(tabs_.size());
    auto& cached = surfaces_[index];
    const auto& ramp = active ? tab.colors->page.gradient : tab.colors->tab.gradient;
    const bool same_outline = std::equal(outline.begin(), outline.end(), cached.outline.begin(), cached.outline.end(),
        [](D2D1_POINT_2F first, D2D1_POINT_2F second) { return first.x == second.x && first.y == second.y; });
    const auto clip = shadow_clip();
    if (!cached.brush || !same_outline || cached.stops != ramp || cached.shadow_clip != clip) {
        const auto started = std::chrono::steady_clock::now();
        std::vector<D2D1_GRADIENT_STOP> stops;
        stops.reserve(ramp.size());
        for (const auto& stop : ramp) { stops.push_back({stop.at, color_rgb(stop.rgb)}); }
        ComPtr<ID2D1LinearGradientBrush> candidate;
        HRESULT result = S_OK;
        if (active) {
            // Keep the tab and join at the clean first color; the oblique
            // gradient reaches across the page toward its far edge.
            const float ax = 0.35F / parallel_span_dip_;
            const float ay = 1.0F / panel_depth_dip_;
            const float inverse_length_squared = 1.0F / (ax * ax + ay * ay);
            const float start_parallel = parallel_span_dip_ * 0.5F;
            const float start_depth = tab_depth_dip_ + panel_depth_dip_ * 0.18F;
            result = gradient(stops, layout_to_canvas_dip_point(start_parallel, start_depth),
                layout_to_canvas_dip_point(start_parallel + ax * inverse_length_squared,
                    start_depth + ay * inverse_length_squared), candidate);
        } else {
            result = gradient(stops, layout_to_canvas_dip_point(0.0F, tab.logical_bounds.top),
                layout_to_canvas_dip_point(0.0F, tab.logical_bounds.bottom), candidate);
        }
        if (FAILED(result)) { return result; }
        SurfaceCache prepared;
        prepared.shadow_clip = clip;
        prepared.brush = std::move(candidate);
        prepared.outline = std::move(outline);
        prepared.stops = ramp;
        result = prepare_prism(prepared);
        if (FAILED(result))  return result;
        ambient_.invalidate();
        cached = std::move(prepared);
        ++surface_builds_;
        surface_build_elapsed_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    }
    return S_OK;
}

HRESULT Window::Impl::present_frame(IWICBitmap* image, const WICRect* crop)
{
    const HRESULT result = layered_frame_.present(window_, image, crop);
    if (FAILED(result) || expansion_ == 0 || effective_.outer_shadow_scale == 0) {
        ambient_.hide();
        return result;
    }
    const HRESULT prepared = ambient_.prepare(image, dpi_, effective_.outer_shadow_scale);
    if (FAILED(prepared)) { return prepared; }
    return ambient_.present(window_, monitor_.information.rcWork, crop, expansion_);
}

HRESULT Window::Impl::prepare_prism(SurfaceCache& surface)
{
    const int thickness_px = sheet_thickness_pixels();
    if (!thickness_px)  return S_OK;
    const auto& points = surface.outline;
    const auto orientation = canvas_to_view_transform();
    std::vector<D2D1_POINT_2F> view_points;
    view_points.reserve(points.size());
    for (const auto point : points) { view_points.push_back(orientation.TransformPoint(point)); }
    float area = 0.0F;
    for (std::size_t edge = 0; edge < points.size(); ++edge) {
        const auto a = view_points[edge];
        const auto b = view_points[(edge + 1) % points.size()];
        area += a.x * b.y - b.x * a.y;
    }
    const float thickness = sheet_thickness_dip();
    const auto direction = prism_view_direction();
    const auto extrusion = view_to_canvas_vector(direction.x * thickness, direction.y * thickness);
    const auto clean = color_rgb(surface.stops.front().rgb);
    const float scale = static_cast<float>(dpi_) / 96.0F;
    const auto pixel_point = [scale](D2D1_POINT_2F p) { return D2D1::Point2F(p.x * scale, p.y * scale); };
    std::vector<ShadowEdge> casters;
    // Classify in view coordinates so the same two adjacent walls are
    // visible on top, bottom, left, and right dock orientations.
    for (std::size_t edge = 0; edge < points.size(); ++edge) {
        const std::size_t next = (edge + 1) % points.size();
        const float dx = view_points[next].x - view_points[edge].x;
        const float dy = view_points[next].y - view_points[edge].y;
        const float length = std::hypot(dx, dy);
        if (length < 0.001F) { continue; }
        const float winding = area > 0.0F ? 1.0F : -1.0F;
        const float nx = winding * dy / length;
        const float ny = -winding * dx / length;
        if (nx * direction.x + ny * direction.y <= 0.001F) {
            casters.push_back({pixel_point(points[edge]), pixel_point(points[next])});
        } else {
            const auto wall = prism_wall(points[edge], points[next], extrusion);
            ComPtr<ID2D1PathGeometry> wall_geometry;
            const HRESULT result = polygon_geometry(wall, wall_geometry);
            if (FAILED(result)) { return result; }
            const float shade = 0.80F - 0.18F * std::max(0.0F, ny);
            surface.walls.push_back({std::move(wall_geometry), D2D1::ColorF(clean.r * shade, clean.g * shade, clean.b * shade)});
        }
    }
    const auto& bounds = surface.shadow_clip;
    const RECT clip{bounds.left, bounds.top, bounds.right, bounds.bottom};
    const auto mask = key_shadow_mask(casters, thickness_px, effective_.tab_shadow_scale, &clip);
    if (mask.alpha.empty())  return S_OK;
    surface.shadow_bounds = D2D1::RectF(mask.left / scale, mask.top / scale,
        (mask.left + mask.width) / scale, (mask.top + mask.height) / scale);
    const auto properties = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    return drawing_target_->CreateBitmap(D2D1::SizeU(mask.width, mask.height), mask.alpha.data(),
        mask.width, properties, surface.key_shadow.GetAddressOf());
}

HRESULT Window::Impl::draw_prism(std::size_t index)
{
    const auto& surface = surfaces_[index];
    const auto& points = surface.outline;
    if (surface.key_shadow) {
        // Shade the sheets below exactly once before covering the inside
        // of the mask with this sheet's walls and face. The mask supplies
        // all the coverage, so Direct2D requires aliased mode for this call.
        const auto previous = drawing_target_->GetAntialiasMode();
        drawing_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        outline_->SetColor(D2D1::ColorF(D2D1::ColorF::Black));
        drawing_target_->FillOpacityMask(surface.key_shadow.Get(), outline_.Get(),
            D2D1_OPACITY_MASK_CONTENT_GRAPHICS, &surface.shadow_bounds, nullptr);
        drawing_target_->SetAntialiasMode(previous);
    }
    for (const auto& wall : surface.walls) {
        outline_->SetColor(wall.color);
        drawing_target_->FillGeometry(wall.geometry.Get(), outline_.Get());
    }
    ComPtr<ID2D1PathGeometry> face_geometry;
    HRESULT result = polygon_geometry(points, face_geometry);
    if (FAILED(result)) { return result; }
    drawing_target_->FillGeometry(face_geometry.Get(), surface.brush.Get());
    if (hovered_tab_ == index) {
        // The selected face includes the entire page. Tint only its tab;
        // inactive tabs keep their full visible stem and normal overlap.
        ComPtr<ID2D1PathGeometry> tab_geometry;
        const auto head = tab_canvas_dip_points(tabs_[index]);
        result = polygon_geometry(head, tab_geometry);
        if (FAILED(result)) { return result; }
        outline_->SetColor(color_rgb(tabs_[index].colors->tab.hover));
        drawing_target_->FillGeometry(tab_geometry.Get(), outline_.Get());
    }
    outline_->SetColor(color_rgb(tabs_[index].colors->outline));
    if (sheet_thickness_pixels() > 0) {
        drawing_target_->DrawGeometry(face_geometry.Get(), outline_.Get(), 96.0F / static_cast<float>(dpi_));
    }
    draw_tab_label(tabs_[index]);
    return S_OK;
}

void Window::Impl::draw_tab_label(const TabVisual& tab)
{
    const auto head = layout_to_canvas_dip_rect(tab.logical_bounds);
    const auto label = tab_label_bounds(head);
    D2D1::Matrix3x2F original;
    drawing_target_->GetTransform(&original);
    drawing_target_->SetTransform(tab_text_transform(head) * original);
    text_brush_->SetColor(color_rgb(tab.colors->text));
    drawing_target_->DrawTextW(tab.label.c_str(), static_cast<UINT32>(tab.label.size()),
        text_format_.Get(), label, text_brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    drawing_target_->SetTransform(original);
}

HRESULT Window::Impl::render()
{
    if (motion_active_ && motion_frame_) {
        return present_frame(motion_frame_.Get(), &motion_crop_);
    }
    const HRESULT result = render_frame();
    // Resource creation can fail before EndDraw. Every such recreation
    // error must release the stale target before the next paint retries.
    if (result == D2DERR_RECREATE_TARGET) { discard_device_resources(); }
    return result;
}

D2D1::Matrix3x2F Window::Impl::frame_viewport_transform() const noexcept
{
    const float pixel_to_dip = 96.0F / static_cast<float>(dpi_);
    return D2D1::Matrix3x2F::Translation(-static_cast<float>(render_offset_px_.x) * pixel_to_dip,
            -static_cast<float>(render_offset_px_.y) * pixel_to_dip);
}

HRESULT Window::Impl::draw_page_surfaces(const D2D1::Matrix3x2F& viewport)
{
    drawing_target_->Clear(D2D1::ColorF(0.0F, 0.0F, 0.0F, 0.0F));
    // Rotate the whole drawing coordinate system; icon artwork is a separate
    // upright pass at the rotated grid-cell destinations below.
    drawing_target_->SetTransform(canvas_to_view_transform() * viewport);
    for (const auto index : tab_draw_order_) {
        const HRESULT result = draw_prism(index);
        if (FAILED(result)) { return result; }
    }
    return S_OK;
}

std::optional<std::size_t> Window::Impl::highlighted_icon() const noexcept
{
    return menu_icon_ ? menu_icon_ : hovered_icon_;
}

void Window::Impl::draw_icon_hover()
{
    const auto index = highlighted_icon();
    if (!index || *index >= icons_.size()) { return; }
    const auto& bounds = icons_[*index].bounds;
    const float padding = launcher::icon_hover_padding_px(effective_.icon_gap_px) *
        96.0F / static_cast<float>(dpi_);
    const auto fill = D2D1::RectF(bounds.left - padding, bounds.top - padding,
        bounds.right + padding, bounds.bottom + padding);
    const float radius = std::min(3.0F, drawn_icon_size_dip_ * 0.125F);
    outline_->SetColor(color_rgb(configuration_.tabs[active_tab_].colors.page.hover));
    drawing_target_->FillRoundedRectangle(D2D1::RoundedRect(fill, radius, radius), outline_.Get());
}

void Window::Impl::draw_version_choices_badge(const IconVisual& icon)
{
    // The badge stays upright with the artwork on every dock edge.
    const float extent = std::min(icon.bounds.right - icon.bounds.left, icon.bounds.bottom - icon.bounds.top);
    const float pixel = 96.0F / static_cast<float>(dpi_);
    const float outset = effective_.icon_gap_px >= 1 ? pixel : 0.0F;
    const float left = icon.bounds.left - outset;
    const float top = icon.bounds.top - outset;
    const auto badge = D2D1::RectF(left, top, left + extent * 0.375F, top + extent * 0.21875F);
    const float radius = extent * 0.03125F;
    outline_->SetColor(D2D1::ColorF(0x202020, 0.8F));
    drawing_target_->FillRoundedRectangle(D2D1::RoundedRect(badge, radius, radius), outline_.Get());
    outline_->SetColor(D2D1::ColorF(D2D1::ColorF::White));
    const float center_x = (badge.left + badge.right) * 0.5F;
    const float center_y = (badge.top + badge.bottom) * 0.5F;
    // Preserve the rectangle's proportions while keeping the dots legible
    // at small sizes.
    const float dot_radius = std::min(extent * 0.046875F, std::max(extent * 0.0234375F, pixel));
    for (int dot = -1; dot <= 1; ++dot) {
        const auto center = D2D1::Point2F(center_x + static_cast<float>(dot) * extent * 0.09375F, center_y);
        drawing_target_->FillEllipse(D2D1::Ellipse(center, dot_radius, dot_radius), outline_.Get());
    }
}

void Window::Impl::draw_icons()
{
    for (std::size_t index = 0; index < icons_.size(); ++index) {
        const auto& icon = icons_[index];
        if (icon.bitmap) {
            drawing_target_->DrawBitmap(icon.bitmap.Get(), icon.bounds, 1.0F,
                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (pending_overlay_bitmap_ && pending_overlay_visible(index)) {
            drawing_target_->DrawBitmap(pending_overlay_bitmap_.Get(), icon.bounds, 1.0F, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (highlighted_icon() == index && icon.versions.multiple()) {
            draw_version_choices_badge(icon);
        }
    }
}

HRESULT Window::Impl::render_frame()
{
    const HRESULT resources = create_device_resources();
    if (FAILED(resources)) { return resources; }

    const auto viewport = frame_viewport_transform();
    for (const auto index : tab_draw_order_) {
        const HRESULT result = prepare_surface(index);
        if (FAILED(result)) { return result; }
    }
    drawing_target_->BeginDraw();
    const HRESULT surfaces = draw_page_surfaces(viewport);
    drawing_target_->SetTransform(viewport);
    draw_icon_hover();
    draw_icons();
    if (window_bitmap_)  draw_scroll_controls();
    const HRESULT draw_result = drawing_target_->EndDraw();
    if (FAILED(draw_result)) { return draw_result; }
    if (FAILED(surfaces)) { return surfaces; }
    return window_bitmap_ ? present_frame(window_bitmap_.Get()) : S_OK;
}

void Window::Impl::recover_drawing()
{
    discard_device_resources();
    if (window_ == nullptr || hidden_to_taskbar_ || taskbar_transition_ || display_layout_failed_) { return; }
    cancel_gap_tracking();
    cancel_pointer_tracking();
    clear_icon_tooltips();
    if (!smoke_mode_) { check_fullscreen(); }
    // Reapply clipping and the collapsed viewport even when the logical
    // state is unchanged, then present a fresh frame without activation.
    apply_state(true);
    if (!smoke_mode_) {
        pointer_changed(pointer_inside());
        POINT cursor{};
        if (GetCursorPos(&cursor) && WindowFromPoint(cursor) == window_) { track_pointer(); }
    }
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

HRESULT Window::Impl::copy_window_image(ComPtr<IWICBitmap>& image)
{
    // Copy before the menu opens: it can expand the dock and dispatch timers.
    const auto crop = motion_active_ && motion_frame_ ? &motion_crop_ : nullptr;
    if (!crop && !window_bitmap_) { return E_UNEXPECTED; }
    const HRESULT result = crop
        ? wic_factory_->CreateBitmapFromSourceRect(motion_frame_.Get(), crop->X, crop->Y,
            crop->Width, crop->Height, image.ReleaseAndGetAddressOf())
        : wic_factory_->CreateBitmapFromSource(window_bitmap_.Get(), WICBitmapCacheOnLoad, image.ReleaseAndGetAddressOf());
    if (FAILED(result) || effective_.outer_shadow_scale == 0) { return result; }
    return ambient_.composite(image.Get(), crop, expansion_);
}

void Window::Impl::save_window_snapshot(IWICBitmapSource* image, UINT dpi)
{
    HRESULT result = E_FAIL;
    std::filesystem::path written;
    try {
        const auto directory = jmd::known_folder(FOLDERID_Pictures, KF_FLAG_DEFAULT) / L"Launcher";
        SYSTEMTIME time{};
        GetLocalTime(&time);
        result = launcher::save_snapshot_png(wic_factory_.Get(), image, directory, dpi, time, written, files_);
    } catch (const std::system_error& error) {
        log_.write("Window snapshot failed: ", error.what());
        result = HRESULT_FROM_WIN32(error.code().value());
    } catch (const std::exception& error) {
        log_.write("Window snapshot failed: ", error.what());
        result = E_FAIL;
    }
    if (FAILED(result)) {
        log_.result("Window snapshot failed", result);
        MessageBoxW(window_, L"The window snapshot could not be saved in Pictures\\Launcher. See launcher.log for details.",
            L"Cannot save Launcher snapshot", MB_OK | MB_ICONERROR);
    } else {
        log_.write("Window snapshot saved: ", utf8(written.wstring()));
    }
}

void Window::Impl::capture_window_snapshot()
{
    if (hidden_to_taskbar_ || restart_pending_ || !IsWindowVisible(window_)) { return; }
    ComPtr<IWICBitmap> snapshot;
    const HRESULT result = copy_window_image(snapshot);
    if (FAILED(result)) {
        log_.result("Window snapshot copy failed", result);
        return;
    }
    save_window_snapshot(snapshot.Get(), dpi_);
}

} // namespace launcher::app
