// Launcher (testing) - tests/restart_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#include "launcher/seenthemall.hh"
#else
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <format>
#include <future>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <jmd/pipe.hpp>
#endif

#include "../src/startup_mutex.hpp"
#include "../src/startup_handoff.hpp"
#include "../src/startup_diagnostic.hpp"
#include "launcher/settings.hpp"
#include "launcher/jmd_text.hpp"
#include "launcher/instance_pipe.hpp"
#include "win32/command_argument.hpp"

#include <catch2/catch_test_macros.hpp>

#include <tlhelp32.h>
#include <commctrl.h>

namespace {

launcher::InstanceConnection connect_to(HWND window) {
    DWORD pid = 0;
    REQUIRE(GetWindowThreadProcessId(window, &pid));
    return launcher::InstanceConnection(window, pid);
}

struct TestHandle final {
    HANDLE value = nullptr;
    ~TestHandle() { if (value && value != INVALID_HANDLE_VALUE) { CloseHandle(value); } }
};

std::filesystem::path test_directory() {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    REQUIRE(length > 0);
    REQUIRE(length < executable.size());
    executable.resize(length);
    return std::filesystem::path(executable).parent_path();
}

std::wstring probe_argument(std::wstring_view value) {
    // The owned temporary filenames and event names contain no quote characters.
    REQUIRE(value.find(L'"') == std::wstring_view::npos);
    return L"\"" + std::wstring(value) + L"\"";
}

HANDLE duplicate(HANDLE handle) {
    HANDLE result = nullptr;
    REQUIRE(DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &result, 0, FALSE,
        DUPLICATE_SAME_ACCESS));
    return result;
}

bool closed(std::uintptr_t handle) {
    DWORD flags = 0;
    return !GetHandleInformation(reinterpret_cast<HANDLE>(handle), &flags) &&
        GetLastError() == ERROR_INVALID_HANDLE;
}

bool send(HANDLE pipe, std::u8string_view command) {
    const auto bytes = static_cast<DWORD>(command.size());
    DWORD count = 0;
    return WriteFile(pipe, command.data(), bytes, &count, nullptr) && count == bytes;
}

std::u8string receive(HANDLE pipe, DWORD timeout = 5000) {
    const auto deadline = GetTickCount64() + timeout;
    DWORD available = 0;
    while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && !available) {
        if (GetTickCount64() >= deadline)  return {};
        Sleep(5);
    }
    char8_t message[4096];
    DWORD count = 0;
    if (!available || !ReadFile(pipe, message, sizeof(message), &count, nullptr))  return {};
    return {message, count};
}

struct HandoffChannels final {
    jmd::OwnedHandle child, controller;

    explicit HandoffChannels(std::u8string_view request) {
        jmd::Pipewright pipe(L"LauncherHandoffTest");
        pipe.Bob.overlapped(false);
        std::tie(child, controller) = pipe();
        if (!request.empty())  REQUIRE(send(controller.get(), request));
    }
};

struct TestProcess final {
    PROCESS_INFORMATION information{};
    bool suspended = false;

    ~TestProcess() {
        if (suspended && information.hThread) { ResumeThread(information.hThread); }
        if (information.hProcess) {
            // These handles refer exclusively to processes created by this test.
            if (WaitForSingleObject(information.hProcess, 2000) == WAIT_TIMEOUT) {
                TerminateProcess(information.hProcess, 99);
                WaitForSingleObject(information.hProcess, 2000);
            }
            CloseHandle(information.hProcess);
        }
        if (information.hThread) { CloseHandle(information.hThread); }
    }
};

struct RestartFixture final {
    std::filesystem::path directory;
    std::filesystem::path configuration;
    std::filesystem::path receipt;
    std::wstring event_prefix;

    RestartFixture() {
        static std::atomic<unsigned> sequence = 0;
        const auto unique = std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1));
        directory = std::filesystem::temp_directory_path() / (L"Launcher restart 資料 " + unique);
        REQUIRE(std::filesystem::create_directory(directory));
        configuration = directory / L"fixture with spaces.toml";
        receipt = directory / L"parent receipt.bin";
        event_prefix = L"Local\\LauncherRestartTest-" + unique;
    }

    ~RestartFixture() {
        std::error_code ignored;
        std::filesystem::remove(receipt, ignored);
        std::filesystem::remove(configuration, ignored);
        std::filesystem::remove(launcher::runtime_settings_path(configuration), ignored);
        std::filesystem::remove(directory / L"restart.log", ignored);
        std::filesystem::remove(directory / L"colors-palette-fixture.toml", ignored);
        std::filesystem::remove(directory, ignored);
    }

    void write(std::string_view source) {
        std::ofstream output(configuration, std::ios::binary | std::ios::trunc);
        output.write(source.data(), static_cast<std::streamsize>(source.size()));
        output.close();
        REQUIRE(output);
    }

    std::string read() const {
        std::ifstream input(configuration, std::ios::binary);
        REQUIRE(input);
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
};

HWND process_window(DWORD process, const wchar_t* class_name) {
    struct Search { DWORD process; const wchar_t* class_name; HWND window = nullptr; } search{process, class_name};
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto& target = *reinterpret_cast<Search*>(parameter);
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process != target.process) { return TRUE; }
        wchar_t name[128]{};
        const int length = GetClassNameW(window, name, 128);
        if (length > 0 && std::wstring_view(name, static_cast<std::size_t>(length)) == target.class_name) {
            target.window = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.window;
}

bool responsive(HWND window) {
    DWORD_PTR result = 0;
    return window && SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &result);
}

struct TestRecoveryDirectory final {
    std::filesystem::path path;
    std::wstring previous;
    explicit TestRecoveryDirectory(const std::filesystem::path& root) : path(root / L"isolated-test-data") {
        const auto size = GetEnvironmentVariableW(L"LAUNCHER_TEST_RECOVERY_DIRECTORY", nullptr, 0);
        if (size) {
            previous.resize(size);
            previous.resize(GetEnvironmentVariableW(L"LAUNCHER_TEST_RECOVERY_DIRECTORY", previous.data(), size));
        }
        REQUIRE(std::filesystem::create_directory(path));
        REQUIRE(SetEnvironmentVariableW(L"LAUNCHER_TEST_RECOVERY_DIRECTORY", path.c_str()));
    }
    ~TestRecoveryDirectory() {
        SetEnvironmentVariableW(L"LAUNCHER_TEST_RECOVERY_DIRECTORY", previous.empty() ? nullptr : previous.c_str());
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored); // Created exclusively under this fixture.
    }
};

struct UpdateStartupSession final {
    jmd::OwnedHandle channel;
    TestProcess process;

    explicit UpdateStartupSession(const RestartFixture& fixture)
        : UpdateStartupSession(test_directory() / L"Launcher.exe", fixture.configuration) {}

    UpdateStartupSession(const std::filesystem::path& executable, const std::filesystem::path& configuration) {
        jmd::Pipewright pipe(L"LauncherUpdateTest");
        pipe.Bob.overlapped(false);
        auto [child, parent] = pipe();
        channel = std::move(parent);
        auto command = probe_argument(executable.wstring()) + L" +supervised";
        if (!configuration.empty()) { command += L" --test-ui --config " + probe_argument(configuration.wstring()); }
        REQUIRE(send(channel.get(), u8"monitor"));
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        REQUIRE(bytes > 0);
        std::vector<std::byte> storage(bytes);
        struct Attributes final {
            LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
            ~Attributes() { if (value) { DeleteProcThreadAttributeList(value); } }
        } attributes;
        const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        REQUIRE(InitializeProcThreadAttributeList(list, 1, 0, &bytes));
        attributes.value = list;
        HANDLE inherited[]{child.get()};
        REQUIRE(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), nullptr, nullptr));
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = child.get();
        startup.lpAttributeList = list;
        REQUIRE(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process.information));
    }
};

struct ParentReceipt {
    DWORD parent = 0;
    DWORD child = 0;
    bool success = false;
    DWORD error = 0;
    std::wstring message;
};

ParentReceipt read_receipt(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    const auto number = [&input] {
        std::uint32_t value = 0;
        input.read(reinterpret_cast<char*>(&value), sizeof(value));
        REQUIRE(input);
        return value;
    };
    REQUIRE(number() == 0x52535450);
    ParentReceipt result;
    result.parent = number();
    result.child = number();
    result.success = number() != 0;
    result.error = number();
    const auto length = number();
    REQUIRE(length <= 16384);
    result.message.resize(length);
    input.read(reinterpret_cast<char*>(result.message.data()), static_cast<std::streamsize>(length * sizeof(wchar_t)));
    REQUIRE(input);
    return result;
}

struct RestartSession final {
    TestHandle release;
    TestHandle reported;
    TestHandle abort;
    TestHandle child;
    TestProcess parent;
    std::filesystem::path executable = test_directory() / L"Launcher.exe";
    std::vector<HANDLE> successors;

