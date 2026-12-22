// Launcher - src/window.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <cstdlib>
#include <exception>
#include <stdexcept>
#endif

#include "window_impl.hpp"
#include "window_messages.hpp"
#include "win32/command_argument.hpp"
#include "application_text.hpp"
#include "launcher/adobe_cc.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher/popup_menu.hpp"
#include "launcher_resource.h"
#include "launcher_version.h"
#include "window_geometry.hpp"

#if LAUNCHER_VERSION_TEST_HOOKS
#include "launcher/version_scenarios.hpp"
#endif

namespace launcher::app {

namespace {

constexpr int kSnapshotHotkey = 1;
constexpr UINT_PTR kDiagnosticTimer = 50;
constexpr UINT_PTR kUpdaterTimer = 56;
constexpr std::uint64_t kLaunchRevealGraceMs = 2000;
constexpr wchar_t kWindowClass[] = L"Launcher.DrawingPrototype.Window";

struct OwnedWindow final {
    HWND window{};
    DWORD process_id{};
    jmd::OwnedHandle process;
};

struct StopContext final {
    std::wstring executable;
    std::vector<OwnedWindow> windows;
    bool inspection_failed = false;
};

BOOL CALLBACK find_owned_window(HWND window, LPARAM parameter)
{
    auto& context = *reinterpret_cast<StopContext*>(parameter);
    const auto process_id = Window::drawer_process(window);
    if (process_id == 0 || process_id == GetCurrentProcessId()) {
        return TRUE;
    }
    auto process = jmd::hold(OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, process_id));
    if (!process) {
        context.inspection_failed = true;
        return TRUE;
    }
    std::array<wchar_t, 32768> path{};
    DWORD length = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &length)) {
        context.inspection_failed = true;
        return TRUE;
    }
    if (_wcsicmp(context.executable.c_str(), path.data()) == 0) {
        context.windows.push_back(OwnedWindow{window, process_id, std::move(process)});
    }
    return TRUE;
}

} // namespace

Window::Window(HINSTANCE instance, launcher::Configuration configuration,
    std::filesystem::path config_path, launcher::FileLookup files, Log& log, launcher::NativeBackgroundExecutor& background
#if LAUNCHER_VERSION_TEST_HOOKS
    , std::shared_ptr<launcher::VersionScenarios> scenario, std::filesystem::path scenario_path
#endif
    )
    : impl_(std::make_unique<Impl>(instance, std::move(configuration), std::move(config_path), std::move(files), log, background
#if LAUNCHER_VERSION_TEST_HOOKS
        , std::move(scenario), std::move(scenario_path)
#endif
        ))
{
}

Window::~Window() = default;

HRESULT Window::initialize(bool smoke_test, bool test_ui, bool restart_pending, bool report_runtime_errors, bool monitor_startup)
{
    return impl_->initialize(smoke_test, test_ui, restart_pending, report_runtime_errors, monitor_startup);
}

void Window::enable_instance_requests(bool recovered, const std::wstring& scope)
{
    impl_->enable_instance_requests(recovered, scope);
}

void Window::show_recovery(const launcher::ConfigError& error)
{
    impl_->show_recovery(error);
}

void Window::show_pending_runtime_error()
{
    impl_->show_pending_runtime_error();
}

void Window::reveal_after_restart()
{
    impl_->reveal_after_restart();
}

void Window::collect_background()
{
    impl_->collect_background();
}

void Window::adopt_background()
{
    impl_->adopt_background();
}

void Window::process_reloads()
{
    impl_->process_reloads();
}

void Window::enable_snapshot_hotkey()
{
    impl_->enable_snapshot_hotkey();
}

HRESULT Window::render_preview(const std::filesystem::path& path, std::size_t page)
{
    return impl_->render_preview(path, page);
}

HRESULT Window::smoke_test()
{
    return impl_->smoke_test();
}

#if LAUNCHER_VERSION_TEST_HOOKS
void Window::scenario_control(const launcher::VersionScenarioCommand& command)
{
    impl_->scenario_control(command);
}
#endif

DWORD Window::drawer_process(HWND window) noexcept
{
    // One extra character distinguishes a longer class with the same prefix.
    wchar_t name[std::size(kWindowClass) + 1];
    const int length = GetClassNameW(window, name, static_cast<int>(std::size(name)));
    if (!length || std::wstring_view(name, length) != kWindowClass)  return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid;
}

int Window::stop_owned_instances(const std::filesystem::path& executable, Log& log)
{
    StopContext context{executable.wstring(), {}, false};
    if (!EnumWindows(find_owned_window, reinterpret_cast<LPARAM>(&context)) ||
        context.inspection_failed) {
        log.write("Stop failed: cannot safely inspect all matching launcher windows.");
        return 2;
    }
    bool success = true;
    for (const auto& owned : context.windows) {
        try {
            launcher::InstanceConnection(owned.window, owned.process_id, 2000).shutdown();
        } catch (const std::exception&) {
            if (WaitForSingleObject(owned.process.get(), 0) != WAIT_OBJECT_0) {
                log.write("Stop failed: launcher did not accept graceful close.");
                success = false;
                continue;
            }
        }
        if (WaitForSingleObject(owned.process.get(), 5000) != WAIT_OBJECT_0) {
            log.write("Stop failed: launcher process did not exit within five seconds.");
            success = false;
        }
    }
    log.write(success ? "Graceful stop complete." : "Graceful stop incomplete.");
    return success ? 0 : 2;
}

