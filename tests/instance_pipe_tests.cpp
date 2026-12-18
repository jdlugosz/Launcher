// Launcher (testing) - tests/instance_pipe_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#include "launcher/seenthemall.hh"
#else
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <jmd/pipe.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#endif

#include "launcher/instance_pipe.hpp"
#include "win32/command_argument.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

struct Process final {
    PROCESS_INFORMATION information{};
    ~Process() {
        if (information.hProcess) {
            if (WaitForSingleObject(information.hProcess, 2500) == WAIT_TIMEOUT) {
                // Only this fixture's freshly created subprocess is affected.
                TerminateProcess(information.hProcess, 99);
                WaitForSingleObject(information.hProcess, 1000);
            }
            CloseHandle(information.hProcess);
        }
        if (information.hThread) { CloseHandle(information.hThread); }
    }
};

std::filesystem::path probe_path() {
    std::wstring text(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, text.data(), static_cast<DWORD>(text.size()));
    REQUIRE(length > 0);
    REQUIRE(length < text.size());
    text.resize(length);
    return std::filesystem::path(text).parent_path() / L"LauncherInstanceProbe.exe";
}

HWND process_window(DWORD process) {
    struct Search { DWORD process; HWND result = nullptr; } search{process};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& search = *reinterpret_cast<Search*>(data);
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        wchar_t type[128]{};
        if (process == search.process && GetClassNameW(window, type, 128) &&
                std::wstring_view(type) == L"Dlugosz.InstancePipe.Probe.v1") {
            search.result = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

struct Probe final {
    Process process;
    HWND window = nullptr;

    explicit Probe(std::wstring_view mode, std::wstring_view response = L"") {
        static std::atomic<unsigned> sequence{0};
        const auto event_name = L"Local\\InstancePipe-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1));
        const auto ready = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, event_name.c_str()));
        REQUIRE(ready);
        const auto executable = probe_path();
        auto command = win32::quote_command_argument(executable.wstring());
        for (const auto argument : {mode, response, std::wstring_view(event_name)}) {
            command += L" " + win32::quote_command_argument(argument);
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        REQUIRE(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process.information));
        const HANDLE events[]{ready.get(), process.information.hProcess};
        REQUIRE(WaitForMultipleObjects(2, events, FALSE, 5000) == WAIT_OBJECT_0);
        window = process_window(process.information.dwProcessId);
        REQUIRE(window != nullptr);
    }

    ~Probe() { if (window) { PostMessageW(window, WM_CLOSE, 0, 0); } }

    launcher::InstanceConnection connect(DWORD timeout = 5000) const {
        return launcher::InstanceConnection(window, process.information.dwProcessId, timeout);
    }
};

} // namespace

TEST_CASE("One conversation queries a running dock and closes it", "[instance-pipe]") {
    const std::wstring arguments = L"--config \"C:\\資料\\two docks\\右.toml\" --label \"🛠 café\"";
    Probe dock(L"reply", arguments);
    auto connection = dock.connect();
    CHECK(connection.restart_arguments() == arguments);
    const auto profile = connection.profile();
    CHECK_FALSE(profile.recovered);
    CHECK(profile.path == L"D:\\資料\\profile.toml");
    CHECK(connection.restart_arguments() == arguments);
    connection.shutdown();
    REQUIRE(WaitForSingleObject(dock.process.information.hProcess, 3000) == WAIT_OBJECT_0);
    dock.window = nullptr;
}

TEST_CASE("Empty, long and simultaneous instance replies preserve exact arguments", "[instance-pipe]") {
    Probe empty(L"reply"), maximum(L"max");
    auto first = maximum.connect();
    auto second = maximum.connect();
    CHECK(first.restart_arguments() == std::wstring(32766, L'x'));
    CHECK(empty.connect().restart_arguments().empty());
    CHECK(second.restart_arguments() == std::wstring(32766, L'x'));
}

TEST_CASE("Idle connections do not hold up a dock closing", "[instance-pipe]") {
    Probe dock(L"reply");
    auto first = dock.connect();
    auto second = dock.connect();
    auto third = dock.connect();
    auto fourth = dock.connect();
    REQUIRE_THROWS_AS(dock.connect(150), std::system_error);
    first.shutdown();
    REQUIRE(WaitForSingleObject(dock.process.information.hProcess, 2000) == WAIT_OBJECT_0);
    dock.window = nullptr;
    REQUIRE_THROWS_AS(second.profile(), std::system_error);
}

