// Launcher - src/restart.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#else
#include <algorithm>
#include <array>
#include <format>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <jmd/pipe.hpp>
#endif

#include "launcher/jmd_files.hpp"
#include "startup_handoff.hpp"
#include "startup_diagnostic.hpp"
#include "win32/window_text_reply.hpp"

namespace launcher {
namespace {

constexpr DWORD kRestartTimeoutMs = 15000;

// One terminal record per child. The OS can fill this buffer while we wait
// for readiness, cancellation or process exit. No reader thread is needed.
class DiagnosticRead final {
public:
    explicit DiagnosticRead(jmd::OwnedHandle pipe) : pipe_(std::move(pipe)) {
        if (!event_)  throw jmd::last_error("Cannot create startup read event");
        operation_.hEvent = event_.get();
    }

    DiagnosticRead(const DiagnosticRead&) = delete;
    DiagnosticRead& operator=(const DiagnosticRead&) = delete;
    ~DiagnosticRead() { finish(); }

    void begin() noexcept {
        pending_ = !ReadFile(pipe_.get(), buffer_.data(), StartupDiagnostic::byte_limit, &bytes_, &operation_);
        if (pending_ && GetLastError() != ERROR_IO_PENDING) {
            pending_ = false;
            bytes_ = 0; // Includes ERROR_MORE_DATA. Never trust a partial message.
        }
    }

    std::wstring_view result() noexcept {
        finish();
        if (bytes_ % sizeof(wchar_t))  return {};
        return {buffer_.data(), bytes_ / sizeof(wchar_t)};
    }

private:
    void finish() noexcept {
        if (!std::exchange(pending_, false))  return;
        // The child has finished or we have stopped watching it. Cancellation
        // may lose a race with a complete message. Reap either outcome before
        // destroying the buffer, even when another writer still has a handle.
        CancelIoEx(pipe_.get(), &operation_);
        if (!GetOverlappedResult(pipe_.get(), &operation_, &bytes_, TRUE))  bytes_ = 0;
    }

    jmd::OwnedHandle pipe_;
    jmd::OwnedHandle event_ = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED operation_{};
    StartupDiagnostic::Buffer buffer_;
    DWORD bytes_ = 0;
    bool pending_ = false;
};

LaunchResult early_exit(HANDLE process, std::wstring_view message, SettingsErrorLocation* location) {
    if (const auto report = StartupDiagnostic::decode(message)) {
        if (location && !report->source.empty()) {
            const std::filesystem::path path(report->source);
            if (path.is_absolute())  *location = {path, report->line, report->column};
        }
        return {false, ERROR_APP_INIT_FAILURE, std::wstring(report->detail)};
    }
    DWORD code = 0;
    return {false, ERROR_APP_INIT_FAILURE, GetExitCodeProcess(process, &code)
        ? std::format(L"The replacement process exited before initialization completed (exit code {}).", code)
        : L"The replacement process exited before initialization completed."};
}

jmd::OwnedHandle inherited_event() {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    auto event = jmd::hold(CreateEventW(&security, TRUE, FALSE, nullptr));
    if (!event)  throw jmd::last_error("Cannot create restart event");
    return event;
}

jmd::OwnedHandle start_replacement(const std::filesystem::path& executable, std::wstring_view arguments,
        HANDLE ready, HANDLE cancel, HANDLE channel) {
    auto parent = jmd::hold(OpenProcess(SYNCHRONIZE, TRUE, GetCurrentProcessId()));
    if (!parent)  throw jmd::last_error("Cannot open the previous Launcher process");
    auto command = restart_command_line(executable, arguments,
        {reinterpret_cast<std::uintptr_t>(parent.get()), reinterpret_cast<std::uintptr_t>(ready),
         reinterpret_cast<std::uintptr_t>(cancel)});
    if (command.size() >= 32767)
        throw std::system_error(ERROR_FILENAME_EXCED_RANGE, std::system_category(), "Restart command is too long");

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size)  throw jmd::last_error("Cannot size restart inheritance list");
    std::vector<std::byte> storage(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
        throw jmd::last_error("Cannot prepare restart inheritance");
    const auto owner = jmd::hold<DeleteProcThreadAttributeList>(list);
    HANDLE inherited[]{parent.get(), ready, cancel, channel};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr))
        throw jmd::last_error("Cannot restrict restart handle inheritance");

