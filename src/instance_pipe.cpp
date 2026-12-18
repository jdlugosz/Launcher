// Launcher - src/instance_pipe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe;
#else
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <jmd/pipe.hpp>
#endif

#include "launcher/instance_pipe.hpp"

namespace launcher {
namespace {
using namespace std::literals;

constexpr auto get_arguments = L"get-restart-arguments"sv;
constexpr auto get_profile = L"get-profile"sv;
constexpr auto shutdown_request = L"shutdown"sv;
constexpr auto arguments_header = L"restart-arguments\narguments: "sv;
constexpr auto profile_header = L"profile\nrecovered: "sv;
constexpr auto source_label = L"\nsource: "sv;
constexpr auto closing = L"closing"sv;
constexpr auto text_limit = 32766uz;
constexpr auto record_limit = text_limit + 128;
constexpr DWORD lifetime_ms = 30000;

[[noreturn]] void fail(const char* action, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), action);
}

UINT invitation() {
    const auto id = RegisterWindowMessageW(instance_invitation);
    if (!id)  fail("Register Launcher connection message");
    return id;
}

std::wstring label(DWORD controller, DWORD dock, DWORD request) {
    return std::format(L"Launcher-{}-{}-{}", controller, dock, request);
}

bool valid_text(std::wstring_view text) {
    if (text.empty() || text.contains(L'\0') || text.size() > record_limit)  return false;
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr) != 0;
}

// Each request, reply and connection uses a private OVERLAPPED. On timeout
// cancel and reap before letting either the buffer or the event go away.
class Transfer final {
public:
    Transfer(HANDLE pipe, ULONGLONG deadline, HANDLE stop = nullptr)
        : pipe_(pipe), deadline_(deadline), stop_(stop) {
        if (!done_)  fail("Create instance pipe event");
        operation_.hEvent = done_.get();
    }

    void connect() {
        if (ConnectNamedPipe(pipe_, &operation_))  return;
        const auto error = GetLastError();
        if (error != ERROR_PIPE_CONNECTED)  finish(error);
    }

    void write(std::wstring_view message) {
        const auto size = static_cast<DWORD>(message.size() * sizeof(wchar_t));
        DWORD sent = 0;
        if (!WriteFile(pipe_, message.data(), size, &sent, &operation_))  sent = finish(GetLastError());
        if (sent != size)  fail("Incomplete instance pipe write", ERROR_WRITE_FAULT);
    }

    std::wstring read(std::size_t limit) {
        std::wstring message(limit, L'\0');
        DWORD bytes = 0;
        if (!ReadFile(pipe_, message.data(), static_cast<DWORD>(limit * sizeof(wchar_t)), &bytes, &operation_))
            bytes = finish(GetLastError());
        message.resize(bytes / sizeof(wchar_t));
        if (bytes % sizeof(wchar_t) || !valid_text(message))  fail("Invalid instance message", ERROR_INVALID_DATA);
        return message;
    }

private:
    DWORD finish(DWORD error) {
        if (error != ERROR_IO_PENDING)  fail("Instance pipe operation", error);
        const auto now = GetTickCount64();
        const HANDLE events[]{done_.get(), stop_};
        const auto result = WaitForMultipleObjects(stop_ ? 2 : 1, events, FALSE,
            now < deadline_ ? static_cast<DWORD>(deadline_ - now) : 0);
        DWORD bytes = 0;
        if (result != WAIT_OBJECT_0) {
            const auto code = result == WAIT_TIMEOUT ? ERROR_TIMEOUT :
                result == WAIT_FAILED ? GetLastError() : ERROR_CANCELLED;
            CancelIoEx(pipe_, &operation_);
            GetOverlappedResult(pipe_, &operation_, &bytes, TRUE);
            fail("Instance pipe wait", code);
        }
        if (!GetOverlappedResult(pipe_, &operation_, &bytes, FALSE))  fail("Complete instance pipe operation");
        return bytes;
    }

    HANDLE pipe_;
    ULONGLONG deadline_;
    HANDLE stop_;
    jmd::OwnedHandle done_ = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED operation_{};
};

