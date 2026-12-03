// Launcher (Icon Browser) - tools/icon-browser/preview-pane.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "preview-pane.hpp"

#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace launcher::browser {

HWND PreviewPane::create(HWND parent, int id)
{
    constexpr wchar_t class_name[] = L"LauncherIconBrowserPreview";
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW info{sizeof(info)};
    info.hInstance = instance;
    info.lpszClassName = class_name;
    info.lpfnWndProc = window_proc;
    info.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    info.style = CS_HREDRAW | CS_VREDRAW;
    if (!RegisterClassExW(&info)) { throw std::runtime_error("Cannot register the Launcher preview pane."); }
    const HWND child = CreateWindowExW(WS_EX_CLIENTEDGE, class_name, L"Launcher preview", WS_CHILD | WS_VISIBLE |
        WS_CLIPSIBLINGS | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL, 0, 0, 0, 0, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, this);
    if (!child) { throw std::runtime_error("Cannot create the Launcher preview pane."); }
    return child;
}

LRESULT CALLBACK PreviewPane::window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const auto& create = *reinterpret_cast<const CREATESTRUCTW*>(lparam);
        auto* self = static_cast<PreviewPane*>(create.lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (auto* self = reinterpret_cast<PreviewPane*>(GetWindowLongPtrW(window, GWLP_USERDATA))) {
        return self->dispatch(message, wparam, lparam);
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT PreviewPane::dispatch(UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_SIZE: update_scrollbars(); return 0;
    case WM_PAINT: paint(); return 0;
    case WM_PRINTCLIENT: {
        RECT bounds{};
        GetClientRect(window_, &bounds);
        draw(reinterpret_cast<HDC>(wparam), bounds);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_VSCROLL: scroll(SB_VERT, LOWORD(wparam)); return 0;
    case WM_HSCROLL: scroll(SB_HORZ, LOWORD(wparam)); return 0;
    case WM_MOUSEWHEEL: {
        const int distance = MulDiv(GET_WHEEL_DELTA_WPARAM(wparam), scaled(72), WHEEL_DELTA);
        scroll(GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT ? SB_HORZ : SB_VERT, SB_LINEUP, distance);
        return 0;
    }
    case WM_MOUSEHWHEEL:
        scroll(SB_HORZ, SB_LINEDOWN, MulDiv(GET_WHEEL_DELTA_WPARAM(wparam), scaled(72), WHEEL_DELTA));
        return 0;
    case WM_LBUTTONDOWN: SetFocus(window_); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_KEYDOWN:
        switch (wparam) {
        case VK_UP: scroll(SB_VERT, SB_LINEUP); return 0;
        case VK_DOWN: scroll(SB_VERT, SB_LINEDOWN); return 0;
        case VK_LEFT: scroll(SB_HORZ, SB_LINELEFT); return 0;
        case VK_RIGHT: scroll(SB_HORZ, SB_LINERIGHT); return 0;
        case VK_PRIOR: scroll(SB_VERT, SB_PAGEUP); return 0;
        case VK_NEXT: scroll(SB_VERT, SB_PAGEDOWN); return 0;
        case VK_HOME: scroll(SB_VERT, SB_TOP); return 0;
        case VK_END: scroll(SB_VERT, SB_BOTTOM); return 0;
        default: break;
        }
        break;
    default: break;
    }
    return DefWindowProcW(window_, message, wparam, lparam);
}

void PreviewPane::set_appearance(UINT dpi, HFONT font)
{
    font_ = font;
    dpi_ = dpi;
    update_scrollbars();
    InvalidateRect(window_, nullptr, FALSE);
}

bool PreviewPane::set_icon(const IconRecord* record, const IconInspection& inspection)
{
    icon_.reset();
    if (record) { icon_ = *record; }
    row_count_ = icon_ ? (inspection.vector ? sizes_.size() : 3U) : 0U;
    largest_raster_pixels_ = inspection.largest_raster_pixels;
    images_ = {};
    SetScrollPos(window_, SB_VERT, 0, FALSE);
    SetScrollPos(window_, SB_HORZ, 0, FALSE);
    update_scrollbars();
    InvalidateRect(window_, nullptr, FALSE);
    return icon_ && bitmap(0, 2);
}

int PreviewPane::scaled(int value) const { return MulDiv(value, static_cast<int>(dpi_), 96); }
int PreviewPane::cell_width(int pixels) const { return pixels ? std::max(pixels + scaled(12), scaled(40)) : 0; }

int PreviewPane::row_width(std::size_t row) const
{
    return std::accumulate(sizes_[row].begin(), sizes_[row].end(), 0,
        [this](int width, int pixels) { return width + cell_width(pixels); });
}

int PreviewPane::row_height(std::size_t row) const
{
    return *std::ranges::max_element(sizes_[row]) + scaled(28);
}

int PreviewPane::content_width() const
{
    int width = 0;
    for (std::size_t row = 0; row < row_count_; ++row) { width = std::max(width, row_width(row)); }
    return width;
}

int PreviewPane::content_height() const
{
    int height = scaled(8);
    for (std::size_t row = 0; row < row_count_; ++row) { height += row_height(row); }
    return height;
}

int PreviewPane::two_row_height(int outer_width) const
{
    const int border = 2 * GetSystemMetricsForDpi(SM_CXEDGE, dpi_);
    const int client_width = outer_width - border - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_);
    const int h_scroll = content_width() > client_width ? GetSystemMetricsForDpi(SM_CYHSCROLL, dpi_) : 0;
    return scaled(8) + row_height(0) + row_height(1) + border + h_scroll;
}

void PreviewPane::update_scrollbars()
{
    if (updating_scrollbars_) { return; }
    updating_scrollbars_ = true;
    RECT client{};
    GetClientRect(window_, &client);
    SCROLLINFO horizontal{sizeof(horizontal), SIF_RANGE | SIF_PAGE, 0, std::max(0, content_width() - 1), static_cast<UINT>(client.right)};
    SetScrollInfo(window_, SB_HORZ, &horizontal, FALSE);
    GetClientRect(window_, &client);
    SCROLLINFO vertical{sizeof(vertical), SIF_RANGE | SIF_PAGE | SIF_DISABLENOSCROLL, 0, std::max(0, content_height() - 1), static_cast<UINT>(client.bottom)};
    SetScrollInfo(window_, SB_VERT, &vertical, FALSE);
    updating_scrollbars_ = false;
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
}

void PreviewPane::scroll(int bar, unsigned command, int distance)
{
    SCROLLINFO info{sizeof(info), SIF_ALL};
    if (!GetScrollInfo(window_, bar, &info)) { return; }
    const int page = static_cast<int>(info.nPage);
    const int maximum = std::max(info.nMin, info.nMax - page + 1);
    int position = info.nPos;
    switch (command) {
    case SB_LINEUP: position -= distance ? distance : scaled(24); break;
    case SB_LINEDOWN: position += distance ? distance : scaled(24); break;
    case SB_PAGEUP: position -= page; break;
    case SB_PAGEDOWN: position += page; break;
    case SB_THUMBPOSITION:
    case SB_THUMBTRACK: position = info.nTrackPos; break;
    case SB_TOP: position = info.nMin; break;
    case SB_BOTTOM: position = maximum; break;
    default: return;
    }
    position = std::clamp(position, info.nMin, maximum);
    if (position != info.nPos) {
        SetScrollPos(window_, bar, position, TRUE);
        InvalidateRect(window_, nullptr, FALSE);
    }
}

HBITMAP PreviewPane::bitmap(std::size_t row, std::size_t column)
{
    auto& image = images_[row][column];
    if (!image) {
        image.emplace();
        try { *image = image_bitmap(catalog_, *icon_, static_cast<unsigned>(sizes_[row][column])); }
        catch (const std::exception&) { }
    }
    return image->get();
}

void PreviewPane::paint()
{
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window_, &paint);
    draw(dc, paint.rcPaint);
    EndPaint(window_, &paint);
}

