// Launcher - src/window_menus.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"
#include <lmcons.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "window_geometry.hpp"
#include "launcher/about.hpp"
#include "about_review_status.hpp"
#include "launcher/popup_menu.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher_version.h"

#if LAUNCHER_VERSION_TEST_HOOKS
#include "launcher/version_scenarios.hpp"
#endif

#include <algorithm>
#include <exception>

namespace launcher::app {

namespace {

constexpr UINT kQuitCommand = 1;
constexpr UINT kEditConfigurationCommand = 2;
constexpr UINT kConfigurationFolderCommand = 3;
constexpr UINT kAdjustmentsCommand = 4;
constexpr UINT kRestartCommand = 5;
constexpr UINT kHideCommand = 6;
constexpr UINT kAboutCommand = 7;
constexpr UINT kSnapshotCommand = 8;
constexpr UINT kConfigurationFileMenu = 9;
constexpr UINT kIconAdministratorCommand = 11;
constexpr UINT kIconRevealCommand = 12;
constexpr UINT kIconLatestCommand = 13;
constexpr UINT kIconChooseVersionCommand = 15;
constexpr UINT kIconConfiguredFirst = 100;
constexpr UINT kVersionOpenCommand = 0x9000;
constexpr UINT kVersionAdministratorCommand = 0x9001;
constexpr UINT kVersionRevealCommand = 0x9002;
constexpr UINT kVersionPropertiesCommand = 0x9003;
constexpr UINT kVersionSetDefaultCommand = 0x9004;
constexpr UINT kVersionConfiguredFirst = 0x9100;
constexpr UINT kVersionShellFirst = 0xa000;
constexpr UINT kVersionShellLast = 0xefff;
constexpr wchar_t kChooseDefaultVersionHeading[] = L"Choose default version";
constexpr UINT kVersionHeadingCueDelayMs = 180;

std::wstring installation_status(launcher::InstallationScope scope)
{
    using launcher::InstallationScope;
    switch (scope) {
    case InstallationScope::portable: return L"Portable";
    case InstallationScope::all_users: return L"Installed for all users";
    case InstallationScope::current_user: {
        wchar_t username[UNLEN + 1];
        DWORD length = UNLEN + 1;
        if (GetUserNameW(username, &length) && length > 1) {
            return L"Installed for " + std::wstring(username, length - 1);
        }
        return L"Installed for the current user";
    }
    case InstallationScope::unspecified: return {};
    }
    return {};
}

struct ShellMenuFrame final {
    std::vector<LazyShellMenu*>& frames;
    explicit ShellMenuFrame(std::vector<LazyShellMenu*>& stack, LazyShellMenu* frame) : frames(stack) { frames.push_back(frame); }
    ~ShellMenuFrame() { frames.pop_back(); }
};

} // namespace

std::wstring Window::Impl::version_menu_label(const launcher::TargetVersion& installed, bool latest, bool latest_known, bool active) const
{
    auto label = installed.product_version + (installed.beta ? L" (Beta)" : L"");
    if (!installed.target_pattern.empty() && installed.has_version_resource && !installed.path_label.empty() &&
            installed.path_label != installed.product_version) {
        label += L" — " + installed.path_label;
    }
    return label + (active ? L" — Active" : L"") + (latest ? latest_known ? L" — Latest known" : L" — Latest" : L"");
}

std::vector<launcher::TargetVersion> Window::Impl::append_installed_versions(HMENU menu,
    const launcher::Item& item, const std::optional<launcher::LaunchAction>& action, VersionMenuSession* session)
{
    auto versions = item_versions(item);
    const auto latest = latest_item_version(item);
    const auto latest_path = latest ? std::optional(latest->executable) : std::nullopt;
    const bool saved_default = default_item_version(item).has_value();
    const bool limited = versions.size() > static_cast<std::size_t>(kIconShellFirst - kIconVersionFirst);
    if (limited) { versions.resize(kIconShellFirst - kIconVersionFirst); }
    if (versions.empty()) { return versions; }
    const int first = GetMenuItemCount(menu);
    if (first < 0) { return {}; }
    const auto rollback = [menu, first] {
        while (GetMenuItemCount(menu) > first && DeleteMenu(menu, static_cast<UINT>(first), MF_BYPOSITION)) {}
    };
    const auto unavailable = [&] {
        rollback();
        if (session) { session->pages.clear(); session->versions.clear(); session->limited = true; }
        log_.write("Installed version menu unavailable: native menu allocation failed.");
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Installed version menu unavailable");
    };
    std::wstring heading_text{kInstalledVersionsHeading};
    MENUITEMINFOW heading{};
    heading.cbSize = sizeof(heading);
    heading.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_DATA | MIIM_STRING;
    heading.fType = MFT_STRING;
    heading.fState = session ? MFS_ENABLED : MFS_DISABLED;
    heading.wID = session ? kIconChooseVersionCommand : 0;
    heading.dwItemData = reinterpret_cast<ULONG_PTR>(kInstalledVersionsHeading);
    heading.dwTypeData = heading_text.data();
    if (!AppendMenuW(menu, MF_SEPARATOR, 0, nullptr) ||
            !InsertMenuItemW(menu, static_cast<UINT>(first) + 1, TRUE, &heading)) {
        unavailable();
        return {};
    }
    if (session) {
        session->versions = versions;
        session->normal_action = action;
        session->latest_version = latest_path;
        session->saved_default = saved_default;
        session->root = menu;
        session->limited = limited;
        if (const auto key = version_search(item)) {
            const auto state = version_presentations_.find(*key);
            session->latest_known = state != version_presentations_.end() &&
                (state->second.activity != launcher::VersionDiscoveryActivity::idle ||
                 (state->second.last_attempt && (state->second.last_attempt->failure != launcher::VersionDiscoveryFailure::none ||
                  state->second.last_attempt->observation.status != launcher::TargetScanStatus::complete)));
            if (session->latest_known) {
                AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, state->second.activity != launcher::VersionDiscoveryActivity::idle
                    ? L"Checking installed versions; using previous results" : L"Could not refresh; using previous results");
            }
        }
    }
    const std::size_t inline_count = session ? std::min<std::size_t>(50, versions.size()) : versions.size();
    for (std::size_t index = 0; index < inline_count; ++index) {
        if (!append_version_row(menu, versions, action, index, latest_path, saved_default, session && session->latest_known)) {
            unavailable();
            return {};
        }
    }
    if (session && versions.size() > inline_count) {
        const auto prior_pages = session->pages.size();
        HMENU more = CreatePopupMenu();
        if (!more || !append_version_pages(more, *session, inline_count, versions.size()) ||
                !AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(more), L"More versions")) {
            if (more) { DestroyMenu(more); }
            session->pages.resize(prior_pages);
            session->limited = true;
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Additional version menu unavailable");
        } else { session->more_versions = more; }
    }
    if (limited) { AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Version menu limit reached; some entries unavailable"); }
    if (!AppendMenuW(menu, MF_SEPARATOR, 0, nullptr)) {
        unavailable();
        return {};
    }
    return versions;
}