void check_window(HWND window, DWORD expected) {
    DWORD actual = 0;
    if (!GetWindowThreadProcessId(window, &actual) || actual != expected)
        fail("Launcher window no longer belongs to the selected process", ERROR_INVALID_WINDOW_HANDLE);
}

void check_controller(HANDLE pipe, DWORD expected) {
    ULONG actual = 0, session = 0;
    DWORD ours = 0;
    if (!GetNamedPipeServerProcessId(pipe, &actual) || actual != expected ||
        !GetNamedPipeServerSessionId(pipe, &session) || !ProcessIdToSessionId(GetCurrentProcessId(), &ours) ||
        session != ours)  fail("Unexpected instance controller", ERROR_ACCESS_DENIED);

    const auto process = jmd::hold(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, actual));
    HANDLE raw = nullptr;
    if (!process || !OpenProcessToken(process.get(), TOKEN_QUERY, &raw))  fail("Inspect instance controller");
    const auto token = jmd::hold(raw);
    // A PID or invitation alone grants no access. Require the same logon,
    // including user identity, and reject lower-integrity controllers.
    struct Identity {
        TOKEN_STATISTICS stats;
        struct { TOKEN_USER user; std::byte sid[SECURITY_MAX_SID_SIZE]; } owner;
        struct { TOKEN_MANDATORY_LABEL label; std::byte sid[SECURITY_MAX_SID_SIZE]; } level;
        explicit Identity(HANDLE handle) {
            DWORD size = 0;
            if (!GetTokenInformation(handle, TokenStatistics, &stats, sizeof(stats), &size) ||
                !GetTokenInformation(handle, TokenUser, &owner, sizeof(owner), &size) ||
                !GetTokenInformation(handle, TokenIntegrityLevel, &level, sizeof(level), &size))
                fail("Inspect instance controller token");
        }
        DWORD integrity() const {
            const auto sid = level.label.Label.Sid;
            return *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        }
    };
    const Identity self(GetCurrentProcessToken()), peer(token.get());
    if (!EqualSid(self.owner.user.User.Sid, peer.owner.user.User.Sid) ||
        self.stats.AuthenticationId.LowPart != peer.stats.AuthenticationId.LowPart ||
        self.stats.AuthenticationId.HighPart != peer.stats.AuthenticationId.HighPart ||
        peer.integrity() < self.integrity())  fail("Unexpected instance controller identity", ERROR_ACCESS_DENIED);
}

} // namespace

InstanceConnection::InstanceConnection(HWND window, DWORD process_id, DWORD timeout_ms)
    : deadline_(GetTickCount64() + timeout_ms) {
    if (!process_id || !timeout_ms || timeout_ms > lifetime_ms)  throw std::invalid_argument("Invalid instance request.");
    process_ = jmd::hold(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id));
    if (!process_)  fail("Pin running Launcher");
    check_window(window, process_id);
    static std::atomic<DWORD> next{1};
    auto request = next.fetch_add(1, std::memory_order_relaxed);
    if (!request)  request = next.fetch_add(1, std::memory_order_relaxed);
    const auto controller = GetCurrentProcessId();
    pipe_ = jmd::Pipewright(label(controller, process_id, request)).listen();
    if (!PostMessageW(window, invitation(), controller, request))  fail("Invite running Launcher");
    Transfer(pipe_.get(), deadline_, process_.get()).connect();
    ULONG peer = 0;
    if (!GetNamedPipeClientProcessId(pipe_.get(), &peer) || peer != process_id)
        fail("Unexpected pipe client", ERROR_ACCESS_DENIED);
    check_window(window, process_id);
}

std::wstring InstanceConnection::exchange(std::wstring_view request, std::wstring_view prefix) {
    if (GetTickCount64() >= deadline_)  fail("Instance pipe expired", ERROR_TIMEOUT);
    Transfer(pipe_.get(), deadline_, process_.get()).write(request);
    auto reply = Transfer(pipe_.get(), deadline_, process_.get()).read(record_limit);
    if (!reply.starts_with(prefix))  fail("Unexpected instance reply", ERROR_INVALID_DATA);
    reply.erase(0, prefix.size());
    return reply;
}

std::wstring InstanceConnection::restart_arguments() {
    auto result = exchange(get_arguments, arguments_header);
    if (result.size() > text_limit)  fail("Restart arguments too long", ERROR_INVALID_DATA);
    return result;
}