    explicit RestartSession(const RestartFixture& fixture) {
        const auto release_name = fixture.event_prefix + L"-release";
        const auto reported_name = fixture.event_prefix + L"-reported";
        const auto abort_name = fixture.event_prefix + L"-abort";
        release.value = CreateEventW(nullptr, TRUE, FALSE, release_name.c_str());
        reported.value = CreateEventW(nullptr, TRUE, FALSE, reported_name.c_str());
        abort.value = CreateEventW(nullptr, TRUE, FALSE, abort_name.c_str());
        REQUIRE(release.value != nullptr);
        REQUIRE(reported.value != nullptr);
        REQUIRE(abort.value != nullptr);
        const auto probe = test_directory() / L"LauncherRestartProbe.exe";
        auto command = probe_argument(probe.wstring()) + L" " + probe_argument(executable.wstring()) + L" " +
            probe_argument(fixture.configuration.wstring()) + L" " + probe_argument(fixture.receipt.wstring()) + L" " +
            probe_argument(release_name) + L" " + probe_argument(reported_name) + L" " + probe_argument(abort_name);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        REQUIRE(CreateProcessW(probe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
            &startup, &parent.information));
    }

    void find_successors() {
        if (!child.value) { return; }
        std::vector<HANDLE> parents{child.value};
        parents.insert(parents.end(), successors.begin(), successors.end());
        for (std::size_t index = 0; index < parents.size(); ++index) {
            const DWORD parent_id = GetProcessId(parents[index]);
            FILETIME parent_created{}, parent_exited{}, kernel{}, user{};
            if (!GetProcessTimes(parents[index], &parent_created, &parent_exited, &kernel, &user)) { continue; }
            TestHandle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
            PROCESSENTRY32W entry{sizeof(entry)};
            if (snapshot.value == INVALID_HANDLE_VALUE || !Process32FirstW(snapshot.value, &entry)) { continue; }
            do {
                if (entry.th32ParentProcessID != parent_id) { continue; }
                bool known = false;
                for (const HANDLE process : parents) { known |= GetProcessId(process) == entry.th32ProcessID; }
                if (known) { continue; }
                HANDLE candidate = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
                    FALSE, entry.th32ProcessID);
                if (!candidate) { continue; }
                wchar_t path[32768]{};
                DWORD length = 32768;
                FILETIME created{}, exited{};
                const bool owned = QueryFullProcessImageNameW(candidate, 0, path, &length) &&
                    CompareStringOrdinal(path, static_cast<int>(length), executable.c_str(), -1, TRUE) == CSTR_EQUAL &&
                    GetProcessTimes(candidate, &created, &exited, &kernel, &user) &&
                    CompareFileTime(&created, &parent_created) >= 0 &&
                    (!(parent_exited.dwLowDateTime || parent_exited.dwHighDateTime) || CompareFileTime(&created, &parent_exited) <= 0);
                if (owned) { successors.push_back(candidate); parents.push_back(candidate); }
                else { CloseHandle(candidate); }
            } while (Process32NextW(snapshot.value, &entry));
        }
    }

    ~RestartSession() {
        // Find a child even if an assertion interrupted reading the receipt.
        // Parent ID, executable path and creation time protect unrelated copies.
        if (!child.value && parent.information.hProcess) {
            TestHandle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (snapshot.value != INVALID_HANDLE_VALUE && Process32FirstW(snapshot.value, &entry)) {
                do {
                    if (entry.th32ParentProcessID != parent.information.dwProcessId) { continue; }
                    HANDLE candidate = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
                        FALSE, entry.th32ProcessID);
                    if (!candidate) { continue; }
                    wchar_t path[32768]{};
                    DWORD length = 32768;
                    FILETIME parent_created{}, child_created{}, exited{}, kernel{}, user{};
                    const bool owned = QueryFullProcessImageNameW(candidate, 0, path, &length) &&
                        CompareStringOrdinal(path, static_cast<int>(length), executable.c_str(), -1, TRUE) == CSTR_EQUAL &&
                        GetProcessTimes(parent.information.hProcess, &parent_created, &exited, &kernel, &user) &&
                        GetProcessTimes(candidate, &child_created, &exited, &kernel, &user) &&
                        CompareFileTime(&child_created, &parent_created) >= 0;
                    if (owned) { child.value = candidate; break; }
                    CloseHandle(candidate);
                } while (Process32NextW(snapshot.value, &entry));
            }
        }
        if (release.value) { SetEvent(release.value); }
        if (parent.information.hProcess) { WaitForSingleObject(parent.information.hProcess, 2000); }
        const auto close = [](HANDLE process_handle) {
            const DWORD process = GetProcessId(process_handle);
            if (const HWND window = process_window(process, L"Launcher.DrawingPrototype.Window")) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            if (WaitForSingleObject(process_handle, 2000) == WAIT_TIMEOUT) {
                TerminateProcess(process_handle, 99);
                WaitForSingleObject(process_handle, 2000);
            }
        };
        if (child.value) {
            find_successors();
            close(child.value);
            find_successors();
            for (std::size_t index = 0; index < successors.size(); ++index) {
                close(successors[index]);
                find_successors();
            }
        }
        for (const HANDLE successor : successors) { CloseHandle(successor); }
    }
};

} // namespace

TEST_CASE("Restart preserves quoted Unicode configuration and UI mode", "[restart]") {
    const std::filesystem::path executable = L"C:\\Program Files\\Długosz\\Launcher\\Launcher-WIP.exe";
    const std::filesystem::path configuration = LR"(C:\資料\folder "quoted"\ending\)";
    for (const bool test_ui : {false, true}) {
        auto normal_arguments = L"--config " + win32::quote_command_argument(configuration.wstring());
        if (test_ui) { normal_arguments += L" --test-ui"; }
        const auto command = launcher::restart_command_line(executable, normal_arguments, 42);
        int count = 0;
        wchar_t** arguments = CommandLineToArgvW(command.c_str(), &count);
        REQUIRE(arguments != nullptr);
        struct ArgumentOwner { wchar_t** value; ~ArgumentOwner() { LocalFree(value); } } owner{arguments};
        REQUIRE(count == (test_ui ? 5 : 4));
        REQUIRE(std::wstring(arguments[0]) == executable.wstring());
        REQUIRE(std::wstring(arguments[1]) == L"+supervised(0x2a)");
        REQUIRE(std::wstring(arguments[2]) == L"--config");
        REQUIRE(std::wstring(arguments[3]) == configuration.wstring());
        if (test_ui) { REQUIRE(std::wstring(arguments[4]) == L"--test-ui"); }
    }
}