bool Window::Impl::append_version_row(HMENU menu, const std::vector<launcher::TargetVersion>& versions,
    const std::optional<launcher::LaunchAction>& action, std::size_t index,
    const std::optional<std::filesystem::path>& latest, bool saved_default, bool latest_known)
{
    if (index >= versions.size() || index >= kIconShellFirst - kIconVersionFirst) { return false; }
    const auto& installed = versions[index];
    const bool selected = action && installed.executable.wstring() == utf16(action->target);
    auto label = version_menu_label(installed, latest && installed.executable == *latest, latest_known, selected && saved_default);
    for (std::size_t ampersand = 0; (ampersand = label.find(L'&', ampersand)) != std::wstring::npos; ampersand += 2) {
        label.insert(ampersand, 1, L'&');
    }
    MENUITEMINFOW row{};
    row.cbSize = sizeof(row);
    row.fMask = MIIM_STRING | MIIM_ID | MIIM_STATE;
    row.fState = selected ? MFS_CHECKED : MFS_ENABLED;
    row.wID = kIconVersionFirst + static_cast<UINT>(index);
    row.dwTypeData = label.data();
    return InsertMenuItemW(menu, static_cast<UINT>(-1), TRUE, &row) != FALSE;
}

bool Window::Impl::append_version_pages(HMENU parent, VersionMenuSession& session, std::size_t first, std::size_t end)
{
    constexpr std::size_t rows_per_page = 50;
    constexpr std::size_t pages_per_group = 50;
    const auto pages = (end - first + rows_per_page - 1) / rows_per_page;
    const auto step = pages > pages_per_group ? rows_per_page * pages_per_group : rows_per_page;
    for (auto begin = first; begin < end; begin += step) {
        const auto limit = std::min(end, begin + step);
        HMENU submenu = CreatePopupMenu();
        if (!submenu) { return false; }
        const auto label = L"Versions " + std::to_wstring(begin + 1) + L"–" + std::to_wstring(limit);
        const bool built = step == rows_per_page
            ? AppendMenuW(submenu, MF_STRING | MF_GRAYED, 0, L"Preparing version page...") != FALSE
            : append_version_pages(submenu, session, begin, limit);
        if (!built || !AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(submenu), label.c_str())) {
            DestroyMenu(submenu);
            return false;
        }
        if (step == rows_per_page) { session.pages.push_back({submenu, begin, limit - begin}); }
    }
    return true;
}

void Window::Impl::initialize_version_page(HMENU menu)
{
    if (!active_version_menu_) { return; }
    auto& session = *active_version_menu_;
    const auto found = std::find_if(session.pages.begin(), session.pages.end(),
        [menu](const auto& page) { return page.menu == menu; });
    if (found == session.pages.end() || found->initialized) { return; }
    found->initialized = true;
    DeleteMenu(menu, 0, MF_BYPOSITION);
    for (std::size_t index = found->first; index < found->first + found->count; ++index) {
        if (!append_version_row(menu, session.versions, session.normal_action, index, session.latest_version, session.saved_default, session.latest_known)) {
            session.limited = true;
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Additional version rows unavailable");
            break;
        }
    }
}

std::optional<std::size_t> Window::Impl::version_menu_row(HMENU menu, UINT position) const
{
    if (!active_version_menu_) { return std::nullopt; }
    const auto& session = *active_version_menu_;
    if (menu != session.root && std::none_of(session.pages.begin(), session.pages.end(),
            [menu](const auto& page) { return page.menu == menu; })) { return std::nullopt; }
    MENUITEMINFOW row{};
    row.cbSize = sizeof(row);
    row.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STATE | MIIM_SUBMENU;
    if (!GetMenuItemInfoW(menu, position, TRUE, &row) || (row.fType & MFT_SEPARATOR) != 0 || row.hSubMenu ||
            (row.fState & MFS_DISABLED) != 0 || row.wID < kIconVersionFirst ||
            row.wID - kIconVersionFirst >= session.versions.size()) {
        return std::nullopt;
    }
    return row.wID - kIconVersionFirst;
}

