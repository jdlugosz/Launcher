// Launcher - include/launcher/instance_pipe.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>
#ifndef __INTELLISENSE__
import jmd.handle;
#else
#include <memory>
#include <string>
#include <string_view>
#include <jmd/handle.hpp>
#endif

namespace launcher {

inline constexpr wchar_t instance_invitation[] = L"Dlugosz.Launcher.Connect.v1";

struct InstanceProfile {
    std::wstring path;
    bool recovered = false;
};

// The controller owns the server. Pin the process independently of its HWND.
// One request at a time, with one deadline for connection and all exchanges.
class InstanceConnection final {
public:
    InstanceConnection(HWND window, DWORD process_id, DWORD timeout_ms = 5000);
    [[nodiscard]] std::wstring restart_arguments();
    [[nodiscard]] InstanceProfile profile();
    void shutdown();

private:
    std::wstring exchange(std::wstring_view request, std::wstring_view prefix);
    ULONGLONG deadline_;
    jmd::OwnedHandle pipe_;
    jmd::OwnedHandle process_;
};

// A live dock accepts invitations at its existing window. No pipe, listener
// thread or reply window is needed when there are no active conversations.
class InstanceService final {
public:
    InstanceService(HWND window, std::wstring arguments, InstanceProfile profile);
    ~InstanceService();
    InstanceService(const InstanceService&) = delete;
    InstanceService& operator=(const InstanceService&) = delete;

    [[nodiscard]] const std::wstring& restart_arguments() const noexcept;
    bool handle(UINT message, WPARAM controller, LPARAM request) noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace launcher