Window::Impl::Impl(HINSTANCE instance, launcher::Configuration configuration,
    std::filesystem::path config_path, launcher::FileLookup files, Log& log, launcher::NativeBackgroundExecutor& background
#if LAUNCHER_VERSION_TEST_HOOKS
    , std::shared_ptr<launcher::VersionScenarios> scenario, std::filesystem::path scenario_path
#endif
    )
    : instance_(instance), configuration_(std::move(configuration)),
      layout_(launcher::layout_configuration(configuration_)),
      peek_(configuration_.dock.auto_hide),
      config_path_(std::move(config_path)),
      config_directory_(config_path_.parent_path()),
      files_(std::move(files)),
      runtime_path_(files_.runtime_path(config_path_)), log_(log), background_(background)
{
#if LAUNCHER_VERSION_TEST_HOOKS
    scenario_ = std::move(scenario);
    scenario_path_ = std::move(scenario_path);
#endif
    auto patterns = std::make_shared<std::map<launcher::VersionSearchKey, std::filesystem::path>>();
    for (const auto& tab : configuration_.tabs) {
        for (const auto& item : tab.items) {
            if (const auto key = version_search(item)) {
                patterns->try_emplace(*key, key->kind == launcher::VersionSearchKind::target_pattern
                    ? *launcher::version_target_pattern(*item.launch, config_directory_) : std::filesystem::path{});
            }
            if (item.shift_launch && item.shift_launch->handler == u8"adobeCC") {
                patterns->try_emplace(launcher::adobe_cc_search_key(*item.shift_launch, config_directory_), std::filesystem::path{});
            }
        }
    }
    for (const auto& [key, pattern] : *patterns) { version_keys_.push_back(key); }
    launcher::VersionDiscoveryService::Scanner scan = [patterns](const auto& key) {
        if (key.kind == launcher::VersionSearchKind::adobe_catalog) {
            return launcher::scan_adobe_cc_catalog(key);
        }
        return launcher::scan_target_versions_detailed(patterns->at(key));
    };
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) { scan = scenario_->scanner(); }
#endif
    filesystem_diagnostics_ = std::make_shared<FilesystemDiagnostics>(log_.filesystem_error_path(), files_);
    versions_ = std::make_unique<launcher::VersionDiscoveryService>([scan = std::move(scan), errors = filesystem_diagnostics_](const auto& key) {
        auto result = scan(key);
        // Write before publication, independently of UI adoption or whether
        // the binding still exists. Captures own the journal during shutdown.
        if (!errors->journal.append(result.diagnostics)) { errors->write_failed.store(true, std::memory_order_relaxed); }
        return result;
    }, background_);
    versions_->set_searches(version_keys_);
}

Window::Impl::~Impl()
{
    background_.stop_admission();
    cancel_version_intents();
    versions_->deactivate();
    restart_worker_.request_stop();
    if (restart_worker_.joinable()) { restart_worker_.join(); }
    remove_hooks();
    destroy_icon_tooltips();
    if (window_ != nullptr && IsWindow(window_)) {
        DestroyWindow(window_);
    }
    if (large_window_icon_ != nullptr) { DestroyIcon(large_window_icon_); }
    if (small_window_icon_ != nullptr) { DestroyIcon(small_window_icon_); }
}

HRESULT Window::Impl::initialize(bool smoke_test, bool test_ui, bool restart_pending, bool report_runtime_errors, bool monitor_startup)
{
    smoke_mode_ = smoke_test;
    test_ui_mode_ = test_ui;
    restart_pending_ = restart_pending;
    diagnostics_enabled_ = test_ui && !smoke_test;
    initial_foreground_ = GetForegroundWindow();
    desktop_icons_ = launcher::sample_desktop_icon_size();
    log_desktop_icon_baseline();
    std::optional<std::string> runtime_error;
    if (!smoke_mode_) {
        try {
            const auto runtime = launcher::load_runtime_adjustments(runtime_path_, files_);
            auto versions = launcher::load_active_versions(runtime_path_, files_);
            // Validate composition before accepting stored adjustments.
            (void)launcher::resolve_effective_settings(configuration_, runtime,
                desktop_icons_.size_dip, dpi_);
            runtime_ = runtime;
            active_versions_ = std::move(versions);
            log_.write("Runtime settings: ", runtime_path_.native(), ".");
        } catch (const std::exception& error) {
            log_.write("Runtime settings could not be fully applied; file preserved: ", error.what());
            runtime_ = {};
            active_versions_.clear();
            jmd::try_diagnostic([&] { runtime_error = error.what(); });
        }
    }
    HRESULT result = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
        d2d_factory_.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    result = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(write_factory_.GetAddressOf()));
    if (FAILED(result)) {
        return result;
    }
    result = CoCreateInstance(CLSID_WICImagingFactory2, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic_factory_.GetAddressOf()));
    if (FAILED(result)) {
        return result;
    }
    icon_images_.initialize(wic_factory_.Get());
    menu_icons_.initialize(wic_factory_.Get());
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = dispatch;
    window_class.hInstance = instance_;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // LoadIcon's shared class default is owned by Windows. Per-window,
    // DPI-sized icons below are separate owned handles.
    window_class.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_LAUNCHER));
    window_class.lpszClassName = kWindowClass;
    if (RegisterClassExW(&window_class) == 0) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    monitor_ = select_monitor(true).value();
    const DWORD extended_style = WS_EX_NOACTIVATE | WS_EX_TOPMOST |
        (test_ui ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW) |
        WS_EX_LAYERED;
    window_ = CreateWindowExW(extended_style, kWindowClass,
        L"Launcher " LAUNCHER_VERSION_WSTRING, WS_POPUP,
        monitor_.information.rcWork.left + 1, monitor_.information.rcWork.top + 1,
        1, 1, nullptr, nullptr, instance_, this);
    if (window_ == nullptr) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    dpi_ = GetDpiForWindow(window_);
    if (!smoke_mode_ && configuration_.auto_reload) { watch_configuration(); }
    update_window_icons();
    bool notices_enabled = !smoke_mode_ && !test_ui_mode_;
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) { notices_enabled = !smoke_mode_ && scenario_->notifications_enabled(); }
#endif
    if (notices_enabled) {
        filesystem_notification_ = std::make_unique<launcher::AppNotification>(background_.completion_event());
        const auto registration = filesystem_notification_->register_server(jmd::module_filename(), LAUNCHER_VERSION_TEST_HOOKS != 0);
        if (FAILED(registration)) { log_.result("Filesystem notification registration failed", registration); }
    }
    try {
        effective_ = launcher::resolve_effective_settings(configuration_, runtime_,
            desktop_icons_.size_dip, dpi_);
    } catch (const std::exception& error) {
        if (smoke_mode_) { throw; }
        log_.write("Runtime adjustments ignored at display DPI; file preserved: ", error.what());
        runtime_ = {};
        active_versions_.clear();
        jmd::try_diagnostic([&] { runtime_error = error.what(); });
        effective_ = launcher::resolve_effective_settings(configuration_, runtime_,
            desktop_icons_.size_dip, dpi_);
    }
    runtime_.thickness_dip = effective_.thickness_dip;
    create_text_format();
    calculate_layout();
    update_placement();
    load_icons();
    create_icon_tooltips();
    if (!smoke_mode_) {
        install_hooks();
        peek_.set_suppressed(display_state().fullscreen);
    }
    apply_state(true);
    if (restart_pending_ || monitor_startup) {
        result = render();
        if (result == D2DERR_RECREATE_TARGET) { result = render(); }
        if (FAILED(result)) { return result; }
    }
    if (diagnostics_enabled_) {
        diagnostics_started_ = GetTickCount64();
        SetTimer(window_, kDiagnosticTimer, 5000, nullptr);
    }
    if (!smoke_mode_ && !test_ui_mode_ && !files_.portable()) {
        SetTimer(window_, kUpdaterTimer, 1000, nullptr);
    }
    log_.write("Drawing initialized; dpi=", dpi_,
        ", grid=", layout_.columns, "x",
        layout_.rows, ", icon-count=",
        icons_.size(), ".");
    if (!smoke_mode_ && !configuration_.grid.icon_size_dip) {
        taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");
        connect_desktop_icon_events();
    }
    if (runtime_error && report_runtime_errors) {
        jmd::try_diagnostic([&] {
            pending_runtime_error_ = L"Could not load saved runtime settings.\n\n" + runtime_path_.wstring() +
                L"\n\n" + diagnostic_text(*runtime_error) + L"\n\nLauncher will use the settings from its configuration. The runtime file was left unchanged.";
        });
    }
    return S_OK;
}