void Window::Impl::edit_configuration(const std::filesystem::path& file, std::uint32_t line, std::uint32_t column)
{
    const auto result = launcher::edit_configuration_file(configuration_.configuration_editor,
        config_directory_, file, line, column, reinterpret_cast<std::uintptr_t>(window_));
    if (result.success) { log_.write("Opened configuration in editor: ", utf8(file.native()), "."); }
    else { log_.result("Opening configuration failed", result.as_hresult()); }
    if (window_ != nullptr && !result.message.empty()) {
        MessageBoxW(window_, result.message.c_str(), L"Launcher", MB_OK | (result.success ? MB_ICONWARNING : MB_ICONERROR));
    }
}

void Window::Impl::open_configuration_folder()
{
    launcher::NativeLaunchAction target;
    target.target = config_path_.wstring();
    const auto result = launcher::reveal_launch_target(target, reinterpret_cast<std::uintptr_t>(window_));
    if (result.success) {
        log_.write("Opened configuration folder: ", utf8(config_directory_.wstring()),
            "; selected=", utf8(config_path_.wstring()), ".");
    } else if (window_ != nullptr) {
        log_.result("Opening configuration folder failed", result.as_hresult());
        MessageBoxW(window_, result.message.c_str(), L"Launcher", MB_OK | MB_ICONERROR);
    }
}

LRESULT CALLBACK Window::Impl::version_menu_filter(int code, WPARAM word, LPARAM parameter)
{
    auto* owner = menu_key_target_;
    if (code == MSGF_MENU && owner && owner->active_version_menu_ && !owner->active_version_menu_->tracking_child) {
        const auto* input = reinterpret_cast<const MSG*>(parameter);
        const bool key = input && (input->message == WM_KEYDOWN || input->message == WM_SYSKEYDOWN) &&
            (input->wParam == VK_APPS || (input->wParam == VK_F10 && (GetKeyState(VK_SHIFT) & 0x8000) != 0));
        if (key && owner->active_version_menu_->focused_row) {
            if ((input->lParam & (1LL << 30)) == 0) {
                const auto [menu, position] = *owner->active_version_menu_->focused_row;
                RECT rectangle{};
                if (GetMenuItemRect(owner->window_, menu, position, &rectangle)) {
                    try {
                        owner->scenario_checkpoint("keyboard-context-opened");
                        owner->version_row_context_menu(menu, position, POINT{rectangle.right, rectangle.top});
                    }
                    catch (...) {} // Never unwind through a Windows hook callback.
                }
            }
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, word, parameter);
}

void Window::Impl::select_version_menu_row(HMENU menu, UINT command, UINT flags)
{
    if (!active_version_menu_ || active_version_menu_->tracking_child) { return; }
    auto& session = *active_version_menu_;
    const bool selectable = menu && (flags & (MF_POPUP | MF_SEPARATOR | MF_DISABLED | MF_GRAYED)) == 0;
    const bool heading = selectable && menu == session.root && command == kIconChooseVersionCommand;
    if (session.drawing && heading != session.heading_highlighted) {
        session.heading_highlighted = heading;
        if (heading) {
            session.heading_cue_due = GetTickCount64() + kVersionHeadingCueDelayMs;
            if (!SetTimer(window_, kVersionHeadingCueTimer, kVersionHeadingCueDelayMs, nullptr)) {
                session.heading_cue_due = 0;
            }
        } else {
            KillTimer(window_, kVersionHeadingCueTimer);
            session.heading_cue_due = 0;
            session.drawing->show_heading_cue(false);
        }
    }
    session.focused_row.reset();
    if (!selectable || session.choosing_default) { return; }
    const int count = GetMenuItemCount(menu);
    for (int position = 0; position < count; ++position) {
        if (GetMenuItemID(menu, position) == command && version_menu_row(menu, static_cast<UINT>(position))) {
            session.focused_row = std::pair{menu, static_cast<UINT>(position)};
            return;
        }
    }
}

void Window::Impl::version_row_context_menu(HMENU parent, UINT position, POINT screen)
{
    if (active_version_menu_ && active_version_menu_->choosing_default) { return; }
    const auto selected = version_menu_row(parent, position);
    if (!selected || !active_version_menu_ || active_version_menu_->tracking_child) {
        scenario_checkpoint("invalid-version-row");
        return;
    }
    auto& session = *active_version_menu_;
    const auto installation = session.versions.at(*selected);
    const auto action = resolved_item_action(session.item, &installation);
    if (!action) { return; }
    const auto prepared = launcher::prepare_exact_target_action(*action, config_directory_);
    const auto owner = std::make_shared<OwnedPopupMenu>();
    if (!owner->menu) { return; }
    const auto enabled = [](bool available) { return MF_STRING | (available ? 0U : MF_GRAYED); };
    auto extension = installation.executable.extension().wstring();
    CharLowerBuffW(extension.data(), static_cast<DWORD>(extension.size()));
    const bool administrator = prepared.action && (extension == L".exe" || extension == L".com" ||
        extension == L".bat" || extension == L".cmd" || extension == L".lnk");
    bool built = AppendMenuW(owner->menu, enabled(prepared.action.has_value()), kVersionOpenCommand, L"Open") != FALSE;
    built = AppendMenuW(owner->menu, enabled(administrator), kVersionAdministratorCommand, L"Run as administrator") != FALSE && built;
    built = AppendMenuW(owner->menu, MF_STRING, kVersionRevealCommand, L"Reveal in Explorer") != FALSE && built;
    built = AppendMenuW(owner->menu, MF_STRING, kVersionPropertiesCommand, L"Properties") != FALSE && built;
    if (prepared.action) { SetMenuDefaultItem(owner->menu, kVersionOpenCommand, FALSE); }
    built = AppendMenuW(owner->menu, MF_SEPARATOR, 0, nullptr) != FALSE && built;
    const bool is_default = session.saved_default && session.normal_action &&
        installation.executable.wstring() == utf16(session.normal_action->target);
    built = AppendMenuW(owner->menu, MF_STRING | (is_default ? MF_CHECKED : 0U), kVersionSetDefaultCommand, L"Set as default") != FALSE && built;
    decorate_context_menu(owner->menu, {
        {kVersionAdministratorCommand, launcher::MenuIcon::shield},
        {kVersionRevealCommand, launcher::MenuIcon::folder},
        {kVersionSetDefaultCommand, launcher::MenuIcon::bolt}});
    const auto verbs = std::min<std::size_t>(session.item.context_verbs.size(), kVersionShellFirst - kVersionConfiguredFirst);
    if (verbs != 0) { built = AppendMenuW(owner->menu, MF_SEPARATOR, 0, nullptr) != FALSE && built; }
    for (std::size_t verb = 0; verb < verbs; ++verb) {
        auto label = utf16(session.item.context_verbs[verb].label);
        for (std::size_t ampersand = 0; (ampersand = label.find(L'&', ampersand)) != std::wstring::npos; ampersand += 2) {
            label.insert(ampersand, 1, L'&');
        }
        built = AppendMenuW(owner->menu, enabled(prepared.action.has_value()), kVersionConfiguredFirst + static_cast<UINT>(verb), label.c_str()) != FALSE && built;
    }
    auto native = std::make_shared<LazyShellMenu>();
    native->owner = window_;
    native->target = installation.executable.wstring();
    native->extended = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    native->first_command = kVersionShellFirst;
    native->last_command = kVersionShellLast;
    native->menu = CreatePopupMenu();
    if (native->menu) {
        if (!AppendMenuW(native->menu, MF_STRING | MF_GRAYED, 0, L"Loading Windows commands...") ||
                !AppendMenuW(owner->menu, MF_POPUP, reinterpret_cast<UINT_PTR>(native->menu), L"Windows commands")) {
            DestroyMenu(native->menu);
            native->menu = nullptr;
            built = false;
        }
    } else { built = false; }
    if (!built) {
        session.limited = true;
        AppendMenuW(owner->menu, MF_STRING | MF_GRAYED, 0, L"Some file commands are unavailable");
        log_.write("Version context menu is limited: native allocation failed.");
    }
    UINT command = 0;
    const auto prior_focus = session.focused_row;
    {
        struct ChildHold final { bool& value; ~ChildHold() { value = false; } } hold{session.tracking_child};
        session.tracking_child = true;
        session.child_menu = owner->menu;
        ShellMenuFrame forwarding(active_shell_frames_, native.get());
        RECT excluded{};
        TPMPARAMS parameters{sizeof(parameters)};
        if (GetMenuItemRect(window_, parent, position, &excluded)) { parameters.rcExclude = excluded; }
        command = TrackPopupMenuEx(owner->menu, TPM_RECURSE | TPM_RETURNCMD | TPM_RIGHTBUTTON,
            screen.x, screen.y, window_, &parameters);
    }
    session.child_menu = nullptr;
    session.focused_row = prior_focus;
    if (command != 0) {
        session.choice = VersionMenuChoice{*selected, command, screen, owner, native};
        EndMenu(); // Child tracking has returned; close the parent before dispatch.
    } else { scenario_checkpoint("child-menu-canceled"); }
}

HRESULT Window::Impl::invoke_shell_command(LazyShellMenu& frame, UINT command, POINT screen, const launcher::PreparedLaunch& prepared)
{
    if (!prepared.action || !frame.shell) { return E_INVALIDARG; }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) {
        auto verb = utf8(frame.shell->verb(command));
        scenario_->capture_action(prepared, verb.empty() ? "shell-command" : jmd::operator+(verb), false);
        return S_OK;
    }
#endif
    return frame.shell->invoke(command, screen, prepared.action->arguments, prepared.action->working_directory);
}