TEST_CASE("Restart rejects invalid handoffs and missing executables", "[restart]") {
    REQUIRE_FALSE(launcher::StartupHandoff{}.complete_restart().success);
    REQUIRE_FALSE(launcher::StartupHandoff{}.complete_update().success);
    REQUIRE_THROWS_AS(launcher::StartupHandoff(1, nullptr), std::runtime_error);
    REQUIRE_FALSE(launcher::PendingRestart{}.start(L"Launcher.exe", L"--config C:\\test.toml").success);
    const std::wstring invalid(L"--option first\0hidden", 21);
    REQUIRE(launcher::PendingRestart{}.start(L"C:\\Launcher.exe", invalid).error_code == ERROR_INVALID_PARAMETER);
    const auto absent = std::filesystem::temp_directory_path() /
        (L"Launcher-no-executable-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(GetTickCount64()) + L".exe");
    REQUIRE_FALSE(std::filesystem::exists(absent));
    const auto result = launcher::PendingRestart{}.start(absent, L"--config " + win32::quote_command_argument((absent.parent_path() / L"test.toml").wstring()));
    REQUIRE_FALSE(result.success);
    REQUIRE(result.error_code != 0);
    const auto implicit = launcher::PendingRestart{}.start(absent, {});
    REQUIRE_FALSE(implicit.success);
    REQUIRE(implicit.error_code != ERROR_INVALID_PARAMETER);
}

TEST_CASE("Startup diagnostics keep metadata out of multiline display text", "[restart]") {
    using Message = launcher::StartupDiagnostic;
    Message::Buffer buffer;
    Message::TextBuffer storage;
    const Message settings{true, L"Invalid TOML. 🛠\nSettings file: sample", L"D:\\資料\\Launcher.toml", 7, 12};
    const auto text = settings.encode(buffer);
    REQUIRE(text == u8"settings\nsource: D:\\資料\\Launcher.toml\nposition: 7:12\ndetails: Invalid TOML. 🛠\nSettings file: sample");
    const auto parsed = Message::decode(text, storage);
    REQUIRE(parsed);
    CHECK(parsed->settings);
    CHECK(parsed->source == settings.source);
    CHECK(parsed->line == 7);
    CHECK(parsed->column == 12);
    CHECK(parsed->detail == settings.detail);

    const auto extended = Message::decode(
        u8"settings\nposition: 3:8\nextra: metadata\nsource: D:\\dir\\test.toml\ndetails: bad\nsource: C:\\other", storage);
    REQUIRE(extended);
    CHECK(extended->line == 3);
    CHECK(extended->source == L"D:\\dir\\test.toml");
    CHECK(extended->detail == L"bad\nsource: C:\\other");

    for (auto bad : {u8"startup\ndetails: ", u8"startup\nsource: x\ndetails: x",
            u8"settings\nsource: \nsource: D:\\test.toml\ndetails: bad",
            u8"settings\nposition: 1:1\nposition: 1:2\ndetails: bad",
            u8"settings\nreport: x\ndetails: bad", u8"settings\nsource: x", u8"startup\nmalformed\ndetails: bad",
            u8"", u8"startup\nlegacy", u8"unknown\n\n\n\nError", u8"startup\n\n\n\n",
            u8"\ufeffstartup\ndetails: Error", u8"startup\nD:\\file.toml\n\n\nError", u8"startup\n\n7:12\n\nError"}) {
        CHECK_FALSE(Message::decode(bad, storage));
    }
    for (const auto& bad : {std::u8string{0}, std::u8string{0xed, 0xa0, 0x80}, std::u8string{0xc0, 0x80},
                           std::u8string{0xf0, 0x9f, 0x98}, std::u8string{0xff}}) {
        CHECK_FALSE(Message::decode(u8"startup\ndetails: bad" + bad, storage));
        CHECK_FALSE(Message::decode(u8"settings\nextra: " + bad + u8"\ndetails: bad", storage));
    }
    for (auto invalid : {wchar_t(0), wchar_t(0xd800), wchar_t(0xdc00)}) {
        const std::wstring malformed = std::wstring(L"bad") + invalid;
        auto safe = Message::decode(Message{true, malformed}.encode(buffer), storage);
        REQUIRE(safe);
        CHECK(safe->settings);
        CHECK(safe->detail == Message::fallback);
        const auto path = L"D:\\" + malformed;
        CHECK(Message{true, L"Error", path, 1, 2}.encode(buffer) == u8"settings\ndetails: Error");
    }
    for (auto bad : {u8"", u8"01:2", u8"1:0", u8"1:-7", u8"7:2147483648", u8"7:2:3"}) {
        const auto record = std::u8string(u8"settings\nsource: D:\\file.toml\nposition: ") + bad + u8"\ndetails: Error";
        auto file = Message::decode(record, storage);
        REQUIRE(file);
        CHECK(file->source == L"D:\\file.toml");
        CHECK(file->line == 0);
        CHECK(file->column == 0);
    }
}

TEST_CASE("Startup diagnostics fit a single UTF-8 message without splitting paths or characters", "[restart]") {
    using Message = launcher::StartupDiagnostic;
    using namespace std::literals;
    Message::Buffer buffer;
    Message::TextBuffer storage;
    std::wstring path = L"D:\\";
    path.resize(32760, L'p');
    const auto summary = Message{true, L"Invalid TOML.", path, 1, 1}.encode(buffer);
    CHECK(summary == u8"settings\ndetails: Invalid TOML.");
    path.resize(buffer.size() - 512 - u8"settings\nsource: \ndetails: "sv.size());
    const std::wstring long_detail(4096, L'x');
    const auto large = Message{true, long_detail, path, 1, 1}.encode(buffer);
    REQUIRE(large.size() == buffer.size());
    const auto parsed = Message::decode(large, storage);
    REQUIRE(parsed);
    CHECK(parsed->source == path);
    CHECK(parsed->line == 0);
    CHECK(parsed->detail.size() == 512 - 3 + 1); // UTF-8 ellipsis takes three bytes.
    CHECK(parsed->detail.ends_with(L"\u2026"));

    // The path fits by Windows unit count, but not after UTF-8 conversion.
    path.back() = L'界';
    CHECK(Message{true, L"Error", path, 1, 1}.encode(buffer) == u8"settings\ndetails: Error");
    constexpr auto header = u8"startup\ndetails: "sv;
    const auto budget = buffer.size() - header.size();
    for (auto spare = 0uz; spare < 4; ++spare) {
        auto detail = std::wstring(budget - 4 - spare, L'x') + L"🔷";
        detail.append(spare, L'y');
        const auto exact = Message{false, detail}.encode(buffer);
        CHECK(exact.size() == buffer.size());
        const auto complete = Message::decode(exact, storage);
        REQUIRE(complete);
        CHECK(complete->detail == detail);
        detail += L'!';
        const auto truncated = Message{false, detail}.encode(buffer);
        const auto decoded = Message::decode(truncated, storage);
        REQUIRE(decoded);
        CHECK(truncated.size() <= buffer.size());
        CHECK(truncated.ends_with(u8"\u2026"));
        std::wstring expected(budget - 4 - spare, L'x');
        if (spare == 3)  expected += L"🔷";
        CHECK(decoded->detail == expected + L"\u2026");
    }
    CHECK_FALSE(Message::decode(std::u8string(header) + std::u8string(budget + 1, u8'x'), storage));
}

TEST_CASE("A disconnected monitor cannot turn successful startup into a failure", "[restart]") {
    HandoffChannels channels(u8"monitor");
    launcher::StartupHandoff handoff(0, channels.child.release());
    channels.controller.reset();
    CHECK(handoff.complete_update().success);
    CHECK_FALSE(handoff.complete_update().success);
    CHECK_FALSE(handoff.report_failure({false, L"second"}, "second"));
}

TEST_CASE("A broken startup pipe does not trigger a second attempt", "[restart]") {
    HandoffChannels channels(u8"monitor");
    launcher::StartupHandoff handoff(0, channels.child.release());
    channels.controller.reset();
    CHECK_FALSE(handoff.report_failure({false, L"error"}, "error"));
    CHECK_FALSE(handoff.report_failure({false, L"second"}, "second"));
    CHECK_FALSE(handoff.complete_update().success);
}

TEST_CASE("Startup rejects missing and invalid requests without taking ownership", "[restart]") {
    using namespace std::literals;
    for (auto request : {u8""sv, u8"ready"sv, u8"monitor\n"sv, u8"monitor\0"sv, u8"\ufeffmonitor"sv,
                         u8"m\0o\0n\0i\0t\0o\0r\0"sv, u8"restart-with-an-oversized-command-that-must-not-fit"sv}) {
        HandoffChannels channels(request);
        REQUIRE_THROWS_AS(launcher::StartupHandoff(0, channels.child.get()), std::runtime_error);
        DWORD flags = 0;
        CHECK(GetHandleInformation(channels.child.get(), &flags));
    }
}

TEST_CASE("Startup rejects aliases before taking ownership and reports at most once", "[restart]") {
    HandoffChannels channels(u8"monitor");
    const auto alias = reinterpret_cast<std::uintptr_t>(channels.child.get());
    REQUIRE_THROWS_AS(launcher::StartupHandoff(alias, channels.child.get()), std::runtime_error);
    launcher::StartupHandoff update(0, channels.child.release());
    auto moved = std::move(update);
    REQUIRE_FALSE(update.updating());
    REQUIRE(moved.updating());
    CHECK(moved.report_failure({false, L"first"}, "first"));
    CHECK_FALSE(moved.report_failure({false, L"second"}, "second"));
    CHECK_FALSE(moved.complete_update().success);
    CHECK(receive(channels.controller.get()).ends_with(u8"first"));
    DWORD queued = 0;
    REQUIRE(PeekNamedPipe(channels.controller.get(), nullptr, 0, nullptr, &queued, nullptr));
    CHECK(queued == 0);
}

TEST_CASE("Restart preserves implicit configuration lookup without adding a config argument", "[restart][file-lookup]") {
    const std::filesystem::path executable = L"C:\\Portable Launcher\\Launcher.exe";
    const std::vector<std::wstring> extra{L"--fixture-option", L"fixture value"};
    for (const bool test_ui : {false, true}) {
        std::wstring normal_arguments = test_ui ? L"--test-ui " : L"";
        normal_arguments += win32::quote_command_argument(extra[0]) + L" " + win32::quote_command_argument(extra[1]);
        const auto command = launcher::restart_command_line(executable, normal_arguments, 42);
        int count = 0;
        wchar_t** arguments = CommandLineToArgvW(command.c_str(), &count);
        REQUIRE(arguments != nullptr);
        struct ArgumentOwner { wchar_t** value; ~ArgumentOwner() { LocalFree(value); } } owner{arguments};
        const int offset = test_ui ? 3 : 2;
        REQUIRE(count == offset + 2);
        REQUIRE(std::wstring(arguments[0]) == executable.wstring());
        REQUIRE(std::wstring(arguments[1]) == L"+supervised(0x2a)");
        if (test_ui) { REQUIRE(std::wstring(arguments[2]) == L"--test-ui"); }
        REQUIRE(std::wstring(arguments[offset]) == extra[0]);
        REQUIRE(std::wstring(arguments[offset + 1]) == extra[1]);
        for (int index = 0; index < count; ++index) { REQUIRE(std::wstring(arguments[index]) != L"--config"); }
    }
}

TEST_CASE("Restart preserves synthesized argument text through Windows command-line parsing", "[restart]") {
    const std::filesystem::path executable = L"C:\\Program Files\\Launcher\\Launcher.exe";
    const std::filesystem::path configuration = L"C:\\fixture\\test.toml";
    const std::vector<std::wstring> extra{L"--fixture-option", LR"(C:\資料 & percent%\quoted "name"\)",
        L"--an-option is part of this one value", L"", L"a\\\"b\\"};
    auto normal_arguments = L"--config " + win32::quote_command_argument(configuration.wstring());
    for (const auto& argument : extra) { normal_arguments += L" " + win32::quote_command_argument(argument); }
    const auto command = launcher::restart_command_line(executable, normal_arguments, 42);
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(command.c_str(), &count);
    REQUIRE(arguments);
    struct ArgumentOwner { wchar_t** value; ~ArgumentOwner() { LocalFree(value); } } owner{arguments};
    REQUIRE(static_cast<std::size_t>(count) == 4 + extra.size());
    for (std::size_t index = 0; index < extra.size(); ++index) { CHECK(std::wstring(arguments[4 + index]) == extra[index]); }
    const std::wstring invalid(L"first\0hidden", 12);
    REQUIRE_THROWS_AS(launcher::restart_command_line(executable, invalid, {}), std::invalid_argument);
    const auto rejected = launcher::PendingRestart{}.start(executable, invalid);
    CHECK_FALSE(rejected.success);
    CHECK(rejected.error_code == ERROR_INVALID_PARAMETER);
}

TEST_CASE("Restart wait pins the parent process until exit and closes its handle", "[restart]") {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    REQUIRE(length > 0);
    REQUIRE(length < executable.size());
    executable.resize(length);
    const auto probe = std::filesystem::path(executable).parent_path() / L"LauncherLaunchGuiProbe.exe";
    struct Receipt final {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
            (L"Launcher-restart-receipt-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(GetTickCount64()) + L".bin");
        ~Receipt() { std::error_code error; std::filesystem::remove(path, error); }
    } receipt;
    struct Child final {
        PROCESS_INFORMATION process{};
        ~Child() {
            if (process.hThread) { ResumeThread(process.hThread); }
            if (process.hProcess) {
                WaitForSingleObject(process.hProcess, 5000);
                CloseHandle(process.hProcess);
            }
            if (process.hThread) { CloseHandle(process.hThread); }
        }
    } child;
    auto command = L"\"" + probe.wstring() + L"\" \"" + receipt.path.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    REQUIRE(CreateProcessW(probe.c_str(), command.data(), nullptr, nullptr, FALSE,
        CREATE_SUSPENDED, nullptr, nullptr, &startup, &child.process));
    HandoffChannels channels(u8"monitor");
    const auto process = reinterpret_cast<std::uintptr_t>(duplicate(child.process.hProcess));
    const auto pipe = reinterpret_cast<std::uintptr_t>(channels.child.get());
    launcher::StartupHandoff handoff(process, channels.child.release());
    REQUIRE(handoff.updating());
    REQUIRE_FALSE(handoff.restarting());
    REQUIRE(handoff.complete_update().success);
    REQUIRE(receive(channels.controller.get()) == u8"ready");
    REQUIRE(handoff.delay_reveal());
    auto completed = std::async(std::launch::async, [&] { handoff.wait_before_reveal(); });
    const auto before_exit = completed.wait_for(std::chrono::milliseconds(40));
    const DWORD resumed = ResumeThread(child.process.hThread);
    if (resumed == static_cast<DWORD>(-1))  TerminateProcess(child.process.hProcess, 99);
    completed.get();
    REQUIRE(before_exit == std::future_status::timeout);
    REQUIRE(resumed != static_cast<DWORD>(-1));
    REQUIRE(closed(process));
    REQUIRE(closed(pipe));
    REQUIRE(std::filesystem::exists(receipt.path));
}

TEST_CASE("Only proceed can commit a restart independent of any process wait", "[restart]") {
    for (std::u8string_view decision : {u8"cancel", u8"", u8"unknown", u8"proceed\n", u8"proceed"}) {
        CAPTURE(decision);
        HandoffChannels channels(u8"restart");
        launcher::StartupHandoff handoff(0, channels.child.release());
        REQUIRE(handoff.restarting());
        REQUIRE(handoff.delay_reveal());
        auto result = std::async(std::launch::async, [&] { return handoff.complete_restart(); });
        const auto reply = receive(channels.controller.get());
        const bool sent = decision.empty() || send(channels.controller.get(), decision);
        channels.controller.reset();
        const auto completed = result.get();
        REQUIRE(reply == u8"ready");
        REQUIRE(sent);
        CHECK(completed.success == (decision == u8"proceed"));
        if (!completed.success)  CHECK(completed.error_code == ERROR_CANCELLED);
        CHECK_FALSE(handoff.report_failure({false, L"late error"}, "late error"));
    }
}

TEST_CASE("A stopped restart cannot spawn or commit a replacement", "[restart]") {
    launcher::PendingRestart replacement;
    std::stop_source stop;
    stop.request_stop();
    const auto result = replacement.start(test_directory() / L"Launcher.exe", {}, stop.get_token());
    CHECK(result.error_code == ERROR_CANCELLED);
    CHECK_FALSE(replacement.commit().success);
}

TEST_CASE("Supervised startup rejects malformed arguments without waiting for a dialog", "[restart][restart-process]") {
    const auto executable = test_directory() / L"Launcher.exe";
    // The mode must work even if none of the inherited handles can be parsed.
    for (const auto arguments : {L"--restart-wait invalid", L"--restart-ready", L"--restart-cancel 1",
                                 L"--unknown --restart-error 1", L"--page --restart-ready 1"}) {
        CAPTURE(arguments);
        auto command = probe_argument(executable.native()) + L" +supervised --test-ui " + arguments;
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        TestProcess child;
        REQUIRE(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
            0, nullptr, nullptr, &startup, &child.information));
        REQUIRE(WaitForSingleObject(child.information.hProcess, 3000) == WAIT_OBJECT_0);
        DWORD exit = 0;
        REQUIRE(GetExitCodeProcess(child.information.hProcess, &exit));
        CHECK(exit == 1);
    }
}

TEST_CASE("Restart supplies one duplex message pipe for all standard streams", "[restart][restart-process]") {
    const auto result = launcher::PendingRestart{}.start(test_directory() / L"LauncherRestartProbe.exe", L"--check-stdio");
    CHECK_FALSE(result.success);
    CHECK(result.error_code == ERROR_APP_INIT_FAILURE);
    CHECK(result.message.starts_with(L"All three streams share one message pipe."));
}

TEST_CASE("Restart reads one whole message and rejects partial records", "[restart][restart-process]") {
    const auto probe = test_directory() / L"LauncherRestartProbe.exe";
    const auto full = launcher::PendingRestart{}.start(probe, L"--full");
    CHECK(full.message.starts_with(std::wstring(4096 - std::u8string_view(u8"startup\ndetails: ").size(), L'x')));
    for (auto request : {L"--oversize", L"--truncated", L"--surrogate"}) {
        CAPTURE(request);
        const auto result = launcher::PendingRestart{}.start(probe, request);
        CHECK_FALSE(result.success);
        CHECK(result.message.starts_with(L"The replacement process exited"));
    }
}

TEST_CASE("A supervised parser failure reaches the parent through standard error", "[restart][restart-process]") {
    const auto executable = test_directory() / L"Launcher.exe";
    for (const auto& [options, expected] : {
            std::pair{L"--unknown", L"Argument 2 is not valid for ordinary dock startup."},
            std::pair{L"+stop work.toml", L"Argument 3 is not valid for +stop."},
            std::pair{L"+stop +smoke-test", L"Unexpected mode at argument 3."},
            std::pair{L"+show-all --page 0", L"Argument 3 is not valid for +show-all."},
            std::pair{L"+preview", L"+preview requires --output"},
            std::pair{L"+adobe-list --output", L"--output requires an output filename."},
            std::pair{L"+adobe-list --output +stop", L"--output requires an output filename."},
            std::pair{L"--config --unknown", L"--config requires a configuration filename."},
            std::pair{L"+preview --output \"\"", L"--output requires an output filename."},
            std::pair{L"+preview --page -Embedding", L"--page requires a page number."}}) {
        CAPTURE(options);
        const auto result = launcher::PendingRestart{}.start(executable, options);
        CHECK_FALSE(result.success);
        CHECK(result.error_code == ERROR_APP_INIT_FAILURE);
        CHECK(result.message.starts_with(expected));
    }
}

TEST_CASE("A replacement syntax error preserves its parent process and configuration", "[restart][restart-process]") {
    RestartFixture fixture;
    const std::string source = "# Preserve the broken fixture for correction\n[[tabs]\n";
    fixture.write(source);
    RestartSession session(fixture);
    REQUIRE(WaitForSingleObject(session.reported.value, 20000) == WAIT_OBJECT_0);
    const auto receipt = read_receipt(fixture.receipt);
    REQUIRE(receipt.parent == session.parent.information.dwProcessId);
    REQUIRE_FALSE(receipt.success);
    REQUIRE(receipt.error != 0);
    REQUIRE(receipt.message.find(L"TOML") != std::wstring::npos);
    REQUIRE(receipt.child == 0);
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 0) == WAIT_TIMEOUT);
    REQUIRE(responsive(process_window(receipt.parent, L"LauncherRestartParentProbe")));
    REQUIRE(fixture.read() == source);
    REQUIRE(SetEvent(session.release.value));
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
    DWORD exit = 99;
    REQUIRE(GetExitCodeProcess(session.parent.information.hProcess, &exit));
    REQUIRE(exit == 0);
}

