// Launcher - include/launcher/instance_pipe.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>
#ifndef __INTELLISENSE__
import jmd.handle;
#else
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <jmd/handle.hpp>
#endif

namespace launcher {

// Launcher and Setup register this name independently to agree on the
// invitation message. The subsequent commands travel over the pipe.
inline constexpr wchar_t instance_invitation[] = L"Dlugosz.Launcher.Connect.v2";

struct InstanceProfile {
    std::wstring path;
    bool recovered = false;
};

// The controller creates the pipe and invites a running Launcher instance
// to open the other end. Keep a handle to that process so its exit can
// interrupt a pending connection, read or write.
// One request at a time, with one deadline for connection and all exchanges.
class InstanceConnection final {
public:
    InstanceConnection(HWND window, DWORD process_id, DWORD timeout_ms = 5000);
    [[nodiscard]] std::wstring restart_arguments();
    [[nodiscard]] InstanceProfile profile();
    void reveal();
    void close();    // End only this conversation.
    void shutdown(); // Ask the dock to exit.

private:
    void finish(std::u8string_view request, std::u8string_view reply);
    std::u8string exchange(std::u8string_view request, std::size_t reply_limit);
    ULONGLONG deadline_;
    jmd::OwnedHandle pipe_;
    jmd::OwnedHandle process_;
};

// The first invitation starts a single service loop for this dock. Its
// callbacks never run on the window thread. Destruction stops and joins it.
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