void Window::Impl::dispatch_version_menu_choice(const VersionMenuSession& session, const std::wstring& label)
{
    if (!session.choice || session.choice->row >= session.versions.size()) { return; }
    const auto& choice = *session.choice;
    const auto& installation = session.versions.at(choice.row);
    if (choice.command == kVersionSetDefaultCommand) {
        change_default_version(session.source, installation.executable);
        return;
    }
    const auto action = resolved_item_action(session.item, &installation);
    if (!action) { return; }
    const auto prepared = launcher::prepare_exact_target_action(*action, config_directory_);
    const auto row_label = label + L" (" + installation.product_version + L")";
    const auto launch = [&](const std::u8string& verb, bool reveal = false) {
        start_item_launch(session.item, row_label, verb, reveal, &installation, prepared.action ? &prepared : nullptr);
    };
    const auto properties = [&] {
        launcher::NativeLaunchAction file;
        file.target = installation.executable.wstring();
        start_properties(file, row_label);
    };
    if (choice.command == kVersionOpenCommand) { launch({}); }
    else if (choice.command == kVersionAdministratorCommand) { launch(u8"runas"); }
    else if (choice.command == kVersionRevealCommand) {
        if (prepared.action) { launch({}, true); }
        else {
            launcher::NativeLaunchAction file;
            file.target = installation.executable.wstring();
            const launcher::PreparedLaunch reveal{file, {true, 0, {}}};
            start_item_launch(session.item, row_label, {}, true, &installation, &reveal);
        }
    }
    else if (choice.command == kVersionPropertiesCommand) { properties(); }
    else if (choice.command >= kVersionConfiguredFirst && choice.command < kVersionShellFirst &&
            choice.command - kVersionConfiguredFirst < session.item.context_verbs.size()) {
        launch(session.item.context_verbs[choice.command - kVersionConfiguredFirst].verb);
    } else if (choice.shell && choice.shell->shell && choice.shell->shell->owns(choice.command)) {
        const auto canonical = choice.shell->shell->verb(choice.command);
        if (_wcsicmp(canonical.c_str(), L"open") == 0) { launch({}); }
        else if (_wcsicmp(canonical.c_str(), L"runas") == 0) { launch(u8"runas"); }
        else if (_wcsicmp(canonical.c_str(), L"properties") == 0) { properties(); }
        else if (prepared.action) {
            ShellMenuFrame forwarding(active_shell_frames_, choice.shell.get());
            const HRESULT invoked = invoke_shell_command(*choice.shell, choice.command, choice.screen, prepared);
            if (FAILED(invoked) && invoked != HRESULT_FROM_WIN32(ERROR_CANCELLED)) { log_.result("Windows version command failed", invoked); }
        }
    }
}