InstanceProfile InstanceConnection::profile() {
    auto reply = exchange(get_profile, profile_header);
    const auto field = reply.find(source_label);
    if (field == reply.npos)  fail("Missing profile source", ERROR_INVALID_DATA);
    const std::wstring_view status(reply.data(), field);
    if (status != L"yes" && status != L"no")  fail("Invalid profile status", ERROR_INVALID_DATA);
    const bool recovered = status == L"yes";
    reply.erase(0, field + source_label.size());
    if (reply.empty() || reply.size() > 32767 || reply.find_first_of(L"\r\n") != reply.npos)
        fail("Invalid profile path", ERROR_INVALID_DATA);
    return {std::move(reply), recovered};
}

void InstanceConnection::shutdown() {
    if (!exchange(shutdown_request, closing).empty())  fail("Invalid shutdown reply", ERROR_INVALID_DATA);
}

struct InstanceService::State {
    const UINT message = invitation();
    const HWND window;
    const std::wstring arguments;
    const InstanceProfile profile;
    const jmd::OwnedHandle stop = jmd::hold(CreateEventW(nullptr, TRUE, FALSE, nullptr));

    // Stop all I/O before joining. Jobs are destroyed first so their references
    // to this immutable snapshot and to the stop event remain valid.
    struct Job {
        std::atomic<bool> busy = false;
        std::jthread worker;
    };
    Job jobs[4];

    State(HWND dock, std::wstring text, InstanceProfile info)
        : window(dock), arguments(std::move(text)), profile(std::move(info)) {
        if (!stop)  fail("Create instance shutdown event");
        if (arguments.size() > text_limit || (!arguments.empty() && !valid_text(arguments)) ||
                profile.path.size() > 32767 || !valid_text(profile.path) || profile.path.find_first_of(L"\r\n") != profile.path.npos)
            throw std::invalid_argument("Invalid Launcher instance information.");
    }

    ~State() { SetEvent(stop.get()); }

    void serve(DWORD controller, DWORD request) const {
        const auto deadline = GetTickCount64() + lifetime_ms;
        jmd::Pipewright endpoint(label(controller, GetCurrentProcessId(), request));
        endpoint.Alice.inherit(false).overlapped(true);
        const auto pipe = endpoint.connect();
        check_controller(pipe.get(), controller);
        const auto transfer = [&] { return Transfer(pipe.get(), deadline, stop.get()); };
        while (GetTickCount64() < deadline && WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT) {
            const auto command = transfer().read(64);
            if (command == get_arguments) {
                transfer().write(std::format(L"{}{}", arguments_header, arguments));
            } else if (command == get_profile) {
                transfer().write(std::format(L"{}{}{}{}", profile_header, profile.recovered ? L"yes" : L"no",
                                             source_label, profile.path));
            } else if (command == shutdown_request) {
                // WM_DESTROY joins this worker before destroying its state.
                // Only acknowledge a request that made it onto the UI queue.
                const bool queued = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE;
                transfer().write(queued ? closing : L"refused"sv);
                return;
            } else {
                transfer().write(L"unsupported");
                return;
            }
        }
    }
};

InstanceService::InstanceService(HWND window, std::wstring arguments, InstanceProfile profile)
    : state_(std::make_unique<State>(window, std::move(arguments), std::move(profile))) {}

InstanceService::~InstanceService() = default;

const std::wstring& InstanceService::restart_arguments() const noexcept { return state_->arguments; }

bool InstanceService::handle(UINT message, WPARAM controller, LPARAM request) noexcept {
    if (message != state_->message)  return false;
    if (!controller || !request)  return true;
    for (auto& job : state_->jobs) {
        if (job.busy.exchange(true))  continue;
        try {
            job.worker = std::jthread([state = state_.get(), &job, controller, request] {
                try { state->serve(static_cast<DWORD>(controller), static_cast<DWORD>(request)); }
                catch (...) {} // A vanished or untrusted caller cannot affect the UI.
                job.busy = false;
            });
        } catch (...) {
            job.busy = false;
        }
        break;
    }
    return true;
}

} // namespace launcher
