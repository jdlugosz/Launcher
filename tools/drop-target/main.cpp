#include <windows.h>
#include <shlobj.h>
#include <wrl/client.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "entry.hpp"
#include "editors.hpp"
#include "drop-zone.hpp"
#include "configuration.hpp"
#include "drop_version.h"
#include "status-edit.hpp"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
constexpr wchar_t window_class[] = L"LauncherDropWindow";
constexpr wchar_t window_title[] = L"Launcher Drop";
constexpr int add_id = 201, copy_id = 202, clear_id = 203, notepad_id = 204, editors_id = 206, zone_id = 207,
    user_programs_id = 208, common_programs_id = 209, applications_id = 210, sources_frame_id = 211, help_id = 212,
    backup_id = 213, status_id = 214;
constexpr std::size_t text_limit = 16 * 1024 * 1024;
constexpr int action_padding = 8, action_icon_size = 16, action_icon_gap = 6;

int button_label_width(HDC dc, HWND button) {
    wchar_t label[80]{};
    const int length = GetWindowTextW(button, label, static_cast<int>(std::size(label)));
    RECT measured{};
    DrawTextW(dc, label, length, &measured, DT_CALCRECT | DT_SINGLELINE);
    return measured.right;
}

std::wstring wide_error(const std::exception& error) {
    const std::string text(error.what());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0);
    if (size) {
        std::wstring result(size, L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, result.data(), size)) {
            result.pop_back();
            return result;
        }
    }
    return {text.begin(), text.end()};
}

void check(HRESULT result, const char* message) {
    if (FAILED(result)) { throw std::runtime_error(message); }
}

std::wstring select_configuration(const std::filesystem::path& argument) {
    std::wstring executable;
    executable.resize_and_overwrite(32768, [](wchar_t* buffer, std::size_t capacity) noexcept {
        const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(capacity));
        return length < capacity ? static_cast<std::size_t>(length) : std::size_t{0};
    });
    if (executable.empty()) { throw std::runtime_error("Cannot find the helper executable."); }
    return launcher::drop::default_configuration(std::filesystem::path(executable).parent_path(), [] {
        PWSTR folder = nullptr;
        check(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &folder), "Cannot find the local AppData folder.");
        launcher::drop::TaskString owned(folder);
        return std::filesystem::path(folder) / L"D\u0142ugosz" / L"Launcher";
    }, argument, [](const auto& destination) {
        const auto text = L"Launcher.toml was not found.\n\nIf you use a configuration with another name, exit and start Launcher Drop with --config followed by that filename.\n\nCreate a starter configuration here?\n\n" + destination.wstring();
        return MessageBoxW(nullptr, text.c_str(), window_title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
    }).wstring();
}

class Window;

class DropTarget final : public IDropTarget {
public:
    explicit DropTarget(Window& owner) : owner_(owner) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) { return E_POINTER; }
        *result = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropTarget) { return E_NOINTERFACE; }
        *result = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) { delete this; }
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* effect) override {
        *effect = launcher::drop::drop_effect(*effect, accepted_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override;

private:
    std::atomic<ULONG> references_{1};
    Window& owner_;
    bool accepted_ = false;
};

class Window final {
public:
    explicit Window(std::wstring configuration) : configuration_(std::move(configuration)) {}
    ~Window() {
        if (font_) { DeleteObject(font_); }
        if (editor_font_) { DeleteObject(editor_font_); }
        if (zone_font_) { DeleteObject(zone_font_); }
        if (launcher_icon_) { DestroyIcon(launcher_icon_); }
        if (add_images_) { ImageList_Destroy(add_images_); }
        if (copy_images_) { ImageList_Destroy(copy_images_); }
        if (help_icon_) { DestroyIcon(help_icon_); }
    }

    HWND create(HINSTANCE instance) {
        instance_ = instance;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = procedure;
        wc.hInstance = instance;
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = window_class;
        if (!RegisterClassExW(&wc)) { throw std::runtime_error("Cannot register the helper window."); }
        const UINT dpi = GetDpiForSystem();
        RECT bounds{0, 0, MulDiv(780, dpi, 96), MulDiv(610, dpi, 96)};
        AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_CONTROLPARENT, dpi);
        const HWND created = CreateWindowExW(WS_EX_CONTROLPARENT, window_class, window_title, WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left, bounds.bottom - bounds.top, nullptr, nullptr, instance, this);
        if (!created) { throw std::runtime_error("Cannot create the helper window."); }
        return created;
    }

    void status(const std::wstring& text) {
        SetWindowTextW(status_, text.c_str());
        launcher::drop::fit_status_scrollbar(status_);
    }
    void drag_feedback(bool active) {
        drag_active_ = active;
        SetWindowTextW(zone_, active ? L"Release to append Launcher entries" : L"Drop programs, documents, folders, or shortcuts here");
        InvalidateRect(zone_, nullptr, FALSE);
    }

    bool append_items(IShellItemArray* items) {
        DWORD count = 0;
        check(items->GetCount(&count), "Cannot read the dropped item list.");
        std::wstring entries, errors;
        unsigned added = 0, skipped = 0;
        for (DWORD index = 0; index < count; ++index) {
            ComPtr<IShellItem> item;
            try {
                check(items->GetItemAt(index, &item), "Cannot read this Shell item.");
                entries += launcher::drop::shell_entry(item.Get());
                ++added;
            } catch (const std::exception& error) {
                ++skipped;
                PWSTR caption = nullptr;
                if (item) { item->GetDisplayName(SIGDN_NORMALDISPLAY, &caption); }
                const launcher::drop::TaskString owned(caption);
                errors += (caption ? std::wstring(caption) : L"Item " + std::to_wstring(index + 1)) + L": " + wide_error(error) + L"\r\n\r\n";
            }
        }
        if (!entries.empty()) { append(entries); }
        status(L"Added " + std::to_wstring(added) + L" item(s)." + (skipped ? L" Skipped " + std::to_wstring(skipped) + L" unsupported item(s)." : L" Ready for another drop or Copy All."));
        if (!errors.empty()) { MessageBoxW(window_, errors.c_str(), L"Some items could not be added", MB_OK | MB_ICONINFORMATION); }
        return added != 0;
    }

    void append_path(const wchar_t* path) {
        ComPtr<IShellItem> item;
        check(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item)), "Cannot find the item passed to Launcher Drop.");
        append(launcher::drop::shell_entry(item.Get()));
    }

