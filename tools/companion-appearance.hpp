// Launcher (development tools) - tools/companion-appearance.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>
#include <commctrl.h>

namespace launcher::companion {

inline constexpr COLORREF copy_accent = RGB(50, 125, 90);
inline constexpr COLORREF clear_accent = RGB(170, 105, 65);

inline COLORREF accent_tint(COLORREF accent, unsigned strength)
{
    const auto mix = [strength](unsigned value) { return static_cast<BYTE>((value * strength + 255 * (255 - strength) + 127) / 255); };
    return RGB(mix(GetRValue(accent)), mix(GetGValue(accent)), mix(GetBValue(accent)));
}

inline bool high_contrast()
{
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

inline bool paint_rounded_box(HDC dc, const RECT& bounds, COLORREF face, COLORREF border, int corner, int stroke = 1)
{
    const int saved = SaveDC(dc);
    if (!saved) { return false; }
    const auto fill = CreateSolidBrush(face);
    const auto edge = CreatePen(PS_SOLID, stroke, border);
    BOOL drawn = FALSE;
    if (fill && edge) {
        IntersectClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_BTNFACE));
        SelectObject(dc, fill);
        SelectObject(dc, edge);
        drawn = RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, corner, corner);
    }
    RestoreDC(dc, saved);
    if (fill) { DeleteObject(fill); }
    if (edge) { DeleteObject(edge); }
    return drawn != FALSE;
}

inline LRESULT paint_action_button(const NMCUSTOMDRAW& draw, int dpi, HFONT font, const wchar_t* label,
    COLORREF accent, HIMAGELIST icons = nullptr, bool emphasis = false)
{
    if (draw.dwDrawStage != CDDS_PREPAINT || high_contrast()) { return CDRF_DODEFAULT; }
    const auto scaled = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const bool pressed = (draw.uItemState & CDIS_SELECTED) != 0;
    const bool hot = (draw.uItemState & CDIS_HOT) != 0;
    const bool disabled = (draw.uItemState & CDIS_DISABLED) != 0;
    const bool prominent = emphasis && !disabled;
    const unsigned wash = (pressed ? 65U : hot ? 40U : 24U) + (prominent ? 27U : 0U);
    const unsigned outline = hot ? 160U : prominent ? 140U : 95U;
    if (!paint_rounded_box(draw.hdc, draw.rc, accent_tint(accent, wash), accent_tint(accent, outline), scaled(5))) {
        return CDRF_DODEFAULT;
    }
    const int saved = SaveDC(draw.hdc);
    if (!saved) { return CDRF_DODEFAULT; }
    IntersectClipRect(draw.hdc, draw.rc.left, draw.rc.top, draw.rc.right, draw.rc.bottom);
    RECT text = draw.rc;
    if (pressed) { OffsetRect(&text, scaled(1), scaled(1)); }
    if (icons) {
        const int icon_size = scaled(16);
        ImageList_Draw(icons, 0, draw.hdc, text.left + scaled(8), (text.top + text.bottom - icon_size) / 2, ILD_TRANSPARENT);
        text.left += scaled(8) + icon_size + scaled(6);
        text.right -= scaled(8);
    }
    SetBkMode(draw.hdc, TRANSPARENT);
    SetTextColor(draw.hdc, GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_BTNTEXT));
    SelectObject(draw.hdc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    const auto ui_state = SendMessageW(draw.hdr.hwndFrom, WM_QUERYUISTATE, 0, 0);
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
    if (ui_state & UISF_HIDEACCEL) { format |= DT_HIDEPREFIX; }
    DrawTextW(draw.hdc, label, -1, &text, format);
    if ((draw.uItemState & CDIS_FOCUS) && !(ui_state & UISF_HIDEFOCUS)) {
        RECT focus = draw.rc;
        InflateRect(&focus, -scaled(4), -scaled(4));
        DrawFocusRect(draw.hdc, &focus);
    }
    RestoreDC(draw.hdc, saved);
    return CDRF_SKIPDEFAULT;
}

} // namespace launcher::companion
