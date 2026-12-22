// Launcher - src/instance_pipe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe.service;
#else
#include <cstddef>
#include <cstring>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <jmd/pipe.service.hpp>
#endif

#include "launcher/instance_pipe.hpp"
#include "launcher/jmd_text.hpp"
#include "window_messages.hpp"

namespace launcher {
namespace {
using namespace std::literals;

constexpr auto get_arguments = L"get-restart-arguments"sv;
constexpr auto get_profile = L"get-profile"sv;
constexpr auto reveal_request = L"reveal"sv;
constexpr auto revealing = L"revealing"sv;
constexpr auto close_request = L"close"sv;
constexpr auto closed = L"closed"sv;
constexpr auto shutdown_request = L"shutdown"sv;
constexpr auto arguments_header = L"restart-arguments\narguments: "sv;
constexpr auto profile_header = L"profile\nrecovered: "sv;
constexpr auto source_label = L"\nsource: "sv;
constexpr auto closing = L"closing"sv;
constexpr auto command_limit = 64uz;
constexpr auto text_limit = 32766uz;
constexpr auto record_limit = text_limit + 128;
constexpr DWORD lifetime_ms = 30000;

[[noreturn]] void fail(const char* action, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), action);
}

UINT invitation() {
    static const UINT message = [] {
        const auto id = RegisterWindowMessageW(instance_invitation);
        if (!id)  fail("Register Launcher connection message");
        return id;
    }();
    return message;
}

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
    jmd::Pipewright factory(L"Launcher");
    const auto invite = factory.listen(process_id);
    if (!PostMessageW(window, invitation(), invite.server, invite.serial))  fail("Invite running Launcher");
    pipe_ = factory.wait_for_Alice(deadline_, process_.get());
    ULONG peer = 0;
    if (!GetNamedPipeClientProcessId(pipe_.get(), &peer) || peer != process_id)
        fail("Unexpected pipe client", ERROR_ACCESS_DENIED);
    check_window(window, process_id);
}

std::wstring InstanceConnection::exchange(std::wstring_view request, std::wstring_view prefix) {
    if (!pipe_)  fail("Instance connection closed", ERROR_INVALID_HANDLE);
    if (GetTickCount64() >= deadline_)  fail("Instance pipe expired", ERROR_TIMEOUT);
    const auto bytes = std::as_bytes(std::span(request));
    if (jmd::write_async(pipe_.get(), bytes).get(deadline_, process_.get()) != bytes.size())
        fail("Incomplete instance pipe write", ERROR_WRITE_FAULT);
    std::wstring reply(record_limit, L'\0');
    auto read = jmd::read_async(pipe_.get(), std::as_writable_bytes(std::span(reply)));
    const auto size = read.get(deadline_, process_.get());
    reply.resize(size / sizeof(wchar_t));
    if (reply.empty() || size % sizeof(wchar_t) || !jmd::valid_utf16_without_nul(reply))
        fail("Invalid instance message", ERROR_INVALID_DATA);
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

void InstanceConnection::reveal() {
    if (!exchange(reveal_request, revealing).empty())  fail("Invalid reveal reply", ERROR_INVALID_DATA);
}

void InstanceConnection::finish(std::wstring_view request, std::wstring_view reply) {
    // Transfer ownership before exchanging so even a failed final reply
    // releases both handles and leaves this connection inert.
    auto connection = std::move(*this);
    if (!connection.exchange(request, reply).empty())  fail("Invalid final instance reply", ERROR_INVALID_DATA);
}

void InstanceConnection::close() {
    if (pipe_)  finish(close_request, closed);
}

void InstanceConnection::shutdown() {
    finish(shutdown_request, closing);
}

struct InstanceService::State {
    const HWND window;
    const std::wstring arguments;
    const InstanceProfile profile;
    // The worker must join before the loop or the snapshot it reads is destroyed.
    jmd::PipeService service{command_limit * sizeof(wchar_t), 4};
    std::jthread worker;

    State(HWND dock, std::wstring text, InstanceProfile info)
        : window(dock), arguments(std::move(text)), profile(std::move(info)) {
        if (arguments.size() > text_limit || !jmd::valid_utf16_without_nul(arguments) ||
                profile.path.empty() || profile.path.size() > 32767 || !jmd::valid_utf16_without_nul(profile.path) ||
                profile.path.find_first_of(L"\r\n") != profile.path.npos)
            throw std::invalid_argument("Invalid Launcher instance information.");
    }

    ~State() { service.stop(); }

    static jmd::OwnedHandle open_controller(jmd::PipeInvitation invite) {
        jmd::Pipewright factory(L"Launcher");
        factory.Alice.inherit(false).overlapped(true);
        auto pipe = factory.open_Alice(invite);
        check_controller(pipe.get(), invite.server);
        return pipe;
    }

    void respond(jmd::PipeService::Message& request) const {
        const auto bytes = request.bytes;
        wchar_t buffer[command_limit];
        if (bytes.empty() || bytes.size() > sizeof(buffer) || bytes.size() % sizeof(wchar_t))  return request.close();
        std::memcpy(buffer, bytes.data(), bytes.size());
        const std::wstring_view command(buffer, bytes.size() / sizeof(wchar_t));
        if (!jmd::valid_utf16_without_nul(command))  return request.close();

        if (command == get_arguments) {
            request.reply(std::format(L"{}{}", arguments_header, arguments));
        } else if (command == get_profile) {
            request.reply(std::format(L"{}{}{}{}", profile_header, profile.recovered ? L"yes" : L"no",
                                      source_label, profile.path));
        } else if (command == reveal_request) {
            const bool queued = PostMessageW(window, app::kInstanceRevealMessage, 0, 0) != FALSE;
            request.reply(queued ? revealing : L"refused"sv);
        } else if (command == close_request) {
            request.reply(closed);
            request.close();
        } else if (command == shutdown_request) {
            const bool queued = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE;
            request.reply(queued ? closing : L"refused"sv);
            request.close();
        } else {
            request.reply(L"unsupported"sv);
            request.close();
        }
    }

    void run() noexcept try {
        service.run([this](jmd::PipeService::Message& request) {
            try { respond(request); }
            catch (...) { request.close(); }
        });
    } catch (...) {
        OutputDebugStringW(L"Launcher instance service stopped unexpectedly.\n");
    }

    void invite(jmd::PipeInvitation peer) {
        if (!peer.server || !peer.serial)  return;
        if (!worker.joinable())  worker = std::jthread([this] { run(); });
        // A full service ignores excess invitations. The caller has a deadline.
        (void)service.watch(peer.server, [peer] { return open_controller(peer); }, GetTickCount64() + lifetime_ms);
    }
};

InstanceService::InstanceService(HWND window, std::wstring arguments, InstanceProfile profile)
    : state_(std::make_unique<State>(window, std::move(arguments), std::move(profile))) {
    invitation();  // Report registration failure here, before the noexcept message handler runs.
}

InstanceService::~InstanceService() = default;

const std::wstring& InstanceService::restart_arguments() const noexcept { return state_->arguments; }

bool InstanceService::handle(UINT message, WPARAM controller, LPARAM request) noexcept {
    if (message != invitation())  return false;
    try { state_->invite({static_cast<DWORD>(controller), static_cast<DWORD>(request)}); }
    catch (...) { OutputDebugStringW(L"Launcher could not queue a pipe invitation.\n"); }
    return true;
}

} // namespace launcher