void Window::Impl::show_pending_runtime_error()
{
    if (pending_runtime_error_.empty() || window_ == nullptr) { return; }
    const auto message = std::exchange(pending_runtime_error_, {});
    MessageBoxW(window_, message.c_str(), L"Launcher runtime settings", MB_OK | MB_ICONERROR);
}

void Window::Impl::reveal_after_restart()
{
    restart_pending_ = false;
    sync_version_activation();
    admit_item_presentations();
    if (peek_.state() != launcher::DockState::suppressed) { ShowWindow(window_, SW_SHOWNOACTIVATE); }
    InvalidateRect(window_, nullptr, FALSE);
    sync_icon_tooltips();
}

void Window::Impl::reveal_from_launch()
{
    if (display_layout_failed_) { return; }
    restore_from_taskbar();
    peek_.pointer_changed(pointer_inside());
    peek_.reveal();
    // The shortcut may be far from the dock. Give the user time to reach it
    // before normal auto-hide resumes.
    launch_reveal_until_ = GetTickCount64() + kLaunchRevealGraceMs;
    cancel_timer();
    apply_state();
    sync_timer();
}

void Window::Impl::collect_background()
{
    background_.reset_completion();
    if (filesystem_notification_) {
        if (const auto journal = filesystem_notification_->take_activation()) { open_filesystem_error_log(*journal); }
    }
    finish_version_discovery();
    finish_launch();
    background_.reap_exited();
}

void Window::Impl::adopt_background()
{
    // A completion may have been collected while an interaction held its
    // presentation. Reconsider it when ordinary message dispatch returns.
    adopt_version_results();
    collect_item_presentations();
    adopt_item_presentations();
    finish_launch();
}

void Window::Impl::enable_snapshot_hotkey()
{
    // Called only after a restart's parent has exited and released its key.
    snapshot_hotkey_registered_ = RegisterHotKey(window_, kSnapshotHotkey,
        MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F11) != FALSE;
    if (snapshot_hotkey_registered_) {
        log_.write("Window snapshot shortcut registered: Ctrl+Alt+Shift+F11.");
    } else {
        log_.result("Window snapshot shortcut unavailable; Shift context-menu capture remains available",
            HRESULT_FROM_WIN32(GetLastError()));
    }
}

#if LAUNCHER_VERSION_TEST_HOOKS
void Window::Impl::scenario_control(const launcher::VersionScenarioCommand& command)
{
    if (!scenario_) { return; }
    switch (command.kind) {
    case launcher::VersionScenarioCommandKind::close:
        SendMessageW(window_, WM_CLOSE, 0, 0);
        break;
    case launcher::VersionScenarioCommandKind::restart:
        start_restart();
        break;
    case launcher::VersionScenarioCommandKind::select_page:
        if (!select_tab(command.page)) { scenario_->checkpoint("page-index-rejected"); }
        break;
    case launcher::VersionScenarioCommandKind::checkpoint:
        scenario_->checkpoint("ui-checkpoint");
        break;
    case launcher::VersionScenarioCommandKind::activate_item:
        if (command.page < icons_.size()) { launch_icon(command.page); }
        else { scenario_->checkpoint("icon-index-rejected"); }
        break;
    case launcher::VersionScenarioCommandKind::open_icon_menu:
        if (command.page < icons_.size()) {
            const auto rectangle = icon_client_px_rect(icons_[command.page]);
            POINT screen{(rectangle.left + rectangle.right) / 2, (rectangle.top + rectangle.bottom) / 2};
            ClientToScreen(window_, &screen);
            icon_context_menu(command.page, screen);
        } else { scenario_->checkpoint("menu-index-rejected"); }
        break;
    case launcher::VersionScenarioCommandKind::fatal_error:
        break; // The outer message pump throws after receiving this command.
    }
}
#endif