void PreviewPane::draw(HDC dc, const RECT& dirty)
{
    const int saved = SaveDC(dc);
    if (!saved) { return; }
    RECT client{};
    GetClientRect(window_, &client);
    IntersectClipRect(dc, client.left, client.top, client.right, client.bottom);
    FillRect(dc, &dirty, GetSysColorBrush(COLOR_WINDOW));
    if (icon_) {
        SelectObject(dc, font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        const auto normal_text = GetSysColor(COLOR_WINDOWTEXT);
        const auto upscale_text = GetSysColor(COLOR_HOTLIGHT);
        const int x_offset = GetScrollPos(window_, SB_HORZ);
        int y = scaled(8) - GetScrollPos(window_, SB_VERT);
        for (std::size_t row = 0; row < row_count_ && y < dirty.bottom; ++row) {
            const int height = row_height(row);
            if (y + height > dirty.top) {
                const int width = row_width(row);
                const int baseline = y + height - scaled(28);
                int x = std::max(0, (static_cast<int>(client.right) - width) / 2) - x_offset;
                for (std::size_t column = 0; column < sizes_[row].size() && sizes_[row][column]; ++column) {
                    const int size = sizes_[row][column];
                    const int cell = cell_width(size);
                    draw_bitmap(dc, bitmap(row, column), x + (cell - size) / 2, baseline - size, size);
                    RECT caption{x, baseline + scaled(4), x + cell, y + height};
                    // Each label is at most three digits and a space plus "px".
                    wchar_t label[8]{};
                    swprintf_s(label, L"%d px", size);
                    const bool upscaled = largest_raster_pixels_ && static_cast<unsigned>(size) > largest_raster_pixels_;
                    SetTextColor(dc, upscaled ? upscale_text : normal_text);
                    DrawTextW(dc, label, -1, &caption, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
                    x += cell;
                }
            }
            y += height;
        }
    }
    RestoreDC(dc, saved);
}

} // namespace launcher::browser
