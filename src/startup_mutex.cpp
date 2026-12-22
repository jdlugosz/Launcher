// Launcher - src/startup_mutex.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#include <sddl.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#endif

#include "startup_mutex.hpp"
#include "file_access.hpp"

#include "launcher/jmd_files.hpp"

namespace launcher {
namespace {

struct LocalDelete final {
    void operator()(void* value) const noexcept { LocalFree(value); }
};
using LocalMemory = std::unique_ptr<void, LocalDelete>;

std::wstring user_sid()
{
    HANDLE raw_token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token)) { throw jmd::last_error("Read Launcher user"); }
    const auto token = jmd::hold(raw_token);
    DWORD bytes = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
    if (bytes < sizeof(TOKEN_USER)) { throw jmd::last_error("Read Launcher user size"); }
    std::vector<std::byte> data(bytes);
    if (!GetTokenInformation(token.get(), TokenUser, data.data(), bytes, &bytes)) { throw jmd::last_error("Read Launcher SID"); }
    TOKEN_USER user{};
    std::memcpy(&user, data.data(), sizeof(user));
    PWSTR sid_text = nullptr;
    if (!ConvertSidToStringSidW(user.User.Sid, &sid_text)) { throw jmd::last_error("Format Launcher SID"); }
    const LocalMemory sid(sid_text);
    return sid_text;
}

std::wstring normalized_directory(const std::filesystem::path& installation)
{
    // Canonicalize drive casing, short paths and junctions before deriving an
    // object name. Keep the name independent of the executable's build number.
    auto path = std::filesystem::canonical(installation).wstring();
    const int length = static_cast<int>(path.size());
    const int needed = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), length,
        nullptr, 0, nullptr, nullptr, 0);
    if (!needed) { throw jmd::last_error("Normalize Launcher installation directory"); }
    std::wstring normalized(static_cast<std::size_t>(needed), L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), length,
            normalized.data(), needed, nullptr, nullptr, 0)) {
        throw jmd::last_error("Normalize Launcher installation directory");
    }
    return normalized;
}

LocalMemory drawer_security(const std::wstring& sid)
{
    const std::wstring permissions = L"D:P(A;;GA;;;" + sid + L")";
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(permissions.c_str(), SDDL_REVISION_1, &raw, nullptr))
        throw jmd::last_error("Create Launcher startup security descriptor");
    return LocalMemory(raw);
}

bool acquire(HANDLE mutex, DWORD timeout)
{
    switch (WaitForSingleObject(mutex, timeout)) {
    case WAIT_OBJECT_0:
    case WAIT_ABANDONED: return true;
    case WAIT_TIMEOUT: return false;
    default: throw jmd::last_error("Wait for Launcher startup");
    }
}

} // namespace

StartupMutex::StartupMutex(const std::filesystem::path& installation)
{
    const auto sid = user_sid();
    // The window property must stay discoverable across changes to Updater
    // settings. Hash both variable-length inputs to stay below MAX_PATH.
    const auto scope = file_access::path_key(sid + L"|" + normalized_directory(installation));
    name_ = std::format(L"Local\\{}-Launcher", scope);
    const auto security = drawer_security(sid);
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security.get(), FALSE};
    mutex_ = jmd::hold(CreateMutexExW(&attributes, name_.c_str(), 0, SYNCHRONIZE | MUTEX_MODIFY_STATE));
    if (!mutex_)  throw jmd::last_error("Open Launcher startup mutex");
    // WAIT_ABANDONED also grants ownership. Always rediscover from scratch.
    if (!acquire(mutex_.get(), 15000))  throw std::runtime_error("Another Launcher is still starting.");
}

} // namespace launcher