void Window::Impl::scenario_checkpoint(std::string_view stage)
{
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) { scenario_->checkpoint(stage); }
#else
    static_cast<void>(stage);
#endif
}

void Window::Impl::update_window_icons()
{
    const auto load = [this](int width_metric, int height_metric) {
        return static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_LAUNCHER), IMAGE_ICON,
            GetSystemMetricsForDpi(width_metric, dpi_), GetSystemMetricsForDpi(height_metric, dpi_),
            LR_DEFAULTCOLOR));
    };
    // LR_SHARED caches by resource name and can return the wrong size for
    // a later request. Load two owned handles to retain the optical variants.
    const HICON large_icon = load(SM_CXICON, SM_CYICON);
    const HICON small_icon = load(SM_CXSMICON, SM_CYSMICON);
    if (large_icon == nullptr || small_icon == nullptr) {
        if (large_icon != nullptr) { DestroyIcon(large_icon); }
        if (small_icon != nullptr) { DestroyIcon(small_icon); }
        throw std::runtime_error("Cannot load the Launcher window icons.");
    }
    SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large_icon));
    SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon));
    const HICON old_large = std::exchange(large_window_icon_, large_icon);
    const HICON old_small = std::exchange(small_window_icon_, small_icon);
    if (old_large != nullptr) { DestroyIcon(old_large); }
    if (old_small != nullptr) { DestroyIcon(old_small); }
}

void Window::Impl::report_diagnostics(bool closing) noexcept
{
    if (!diagnostics_enabled_ ||
        (closing ? diagnostics_final_reported_ : diagnostics_reported_)) {
        return;
    }
    if (closing) {
        diagnostics_final_reported_ = true;
    } else {
        diagnostics_reported_ = true;
    }
    KillTimer(window_, kDiagnosticTimer);
    log_.write("UI diagnostic after-ms=", GetTickCount64() - diagnostics_started_,
        "; final=", (closing ? "yes" : "no"),
        "; paints=", diagnostics_.paints,
        "; paint-failures=", diagnostics_.paint_failures,
        "; mouse-moves=", diagnostics_.mouse_moves,
        "; mouse-leaves=", diagnostics_.mouse_leaves,
        "; timers=", diagnostics_.timers,
        "; timer-starts=", diagnostics_.timer_starts,
        "; sizes=", diagnostics_.sizes,
        "; dpi=", diagnostics_.dpi_changes,
        "; reconfigure=", diagnostics_.reconfigurations,
        "; state-applications=", diagnostics_.state_applications,
        "; winevents=", diagnostics_.winevents,
        "; foreground=", diagnostics_.foreground_events,
        "; location=", diagnostics_.location_events,
        "; show=", diagnostics_.show_events,
        "; hide=", diagnostics_.hide_events,
        "; destroy=", diagnostics_.destroy_events,
        "; reorder=", diagnostics_.reorder_events,
        "; fullscreen-filtered=", diagnostics_.fullscreen_filtered,
        "; fullscreen-coalesced=", diagnostics_.fullscreen_coalesced,
        "; fullscreen-messages=", diagnostics_.fullscreen_messages,
        "; fullscreen-scans=", diagnostics_.fullscreen_scans,
        "; windows-visited=", diagnostics_.windows_visited, ".");
}

void Window::Impl::set_interaction_hold(bool hold)
{
    clear_icon_tooltips();
    interaction_hold_ = hold;
    cancel_timer();
    cancel_gap_tracking();
    cancel_pointer_tracking();
    if (hold) {
        peek_.set_suppressed(false);
        peek_.set_menu_open(true);
        apply_state();
    } else if (window_ != nullptr) {
        peek_.set_menu_open(false);
        check_fullscreen();
        sync_icon_tooltips();
    }
}