TEST_CASE("Restart sends the failing configuration file and coordinates back to the running dock", "[restart][restart-process]") {
    RestartFixture fixture;
    fixture.write("# Broken settings\nbroken = [");
    launcher::SettingsErrorLocation location;
    const auto arguments = L"--config " + win32::quote_command_argument(fixture.configuration.native()) + L" --test-ui";
    const auto result = launcher::PendingRestart{}.start(test_directory() / L"Launcher.exe", arguments, {}, &location);
    CHECK_FALSE(result.success);
    CHECK(result.message.starts_with(L"Invalid TOML:"));
    CHECK(location.file == fixture.configuration);
    CHECK(location.line == 2);
    CHECK(location.column == 11);
}

TEST_CASE("Monitored update startup reports a usable window or a typed settings error", "[update-startup][restart-process]") {
    RestartFixture fixture;
    const auto failure_diagnostic = [&] {
        UpdateStartupSession session(fixture);
        REQUIRE(WaitForSingleObject(session.process.information.hProcess, 15000) == WAIT_OBJECT_0);
        DWORD exit = 0;
        REQUIRE(GetExitCodeProcess(session.process.information.hProcess, &exit));
        REQUIRE(exit != 0);
        const auto bytes = receive(session.channel.get());
        REQUIRE_FALSE(bytes.empty());
        return jmd::cvt_UTF16{}(bytes);
    };
    SECTION("the main message pump signals readiness") {
        fixture.write(R"(schema_version = 1
[logging]
file = 'restart.log'
[dock]
edge = 'top'
auto_hide = true
[grid]
columns = 2
rows = 1
[[tabs]]
name = 'Update fixture'
color = 'red'
items = [{ label = 'Folder', icon = { stock = 'folder' } }]
)");
        UpdateStartupSession session(fixture);
        REQUIRE(receive(session.channel.get(), 15000) == u8"ready");
        const HWND window = process_window(session.process.information.dwProcessId, L"Launcher.DrawingPrototype.Window");
        REQUIRE(responsive(window));
        auto control = connect_to(window);
        const auto profile = control.profile();
        CHECK(profile.path == fixture.configuration.native());
        CHECK_FALSE(profile.recovered);
        CHECK(control.restart_arguments() ==
            L"--config " + win32::quote_command_argument(fixture.configuration.native()) + L" --test-ui");
        control.shutdown();
        REQUIRE(WaitForSingleObject(session.process.information.hProcess, 5000) == WAIT_OBJECT_0);
        DWORD exit = 99;
        REQUIRE(GetExitCodeProcess(session.process.information.hProcess, &exit));
        REQUIRE(exit == 0);
    }
    SECTION("invalid TOML exits before readiness and provides the settings diagnostic") {
        const std::string source = "# Preserve the broken fixture for correction\nbroken = [";
        fixture.write(source);
        const auto diagnostic = failure_diagnostic();
        CAPTURE(diagnostic);
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + fixture.configuration.wstring() +
            L"\nposition: 2:11\ndetails: Invalid TOML:"));
        REQUIRE(fixture.read() == source);
    }
    SECTION("an encoding error after a newline identifies the first byte on the new line") {
        fixture.write("colors = 'palette-fixture'\n[[tabs]]\nname='Workspace'\n");
        const auto palette = fixture.directory / L"colors-palette-fixture.toml";
        std::ofstream(palette, std::ios::binary) << "# heading\r\n\xff" "NEVER_ECHO\n";
        const auto diagnostic = failure_diagnostic();
        CAPTURE(diagnostic);
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + palette.wstring() +
            L"\nposition: 2:1\ndetails: Invalid UTF-8 at line 2, column 1 (byte offset 11)"));
        CHECK_FALSE(diagnostic.contains(L"NEVER_ECHO"));
    }
    SECTION("a broken palette identifies the secondary file") {
        fixture.write(R"(schema_version = 1
colors = 'palette-fixture'
[[tabs]]
name = 'Update fixture'
)");
        const auto palette = fixture.directory / L"colors-palette-fixture.toml";
        std::ofstream output(palette, std::ios::binary);
        output << "broken = [";
        output.close();
        REQUIRE(output);
        const auto diagnostic = failure_diagnostic();
        CAPTURE(diagnostic);
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + palette.wstring() +
            L"\nposition: 1:11\ndetails: Invalid TOML:"));
    }
    SECTION("an invalid palette value identifies its own file and location") {
        fixture.write("colors = 'palette-fixture'\n[[tabs]]\nname='Workspace'\n");
        const auto palette = fixture.directory / L"colors-palette-fixture.toml";
        std::ofstream output(palette, std::ios::binary);
        output << "[colors.salmon]\npartial=true\noutline='NEVER_ECHO'\n";
        output.close();
        const auto diagnostic = failure_diagnostic();
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + palette.wstring() +
            L"\nposition: 3:9\ndetails: colors.outline:"));
        CHECK_FALSE(diagnostic.contains(L"NEVER_ECHO"));
    }
    SECTION("a semantic error identifies the value without echoing it") {
        fixture.write("schema_version = 'NEVER_ECHO'\n");
        const auto diagnostic = failure_diagnostic();
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + fixture.configuration.wstring() +
            L"\nposition: 1:18\ndetails: configuration: 'schema_version' must be 1"));
        CHECK_FALSE(diagnostic.contains(L"NEVER_ECHO"));
    }
    SECTION("a malformed byte does not prevent delivery of a typed settings error") {
        fixture.write("# header\nname = 'NEVER_ECHO\xFF'\n");
        const auto diagnostic = failure_diagnostic();
        REQUIRE(diagnostic.starts_with(L"settings\nsource: " + fixture.configuration.wstring() +
            L"\nposition: 2:"));
        CHECK_FALSE(diagnostic.contains(L"NEVER_ECHO"));
    }
    SECTION("an error without source coordinates still provides the settings file") {
        fixture.write("schema_version = 1\n");
        const auto diagnostic = failure_diagnostic();
        REQUIRE(diagnostic == L"settings\nsource: " + fixture.configuration.wstring() +
            L"\ndetails: configuration: 'tabs' must contain at least one tab");
    }
}