void Window::Impl::append_activation_commands(HMENU menu, const launcher::Item& item, bool open_available)
{
    if (item.launch) {
        AppendMenuW(menu, MF_STRING | (open_available ? 0U : MF_GRAYED), kIconOpenCommand, L"Open");
        if (open_available) { SetMenuDefaultItem(menu, kIconOpenCommand, FALSE); }
    }
    if (item.shift_launch) {
        AppendMenuW(menu, MF_STRING, kIconAlternateCommand, L"Alternate");
        if (!item.launch) { SetMenuDefaultItem(menu, kIconAlternateCommand, FALSE); }
    }
}

std::optional<std::filesystem::path> Window::Impl::choose_default_version(VersionMenuSession& session, POINT screen, HMENU native_submenu)
{
    const auto menu = session.root;
    std::wstring title{kChooseDefaultVersionHeading};
    MENUITEMINFOW heading{sizeof(heading)};
    heading.fMask = MIIM_STRING;
    heading.dwTypeData = title.data();
    if (!SetMenuItemInfoW(menu, kIconChooseVersionCommand, FALSE, &heading)) {
        log_.result("Could not open the default version chooser", HRESULT_FROM_WIN32(GetLastError()));
        return std::nullopt;
    }
    const int count = GetMenuItemCount(menu);
    for (int position = 0; position < count; ++position) {
        const auto row = static_cast<UINT>(position);
        if (version_menu_row(menu, row) || (session.more_versions && GetSubMenu(menu, position) == session.more_versions)) { continue; }
        if ((GetMenuState(menu, row, MF_BYPOSITION) & MF_SEPARATOR) == 0) {
            EnableMenuItem(menu, row, MF_BYPOSITION | MF_GRAYED);
        }
    }
    session.choosing_default = true;
    session.focused_row.reset();
    launcher::PopupMenuDrawingOptions options;
    options.checkbox_first = kIconVersionFirst;
    options.checkbox_end = kIconShellFirst;
    launcher::PopupMenuDrawing drawing(window_, menu, dpi_,
        reinterpret_cast<ULONG_PTR>(kInstalledVersionsHeading), native_submenu, options);
    const auto command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_NOANIMATION,
        screen.x, screen.y, window_, nullptr);
    if (command < kIconVersionFirst || command - kIconVersionFirst >= session.versions.size()) { return std::nullopt; }
    return session.versions[command - kIconVersionFirst].executable;
}

