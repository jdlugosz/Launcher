// Launcher (testing) - tools/drop-target/tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include <windows.h>
#include <shlobj.h>
#include <wrl/client.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "entry.hpp"
#include "editors.hpp"
#include "configuration.hpp"
#include "status-edit.hpp"
#include "launcher/config.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

std::string utf8(const std::wstring& value) {
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    REQUIRE(size > 0);
    std::string result(size, '\0');
    REQUIRE(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr) == size);
    return result;
}

struct OleSession {
    OleSession() { REQUIRE(SUCCEEDED(OleInitialize(nullptr))); }
    ~OleSession() { OleUninitialize(); }
};

struct ConfigurationFixture {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        (L"LauncherDropConfig-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::path program = root / "program", user = root / "user";
    ConfigurationFixture() {
        REQUIRE(std::filesystem::create_directory(root));
        REQUIRE(std::filesystem::create_directory(program));
    }
    ~ConfigurationFixture() {
        std::error_code ignored;
        for (const auto& path : {program / "Launcher.toml", program / "Launcher.default.toml", user / "Launcher.toml", program, user, root}) {
            std::filesystem::remove(path, ignored);
        }
    }
    void write(const std::filesystem::path& path, std::string_view text) {
        std::ofstream file(path, std::ios::binary);
        file << text;
        file.close();
        REQUIRE(file.good());
    }
    std::string read(const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        REQUIRE(file.good());
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }
};

} // namespace

TEST_CASE("Drop status wraps paths and scrolls without truncating long messages", "[drop-target][status]") {
    struct ParentWindow {
        HWND value = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 640, 480,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~ParentWindow() { if (value) { DestroyWindow(value); } }
    } parent;
    REQUIRE(parent.value);
    const auto font = static_cast<HFONT>(GetStockObject(ANSI_FIXED_FONT));
    const auto dc = GetDC(parent.value);
    REQUIRE(dc);
    const auto old_font = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    const auto measured = GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old_font);
    ReleaseDC(parent.value, dc);
    REQUIRE(measured);
    const auto status = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | launcher::drop::status_edit_style,
        0, 0, 22 * metrics.tmAveCharWidth, launcher::drop::status_lines * metrics.tmHeight,
        parent.value, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(status);
    SendMessageW(status, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    launcher::drop::configure_status_edit(status);
    const auto line_count = [&] { return SendMessageW(status, EM_GETLINECOUNT, 0, 0); };
    const auto first_visible = [&] { return SendMessageW(status, EM_GETFIRSTVISIBLELINE, 0, 0); };
    const auto has_scrollbar = [&] { return (GetWindowLongPtrW(status, GWL_STYLE) & WS_VSCROLL) != 0; };
    const auto set_status = [&](const wchar_t* text) {
        REQUIRE(SetWindowTextW(status, text));
        launcher::drop::fit_status_scrollbar(status);
    };

    set_status(L"First\r\nSecond\r\nThird");
    CHECK(line_count() == launcher::drop::status_lines);
    CHECK_FALSE(has_scrollbar());
    set_status(L"First\r\nSecond\r\nThird\r\nFourth");
    REQUIRE(line_count() == launcher::drop::status_lines + 1);
    CHECK(has_scrollbar());
    SendMessageW(status, WM_VSCROLL, SB_BOTTOM, 0);
    CHECK(first_visible() == 1);

    const std::wstring ordinary = L"123456789012345 wordsword here";
    set_status(ordinary.c_str());
    REQUIRE(line_count() == 2);
    const auto second_line = SendMessageW(status, EM_LINEINDEX, 1, 0);
    REQUIRE(second_line > 0);
    CHECK(ordinary[second_line - 1] == L' ');
    CHECK(first_visible() == 0);
    CHECK_FALSE(has_scrollbar());

    std::wstring path = L"\\\\?\\D:\\Directory\\";
    while (path.size() + 21 < 32767) { path += L"Subfolder-\U0001F680\\"; }
    path.resize(32767 - 13, L'x');
    path += L"Launcher.toml";
    REQUIRE(path.size() == 32767);
    const std::wstring message = L"Backed up to " + path;
    set_status(message.c_str());
    CHECK(GetWindowTextLengthW(status) == message.size());
    std::wstring actual(message.size() + 1, L'\0');
    const auto copied = GetWindowTextW(status, actual.data(), static_cast<int>(actual.size()));
    REQUIRE(copied == message.size());
    actual.resize(copied);
    CHECK(actual == message);
    REQUIRE(line_count() > launcher::drop::status_lines);
    const auto third_line = SendMessageW(status, EM_LINEINDEX, 2, 0);
    REQUIRE(third_line > 0);
    CHECK(message[third_line - 1] == L'\\');
    CHECK(has_scrollbar());
    SCROLLINFO bar{sizeof(bar), SIF_RANGE | SIF_PAGE | SIF_POS};
    REQUIRE(GetScrollInfo(status, SB_VERT, &bar));
    CHECK(bar.nMax - bar.nMin >= launcher::drop::status_lines);
    SendMessageW(status, WM_VSCROLL, SB_BOTTOM, 0);
    CHECK(first_visible() == line_count() - launcher::drop::status_lines);
    REQUIRE(GetScrollInfo(status, SB_VERT, &bar));
    CHECK(bar.nPos > 0);
}