TEST_CASE("A fresh monitored launch recovers the last dock and Edit selects the broken original",
        "[recovery][restart-process]") {
    RestartFixture fixture;
    const TestRecoveryDirectory isolated(fixture.directory);

    const auto probe = test_directory() / L"LauncherRestartProbe.exe";
    TestHandle edited{CreateEventW(nullptr, TRUE, FALSE, fixture.event_prefix.c_str())};
    REQUIRE(edited.value);
    const auto source = std::format(LR"([configuration_editor.edit_at]
target = '{}'
arguments = ['--check-edit', '{}', '{}', '{{file}}', '{{line}}', '{{column}}']
[dock]
auto_hide = false
[[tabs]]
name = 'Working'
items = []
)", probe.native(), fixture.event_prefix, fixture.configuration.native());
    fixture.write(jmd::operator+(jmd::cvt_UTF8{}(source)));
    const auto original = fixture.read();
    const auto launch = [](const UpdateStartupSession& session) {
        REQUIRE(receive(session.channel.get(), 15000) == u8"ready");
        const HWND dock = process_window(session.process.information.dwProcessId, L"Launcher.DrawingPrototype.Window");
        REQUIRE(dock);
        return dock;
    };
    const auto close = [](const UpdateStartupSession& session, HWND dock) {
        REQUIRE(PostMessageW(dock, WM_CLOSE, 0, 0));
        REQUIRE(WaitForSingleObject(session.process.information.hProcess, 5000) == WAIT_OBJECT_0);
    };
    {
        UpdateStartupSession session(fixture);
        const auto dock = launch(session);
        REQUIRE(responsive(dock));
        close(session, dock);
    }
    const auto saved = std::filesystem::directory_iterator(isolated.path / L"Recovery")->path();
    const auto snapshot = [&] {
        std::ifstream input(saved, std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    };
    REQUIRE(snapshot() == original);
    const std::string broken = "# error at 2:11\nbroken = [";
    fixture.write(broken);
    {
        UpdateStartupSession session(fixture);
        const auto dock = launch(session);
        HWND dialog = nullptr;
        const auto deadline = GetTickCount64() + 5000;
        do {
            dialog = process_window(session.process.information.dwProcessId, L"#32770");
            if (dialog && IsWindowVisible(dialog))  break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        } while (GetTickCount64() < deadline);
        REQUIRE(dialog);
        REQUIRE(PostMessageW(dialog, TDM_CLICK_BUTTON, 100, 0));
        REQUIRE(WaitForSingleObject(edited.value, 5000) == WAIT_OBJECT_0);
        REQUIRE(responsive(dock));
        auto connection = connect_to(dock);
        const auto profile = connection.profile();
        CHECK(profile.path == fixture.configuration.native());
        CHECK(profile.recovered);
        CHECK(connection.restart_arguments() ==
            L"--config " + win32::quote_command_argument(fixture.configuration.wstring()) + L" --test-ui");
        CHECK(fixture.read() == broken);
        CHECK(snapshot() == original);
        close(session, dock);
    }
    const std::string corrected = "[[tabs]]\nname = 'Corrected'\nitems = []\n";
    fixture.write(corrected);
    UpdateStartupSession session(fixture);
    const auto dock = launch(session);
    REQUIRE(responsive(dock));
    close(session, dock);
    CHECK(snapshot() == corrected);
}

TEST_CASE("A ready replacement stays hidden until its parent exits then serves native messages", "[restart][restart-process]") {
    RestartFixture fixture;
    const std::string source = R"(schema_version = 1
[logging]
file = 'restart.log'
[dock]
edge = 'top'
auto_hide = false
suppress_fullscreen = false
[grid]
columns = 2
rows = 1
icon_size_dip = 32
icon_spacing_dip = 4.0
[[tabs]]
name = 'Restart fixture'
color = 'red'
items = [{ label = 'Folder', icon = { stock = 'folder' } }]
)";
    fixture.write(source);
    RestartSession session(fixture);
    REQUIRE(WaitForSingleObject(session.reported.value, 20000) == WAIT_OBJECT_0);
    const auto receipt = read_receipt(fixture.receipt);
    CAPTURE(receipt.message);
    REQUIRE(receipt.success);
    REQUIRE(receipt.error == 0);
    REQUIRE(receipt.parent == session.parent.information.dwProcessId);
    REQUIRE(receipt.child != 0);
    session.child.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
        FALSE, receipt.child);
    REQUIRE(session.child.value != nullptr);
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 0) == WAIT_TIMEOUT);
    REQUIRE(WaitForSingleObject(session.child.value, 0) == WAIT_TIMEOUT);
    const HWND hidden = process_window(receipt.child, L"Launcher.DrawingPrototype.Window");
    REQUIRE(hidden != nullptr);
    REQUIRE_FALSE(IsWindowVisible(hidden));
    REQUIRE_FALSE(std::filesystem::exists(fixture.directory / L"restart.log"));
    REQUIRE(responsive(process_window(receipt.parent, L"LauncherRestartParentProbe")));
    REQUIRE(SetEvent(session.release.value));
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
    bool visible = false;
    const auto started = GetTickCount64();
    while (GetTickCount64() - started < 5000) {
        const HWND window = process_window(receipt.child, L"Launcher.DrawingPrototype.Window");
        if (window && IsWindowVisible(window) && responsive(window)) { visible = true; break; }
        if (WaitForSingleObject(session.child.value, 20) == WAIT_OBJECT_0) { break; }
    }
    REQUIRE(visible);
    const auto expected_arguments = L"--config " + win32::quote_command_argument(fixture.configuration.wstring()) + L" --test-ui";
    CHECK(connect_to(process_window(receipt.child, L"Launcher.DrawingPrototype.Window")).restart_arguments() == expected_arguments);
    REQUIRE(fixture.read() == source);
    REQUIRE(PostMessageW(process_window(receipt.child, L"Launcher.DrawingPrototype.Window"), WM_CLOSE, 0, 0));
    REQUIRE(WaitForSingleObject(session.child.value, 5000) == WAIT_OBJECT_0);
    DWORD exit = 99;
    REQUIRE(GetExitCodeProcess(session.child.value, &exit));
    REQUIRE(exit == 0);
    std::ifstream log(fixture.directory / L"restart.log", std::ios::binary);
    REQUIRE(log);
    const std::string messages{std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>()};
    REQUIRE(messages.find("Starting Launcher ") != std::string::npos);
    REQUIRE(messages.find("Restart handoff complete:") != std::string::npos);
}