void Window::Impl::icon_context_menu(std::size_t index, POINT screen)
{
    if (index >= icons_.size()) { return; }
    const auto& item = configuration_.tabs[active_tab_].items.at(icons_[index].item_index);
    struct MenuOwner final {
        HMENU handle = CreatePopupMenu();
        ~MenuOwner() { if (handle) { DestroyMenu(handle); } }
    } owner;
    const HMENU menu = owner.handle;
    if (!menu) { return; }
    // Pointer hover belongs to the page, while this highlight belongs to
    // the whole icon-menu chain, including nested version and Shell menus.
    struct MenuHighlight final {
        std::optional<std::size_t>& icon;
        std::optional<std::size_t> previous;
        HWND& window;
        ~MenuHighlight() {
            icon = previous;
            if (window) { InvalidateRect(window, nullptr, FALSE); }
        }
    } highlight{menu_icon_, menu_icon_, window_};
    menu_icon_ = item.launch || item.shift_launch ? std::optional(index) : std::nullopt;
    InvalidateRect(window_, nullptr, FALSE);
    // The page and icon indices remain stable throughout Shell menu callbacks.
    menu_active_ = true;
    pressed_icon_.reset();
    clear_icon_tooltips();
    peek_.set_menu_open(true);
    apply_state();
    sync_timer();
    try {
        if (versioned_item(item)) { request_item_versions(item); }
        const auto action = resolved_item_action(item);
        const auto prepared = prepared_icon_launch(index);
        const auto target = prepared.action ? prepared.action->target : std::wstring{};
        const bool administrator = icons_[index].can_admin;
        const bool reveal = icons_[index].can_reveal;
        const auto enabled = [](bool available) { return MF_STRING | (available ? 0U : MF_GRAYED); };
        const auto separate = [menu] {
            const int count = GetMenuItemCount(menu);
            if (count > 0 && (GetMenuState(menu, static_cast<UINT>(count - 1), MF_BYPOSITION) & MF_SEPARATOR) == 0) {
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            }
        };
        append_activation_commands(menu, item, action.has_value());
        AppendMenuW(menu, enabled(administrator), kIconAdministratorCommand, L"Run as administrator");
        AppendMenuW(menu, enabled(reveal), kIconRevealCommand, L"Reveal in Explorer");
        decorate_context_menu(menu, {
            {kIconAdministratorCommand, launcher::MenuIcon::shield},
            {kIconRevealCommand, launcher::MenuIcon::folder}});
        if (versioned_item(item)) {
            separate();
            AppendMenuW(menu, MF_STRING | (default_item_version(item) ? 0U : MF_CHECKED), kIconLatestCommand, L"Always use latest");
        }
        if (versioned_item(item) && !selected_item_version(item)) {
            separate();
            const auto description = version_description(item);
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, description.c_str());
        }
        VersionMenuSession session;
        session.item = item;
        session.source = {active_tab_, icons_[index].item_index};
        session.root = menu;
        const auto installed_versions = append_installed_versions(menu, item, action, &session);
        const auto version_count = installed_versions.size();
        const auto verb_count = std::min(item.context_verbs.size(),
            static_cast<std::size_t>(kIconVersionFirst - kIconConfiguredFirst));
        if (verb_count != 0) { separate(); }
        for (std::size_t verb = 0; verb < verb_count; ++verb) {
            auto label = utf16(item.context_verbs[verb].label);
            for (std::size_t ampersand = 0; (ampersand = label.find(L'&', ampersand)) != std::wstring::npos;
                    ampersand += 2) {
                label.insert(ampersand, 1, L'&');
            }
            AppendMenuW(menu, MF_STRING, kIconConfiguredFirst + static_cast<UINT>(verb), label.c_str());
        }
        LazyShellMenu lazy{window_, target, nullptr, (GetKeyState(VK_SHIFT) & 0x8000) != 0};
        bool native_attached = false;
        HMENU native_menu = !target.empty() ? CreatePopupMenu() : nullptr;
        if (native_menu) {
            if (AppendMenuW(native_menu, MF_STRING | MF_GRAYED, 0, L"Loading Windows commands...")) {
                separate();
                if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(native_menu), L"Windows commands")) {
                    DestroyMenu(native_menu);
                } else {
                    native_attached = true;
                    lazy.menu = native_menu;
                }
            } else {
                DestroyMenu(native_menu);
            }
        }
        ShellMenuFrame forwarding(active_shell_frames_, native_attached ? &lazy : nullptr);
        struct SessionOwner final {
            VersionMenuSession*& active;
            VersionMenuSession* previous;
            HHOOK hook = nullptr;
            Impl* previous_target;
            ~SessionOwner() {
                if (hook) { UnhookWindowsHookEx(hook); }
                active = previous;
                menu_key_target_ = previous_target;
            }
        } tracking{active_version_menu_, active_version_menu_, nullptr, menu_key_target_};
        active_version_menu_ = &session;
        menu_key_target_ = this;
        tracking.hook = SetWindowsHookExW(WH_MSGFILTER, version_menu_filter, nullptr, GetCurrentThreadId());
        if (!tracking.hook) { log_.result("Version menu keyboard context unavailable", HRESULT_FROM_WIN32(GetLastError())); }
        std::optional<launcher::PopupMenuDrawing> drawing;
        if (!installed_versions.empty()) {
            launcher::PopupMenuDrawingOptions options;
            options.heading_cue = L"Choose…";
            options.heading_alternate_measure = kChooseDefaultVersionHeading;
            drawing.emplace(window_, menu, dpi_, reinterpret_cast<ULONG_PTR>(kInstalledVersionsHeading), lazy.menu, options);
            session.drawing = &*drawing;
        }
        SetForegroundWindow(window_);
        const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTBUTTON,
            screen.x, screen.y, window_, nullptr);
        if (window_ && session.heading_cue_due != 0) { KillTimer(window_, kVersionHeadingCueTimer); }
        session.heading_cue_due = 0;
        session.drawing = nullptr;
        drawing.reset();
        const auto chosen_default = window_ && command == kIconChooseVersionCommand
            ? choose_default_version(session, screen, lazy.menu) : std::nullopt;
        scenario_checkpoint("menu-chain-closed");
        if (window_ != nullptr) {
            if (chosen_default) { change_default_version(session.source, chosen_default); }
            else if (session.choice) { dispatch_version_menu_choice(session, icons_[index].label); }
            else if (command == kIconLatestCommand) { change_default_version(session.source, std::nullopt); }
            else if (command == kIconOpenCommand) { launch_icon(index, {}, true, false, nullptr, &prepared); }
            else if (command == kIconAlternateCommand) { launch_icon(index, {}, true, false, nullptr, nullptr, true); }
            else if (command == kIconAdministratorCommand && administrator) { launch_icon(index, u8"runas", true, false, nullptr, &prepared); }
            else if (command == kIconRevealCommand && reveal) { launch_icon(index, {}, true, true, nullptr, &prepared); }
            else if (command >= kIconVersionFirst && command < kIconVersionFirst + version_count) {
                launch_icon(index, {}, true, false, &installed_versions[command - kIconVersionFirst]);
            }
            else if (command >= kIconConfiguredFirst && command < kIconConfiguredFirst + verb_count) {
                const auto& verb = item.context_verbs[command - kIconConfiguredFirst].verb;
                launch_icon(index, verb, true, false, nullptr, &prepared);
            } else if (lazy.shell && lazy.shell->owns(command)) {
                const auto canonical = lazy.shell->verb(command);
                // These two verbs use Launcher preparation to retain arguments
                // and shortcut working-directory behavior even in the submenu.
                if (_wcsicmp(canonical.c_str(), L"open") == 0 || _wcsicmp(canonical.c_str(), L"runas") == 0) {
                    launch_icon(index, utf8(canonical), true, false, nullptr, &prepared);
                } else {
                    const HRESULT invoked = invoke_shell_command(lazy, command, screen, prepared);
                    if (FAILED(invoked) && invoked != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                        log_.result("Windows icon command failed", invoked);
                        MessageBoxW(window_, L"Windows could not complete this command.",
                            L"Launcher", MB_OK | MB_ICONERROR);
                    }
                }
            }
        }
    } catch (const std::exception& error) {
        log_.write("Icon context menu failed: ", error.what());
    }
    if (window_ != nullptr) {
        menu_active_ = false;
        finish_version_discovery();
        peek_.set_menu_open(false);
        pointer_changed(pointer_inside());
        sync_icon_tooltips();
        sync_hover();
        PostMessageW(window_, WM_NULL, 0, 0);
    }
}

