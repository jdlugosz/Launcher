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

using namespace std::literals;
constexpr auto restart_request = L"restart"sv;
constexpr auto monitor_request = L"monitor"sv;
constexpr auto ready = L"ready"sv;
constexpr auto proceed = L"proceed"sv;
constexpr auto cancel_restart = L"cancel"sv;

// Bob is overlapped, including the two short commands. At most one is
// queued at any time. Never leave a pending write using stack storage.
bool send_command(HANDLE pipe, std::wstring_view command) noexcept {
    const auto size = static_cast<DWORD>(command.size() * sizeof(wchar_t));
    auto done = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!done)  return false;
    OVERLAPPED operation{};
    operation.hEvent = done.get();
    DWORD sent = 0;
    if (!WriteFile(pipe, command.data(), size, &sent, &operation)) {
        if (GetLastError() != ERROR_IO_PENDING)  return false;
        if (WaitForSingleObject(done.get(), 1000) != WAIT_OBJECT_0)  CancelIoEx(pipe, &operation);
        if (!GetOverlappedResult(pipe, &operation, &sent, TRUE))  return false;
    }
    return sent == size;
}

// Post one read for either readiness or a diagnostic. A cancellation may
// race a complete reply. Reap it before releasing the buffer in either case.
class StartupReply final {
public:
    explicit StartupReply(HANDLE pipe) : pipe_(pipe) {
        if (!event_)  throw jmd::last_error("Cannot create startup read event");
        operation_.hEvent = event_.get();
        if (!ReadFile(pipe_, buffer_.data(), StartupDiagnostic::byte_limit, &bytes_, &operation_)) {
            pending_ = GetLastError() == ERROR_IO_PENDING;
            bytes_ = 0; // Reject partial messages, including ERROR_MORE_DATA.
        }
        if (!pending_ && !SetEvent(event_.get()))  throw jmd::last_error("Cannot signal startup read completion");
    }

    StartupReply(const StartupReply&) = delete;
    StartupReply& operator=(const StartupReply&) = delete;
    ~StartupReply() { finish(); }

    DWORD wait(HANDLE stop, HANDLE child) const noexcept {
        const HANDLE handles[]{stop, child, event_.get()};
        return WaitForMultipleObjects(std::size(handles), handles, FALSE, kRestartTimeoutMs);
    }

    std::wstring_view result() noexcept {
        finish();
        if (bytes_ % sizeof(wchar_t))  return {};
        return {buffer_.data(), bytes_ / sizeof(wchar_t)};
    }

private:
    void finish() noexcept {
        if (!std::exchange(pending_, false))  return;
        CancelIoEx(pipe_, &operation_);
        if (!GetOverlappedResult(pipe_, &operation_, &bytes_, TRUE))  bytes_ = 0;
    }

    HANDLE pipe_;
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
    // The pipe may close just before the process becomes signaled.
    DWORD code = 0;
    if (WaitForSingleObject(process, 250) != WAIT_OBJECT_0)
        return {false, ERROR_APP_INIT_FAILURE, L"The replacement did not send a valid startup reply."};
    return {false, ERROR_APP_INIT_FAILURE, GetExitCodeProcess(process, &code)
        ? std::format(L"The replacement process exited before initialization completed (exit code {}).", code)
        : L"The replacement process exited before initialization completed."};
}

jmd::OwnedHandle start_replacement(const std::filesystem::path& executable, std::wstring_view arguments, HANDLE channel) {
    auto parent = jmd::hold(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, GetCurrentProcessId()));
    if (!parent)  throw jmd::last_error("Cannot open the previous Launcher process");
    auto command = restart_command_line(executable, arguments, reinterpret_cast<std::uintptr_t>(parent.get()));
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
    HANDLE inherited[]{parent.get(), channel};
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

std::wstring restart_command_line(const std::filesystem::path& executable, std::wstring_view arguments,
        std::uintptr_t wait_before_reveal) {
    if (arguments.contains(L'\0'))  throw std::invalid_argument("Restart arguments cannot contain NUL.");
    auto command = win32::quote_command_argument(executable.wstring()) + std::format(L" +supervised({:#x})", wait_before_reveal);
    if (!arguments.empty()) { command += L" "; command += arguments; }
    return command;
}

LaunchResult PendingRestart::start(const std::filesystem::path& executable, std::wstring_view arguments,
        std::stop_token stop, SettingsErrorLocation* settings_error) try {
    if (channel_)  return failure(ERROR_BUSY, L"A replacement is awaiting a decision.");
    if (settings_error)  *settings_error = {};
    if (!executable.is_absolute() || executable.native().contains(L'\0') || arguments.contains(L'\0'))
        return failure(ERROR_INVALID_PARAMETER, L"Restart needs an absolute executable path and argument text without NUL characters.");

    auto stopped = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopped)  throw jmd::last_error("Cannot create local restart stop event");
    std::stop_callback cancellation(stop, [event = stopped.get()] { SetEvent(event); });
    if (stop.stop_requested())  return failure(ERROR_CANCELLED, L"Restart was cancelled.");

    auto [child, parent] = jmd::Pipewright(L"Launcher")();
    if (!send_command(parent.get(), restart_request))  return failure(ERROR_WRITE_FAULT, L"Cannot request restart.");
    StartupReply reply(parent.get());
    auto process = start_replacement(executable, arguments, child.get());
    child.reset();

    const DWORD result = reply.wait(stopped.get(), process.get());
    if (result == WAIT_OBJECT_0)  return failure(ERROR_CANCELLED, L"Restart was cancelled.");
    if (result == WAIT_TIMEOUT || result == WAIT_FAILED)
        return failure(result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError(),
            L"The replacement process did not finish initializing. The current process is still running.");

    const auto message = reply.result();
    if (result == WAIT_OBJECT_0 + 1 || message != ready)
        return early_exit(process.get(), message, settings_error);

    channel_ = std::move(parent);
    child_ = std::move(process);
    return {true, 0, {}};
} catch (const std::system_error& error) {
    return failure(static_cast<DWORD>(error.code().value()), L"Windows could not start the replacement process.");
}