TEST_CASE("Only the active profile triggers a reload, which waits for modal UI and honors opt-out",
        "[auto-reload][restart-process]") {
    RestartFixture fixture;
    const std::string profile = R"([logging]
file = 'restart.log'
[dock]
auto_hide = false
suppress_fullscreen = false
[[tabs]]
name = 'Watched'
items = [{ label = 'Folder', icon = { stock = 'folder' } }]
)";
    fixture.write(profile);
    RestartSession session(fixture);
    REQUIRE(WaitForSingleObject(session.reported.value, 20000) == WAIT_OBJECT_0);
    const auto receipt = read_receipt(fixture.receipt);
    REQUIRE(receipt.success);
    session.child.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
        FALSE, receipt.child);
    REQUIRE(session.child.value);
    REQUIRE(SetEvent(session.release.value));
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
    const auto wait_for_window = [](DWORD pid, const wchar_t* name) -> HWND {
        const auto deadline = GetTickCount64() + 5000;
        do {
            const HWND window = process_window(pid, name);
            if (window && IsWindowVisible(window) && responsive(window)) { return window; }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        } while (GetTickCount64() < deadline);
        return nullptr;
    };
    constexpr auto dock = L"Launcher.DrawingPrototype.Window";
    const HWND original = wait_for_window(receipt.child, dock);
    REQUIRE(original);
    std::ofstream(launcher::runtime_settings_path(fixture.configuration)) << "# saved adjustments\n";
    const auto other = fixture.directory / L"colors-palette-fixture.toml";
    std::ofstream(other) << "# unrelated file\n";
    REQUIRE(WaitForSingleObject(session.child.value, 500) == WAIT_TIMEOUT);
    REQUIRE(std::filesystem::remove(fixture.configuration));
    REQUIRE(WaitForSingleObject(session.child.value, 350) == WAIT_TIMEOUT);
    REQUIRE_FALSE(std::filesystem::exists(fixture.configuration));
    REQUIRE(IsWindowEnabled(original));

    // An invalid save keeps the dock alive. Its real error dialog runs a
    // nested message loop, just like Adjustments. Save twice while it is open.
    fixture.write("broken = [\n");
    const HWND dialog = wait_for_window(receipt.child, L"#32770");
    REQUIRE(dialog);
    REQUIRE_FALSE(IsWindowEnabled(original));
    fixture.write(profile);
    REQUIRE(WaitForSingleObject(session.child.value, 350) == WAIT_TIMEOUT);
    std::ofstream(other) << "auto_reload = false\n" << profile;
    REQUIRE(MoveFileExW(other.c_str(), fixture.configuration.c_str(), MOVEFILE_REPLACE_EXISTING));
    REQUIRE(WaitForSingleObject(session.child.value, 500) == WAIT_TIMEOUT);
    REQUIRE(IsWindowVisible(dialog));
    session.find_successors();
    REQUIRE(session.successors.empty());
    REQUIRE(PostMessageW(dialog, TDM_CLICK_BUTTON, IDCLOSE, 0));
    const auto close_deadline = GetTickCount64() + 2000;
    while (IsWindow(dialog) && GetTickCount64() < close_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE_FALSE(IsWindow(dialog));
    REQUIRE(WaitForSingleObject(session.child.value, 10000) == WAIT_OBJECT_0);
    session.find_successors();
    REQUIRE(session.successors.size() == 1);
    const auto replacement = session.successors.front();
    const HWND current = wait_for_window(GetProcessId(replacement), dock);
    REQUIRE(current);
    CHECK(connect_to(current).restart_arguments() ==
        L"--config " + win32::quote_command_argument(fixture.configuration.wstring()) + L" --test-ui");

    // The last save disabled watching. A subsequent edit must wait for manual reload.
    fixture.write(profile);
    REQUIRE(WaitForSingleObject(replacement, 750) == WAIT_TIMEOUT);
    CHECK(responsive(current));
    REQUIRE(PostMessageW(current, WM_CLOSE, 0, 0));
    REQUIRE(WaitForSingleObject(replacement, 5000) == WAIT_OBJECT_0);
}