private:
    HWND control(const wchar_t* type, const wchar_t* text, DWORD style, int id = 0, DWORD extended = 0) {
        const HWND result = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style,
            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
        if (!result) { throw std::runtime_error("Cannot create a helper control."); }
        return result;
    }

    void initialize() {
        zone_ = control(L"STATIC", L"Drop programs, documents, folders, or shortcuts here", SS_OWNERDRAW, zone_id);
        hint_ = control(L"STATIC", L"Entries append below. Paste them inside a tab's items = [ ... ] list.", 0);
        editor_ = control(L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, 205, WS_EX_CLIENTEDGE);
        SendMessageW(editor_, EM_SETLIMITTEXT, text_limit, 0);
        SetWindowSubclass(editor_, editor_procedure, 1, 0);
        add_ = control(L"BUTTON", L"&Add files...", WS_TABSTOP | BS_LEFT, add_id);
        copy_ = control(L"BUTTON", L"&Copy All", WS_TABSTOP, copy_id);
        clear_ = control(L"BUTTON", L"C&lear", WS_TABSTOP, clear_id);
        help_ = control(L"BUTTON", L"Help / About Launcher Drop", WS_TABSTOP | BS_ICON, help_id);
        const auto filename = std::filesystem::path(configuration_).filename();
        const bool standard_configuration = CompareStringOrdinal(filename.c_str(), -1, L"Launcher.toml", -1, TRUE) == CSTR_EQUAL;
        backup_ = control(L"BUTTON", standard_configuration ? L"&Back up Launcher.toml" : L"&Back up configuration", WS_TABSTOP, backup_id);
        notepad_ = control(L"BUTTON", standard_configuration ? L"Open Launcher.toml in &Notepad" : L"Open configuration in &Notepad", WS_TABSTOP, notepad_id);
        editors_ = control(L"BUTTON", L"Other &editors", WS_TABSTOP | BS_SPLITBUTTON, editors_id);
        tooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, window_, nullptr, instance_, nullptr);
        if (!tooltip_) { throw std::runtime_error("Cannot create the Help tooltip."); }
        tooltip_text_ = L"Launcher Drop " LAUNCHER_DROP_VERSION L"\nHelp / About (F1)";
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = window_;
        tool.uId = reinterpret_cast<UINT_PTR>(help_);
        tool.lpszText = tooltip_text_.data();
        SendMessageW(tooltip_, TTM_SETMAXTIPWIDTH, 0, 400);
        SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        sources_frame_ = control(L"STATIC", L"", SS_OWNERDRAW | WS_CLIPSIBLINGS, sources_frame_id);
        sources_label_ = control(L"STATIC", L"Start Menu combines these three sources", SS_LEFT);
        applications_ = control(L"BUTTON", L"All a&pplications", WS_TABSTOP, applications_id);
        user_programs_ = control(L"BUTTON", L"&Your shortcuts", WS_TABSTOP, user_programs_id);
        common_programs_ = control(L"BUTTON", L"All &users' shortcuts", WS_TABSTOP, common_programs_id);
        SetWindowPos(sources_frame_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        toolbar_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr, WS_CHILD, 0, 0, 0, 0, window_, nullptr, instance_, nullptr);
        if (!toolbar_) { throw std::runtime_error("Cannot load standard button icons."); }
        SendMessageW(toolbar_, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
        SendMessageW(toolbar_, TB_LOADIMAGES, IDB_STD_SMALL_COLOR, reinterpret_cast<LPARAM>(HINST_COMMCTRL));
        status_ = control(L"EDIT", L"", launcher::drop::status_edit_style, status_id);
        launcher::drop::configure_status_edit(status_);
        SetWindowSubclass(status_, editor_procedure, 1, 0);
        update_fonts();
        layout();
        status(L"Ready. Drop one or more items, then copy the entries into your configuration.");
        ComPtr<IDropTarget> target;
        target.Attach(new DropTarget(*this));
        check(RegisterDragDrop(zone_, target.Get()), "Cannot register the drop zone.");
        drop_registered_ = true;
        SetFocus(editor_);
    }

    int scaled(int value) const { return MulDiv(value, GetDpiForWindow(window_), 96); }

    void update_fonts() {
        const UINT dpi = GetDpiForWindow(window_);
        const HFONT regular = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const HFONT mono = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        const HFONT title = CreateFontW(-MulDiv(16, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HICON launcher = nullptr;
        const HRESULT icon_result = LoadIconWithScaleDown(instance_, MAKEINTRESOURCEW(102), MulDiv(96, dpi, 96), MulDiv(96, dpi, 96), &launcher);
        if (!regular || !mono || !title || FAILED(icon_result)) {
            if (regular) { DeleteObject(regular); }
            if (mono) { DeleteObject(mono); }
            if (title) { DeleteObject(title); }
            if (launcher) { DestroyIcon(launcher); }
            throw std::runtime_error("Cannot create the helper fonts or Launcher icon.");
        }
        for (const HWND child : {zone_, hint_, add_, copy_, clear_, backup_, notepad_, editors_, help_, sources_label_, applications_, user_programs_, common_programs_, status_}) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(regular), TRUE);
        }
        SendMessageW(editor_, WM_SETFONT, reinterpret_cast<WPARAM>(mono), TRUE);
        SendMessageW(status_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, scaled(4)));
        if (font_) { DeleteObject(font_); }
        if (editor_font_) { DeleteObject(editor_font_); }
        if (zone_font_) { DeleteObject(zone_font_); }
        if (launcher_icon_) { DestroyIcon(launcher_icon_); }
        font_ = regular;
        editor_font_ = mono;
        zone_font_ = title;
        launcher_icon_ = launcher;
        button_image(add_, STD_FILEOPEN, add_images_);
        button_image(copy_, STD_COPY, copy_images_);
        SHSTOCKICONINFO stock{sizeof(stock)};
        check(SHGetStockIconInfo(SIID_HELP, SHGSI_ICON | SHGSI_SMALLICON, &stock), "Cannot load the Windows Help icon.");
        const auto help_icon = static_cast<HICON>(CopyImage(stock.hIcon, IMAGE_ICON, scaled(16), scaled(16), 0));
        DestroyIcon(stock.hIcon);
        if (!help_icon) { throw std::runtime_error("Cannot size the Windows Help icon."); }
        SendMessageW(help_, BM_SETIMAGE, IMAGE_ICON, reinterpret_cast<LPARAM>(help_icon));
        if (help_icon_) { DestroyIcon(help_icon_); }
        help_icon_ = help_icon;
        InvalidateRect(zone_, nullptr, FALSE);
    }

    void button_image(HWND button, int index, HIMAGELIST& previous) {
        const auto standard = reinterpret_cast<HIMAGELIST>(SendMessageW(toolbar_, TB_GETIMAGELIST, 0, 0));
        const HICON icon = ImageList_GetIcon(standard, index, ILD_TRANSPARENT);
        if (!icon) { throw std::runtime_error("Cannot load a standard button icon."); }
        const auto images = ImageList_Create(scaled(action_icon_size), scaled(action_icon_size), ILC_COLOR32 | ILC_MASK, 1, 0);
        const int added = images ? ImageList_AddIcon(images, icon) : -1;
        DestroyIcon(icon);
        if (added < 0) {
            if (images) { ImageList_Destroy(images); }
            throw std::runtime_error("Cannot prepare a button icon.");
        }
        BUTTON_IMAGELIST image{images, {scaled(action_padding), 0, scaled(action_icon_gap), 0}, BUTTON_IMAGELIST_ALIGN_LEFT};
        SendMessageW(button, BCM_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(&image));
        if (previous) { ImageList_Destroy(previous); }
        previous = images;
    }

    LRESULT paint_action_button(const NMCUSTOMDRAW& draw, bool copy) {
        HIGHCONTRASTW contrast{sizeof(contrast)};
        SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
        if (contrast.dwFlags & HCF_HIGHCONTRASTON) { return CDRF_DODEFAULT; }
        if (draw.dwDrawStage != CDDS_PREPAINT) { return CDRF_DODEFAULT; }
        const int saved = SaveDC(draw.hdc);
        const bool pressed = (draw.uItemState & CDIS_SELECTED) != 0;
        const bool hot = (draw.uItemState & CDIS_HOT) != 0;
        const COLORREF color = copy ? RGB(50, 125, 90) : RGB(170, 105, 65);
        const auto fill = CreateSolidBrush(launcher::drop::accent_tint(color, pressed ? 65 : hot ? 40 : 24));
        const auto edge = CreatePen(PS_SOLID, 1, launcher::drop::accent_tint(color, hot ? 160 : 95));
        SelectObject(draw.hdc, fill);
        SelectObject(draw.hdc, edge);
        RoundRect(draw.hdc, draw.rc.left, draw.rc.top, draw.rc.right, draw.rc.bottom, scaled(5), scaled(5));
        RECT text = draw.rc;
        if (pressed) { OffsetRect(&text, scaled(1), scaled(1)); }
        if (copy) {
            const int icon_size = scaled(action_icon_size);
            ImageList_Draw(copy_images_, 0, draw.hdc, text.left + scaled(action_padding),
                (text.top + text.bottom - icon_size) / 2, ILD_TRANSPARENT);
            text.left += scaled(action_padding) + icon_size + scaled(action_icon_gap);
            text.right -= scaled(action_padding);
        }
        SetBkMode(draw.hdc, TRANSPARENT);
        SetTextColor(draw.hdc, GetSysColor((draw.uItemState & CDIS_DISABLED) ? COLOR_GRAYTEXT : COLOR_BTNTEXT));
        SelectObject(draw.hdc, font_);
        UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
        if (SendMessageW(draw.hdr.hwndFrom, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL) { format |= DT_HIDEPREFIX; }
        DrawTextW(draw.hdc, copy ? L"&Copy All" : L"C&lear", -1, &text, format);
        if ((draw.uItemState & CDIS_FOCUS) && !(SendMessageW(draw.hdr.hwndFrom, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
            RECT focus = draw.rc;
            InflateRect(&focus, -scaled(4), -scaled(4));
            DrawFocusRect(draw.hdc, &focus);
        }
        if (saved) { RestoreDC(draw.hdc, saved); }
        DeleteObject(fill);
        DeleteObject(edge);
        return CDRF_SKIPDEFAULT;
    }

    LRESULT paint_backup_button(const NMCUSTOMDRAW& draw) {
        if (draw.dwDrawStage == CDDS_PREPAINT) { return CDRF_NOTIFYPOSTPAINT; }
        if (draw.dwDrawStage != CDDS_POSTPAINT) { return CDRF_DODEFAULT; }

        HIGHCONTRASTW contrast{sizeof(contrast)};
        SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
        const COLORREF rgb = (contrast.dwFlags & HCF_HIGHCONTRASTON)
            ? GetSysColor(COLOR_BTNTEXT) : backup_succeeded_ ? RGB(0, 120, 61) : RGB(196, 27, 47);
        const Gdiplus::Color color(255, GetRValue(rgb), GetGValue(rgb), GetBValue(rgb));
        const float scale = static_cast<float>(GetDpiForWindow(window_)) / 96.0f;
        const float offset = (draw.uItemState & CDIS_SELECTED) ? scale : 0.0f;
        const float x = static_cast<float>(draw.rc.left) + 18.0f * scale + offset;
        const float y = static_cast<float>(draw.rc.top + draw.rc.bottom) / 2.0f + offset;

        Gdiplus::Graphics graphics(draw.hdc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Pen pen(color, 4.0f * scale);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        if (backup_succeeded_) {
            const Gdiplus::PointF points[] = {
                {x - 6.0f * scale, y}, {x - 1.5f * scale, y + 4.0f * scale}, {x + 6.5f * scale, y - 5.0f * scale}
            };
            graphics.DrawLines(&pen, points, static_cast<INT>(std::size(points)));
        } else {
            graphics.DrawLine(&pen, x, y - 6.5f * scale, x, y + 0.5f * scale);
            Gdiplus::SolidBrush dot(color);
            graphics.FillEllipse(&dot, x - 2.2f * scale, y + 3.6f * scale, 4.4f * scale, 4.4f * scale);
        }
        return CDRF_DODEFAULT;
    }

    void layout() {
        RECT bounds{};
        GetClientRect(window_, &bounds);
        const int margin = scaled(14), gap = scaled(8), button_height = scaled(30);
        const int width = bounds.right - 2 * margin;
        MoveWindow(zone_, margin, margin, width, scaled(128), TRUE);
        MoveWindow(sources_frame_, margin, scaled(152), width, scaled(84), TRUE);
        MoveWindow(sources_label_, margin + scaled(12), scaled(163), width - scaled(24), scaled(20), TRUE);
        const int source_width = (width - scaled(24) - 2 * gap) / 3;
        int source_x = margin + scaled(12);
        for (const HWND button : {applications_, user_programs_, common_programs_}) {
            MoveWindow(button, source_x, scaled(192), source_width, button_height, TRUE);
            source_x += source_width + gap;
        }
        MoveWindow(hint_, margin, scaled(248), width, scaled(26), TRUE);
        const int row_height = button_height + gap;
        const int buttons_y = bounds.bottom - margin - button_height - 2 * row_height;
        MoveWindow(editor_, margin, scaled(282), width, std::max(scaled(70), buttons_y - gap - scaled(282)), TRUE);

        const HDC dc = GetDC(window_);
        const auto old_font = SelectObject(dc, font_);
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc, &metrics);
        const int em = scaled(12); // The 9-point button font at the current DPI.
        const int editor_width = button_label_width(dc, notepad_) + 2 * em;
        const int editor_x = bounds.right - margin - editor_width;
        const int icon_width = scaled(action_icon_size) + scaled(action_icon_gap);
        int x = margin;
        for (const HWND child : {add_, copy_, clear_}) {
            // The native Add button has theme insets in addition to the icon margins.
            const int native_inset = child == add_ ? scaled(6) : 0;
            const int button_width = button_label_width(dc, child) + 2 * scaled(action_padding) +
                (child == clear_ ? 0 : icon_width) + native_inset;
            MoveWindow(child, x, buttons_y, button_width, button_height, TRUE);
            x += button_width + (child == clear_ ? 0 : gap);
        }
        SelectObject(dc, old_font);
        ReleaseDC(window_, dc);

        const int help_width = scaled(32);
        MoveWindow(help_, x + (editor_x - x - help_width) / 2, buttons_y, help_width, button_height, TRUE);
        MoveWindow(backup_, editor_x, buttons_y, editor_width, button_height, TRUE);
        MoveWindow(notepad_, editor_x, buttons_y + row_height, editor_width, button_height, TRUE);
        MoveWindow(editors_, editor_x, buttons_y + 2 * row_height, editor_width, button_height, TRUE);
        const int status_height = launcher::drop::status_lines * metrics.tmHeight;
        const int status_y = buttons_y + row_height + (row_height + button_height - status_height) / 2;
        MoveWindow(status_, margin, status_y, editor_x - margin - gap, status_height, TRUE);
        launcher::drop::fit_status_scrollbar(status_);
        // Static controls preserve old pixels on resize, including the old
        // rounded edge. Repaint their full surfaces after every layout pass.
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void append(const std::wstring& entries) {
        const int length = GetWindowTextLengthW(editor_);
        if (entries.size() + static_cast<std::size_t>(length) + 2 > text_limit) {
            throw std::runtime_error("The text area is full. Copy its contents before adding more items.");
        }
        std::wstring insertion;
        if (length) {
            std::wstring existing(static_cast<std::size_t>(length) + 1, L'\0');
            GetWindowTextW(editor_, existing.data(), length + 1);
            if (existing[static_cast<std::size_t>(length) - 1] != L'\n') { insertion = L"\r\n"; }
        }
        insertion += entries;
        SendMessageW(editor_, EM_SETSEL, length, length);
        SendMessageW(editor_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(insertion.c_str()));
        if (GetWindowTextLengthW(editor_) != length + static_cast<int>(insertion.size())) {
            throw std::runtime_error("Windows could not append all of the new text. Check the entries before copying.");
        }
        SendMessageW(editor_, EM_SCROLLCARET, 0, 0);
    }

    void add_files() {
        ComPtr<IFileOpenDialog> dialog;
        check(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)), "Cannot open the file chooser.");
        FILEOPENDIALOGOPTIONS options{};
        check(dialog->GetOptions(&options), "Cannot read the file chooser options.");
        options &= ~FOS_FORCEFILESYSTEM;
        check(dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_ALLNONSTORAGEITEMS | FOS_NODEREFERENCELINKS | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR), "Cannot configure the file chooser.");
        dialog->SetTitle(L"Add programs, documents, or shortcuts");
        dialog->SetOkButtonLabel(L"Add");
        const HRESULT shown = dialog->Show(window_);
        if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) { return; }
        check(shown, "Cannot show the file chooser.");
        ComPtr<IShellItemArray> items;
        check(dialog->GetResults(&items), "Cannot read the selected items.");
        append_items(items.Get());
    }

    void copy_all() {
        const int length = GetWindowTextLengthW(editor_);
        if (!length) { status(L"There are no entries to copy yet."); return; }
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (static_cast<std::size_t>(length) + 1) * sizeof(wchar_t));
        if (!memory) { throw std::runtime_error("Cannot allocate clipboard text."); }
        auto* text = static_cast<wchar_t*>(GlobalLock(memory));
        if (!text) { GlobalFree(memory); throw std::runtime_error("Cannot prepare clipboard text."); }
        GetWindowTextW(editor_, text, length + 1);
        GlobalUnlock(memory);
        if (!OpenClipboard(window_)) { GlobalFree(memory); throw std::runtime_error("The clipboard is busy. Try Copy All again."); }
        const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
        CloseClipboard();
        if (!copied) { GlobalFree(memory); throw std::runtime_error("Cannot copy the entries to the clipboard."); }
        status(L"Copied all text. Paste it inside a tab's items = [ ... ] list in Launcher.toml.");
    }

    void open_configuration(const launcher::drop::Editor& editor) {
        const DWORD attributes = GetFileAttributesW(configuration_.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const std::wstring message = L"The configuration file is unavailable:\r\n\r\n" + configuration_ + L"\r\n\r\nCheck the selected file, or start this helper with --config followed by an existing configuration path.";
            MessageBoxW(window_, message.c_str(), window_title, MB_OK | MB_ICONINFORMATION);
            return;
        }
        const std::wstring arguments = L"\"" + configuration_ + L"\"";
        SHELLEXECUTEINFOW execute{sizeof(execute)};
        execute.fMask = SEE_MASK_FLAG_NO_UI;
        execute.hwnd = window_;
        execute.lpFile = editor.executable.c_str();
        execute.lpParameters = arguments.c_str();
        execute.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&execute)) {
            MessageBoxW(window_, (L"Windows could not open the configuration in " + editor.name + L". Try the Notepad button or select another editor.").c_str(), window_title, MB_OK | MB_ICONERROR);
            return;
        }
        status(L"Opened in " + editor.name + L": " + configuration_);
    }

    void back_up_configuration() {
        try {
            const auto backup = launcher::backup_configuration(configuration_);
            status(L"Backed up to " + backup.wstring());
            backup_succeeded_ = true;
        } catch (const std::exception& error) {
            backup_succeeded_ = false;
            status(L"Backup failed. " + wide_error(error));
        }
        InvalidateRect(backup_, nullptr, TRUE);
    }

    void open_documentation(HWND owner) {
        std::wstring executable(32768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (!length || length >= executable.size()) { throw std::runtime_error("Cannot locate the documentation."); }
        executable.resize(length);
        const auto guide = std::filesystem::path(executable).parent_path() / L"docs" / L"LauncherDrop.html";
        if (!std::filesystem::is_regular_file(guide)) {
            MessageBoxW(owner, (L"The bundled guide is missing:\n\n" + guide.wstring()).c_str(), window_title, MB_OK | MB_ICONINFORMATION);
            return;
        }
        SHELLEXECUTEINFOW execute{sizeof(execute)};
        execute.fMask = SEE_MASK_FLAG_NO_UI;
        execute.hwnd = owner;
        execute.lpVerb = L"open";
        execute.lpFile = guide.c_str();
        execute.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&execute)) { throw std::runtime_error("Windows could not open the HTML guide."); }
    }

    static HRESULT CALLBACK about_callback(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR context) noexcept {
        if (notification == TDN_HYPERLINK_CLICKED) {
            try { reinterpret_cast<Window*>(context)->open_documentation(dialog); }
            catch (const std::exception& error) { MessageBoxW(dialog, wide_error(error).c_str(), window_title, MB_OK | MB_ICONERROR); }
            catch (...) { MessageBoxW(dialog, L"Cannot open the documentation.", window_title, MB_OK | MB_ICONERROR); }
        }
        return S_OK;
    }

    void show_about() {
        const std::wstring content = std::wstring(L"Version " LAUNCHER_DROP_VERSION L"\n") + LAUNCHER_DROP_COPYRIGHT +
            L"\n\nCreates Launcher entries for programs, documents, folders, and shortcuts.\n\n"
            L"Drop items here, then Copy All. Back up your configuration before opening it in an editor. Paste the entries into a tab's items list and save.";
        TASKDIALOGCONFIG dialog{sizeof(dialog)};
        dialog.hwndParent = window_;
        dialog.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_USE_HICON_MAIN | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        dialog.pszWindowTitle = L"About Launcher Drop";
        dialog.pszMainInstruction = L"Launcher Drop";
        dialog.hMainIcon = LoadIconW(instance_, MAKEINTRESOURCEW(101));
        dialog.pszContent = content.c_str();
        dialog.pszFooter = L"<a href=\"documentation\">Read the Launcher Drop guide</a> (offline HTML)";
        dialog.pfCallback = about_callback;
        dialog.lpCallbackData = reinterpret_cast<LONG_PTR>(this);
        check(TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr), "Cannot open About Launcher Drop.");
    }

    void open_programs(REFKNOWNFOLDERID folder) {
        PWSTR path = nullptr;
        const bool applications = IsEqualGUID(folder, FOLDERID_AppsFolder);
        if (!applications) {
            check(SHGetKnownFolderPath(folder, KF_FLAG_DEFAULT, nullptr, &path), "Cannot find this Start menu folder.");
        }
        launcher::drop::TaskString owned(path);
        std::wstring windows(32768, L'\0');
        const UINT length = GetWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
        if (!length || length >= windows.size()) { throw std::runtime_error("Cannot find Windows Explorer."); }
        windows.resize(length);
        const auto explorer = windows + L"\\explorer.exe";
        const auto arguments = L"\"" + std::wstring(applications ? L"shell:AppsFolder" : path) + L"\"";
        SHELLEXECUTEINFOW execute{sizeof(execute)};
        execute.fMask = SEE_MASK_FLAG_NO_UI;
        execute.hwnd = window_;
        execute.lpFile = explorer.c_str();
        execute.lpParameters = arguments.c_str();
        execute.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&execute)) { throw std::runtime_error("Windows could not open this Start menu folder in Explorer."); }
        status(applications ? L"Drag applications into the drop zone. No desktop shortcut is needed."
                            : L"Drag shortcuts from this Start menu folder into the drop zone.");
    }

    void open_notepad() {
        std::wstring system(MAX_PATH, L'\0');
        const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
        if (!length || length >= system.size()) { throw std::runtime_error("Cannot find Windows Notepad."); }
        system.resize(length);
        open_configuration({L"Notepad", system + L"\\notepad.exe"});
    }

    void choose_editor() {
        // Refresh on each opening so installs/uninstalls do not leave stale choices.
        const auto editors = launcher::drop::discover_editors(launcher::drop::find_editor);
        struct MenuOwner {
            HMENU value = CreatePopupMenu();
            ~MenuOwner() { if (value) { DestroyMenu(value); } }
        } menu;
        if (!menu.value) { throw std::runtime_error("Cannot create the editor menu."); }
        if (editors.empty()) { AppendMenuW(menu.value, MF_STRING | MF_GRAYED, 0, L"No supported editors found"); }
        for (std::size_t index = 0; index < editors.size(); ++index) {
            AppendMenuW(menu.value, MF_STRING, index + 1, editors[index].name.c_str());
        }
        RECT bounds{};
        GetWindowRect(editors_, &bounds);
        const UINT selected = TrackPopupMenuEx(menu.value, TPM_RETURNCMD | TPM_RIGHTALIGN, bounds.right, bounds.bottom, window_, nullptr);
        if (selected && selected <= editors.size()) { open_configuration(editors[selected - 1]); }
    }

    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam) {
        switch (message) {
        case WM_CREATE:
            initialize();
            return 0;
        case WM_SIZE:
            if (status_ && wparam != SIZE_MINIMIZED) { layout(); }
            return 0;
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
            if (item.CtlID == sources_frame_id) {
                launcher::drop::paint_sources_frame(item.hDC, item.rcItem, GetDpiForWindow(window_));
                return TRUE;
            }
            if (item.CtlID == zone_id) {
                launcher::drop::paint_drop_zone(item.hDC, item.rcItem, GetDpiForWindow(window_), launcher_icon_, zone_font_, font_, drag_active_);
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
            if (status_ && reinterpret_cast<HWND>(lparam) == status_) {
                const auto dc = reinterpret_cast<HDC>(wparam);
                SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
                SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
            }
            break;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            if (zone_) { InvalidateRect(zone_, nullptr, FALSE); }
            if (sources_frame_) { InvalidateRect(sources_frame_, nullptr, TRUE); }
            if (backup_) { InvalidateRect(backup_, nullptr, TRUE); }
            if (status_) { InvalidateRect(status_, nullptr, TRUE); }
            break;
        case WM_GETMINMAXINFO: {
            auto& limits = *reinterpret_cast<MINMAXINFO*>(lparam);
            limits.ptMinTrackSize = {scaled(660), scaled(540)};
            return 0;
        }
        case WM_DPICHANGED: {
            const auto& rect = *reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window_, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
            update_fonts();
            layout();
            return 0;
        }
        case WM_COMMAND:
            if (HIWORD(wparam) == BN_CLICKED) {
                switch (LOWORD(wparam)) {
                case help_id: show_about(); return 0;
                case applications_id: open_programs(FOLDERID_AppsFolder); return 0;
                case user_programs_id: open_programs(FOLDERID_Programs); return 0;
                case common_programs_id: open_programs(FOLDERID_CommonPrograms); return 0;
                case add_id: add_files(); return 0;
                case copy_id: copy_all(); return 0;
                case clear_id:
                    SendMessageW(editor_, EM_SETSEL, 0, -1);
                    SendMessageW(editor_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
                    status(L"Text cleared. Ctrl+Z in the text area can undo this.");
                    SetFocus(editor_);
                    return 0;
                case notepad_id: open_notepad(); return 0;
                case editors_id: choose_editor(); return 0;
                case backup_id: back_up_configuration(); return 0;
                }
            }
            break;
        case WM_NOTIFY: {
            const auto& notification = *reinterpret_cast<NMHDR*>(lparam);
            if (notification.code == NM_CUSTOMDRAW && (notification.idFrom == copy_id || notification.idFrom == clear_id)) {
                return paint_action_button(*reinterpret_cast<NMCUSTOMDRAW*>(lparam), notification.idFrom == copy_id);
            }
            if (notification.code == NM_CUSTOMDRAW && notification.idFrom == backup_id) {
                return paint_backup_button(*reinterpret_cast<NMCUSTOMDRAW*>(lparam));
            }
            if (notification.idFrom == editors_id && notification.code == BCN_DROPDOWN) { choose_editor(); return 0; }
            break;
        }
        case WM_SETFOCUS:
            if (editor_) { SetFocus(editor_); }
            return 0;
        case WM_HELP:
            show_about();
            return TRUE;
        case WM_DESTROY:
            if (drop_registered_) { RevokeDragDrop(zone_); drop_registered_ = false; }
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window_, message, wparam, lparam);
    }

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
        Window* self;
        if (message == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        }
        try {
            if (self) { return self->handle(message, wparam, lparam); }
        } catch (const std::exception& error) {
            MessageBoxW(window, wide_error(error).c_str(), window_title, MB_OK | MB_ICONERROR);
            if (message == WM_CREATE) { return -1; }
        } catch (...) {
            MessageBoxW(window, L"An unexpected error occurred.", window_title, MB_OK | MB_ICONERROR);
            if (message == WM_CREATE) { return -1; }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    static LRESULT CALLBACK editor_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR) {
        if (message == WM_KEYDOWN && wparam == L'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(window, EM_SETSEL, 0, -1);
            return 0;
        }
        if (message == WM_CHAR && wparam == 1) { return 0; }
        if (message == WM_NCDESTROY) { RemoveWindowSubclass(window, editor_procedure, 1); }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    HWND window_ = nullptr, zone_ = nullptr, hint_ = nullptr, editor_ = nullptr;
    HWND add_ = nullptr, copy_ = nullptr, clear_ = nullptr, backup_ = nullptr, notepad_ = nullptr, editors_ = nullptr, status_ = nullptr;
    HWND user_programs_ = nullptr, common_programs_ = nullptr;
    HWND sources_frame_ = nullptr, sources_label_ = nullptr, applications_ = nullptr, toolbar_ = nullptr;
    HWND help_ = nullptr, tooltip_ = nullptr;
    HIMAGELIST add_images_ = nullptr, copy_images_ = nullptr;
    HINSTANCE instance_ = nullptr;
    HFONT font_ = nullptr, editor_font_ = nullptr, zone_font_ = nullptr;
    HICON launcher_icon_ = nullptr, help_icon_ = nullptr;
    bool drop_registered_ = false, drag_active_ = false, backup_succeeded_ = false;
    std::wstring configuration_;
    std::wstring tooltip_text_;
};

HRESULT DropTarget::DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) {
    accepted_ = false;
    for (const CLIPFORMAT format : {static_cast<CLIPFORMAT>(CF_HDROP), static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_SHELLIDLIST))}) {
        FORMATETC request{format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (SUCCEEDED(data->QueryGetData(&request))) { accepted_ = true; break; }
    }
    DragOver(0, {}, effect);
    owner_.drag_feedback(*effect != DROPEFFECT_NONE);
    return S_OK;
}

