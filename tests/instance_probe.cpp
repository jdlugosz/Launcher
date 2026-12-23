// Launcher (testing) - tests/instance_probe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#else
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <jmd/pipe.hpp>
#endif

#include "launcher/instance_pipe.hpp"

namespace {

struct Probe final {
    std::wstring_view mode;
    std::optional<launcher::InstanceService> service;
    jmd::OwnedHandle stalled;
};

// Scripted wire replies for both callers, independent of the real service.
// Only the fixture blocks its UI thread to deliver a single reply.
void scripted_reply(Probe& probe, DWORD controller, DWORD serial) {
    const auto mode = probe.mode;
    if (mode == L"exit-before-connect")  ExitProcess(0);
    jmd::Pipewright pipe(L"Launcher");
    pipe.Alice.inherit(false);
    auto endpoint = pipe.open_Alice(jmd::PipeInvitation{controller, serial});
    if (mode == L"disconnect")  return;
    char8_t command[64]{};
    DWORD transferred = 0;
    if (!ReadFile(endpoint.get(), command, sizeof(command), &transferred, nullptr))  return;
    // Bypass the handle destructor so Windows closes the endpoint on process exit.
    if (mode == L"exit-after-read")  ExitProcess(0);
    if (mode == L"stall") {
        // Keep the pipe open without replying. The window can still accept WM_CLOSE.
        probe.stalled = std::move(endpoint);
        return;
    }
    const std::u8string_view request(command, transferred);
    std::u8string text = u8"restart-arguments\narguments: ";
    if (mode == L"wire") {
        // Independent of both implementations. A UTF-16 command, extra NUL
        // or BOM must not accidentally produce a valid response.
        if (request != u8"get-restart-arguments")  return;
        text += u8"資料😀";
    }
    if (mode == L"oversize")  text.append(100000, u8'x');
    if (mode == L"long")  text.append(32767, u8'x');
    if (mode == L"long-pair") { text.append(32765, u8'x'); text += u8"😀"; }
    if (mode == L"nul")  text.push_back(u8'\0');
    if (mode == L"surrogate")  text.append({0xed, 0xa0, 0x80});
    if (mode == L"overlong")  text.append({0xc0, 0xaf});
    if (mode == L"truncated")  text.append({0xf0, 0x9f, 0x98});
    if (mode == L"bom")  text.insert(0, u8"\ufeff");
    if (mode == L"utf16")  text = std::u8string(u8"r\0e\0s\0t\0", 8);
    if (mode == L"wrong-kind")  text = u8"closing";
    if (mode == L"bad-profile")  text = u8"profile\nrecovered: maybe\nsource: test";
    if (mode == L"unsupported-close")  text = u8"unsupported";
    WriteFile(endpoint.get(), text.data(), static_cast<DWORD>(text.size()), &transferred, nullptr);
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
            try { scripted_reply(*probe, static_cast<DWORD>(word), static_cast<DWORD>(parameter)); }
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
    Probe probe{arguments[1], std::nullopt, {}};
    WNDCLASSW type{};
    type.lpfnWndProc = window_proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"Dlugosz.InstancePipe.Probe.v1";
    if (!RegisterClassW(&type)) { return 4; }
    const HWND window = CreateWindowExW(0, type.lpszClassName, L"Instance pipe probe", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, type.hInstance, &probe);
    if (!window) { return 5; }
    if (probe.mode == L"reply" || probe.mode == L"max") {
        const bool maximum = probe.mode == L"max";
        auto text = maximum ? std::wstring(32766, L'界') : std::wstring(arguments[2]);
        auto path = maximum ? std::wstring(32767, L'界') : std::wstring(L"D:\\資料\\profile.toml");
        probe.service.emplace(window, std::move(text), launcher::InstanceProfile{std::move(path), maximum});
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