TEST_CASE("Display change notifications refresh the same dock once and preserve runtime settings", "[restart][restart-process]") {
    RestartFixture fixture;
    const std::string source = R"(schema_version = 1
[logging]
file = 'restart.log'
[dock]
edge = 'top'
auto_hide = false
suppress_fullscreen = false
[grid]
columns = 2
rows = 1
[[tabs]]
name = 'Display reload fixture'
items = [{ label = 'Folder', icon = { stock = 'folder' } }]
)";
    const std::string runtime_source = R"([adjustments]
text_scale = 1.1
icon_scale = 0.625
[grid]
icon_spacing_dip = 4.5
[dock]
position = 0.31
[appearance]
thickness = 2.0
)";
    fixture.write(source);
    const auto runtime = launcher::runtime_settings_path(fixture.configuration);
    {
        std::ofstream output(runtime, std::ios::binary);
        output.write(runtime_source.data(), static_cast<std::streamsize>(runtime_source.size()));
        output.close();
        REQUIRE(output);
    }
    RestartSession session(fixture);
    REQUIRE(WaitForSingleObject(session.reported.value, 20000) == WAIT_OBJECT_0);
    const auto receipt = read_receipt(fixture.receipt);
    CAPTURE(receipt.message);
    REQUIRE(receipt.success);
    session.child.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, receipt.child);
    REQUIRE(session.child.value != nullptr);
    REQUIRE(SetEvent(session.release.value));
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
    HWND original = nullptr;
    const auto reveal_started = GetTickCount64();
    do {
        original = process_window(receipt.child, L"Launcher.DrawingPrototype.Window");
        if (original && IsWindowVisible(original) && responsive(original)) { break; }
        WaitForSingleObject(session.child.value, 20);
    } while (GetTickCount64() - reveal_started < 5000);
    REQUIRE(original != nullptr);
    REQUIRE(IsWindowVisible(original));
    REQUIRE(responsive(original));
    const auto expected_arguments = L"--config " + win32::quote_command_argument(fixture.configuration.wstring()) + L" --test-ui";
    CHECK(connect_to(original).restart_arguments() == expected_arguments);
    DEVMODEW display{};
    display.dmSize = static_cast<WORD>(sizeof(display));
    REQUIRE(EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &display));
    for (unsigned index = 0; index < 3; ++index) {
        REQUIRE(PostMessageW(original, WM_DISPLAYCHANGE, display.dmBitsPerPel, MAKELPARAM(display.dmPelsWidth, display.dmPelsHeight)));
    }
    const auto log_path = fixture.directory / L"restart.log";
    constexpr std::string_view placement_marker = "Dock placement: display=";
    const auto refresh_started = GetTickCount64();
    bool refreshed = false;
    do {
        std::ifstream log(log_path, std::ios::binary);
        const std::string messages{std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>()};
        const auto initial_placement = messages.find(placement_marker);
        // refresh_display logs placement while the dock is hidden. It still
        // has to reload icons and show the original window before we're done.
        refreshed = initial_placement != std::string::npos &&
            messages.find(placement_marker, initial_placement + placement_marker.size()) != std::string::npos &&
            IsWindowVisible(original);
    } while (!refreshed && GetTickCount64() - refresh_started < 7500 &&
        WaitForSingleObject(session.child.value, 20) == WAIT_TIMEOUT);
    REQUIRE(refreshed);
    REQUIRE(WaitForSingleObject(session.child.value, 0) == WAIT_TIMEOUT);
    REQUIRE(process_window(receipt.child, L"Launcher.DrawingPrototype.Window") == original);
    REQUIRE(IsWindowVisible(original));
    REQUIRE(responsive(original));
    CHECK(connect_to(original).restart_arguments() == expected_arguments);
    session.find_successors();
    CHECK(session.successors.empty());
    REQUIRE(PostMessageW(original, WM_CLOSE, 0, 0));
    REQUIRE(WaitForSingleObject(session.child.value, 5000) == WAIT_OBJECT_0);
    DWORD exit = 99;
    REQUIRE(GetExitCodeProcess(session.child.value, &exit));
    CHECK(exit == 0);
    CHECK(fixture.read() == source);
    std::ifstream saved(runtime, std::ios::binary);
    REQUIRE(saved);
    CHECK(std::string(std::istreambuf_iterator<char>(saved), std::istreambuf_iterator<char>()) == runtime_source);
    std::ifstream log(log_path, std::ios::binary);
    REQUIRE(log);
    const auto pid_marker = " pid=" + std::to_string(receipt.child) + " ";
    unsigned starts = 0, placements = 0;
    for (std::string line; std::getline(log, line);) {
        if (line.find("Starting Launcher ") != std::string::npos) { ++starts; }
        if (line.find(pid_marker) != std::string::npos && line.find(placement_marker) != std::string::npos) {
            ++placements;
        }
    }
    CHECK(starts == 1);
    CHECK(placements == 2);
}

TEST_CASE("A ready replacement needs an explicit decision even if its parent exits", "[restart][restart-process]") {
    RestartFixture fixture;
    const std::string source = "[logging]\nfile = 'restart.log'\n[dock]\nauto_hide = false\n[[tabs]]\nname = 'Cancel ready child'\nitems = []\n";
    fixture.write(source);
    RestartSession session(fixture);
    REQUIRE(WaitForSingleObject(session.reported.value, 20000) == WAIT_OBJECT_0);
    const auto receipt = read_receipt(fixture.receipt);
    CAPTURE(receipt.message);
    REQUIRE(receipt.success);
    REQUIRE(receipt.error == 0);
    REQUIRE(receipt.parent == session.parent.information.dwProcessId);
    REQUIRE(receipt.child != 0);
    session.child.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
        FALSE, receipt.child);
    REQUIRE(session.child.value != nullptr);
    const HWND hidden = process_window(receipt.child, L"Launcher.DrawingPrototype.Window");
    REQUIRE(hidden != nullptr);
    REQUIRE_FALSE(IsWindowVisible(hidden));
    REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 0) == WAIT_TIMEOUT);
    SECTION("process exit without a decision cancels the ready replacement") {
        // Kill only the disposable parent probe. Its process handle signals
        // and its pipe closes together, without sending either decision.
        REQUIRE(TerminateProcess(session.parent.information.hProcess, 98));
        REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
        REQUIRE(WaitForSingleObject(session.child.value, 5000) == WAIT_OBJECT_0);
        DWORD exit = 0;
        REQUIRE(GetExitCodeProcess(session.child.value, &exit));
        CHECK(exit == 1);
        CHECK_FALSE(std::filesystem::exists(fixture.directory / L"restart.log"));
    }
    SECTION("a replacement that exits after ready cannot be committed") {
        REQUIRE(TerminateProcess(session.child.value, 98));
        REQUIRE(WaitForSingleObject(session.child.value, 5000) == WAIT_OBJECT_0);
        REQUIRE(SetEvent(session.release.value));
        REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
        DWORD exit = 0;
        REQUIRE(GetExitCodeProcess(session.parent.information.hProcess, &exit));
        CHECK(exit == 7); // The probe observed a failed commit.
    }
    SECTION("a superseding save cancels the replacement and keeps the parent") {
        REQUIRE(SetEvent(session.abort.value));
        REQUIRE(WaitForSingleObject(session.child.value, 5000) == WAIT_OBJECT_0);
        DWORD child_exit = 0;
        REQUIRE(GetExitCodeProcess(session.child.value, &child_exit));
        REQUIRE(child_exit == 1);
        REQUIRE_FALSE(std::filesystem::exists(fixture.directory / L"restart.log"));
        REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 0) == WAIT_TIMEOUT);
        REQUIRE(responsive(process_window(receipt.parent, L"LauncherRestartParentProbe")));
        REQUIRE(fixture.read() == source);
        REQUIRE(SetEvent(session.release.value));
        REQUIRE(WaitForSingleObject(session.parent.information.hProcess, 5000) == WAIT_OBJECT_0);
        DWORD parent_exit = 99;
        REQUIRE(GetExitCodeProcess(session.parent.information.hProcess, &parent_exit));
        REQUIRE(parent_exit == 0);
    }
}

TEST_CASE("Drawer identity depends only on the local user and installation directory", "[startup-mutex][restart-process]") {
    RestartFixture fixture;
    const TestRecoveryDirectory isolated(fixture.directory);
    const launcher::StartupMutex original(fixture.directory);
    const launcher::StartupMutex alias(isolated.path / L"..");
    const launcher::StartupMutex other(isolated.path);
    CHECK(original.name() == alias.name());
    CHECK(original.name() != other.name());

    // Nothing from Updater (including its changeable installation ID) belongs
    // between the session prefix and the application suffix except the digest.
    using namespace std::literals;
    constexpr auto prefix = L"Local\\"sv;
    constexpr auto suffix = L"-Launcher"sv;
    std::wstring_view scope = original.name();
    REQUIRE(scope.starts_with(prefix));
    REQUIRE(scope.ends_with(suffix));
    scope.remove_prefix(prefix.size());
    scope.remove_suffix(suffix.size());
    CHECK(scope.size() == 64);
    CHECK(scope.find_first_not_of(L"0123456789abcdef") == scope.npos);
}