TEST_CASE("Drop configuration shares portable lookup and first-use seeding", "[drop-target][storage]") {
    ConfigurationFixture fixture;
    const auto portable = fixture.program / "Launcher.toml";
    const auto user = fixture.user / "Launcher.toml";
    const auto user_directory = [&] { return fixture.user; };

    SECTION("Portable settings need no bundled template") {
        fixture.write(portable, "# Portable settings stay untouched\n");
        REQUIRE(launcher::drop::default_configuration(fixture.program, user_directory) == portable);
        REQUIRE(fixture.read(portable) == "# Portable settings stay untouched\n");
        REQUIRE_FALSE(std::filesystem::exists(fixture.user));
    }
    SECTION("Existing user settings are preserved without requiring a bundled template") {
        REQUIRE(std::filesystem::create_directory(fixture.user));
        fixture.write(user, "# Customized user settings\n");
        REQUIRE(launcher::drop::default_configuration(fixture.program, user_directory) == user);
        REQUIRE(fixture.read(user) == "# Customized user settings\n");
        REQUIRE_FALSE(std::filesystem::exists(portable));
    }
    SECTION("Missing portable settings receive a usable bundled starter beside the executable") {
        constexpr std::string_view starter = "[[tabs]]\nname='Starter'\nitems=[{target='calc.exe'}]\n";
        fixture.write(fixture.program / "Launcher.default.toml", starter);
        REQUIRE(launcher::drop::default_configuration(fixture.program, user_directory) == portable);
        REQUIRE(fixture.read(portable) == starter);
        REQUIRE(launcher::load_configuration(portable).tabs.front().name == u8"Starter");
        REQUIRE_FALSE(std::filesystem::exists(fixture.user));
    }
    SECTION("An unusable local configuration does not silently select AppData") {
        REQUIRE(std::filesystem::create_directory(portable));
        REQUIRE_THROWS_AS(launcher::drop::default_configuration(fixture.program, user_directory), launcher::ConfigError);
        REQUIRE_FALSE(std::filesystem::exists(fixture.user));
    }
    SECTION("An explicit relative filename searches the same roots without seeding") {
        fixture.write(fixture.program / "custom.toml", "# custom\n");
        REQUIRE(launcher::drop::default_configuration(fixture.program, user_directory, "custom.toml") == fixture.program / "custom.toml");
        REQUIRE_THROWS_AS(launcher::drop::default_configuration(fixture.program, user_directory, "missing.toml"), launcher::ConfigError);
        std::filesystem::remove(fixture.program / "custom.toml");
        REQUIRE_FALSE(std::filesystem::exists(portable));
        REQUIRE_FALSE(std::filesystem::exists(fixture.user));
    }
}