void Window::Impl::decorate_context_menu(HMENU menu, std::initializer_list<std::pair<UINT, launcher::MenuIcon>> icons)
{
    MENUINFO style{sizeof(style)};
    style.fMask = MIM_STYLE;
    style.dwStyle = MNS_CHECKORBMP;
    SetMenuInfo(menu, &style);
    for (const auto [command, icon] : icons) {
        try {
            MENUITEMINFOW row{sizeof(row)};
            row.fMask = MIIM_BITMAP;
            row.hbmpItem = menu_icons_.get(icon, dpi_);
            if (!SetMenuItemInfoW(menu, command, FALSE, &row)) {
                log_.result("Set menu icon", HRESULT_FROM_WIN32(GetLastError()));
            }
        } catch (const std::exception& error) {
            log_.write("Menu icon ", std::to_string(command), " unavailable: ", error.what());
        }
    }
}

std::wstring Window::Impl::about_menu_label(const std::wstring& version, std::wstring_view folder_label,
    std::wstring_view file_label) const
{
    constexpr std::wstring_view label = L"About…";
    auto text = std::wstring(label) + L"\u2003v." + version;
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_)) { return text; }
    const struct MenuFontDC {
        HWND owner;
        HFONT font;
        HDC dc = GetDC(owner);
        HGDIOBJ previous = dc && font ? SelectObject(dc, font) : nullptr;
        ~MenuFontDC()
        {
            if (previous && previous != HGDI_ERROR) { SelectObject(dc, previous); }
            if (dc) { ReleaseDC(owner, dc); }
            if (font) { DeleteObject(font); }
        }
    } measurement{window_, CreateFontIndirectW(&metrics.lfMenuFont)};
    if (!measurement.previous || measurement.previous == HGDI_ERROR) { return text; }
    const auto width = [dc = measurement.dc](std::wstring_view value) {
        if (value.empty()) { return 0L; }
        RECT bounds{};
        DrawTextW(dc, value.data(), static_cast<int>(value.size()), &bounds, DT_CALCRECT | DT_SINGLELINE);
        return bounds.right;
    };
    // Fit the complete label to the native text area. Each narrower
    // space takes up what the previous width couldn't fill.
    const auto limit = std::max(width(folder_label), width(file_label));
    auto measured = width(text);
    auto insert_at = label.size() + 1;
    for (const auto space : {L'\u2003', L'\u2009', L'\u200a'}) { // Em, thin, and hair.
        for (;;) {
            text.insert(insert_at, 1, space);
            const auto candidate = width(text);
            if (candidate > limit || candidate <= measured) {
                text.erase(insert_at, 1);
                break;
            }
            measured = candidate;
            ++insert_at;
        }
    }
    return text;
}