void Window::Impl::hide_to_taskbar()
{
    if (hidden_to_taskbar_ || taskbar_transition_) { return; }
    finish_drag(false);
    hidden_to_taskbar_ = true;
    taskbar_transition_ = true;
    sync_version_activation();
    menu_active_ = false;
    peek_.set_menu_open(false);
    peek_.pointer_changed(false);
    cancel_motion();
    cancel_timer();
    cancel_gap_tracking();
    cancel_pointer_tracking();
    clear_icon_tooltips();
    // Hide before changing taskbar eligibility so Explorer sees the new style.
    ShowWindow(window_, SW_HIDE);
    const auto extended = GetWindowLongPtrW(window_, GWL_EXSTYLE);
    SetWindowLongPtrW(window_, GWL_EXSTYLE,
        (extended | WS_EX_APPWINDOW) & ~static_cast<LONG_PTR>(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
    const auto style = GetWindowLongPtrW(window_, GWL_STYLE);
    SetWindowLongPtrW(window_, GWL_STYLE, style | WS_SYSMENU | WS_MINIMIZEBOX);
    if (!SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
        throw std::runtime_error("Cannot minimize Launcher to the taskbar.");
    }
    ShowWindow(window_, SW_SHOWMINNOACTIVE);
    taskbar_transition_ = false;
    log_.write("Launcher hidden to the taskbar.");
}

void Window::Impl::restore_from_taskbar()
{
    if (!hidden_to_taskbar_ || taskbar_transition_) { return; }
    taskbar_transition_ = true;
    ShowWindow(window_, SW_HIDE);
    const auto extended = GetWindowLongPtrW(window_, GWL_EXSTYLE);
    SetWindowLongPtrW(window_, GWL_EXSTYLE,
        (extended & ~static_cast<LONG_PTR>(WS_EX_APPWINDOW | WS_EX_TOOLWINDOW)) |
            WS_EX_NOACTIVATE | (test_ui_mode_ ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW));
    const auto style = GetWindowLongPtrW(window_, GWL_STYLE);
    SetWindowLongPtrW(window_, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_SYSMENU | WS_MINIMIZEBOX));
    if (!SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
        throw std::runtime_error("Cannot restore the Launcher dock.");
    }
    // Clear native minimization without stealing focus. Synchronous resize
    // messages during this transition must not start another restoration.
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    hidden_to_taskbar_ = false;
    taskbar_transition_ = false;
    peek_ = launcher::PeekController(configuration_.dock.auto_hide);
    if (interaction_hold_) { peek_.set_menu_open(true); }
    refresh_display();
    log_.write("Launcher restored from the taskbar.");
}

void Window::Impl::enable_instance_requests(bool recovered, const std::wstring& scope)
{
    std::wstring arguments;
    if (files_.explicitly_named()) { arguments = L"--config " + win32::quote_command_argument(config_path_.wstring()); }
    if (test_ui_mode_) { arguments += arguments.empty() ? L"--test-ui" : L" --test-ui"; }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) {
        if (!arguments.empty()) { arguments += L" "; }
        arguments += L"--version-scenario " + win32::quote_command_argument(scenario_path_.wstring());
    }
#endif
    // Both menu Restart and external updaters use this same normalized
    // argument text. Temporary restart handles and one-shot modes stay out.
    instance_service_.emplace(window_, std::move(arguments), launcher::InstanceProfile{config_path_.native(), recovered});
    if (!scope.empty()) {
        drawer_scope_ = scope;
        if (!SetPropW(window_, drawer_scope_.c_str(), window_))
            throw jmd::last_error("Register Launcher drawer");
    }
}

void Window::Impl::watch_configuration()
{
    try {
        settings_watcher_.emplace(config_path_, [hwnd = window_](const jmd::FileChanges& changes) {
            // A buffer overflow also calls for rereading our one watched file.
            // Never pass a pointer to the worker's short-lived batch.
            const auto error = changes.reason == jmd::FileChanges::Reason::failed ? changes.error.value() : 0;
            if (!PostMessageW(hwnd, kSettingsChangedMessage, static_cast<WPARAM>(error), 0)) {
                OutputDebugStringW(L"Launcher: could not post configuration change.\n");
            }
        });
        log_.write("Watching configuration: ", config_path_.native());
    } catch (const std::exception& error) {
        log_.write("Cannot watch the configuration. Use Restart / Reload. ", error.what());
    }
}

void Window::Impl::process_reloads()
{
    if (!settings_reload_pending_ && !restart_completion_) { return; }
    if (!window_ || restart_pending_ || menu_active_ || interaction_hold_ || pressed_icon_ ||
            launch_dialog_active_ || !IsWindowEnabled(window_)) { return; }
    finish_restart();
    if (!window_ || !settings_reload_pending_ || restart_worker_.joinable()) { return; }
    settings_reload_pending_ = false;
    try {
        // A save can temporarily remove the name. Keep watching for its return
        // instead of letting default-profile startup create a new starter.
        if (!std::filesystem::exists(config_path_)) {
            log_.write("Configuration removed. Waiting for it to return: ", config_path_.native());
            return;
        }
        log_.write("Configuration changed. Reloading ", config_path_.native());
        start_restart();
    } catch (const std::exception& error) {
        log_.write("Automatic reload could not start. Current dock retained. ", error.what());
    }
}

void Window::Impl::start_restart()
{
    if (!instance_service_ || restart_worker_.joinable())  return;
    const auto executable = jmd::module_filename();
    const std::wstring arguments(instance_service_->restart_arguments());
    const auto completion = std::make_shared<RestartCompletion>();
    // BackgroundLifetime outlives Impl, and Window joins this jthread
    // before that owner can close the shared event. No HWND crosses here.
    const HANDLE notification = background_.completion_event();
    restart_completion_ = completion;
    try {
        restart_worker_ = std::jthread([completion, executable, arguments, notification](std::stop_token stop) {
            try {
                completion->result = completion->replacement.start(executable, arguments, stop,
                    &completion->settings_error);
            } catch (const std::exception& error) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                assign_diagnostic(completion->result.message, error);
            } catch (...) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                jmd::diagnostic_failure();
            }
            completion->ready.store(true, std::memory_order_release);
            if (!SetEvent(notification)) {
                OutputDebugStringW(L"Launcher: restart completion event failed.\n");
                TerminateProcess(GetCurrentProcess(), 0xE0000001U);
                std::abort();
            }
        });
    } catch (...) {
        restart_completion_.reset();
        throw;
    }
    settings_reload_pending_ = false;
    log_.write("Restart requested: current dock remains active until replacement initialization succeeds.");
}

void Window::Impl::finish_restart()
{
    if (!restart_completion_ || !restart_completion_->ready.load(std::memory_order_acquire)) { return; }
    if (restart_worker_.joinable()) { restart_worker_.join(); }
    const auto completion = std::move(restart_completion_);
    if (settings_reload_pending_) {
        // The replacement may have read an earlier save. Leaving it uncommitted
        // cancels that handoff before the outer loop starts a fresh one.
        log_.write("Configuration changed again during restart. Retrying with the latest settings.");
        return;
    }
    auto result = std::move(completion->result);
    if (result.success)  result = completion->replacement.commit();
    if (result.success) {
        log_.write("Restart ready: replacement initialized and waits for this process to exit.");
        SendMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }
    log_.result("Restart failed; current dock retained", result.as_hresult());
    log_.write("Restart failure: ", result.message);
    show_settings_problem(completion->settings_error, result.message, false);
}

