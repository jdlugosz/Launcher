// Launcher - src/about.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.about;
#else
#include <cstddef>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <jmd/about.hpp>
#endif

#include "launcher/about.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher_resource.h"

namespace launcher {
namespace {

std::wstring query_text(const std::vector<std::byte>& bytes, std::wstring_view field)
{
    const auto query = L"\\StringFileInfo\\040904b0\\" + std::wstring(field);
    void* value = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(bytes.data(), query.c_str(), &value, &length) || !value || length == 0) { return {}; }
    const auto* text = static_cast<const wchar_t*>(value);
    std::size_t used = 0;
    while (used < length && text[used] != L'\0') { ++used; }
    return {text, used};
}

} // namespace

BuildInfo read_build_info(const std::filesystem::path& executable)
{
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(executable.c_str(), &ignored);
    if (size == 0) { throw std::runtime_error("Cannot read the executable version resource."); }
    std::vector<std::byte> bytes(size);
    void* value = nullptr;
    UINT length = 0;
    if (!GetFileVersionInfoW(executable.c_str(), 0, size, bytes.data()) ||
            !VerQueryValueW(bytes.data(), L"\\", &value, &length) || !value || length < sizeof(VS_FIXEDFILEINFO)) {
        throw std::runtime_error("Cannot read the executable version resource.");
    }
    const auto& fixed = *std::start_lifetime_as<VS_FIXEDFILEINFO>(value);
    if (fixed.dwSignature != VS_FFI_SIGNATURE) { throw std::runtime_error("Invalid executable version resource."); }
    BuildInfo info;
    info.version = query_text(bytes, L"ProductVersion");
    if (info.version.empty()) {
        info.version = std::format(L"{}.{}.{}.{}", HIWORD(fixed.dwProductVersionMS), LOWORD(fixed.dwProductVersionMS),
            HIWORD(fixed.dwProductVersionLS), LOWORD(fixed.dwProductVersionLS));
    }
    info.file_version = std::format(L"{}.{}.{}.{}", HIWORD(fixed.dwFileVersionMS), LOWORD(fixed.dwFileVersionMS),
        HIWORD(fixed.dwFileVersionLS), LOWORD(fixed.dwFileVersionLS));
    info.built = query_text(bytes, L"BuildDateTime");
    info.configuration = query_text(bytes, L"BuildConfiguration");
    info.commit = query_text(bytes, L"CommitId");
    info.git_version = query_text(bytes, L"GitVersion");
    info.source_state = query_text(bytes, L"SourceState");
    info.release_status = query_text(bytes, L"ReleaseStatus");
    info.instrumentation = query_text(bytes, L"SpecialBuild");
    const auto flags = fixed.dwFileFlags & fixed.dwFileFlagsMask;
    info.debug = (flags & VS_FF_DEBUG) != 0;
    info.prerelease = (flags & VS_FF_PRERELEASE) != 0;
    info.special = (flags & VS_FF_SPECIALBUILD) != 0;
    return info;
}

const BuildInfo& current_build_info()
{
    static const auto info = read_build_info(jmd::module_filename());
    return info;
}

std::wstring build_details(const BuildInfo& info, bool include_full_commit)
{
    auto configuration = info.configuration.empty() ? L"Unknown" : info.configuration;
    if (info.debug && configuration.find(L"Debug") == std::wstring::npos) { configuration += L" (Debug)"; }
    auto details = L"Build: " + configuration + L" · x64\r\n";
    details += L"File version: " + info.file_version + L"\r\n";
    if (info.special || !info.instrumentation.empty()) {
        details += L"Instrumentation: " + (info.instrumentation.empty() ? L"Special build" : info.instrumentation) + L"\r\n";
    }
    details += L"Built: " + (info.built.empty() ? L"Unavailable" : info.built) + L"\r\n";
    details += L"Git: " + (info.git_version.empty() ? L"Unavailable" : info.git_version) + L"\r\n";
    if (include_full_commit) {
        details += L"Commit: " + (info.commit.empty() ? L"Unavailable" : info.commit) + L"\r\n";
    }
    details += L"Source: " + (info.source_state.empty() ? L"Unavailable" : info.source_state);
    return details;
}

INT_PTR show_about(HWND owner, const BuildInfo& info, const std::function<void(HWND)>& initialized,
    const std::function<bool(HWND)>& check_now, std::wstring_view update_status, std::wstring_view installation_status)
{
    auto subtitle = info.release_status;
    if (!installation_status.empty()) {
        if (!subtitle.empty()) { subtitle += L"\r\n"; }
        subtitle += installation_status;
    }
    const jmd::AboutTemplate layout{
        .resource = MAKEINTRESOURCEW(IDD_ABOUT),
        .heading = IDC_ABOUT_VERSION,
        .subtitle = IDC_ABOUT_STATUS,
        .details = IDC_ABOUT_DETAILS,
        .update_status = IDC_ABOUT_UPDATE_STATUS,
        .copy = IDC_ABOUT_COPY,
        .check_now = IDC_ABOUT_CHECK_NOW,
        .center_on_owner_monitor = true,
    };
    jmd::AboutContent content;
    content.product_name = L"Launcher";
    content.heading = content.product_name + L" " + info.version;
    content.subtitle = std::move(subtitle);
    content.details = build_details(info);
    content.update_status = update_status;
    if (initialized) { content.initialized = std::cref(initialized); }
    if (check_now) { content.check_now = std::cref(check_now); }
    content.copy_text = [&] { return content.heading + L"\r\n" + info.release_status + L"\r\n\r\n" + build_details(info, true); };
    return jmd::show_about(owner, GetModuleHandleW(nullptr), layout, content);
}

} // namespace launcher
