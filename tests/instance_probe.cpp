// Launcher (testing) - tests/instance_probe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#else
#include <format>
#include <jmd/pipe.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#endif

#include "launcher/instance_pipe.hpp"

namespace {

struct Probe final {
    std::wstring_view mode;
    std::optional<launcher::InstanceService> service;
};

// Deliberately faulty peers for both controller implementations. Only the
// fixture blocks its UI thread to deliver a single malformed reply.
void bad_reply(std::wstring_view mode, DWORD controller, DWORD request) {
    jmd::Pipewright pipe(std::format(L"Launcher-{}-{}-{}", controller, GetCurrentProcessId(), request));
    pipe.Alice.inherit(false);
    auto endpoint = pipe.connect();
    if (mode == L"disconnect")  return;
    wchar_t command[64]{};
    DWORD transferred = 0;
    if (!ReadFile(endpoint.get(), command, sizeof(command), &transferred, nullptr))  return;
    std::wstring text = L"restart-arguments\narguments: ";
    if (mode == L"oversize")  text.append(65536, L'x');
    if (mode == L"long")  text.append(32767, L'x');
    if (mode == L"nul")  text.push_back(L'\0');
    if (mode == L"surrogate")  text.push_back(0xD800);
    if (mode == L"wrong-kind")  text = L"closing";
    if (mode == L"bad-profile")  text = L"profile\nrecovered: maybe\nsource: test";
    const DWORD size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    WriteFile(endpoint.get(), text.data(), mode == L"odd" ? size - 1 : size, &transferred, nullptr);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM word, LPARAM parameter) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(parameter);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* probe = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    static const auto invitation = RegisterWindowMessageW(launcher::instance_invitation);
    if (probe && message == invitation) {
        if (probe->service) {
            probe->service->handle(message, word, parameter);
        } else if (probe->mode != L"ignore") {
            try { bad_reply(probe->mode, static_cast<DWORD>(word), static_cast<DWORD>(parameter)); }
            catch (...) {}
        }
        return 0;
    }
    if (message == WM_DESTROY) {
        if (probe)  probe->service.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, word, parameter);
}

int run(int count, wchar_t** arguments) {
    if (count != 3 && count != 4)  return 2;
    Probe probe{arguments[1], std::nullopt};
    WNDCLASSW type{};
    type.lpfnWndProc = window_proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"Dlugosz.InstancePipe.Probe.v1";
    if (!RegisterClassW(&type)) { return 4; }
    const HWND window = CreateWindowExW(0, type.lpszClassName, L"Instance pipe probe", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, type.hInstance, &probe);
    if (!window) { return 5; }
    if (probe.mode == L"reply" || probe.mode == L"max") {
        auto text = probe.mode == L"max" ? std::wstring(32766, L'x') : std::wstring(arguments[2]);
        probe.service.emplace(window, std::move(text), launcher::InstanceProfile{L"D:\\資料\\profile.toml", false});
    }
    std::wprintf(L"%llu\n", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(window)));
    std::fflush(stdout);
    if (count == 4) {
        const HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, arguments[3]);
        if (!ready) { DestroyWindow(window); return 6; }
        const BOOL signalled = SetEvent(ready);
        CloseHandle(ready);
        if (!signalled) { DestroyWindow(window); return 7; }
    }
    MSG message{};
    for (;;) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) { return result == 0 ? 0 : 8; }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

} // namespace

int wmain(int count, wchar_t** arguments) {
    try { return run(count, arguments); }
    catch (...) { return 9; }
}