void Window::Impl::show_recovery(const launcher::ConfigError& error)
{
    const auto& file = error.source_file.empty() ? config_path_ : error.source_file;
    const auto detail = file.wstring() + L"\n\n" + diagnostic_text(error.what()) +
        L"\n\nYour file is unchanged. Correct it and use Restart / Reload to apply your changes.";
    show_settings_problem({file, error.source_line, error.source_column}, detail, true);
}

void Window::Impl::show_settings_problem(const launcher::SettingsErrorLocation& settings,
    const std::wstring& message, bool recovered)
{
    const auto title = recovered ? L"Launcher configuration recovery" : L"Cannot restart Launcher";
    const auto heading = recovered ? L"Launcher is using the last working profile" : L"Launcher could not load its settings";
    if (!settings.file.empty()) {
        constexpr int edit_button = 100;
        const TASKDIALOG_BUTTON button{edit_button, L"Edit"};
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hwndParent = window_;
        dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        dialog.pszWindowTitle = title;
        dialog.pszMainIcon = recovered ? TD_WARNING_ICON : TD_ERROR_ICON;
        dialog.pszMainInstruction = heading;
        dialog.pszContent = message.c_str();
        dialog.cButtons = 1;
        dialog.pButtons = &button;
        dialog.nDefaultButton = IDCLOSE;
        int selected = 0;
        if (SUCCEEDED(TaskDialogIndirect(&dialog, &selected, nullptr, nullptr))) {
            if (selected == edit_button) { edit_configuration(settings.file, settings.line, settings.column); }
            return;
        }
    }
    MessageBoxW(window_, message.c_str(), title, MB_OK | (recovered ? MB_ICONWARNING : MB_ICONERROR));
}