TEST_CASE("Drop configuration backups preserve exact bytes under unique dated names", "[drop-target][storage][backup]") {
    ConfigurationFixture fixture;
    const auto source = fixture.program / L"Team & \u7ec4.toml";
    struct Cleanup {
        std::vector<std::filesystem::path> files;
        ~Cleanup() {
            for (const auto& file : files) {
                std::error_code ignored;
                std::filesystem::remove(file, ignored);
            }
        }
    } cleanup{{source}};
    const std::string original = "\xef\xbb\xbf# Original bytes, including the BOM\r\n\r\n";
    fixture.write(source, original);
    const auto first = launcher::backup_configuration(source);
    cleanup.files.push_back(first);
    const auto second = launcher::backup_configuration(source);
    cleanup.files.push_back(second);
    REQUIRE(first.parent_path() == source.parent_path());
    CHECK(first.extension() == source.extension());
    CHECK(first.filename().wstring().starts_with(source.stem().wstring() + L"."));
    CHECK(first != second);
    CHECK(fixture.read(first) == original);
    CHECK(fixture.read(second) == original);
    CHECK(fixture.read(source) == original);

    fixture.write(source, "# Edited");
    const auto third = launcher::backup_configuration(source);
    cleanup.files.push_back(third);
    CHECK(third != first);
    CHECK(third != second);
    CHECK(fixture.read(first) == original);
    CHECK(fixture.read(third) == "# Edited");
    REQUIRE(std::filesystem::remove(source));
    CHECK_THROWS_AS(launcher::backup_configuration(source), launcher::ConfigError);
    CHECK(std::distance(std::filesystem::directory_iterator(fixture.program), std::filesystem::directory_iterator{}) == 3);
}

TEST_CASE("Dropped targets survive TOML parsing and Launcher's macro processing", "[drop-target][config]") {
    const std::vector<std::wstring> targets{
        LR"(C:\Program Files\Example\Example.exe)",
        LR"(D:\John's notes\budget $2026.txt)",
        LR"(\\server\share$\音乐\曲目.txt)",
        LR"(C:\Cash$$\notes.txt)",
        LR"(C:\Literal\%WINDIR%\%PATH%\50% done.txt)",
        LR"(C:\资料 $$\$/\%UNDEFINED_LAUNCHER_VARIABLE%.txt)",
        L"shell:AppsFolder\\Example.App!App",
        L"::{645FF040-5081-101B-9F08-00AA002F954E}",
        L"https://example.test/a?x='$value'",
        L"C:\\Unlikely\\tab\tquote\".txt"
    };
    std::string entries;
    for (const auto& target : targets) { entries += utf8(launcher::drop::format_entry(target)); }
    const auto config = launcher::parse_configuration("[[tabs]]\nname='Dropped'\nitems=[\n" + entries + "]\n");
    REQUIRE(config.tabs.size() == 1);
    REQUIRE(config.tabs.front().items.size() == targets.size());
    for (std::size_t index = 0; index < targets.size(); ++index) {
        REQUIRE(config.tabs.front().items[index].launch.has_value());
        REQUIRE(jmd::operator+(config.tabs.front().items[index].launch->target) == utf8(targets[index]));
    }
    REQUIRE(launcher::drop::format_entry(targets.front()) == L"    { target = 'C:\\Program Files\\Example\\Example.exe' },\r\n");
    REQUIRE(launcher::drop::format_entry(targets[1]).find(L"target = \"") != std::wstring::npos);
}