    STARTUPINFOEXW startup{};
    auto& info = startup.StartupInfo;
    info.cb = sizeof(startup);
    info.dwFlags = STARTF_USESTDHANDLES;
    info.hStdInput = info.hStdOutput = info.hStdError = channel;
    startup.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &info, &process))
        throw jmd::last_error("Cannot start the replacement process");
    CloseHandle(process.hThread);
    return jmd::hold(process.hProcess);
}

LaunchResult failure(DWORD error, std::wstring_view message) {
    return {false, error, std::wstring(message) + L"\nWindows error " + std::to_wstring(error) + L"."};
}

} // namespace

std::wstring restart_command_line(const std::filesystem::path& executable, std::wstring_view arguments, RestartHandles handles) {
    if (arguments.find(L'\0') != arguments.npos) { throw std::invalid_argument("Restart arguments cannot contain NUL."); }
    auto command = win32::quote_command_argument(executable.wstring()) + L" +supervised --restart-wait " + std::to_wstring(handles.parent) +
        L" --restart-ready " + std::to_wstring(handles.ready) +
        L" --restart-cancel " + std::to_wstring(handles.cancel);
    if (!arguments.empty()) { command += L" "; command += arguments; }
    return command;
}

LaunchResult restart_launcher(const std::filesystem::path& executable, std::wstring_view arguments,
        std::stop_token stop, std::uintptr_t* cancellation_handle, SettingsErrorLocation* settings_error) try {
    if (cancellation_handle) { *cancellation_handle = 0; }
    if (settings_error) { *settings_error = {}; }
    const auto executable_text = executable.wstring();
    if (!executable.is_absolute() || executable_text.find(L'\0') != std::wstring::npos || arguments.find(L'\0') != arguments.npos) {
        return failure(ERROR_INVALID_PARAMETER, L"Restart needs an absolute executable path and argument text without NUL characters.");
    }
    const auto ready = inherited_event();
    auto cancel = inherited_event();
    std::stop_callback cancellation(stop, [event = cancel.get()] { SetEvent(event); });
    if (stop.stop_requested())  return failure(ERROR_CANCELLED, L"Restart was cancelled.");

    auto [child, parent] = jmd::Pipewright(L"Launcher")();
    DiagnosticRead diagnostic(std::move(parent));
    const auto process = start_replacement(executable, arguments, ready.get(), cancel.get(), child.get());
    child.reset();
    diagnostic.begin();

    const std::array wait{cancel.get(), process.get(), ready.get()};
    const DWORD result = WaitForMultipleObjects(static_cast<DWORD>(wait.size()), wait.data(), FALSE, kRestartTimeoutMs);
    if (result == WAIT_OBJECT_0 + 2) {
        if (!diagnostic.result().empty())
            OutputDebugStringW(L"Launcher signaled readiness after sending a startup diagnostic.\n");
        if (cancellation_handle) {
            *cancellation_handle = reinterpret_cast<std::uintptr_t>(cancel.release());
        }
        return {true, 0, {}};
    }
    const DWORD wait_error = result == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE;
    SetEvent(cancel.get());
    if (result == WAIT_OBJECT_0 + 1)  return early_exit(process.get(), diagnostic.result(), settings_error);
    if (result == WAIT_OBJECT_0) { return failure(ERROR_CANCELLED, L"Restart was cancelled."); }
    return failure(result == WAIT_TIMEOUT ? ERROR_TIMEOUT : wait_error,
        L"The replacement process did not finish initializing. The current process is still running.");
} catch (const std::system_error& error) {
    return failure(static_cast<DWORD>(error.code().value()), L"Windows could not start the replacement process.");
}

