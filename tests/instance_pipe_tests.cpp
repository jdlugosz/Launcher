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
#include <span>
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

    launcher::InstanceConnection open_session(DWORD timeout = 5000) const {
        return launcher::InstanceConnection(window, process.information.dwProcessId, timeout);
    }
};

} // namespace

TEST_CASE("One conversation queries a running dock and closes it", "[instance-pipe]") {
    const std::wstring arguments = L"--config \"C:\\資料\\two docks\\右.toml\" --label \"🛠 café\"";
    Probe dock(L"reply", arguments);
    auto connection = dock.open_session();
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
    auto first = maximum.open_session();
    auto second = maximum.open_session();
    CHECK(first.restart_arguments() == std::wstring(32766, L'界'));
    CHECK(empty.open_session().restart_arguments().empty());
    CHECK(second.restart_arguments() == std::wstring(32766, L'界'));
    const auto profile = second.profile();
    CHECK(profile.recovered);
    CHECK(profile.path == std::wstring(32767, L'界'));
    CHECK(Probe(L"wire").open_session().restart_arguments() == L"資料😀");
}

TEST_CASE("A stalled reply does not delay another controller or dock shutdown", "[instance-pipe]") {
    using namespace std::literals;
    Probe dock(L"max");
    jmd::Pipewright controller(L"Launcher");
    const auto invitation = controller.listen(dock.process.information.dwProcessId);
    REQUIRE(PostMessageW(dock.window, RegisterWindowMessageW(launcher::instance_invitation),
                         invitation.server, invitation.serial));
    const auto deadline = GetTickCount64() + 5000;
    auto stalled = controller.wait_for_Alice(deadline);
    const auto request = std::as_bytes(std::span(u8"get-restart-arguments"sv));
    REQUIRE(jmd::write_async(stalled.get(), request).get(deadline) == request.size());

    // Leave a maximum-size response in the pipe without consuming any of it.
    DWORD queued = 0;
    do {
        REQUIRE(PeekNamedPipe(stalled.get(), nullptr, 0, nullptr, &queued, nullptr));
        REQUIRE(GetTickCount64() < deadline);
        if (!queued)  Sleep(10);
    } while (!queued);

    auto second = dock.open_session();
    CHECK(second.profile().path == std::wstring(32767, L'界'));
    second.shutdown();
    REQUIRE(WaitForSingleObject(dock.process.information.hProcess, 3000) == WAIT_OBJECT_0);
    dock.window = nullptr;
}

TEST_CASE("Idle connections do not hold up a dock closing", "[instance-pipe]") {
    Probe dock(L"reply");
    auto first = dock.open_session();
    auto second = dock.open_session();
    auto third = dock.open_session();
    auto fourth = dock.open_session();
    REQUIRE_THROWS_AS(dock.open_session(150), std::system_error);
    first.shutdown();
    REQUIRE(WaitForSingleObject(dock.process.information.hProcess, 2000) == WAIT_OBJECT_0);
    dock.window = nullptr;
    REQUIRE_THROWS_AS(second.profile(), std::system_error);
}

TEST_CASE("Connect v2 handles only its own invitation and exact UTF-8 commands", "[instance-pipe]") {
    using namespace std::literals;
    launcher::InstanceService service(nullptr, L"", {L"C:\\test.toml"});
    const auto message = RegisterWindowMessageW(L"Dlugosz.Launcher.Connect.v2");
    REQUIRE(message != 0);
    REQUIRE(service.handle(message, 0, 0));
    CHECK_FALSE(service.handle(RegisterWindowMessageW(L"Dlugosz.Launcher.Connect.v1"), 0, 0));

    Probe dock(L"reply");
    const auto query = [&](std::u8string_view command) {
        jmd::Pipewright caller(L"Launcher");
        const auto invite = caller.listen(dock.process.information.dwProcessId);
        REQUIRE(PostMessageW(dock.window, message, invite.server, invite.serial));
        const auto deadline = GetTickCount64() + 5000;
        auto pipe = caller.wait_for_Alice(deadline);
        REQUIRE(jmd::write_async(pipe.get(), std::as_bytes(std::span(command))).get(deadline) == command.size());
        char8_t reply[128];
        try {
            const auto count = jmd::read_async(pipe.get(), std::as_writable_bytes(std::span(reply))).get(deadline);
            return std::u8string(reply, count);
        } catch (const std::system_error& error) {
            const auto code = error.code().value();
            if (code != ERROR_BROKEN_PIPE && code != ERROR_PIPE_NOT_CONNECTED)  throw;
            return std::u8string{};
        }
    };
    CHECK(query(u8"get-profile") == u8"profile\nrecovered: no\nsource: D:\\資料\\profile.toml");
    CHECK(query(u8"資料😀") == u8"unsupported");
    CHECK(query(std::u8string(64, u8'x')) == u8"unsupported");
    CHECK(query(std::u8string(65, u8'x')).empty());
    CHECK(query(u8"\ufeffshutdown").empty());
    CHECK(query(u8"shutdown\0"sv).empty());
    CHECK(query(u8"c\0l\0o\0s\0e\0"sv).empty());
    CHECK(query(u8"shutdown"s.append({0xc0, 0x80})).empty());
    CHECK(query(u8"shutdown"s.append({0xed, 0xa0, 0x80})).empty());
    CHECK(query(u8"shutdown"s.append({0xf0, 0x9f, 0x98})).empty());
    CHECK(query(u8"close") == u8"closed");
}