TEST_CASE("Dropped targets reject names Launcher cannot represent literally", "[drop-target][config]") {
    REQUIRE_THROWS(launcher::drop::format_entry(L""));
    REQUIRE_THROWS(launcher::drop::format_entry(std::wstring(L"abc\0def", 7)));
    REQUIRE(launcher::drop::format_entry(L"C:\\Literal\\%WINDIR%\\file.txt") == L"    { target = 'C:\\Literal\\$/WINDIR$/\\file.txt' },\r\n");
    REQUIRE_NOTHROW(launcher::drop::format_entry(L"C:\\Literal\\50% complete.txt"));
}

TEST_CASE("Drop feedback accepts copy and link sources without moving items", "[drop-target][shell]") {
    using launcher::drop::drop_effect;
    REQUIRE(drop_effect(DROPEFFECT_COPY | DROPEFFECT_MOVE, true) == DROPEFFECT_COPY);
    REQUIRE(drop_effect(DROPEFFECT_LINK, true) == DROPEFFECT_LINK);
    REQUIRE(drop_effect(DROPEFFECT_MOVE, true) == DROPEFFECT_NONE);
    REQUIRE(drop_effect(DROPEFFECT_COPY, false) == DROPEFFECT_NONE);
}

TEST_CASE("Shell drop conversion preserves filesystem and virtual item identity", "[drop-target][shell]") {
    OleSession ole;
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    REQUIRE(length > 0);
    REQUIRE(length < executable.size());
    executable.resize(length);
    ComPtr<IShellItem> file;
    REQUIRE(SUCCEEDED(SHCreateItemFromParsingName(executable.c_str(), nullptr, IID_PPV_ARGS(&file))));
    REQUIRE(launcher::drop::shell_target(file.Get()) == executable);
    ComPtr<IDataObject> file_data;
    REQUIRE(SUCCEEDED(file->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&file_data))));
    FORMATETC file_format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    REQUIRE(SUCCEEDED(file_data->QueryGetData(&file_format)));
    ComPtr<IShellItemArray> file_items;
    REQUIRE(SUCCEEDED(SHCreateShellItemArrayFromDataObject(file_data.Get(), IID_PPV_ARGS(&file_items))));
    ComPtr<IShellItem> dropped_file;
    REQUIRE(SUCCEEDED(file_items->GetItemAt(0, &dropped_file)));
    REQUIRE(launcher::drop::shell_target(dropped_file.Get()) == executable);

    ComPtr<IShellItem> recycle;
    REQUIRE(SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&recycle))));
    const auto target = launcher::drop::shell_target(recycle.Get());
    REQUIRE(target.starts_with(L"::"));
    ComPtr<IShellItem> recovered;
    REQUIRE(SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&recovered))));
    int order = 1;
    REQUIRE(SUCCEEDED(recycle->Compare(recovered.Get(), SICHINT_CANONICAL, &order)));
    REQUIRE(order == 0);

    // Exercise the Shell ID-list data-object route used by the OLE drop target.
    struct PidlOwner {
        PIDLIST_ABSOLUTE value = nullptr;
        ~PidlOwner() { CoTaskMemFree(value); }
    } owned;
    REQUIRE(SUCCEEDED(SHGetIDListFromObject(recycle.Get(), &owned.value)));
    ComPtr<IShellFolder> parent;
    PCUITEMID_CHILD child = nullptr;
    REQUIRE(SUCCEEDED(SHBindToParent(owned.value, IID_PPV_ARGS(&parent), &child)));
    ComPtr<IDataObject> data;
    REQUIRE(SUCCEEDED(parent->GetUIObjectOf(nullptr, 1, &child, IID_IDataObject, nullptr, reinterpret_cast<void**>(data.GetAddressOf()))));
    ComPtr<IShellItemArray> items;
    REQUIRE(SUCCEEDED(SHCreateShellItemArrayFromDataObject(data.Get(), IID_PPV_ARGS(&items))));
    DWORD count = 0;
    REQUIRE(SUCCEEDED(items->GetCount(&count)));
    REQUIRE(count == 1);
    ComPtr<IShellItem> dropped;
    REQUIRE(SUCCEEDED(items->GetItemAt(0, &dropped)));
    REQUIRE(launcher::drop::shell_target(dropped.Get()) == target);
}