TEST_CASE("Startup mutex names are bounded even beyond MAX_PATH", "[startup-mutex][restart-process]") {
    RestartFixture fixture;
    // The Catch executable lacks Launcher's longPathAware manifest.
    const TestRecoveryDirectory isolated(LR"(\\?\)" + fixture.directory.native());
    auto deep = isolated.path;
    while (deep.native().size() <= MAX_PATH)  deep /= std::wstring(80, L'x');
    REQUIRE(std::filesystem::create_directories(deep));
    const launcher::StartupMutex startup(deep);
    CHECK(startup.name().size() == 79);
    auto other = std::async(std::launch::async, [&]() -> DWORD {
        const auto handle = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, startup.name().c_str());
        if (!handle)  return WAIT_FAILED;
        const auto wait = WaitForSingleObject(handle, 0);
        if (wait == WAIT_OBJECT_0)  ReleaseMutex(handle);
        CloseHandle(handle);
        return wait;
    });
    CHECK(other.get() == WAIT_TIMEOUT);
}

TEST_CASE("Ordinary launches reveal one matching profile and show-all reports every drawer", "[default-drawer][restart-process]") {
    RestartFixture fixture;
    const TestRecoveryDirectory isolated(fixture.directory);
    fixture.configuration = fixture.directory / L"Launcher.toml";
    const auto report = isolated.path / L"open drawers.txt";
    const auto editor = test_directory() / L"LauncherRestartProbe.exe";
    TestHandle opened{CreateEventW(nullptr, TRUE, FALSE, fixture.event_prefix.c_str())};
    REQUIRE(opened.value);
    const auto settings = std::format(LR"(schema_version = 1
[configuration_editor.edit]
target = '{}'
arguments = ['--check-report', '{}', '{}', '{{file}}']
[logging]
file = 'isolated-test-data/restart.log'
[dock]
edge = 'top'
auto_hide = true
hover_delay_ms = 5000
hide_delay_ms = 5000
reveal_duration_ms = 0
suppress_fullscreen = false
[[tabs]]
name = 'Default drawer fixture'
items = [{{ label = 'Folder', icon = {{ stock = 'folder' }} }}]
)", editor.native(), fixture.event_prefix, report.native());
    fixture.write(jmd::operator+(jmd::cvt_UTF8{}(settings)));
    struct CopiedExecutable final {
        std::filesystem::path path;
        ~CopiedExecutable() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    } executable{fixture.directory / L"Launcher.exe"};
    REQUIRE(std::filesystem::copy_file(test_directory() / L"Launcher.exe", executable.path));

    const auto start = [&](TestProcess& process, std::wstring arguments = {}, bool suspended = false,
                           std::filesystem::path image = {}) {
        if (image.empty())  image = executable.path;
        std::wstring command = probe_argument(image.wstring());
        if (!arguments.empty()) { command += L" " + arguments; }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        REQUIRE(CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, FALSE,
            suspended ? CREATE_SUSPENDED : 0, nullptr, fixture.directory.c_str(), &startup, &process.information));
        process.suspended = suspended;
    };
    const auto wait_for_window = [](const TestProcess& process) {
        const auto start = GetTickCount64();
        do {
            const HWND window = process_window(process.information.dwProcessId, L"Launcher.DrawingPrototype.Window");
            if (window && IsWindowVisible(window) && responsive(window)) { return window; }
            if (WaitForSingleObject(process.information.hProcess, 20) == WAIT_OBJECT_0) { break; }
        } while (GetTickCount64() - start < 10000);
        return static_cast<HWND>(nullptr);
    };
    const auto require_clean_exit = [](const TestProcess& process) {
        REQUIRE(WaitForSingleObject(process.information.hProcess, 8000) == WAIT_OBJECT_0);
        DWORD exit = 99;
        REQUIRE(GetExitCodeProcess(process.information.hProcess, &exit));
        REQUIRE(exit == 0);
    };
    const auto close = [&](const TestProcess& process, HWND window) {
        REQUIRE(PostMessageW(window, WM_CLOSE, 0, 0));
        require_clean_exit(process);
    };

    // Setup requests monitoring even when it relaunches the default drawer.
    UpdateStartupSession setup(executable.path, {});
    const TestProcess& owner = setup.process;
    REQUIRE(receive(setup.channel.get(), 15000) == u8"ready");
    const HWND original = wait_for_window(owner);
    REQUIRE(original != nullptr);
    RECT collapsed{};
    REQUIRE(GetWindowRect(original, &collapsed));
    REQUIRE(responsive(original));
    const auto hide = [](HWND window) {
        DWORD_PTR ignored = 0;
        REQUIRE(SendMessageTimeoutW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &ignored));
        REQUIRE(IsIconic(window));
    };
    hide(original);

    const auto named = L"--config " + probe_argument(fixture.configuration.wstring());
    const auto invoke = [&](std::wstring arguments = {}) {
        TestProcess command;
        start(command, arguments);
        require_clean_exit(command);
    };
    const auto expanded = [&](HWND window) {
        const auto deadline = GetTickCount64() + 3000;
        do {
            RECT bounds{};
            if (IsWindowVisible(window) && !IsIconic(window) && GetWindowRect(window, &bounds) &&
                    bounds.bottom - bounds.top > collapsed.bottom - collapsed.top)  return true;
            Sleep(20);
        } while (GetTickCount64() < deadline);
        return false;
    };
    invoke(named);
    REQUIRE(expanded(original));
    hide(original);
    const auto alias = isolated.path / L"alias.toml";
    std::filesystem::create_hard_link(fixture.configuration, alias);
    invoke(probe_argument(alias.wstring()));
    REQUIRE(expanded(original));
    hide(original);

    const auto separate = isolated.path / L"another drawer.toml";
    REQUIRE(std::filesystem::copy_file(fixture.configuration, separate));
    TestProcess another;
    start(another, probe_argument(separate.wstring()));
    const HWND independent = wait_for_window(another);
    REQUIRE(independent != nullptr);
    CHECK(IsIconic(original));
    hide(independent);

    // The very same profile under a different installation must stay hidden.
    RestartFixture other;
    const CopiedExecutable unrelated{other.directory / L"Launcher.exe"};
    REQUIRE(std::filesystem::copy_file(executable.path, unrelated.path));
    TestProcess outsider;
    start(outsider, named, false, unrelated.path);
    const HWND foreign = wait_for_window(outsider);
    REQUIRE(foreign != nullptr);
    hide(foreign);

    invoke();
    REQUIRE(expanded(original));
    CHECK(IsIconic(independent));
    hide(original);
    const auto list = L"+supervised +show-all --output " + probe_argument(report.wstring());
    const auto read_report = [&] {
        std::ifstream stream(report, std::ios::binary);
        REQUIRE(stream);
        return std::string(std::istreambuf_iterator<char>{stream}, {});
    };
    invoke(list);
    REQUIRE(expanded(original));
    REQUIRE(expanded(independent));
    auto expected = fixture.configuration.native() + L"\r\n" + separate.native() + L"\r\n";
    CHECK(read_report() == "\xEF\xBB\xBF" + std::string(jmd::operator+(jmd::cvt_UTF8{}(expected))));
    invoke(L"+show-all --report");
    REQUIRE(WaitForSingleObject(opened.value, 5000) == WAIT_OBJECT_0);
    CHECK(IsIconic(foreign));
    close(outsider, foreign);
    close(another, independent);
    close(owner, original);
    invoke(list);
    CHECK(read_report().ends_with("No Launcher drawers are running.\r\n"));

    // The reverse order also counts. An explicit launch owns the default file.
    TestProcess explicit_config;
    start(explicit_config, named);
    const HWND selected = wait_for_window(explicit_config);
    REQUIRE(selected != nullptr);
    hide(selected);
    invoke();
    REQUIRE(expanded(selected));
    CHECK(connect_to(selected).restart_arguments() == named);
    hide(selected);
    invoke(L"+show-all");
    REQUIRE(expanded(selected));
    close(explicit_config, selected);

    TestProcess first;
    TestProcess second;
    start(first, {}, true);
    start(second, named, true);
    REQUIRE(ResumeThread(first.information.hThread) == 1);
    first.suspended = false;
    REQUIRE(ResumeThread(second.information.hThread) == 1);
    second.suspended = false;
    const HANDLE processes[]{first.information.hProcess, second.information.hProcess};
    const DWORD exited = WaitForMultipleObjects(2, processes, FALSE, 12000);
    REQUIRE((exited == WAIT_OBJECT_0 || exited == WAIT_OBJECT_0 + 1));
    const bool first_exited = exited == WAIT_OBJECT_0;
    require_clean_exit(first_exited ? first : second);
    const auto& survivor = first_exited ? second : first;
    const HWND remaining = wait_for_window(survivor);
    REQUIRE(remaining != nullptr);
    close(survivor, remaining);
}
