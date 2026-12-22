// Launcher (testing) - tests/restart_probe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <array>
#include <ranges>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#endif

#include "launcher/restart.hpp"
#include "win32/command_argument.hpp"

#include <tlhelp32.h>

namespace {

struct Handle final {
    HANDLE value = nullptr;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) { CloseHandle(value); } }
};

DWORD owned_child(const std::filesystem::path& executable) {
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    if (snapshot.value == INVALID_HANDLE_VALUE) { return 0; }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD found = 0;
    if (!Process32FirstW(snapshot.value, &entry)) { return 0; }
    do {
        if (entry.th32ParentProcessID != GetCurrentProcessId()) { continue; }
        Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)};
        if (!process.value) { continue; }
        std::wstring path(32768, L'\0');
        DWORD length = static_cast<DWORD>(path.size());
        if (!QueryFullProcessImageNameW(process.value, 0, path.data(), &length)) { continue; }
        path.resize(length);
        const auto expected = executable.wstring();
        if (CompareStringOrdinal(path.c_str(), static_cast<int>(path.size()), expected.c_str(),
                static_cast<int>(expected.size()), TRUE) != CSTR_EQUAL) { continue; }
        if (found != 0) { return 0; }
        found = entry.th32ProcessID;
    } while (Process32NextW(snapshot.value, &entry));
    return found;
}

void number(std::ofstream& output, std::uint32_t value) {
    output.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

bool receipt(const std::filesystem::path& path, const launcher::LaunchResult& result, DWORD child) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) { return false; }
    number(output, 0x52535450); // RSTP: our dedicated restart parent probe.
    number(output, GetCurrentProcessId());
    number(output, child);
    number(output, result.success ? 1U : 0U);
    number(output, result.error_code);
    number(output, static_cast<std::uint32_t>(result.message.size()));
    output.write(reinterpret_cast<const char*>(result.message.data()),
        static_cast<std::streamsize>(result.message.size() * sizeof(wchar_t)));
    output.close();
    return static_cast<bool>(output);
}

int run(int count, wchar_t** arguments, HINSTANCE instance) {
    if (count == 5 && std::wstring_view(arguments[1]) == L"--check-report") {
        const std::filesystem::path report(arguments[4]);
        if (!std::filesystem::equivalent(report.parent_path(), std::filesystem::temp_directory_path()))  return 1;
        std::ifstream actual(report, std::ios::binary);
        std::ifstream expected(std::filesystem::path(arguments[3]), std::ios::binary);
        if (!actual || !expected || !std::ranges::equal(std::views::istream<char>(actual >> std::noskipws),
                std::views::istream<char>(expected >> std::noskipws)))  return 1;
        actual.close();
        std::filesystem::remove(report);
        Handle opened{OpenEventW(EVENT_MODIFY_STATE, FALSE, arguments[2])};
        return opened.value && SetEvent(opened.value) ? 0 : 2;
    }
    if (count == 7 && std::wstring_view(arguments[1]) == L"--check-edit") {
        if (std::wstring_view(arguments[3]) != arguments[4] || std::wstring_view(arguments[5]) != L"2" ||
                std::wstring_view(arguments[6]) != L"11")  return 1;
        Handle edited{OpenEventW(EVENT_MODIFY_STATE, FALSE, arguments[2])};
        return edited.value && SetEvent(edited.value) ? 0 : 2;
    }
    if (count >= 3 && std::wstring_view(arguments[1]).starts_with(L"+supervised(0x")) {
        const std::wstring_view request(arguments[count - 1]);
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        const auto error = GetStdHandle(STD_ERROR_HANDLE);
        if (output != error || GetFileType(output) != FILE_TYPE_PIPE ||
                GetStdHandle(STD_INPUT_HANDLE) != output)  return 2;
        DWORD mode = 0;
        if (!GetNamedPipeHandleStateW(output, &mode, nullptr, nullptr, nullptr, nullptr, 0) ||
                !(mode & PIPE_READMODE_MESSAGE))  return 3;
        char8_t buffer[16]{};
        DWORD read = 0;
        if (!ReadFile(output, buffer, sizeof(buffer), &read, nullptr) ||
                std::u8string_view(buffer, read) != u8"restart")  return 4;
        std::u8string message = u8"startup\ndetails: ";
        if (request == L"--check-stdio")  message += u8"All three streams share one message pipe.";
        else if (request == L"--truncated")  message.append({0xf0, 0x9f, 0x98});
        else if (request == L"--surrogate")  message.append({0xed, 0xa0, 0x80});
        else  message.resize(request == L"--oversize" ? 4097 : 4096, u8'x');
        DWORD written = 0;
        WriteFile(error, message.data(), static_cast<DWORD>(message.size()), &written, nullptr);
        return 1; // Simulate an early failure after reading the initial request.
    }
    if (count != 7) { return 2; }
    Handle release{OpenEventW(SYNCHRONIZE, FALSE, arguments[4])};
    Handle reported{OpenEventW(EVENT_MODIFY_STATE, FALSE, arguments[5])};
    Handle abort_request{OpenEventW(SYNCHRONIZE, FALSE, arguments[6])};
    if (!release.value || !reported.value || !abort_request.value) { return 3; }
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"LauncherRestartParentProbe";
    if (!RegisterClassW(&window_class)) { return 4; }
    const HWND window = CreateWindowW(window_class.lpszClassName, L"Launcher restart parent probe",
        WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!window) { return 4; }
    const std::filesystem::path executable(arguments[1]);
    launcher::PendingRestart replacement;
    const auto normal_arguments = L"--config " + win32::quote_command_argument(arguments[2]) + L" --test-ui";
    const auto result = replacement.start(executable, normal_arguments);
    if (!receipt(arguments[3], result, result.success ? owned_child(executable) : 0) ||
            !SetEvent(reported.value)) {
        DestroyWindow(window);
        return 5;
    }
    // The controller decides when this parent exits. Pump after the restart
    // result so the failure test can prove that the parent remains usable.
    bool aborted = false;
    const std::array events{abort_request.value, release.value};
    for (;;) {
        const DWORD event_count = aborted ? 1U : 2U;
        const auto handles = aborted ? events.data() + 1 : events.data();
        const DWORD wait = MsgWaitForMultipleObjects(event_count, handles, FALSE, 20000, QS_ALLINPUT);
        if (!aborted && wait == WAIT_OBJECT_0) {
            replacement.cancel();
            aborted = true;
            continue;
        }
        if (wait == WAIT_OBJECT_0 + (aborted ? 0U : 1U)) {
            if (result.success && !aborted && !replacement.commit().success)  return 7;
            break;
        }
        if (wait != WAIT_OBJECT_0 + event_count) { DestroyWindow(window); return 6; }
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    DestroyWindow(window);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!arguments) { return 2; }
    const int result = run(count, arguments, instance);
    LocalFree(arguments);
    return result;
}