void Window::Impl::context_menu(LPARAM position)
{
    if (interaction_hold_) {
        return;
    }
    POINT screen{};
    if (position == -1) {
        const auto anchor = peek_.state() == launcher::DockState::collapsed
            ? D2D1::Point2F((tabs_[active_tab_].bounds.left + tabs_[active_tab_].bounds.right) / 2.0F,
                (tabs_[active_tab_].bounds.top + tabs_[active_tab_].bounds.bottom) / 2.0F)
            : D2D1::Point2F(panel_bounds_.left + 6.0F, panel_bounds_.top + 6.0F);
        screen = POINT{pixels(anchor.x * fit_scale_, dpi_) - render_offset_px_.x,
            pixels(anchor.y * fit_scale_, dpi_) - render_offset_px_.y};
        ClientToScreen(window_, &screen);
    } else {
        screen = POINT{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    }
    POINT client = screen;
    ScreenToClient(window_, &client);
    const float scale = 96.0F / static_cast<float>(dpi_) / fit_scale_;
    const D2D1_POINT_2F point = D2D1::Point2F(
        static_cast<float>(client.x + render_offset_px_.x) * scale,
        static_cast<float>(client.y + render_offset_px_.y) * scale);
    if (peek_.state() == launcher::DockState::expanded) {
        for (std::size_t index = 0; index < icons_.size(); ++index) {
            if (contains(icons_[index].bounds, point)) {
                icon_context_menu(index, screen);
                return;
            }
        }
    }
    const bool extended = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    LazyShellMenu config_shell{window_, config_path_.native(), nullptr, extended};
    OwnedPopupMenu dock_menu;
    const HMENU menu = dock_menu.menu;
    if (menu == nullptr) {
        return;
    }
    ComPtr<IWICBitmap> snapshot;
    const UINT snapshot_dpi = dpi_;
    if (extended) {
        const HRESULT result = copy_window_image(snapshot);
        if (FAILED(result)) { log_.result("Window snapshot copy failed", result); }
        AppendMenuW(menu, MF_STRING | (snapshot ? 0U : MF_GRAYED), kSnapshotCommand, L"Save window snapshot");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING, kEditConfigurationCommand, L"Edit configuration");
    constexpr wchar_t folder_label[] = L"Open configuration folder";
    AppendMenuW(menu, MF_STRING, kConfigurationFolderCommand, folder_label);
    auto file_label = config_path_.filename().native() + L" file";
    for (std::size_t ampersand = 0; (ampersand = file_label.find(L'&', ampersand)) != std::wstring::npos; ampersand += 2) {
        file_label.insert(ampersand, 1, L'&');
    }
    {
        OwnedPopupMenu submenu;
        MENUITEMINFOW row{sizeof(row)};
        row.fMask = MIIM_ID | MIIM_STRING | MIIM_SUBMENU;
        row.wID = kConfigurationFileMenu;
        row.dwTypeData = file_label.data();
        row.hSubMenu = submenu.menu;
        if (submenu.menu && AppendMenuW(submenu.menu, MF_STRING | MF_GRAYED, 0, L"Loading Windows commands...") &&
                InsertMenuItemW(menu, static_cast<UINT>(GetMenuItemCount(menu)), TRUE, &row)) {
            config_shell.menu = std::exchange(submenu.menu, nullptr);
        }
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kAdjustmentsCommand, L"Adjust sizes...");
    const auto& build = launcher::current_build_info();
    const auto about_label = about_menu_label(build.file_version, folder_label, config_shell.menu ? file_label : std::wstring_view{});
    AppendMenuW(menu, MF_STRING, kAboutCommand, about_label.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kHideCommand, L"Hide");
    AppendMenuW(menu, MF_STRING | (restart_worker_.joinable() ? MF_GRAYED : 0U), kRestartCommand, L"Restart / Reload");
    AppendMenuW(menu, MF_STRING, kQuitCommand, L"Quit");
    decorate_context_menu(menu, {
        {kEditConfigurationCommand, launcher::MenuIcon::edit},
        {kConfigurationFolderCommand, launcher::MenuIcon::folder},
        {kConfigurationFileMenu, launcher::MenuIcon::configuration_file},
        {kAboutCommand, launcher::MenuIcon::information},
        {kRestartCommand, launcher::MenuIcon::restart},
        {kQuitCommand, launcher::MenuIcon::quit}});
    // Save screen coordinates before menu-open expands a collapsed dock.
    menu_active_ = true;
    clear_icon_tooltips();
    peek_.set_menu_open(true);
    apply_state();
    sync_timer();
    SetForegroundWindow(window_);
    UINT command = 0;
    {
        ShellMenuFrame forwarding(active_shell_frames_, config_shell.menu ? &config_shell : nullptr);
        command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
            screen.x, screen.y, window_, nullptr);
    }
    if (window_ == nullptr) {
        return;
    }
    if (command == kHideCommand) {
        hide_to_taskbar();
        return;
    }
    if (command == kQuitCommand) {
        log_.write("Quit selected from dock context menu.");
        DestroyWindow(window_);
    } else {
        if (command == kRestartCommand) {
            try {
                start_restart();
            } catch (const std::exception& error) {
                const auto text = utf16(error.what());
                MessageBoxW(window_, text.c_str(), L"Cannot restart Launcher", MB_OK | MB_ICONERROR);
            }
            if (window_ == nullptr) { return; }
        }
        // Keep the dock revealed while Shell error dialogs run a modal loop.
        if (command == kEditConfigurationCommand || command == kConfigurationFolderCommand) {
            if (command == kEditConfigurationCommand) { edit_configuration(config_path_); }
            else { open_configuration_folder(); }
            if (window_ == nullptr) {
                return;
            }
        } else if (config_shell.shell && config_shell.shell->owns(command)) {
            const HRESULT invoked = config_shell.shell->invoke(command, screen, {}, config_directory_.native());
            if (window_ == nullptr) { return; }
            if (FAILED(invoked) && invoked != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                log_.result("Windows configuration file command failed", invoked);
                MessageBoxW(window_, L"Windows could not complete this command.",
                    L"Launcher", MB_OK | MB_ICONERROR);
                if (window_ == nullptr) { return; }
            }
        } else if (command == kSnapshotCommand && snapshot) {
            save_window_snapshot(snapshot.Get(), snapshot_dpi);
            if (window_ == nullptr) { return; }
        } else if (command == kAdjustmentsCommand) {
            adjust_sizes();
            if (window_ == nullptr) {
                return;
            }
        } else if (command == kAboutCommand) {
            const auto update_status = files_.portable() ? L"Last checked for updates: never" : launcher::last_automatic_check_text();
            launcher::AboutReviewStatus review_status(files_);
            if (launcher::show_about(window_, build, [&review_status](HWND dialog) {
                    review_status.attach(dialog);
                }, [this](HWND dialog) {
                    return launcher::check_for_updates(dialog, files_);
                }, update_status, installation_status(files_.installation_scope())) == -1) {
                log_.result("About dialog failed", HRESULT_FROM_WIN32(GetLastError()));
            }
            if (window_ == nullptr) { return; }
        }
        menu_active_ = false;
        peek_.set_menu_open(false);
        pointer_changed(pointer_inside());
        sync_icon_tooltips();
        PostMessageW(window_, WM_NULL, 0, 0);
    }
}

} // namespace launcher::app
