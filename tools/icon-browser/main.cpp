// Launcher (Icon Browser) - tools/icon-browser/main.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "preview-pane.hpp"
#include "icon-browser-resource.h"
#include "icon-browser-version.h"
#include "launcher/jmd_files.hpp"
#include "runtime.hpp"
#include "sources.hpp"
#include "../companion-appearance.hpp"
#include "../drop-target/entry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <format>
#include <stdexcept>
#include <utility>

namespace launcher::browser {
namespace {

using Microsoft::WRL::ComPtr;
using std::filesystem::path;

constexpr wchar_t window_class[] = L"LauncherIconBrowserWindow";
constexpr wchar_t toml_caption[] = L"TOML snippets. Paste an icon line inside a { target } definition.";
constexpr wchar_t preview_caption[] = L"Launcher preview";
constexpr int min_gallery_dip = 24;
constexpr int max_gallery_dip = 96;
constexpr int gallery_page_pixels = 12;
constexpr int margin_dip = 14;
constexpr int min_sources_dip = 144;
constexpr int min_gallery_width_dip = 240;
constexpr int min_details_dip = 220;
constexpr int min_details_height_dip = 84;
constexpr COLORREF neutral_accent = RGB(85, 90, 95);
constexpr COLORREF append_accent = RGB(205, 140, 38);
constexpr COLORREF drop_accent = RGB(0, 102, 184);
enum ControlId {
    source_list = 100, open_button, gallery, append_button, copy_button, scratchpad, previews, gutter,
    gallery_scale, splitter, delete_lines_button, clear_button, sources_header, gallery_size_edit,
    sources_splitter, details_splitter, gallery_unit_label, details_header, toml_header, scratch_status,
    drop_zone, help_button, manage_button, preview_header, rescan_source
};
using Font = std::unique_ptr<std::remove_pointer_t<HFONT>, DeleteGdi>;
struct DestroyImageList final {
    void operator()(HIMAGELIST images) const noexcept { ImageList_Destroy(images); }
};
struct DestroyOwnedIcon final {
    void operator()(HICON icon) const noexcept { DestroyIcon(icon); }
};
using ButtonImages = std::unique_ptr<std::remove_pointer_t<HIMAGELIST>, DestroyImageList>;
using OwnedIcon = std::unique_ptr<std::remove_pointer_t<HICON>, DestroyOwnedIcon>;

FORMATETC unicode_text()
{
    return {CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
}

std::wstring dropped_text(IDataObject* data)
{
    auto format = unicode_text();
    STGMEDIUM medium{};
    if (FAILED(data->GetData(&format, &medium))) { return {}; }
    struct ReleaseMedium final {
        STGMEDIUM& value;
        ~ReleaseMedium() { ReleaseStgMedium(&value); }
    } release{medium};
    const auto length = GlobalSize(medium.hGlobal) / sizeof(wchar_t);
    const auto* text = static_cast<const wchar_t*>(GlobalLock(medium.hGlobal));
    if (!text) { return {}; }
    struct Unlock final {
        HGLOBAL memory;
        ~Unlock() { GlobalUnlock(memory); }
    } unlock{medium.hGlobal};
    std::wstring path_text(text, wcsnlen_s(text, std::min(length, std::size_t{32768})));
    const auto first = path_text.find_first_not_of(L" \t\r\n");
    if (first == path_text.npos) { return {}; }
    path_text = path_text.substr(first, path_text.find_last_not_of(L" \t\r\n") - first + 1);
    if (path_text.size() >= 2 && path_text.front() == L'"' && path_text.back() == L'"') {
        path_text = path_text.substr(1, path_text.size() - 2);
    }
    return path_text;
}

class BrowserWindow final {
public:
    BrowserWindow() : catalog_(executable_.parent_path()), sources_(catalog_.built_in_sources()), fixed_sources_(sources_.size())
    {
        RuntimeSettings settings;
        try {
            settings_file_ = runtime_path();
            settings = read_runtime(settings_file_);
        } catch (const std::exception& error) {
            std::wstring detail;
            try { detail = jmd::cvt_UTF16{}(error.what()); }
            catch (const std::system_error&) { detail = jmd::windows_ansi_to_utf16(error.what()); }
            const auto filename = settings_file_.empty() ? std::wstring_view(L"IconBrowser.runtime.toml") :
                std::wstring_view(settings_file_.native());
            settings_load_warning_ = std::format(
                L"Could not load Icon Browser settings.\n\n{}\n{}\n\n"
                L"Icon Browser is using defaults. Settings changes apply for this session only.",
                filename, detail);
            if (!settings_file_.empty()) { settings_load_warning_ += L" Fix or move the settings file, then restart Icon Browser."; }
            return;
        }
        startup_window_ = settings.window;
        gallery_size_dip_ = std::clamp(settings.gallery_size_dip, double(min_gallery_dip), double(max_gallery_dip));
        for (auto& source : settings.sources) {
            if (find_source(source) == sources_.size()) { sources_.push_back(std::move(source)); }
        }
    }

    int run(HINSTANCE instance, int show)
    {
        WNDCLASSEXW cls{sizeof(cls)};
        cls.hInstance = instance;
        cls.lpfnWndProc = window_proc;
        cls.lpszClassName = window_class;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_ICON_BROWSER));
        cls.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_ICON_BROWSER), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        cls.style = CS_HREDRAW | CS_VREDRAW;
        if (!RegisterClassExW(&cls)) { throw std::runtime_error("Cannot register the Icon Browser window."); }
        const auto dpi = GetDpiForSystem();
        const HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, window_class, L"Launcher Icon Browser", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1100, dpi, 96), MulDiv(680, dpi, 96), nullptr, nullptr, instance, this);
        if (!window) { throw std::runtime_error("Cannot create the Icon Browser window."); }
        if (startup_window_ && restore_window(*startup_window_) && startup_window_->maximized &&
            (show == SW_SHOWNORMAL || show == SW_SHOW || show == SW_SHOWDEFAULT)) { show = SW_SHOWMAXIMIZED; }
        ShowWindow(window, show);
        if (!settings_load_warning_.empty()) {
            MessageBoxW(window, settings_load_warning_.c_str(), L"Launcher Icon Browser", MB_OK | MB_ICONWARNING);
        }
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (message.message == WM_KEYDOWN && message.wParam == VK_F1) {
                SendMessageW(window, WM_HELP, 0, 0);
                continue;
            }
            if (message.message == WM_KEYDOWN && message.wParam == VK_F5) {
                if (!(message.lParam & (1L << 30))) { SendMessageW(window, WM_COMMAND, rescan_source, 0); }
                continue;
            }
            if (!IsDialogMessageW(window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return static_cast<int>(message.wParam);
    }

private:
    bool restore_window(const WindowPosition& position)
    {
        WINDOWPLACEMENT placement{sizeof(placement)};
        placement.showCmd = SW_HIDE;
        placement.ptMinPosition = placement.ptMaxPosition = {-1, -1};
        placement.rcNormalPosition = position.normal;
        // The saved rectangle already uses native pixels on the destination monitor.
        restoring_window_ = true;
        const bool restored = SetWindowPlacement(window_, &placement) != FALSE;
        if (restored) { fit_window_to_work_area(); }
        restoring_window_ = false;
        return restored;
    }

    void fit_window_to_work_area()
    {
        RECT bounds{};
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetWindowRect(window_, &bounds) ||
            !GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor)) { return; }
        const auto& work = monitor.rcWork;
        const auto minimum = minimum_window_size();
        const auto current_width = bounds.right - bounds.left;
        const auto current_height = bounds.bottom - bounds.top;
        const auto width = std::min(std::max(current_width, minimum.cx), work.right - work.left);
        const auto height = std::min(std::max(current_height, minimum.cy), work.bottom - work.top);
        const auto x = std::clamp(bounds.left, work.left, work.right - width);
        const auto y = std::clamp(bounds.top, work.top, work.bottom - height);
        if (x != bounds.left || y != bounds.top || width != current_width || height != current_height) {
            SetWindowPos(window_, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
        }
    }

    class DropTarget final : public IDropTarget {
    public:
        explicit DropTarget(BrowserWindow& owner) : owner_(owner) {}

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override
        {
            if (!result) { return E_POINTER; }
            *result = nullptr;
            if (id != IID_IUnknown && id != IID_IDropTarget) { return E_NOINTERFACE; }
            *result = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG remaining = --references_;
            if (!remaining) { delete this; }
            return remaining;
        }
        HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override
        {
            auto format = unicode_text();
            accepted_ = SUCCEEDED(data->QueryGetData(&format));
            for (const CLIPFORMAT clip : {static_cast<CLIPFORMAT>(CF_HDROP), static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_SHELLIDLIST))}) {
                format.cfFormat = clip;
                accepted_ = accepted_ || SUCCEEDED(data->QueryGetData(&format));
            }
            return update_effect(effect);
        }
        HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* effect) override
        {
            return update_effect(effect);
        }
        HRESULT STDMETHODCALLTYPE DragLeave() override
        {
            accepted_ = false;
            owner_.set_drop_active(false);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override
        {
            const DWORD allowed = drop::drop_effect(*effect, accepted_);
            *effect = DROPEFFECT_NONE;
            DragLeave();
            if (allowed == DROPEFFECT_NONE) { return S_OK; }
            try {
                if (owner_.open_drop(data)) { *effect = allowed; }
            } catch (const std::exception&) {
                owner_.status(L"This drop could not be opened.");
            }
            return S_OK;
        }

    private:
        HRESULT update_effect(DWORD* effect)
        {
            *effect = drop::drop_effect(*effect, accepted_);
            owner_.set_drop_active(*effect != DROPEFFECT_NONE);
            return S_OK;
        }

        BrowserWindow& owner_;
        ULONG references_ = 1;
        bool accepted_ = false;
    };

    struct ScratchLine final {
        IconRecord record;
        Bitmap thumbnail;
        std::wstring assignment;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
    {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            auto* self = static_cast<BrowserWindow*>(create->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self) {
            try { return self->dispatch(message, wparam, lparam); }
            catch (const std::exception&) {
                if (message == WM_CREATE) { return -1; }
                self->status(L"Could not complete that action.");
                return 0;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    LRESULT dispatch(UINT message, WPARAM wparam, LPARAM lparam)
    {
        switch (message) {
        case WM_CREATE: create_controls(); return 0;
        case WM_SIZE:
            if (wparam != SIZE_MINIMIZED) {
                window_maximized_ = wparam == SIZE_MAXIMIZED;
                layout();
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
            if (!restoring_window_) {
                const auto size = minimum_window_size();
                limits->ptMinTrackSize = {size.cx, size.cy};
            }
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wparam);
            if (!restoring_window_) {
                const auto& bounds = *reinterpret_cast<const RECT*>(lparam);
                SetWindowPos(window_, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                    SWP_NOACTIVATE | SWP_NOZORDER);
            }
            if (!text_) { return 0; }
            apply_fonts();
            configure_gallery_size();
            const int selected = ListView_GetNextItem(gallery_, -1, LVNI_SELECTED);
            populate_gallery(selected, false);
            for (auto& line : lines_) { line.thumbnail = render(line.record, scaled(16)); }
            layout();
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == rescan_source) { select_source(true); return 0; }
            if (LOWORD(wparam) == source_list && HIWORD(wparam) == LBN_SELCHANGE) { select_source(); }
            if (LOWORD(wparam) == gallery_size_edit && HIWORD(wparam) == EN_KILLFOCUS) { commit_gallery_size(); }
            if (HIWORD(wparam) == BN_CLICKED) {
                if (LOWORD(wparam) == open_button) { open_dialog(); }
                if (LOWORD(wparam) == manage_button) { manage_sources(); }
                if (LOWORD(wparam) == append_button) { append_line(); }
                if (LOWORD(wparam) == help_button) { show_about(); }
                if (LOWORD(wparam) == copy_button) { copy_lines(); }
                if (LOWORD(wparam) == delete_lines_button) { delete_selected_lines(); }
                if (LOWORD(wparam) == clear_button) { lines_.clear(); update_scratchpad(0); }
            }
            return 0;
        case WM_HELP: show_about(); return TRUE;
        case WM_CTLCOLORSTATIC:
            if (text_ && reinterpret_cast<HWND>(lparam) == text_) {
                const auto dc = reinterpret_cast<HDC>(wparam);
                SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
                SetBkColor(dc, GetSysColor(COLOR_WINDOW));
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lparam) == gallery_scale_) { resize_gallery(); }
            return 0;
        case WM_NOTIFY: return notify(*reinterpret_cast<NMHDR*>(lparam));
        case WM_DRAWITEM: draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(lparam)); return TRUE;
        case WM_CLOSE:
            save_settings();
            DestroyWindow(window_);
            return 0;
        case WM_DESTROY:
            if (drop_target_registered_) { RevokeDragDrop(drop_area_); }
            if (gallery_images_) {
                ListView_SetImageList(gallery_, nullptr, LVSIL_NORMAL);
                ImageList_Destroy(gallery_images_);
                gallery_images_ = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        default: return DefWindowProcW(window_, message, wparam, lparam);
        }
    }

    HWND add_control(const wchar_t* type, const wchar_t* text, DWORD style = 0, int id = 0, DWORD extended = 0)
    {
        const HWND child = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style,
            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (!child) { throw std::runtime_error("Cannot create a Browser control."); }
        return child;
    }

    void create_controls()
    {
        dpi_ = GetDpiForWindow(window_);
        sources_heading_ = add_control(WC_STATICW, L"Sources", SS_OWNERDRAW, sources_header);
        source_list_ = add_control(WC_LISTBOXW, L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP | WS_VSCROLL, source_list, WS_EX_CLIENTEDGE);
        open_ = add_control(WC_BUTTONW, L"&Open…", BS_PUSHBUTTON | WS_TABSTOP, open_button);
        manage_ = add_control(WC_BUTTONW, L"&Manage", BS_PUSHBUTTON | WS_TABSTOP, manage_button);
        drop_area_ = add_control(WC_STATICW, L"Drop a file, path, or Shell item", SS_OWNERDRAW | SS_NOTIFY, drop_zone);
        sources_splitter_ = add_control(WC_STATICW, L"Resize the Sources pane", SS_OWNERDRAW | SS_NOTIFY | WS_TABSTOP, sources_splitter);
        gallery_heading_ = add_control(WC_STATICW, L"", SS_NOPREFIX | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        gallery_scale_ = add_control(TRACKBAR_CLASSW, L"Gallery icon size", TBS_NOTICKS | WS_TABSTOP, gallery_scale);
        gallery_size_edit_ = add_control(WC_EDITW, L"", ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL | WS_TABSTOP,
            gallery_size_edit, WS_EX_CLIENTEDGE);
        gallery_unit_ = add_control(WC_STATICW, L"px", SS_CENTERIMAGE, gallery_unit_label);
        SendMessageW(gallery_size_edit_, EM_LIMITTEXT, 4, 0);
        configure_gallery_size();
        gallery_ = add_control(WC_LISTVIEWW, L"", LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_AUTOARRANGE |
            LVS_SHAREIMAGELISTS | WS_TABSTOP, gallery, WS_EX_CLIENTEDGE);
        details_splitter_ = add_control(WC_STATICW, L"Resize the Icon details pane", SS_OWNERDRAW | SS_NOTIFY | WS_TABSTOP, details_splitter);
        details_heading_ = add_control(WC_STATICW, L"Icon details", SS_OWNERDRAW, details_header);
        details_ = add_control(WC_EDITW, L"", ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP | WS_VSCROLL, 0, WS_EX_CLIENTEDGE);
        splitter_ = add_control(WC_STATICW, L"Resize the Launcher preview", SS_OWNERDRAW | SS_NOTIFY | WS_TABSTOP, splitter);
        sizes_heading_ = add_control(WC_STATICW, preview_caption, SS_OWNERDRAW, preview_header);
        preview_window_ = preview_.create(window_, previews);
        append_ = add_control(WC_BUTTONW, L"&Append icon line", BS_PUSHBUTTON | WS_TABSTOP, append_button);
        help_ = add_control(WC_BUTTONW, L"Help / About Launcher Icon Browser", BS_ICON | WS_TABSTOP, help_button);
        toml_heading_ = add_control(WC_STATICW, toml_caption, SS_OWNERDRAW, toml_header);
        notice_ = add_control(WC_STATICW, L"", SS_OWNERDRAW, scratch_status);
        copy_ = add_control(WC_BUTTONW, L"&Copy All", BS_PUSHBUTTON | WS_TABSTOP, copy_button);
        clear_ = add_control(WC_BUTTONW, L"C&lear", BS_PUSHBUTTON | WS_TABSTOP, clear_button);
        delete_lines_ = add_control(WC_BUTTONW, L"&Delete lines", BS_PUSHBUTTON | WS_TABSTOP, delete_lines_button);
        gutter_ = add_control(WC_STATICW, L"", SS_OWNERDRAW, gutter);
        text_ = add_control(WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL |
            WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, scratchpad, WS_EX_CLIENTEDGE);
        update_scratchpad(0);
        if (!SetWindowSubclass(text_, scratchpad_proc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(gallery_size_edit_, gallery_size_proc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(gallery_, gallery_proc, 1, reinterpret_cast<DWORD_PTR>(this))) {
            throw std::runtime_error("Cannot attach the Icon Browser controls.");
        }
        for (const auto divider : {sources_splitter_, details_splitter_, splitter_}) {
            if (!SetWindowSubclass(divider, splitter_proc, 1, reinterpret_cast<DWORD_PTR>(this))) {
                throw std::runtime_error("Cannot attach the Icon Browser splitters.");
            }
        }
        toolbar_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr, WS_CHILD, 0, 0, 0, 0, window_, nullptr, nullptr, nullptr);
        if (toolbar_) {
            SendMessageW(toolbar_, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
            SendMessageW(toolbar_, TB_LOADIMAGES, IDB_STD_SMALL_COLOR, reinterpret_cast<LPARAM>(HINST_COMMCTRL));
        }
        apply_fonts();

        ComPtr<IDropTarget> target;
        target.Attach(new DropTarget(*this));
        drop_target_registered_ = SUCCEEDED(RegisterDragDrop(drop_area_, target.Get()));
        if (!drop_target_registered_) { SetWindowTextW(drop_area_, L"Use Open… to browse"); }
        for (const auto& source : sources_) { add_source_label(source); }
        SendMessageW(source_list_, LB_SETCURSEL, 0, 0);
        select_source();
        SetFocus(gallery_);
    }

    static LRESULT CALLBACK gallery_size_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR id, DWORD_PTR context)
    {
        auto& self = *reinterpret_cast<BrowserWindow*>(context);
        if (message == WM_GETDLGCODE && wparam == VK_RETURN) {
            return DefSubclassProc(window, message, wparam, lparam) | DLGC_WANTMESSAGE;
        }
        if (message == WM_KEYDOWN && wparam == VK_RETURN) {
            SendMessageW(self.window_, WM_COMMAND, MAKEWPARAM(gallery_size_edit, EN_KILLFOCUS), reinterpret_cast<LPARAM>(window));
            SendMessageW(window, EM_SETSEL, 0, -1);
            return 0;
        }
        if (message == WM_CHAR && wparam == VK_RETURN) { return 0; }
        if (message == WM_NCDESTROY) { RemoveWindowSubclass(window, gallery_size_proc, id); }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    static LRESULT CALLBACK gallery_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR id, DWORD_PTR context)
    {
        auto& self = *reinterpret_cast<BrowserWindow*>(context);
        switch (message) {
        case WM_MOUSEMOVE:
            if (!self.gallery_mouse_tracked_) {
                TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
                self.gallery_mouse_tracked_ = TrackMouseEvent(&tracking) != FALSE;
            }
            if (self.gallery_mouse_tracked_) {
                self.update_gallery_hover({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
            }
            break;
        case WM_MOUSELEAVE:
            self.gallery_mouse_tracked_ = false;
            self.set_gallery_hover(-1);
            break;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        case WM_VSCROLL:
        case WM_HSCROLL:
        case WM_KEYDOWN:
        case WM_WINDOWPOSCHANGED:
        case LVM_ENSUREVISIBLE: {
            const auto result = DefSubclassProc(window, message, wparam, lparam);
            self.update_gallery_hover_at_cursor();
            return result;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(window, gallery_proc, id);
            break;
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    static LRESULT CALLBACK scratchpad_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR id, DWORD_PTR context)
    {
        auto& self = *reinterpret_cast<BrowserWindow*>(context);
        if (message == WM_KEYDOWN && wparam == VK_DELETE) {
            SendMessageW(self.window_, WM_COMMAND, delete_lines_button, 0);
            return 0;
        }
        if (message == WM_NCDESTROY) { RemoveWindowSubclass(window, scratchpad_proc, id); }
        const auto result = DefSubclassProc(window, message, wparam, lparam);
        if (message == WM_PAINT && self.gutter_) { InvalidateRect(self.gutter_, nullptr, FALSE); }
        return result;
    }

    static LRESULT CALLBACK splitter_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR id, DWORD_PTR context)
    {
        auto& self = *reinterpret_cast<BrowserWindow*>(context);
        const bool vertical = window != self.splitter_;
        switch (message) {
        case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, vertical ? IDC_SIZEWE : IDC_SIZENS)); return TRUE;
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_SETFOCUS:
        case WM_KILLFOCUS: InvalidateRect(window, nullptr, FALSE); break;
        case WM_LBUTTONDOWN: {
            SetFocus(window);
            SetCapture(window);
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ClientToScreen(window, &point);
            self.splitter_drag_origin_ = vertical ? point.x : point.y;
            self.splitter_drag_extent_ = self.splitter_extent(window);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (GetCapture() == window) {
                POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ClientToScreen(window, &point);
                const int offset = (vertical ? point.x : point.y) - self.splitter_drag_origin_;
                self.move_splitter(window, self.splitter_drag_extent_, offset);
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (GetCapture() == window) { ReleaseCapture(); }
            return 0;
        case WM_KEYDOWN:
            if (wparam == (vertical ? VK_LEFT : VK_UP) || wparam == (vertical ? VK_RIGHT : VK_DOWN)) {
                const int offset = self.scaled(wparam == (vertical ? VK_LEFT : VK_UP) ? -12 : 12);
                self.move_splitter(window, self.splitter_extent(window), offset);
                return 0;
            }
            break;
        case WM_NCDESTROY: RemoveWindowSubclass(window, splitter_proc, id); break;
        default: break;
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    int splitter_extent(HWND divider) const
    {
        const bool vertical = divider != splitter_;
        const HWND pane = vertical ? (divider == sources_splitter_ ? source_list_ : details_) : preview_window_;
        RECT bounds{};
        GetWindowRect(pane, &bounds);
        return vertical ? bounds.right - bounds.left : bounds.bottom - bounds.top;
    }

    void move_splitter(HWND divider, int start_extent, int offset)
    {
        if (divider == splitter_) {
            preview_height_dip_ = std::max(1, unscaled(start_extent - offset));
            layout();
            preview_height_dip_ = unscaled(splitter_extent(splitter_));
            return;
        }

        RECT client{};
        GetClientRect(window_, &client);
        const bool sources = divider == sources_splitter_;
        const int other_extent = splitter_extent(sources ? details_splitter_ : sources_splitter_);
        const int minimum = scaled(sources ? min_sources_dip : min_details_dip);
        const int maximum = std::max(minimum, side_pane_budget(client.right) - other_extent);
        const int extent = std::clamp(start_extent + (sources ? offset : -offset), minimum, maximum);
        sources_width_dip_ = unscaled(sources ? extent : other_extent);
        details_width_dip_ = unscaled(sources ? other_extent : extent);
        layout();
    }

    int scaled(int value) const { return MulDiv(value, static_cast<int>(dpi_), 96); }
    int unscaled(int value) const { return MulDiv(value, 96, static_cast<int>(dpi_)); }
    SIZE minimum_window_size() const { return {scaled(810), scaled(540)}; }
    int side_pane_budget(int width) const
    {
        return std::max(scaled(min_sources_dip) + scaled(min_details_dip), width - 4 * scaled(margin_dip) - scaled(min_gallery_width_dip));
    }

    void apply_fonts()
    {
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        Font ui_font;
        Font heading_font;
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_)) {
            ui_font.reset(CreateFontIndirectW(&metrics.lfMessageFont));
            metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
            heading_font.reset(CreateFontIndirectW(&metrics.lfMessageFont));
        }
        Font code_font(CreateFontW(-MulDiv(10, static_cast<int>(dpi_), 72), 0, 0, 0,
            FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas"));
        for (const auto control : {source_list_, open_, manage_, drop_area_, gallery_, gallery_size_edit_, gallery_unit_, details_, sizes_heading_,
                append_, toml_heading_, notice_, delete_lines_, clear_, copy_}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font.get()), TRUE);
        }
        for (const auto control : {sources_heading_, gallery_heading_, details_heading_}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(heading_font.get()), TRUE);
        }
        SendMessageW(text_, WM_SETFONT, reinterpret_cast<WPARAM>(code_font.get()), TRUE);
        ui_font_ = std::move(ui_font);
        heading_font_ = std::move(heading_font);
        code_font_ = std::move(code_font);
        auto factor = std::format(L"{:.3f}", dpi_ / 96.0);
        factor.erase(factor.find_last_not_of(L'0') + 1);
        if (factor.back() == L'.') { factor.pop_back(); }
        preview_scale_ = L"1DIP = " + factor + L"px";
        preview_scale_full_ = std::format(L"{} @{}%", preview_scale_, MulDiv(static_cast<int>(dpi_), 100, 96));
        SetWindowTextW(sizes_heading_, (std::wstring(preview_caption) + L" · " + preview_scale_full_).c_str());
        footer_caption_width_ = scaled(340);
        if (const HDC dc = GetDC(toml_heading_)) {
            const auto old_font = SelectObject(dc, ui_font_ ? ui_font_.get() : GetStockObject(DEFAULT_GUI_FONT));
            RECT measure{};
            if (DrawTextW(dc, toml_caption, -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX)) {
                footer_caption_width_ = measure.right + scaled(18);
            }
            SelectObject(dc, old_font);
            ReleaseDC(toml_heading_, dc);
        }
        preview_.set_appearance(dpi_, ui_font_.get());
        update_button_icons();
    }

    void update_button_icons()
    {
        const auto standard = reinterpret_cast<HIMAGELIST>(SendMessageW(toolbar_, TB_GETIMAGELIST, 0, 0));
        if (standard) {
            const OwnedIcon open_icon(ImageList_GetIcon(standard, STD_FILEOPEN, ILD_TRANSPARENT));
            const OwnedIcon copy_icon(ImageList_GetIcon(standard, STD_COPY, ILD_TRANSPARENT));
            set_button_image(open_, open_images_, open_icon.get());
            set_button_image(copy_, copy_images_, copy_icon.get());
        }

        const int pixels = scaled(16);
        const IconRecord bolt{PeResourceIcon{executable_, u8"SVG", u8"APPEND_BOLT", std::nullopt}};
        if (const auto bitmap = render(bolt, pixels)) {
            ButtonImages images(ImageList_Create(pixels, pixels, ILC_COLOR32, 1, 0));
            if (images && ImageList_Add(images.get(), bitmap.get(), nullptr) >= 0) {
                attach_button_images(append_, append_images_, std::move(images));
            }
        }

        SHSTOCKICONINFO stock{sizeof(stock)};
        OwnedIcon icon;
        if (SUCCEEDED(SHGetStockIconInfo(SIID_HELP, SHGSI_ICON | SHGSI_SMALLICON, &stock))) {
            const OwnedIcon original(stock.hIcon);
            icon.reset(static_cast<HICON>(CopyImage(original.get(), IMAGE_ICON, pixels, pixels, 0)));
        }
        if (!icon) { icon.reset(CopyIcon(LoadIconW(nullptr, IDI_QUESTION))); }
        if (icon) {
            SendMessageW(help_, BM_SETIMAGE, IMAGE_ICON, reinterpret_cast<LPARAM>(icon.get()));
            help_icon_ = std::move(icon);
        }
    }

    void set_button_image(HWND button, ButtonImages& current, HICON icon) const
    {
        if (!icon) { return; }
        ButtonImages images(ImageList_Create(scaled(16), scaled(16), ILC_COLOR32 | ILC_MASK, 1, 0));
        if (images && ImageList_AddIcon(images.get(), icon) >= 0) {
            attach_button_images(button, current, std::move(images));
        }
    }

    void attach_button_images(HWND button, ButtonImages& current, ButtonImages images) const
    {
        BUTTON_IMAGELIST image{images.get(), {scaled(8), 0, scaled(6), 0}, BUTTON_IMAGELIST_ALIGN_LEFT};
        SendMessageW(button, BCM_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(&image));
        current = std::move(images);
    }

    void layout() const
    {
        if (!text_) { return; }
        RECT area{};
        GetClientRect(window_, &area);
        const int width = area.right;
        const int height = area.bottom;
        const int margin = scaled(margin_dip);
        const int gap = scaled(margin_dip);
        const int title = scaled(25);
        const int button = scaled(30);
        const int side_budget = side_pane_budget(width);
        const int left = std::min(scaled(sources_width_dip_), side_budget - scaled(min_details_dip));
        const int right = std::min(scaled(details_width_dip_), side_budget - left);
        const int center_x = margin + left + gap;
        const int right_x = width - margin - right;
        const int footer_y = height - margin - std::clamp(height / 4, scaled(114), scaled(210));
        const int top = margin + title;
        const int bottom = footer_y - gap;
        const int side = scaled(32);
        const int source_button_gap = scaled(6);
        const int open_width = std::max(scaled(78), (left - source_button_gap) / 2);
        const int center_width = std::max(0, right_x - center_x - gap);
        const int edit_width = scaled(40);
        const int edit_height = scaled(22);
        const int unit_width = scaled(18);
        const int unit_gap = scaled(4);
        const int unit_x = center_x + center_width - scaled(5) - unit_width;
        const int edit_x = unit_x - unit_gap - edit_width;
        const int slider = std::clamp((edit_x - center_x) / 3, scaled(64), scaled(124));
        const int slider_x = edit_x - slider - scaled(4);
        const int splitter_height = scaled(8);
        const int preview_bottom = bottom - button - gap;
        const int max_preview_height = std::max(0, preview_bottom - title - splitter_height - top - scaled(min_details_height_dip));
        const int preferred_height = preview_height_dip_ ? scaled(preview_height_dip_) : preview_.two_row_height(right);
        const int preview_height = std::clamp(preferred_height, std::min(scaled(76), max_preview_height), max_preview_height);
        const int strip_y = preview_bottom - preview_height;
        const int splitter_y = strip_y - title - splitter_height;
        const int append_gap = scaled(8);
        const int delete_x = width - margin - scaled(96);
        const int clear_x = delete_x - scaled(76);
        const int copy_x = clear_x - scaled(118);
        const int footer_gap = scaled(8);
        const int caption_width = std::min(footer_caption_width_, std::max(0, copy_x - margin - 2 * footer_gap - scaled(88)));
        const int notice_x = margin + caption_width + footer_gap;
        const int text_y = footer_y + button + scaled(5);
        struct Placement { HWND window; int x, y, width, height; };
        const Placement positions[] = {
            {sources_heading_, margin, margin, left, title},
            {source_list_, margin, top, left, bottom - top - button - side - 2 * gap},
            {open_, margin, bottom - button - side - gap, open_width, button},
            {manage_, margin + open_width + source_button_gap, bottom - button - side - gap, left - open_width - source_button_gap, button},
            {drop_area_, margin, bottom - side, left, side},
            {sources_splitter_, center_x - gap + scaled(3), margin, gap - scaled(6), bottom - margin},
            {gallery_heading_, center_x, margin, slider_x - center_x - scaled(6), title},
            {gallery_scale_, slider_x, margin, slider, title},
            {gallery_size_edit_, edit_x, margin + (title - edit_height) / 2, edit_width, edit_height},
            {gallery_unit_, unit_x, margin, unit_width, title},
            {gallery_, center_x, top, center_width, bottom - top},
            {details_splitter_, right_x - gap + scaled(3), margin, gap - scaled(6), bottom - margin},
            {details_heading_, right_x, margin, right, title},
            {details_, right_x, top, right, splitter_y - top},
            {splitter_, right_x, splitter_y, right, splitter_height},
            {sizes_heading_, right_x, strip_y - title, right, title},
            {preview_window_, right_x, strip_y, right, preview_height},
            {append_, right_x, bottom - button, right - button - append_gap, button},
            {help_, right_x + right - button, bottom - button, button, button},
            {toml_heading_, margin, footer_y, caption_width, button},
            {notice_, notice_x, footer_y, copy_x - notice_x - footer_gap, button},
            {copy_, copy_x, footer_y, scaled(110), button},
            {clear_, clear_x, footer_y, scaled(68), button},
            {delete_lines_, delete_x, footer_y, scaled(96), button},
            {gutter_, margin, text_y, scaled(24), height - margin - text_y},
            {text_, margin + scaled(27), text_y, width - 2 * margin - scaled(27), height - margin - text_y}
        };

        // Let every child move before painting the newly exposed background or controls.
        constexpr UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW | SWP_NOCOPYBITS;
        auto batch = BeginDeferWindowPos(static_cast<int>(std::size(positions)));
        for (const auto& p : positions) {
            if (!batch) { break; }
            batch = DeferWindowPos(batch, p.window, nullptr, p.x, p.y, std::max(0, p.width), std::max(0, p.height), flags);
        }
        if (!batch || !EndDeferWindowPos(batch)) {
            for (const auto& p : positions) {
                SetWindowPos(p.window, nullptr, p.x, p.y, std::max(0, p.width), std::max(0, p.height), flags);
            }
        }
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }

    void status(const wchar_t* text) const
    {
        if (!notice_) { return; }
        SetWindowTextW(notice_, text);
        InvalidateRect(notice_, nullptr, FALSE);
    }

    void save_settings()
    {
        // Preserve the original file until the user has resolved the load failure.
        if (!settings_load_warning_.empty()) { return; }
        try {
            if (GetFocus() == gallery_size_edit_) { commit_gallery_size(); }
            WINDOWPLACEMENT placement{sizeof(placement)};
            auto window = startup_window_;
            if (GetWindowPlacement(window_, &placement)) {
                window = WindowPosition{placement.rcNormalPosition, window_maximized_};
            }
            write_runtime(settings_file_, std::span<const Source>(sources_).subspan(fixed_sources_), window, gallery_size_dip_);
        } catch (const std::exception&) {
            MessageBoxW(window_, L"Could not save IconBrowser.runtime.toml in local AppData.", L"Launcher Icon Browser", MB_OK | MB_ICONWARNING);
        }
    }

    std::size_t find_source(const Source& source) const
    {
        const auto match = std::ranges::find_if(sources_, [&source](const Source& entry) { return same_source_location(entry, source); });
        return static_cast<std::size_t>(match - sources_.begin());
    }

    void add_source_label(const Source& source)
    {
        if (SendMessageW(source_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(source.label.c_str())) < 0) {
            throw std::runtime_error("Cannot add the icon source to the list.");
        }
    }

    void select_source(bool rescan = false)
    {
        const auto index = SendMessageW(source_list_, LB_GETCURSEL, 0, 0);
        if (index == LB_ERR) { return; }
        const auto& source = sources_.at(static_cast<std::size_t>(index));
        std::optional<IconSource> previous;
        if (rescan) {
            const int selected = ListView_GetNextItem(gallery_, -1, LVNI_SELECTED);
            if (selected >= 0 && static_cast<std::size_t>(selected) < records_.size()) {
                previous = records_[static_cast<std::size_t>(selected)].image;
            }
            catalog_.clear_image_cache();
        }
        records_.clear();
        bool loaded = true;
        try { records_ = catalog_.icons_in(source); }
        catch (const std::exception&) { loaded = false; }
        const auto heading = source.label + L"  ·  " + std::to_wstring(records_.size()) + (records_.size() == 1 ? L" icon" : L" icons");
        SetWindowTextW(gallery_heading_, heading.c_str());
        // Libraries can start with placeholder groups (e.g. imageres BLANK0).
        // Keep those in the catalog, but start on a usable icon when possible.
        auto selected = previous
            ? std::ranges::find(records_, *previous, &IconRecord::image)
            : records_.end();
        if (selected == records_.end()) {
            const auto candidates = std::min(records_.size(), std::size_t{16});
            const auto end = records_.begin() + static_cast<std::ptrdiff_t>(candidates);
            selected = std::find_if(records_.begin(), end,
                [this](const IconRecord& icon) { return render(icon, 32) != nullptr; });
            if (selected == end) { selected = records_.begin(); }
        }
        populate_gallery(static_cast<int>(selected - records_.begin()));
        status(!loaded ? L"Could not read this source." : records_.empty() ? L"This source has no supported icons." :
            rescan ? L"Source rescanned." : L"");
    }

    void configure_gallery_size()
    {
        SendMessageW(gallery_scale_, TBM_SETRANGE, TRUE, MAKELPARAM(scaled(min_gallery_dip), scaled(max_gallery_dip)));
        SendMessageW(gallery_scale_, TBM_SETLINESIZE, 0, 1);
        SendMessageW(gallery_scale_, TBM_SETPAGESIZE, 0, gallery_page_pixels);
        gallery_pixels_ = static_cast<int>(std::lround(gallery_size_dip_ * dpi_ / 96));
        sync_gallery_size_controls();
    }

    void sync_gallery_size_controls() const
    {
        if (SendMessageW(gallery_scale_, TBM_GETPOS, 0, 0) != gallery_pixels_) {
            SendMessageW(gallery_scale_, TBM_SETPOS, TRUE, gallery_pixels_);
        }
        SetWindowTextW(gallery_size_edit_, std::to_wstring(gallery_pixels_).c_str());
    }

    void set_gallery_size(int pixels)
    {
        const int previous = gallery_pixels_;
        gallery_pixels_ = std::clamp(pixels, scaled(min_gallery_dip), scaled(max_gallery_dip));
        sync_gallery_size_controls();
        if (gallery_pixels_ != previous) {
            if (gallery_pixels_ == scaled(min_gallery_dip)) { gallery_size_dip_ = min_gallery_dip; }
            else if (gallery_pixels_ == scaled(max_gallery_dip)) { gallery_size_dip_ = max_gallery_dip; }
            else { gallery_size_dip_ = gallery_pixels_ * 96.0 / dpi_; }
            populate_gallery(ListView_GetNextItem(gallery_, -1, LVNI_SELECTED), false);
        }
    }

    void resize_gallery()
    {
        set_gallery_size(static_cast<int>(SendMessageW(gallery_scale_, TBM_GETPOS, 0, 0)));
    }

    void commit_gallery_size()
    {
        wchar_t digits[5]{};
        const int length = GetWindowTextW(gallery_size_edit_, digits, static_cast<int>(std::size(digits)));
        if (length == 0 || !std::all_of(digits, digits + length, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; })) {
            sync_gallery_size_controls();
            return;
        }
        int pixels = 0;
        for (int i = 0; i < length; ++i) { pixels = pixels * 10 + digits[i] - L'0'; }
        set_gallery_size(pixels);
    }

    void populate_gallery(int selected, bool inspect = true)
    {
        updating_gallery_ = true;
        gallery_hovered_ = -1;
        SendMessageW(gallery_, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(gallery_);
        const int pixels = gallery_pixels_;
        const auto new_images = ImageList_Create(pixels, pixels, ILC_COLOR32, 16, 16);
        ListView_SetImageList(gallery_, new_images, LVSIL_NORMAL);
        if (gallery_images_) { ImageList_Destroy(gallery_images_); }
        gallery_images_ = new_images;
        ListView_SetIconSpacing(gallery_, std::max(scaled(98), gallery_pixels_ + scaled(34)), gallery_pixels_ + scaled(43));
        for (std::size_t index = 0; index < records_.size(); ++index) {
            LVITEMW item{};
            item.mask = LVIF_TEXT | LVIF_IMAGE;
            item.iItem = static_cast<int>(index);
            item.pszText = records_[index].label.data();
            item.iImage = I_IMAGECALLBACK;
            ListView_InsertItem(gallery_, &item);
        }
        if (!records_.empty()) {
            selected = std::clamp(selected, 0, static_cast<int>(records_.size()) - 1);
            ListView_SetItemState(gallery_, selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(gallery_, selected, FALSE);
        }
        updating_gallery_ = false;
        SendMessageW(gallery_, WM_SETREDRAW, TRUE, 0);
        update_gallery_hover_at_cursor();
        InvalidateRect(gallery_, nullptr, TRUE);
        if (inspect) { inspect_selected(); }
    }

    bool gallery_item_bounds(int index, RECT& bounds) const
    {
        if (index < 0 || !ListView_GetItemRect(gallery_, index, &bounds, LVIR_BOUNDS)) { return false; }
        InflateRect(&bounds, scaled(3), scaled(2));
        return true;
    }

    void set_gallery_hover(int hovered)
    {
        if (gallery_hovered_ == hovered) { return; }
        const int previous = std::exchange(gallery_hovered_, hovered);
        for (const int index : {previous, hovered}) {
            RECT bounds{};
            if (gallery_item_bounds(index, bounds)) { InvalidateRect(gallery_, &bounds, TRUE); }
        }
    }

    void update_gallery_hover(POINT point)
    {
        LVHITTESTINFO hit{point};
        const int index = ListView_HitTest(gallery_, &hit);
        set_gallery_hover(hit.flags & LVHT_ONITEM ? index : -1);
    }

    void update_gallery_hover_at_cursor()
    {
        if (!gallery_mouse_tracked_ || updating_gallery_) { return; }
        POINT point{};
        if (GetCursorPos(&point) && WindowFromPoint(point) == gallery_ && ScreenToClient(gallery_, &point)) {
            update_gallery_hover(point);
        } else {
            set_gallery_hover(-1);
        }
    }

    LRESULT draw_gallery(NMLVCUSTOMDRAW& item) const
    {
        const auto& draw = item.nmcd;
        if (draw.dwDrawStage == CDDS_PREPAINT) {
            return CDRF_NOTIFYPOSTPAINT | (gallery_hovered_ >= 0 ? CDRF_NOTIFYITEMDRAW : 0);
        }
        if (draw.dwDrawStage == CDDS_POSTPAINT) {
            draw_selected_thumbnail(draw.hdc);
            return CDRF_DODEFAULT;
        }
        if (draw.dwDrawStage != CDDS_ITEMPREPAINT || draw.dwItemSpec != static_cast<DWORD_PTR>(gallery_hovered_) ||
                ListView_GetItemState(gallery_, gallery_hovered_, LVIS_SELECTED)) { return CDRF_DODEFAULT; }
        RECT bounds{};
        if (!gallery_item_bounds(gallery_hovered_, bounds)) { return CDRF_DODEFAULT; }
        if (companion::high_contrast()) {
            FrameRect(draw.hdc, &bounds, GetSysColorBrush(COLOR_HOTLIGHT));
        } else {
            const auto edge = companion::accent_tint(drop_accent, 100);
            const auto previous = SetDCBrushColor(draw.hdc, edge);
            FrameRect(draw.hdc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetDCBrushColor(draw.hdc, previous);
        }
        return CDRF_DODEFAULT;
    }

    void draw_selected_thumbnail(HDC dc) const
    {
        if (!gallery_images_) { return; }
        const int selected = ListView_GetNextItem(gallery_, -1, LVNI_SELECTED);
        RECT bounds{};
        if (selected < 0 || !ListView_GetItemRect(gallery_, selected, &bounds, LVIR_ICON) || !RectVisible(dc, &bounds)) {
            return;
        }
        LVITEMW item{};
        item.mask = LVIF_IMAGE;
        item.iItem = selected;
        if (!ListView_GetItem(gallery_, &item) || item.iImage < 0) { return; }
        int width{}, height{};
        if (!ImageList_GetIconSize(gallery_images_, &width, &height)) { return; }
        const LONG x = bounds.left + (bounds.right - bounds.left - width) / 2;
        const LONG y = bounds.top + (bounds.bottom - bounds.top - height) / 2;
        const RECT image{x, y, x + width, y + height};
        // Let the list view draw the selected label, then restore the artwork's original colors.
        FillRect(dc, &image, GetSysColorBrush(COLOR_WINDOW));
        ImageList_Draw(gallery_images_, item.iImage, dc, x, y, ILD_TRANSPARENT);
    }

    LRESULT notify(NMHDR& header)
    {
        if (header.code == NM_CUSTOMDRAW) {
            return header.hwndFrom == gallery_
                ? draw_gallery(reinterpret_cast<NMLVCUSTOMDRAW&>(header))
                : draw_button(reinterpret_cast<const NMCUSTOMDRAW&>(header));
        }
        if (header.hwndFrom != gallery_) { return 0; }
        if (header.code == LVN_ITEMCHANGED && !updating_gallery_) {
            const auto& item = reinterpret_cast<const NMLISTVIEW&>(header);
            if ((item.uChanged & LVIF_STATE) && ((item.uOldState ^ item.uNewState) & LVIS_SELECTED)) {
                if (item.iItem == gallery_hovered_) {
                    RECT bounds{};
                    if (gallery_item_bounds(item.iItem, bounds)) { InvalidateRect(gallery_, &bounds, TRUE); }
                }
                inspect_selected();
            }
        }
        if (header.code == LVN_GETDISPINFOW && gallery_images_) {
            auto& item = reinterpret_cast<NMLVDISPINFOW&>(header).item;
            if ((item.mask & LVIF_IMAGE) && item.iItem >= 0 && static_cast<std::size_t>(item.iItem) < records_.size()) {
                const auto image = render(records_[static_cast<std::size_t>(item.iItem)], gallery_pixels_);
                item.iImage = image ? ImageList_Add(gallery_images_, image.get(), nullptr) : I_IMAGENONE;
                if (item.iImage >= 0) { item.mask |= LVIF_DI_SETITEM; }
            }
        }
        return 0;
    }

    LRESULT draw_button(const NMCUSTOMDRAW& item) const
    {
        COLORREF accent = neutral_accent;
        HIMAGELIST images = nullptr;
        switch (item.hdr.idFrom) {
        case open_button: images = open_images_.get(); break;
        case manage_button: break;
        case append_button: accent = append_accent; images = append_images_.get(); break;
        case copy_button: accent = companion::copy_accent; images = copy_images_.get(); break;
        case clear_button: accent = companion::clear_accent; break;
        case delete_lines_button: break;
        default: return CDRF_DODEFAULT;
        }
        const bool emphasis = item.hdr.idFrom == append_button;
        wchar_t label[64]{};
        GetWindowTextW(item.hdr.hwndFrom, label, static_cast<int>(std::size(label)));
        return companion::paint_action_button(item, static_cast<int>(dpi_), emphasis ? heading_font_.get() : ui_font_.get(),
            label, accent, images, emphasis);
    }

    Bitmap render(const IconRecord& icon, int pixels) noexcept
    {
        try { return image_bitmap(catalog_, icon, static_cast<unsigned>(pixels)); }
        catch (const std::exception&) { return {}; }
    }

    const IconRecord* selected_icon() const
    {
        const int index = ListView_GetNextItem(gallery_, -1, LVNI_SELECTED);
        return index >= 0 && static_cast<std::size_t>(index) < records_.size() ? &records_[static_cast<std::size_t>(index)] : nullptr;
    }

    void inspect_selected()
    {
        const auto* record = selected_icon();
        const auto inspection = record ? catalog_.inspect(*record) : IconInspection{};
        const bool preview_available = preview_.set_icon(record, inspection);
        std::wstring description = L"Select an icon to inspect it.";
        bool appendable = false;
        if (record) {
            description = record->label + L"\r\n" + record->origin + L"\r\n\r\n" + inspection.details;
            appendable = preview_available && !catalog_.assignment(*record).empty();
            if (!appendable) {
                description += preview_available ? L"\r\n\r\nThis preview has no direct TOML reference."
                    : L"\r\n\r\nLauncher could not render this icon.";
            }
        }
        SetWindowTextW(details_, description.c_str());
        EnableWindow(append_, appendable);
        layout();
    }

    void draw(const DRAWITEMSTRUCT& item) const
    {
        const int saved = SaveDC(item.hDC);
        if (!saved) { return; }
        IntersectClipRect(item.hDC, item.rcItem.left, item.rcItem.top, item.rcItem.right, item.rcItem.bottom);
        const bool vertical = item.CtlID == sources_splitter || item.CtlID == details_splitter;
        const bool divider = vertical || item.CtlID == splitter;
        const bool heading = item.CtlID == sources_header || item.CtlID == details_header;
        const bool label_area = heading || item.CtlID == toml_header || item.CtlID == scratch_status;
        FillRect(item.hDC, &item.rcItem, GetSysColorBrush(COLOR_BTNFACE));
        if (item.CtlID == drop_zone) {
            draw_drop_zone(item);
        } else if (item.CtlID == preview_header) {
            draw_preview_header(item.hDC, item.rcItem);
        } else if (label_area) {
            const auto font = heading ? heading_font_.get() : ui_font_.get();
            SelectObject(item.hDC, font ? font : GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(item.hDC, TRANSPARENT);
            SetTextColor(item.hDC, GetSysColor(COLOR_BTNTEXT));
            auto label = item.rcItem;
            label.left += scaled(5);
            label.right -= scaled(5);
            wchar_t text[256]{};
            GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));
            DrawTextW(item.hDC, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        } else if (divider) {
            const int x = (item.rcItem.left + item.rcItem.right) / 2;
            const int y = (item.rcItem.top + item.rcItem.bottom) / 2;
            const int half_width = scaled(vertical ? 1 : 18);
            const int half_height = scaled(vertical ? 18 : 1);
            const RECT grip{x - half_width, y - half_height, x + half_width, y + half_height};
            FillRect(item.hDC, &grip, GetSysColorBrush(COLOR_3DSHADOW));
            if (GetFocus() == item.hwndItem) { DrawFocusRect(item.hDC, &item.rcItem); }
        } else if (item.CtlID == gutter) {
            const auto old_font = SelectObject(item.hDC, code_font_ ? code_font_.get() : GetStockObject(DEFAULT_GUI_FONT));
            TEXTMETRICW metrics{};
            GetTextMetricsW(item.hDC, &metrics);
            SelectObject(item.hDC, old_font);
            const int row = std::max(1L, metrics.tmHeight);
            RECT text_bounds{};
            SendMessageW(text_, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text_bounds));
            const auto first = static_cast<std::size_t>(SendMessageW(text_, EM_GETFIRSTVISIBLELINE, 0, 0));
            const int size = scaled(16);
            int y = text_bounds.top + scaled(2) + (row - size) / 2;
            for (std::size_t index = first; index < lines_.size() && y < item.rcItem.bottom; ++index, y += row) {
                draw_bitmap(item.hDC, lines_[index].thumbnail.get(), scaled(4), y, size);
            }
        }
        RestoreDC(item.hDC, saved);
    }

    void draw_preview_header(HDC dc, RECT bounds) const
    {
        SelectObject(dc, ui_font_ ? ui_font_.get() : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        constexpr UINT format = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        const auto text_width = [dc](const wchar_t* text) {
            RECT measure{};
            DrawTextW(dc, text, -1, &measure, DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
            return measure.right;
        };
        bounds.right -= scaled(5);
        const auto available = bounds.right - bounds.left - text_width(preview_caption) - scaled(8);
        for (const auto* text : {&preview_scale_full_, &preview_scale_}) {
            const auto width = text_width(text->c_str());
            if (width > available) { continue; }
            SetTextColor(dc, GetSysColor(COLOR_HOTLIGHT));
            DrawTextW(dc, text->c_str(), -1, &bounds, format | DT_RIGHT);
            bounds.right -= width + scaled(8);
            break;
        }
        SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
        DrawTextW(dc, preview_caption, -1, &bounds, format | DT_LEFT | DT_END_ELLIPSIS);
    }

    void draw_drop_zone(const DRAWITEMSTRUCT& item) const
    {
        const bool contrast = companion::high_contrast();
        const auto fill = contrast ? GetSysColor(COLOR_WINDOW) : companion::accent_tint(drop_accent, drop_active_ ? 64 : 30);
        const auto edge = contrast ? GetSysColor(COLOR_WINDOWTEXT) : companion::accent_tint(drop_accent, drop_active_ ? 255 : 145);
        companion::paint_rounded_box(item.hDC, item.rcItem, fill, edge, scaled(12), drop_active_ ? scaled(2) : 1);

        wchar_t text[64]{};
        GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));
        const wchar_t* label = drop_active_ ? L"Release to open" : text;
        const auto font = drop_active_ ? heading_font_.get() : ui_font_.get();
        SelectObject(item.hDC, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, GetSysColor(COLOR_WINDOWTEXT));
        auto bounds = item.rcItem;
        InflateRect(&bounds, -scaled(6), 0);
        auto measured = bounds;
        constexpr UINT format = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
        DrawTextW(item.hDC, label, -1, &measured, format | DT_CALCRECT);
        bounds.top += (bounds.bottom - measured.bottom) / 2;
        DrawTextW(item.hDC, label, -1, &bounds, format);
    }

    void set_drop_active(bool active)
    {
        if (drop_active_ == active) { return; }
        drop_active_ = active;
        InvalidateRect(drop_area_, nullptr, FALSE);
    }

    void show_about() const
    {
        TASKDIALOGCONFIG dialog{sizeof(dialog)};
        dialog.hwndParent = window_;
        dialog.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_HICON_MAIN;
        dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        dialog.pszWindowTitle = L"About Launcher Icon Browser";
        dialog.pszMainInstruction = L"Launcher Icon Browser";
        dialog.hMainIcon = reinterpret_cast<HICON>(GetClassLongPtrW(window_, GCLP_HICON));
        dialog.pszContent = L"Version " LAUNCHER_ICON_BROWSER_VERSION L"\n" LAUNCHER_ICON_BROWSER_COPYRIGHT L"\n\n"
            L"Choose a source or open a file to browse its icons. You can also drop a file, folder, path, or Shell item. "
            L"Use Manage to add a folder or edit your sources. Press F5 to rescan the current source.\n\n"
            L"Select an icon to see its details and Launcher previews. Use Append icon line to collect the icons you want, "
            L"then Copy All. In Launcher.toml, add each copied icon field to its item.";
        if (FAILED(TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr))) {
            throw std::runtime_error("Cannot open About Launcher Icon Browser.");
        }
    }

    void append_line()
    {
        const auto* record = selected_icon();
        if (!record || !IsWindowEnabled(append_)) { return; }
        auto assignment = catalog_.assignment(*record);
        if (assignment.empty()) { return; }
        lines_.push_back({*record, render(*record, scaled(16)), std::move(assignment)});
        update_scratchpad(lines_.size());
    }

    void delete_selected_lines()
    {
        if (lines_.empty()) { return; }
        DWORD start = 0, end = 0;
        SendMessageW(text_, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
        const auto first = static_cast<std::size_t>(SendMessageW(text_, EM_LINEFROMCHAR, start, 0));
        const auto last = static_cast<std::size_t>(SendMessageW(text_, EM_LINEFROMCHAR, start < end ? end - 1 : end, 0));
        if (first >= lines_.size()) { return; }
        lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(first),
            lines_.begin() + static_cast<std::ptrdiff_t>(std::min(last + 1, lines_.size())));
        update_scratchpad(first);
    }

    void update_scratchpad(std::size_t caret_line)
    {
        output_.clear();
        for (const auto& line : lines_) {
            if (!output_.empty()) { output_ += L"\r\n"; }
            output_ += line.assignment;
        }
        SetWindowTextW(text_, output_.c_str());
        const auto offset = caret_line < lines_.size() ? SendMessageW(text_, EM_LINEINDEX, caret_line, 0)
            : static_cast<LPARAM>(output_.size());
        SendMessageW(text_, EM_SETSEL, static_cast<WPARAM>(offset), offset);
        SendMessageW(text_, EM_SCROLLCARET, 0, 0);
        InvalidateRect(gutter_, nullptr, FALSE);
        const bool has_lines = !lines_.empty();
        for (const auto control : {delete_lines_, clear_, copy_}) { EnableWindow(control, has_lines); }
        const auto report = std::to_wstring(lines_.size()) + (lines_.size() == 1 ? L" line" : L" lines");
        status(has_lines ? report.c_str() : L"");
    }

    void copy_lines() const
    {
        if (output_.empty()) { return; }
        const auto bytes = (output_.size() + 1) * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!memory) { status(L"Could not copy the TOML."); return; }
        const auto buffer = GlobalLock(memory);
        bool copied = false;
        if (buffer) {
            std::memcpy(buffer, output_.c_str(), bytes);
            GlobalUnlock(memory);
            if (OpenClipboard(window_)) {
                copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
                CloseClipboard();
            }
        }
        if (!copied) { GlobalFree(memory); }
        status(copied ? L"TOML copied" : L"Could not copy the TOML.");
    }

    void manage_sources()
    {
        enum : UINT { add_folder = 1, edit_selected, remove_selected };
        const auto selected = static_cast<std::size_t>(SendMessageW(source_list_, LB_GETCURSEL, 0, 0));
        const bool editable = selected >= fixed_sources_ && selected < sources_.size();
        const UINT condition = editable ? MF_ENABLED : MF_GRAYED;
        const auto menu = CreatePopupMenu();
        if (!menu) { throw std::runtime_error("Cannot open the Sources menu."); }
        AppendMenuW(menu, MF_STRING, add_folder, L"Add &folder…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | condition, edit_selected, L"&Edit selected source…");
        AppendMenuW(menu, MF_STRING | condition, remove_selected, L"&Remove selected source");
        RECT anchor{};
        GetWindowRect(manage_, &anchor);
        const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN,
            anchor.right, anchor.bottom, 0, window_, nullptr);
        DestroyMenu(menu);
        if (command == add_folder) { open_dialog(true); }
        if (!editable) { return; }
        if (command == edit_selected) {
            if (auto edited = edit_source(window_, sources_, selected)) {
                if (SendMessageW(source_list_, LB_INSERTSTRING, selected, reinterpret_cast<LPARAM>(edited->label.c_str())) < 0) {
                    throw std::runtime_error("Cannot update the source label.");
                }
                SendMessageW(source_list_, LB_DELETESTRING, selected + 1, 0);
                sources_[selected] = std::move(*edited);
                show_source(selected);
            }
        } else if (command == remove_selected) {
            SendMessageW(source_list_, LB_DELETESTRING, selected, 0);
            sources_.erase(sources_.begin() + static_cast<std::ptrdiff_t>(selected));
            show_source(std::min(selected, sources_.size() - 1));
        }
    }

    void open_dialog(bool folders = false)
    {
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf())))) {
            throw std::runtime_error("Cannot open the Windows file picker.");
        }
        FILEOPENDIALOGOPTIONS options{};
        if (SUCCEEDED(dialog->GetOptions(&options))) {
            dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM |
                (folders ? FOS_PICKFOLDERS | FOS_PATHMUSTEXIST : FOS_FILEMUSTEXIST));
        }
        constexpr COMDLG_FILTERSPEC filters[] = {
            {L"Icon sources", L"*.ico;*.svg;*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.exe;*.dll;*.mun;*.mui;*.icl;*.cpl;*.ocx"},
            {L"All files", L"*.*"}
        };
        if (!folders) { dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters); }
        dialog->SetTitle(folders ? L"Add an icon folder" : L"Open an icon source");
        const auto result = dialog->Show(window_);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) { return; }
        ComPtr<IShellItemArray> items;
        if (FAILED(result) || FAILED(dialog->GetResults(items.GetAddressOf())) || !open_items(items.Get())) {
            status(L"No source could be opened.");
        }
    }

    bool open_items(IShellItemArray* items)
    {
        DWORD count{};
        if (FAILED(items->GetCount(&count))) { return false; }
        std::optional<std::size_t> last_opened;
        for (DWORD index = 0; index < count; ++index) {
            ComPtr<IShellItem> item;
            if (FAILED(items->GetItemAt(index, item.GetAddressOf())) || !item) { continue; }
            try {
                if (auto source = source_from_item(item.Get())) {
                    last_opened = add_source(std::move(*source));
                }
            } catch (const std::exception&) {
                // Each accepted source stays available if another item fails.
            }
        }
        if (!last_opened) { return false; }
        show_source(*last_opened);
        return true;
    }

    void show_source(std::size_t index)
    {
        SendMessageW(source_list_, LB_SETCURSEL, index, 0);
        try { select_source(); }
        catch (const std::exception&) { status(L"Could not update the gallery for this source."); }
    }

    std::size_t add_source(Source source)
    {
        const auto index = find_source(source);
        if (index == sources_.size()) {
            sources_.push_back(std::move(source));
            try { add_source_label(sources_.back()); }
            catch (...) { sources_.pop_back(); throw; }
        }
        return index;
    }

    bool open_drop(IDataObject* data)
    {
        ComPtr<IShellItemArray> items;
        if (SUCCEEDED(SHCreateShellItemArrayFromDataObject(data, IID_PPV_ARGS(items.GetAddressOf()))) && open_items(items.Get())) {
            return true;
        }
        if (auto source = source_from_address(dropped_text(data))) {
            show_source(add_source(std::move(*source)));
            return true;
        }
        status(L"Drop a file, folder, full path, or supported Shell item.");
        return false;
    }

    path executable_ = jmd::module_filename();
    Catalog catalog_;
    PreviewPane preview_{catalog_};
    std::vector<Source> sources_;
    const std::size_t fixed_sources_;
    path settings_file_;
    std::wstring settings_load_warning_;
    std::optional<WindowPosition> startup_window_;
    std::vector<IconRecord> records_;
    std::vector<ScratchLine> lines_;
    std::wstring output_;
    std::wstring preview_scale_, preview_scale_full_;
    UINT dpi_ = 96;
    double gallery_size_dip_ = 40;
    int gallery_pixels_ = 40;
    int gallery_hovered_ = -1;
    int sources_width_dip_ = 192;
    int details_width_dip_ = 272;
    int preview_height_dip_ = 0;
    int footer_caption_width_ = 0;
    int splitter_drag_origin_ = 0;
    int splitter_drag_extent_ = 0;
    Font ui_font_, heading_font_, code_font_;
    ButtonImages open_images_, copy_images_, append_images_;
    OwnedIcon help_icon_;
    HIMAGELIST gallery_images_ = nullptr;
    bool drop_target_registered_ = false;
    bool drop_active_ = false;
    bool gallery_mouse_tracked_ = false;
    bool updating_gallery_ = false;
    bool window_maximized_ = false;
    bool restoring_window_ = false;
    HWND window_ = nullptr, toolbar_ = nullptr;
    HWND sources_heading_ = nullptr, source_list_ = nullptr, open_ = nullptr, manage_ = nullptr, drop_area_ = nullptr;
    HWND gallery_heading_ = nullptr, gallery_scale_ = nullptr, gallery_size_edit_ = nullptr, gallery_unit_ = nullptr, gallery_ = nullptr;
    HWND sources_splitter_ = nullptr, details_splitter_ = nullptr;
    HWND details_heading_ = nullptr, details_ = nullptr, splitter_ = nullptr, sizes_heading_ = nullptr, preview_window_ = nullptr, append_ = nullptr;
    HWND help_ = nullptr;
    HWND toml_heading_ = nullptr, notice_ = nullptr, delete_lines_ = nullptr, clear_ = nullptr, copy_ = nullptr, gutter_ = nullptr, text_ = nullptr;
};

} // namespace
} // namespace launcher::browser

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    if (FAILED(OleInitialize(nullptr))) {
        MessageBoxW(nullptr, L"Could not initialize Windows Shell services.", L"Launcher Icon Browser", MB_OK | MB_ICONERROR);
        return 1;
    }
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    int result = 1;
    try {
        if (!InitCommonControlsEx(&controls)) { throw std::runtime_error("Cannot initialize Windows controls."); }
        launcher::browser::BrowserWindow browser;
        result = browser.run(instance, show);
    } catch (const std::exception&) {
        MessageBoxW(nullptr, L"Could not open Launcher Icon Browser.", L"Launcher Icon Browser", MB_OK | MB_ICONERROR);
    }
    OleUninitialize();
    return result;
}