LRESULT Window::Impl::message(UINT message, WPARAM word, LPARAM parameter)
{
    if (taskbar_created_message_ != 0 && message == taskbar_created_message_) {
        // Explorer may have replaced the desktop view and its connection point.
        reconnect_desktop_icon_events_ = true;
        schedule_display_refresh();
        return 0;
    }
    if (instance_service_ && message == kInstanceRevealMessage) {
        reveal_from_launch();
        return 0;
    }
    if (instance_service_ && instance_service_->handle(message, word, parameter))  return 0;
    if (message == WM_INITMENUPOPUP) {
        const auto popup = reinterpret_cast<HMENU>(word);
        if (active_version_menu_) {
            if (popup == active_version_menu_->root) {
                scenario_checkpoint("root-menu-opened");
                if (active_version_menu_->choosing_default) { scenario_checkpoint("version-chooser-opened"); }
            }
            if (popup == active_version_menu_->child_menu && active_version_menu_->tracking_child) { scenario_checkpoint("child-menu-opened"); }
        }
        initialize_version_page(popup);
        for (auto frame = active_shell_frames_.rbegin(); frame != active_shell_frames_.rend(); ++frame) {
            if (!*frame || (*frame)->menu != popup || (*frame)->initialized) { continue; }
            auto& lazy = **frame;
            lazy.initialized = true;
            DeleteMenu(lazy.menu, 0, MF_BYPOSITION);
            bool available = false;
            try {
                // This apartment owns Shell extensions. Entering Windows
                // commands explicitly is the only operation that binds them.
                lazy.shell = std::make_unique<launcher::ShellContextMenu>(lazy.owner, lazy.target);
                available = lazy.shell->available() && SUCCEEDED(lazy.shell->append(lazy.menu,
                    lazy.first_command, lazy.last_command, lazy.extended)) && GetMenuItemCount(lazy.menu) > 0;
            } catch (const std::exception& error) { log_.write("Windows commands unavailable: ", error.what()); }
            if (!available) {
                while (GetMenuItemCount(lazy.menu) > 0 && DeleteMenu(lazy.menu, 0, MF_BYPOSITION)) {}
                AppendMenuW(lazy.menu, MF_STRING | MF_GRAYED, 0, L"Windows commands unavailable");
            }
            if (active_version_menu_) {
                scenario_checkpoint(lazy.first_command == kIconShellFirst ? "root-shell-opened" : "child-shell-opened");
            }
            break;
        }
    }
    if (message == WM_MENUSELECT) { select_version_menu_row(reinterpret_cast<HMENU>(parameter), LOWORD(word), HIWORD(word)); }
    if (message == WM_MENURBUTTONUP && active_version_menu_) {
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            try { version_row_context_menu(reinterpret_cast<HMENU>(parameter), static_cast<UINT>(word), cursor); }
            catch (const std::exception& error) { log_.write("Version context menu unavailable: ", error.what()); }
        }
        return 0;
    }
    LRESULT shell_result = 0;
    for (auto frame = active_shell_frames_.rbegin(); frame != active_shell_frames_.rend(); ++frame) {
        if (*frame && (*frame)->shell && (*frame)->shell->handle_message(message, word, parameter, shell_result)) { return shell_result; }
    }
    switch (message) {
    case WM_HOTKEY:
        if (word == kSnapshotHotkey && snapshot_hotkey_registered_) { capture_window_snapshot(); }
        return 0;
    case WM_MOUSEACTIVATE:
        if (hidden_to_taskbar_) { return DefWindowProcW(window_, message, word, parameter); }
        return MA_NOACTIVATE;
    case WM_SETCURSOR: {
        POINT cursor{};
        if (LOWORD(parameter) == HTCLIENT && GetCursorPos(&cursor) &&
                ScreenToClient(window_, &cursor) && scroll_at(cursor)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        return DefWindowProcW(window_, message, word, parameter);
    }
    case WM_SYSCOMMAND:
        if ((word & 0xfff0U) == SC_MINIMIZE) {
            hide_to_taskbar();
            return 0;
        }
        if (hidden_to_taskbar_ && ((word & 0xfff0U) == SC_RESTORE || (word & 0xfff0U) == SC_MAXIMIZE)) {
            restore_from_taskbar();
            return 0;
        }
        return DefWindowProcW(window_, message, word, parameter);
    case WM_MOUSEMOVE:
        if (diagnostics_enabled_) { ++diagnostics_.mouse_moves; }
        if (drag_) {
            update_drag();
            return 0;
        }
        track_pointer();
        pointer_changed(pointer_inside());
        update_hover(POINT{GET_X_LPARAM(parameter), GET_Y_LPARAM(parameter)});
        return 0;
    case WM_MOUSELEAVE:
        if (diagnostics_enabled_) { ++diagnostics_.mouse_leaves; }
        mouse_tracked_ = false;
        pressed_icon_.reset();
        // This notification is authoritative for User32's tracking state.
        // Re-arming here after hide/show can immediately queue another leave.
        if (!pointer_inside() && tooltip_window_ != nullptr) {
            SendMessageW(tooltip_window_, TTM_POP, 0, 0);
        }
        pointer_changed(pointer_inside());
        sync_hover();
        return 0;
    case WM_LBUTTONDOWN: {
        pressed_icon_.reset();
        if (tooltip_window_ != nullptr) { SendMessageW(tooltip_window_, TTM_POP, 0, 0); }
        const POINT client{GET_X_LPARAM(parameter), GET_Y_LPARAM(parameter)};
        if (const auto edge = scroll_at(client)) {
            scroll_drawer(*edge);
            return 0;
        }
        if (const auto tab = tab_at(client)) {
            select_tab(*tab);
            if (!smoke_mode_) {
                track_pointer();
                pointer_changed(pointer_inside());
            }
            return 0;
        }
        if (const auto icon = icon_at(client)) {
            pressed_icon_ = *icon;
            if (!smoke_mode_) { track_pointer(); }
            return 0;
        }
        begin_drag(client);
        return 0;
    }
    case WM_LBUTTONUP: {
        const auto pressed = std::exchange(pressed_icon_, std::nullopt);
        if (drag_) {
            update_drag();
            finish_drag(true);
        } else if (pressed && icon_at(POINT{GET_X_LPARAM(parameter), GET_Y_LPARAM(parameter)}) == pressed) {
            launch_icon(*pressed, {}, false, false, nullptr, nullptr, (word & MK_SHIFT) != 0);
        }
        if (!smoke_mode_) { adopt_background(); }
        return 0;
    }
    case kDesktopSwitchMessage:
        desktop_redraw_message_pending_ = false;
        recover_drawing();
        return 0;
    case WM_KEYDOWN:
        if (word == VK_ESCAPE && drag_) {
            finish_drag(false);
            return 0;
        }
        return DefWindowProcW(window_, message, word, parameter);
    case WM_CAPTURECHANGED:
        if (drag_ && reinterpret_cast<HWND>(parameter) != window_) {
            finish_drag(false);
        }
        return 0;
    case WM_CANCELMODE:
        clear_icon_tooltips();
        finish_drag(false);
        sync_icon_tooltips();
        return 0;
    case WM_NOTIFY: {
        const auto* notification = reinterpret_cast<const NMHDR*>(parameter);
        if (notification == nullptr || notification->hwndFrom != tooltip_window_) {
            return DefWindowProcW(window_, message, word, parameter);
        }
        if (notification->code == TTN_SHOW) {
            POINT cursor{};
            if (GetCursorPos(&cursor) && ScreenToClient(window_, &cursor) && scroll_at(cursor)) {
                SendMessageW(tooltip_window_, TTM_POP, 0, 0);
                return TRUE;
            }
            if (!tooltip_active_ || !icon_tooltips_permitted()) {
                clear_icon_tooltips();
                return 0;
            }
            tooltip_visible_notified_ = true;
            log_.write("Icon label tooltip shown.");
        } else if (notification->code == TTN_POP && tooltip_visible_notified_) {
            tooltip_visible_notified_ = false;
            log_.write("Icon label tooltip hidden.");
        }
        return 0;
    }
    case WM_TIMER:
        if (word == kVersionHeadingCueTimer) {
            auto* session = active_version_menu_;
            if (session && session->drawing && !session->tracking_child && session->heading_cue_due &&
                    GetTickCount64() >= session->heading_cue_due) {
                KillTimer(window_, kVersionHeadingCueTimer);
                session->heading_cue_due = 0;
                if (session->drawing->show_heading_cue(true)) { scenario_checkpoint("version-heading-cue-shown"); }
            }
            return 0;
        }
        if (word == kMotionTimer) {
            if (!hidden_to_taskbar_) { advance_motion(GetTickCount64()); }
            return 0;
        }
        if (word == kDisplayRefreshTimer) {
            if (display_change_at_) { refresh_display(); }
            return 0;
        }
        if (word == kUpdaterTimer) {
            if (!restart_pending_) {
                updater_schedule_.check(window_, kUpdaterTimer, kUpdaterRetryChangedMessage, files_);
            }
            return 0;
        }
        if (hidden_to_taskbar_) { return 0; }
        if (word == kDiagnosticTimer) {
            report_diagnostics();
            return 0;
        }
        if (word == kGapPointerTimer) {
            if (!gap_tracking_) { return 0; }
            if (diagnostics_enabled_) { ++diagnostics_.timers; }
            POINT cursor{};
            if (GetCursorPos(&cursor) && WindowFromPoint(cursor) == window_) {
                track_pointer();
            }
            pointer_changed(pointer_inside());
            return 0;
        }
        if (diagnostics_enabled_) { ++diagnostics_.timers; }
        if (word == timer_id_ && timer_id_ != 0 &&
            peek_.pending() == timer_pending_) {
            const auto expected = timer_pending_;
            cancel_timer();
            peek_.pointer_changed(pointer_inside());
            if (peek_.pending() == expected) {
                peek_.timer_elapsed();
            }
            apply_state();
            sync_timer();
        }
        return 0;
    case kFullscreenMessage:
        check_fullscreen();
        return 0;
    case kUpdaterRetryChangedMessage:
        updater_schedule_.retry_changed(window_, kUpdaterTimer);
        return 0;
    case kReconfigureMessage:
        refresh_display();
        return 0;
    case kDesktopIconSizeChangedMessage:
        schedule_display_refresh();
        return 0;
    case kSettingsChangedMessage:
        if (!settings_watcher_) { return 0; }
        if (word) {
            log_.result("Configuration watch stopped. Use Restart / Reload", HRESULT_FROM_WIN32(static_cast<DWORD>(word)));
            settings_watcher_.reset();
        } else {
            settings_reload_pending_ = true;
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        if (diagnostics_enabled_) { ++diagnostics_.paints; }
        PAINTSTRUCT paint{};
        BeginPaint(window_, &paint);
        const HRESULT result = hidden_to_taskbar_ ? S_OK : render();
        EndPaint(window_, &paint);
        if (FAILED(result)) {
            if (diagnostics_enabled_) { ++diagnostics_.paint_failures; }
            log_.result("Paint failed", result);
            if (result == D2DERR_RECREATE_TARGET) {
                InvalidateRect(window_, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_WINDOWPOSCHANGED:
        if (!(reinterpret_cast<const WINDOWPOS*>(parameter)->flags & SWP_NOZORDER)) { ambient_.follow(window_); }
        return DefWindowProcW(window_, message, word, parameter);
    case WM_SHOWWINDOW:
        if (!word) { ambient_.hide(); }
        return DefWindowProcW(window_, message, word, parameter);
    case WM_SIZE:
        if (diagnostics_enabled_) { ++diagnostics_.sizes; }
        if (taskbar_transition_ || word == SIZE_MINIMIZED) { return 0; }
        if (hidden_to_taskbar_) {
            restore_from_taskbar();
            return 0;
        }
        // Resize invalidates the backbuffer. Paint a complete frame using
        // the current client rectangle, not potentially stale message data.
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED:
        if (diagnostics_enabled_) { ++diagnostics_.dpi_changes; }
        clear_icon_tooltips();
        if (!arranging_) { schedule_display_refresh(); }
        return 0;
    case WM_SETTINGCHANGE:
        if (word != SPI_SETWORKAREA) {
            return DefWindowProcW(window_, message, word, parameter);
        }
        [[fallthrough]];
    case WM_DISPLAYCHANGE:
        clear_icon_tooltips();
        schedule_display_refresh();
        return 0;
    case WM_CONTEXTMENU:
        if (hidden_to_taskbar_) { return DefWindowProcW(window_, message, word, parameter); }
        context_menu(parameter);
        return 0;
    case WM_CLOSE:
        restart_worker_.request_stop();
        log_.write("Graceful close requested.");
        clear_icon_tooltips();
        if (adjustment_dialog_ != nullptr) {
            EndDialog(adjustment_dialog_, IDCANCEL);
        }
        finish_drag(false);
        DestroyWindow(window_);
        return 0;
    case WM_DESTROY:
        if (!drawer_scope_.empty())  RemovePropW(window_, drawer_scope_.c_str());
        instance_service_.reset();
        settings_watcher_.reset();
        ambient_.hide();
        desktop_icon_events_.reset();
        filesystem_notification_.reset();
        if (snapshot_hotkey_registered_) {
            UnregisterHotKey(window_, kSnapshotHotkey);
            snapshot_hotkey_registered_ = false;
        }
        cancel_motion();
        stop_display_refresh();
        restart_worker_.request_stop();
        updater_schedule_.stop();
        KillTimer(window_, kUpdaterTimer);
        background_.stop_admission();
        cancel_version_intents();
        versions_->deactivate();
        shown_version_tab_.reset();
        launch_completions_.clear();
        drag_.reset();
        if (GetCapture() == window_) {
            ReleaseCapture();
        }
        report_diagnostics(true);
        cancel_timer();
        cancel_gap_tracking();
        cancel_pointer_tracking();
        remove_hooks();
        destroy_icon_tooltips();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY: {
        const HWND old_window = window_;
        window_ = nullptr;
        SetWindowLongPtrW(old_window, GWLP_USERDATA, 0);
        return DefWindowProcW(old_window, message, word, parameter);
    }
    default:
        return DefWindowProcW(window_, message, word, parameter);
    }
}

LRESULT CALLBACK Window::Impl::dispatch(HWND window, UINT message, WPARAM word, LPARAM parameter)
{
    Impl* self;
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(parameter);
        self = static_cast<Impl*>(creation->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    if (!self) {
        return DefWindowProcW(window, message, word, parameter);
    }
    try {
        return self->message(message, word, parameter);
    } catch (const std::exception& error) {
        self->log_.write("Window event failed:");
        self->log_.write(error.what());
    } catch (...) {
        self->log_.write("Window event failed with an unexpected exception.");
    }
    // Never allow a C++ exception to cross the Win32 callback boundary.
    PostMessageW(window, WM_CLOSE, 0, 0);
    return message == WM_NCCREATE ? FALSE : 0;
}

} // namespace launcher::app