TEST_CASE("Untrusted or expired instance replies are rejected", "[instance-pipe]") {
    for (auto mode : {L"disconnect", L"nul", L"odd", L"surrogate", L"oversize", L"long", L"wrong-kind"}) {
        CAPTURE(mode);
        Probe peer(mode);
        REQUIRE_THROWS_AS(peer.connect().restart_arguments(), std::system_error);
    }
    Probe malformed(L"bad-profile");
    REQUIRE_THROWS_AS(malformed.connect().profile(), std::system_error);
    Probe silent(L"ignore");
    REQUIRE_THROWS_AS(silent.connect(100), std::system_error);
    REQUIRE_THROWS_AS(launcher::InstanceConnection(silent.window, GetCurrentProcessId()), std::system_error);
    REQUIRE_THROWS_AS(launcher::InstanceConnection(nullptr, GetCurrentProcessId()), std::system_error);
    Probe dock(L"reply");
    auto expired = dock.connect(200);
    Sleep(250);
    REQUIRE_THROWS_AS(expired.profile(), std::system_error);
}

TEST_CASE("A posted invitation cannot vouch for another process", "[instance-pipe]") {
    Probe other(L"reply"), dock(L"reply");
    const auto claimed = other.process.information.dwProcessId;
    const auto target = dock.process.information.dwProcessId;
    constexpr DWORD serial = 73;
    auto pipe = jmd::Pipewright(std::format(L"Launcher-{}-{}-{}", claimed, target, serial)).listen();
    auto event = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    REQUIRE(event);
    OVERLAPPED accept{};
    accept.hEvent = event.get();
    REQUIRE(PostMessageW(dock.window, RegisterWindowMessageW(launcher::instance_invitation), claimed, serial));
    if (!ConnectNamedPipe(pipe.get(), &accept)) {
        const auto error = GetLastError();
        if (error == ERROR_IO_PENDING) {
            DWORD bytes = 0;
            const bool done = WaitForSingleObject(event.get(), 3000) == WAIT_OBJECT_0;
            if (!done)  CancelIoEx(pipe.get(), &accept);
            const auto result = GetOverlappedResult(pipe.get(), &accept, &bytes, TRUE);
            REQUIRE(done);
            REQUIRE(result);
        } else {
            REQUIRE((error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA));
        }
    }
    // The real server is this test process. The dock must disconnect even
    // without a command, then accept a correctly addressed invitation.
    const auto deadline = GetTickCount64() + 2000;
    while (PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, nullptr, nullptr)) {
        REQUIRE(GetTickCount64() < deadline);
        Sleep(10);
    }
    const auto error = GetLastError();
    REQUIRE((error == ERROR_BROKEN_PIPE || error == ERROR_NO_DATA));
    CHECK(dock.connect().restart_arguments().empty());
}

TEST_CASE("Instance services validate the configured reply before accepting requests", "[instance-pipe]") {
    const launcher::InstanceProfile profile{L"C:\\Launcher.toml"};
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, std::wstring(L"bad\0text", 8), profile), std::invalid_argument);
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, std::wstring(32767, L'x'), profile), std::invalid_argument);
}

TEST_CASE("Command arguments quote with Windows parsing rules", "[instance-pipe]") {
    const std::array<std::wstring_view, 7> arguments{L"", L"plain", L"two words", L"資料", L"C:\\trailing\\", L"a\"b", L"slashes\\\\\"and quote"};
    std::wstring command = L"program";
    for (const auto argument : arguments) { command += L" " + win32::quote_command_argument(argument); }
    int count = 0;
    auto** parsed = CommandLineToArgvW(command.c_str(), &count);
    REQUIRE(parsed != nullptr);
    struct Arguments final { wchar_t** value; ~Arguments() { LocalFree(value); } } owned{parsed};
    REQUIRE(static_cast<std::size_t>(count) == arguments.size() + 1);
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        REQUIRE(std::wstring_view(parsed[index + 1]) == arguments[index]);
    }
    REQUIRE_THROWS_AS(win32::quote_command_argument(std::wstring_view(L"bad\0arg", 7)), std::invalid_argument);
}