StartupHandoff::StartupHandoff(RestartHandles restart, std::uintptr_t update_ready, HANDLE channel)
{
    const auto ready = reinterpret_cast<HANDLE>(update_ready ? update_ready : restart.ready);
    const auto parent = reinterpret_cast<HANDLE>(restart.parent);
    const auto cancel = reinterpret_cast<HANDLE>(restart.cancel);
    const HANDLE handles[]{channel, ready, parent, cancel};
    const bool any_restart = restart.parent || restart.ready || restart.cancel;
    if (any_restart == bool(update_ready) || !channel || channel == INVALID_HANDLE_VALUE ||
            GetFileType(channel) != FILE_TYPE_PIPE)
        throw std::runtime_error("Invalid startup handoff.");

    // Validate everything before taking ownership, including aliases of stderr.
    const auto required = std::span(handles).first(update_ready ? 2 : 4);
    for (auto i = 1uz; i < required.size(); ++i) {
        DWORD flags = 0;
        if (reinterpret_cast<std::intptr_t>(required[i]) <= 0 ||
                std::ranges::contains(required.first(i), required[i]) || !GetHandleInformation(required[i], &flags))
            throw std::runtime_error("Invalid or duplicate startup synchronization handle.");
    }
    channel_.reset(channel);
    ready_.reset(ready);
    parent_.reset(parent);
    cancel_.reset(cancel);
}

void StartupHandoff::CloseChannel::operator()(HANDLE channel) const noexcept
{
    for (auto stream : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        if (GetStdHandle(stream) == channel)  SetStdHandle(stream, nullptr);
    }
    CloseHandle(channel);
}

bool StartupHandoff::report_failure(bool settings, std::wstring_view detail, std::wstring_view file,
        std::uint32_t line, std::uint32_t column) noexcept
{
    if (std::exchange(terminal_, true))  return false;
    // A parser failure precedes adoption. Only stderr is trustworthy then.
    const HANDLE pipe = channel_ ? channel_.get() : GetStdHandle(STD_ERROR_HANDLE);
    if (!pipe || pipe == INVALID_HANDLE_VALUE || GetFileType(pipe) != FILE_TYPE_PIPE)  return false;
    StartupDiagnostic::Buffer buffer;
    const auto message = StartupDiagnostic{settings, detail, file, line, column}.encode(buffer);
    const auto bytes = static_cast<DWORD>(message.size() * sizeof(wchar_t));
    DWORD written = 0;
    return WriteFile(pipe, message.data(), bytes, &written, nullptr) && written == bytes;
}

LaunchResult StartupHandoff::complete_restart()
{
    if (terminal_ || !restarting())  return failure(ERROR_INVALID_HANDLE, L"No restart is pending.");
    if (WaitForSingleObject(cancel_.get(), 0) == WAIT_OBJECT_0)
        return failure(ERROR_CANCELLED, L"Restart was cancelled.");
    if (!SetEvent(ready_.get()))  return failure(GetLastError(), L"Cannot signal restart readiness.");

    // A canceled replacement must stay hidden even if the parent has also exited.
    const HANDLE wait[]{cancel_.get(), parent_.get()};
    const DWORD result = WaitForMultipleObjects(std::size(wait), wait, FALSE, INFINITE);
    if (result != WAIT_OBJECT_0 + 1)
        return failure(result == WAIT_OBJECT_0 ? ERROR_CANCELLED : GetLastError(),
            L"The replacement process could not complete the restart handoff.");
    *this = {};
    terminal_ = true;
    return {true, 0, {}};
}

LaunchResult StartupHandoff::complete_update()
{
    if (terminal_ || !updating())  return failure(ERROR_INVALID_HANDLE, L"No update is pending.");
    if (!SetEvent(ready_.get()))  return failure(GetLastError(), L"Cannot signal update startup readiness.");
    *this = {};
    terminal_ = true;
    return {true, 0, {}};
}

} // namespace launcher