HRESULT DropTarget::DragLeave() {
    accepted_ = false;
    owner_.drag_feedback(false);
    return S_OK;
}

HRESULT DropTarget::Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) {
    const DWORD allowed = launcher::drop::drop_effect(*effect, accepted_);
    *effect = DROPEFFECT_NONE;
    DragLeave();
    if (!allowed) { return S_OK; }
    try {
        ComPtr<IShellItemArray> items;
        check(SHCreateShellItemArrayFromDataObject(data, IID_PPV_ARGS(&items)), "Cannot read the dropped Shell items.");
        if (owner_.append_items(items.Get())) { *effect = allowed; }
        return S_OK;
    } catch (const std::exception& error) {
        owner_.status(L"Nothing added: " + wide_error(error));
        return E_FAIL;
    } catch (...) {
        owner_.status(L"Nothing added: an unexpected drop error occurred.");
        return E_FAIL;
    }
}

struct OleSession {
    OleSession() { check(OleInitialize(nullptr), "Cannot initialize Windows drag and drop."); }
    ~OleSession() { OleUninitialize(); }
};

struct DrawingSession {
    ULONG_PTR token = 0;
    DrawingSession() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) { throw std::runtime_error("Cannot initialize drop-zone drawing."); }
    }
    ~DrawingSession() { Gdiplus::GdiplusShutdown(token); }
};