TEST_CASE("A close reply is the last message even if the controller keeps its end open", "[instance-pipe]") {
    using namespace std::literals;
    Probe dock(L"reply");
    jmd::Pipewright controller(L"Launcher");
    const auto invitation = controller.listen(dock.process.information.dwProcessId);
    REQUIRE(PostMessageW(dock.window, RegisterWindowMessageW(launcher::instance_invitation),
                         invitation.server, invitation.serial));
    const auto deadline = GetTickCount64() + 5000;
    auto pipe = controller.wait_for_Alice(deadline);
    const auto command = std::as_bytes(std::span(u8"close"sv));
    REQUIRE(jmd::write_async(pipe.get(), command).get(deadline) == command.size());
    char8_t reply[16]{};
    const auto size = jmd::read_async(pipe.get(), std::as_writable_bytes(std::span(reply))).get(deadline);
    REQUIRE(std::u8string_view(reply, size) == u8"closed"sv);
    while (PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, nullptr, nullptr)) {
        REQUIRE(GetTickCount64() < deadline);
        Sleep(10);
    }
    const auto error = GetLastError();
    CHECK((error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED));
    CHECK_FALSE(dock.open_session().profile().path.empty());
}

TEST_CASE("Closing the conversation leaves the drawer available for another invitation", "[instance-pipe]") {
    Probe dock(L"reply");
    auto channel = dock.open_session();
    const auto profile = channel.profile();
    channel.reveal();
    channel.close();
    channel.close();
    REQUIRE_THROWS_AS(channel.profile(), std::system_error);
    REQUIRE(dock.open_session().profile().path == profile.path);
}

TEST_CASE("Untrusted or expired instance replies are rejected", "[instance-pipe]") {
    for (auto mode : {L"disconnect", L"nul", L"surrogate", L"overlong", L"truncated", L"bom", L"utf16",
                      L"oversize", L"long", L"long-pair", L"wrong-kind"}) {
        CAPTURE(mode);
        Probe peer(mode);
        REQUIRE_THROWS_AS(peer.open_session().restart_arguments(), std::system_error);
    }
    Probe unsupported(L"unsupported-close");
    REQUIRE_THROWS_AS(unsupported.open_session().close(), std::system_error);
    Probe malformed(L"bad-profile");
    REQUIRE_THROWS_AS(malformed.open_session().profile(), std::system_error);
    Probe silent(L"ignore");
    REQUIRE_THROWS_AS(silent.open_session(100), std::system_error);
    REQUIRE_THROWS_AS(launcher::InstanceConnection(silent.window, GetCurrentProcessId()), std::system_error);
    REQUIRE_THROWS_AS(launcher::InstanceConnection(nullptr, GetCurrentProcessId()), std::system_error);
    Probe dock(L"reply");
    auto expired = dock.open_session(200);
    Sleep(250);
    REQUIRE_THROWS_AS(expired.profile(), std::system_error);
}

TEST_CASE("A posted invitation cannot vouch for another process", "[instance-pipe]") {
    Probe other(L"reply"), dock(L"reply");
    const auto claimed = other.process.information.dwProcessId;
    const auto target = dock.process.information.dwProcessId;
    constexpr DWORD serial = 73;
    // Intentionally forge another server's PID. Pipewright always supplies
    // our real PID, so build this invalid endpoint directly in the fixture.
    const auto name = std::format(LR"(\\.\pipe\Launcher-{}-{}-{})", claimed, target, serial);
    auto pipe = jmd::hold(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr));
    REQUIRE(pipe);
    REQUIRE(PostMessageW(dock.window, RegisterWindowMessageW(launcher::instance_invitation), claimed, serial));

    // Without a command from us the dock must open, reject and disconnect.
    // Observing the broken pipe distinguishes rejection from a missed invitation.
    const auto deadline = GetTickCount64() + 3000;
    for (;;) {
        if (!PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, nullptr, nullptr)) {
            const auto error = GetLastError();
            if (error == ERROR_BROKEN_PIPE || error == ERROR_NO_DATA)  break;
            REQUIRE((error == ERROR_BAD_PIPE || error == ERROR_PIPE_LISTENING));
        }
        REQUIRE(GetTickCount64() < deadline);
        Sleep(10);
    }
    CHECK(dock.open_session().restart_arguments().empty());
}

TEST_CASE("Instance services validate the configured reply before accepting requests", "[instance-pipe]") {
    const launcher::InstanceProfile profile{L"C:\\Launcher.toml"};
    REQUIRE_NOTHROW(launcher::InstanceService(nullptr, L"", profile));
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, L"", {}), std::invalid_argument);
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, std::wstring(L"bad\0text", 8), profile), std::invalid_argument);
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, L"bad\xd800", profile), std::invalid_argument);
    REQUIRE_THROWS_AS(launcher::InstanceService(nullptr, L"", {L"C:\\\xdc00.toml"}), std::invalid_argument);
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
