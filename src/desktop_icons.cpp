// Launcher - src/desktop_icons.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/desktop_icons.hpp"

#include <shldisp.h>
#include <shdispid.h>

namespace launcher {
namespace {

using Microsoft::WRL::ComPtr;

class ComScope final {
public:
    ComScope() noexcept : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_)) {
            CoUninitialize();
        }
    }
    bool available() const noexcept {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }
private:
    HRESULT result_;
};

UINT desktop_dpi() noexcept {
    UINT dpi = GetDpiForWindow(GetShellWindow());
    if (dpi == 0) {
        dpi = GetDpiForSystem();
    }
    return dpi == 0 ? 96 : dpi;
}

NativeDesktopIconSize metric_fallback() noexcept {
    const UINT dpi = desktop_dpi();
    int pixels = GetSystemMetricsForDpi(SM_CXICON, dpi);
    if (pixels <= 0) {
        pixels = 32;
    }
    return {static_cast<float>(pixels) * 96.0F / static_cast<float>(dpi),
            pixels, dpi, false};
}

HRESULT find_desktop_view(IShellView** view) noexcept {
    ComPtr<IShellWindows> windows;
    HRESULT result = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(windows.GetAddressOf()));
    if (FAILED(result)) { return result; }
    VARIANT location{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    VARIANT root{};
    long unused_window = 0;
    ComPtr<IDispatch> dispatch;
    result = windows->FindWindowSW(&location, &root, SWC_DESKTOP,
        &unused_window, SWFO_NEEDDISPATCH, dispatch.GetAddressOf());
    if (FAILED(result)) { return result; }
    if (result != S_OK || !dispatch) { return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); }
    ComPtr<IServiceProvider> provider;
    result = dispatch.As(&provider);
    if (FAILED(result)) { return result; }
    ComPtr<IShellBrowser> browser;
    result = provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.GetAddressOf()));
    if (FAILED(result)) { return result; }
    return browser->QueryActiveShellView(view);
}

class DesktopIconSizeSink final : public IDispatch {
public:
    DesktopIconSizeSink(HWND window, UINT notification) noexcept
        : window_(window), notification_(notification) {}

    void disable() noexcept { window_ = nullptr; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (object == nullptr) { return E_POINTER; }
        *object = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDispatch && iid != DIID_DShellFolderViewEvents) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IDispatch*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto count = InterlockedDecrement(&references_);
        if (count == 0) { delete this; }
        return count;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (count == nullptr) { return E_POINTER; }
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS*, VARIANT* result,
                                     EXCEPINFO*, UINT*) override {
        if (id == DISPID_ICONSIZECHANGED && window_ != nullptr) {
            // Leave the Explorer callback before querying the view or drawing.
            PostMessageW(window_, notification_, 0, 0);
        }
        if (result != nullptr) {
            // Selection and other events also arrive on this connection point.
            // Allow events such as BeginDrag that accept a cancellation result.
            VariantInit(result);
            result->vt = VT_BOOL;
            result->boolVal = VARIANT_TRUE;
        }
        return S_OK;
    }
private:
    LONG references_ = 1;
    HWND window_;
    UINT notification_;
};

} // namespace

NativeDesktopIconSize sample_desktop_icon_size() noexcept {
    const auto fallback = metric_fallback();
    const ComScope com;
    if (!com.available()) { return fallback; }

    ComPtr<IShellView> view;
    if (FAILED(find_desktop_view(view.GetAddressOf()))) {
        return fallback;
    }
    HWND window = nullptr;
    if (FAILED(view->GetWindow(&window)) || window == nullptr) {
        return fallback;
    }
    const UINT dpi = GetDpiForWindow(window);
    if (dpi == 0) {
        return fallback;
    }
    ComPtr<IFolderView2> folder;
    if (FAILED(view.As(&folder))) {
        return fallback;
    }
    FOLDERVIEWMODE mode = FVM_AUTO;
    int nominal_size = 0;
    if (FAILED(folder->GetViewModeAndIconSize(&mode, &nominal_size)) || nominal_size <= 0) {
        return fallback;
    }
    // The desktop view reports its nominal size (48 at 125% draws as 60 px).
    // Preserve that size in DIPs and apply DPI only for physical diagnostics.
    return {static_cast<float>(nominal_size),
            MulDiv(nominal_size, static_cast<int>(dpi), 96), dpi, true};
}

struct DesktopIconSizeSubscription::Connection final {
    ComPtr<IConnectionPoint> point;
    ComPtr<DesktopIconSizeSink> sink;
    DWORD cookie = 0;

    ~Connection() {
        if (sink) { sink->disable(); }
        if (cookie != 0) { point->Unadvise(cookie); }
    }
};

DesktopIconSizeSubscription::DesktopIconSizeSubscription() noexcept = default;
DesktopIconSizeSubscription::~DesktopIconSizeSubscription() = default;

HRESULT DesktopIconSizeSubscription::connect(HWND window, UINT notification) noexcept {
    ComPtr<IShellView> view;
    HRESULT result = find_desktop_view(view.GetAddressOf());
    if (FAILED(result)) { return result; }
    ComPtr<IDispatch> background;
    result = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.GetAddressOf()));
    if (FAILED(result)) { return result; }
    ComPtr<IConnectionPointContainer> container;
    result = background.As(&container);
    if (FAILED(result)) { return result; }
    auto candidate = std::unique_ptr<Connection>(new (std::nothrow) Connection);
    if (!candidate) { return E_OUTOFMEMORY; }
    result = container->FindConnectionPoint(DIID_DShellFolderViewEvents, candidate->point.GetAddressOf());
    if (FAILED(result)) { return result; }
    candidate->sink.Attach(new (std::nothrow) DesktopIconSizeSink(window, notification));
    if (!candidate->sink) { return E_OUTOFMEMORY; }
    result = candidate->point->Advise(candidate->sink.Get(), &candidate->cookie);
    if (FAILED(result)) { return result; }
    if (!IsWindow(window)) { return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE); }
    connection_ = std::move(candidate);
    return S_OK;
}

void DesktopIconSizeSubscription::reset() noexcept {
    connection_.reset();
}

} // namespace launcher
