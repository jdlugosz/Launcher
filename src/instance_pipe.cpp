// Launcher - src/instance_pipe.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.pipe.service;
#else
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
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

constexpr auto get_arguments = u8"get-restart-arguments"sv;
constexpr auto get_profile = u8"get-profile"sv;
constexpr auto reveal_request = u8"reveal"sv;
constexpr auto revealing = u8"revealing"sv;
constexpr auto close_request = u8"close"sv;
constexpr auto closed = u8"closed"sv;
constexpr auto shutdown_request = u8"shutdown"sv;
constexpr auto closing = u8"closing"sv;
constexpr auto arguments_header = u8"restart-arguments\narguments: "sv;
constexpr auto profile_header = u8"profile\nrecovered: no\nsource: "sv;
constexpr auto recovered_header = u8"profile\nrecovered: yes\nsource: "sv;

constexpr auto command_limit = 64uz;
constexpr auto arguments_limit = 32766uz;
constexpr auto path_limit = 32767uz;
// One UTF-16 unit expands to at most three bytes, a pair to four.
constexpr auto record_limit = 3 * path_limit + 128;
constexpr DWORD lifetime_ms = 30000;

[[noreturn]] void fail(const char* action, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), action);
}

// Build the two immutable replies once. Validate while transcoding, before
// the service can publish any part of an invalid Windows string.
std::u8string make_reply(std::u8string_view header, std::wstring_view text, std::size_t limit) {
    if (text.size() > limit)  throw std::invalid_argument("Launcher instance text too long.");
    std::u8string reply(header);
    reply.reserve(header.size() + text.size());
    std::ranges::transform(text | jmd::decode_utf16, jmd::encode_utf8(std::back_inserter(reply)), [](char32_t c) {
        if (!c || jmd::is_decode_error(c))  throw std::invalid_argument("Invalid Launcher instance text.");
        return c;
    });
    return reply;
}

std::wstring read_field(std::u8string_view reply, std::u8string_view header, std::size_t limit) {
    if (!reply.starts_with(header))  fail("Unexpected instance reply", ERROR_INVALID_DATA);
    reply.remove_prefix(header.size());
    std::wstring text;
    auto out = jmd::encode_utf16(std::back_inserter(text));
    for (const auto c : reply | jmd::decode_utf8) {
        if (!c || jmd::is_decode_error(c))  fail("Invalid instance text", ERROR_INVALID_DATA);
        *out++ = c;
        if (text.size() > limit)  fail("Instance text too long", ERROR_INVALID_DATA);
    }
    return text;
}

bool valid_command(std::span<const std::byte> bytes) {
    const auto units = bytes | std::views::transform([](std::byte b) { return std::to_integer<char8_t>(b); });
    if (units.empty() || std::ranges::starts_with(units, u8"\ufeff"sv))  return false;
    return std::ranges::none_of(units | jmd::decode_utf8, [](char32_t c) { return !c || jmd::is_decode_error(c); });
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

std::u8string InstanceConnection::exchange(std::u8string_view request, std::size_t reply_limit) {
    if (!pipe_)  fail("Instance connection closed", ERROR_INVALID_HANDLE);
    if (GetTickCount64() >= deadline_)  fail("Instance pipe expired", ERROR_TIMEOUT);
    const auto bytes = std::as_bytes(std::span(request));
    if (jmd::write_async(pipe_.get(), bytes).get(deadline_, process_.get()) != bytes.size())
        fail("Incomplete instance pipe write", ERROR_WRITE_FAULT);
    std::u8string reply(reply_limit, u8'\0');
    auto read = jmd::read_async(pipe_.get(), std::as_writable_bytes(std::span(reply)));
    reply.resize(read.get(deadline_, process_.get()));
    return reply;
}

std::wstring InstanceConnection::restart_arguments() {
    return read_field(exchange(get_arguments, record_limit), arguments_header, arguments_limit);
}

InstanceProfile InstanceConnection::profile() {
    const auto reply = exchange(get_profile, record_limit);
    const bool recovered = reply.starts_with(recovered_header);
    auto path = read_field(reply, recovered ? recovered_header : profile_header, path_limit);
    if (path.empty() || path.find_first_of(L"\r\n") != path.npos)  fail("Invalid profile path", ERROR_INVALID_DATA);
    return {std::move(path), recovered};
}

void InstanceConnection::reveal() {
    if (exchange(reveal_request, revealing.size()) != revealing)  fail("Invalid reveal reply", ERROR_INVALID_DATA);
}

void InstanceConnection::finish(std::u8string_view request, std::u8string_view reply) {
    // Transfer ownership before exchanging so even a failed final reply
    // releases both handles and leaves this connection inert.
    auto connection = std::move(*this);
    if (connection.exchange(request, reply.size()) != reply)  fail("Invalid final instance reply", ERROR_INVALID_DATA);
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
    const std::u8string arguments_reply;
    const std::u8string profile_reply;
    // The worker must join before the loop or the snapshot it reads is destroyed.
    jmd::PipeService service{command_limit, 4};
    std::jthread worker;

    State(HWND dock, std::wstring text, const InstanceProfile& profile)
        : window(dock), arguments(std::move(text)),
          arguments_reply(make_reply(arguments_header, arguments, arguments_limit)),
          profile_reply(make_reply(profile.recovered ? recovered_header : profile_header, profile.path, path_limit)) {
        if (profile.path.empty() || profile.path.find_first_of(L"\r\n") != profile.path.npos)
            throw std::invalid_argument("Invalid Launcher profile path.");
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
        // Exact matches are already valid UTF-8. Only unknown commands
        // need decoding to distinguish unsupported text from malformed input.
        const auto matches = [&](std::u8string_view command) {
            return std::ranges::equal(request.bytes, std::as_bytes(std::span(command)));
        };
        if (matches(get_arguments)) {
            request.reply(arguments_reply);
        } else if (matches(get_profile)) {
            request.reply(profile_reply);
        } else if (matches(reveal_request)) {
            const bool queued = PostMessageW(window, app::kInstanceRevealMessage, 0, 0) != FALSE;
            request.reply(queued ? revealing : u8"refused"sv);
        } else if (matches(close_request)) {
            request.reply(closed);
            request.close();
        } else if (matches(shutdown_request)) {
            const bool queued = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE;
            request.reply(queued ? closing : u8"refused"sv);
            request.close();
        } else {
            if (valid_command(request.bytes))  request.reply(u8"unsupported"sv);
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
    : state_(std::make_unique<State>(window, std::move(arguments), profile)) {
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
