// Launcher - src/updater_settings.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>
#include <optional>
#include <string>

namespace launcher::updater_settings {

inline constexpr wchar_t updater_settings_key[] = L"Software\\Długosz\\Updater";
inline constexpr wchar_t launcher_update_state[] = L"Software\\Długosz\\Updater\\launcher";

inline std::wstring registry_string(HKEY root, const wchar_t* key, const wchar_t* name) {
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
    DWORD bytes = 0;
    if (RegGetValueW(root, key, name, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
            bytes < sizeof(wchar_t) || bytes > 65536 || bytes % sizeof(wchar_t) != 0) {
        return {};
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, key, name, flags, nullptr, value.data(), &bytes) != ERROR_SUCCESS ||
            bytes < sizeof(wchar_t) || bytes % sizeof(wchar_t) != 0) {
        return {};
    }
    value.resize(bytes / sizeof(wchar_t));
    if (value.back() != L'\0') { return {}; }
    value.pop_back();
    return value.find(L'\0') == value.npos ? value : std::wstring{};
}

inline std::optional<DWORD> registry_dword(HKEY root, const wchar_t* key, const wchar_t* name) noexcept {
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    constexpr DWORD flags = RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY;
    if (RegGetValueW(root, key, name, flags, nullptr, &value, &bytes) == ERROR_SUCCESS) { return value; }
    return std::nullopt;
}

inline bool automatic_checks_enabled(HKEY user) {
    auto track = registry_string(user, launcher_update_state, L"Track");
    if (track.empty()) { track = registry_string(user, updater_settings_key, L"Track"); }
    if (track.empty()) { track = L"release"; }

    // Match the Client's track-specific, suite-wide, then user-wide lookup.
    // Hex keeps case-sensitive track labels distinct in the registry.
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring track_cadence = L"CadenceDays.";
    for (const auto character : track) {
        if (character > 127) { return false; }
        track_cadence += hex[character >> 4];
        track_cadence += hex[character & 0xF];
    }
    if (const auto days = registry_dword(user, launcher_update_state, track_cadence.c_str())) { return *days != 0; }
    if (const auto days = registry_dword(user, launcher_update_state, L"CadenceDays")) { return *days != 0; }
    return registry_dword(user, updater_settings_key, L"CadenceDays").value_or(1) != 0;
}

inline bool claim_bootstrap_offer(HKEY user, bool machine_scope) noexcept {
    const auto path = machine_scope
        ? L"Software\\Długosz\\Updater\\launcher\\BootstrapOffered.AllUsers"
        : L"Software\\Długosz\\Updater\\launcher\\BootstrapOffered.JustMe";
    HKEY key = nullptr;
    DWORD disposition = 0;
    // Creating a key atomically lets only one Launcher instance show the offer.
    if (RegCreateKeyExW(user, path, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, nullptr, &key, &disposition) != ERROR_SUCCESS) { return false; }
    RegCloseKey(key);
    return disposition == REG_CREATED_NEW_KEY;
}

} // namespace launcher::updater_settings