struct LocalMemoryDeleter {
    void operator()(wchar_t** value) const noexcept { LocalFree(value); }
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    try {
        OleSession ole;
        DrawingSession drawing;
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
        if (!InitCommonControlsEx(&controls)) { throw std::runtime_error("Cannot initialize Windows controls."); }
        int count = 0;
        const std::unique_ptr<wchar_t*, LocalMemoryDeleter> arguments(CommandLineToArgvW(GetCommandLineW(), &count));
        if (!arguments) { throw std::runtime_error("Cannot read the command line."); }
        std::wstring configuration;
        std::vector<std::wstring> paths;
        for (int index = 1; index < count; ++index) {
            const std::wstring_view argument(arguments.get()[index]);
            if (argument == L"--config") {
                if (++index == count) { throw std::runtime_error("--config needs a configuration file path."); }
                if (!configuration.empty()) { throw std::runtime_error("Supply only one configuration path."); }
                configuration = arguments.get()[index];
                if (configuration.empty()) { throw std::runtime_error("Configuration filename must not be empty."); }
            } else if (argument.starts_with(L"--")) {
                throw std::runtime_error("Usage: LauncherDrop.exe [--config configuration-file] [files or Shell names...]");
            } else { paths.emplace_back(argument); }
        }
        configuration = select_configuration(configuration);
        if (configuration.empty()) { return 0; }
        Window app(std::move(configuration));
        const HWND window = app.create(instance);
        for (const auto& path : paths) { app.append_path(path.c_str()); }
        ShowWindow(window, show);
        UpdateWindow(window);
        MSG message{};
        BOOL result = 0;
        while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            if (message.message == WM_KEYDOWN && message.wParam == VK_F1) {
                SendMessageW(window, WM_HELP, 0, 0);
                continue;
            }
            if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
        }
        if (result == -1) { throw std::runtime_error("The Windows message loop failed."); }
        return static_cast<int>(message.wParam);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, wide_error(error).c_str(), window_title, MB_OK | MB_ICONERROR);
        return 1;
    }
}