TEST_CASE("Applications drops retain registered identities without shortcut files", "[drop-target][shell][applications]") {
    OleSession ole;
    ComPtr<IShellItem> folder;
    REQUIRE(SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))));
    ComPtr<IEnumShellItems> enumerator;
    REQUIRE(SUCCEEDED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumerator))));
    unsigned checked = 0;
    ComPtr<IShellItem> item;
    while (enumerator->Next(1, &item, nullptr) == S_OK) {
        PWSTR caption = nullptr;
        item->GetDisplayName(SIGDN_NORMALDISPLAY, &caption);
        launcher::drop::TaskString owned_caption(caption);
        INFO("Application: " << (caption ? utf8(caption) : "unknown"));
        const auto target = launcher::drop::shell_target(item.Get());
        REQUIRE_FALSE(target.empty());
        const auto entry = launcher::drop::shell_entry(item.Get());
        const auto config = launcher::parse_configuration("[[tabs]]\nname='Dropped'\nitems=[\n" + utf8(entry) + "]\n");
        REQUIRE(jmd::operator+(config.tabs.front().items.front().launch->target) == utf8(target));
        if (target.starts_with(L"shell:AppsFolder\\") && caption && *caption) {
            REQUIRE(jmd::operator+(config.tabs.front().items.front().label) == utf8(caption));
        }
        ComPtr<IShellItem> recovered;
        REQUIRE(SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&recovered))));
        int order = 1;
        REQUIRE(SUCCEEDED(item->Compare(recovered.Get(), SICHINT_CANONICAL, &order)));
        REQUIRE(order == 0);

        // Exercise the Shell ID-list transfer used by Start/Explorer drops.
        PIDLIST_ABSOLUTE pidl = nullptr;
        REQUIRE(SUCCEEDED(SHGetIDListFromObject(item.Get(), &pidl)));
        struct PidlOwner {
            PIDLIST_ABSOLUTE value;
            ~PidlOwner() { CoTaskMemFree(value); }
        } owned_pidl{pidl};
        ComPtr<IShellFolder> parent;
        PCUITEMID_CHILD child = nullptr;
        REQUIRE(SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(&parent), &child)));
        ComPtr<IDataObject> data;
        REQUIRE(SUCCEEDED(parent->GetUIObjectOf(nullptr, 1, &child, IID_IDataObject, nullptr, reinterpret_cast<void**>(data.GetAddressOf()))));
        ComPtr<IShellItemArray> dropped;
        REQUIRE(SUCCEEDED(SHCreateShellItemArrayFromDataObject(data.Get(), IID_PPV_ARGS(&dropped))));
        ComPtr<IShellItem> dropped_item;
        REQUIRE(SUCCEEDED(dropped->GetItemAt(0, &dropped_item)));
        REQUIRE(launcher::drop::shell_target(dropped_item.Get()) == target);
        ++checked;
        item.Reset();
    }
    INFO("Applications checked: " << checked);
    REQUIRE(checked > 0);
}
TEST_CASE("Dropped shortcuts emit the link and its direct launch settings", "[drop-target][shell][shortcuts]") {
    OleSession ole;
    ConfigurationFixture fixture;
    const auto shortcut = fixture.program / L"John's shortcut.LNK";
    struct RemoveFixtureFile {
        std::filesystem::path path;
        ~RemoveFixtureFile() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    } cleanup{shortcut};
    wchar_t module[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    REQUIRE(length > 0);
    REQUIRE(length < std::size(module));
    constexpr wchar_t arguments[] = LR"("$Something\with spaces\%TEMP%\John's.txt" -load "saved profile")";
    const auto working = fixture.program;
    const auto icon_file = fixture.program / L"Icons $1.dll";
    ComPtr<IShellLinkW> link;
    REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
    REQUIRE(SUCCEEDED(link->SetPath(module)));
    REQUIRE(SUCCEEDED(link->SetArguments(arguments)));
    REQUIRE(SUCCEEDED(link->SetWorkingDirectory(working.c_str())));

    int icon_selector = 0;
    bool custom_icon = false;
    bool unsupported_settings = false;
    auto expected_show = launcher::LaunchShow::normal;
    SECTION("Default icon and window settings") {}
    SECTION("Custom icon by group index and a minimized window") {
        icon_selector = 3;
        custom_icon = true;
        expected_show = launcher::LaunchShow::minimized;
        REQUIRE(SUCCEEDED(link->SetShowCmd(SW_SHOWMINNOACTIVE)));
    }
    SECTION("Custom icon by resource ID with unrepresentable shortcut settings") {
        icon_selector = -102;
        custom_icon = true;
        unsupported_settings = true;
        REQUIRE(SUCCEEDED(link->SetShowCmd(SW_SHOWMAXIMIZED)));
        REQUIRE(SUCCEEDED(link->SetHotkey(MAKEWORD('P', HOTKEYF_CONTROL | HOTKEYF_ALT))));
        REQUIRE(SUCCEEDED(link->SetDescription(L"Custom shortcut tooltip")));
        ComPtr<IPropertyStore> properties;
        REQUIRE(SUCCEEDED(link.As(&properties)));
        wchar_t app_id[] = L"LauncherDrop.Tests.Shortcut";
        PROPVARIANT id{};
        id.vt = VT_LPWSTR;
        id.pwszVal = app_id;
        REQUIRE(SUCCEEDED(properties->SetValue(PKEY_AppUserModel_ID, id)));
        REQUIRE(SUCCEEDED(properties->Commit()));
        ComPtr<IShellLinkDataList> data;
        DWORD flags = 0;
        REQUIRE(SUCCEEDED(link.As(&data)));
        REQUIRE(SUCCEEDED(data->GetFlags(&flags)));
        // MS-SHLLINK ShimDataBlock. The test reads the shortcut without launching it.
        struct ShimBlock {
            DWORD size = 0x88;
            DWORD signature = 0xA0000008;
            wchar_t layer[64] = L"WIN7RTM";
        } shim;
        static_assert(sizeof(shim) == 0x88);
        REQUIRE(SUCCEEDED(data->AddDataBlock(&shim)));
        REQUIRE(SUCCEEDED(data->SetFlags(flags | SLDF_RUNAS_USER | SLDF_RUN_WITH_SHIMLAYER)));
    }
    if (custom_icon) { REQUIRE(SUCCEEDED(link->SetIconLocation(icon_file.c_str(), icon_selector))); }
    ComPtr<IPersistFile> persisted;
    REQUIRE(SUCCEEDED(link.As(&persisted)));
    REQUIRE(SUCCEEDED(persisted->Save(shortcut.c_str(), TRUE)));
    ComPtr<IShellItem> item;
    REQUIRE(SUCCEEDED(SHCreateItemFromParsingName(shortcut.c_str(), nullptr, IID_PPV_ARGS(&item))));
    REQUIRE(launcher::drop::shell_target(item.Get()) == shortcut.wstring());
    REQUIRE(std::filesystem::exists(shortcut));
    const auto entries = launcher::drop::shell_entry(item.Get());
    REQUIRE(entries.starts_with(L"    # The shortcut itself\r\n    { target = "));
    const auto heading = entries.find(L"    # What the shortcut referred to\r\n    { target = ");
    REQUIRE(heading != std::wstring::npos);
    if (unsupported_settings) {
        const auto warning = entries.find(L"    # Warning: ");
        REQUIRE(warning != std::wstring::npos);
        REQUIRE(warning > heading);
        CHECK(entries.find(L"Run as administrator", warning) != std::wstring::npos);
        CHECK(entries.find(L"embedded compatibility shim", warning) != std::wstring::npos);
        CHECK(entries.find(L"shortcut key", warning) != std::wstring::npos);
        CHECK(entries.find(L"maximized", warning) != std::wstring::npos);
        CHECK(entries.find(L"taskbar application identity", warning) != std::wstring::npos);
    } else if (expected_show == launcher::LaunchShow::normal) {
        CHECK(entries.find(L"    # Warning: ") == std::wstring::npos);
    }

    const auto config = launcher::parse_configuration("[[tabs]]\nname='Dropped'\nitems=[\n" + utf8(entries) + "]\n");
    const auto& items = config.tabs.front().items;
    REQUIRE(items.size() == 2);
    REQUIRE(items[0].launch.has_value());
    CHECK(jmd::operator+(items[0].launch->target) == utf8(shortcut.wstring()));
    CHECK(items[0].launch->arguments.empty());
    CHECK(items[0].launch->working_directory.empty());
    CHECK_FALSE(items[0].icon_explicit);
    REQUIRE(items[1].launch.has_value());
    CHECK(jmd::operator+(items[1].launch->target) == utf8(module));
    CHECK(jmd::operator+(items[1].launch->arguments) == utf8(arguments));
    CHECK(jmd::operator+(items[1].launch->working_directory) == utf8(working.wstring()));
    CHECK(items[1].launch->show == expected_show);
    CHECK(items[1].icon_explicit == custom_icon);
    if (unsupported_settings) {
        CHECK(items[1].label == u8"Custom shortcut tooltip");
    }
    if (custom_icon) {
        const auto& icon = std::get<launcher::IconGroup>(items[1].icon_source);
        CHECK(icon.path == icon_file);
        if (icon_selector < 0) {
            CHECK(std::get<launcher::IconResourceId>(icon.selector).value == -icon_selector);
        } else {
            CHECK(std::get<launcher::IconIndex>(icon.selector).value == icon_selector);
        }
    }
}

TEST_CASE("Dropped shortcuts retain an entry when the link cannot be read", "[drop-target][shell][shortcuts]") {
    OleSession ole;
    ConfigurationFixture fixture;
    const auto shortcut = fixture.program / "invalid.lnk";
    fixture.write(shortcut, "This is not a Shell link.");
    ComPtr<IShellItem> item;
    REQUIRE(SUCCEEDED(SHCreateItemFromParsingName(shortcut.c_str(), nullptr, IID_PPV_ARGS(&item))));
    const auto entries = launcher::drop::shell_entry(item.Get());
    std::filesystem::remove(shortcut);
    CHECK(entries.find(L"# The shortcut itself") != std::wstring::npos);
    CHECK(entries.find(L"# What the shortcut referred to\r\n    # Warning: ") != std::wstring::npos);
    const auto config = launcher::parse_configuration("[[tabs]]\nname='Dropped'\nitems=[\n" + utf8(entries) + "]\n");
    REQUIRE(config.tabs.front().items.size() == 1);
    REQUIRE(config.tabs.front().items[0].launch.has_value());
    CHECK(jmd::operator+(config.tabs.front().items[0].launch->target) == utf8(shortcut.wstring()));
}

TEST_CASE("Editor discovery excludes missing programs and passes executable paths intact", "[drop-target][editors]") {
    const auto editors = launcher::drop::discover_editors([](std::wstring_view name) -> std::wstring {
        if (name == L"notepad++.exe") { return LR"(C:\Program Files\Notepad++\notepad++.exe)"; }
        if (name == L"Code.exe") { return LR"(C:\Users\Example\VS Code\Code.exe)"; }
        return {};
    });
    REQUIRE(editors.size() == 2);
    REQUIRE(editors[0].name == L"Notepad++");
    REQUIRE(editors[0].executable == LR"(C:\Program Files\Notepad++\notepad++.exe)");
    REQUIRE(editors[1].name == L"Visual Studio Code");
    REQUIRE(editors[1].executable == LR"(C:\Users\Example\VS Code\Code.exe)");
    REQUIRE(launcher::drop::discover_editors([](const wchar_t*) { return std::wstring{}; }).empty());
}

TEST_CASE("Editor registrations must name an existing absolute executable without arguments", "[drop-target][editors]") {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    REQUIRE(length > 0);
    REQUIRE(length < executable.size());
    executable.resize(length);
    REQUIRE(launcher::drop::editor_path(executable) == executable);
    REQUIRE(launcher::drop::editor_path(L"\"" + executable + L"\"") == executable);
    REQUIRE(launcher::drop::editor_path(L"\"" + executable + L"\" --argument").empty());
    REQUIRE(launcher::drop::editor_path(executable + L" --argument").empty());
    REQUIRE(launcher::drop::editor_path(L"Code.exe").empty());
    REQUIRE(launcher::drop::editor_path(L"C:Code.exe").empty());
    REQUIRE(launcher::drop::editor_path(LR"(C:\Unlikely-to-exist-LauncherDrop\Code.exe)").empty());
    REQUIRE(launcher::drop::editor_path(std::wstring(L"C:\\Code.exe\0hidden", 18)).empty());
    REQUIRE(launcher::drop::editor_path(L"").empty());
    REQUIRE(launcher::drop::editor_path(std::filesystem::temp_directory_path().wstring()).empty());
    const auto file = std::filesystem::path(executable);
    REQUIRE(launcher::drop::editor_on_path(file.filename().c_str(), file.parent_path().wstring()) == executable);
    REQUIRE(launcher::drop::editor_on_path(file.filename().c_str(), L"").empty());
    REQUIRE(launcher::drop::editor_on_path(L"Missing-LauncherDrop-editor.exe", file.parent_path().wstring()).empty());
}

TEST_CASE("Editor App Paths handle quoted and expandable registrations and reject stale entries", "[drop-target][editors]") {
    // A volatile scratch root keeps real editor registrations and settings untouched.
    struct RegistryFixture {
        std::wstring name = L"Software\\LauncherDropTests-" + std::to_wstring(GetCurrentProcessId());
        HKEY root = nullptr, entry = nullptr;
        RegistryFixture() {
            REQUIRE(RegCreateKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &root, nullptr) == ERROR_SUCCESS);
            REQUIRE(RegCreateKeyExW(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\Example.exe", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &entry, nullptr) == ERROR_SUCCESS);
        }
        ~RegistryFixture() {
            if (entry) { RegCloseKey(entry); }
            if (root) { RegCloseKey(root); RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str()); }
        }
        void set(DWORD type, const std::wstring& value) {
            const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
            REQUIRE(RegSetValueExW(entry, nullptr, 0, type, reinterpret_cast<const BYTE*>(value.c_str()), bytes) == ERROR_SUCCESS);
        }
    } registry;
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    REQUIRE(length > 0);
    REQUIRE(length < executable.size());
    executable.resize(length);
    registry.set(REG_SZ, L"\"" + executable + L"\"");
    REQUIRE(launcher::drop::registered_editor(L"Example.exe", registry.root, 0) == executable);
    registry.set(REG_EXPAND_SZ, LR"(%WINDIR%\System32\notepad.exe)");
    const auto expanded = launcher::drop::registered_editor(L"Example.exe", registry.root, 0);
    REQUIRE_FALSE(expanded.empty());
    REQUIRE(expanded.find(L'%') == std::wstring::npos);
    registry.set(REG_SZ, LR"(C:\Unlikely-to-exist-LauncherDrop\Example.exe)");
    REQUIRE(launcher::drop::registered_editor(L"Example.exe", registry.root, 0).empty());
    REQUIRE(launcher::drop::registered_editor(L"Missing.exe", registry.root, 0).empty());
}