LaunchResult PendingRestart::commit() {
    auto pipe = std::move(channel_);
    auto child = std::move(child_);
    if (!pipe || WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT || !send_command(pipe.get(), proceed))
        return failure(ERROR_BROKEN_PIPE, L"The replacement disconnected before restart could be confirmed.");
    return {true, 0, {}};
}

void PendingRestart::cancel() noexcept {
    if (channel_)  send_command(channel_.get(), cancel_restart);
    channel_.reset();
    child_.reset();
}

namespace {

// Alice is synchronous. One read consumes exactly one small control message.
// Reject a truncated, malformed or disconnected command as a whole.
std::wstring_view receive_command(HANDLE pipe, std::span<wchar_t> buffer) noexcept {
    DWORD received = 0;
    if (!ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size_bytes()), &received, nullptr) ||
            received % sizeof(wchar_t))  return {};
    return {buffer.data(), received / sizeof(wchar_t)};
}

bool send_reply(HANDLE pipe, std::wstring_view message) noexcept {
    const auto bytes = static_cast<DWORD>(message.size() * sizeof(wchar_t));
    DWORD written = 0;
    return WriteFile(pipe, message.data(), bytes, &written, nullptr) && written == bytes;
}

} // namespace

HANDLE StartupHandoff::standard_channel() {
    const auto pipe = GetStdHandle(STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (!pipe || pipe == INVALID_HANDLE_VALUE || pipe != GetStdHandle(STD_INPUT_HANDLE) ||
            pipe != GetStdHandle(STD_OUTPUT_HANDLE) || GetFileType(pipe) != FILE_TYPE_PIPE)  return nullptr;
    // A controller may have closed its end during process creation. Never
    // let that turn a staged restart into an unsupervised, visible dock.
    if (!GetNamedPipeHandleStateW(pipe, &mode, nullptr, nullptr, nullptr, nullptr, 0))
        throw jmd::last_error("Cannot inspect the startup pipe");
    return (mode & PIPE_READMODE_MESSAGE) ? pipe : nullptr;
}

StartupHandoff::StartupHandoff(std::uintptr_t wait_before_reveal, HANDLE channel)
{
    const auto process = reinterpret_cast<HANDLE>(wait_before_reveal);
    if (process) {
        const auto id = GetProcessId(process);
        if (process == channel || !id || id == GetCurrentProcessId() ||
                WaitForSingleObject(process, 0) == WAIT_FAILED)
            throw std::runtime_error("Invalid process handle for delayed reveal.");
    }

    if (channel) {
        // A prequeued request distinguishes the conversation without requiring
        // the application to block on input from a standalone caller.
        DWORD available = 0;
        if (!PeekNamedPipe(channel, nullptr, 0, nullptr, &available, nullptr) || !available)
            throw std::runtime_error("Missing startup request.");
        wchar_t buffer[32];
        const auto command = receive_command(channel, buffer);
        if (command == restart_request)  request_ = Request::restart;
        else if (command == monitor_request)  request_ = Request::monitor;
        else  throw std::runtime_error("Unknown startup request.");
        channel_.reset(channel);
    }
    wait_.reset(process);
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
    return send_reply(pipe, message);
}

LaunchResult StartupHandoff::complete_restart()
{
    if (terminal_ || !restarting())  return failure(ERROR_INVALID_HANDLE, L"No restart is pending.");
    terminal_ = true;
    if (!send_reply(channel_.get(), ready))  return failure(GetLastError(), L"Cannot signal restart readiness.");
    // A lost connection is never permission to reveal, even if the parent
    // process has already exited. Only an explicit commitment releases us.
    wchar_t buffer[32];
    const auto decision = receive_command(channel_.get(), buffer);
    if (decision != proceed)
        return failure(ERROR_CANCELLED, decision == cancel_restart ? L"Restart was cancelled." :
            L"Restart ended without confirmation.");
    channel_.reset();
    return {true, 0, {}};
}

LaunchResult StartupHandoff::complete_update()
{
    if (terminal_ || !updating())  return failure(ERROR_INVALID_HANDLE, L"No update is pending.");
    terminal_ = true;
    auto channel = std::move(channel_);
    // Review update lets the observer leave while a healthy dock starts.
    if (!send_reply(channel.get(), ready)) {
        const auto error = GetLastError();
        if (error != ERROR_BROKEN_PIPE && error != ERROR_NO_DATA && error != ERROR_PIPE_NOT_CONNECTED)
            return failure(error, L"Cannot signal update startup readiness.");
    }
    return {true, 0, {}};
}

void StartupHandoff::wait_before_reveal()
{
    if (!wait_)  return;
    if (WaitForSingleObject(wait_.get(), INFINITE) != WAIT_OBJECT_0)
        throw jmd::last_error("Cannot wait for the previous process to exit");
    wait_.reset();
}

} // namespace launcher
