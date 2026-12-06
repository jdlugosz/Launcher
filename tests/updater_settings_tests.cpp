// Launcher (testing) - tests/updater_settings_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "../src/updater_settings.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace {

using namespace launcher::updater_settings;

class TestRegistry final {
public:
    TestRegistry() {
        GUID id{};
        REQUIRE(SUCCEEDED(CoCreateGuid(&id)));
        wchar_t name[39]{};
        REQUIRE(StringFromGUID2(id, name, 39) > 0);
        path_ = L"Software\\LauncherTests-" + std::wstring(name);
        DWORD disposition = 0;
        HKEY key = nullptr;
        REQUIRE(RegCreateKeyExW(HKEY_CURRENT_USER, path_.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_READ | KEY_WRITE, nullptr, &key, &disposition) == ERROR_SUCCESS);
        if (disposition != REG_CREATED_NEW_KEY) { RegCloseKey(key); }
        REQUIRE(disposition == REG_CREATED_NEW_KEY);
        key_ = key;
    }

    ~TestRegistry() {
        RegCloseKey(key_);
        RegDeleteTreeW(HKEY_CURRENT_USER, path_.c_str());
    }

    HKEY key() const noexcept { return key_; }

    void cadence(const wchar_t* path, const wchar_t* name, DWORD days) const {
        REQUIRE(RegSetKeyValueW(key_, path, name, REG_DWORD, &days, sizeof(days)) == ERROR_SUCCESS);
    }

    void track(const wchar_t* path, const wchar_t* label) const {
        const auto bytes = static_cast<DWORD>((std::wstring_view(label).size() + 1) * sizeof(wchar_t));
        REQUIRE(RegSetKeyValueW(key_, path, L"Track", REG_SZ, label, bytes) == ERROR_SUCCESS);
    }

private:
    std::wstring path_;
    HKEY key_ = nullptr;
};

} // namespace

TEST_CASE("Updater setup is offered once per install scope", "[updater-bootstrap]") {
    const TestRegistry registry;
    CHECK(claim_bootstrap_offer(registry.key(), true));
    CHECK_FALSE(claim_bootstrap_offer(registry.key(), true));
    CHECK(claim_bootstrap_offer(registry.key(), false));
    CHECK_FALSE(claim_bootstrap_offer(registry.key(), false));
    CHECK(claim_bootstrap_offer(registry.key(), true, true));
    CHECK_FALSE(claim_bootstrap_offer(registry.key(), true, true));
    CHECK(claim_bootstrap_offer(registry.key(), false, true));
    CHECK_FALSE(claim_bootstrap_offer(registry.key(), false, true));
}

TEST_CASE("Updater setup respects the effective automatic check cadence", "[updater-bootstrap]") {
    const TestRegistry registry;
    CHECK(automatic_checks_enabled(registry.key()));

    registry.cadence(updater_settings_key, L"CadenceDays", 0);
    CHECK_FALSE(automatic_checks_enabled(registry.key()));
    registry.cadence(launcher_update_state, L"CadenceDays", 30);
    CHECK(automatic_checks_enabled(registry.key()));

    registry.cadence(launcher_update_state, L"CadenceDays.72656C65617365", 0); // release
    CHECK_FALSE(automatic_checks_enabled(registry.key()));
    registry.track(updater_settings_key, L"beta");
    CHECK(automatic_checks_enabled(registry.key()));
    registry.cadence(launcher_update_state, L"CadenceDays.62657461", 0); // beta
    CHECK_FALSE(automatic_checks_enabled(registry.key()));
    registry.track(launcher_update_state, L"Beta");
    CHECK(automatic_checks_enabled(registry.key()));
}

TEST_CASE("Updater observes publisher state after migrating legacy preferences", "[updater-bootstrap]") {
    const TestRegistry registry;
    registry.cadence(legacy_launcher_update_state, L"CadenceDays", 0);
    CHECK_FALSE(automatic_checks_enabled(registry.key()));
    registry.cadence(launcher_update_state, migration_value, 1);
    CHECK(automatic_checks_enabled(registry.key()));

    HKEY watcher = nullptr;
    REQUIRE(RegOpenKeyExW(registry.key(), launcher_update_state, 0, KEY_NOTIFY | KEY_WOW64_64KEY, &watcher) == ERROR_SUCCESS);
    const HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    REQUIRE(changed != nullptr);
    CHECK(RegNotifyChangeKeyValue(watcher, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed, TRUE) == ERROR_SUCCESS);
    registry.cadence(launcher_update_state, L"LastSuccessfulAutomaticCheckDay", 20);
    CHECK(WaitForSingleObject(changed, 1000) == WAIT_OBJECT_0);
    CHECK(launcher_state_dword(registry.key(), L"LastSuccessfulAutomaticCheckDay") == DWORD{20});
    RegCloseKey(watcher);
    CloseHandle(changed);
}
