// Launcher - src/main.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.process;
#else
#include <array>
#include <chrono>
#include <cmath>
#include <concepts>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include <jmd/process.hpp>
#endif

#include "application_reports.hpp"
#include "application_text.hpp"
#include "arguments.hpp"
#include "default_drawer.hpp"
#include "startup_handoff.hpp"
#include "startup_diagnostic.hpp"
#include "window.hpp"
#include "launcher/about.hpp"
#include "launcher/adobe_cc.hpp"
#include "launcher/app_notification.hpp"
#include "launcher/config_storage.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/jmd_com.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher/launch.hpp"
#include "launcher/log.hpp"
#include "launcher/version_discovery_runtime.hpp"
#include "launcher_version.h"

#if LAUNCHER_VERSION_TEST_HOOKS
#include "launcher/version_scenarios.hpp"
#endif

namespace {

using launcher::Log;
using launcher::app::Arguments;
using launcher::app::Window;
using launcher::app::utf16;
using launcher::app::utf8;
using launcher::app::write_adobe_cc_report;
using launcher::app::write_color_error_report;

constexpr UINT kUpdateStartupReadyMessage = WM_APP + 6;
constexpr bool kScenarioBuild = LAUNCHER_VERSION_TEST_HOOKS != 0;

const std::filesystem::path& user_data_directory()
{
    static const std::filesystem::path directory = [] {
        return jmd::known_folder(FOLDERID_LocalAppData, KF_FLAG_CREATE) / L"D\u0142ugosz" / L"Launcher";
    }();
    return directory;
}

launcher::LaunchResult open_standalone_report(const std::filesystem::path& report)
{
    // No dock owns this request. Consult only an existing default profile,
    // never a configuration beside a journal supplied by a notification.
    launcher::ConfigurationEditor editor;
    std::filesystem::path directory;
    try {
        const launcher::FileLookup files(jmd::module_filename(), user_data_directory());
        if (auto profile = files.read_optional_text(L"Launcher.toml")) {
            directory = profile->source.file_path()->parent_path();
            editor = launcher::read_configuration_editor(std::move(*profile), files);
        }
    } catch (const std::exception&) {
        // Reports remain available even if the profile cannot be read.
    }
    return launcher::open_in_editor(editor, directory, report);
}

int activate_filesystem_notification()
{
    // Register immediately. Only look up the editor once COM delivers a journal.
    launcher::AppNotification notification;
    const auto registered = notification.register_server(jmd::module_filename(), kScenarioBuild);
    if (FAILED(registered)) { return 1; }
    const HANDLE activation = notification.activation_event();
    const auto deadline = GetTickCount64() + 30000;
    for (;;) {
        if (const auto journal = notification.take_activation()) {
            return open_standalone_report(*journal).success ? 0 : 1;
        }
        const auto now = GetTickCount64();
        if (now >= deadline) { return 1; }
        const auto ready = MsgWaitForMultipleObjectsEx(1, &activation, static_cast<DWORD>(deadline - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_FAILED || ready == WAIT_TIMEOUT) { return 1; }
        MSG message{};
        for (unsigned int count = 0; count != 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count) {
            if (message.message == WM_QUIT) { return 1; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

std::optional<std::filesystem::path> test_directory_override(const wchar_t* name)
{
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (!required) { return std::nullopt; }
    std::wstring value(required, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, value.data(), required);
    if (!length || length >= required) {
        throw std::runtime_error("Cannot read the test directory override.");
    }
    value.resize(length);
    std::filesystem::path directory(std::move(value));
    if (!directory.is_absolute()) {
        throw std::runtime_error("The test directory override must be an absolute path.");
    }
    return directory;
}

// This owner is constructed before logging/COM/UI and destroyed after their
// explicit cleanup. A provider may still be blocked in native I/O at that point;
// do not run CRT/static teardown concurrently with such a C++ worker.
class BackgroundLifetime final {
public:
    launcher::NativeBackgroundExecutor& executor()
    {
        if (!executor_) { executor_ = std::make_unique<launcher::NativeBackgroundExecutor>(); }
        return *executor_;
    }
    void remember_exit_code(int code) noexcept { exit_code_ = code; }
    ~BackgroundLifetime() noexcept
    {
        if (executor_) { executor_->finish_process_if_busy(exit_code_); }
    }
private:
    std::unique_ptr<launcher::NativeBackgroundExecutor> executor_;
    int exit_code_ = 1;
};

int list_adobe_cc(const std::filesystem::path& output)
{
    const auto report = launcher::adobe_cc_tab_report(launcher::scan_adobe_cc());
    const auto path = write_adobe_cc_report(report, output);
    if (output.empty()) {
        const auto result = open_standalone_report(path);
        if (!result.success) {
            throw std::runtime_error(std::format("Cannot open the AdobeCC report '{}': {}",
                jmd::operator+(utf8(path.native())), jmd::operator+(utf8(result.message))));
        }
    }
    return 0;
}

struct StartupPaths {
    std::filesystem::path executable;
    std::filesystem::path user_directory;
};

struct LogDestination {
    std::filesystem::path file;
    bool override_profile = false;
};

void log_startup(Log& log, const std::filesystem::path& profile, const launcher::FileLookup& lookup)
{
    const auto& build = launcher::current_build_info();
    log.write("Starting Launcher ", LAUNCHER_VERSION_WSTRING, "; config=", profile.native(), ".");
    log.write("File lookup: mode=", lookup.portable() ? "portable" : "installed",
        "; configuration=", lookup.explicitly_named() ? "explicit" : "default", ".");
    log.write("Build: ", build.configuration, "; built=", build.built, "; git=", build.git_version,
        "; commit=", build.commit, "; source=", build.source_state, "; instrumentation=", build.instrumentation, ".");
}

class LauncherApplication final {
public:
    explicit LauncherApplication(HINSTANCE instance) : instance_(instance) {}
#if LAUNCHER_VERSION_TEST_HOOKS
    ~LauncherApplication() noexcept;
#endif
    int run() noexcept;

private:
    int run_requested_mode(const Arguments& arguments);
    void apply_launch_options(const Arguments& arguments);
    const LogDestination& initial_log();
    Log& log();
    int run_dock(const Arguments& arguments, const StartupPaths& paths, launcher::DefaultDrawer* default_drawer);
    std::optional<launcher::FileText> resolve_profile_source(const Arguments& arguments, const StartupPaths& paths) const;
    std::optional<launcher::Configuration> load_dock_configuration(const Arguments& arguments, const StartupPaths& paths);
    void configure_logging(launcher::ConfigurationFiles& files);
    void initialize_window(Window& window, const Arguments& arguments);
    void finish_profile_startup(Window& window) noexcept;
    void finish_delayed_reveal(Window& window, launcher::DefaultDrawer* default_drawer);
    void finish_update_startup(Window& window);
    int run_message_loop(Window& window, HANDLE reveal_event);
#if LAUNCHER_VERSION_TEST_HOOKS
    bool handle_scenario_command(Window& window, const MSG& message);
#endif
    void report_fatal_error(const std::exception* error) noexcept;
    void show_color_error(const launcher::UnknownColorError& error);

    // Destroy the executor last, after the log and all other application owners.
    BackgroundLifetime background_;
    HINSTANCE instance_;
    LogDestination initial_log_;
    std::optional<Log> startup_log_;
#if LAUNCHER_VERSION_TEST_HOOKS
    std::shared_ptr<launcher::VersionScenarios> scenario_;
#endif

    Arguments arguments_;
    bool show_color_report_ = false;
    launcher::StartupHandoff handoff_;

    // Only a successfully loaded profile can supply a missing error location.
    enum class SettingsPhase { inactive, loading_profile, initializing_dock };
    SettingsPhase settings_phase_ = SettingsPhase::inactive;
    bool log_configured_ = false;
    std::filesystem::path configuration_path_;
    std::optional<launcher::FileLookup> file_context_;
    std::optional<launcher::ProfileRecovery> recovery_;
};

#if LAUNCHER_VERSION_TEST_HOOKS
LauncherApplication::~LauncherApplication() noexcept
{
    startup_log_.reset();
    if (scenario_) {
        try { scenario_->checkpoint("owners-cleaned"); } catch (...) {}
    }
}
#endif

int LauncherApplication::run() noexcept
{
    int exit_code = 1;
    try {
        arguments_.read_command_line(jmd::GetWindowsArgs());
        exit_code = run_requested_mode(arguments_);
    } catch (const std::exception& error) {
        report_fatal_error(&error);
    } catch (...) {
        report_fatal_error(nullptr);
    }
    background_.remember_exit_code(exit_code);
    return exit_code;
}

int LauncherApplication::run_requested_mode(const Arguments& arguments)
{
    apply_launch_options(arguments);
    if (arguments.notification_activated) { return activate_filesystem_notification(); }

    const jmd::ComApartment com(COINIT_APARTMENTTHREADED);
    if (arguments.adobe_cc_list) { return list_adobe_cc(arguments.adobe_cc_output); }

    const auto executable = jmd::module_filename();
    std::optional<launcher::DefaultDrawer> default_drawer;
    const bool default_handoff = arguments.config.empty() && !arguments.test_ui && arguments.scenario.empty() &&
        (handoff_.restarting() || handoff_.updating());
    if (arguments.no_arguments || default_handoff) {
        default_drawer.emplace(executable.parent_path());
        if (!handoff_.restarting() && !default_drawer->start(arguments.no_arguments && !handoff_.updating())) { return 0; }
    }

    if (arguments.stop) {
        log().resume();
        return Window::stop_owned_instances(executable, log());
    }
    if (FAILED(com.result())) {
        log().result("COM initialization failed", com.result());
        throw std::runtime_error("Windows COM initialization failed.");
    }
    // Smoke tests use the same disposable directory for logs and profile
    // lookup. Test UI can still open a real profile for interactive debugging.
    const StartupPaths paths{executable, arguments.smoke_test ? initial_log().file.parent_path() : user_data_directory()};
    return run_dock(arguments, paths, default_drawer ? &*default_drawer : nullptr);
}

void LauncherApplication::apply_launch_options(const Arguments& arguments)
{
    if (arguments.supervised()) {
        handoff_ = launcher::StartupHandoff(arguments.wait_before_reveal, launcher::StartupHandoff::standard_channel());
        if ((handoff_.restarting() || handoff_.updating()) && (arguments.notification_activated ||
                arguments.stop || arguments.smoke_test || arguments.color_demo || arguments.adobe_cc_list ||
                !arguments.preview.empty()))
            throw std::runtime_error("A monitored startup requires a normal Launcher dock.");
    }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!arguments.scenario.empty()) { scenario_ = launcher::VersionScenarios::load(arguments.scenario, arguments.config); }
#endif
    show_color_report_ = !arguments.test_ui;
}

Log& LauncherApplication::log()
{
    if (!startup_log_)  startup_log_.emplace(initial_log().file);
    return *startup_log_;
}

const LogDestination& LauncherApplication::initial_log()
{
    if (!initial_log_.file.empty())  return initial_log_;
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) {
        initial_log_ = {scenario_->output_directory() / L"launcher.log", true};
        return initial_log_;
    }
#endif
    if (kScenarioBuild || arguments_.smoke_test || arguments_.test_ui) {
        if (const auto directory = test_directory_override(L"LAUNCHER_TEST_LOG_DIRECTORY")) {
            initial_log_ = {*directory / L"launcher.log", true};
        } else {
            const auto run = std::format(L"{}-{}", GetCurrentProcessId(), GetTickCount64());
            initial_log_.file = jmd::temp_directory() / L"Launcher-test-logs" / run / L"launcher.log";
        }
    } else {
        initial_log_.file = user_data_directory() / L"launcher.log";
    }
    return initial_log_;
}

int LauncherApplication::run_dock(
    const Arguments& arguments, const StartupPaths& paths, launcher::DefaultDrawer* default_drawer)
{
    auto configuration = load_dock_configuration(arguments, paths);
    if (!configuration) { return 0; } // Starter configuration declined.

    Window window(instance_, std::move(*configuration), configuration_path_, *file_context_, log(), background_.executor()
#if LAUNCHER_VERSION_TEST_HOOKS
        , scenario_, arguments.scenario
#endif
        );
    initialize_window(window, arguments);
    if (!arguments.preview.empty()) {
        return SUCCEEDED(window.render_preview(arguments.preview, arguments.preview_page)) ? 0 : 1;
    }
    if (arguments.smoke_test) { return SUCCEEDED(window.smoke_test()) ? 0 : 1; }

    window.enable_instance_requests(recovery_ && recovery_->problem().has_value());
    if (handoff_.delay_reveal() && !handoff_.updating())  finish_delayed_reveal(window, default_drawer);
    window.enable_snapshot_hotkey();
    if (!handoff_.updating())  finish_profile_startup(window);
    // Even a fullscreen-suppressed dock renders a first frame. Report
    // readiness from the main pump only, after all startup work returns.
    if (handoff_.updating() && !PostThreadMessageW(GetCurrentThreadId(), kUpdateStartupReadyMessage, 0, 0)) {
        throw jmd::last_error("Cannot queue update startup readiness");
    }
    return run_message_loop(window, default_drawer ? default_drawer->reveal_event() : nullptr);
}

std::optional<launcher::FileText> LauncherApplication::resolve_profile_source(
    const Arguments& arguments, const StartupPaths& paths) const
{
    const launcher::FileLookup initial_files(paths.executable, paths.user_directory, {}, !arguments.config.empty());
    if (arguments.color_demo) {
        const auto demo = paths.executable.parent_path() / L"examples" / L"demo_many_colors.toml";
        return launcher::resolve_color_demo_source(demo, initial_files);
    }

    const auto offer_creation = [&arguments](const std::filesystem::path& destination) {
        if (arguments.suppress_dialog()) {
            throw launcher::ConfigError(std::format("Cannot find Launcher.toml; supply --config or create '{}'",
                jmd::operator+(utf8(destination.wstring()))));
        }
        const auto text = L"Launcher.toml was not found.\n\n"
            L"If you use a configuration with another name, exit and start Launcher with that filename.\n\n"
            L"Create a starter configuration here?\n\n" + destination.wstring();
        return MessageBoxW(nullptr, text.c_str(), L"Launcher — Configuration needed",
            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
    };
    return launcher::resolve_configuration_source(arguments.config, initial_files, offer_creation);
}

std::optional<launcher::Configuration> LauncherApplication::load_dock_configuration(
    const Arguments& arguments, const StartupPaths& paths)
{
    settings_phase_ = SettingsPhase::loading_profile;
    auto profile = resolve_profile_source(arguments, paths);
    if (!profile) { return std::nullopt; }

    configuration_path_ = *profile->source.file_path();
    const auto& lookup = file_context_.emplace(paths.executable, paths.user_directory,
        configuration_path_.parent_path(), !arguments.config.empty() || arguments.color_demo);
    log_startup(log(), configuration_path_, lookup);

    const bool normal_dock = !arguments.color_demo && !arguments.smoke_test &&
        arguments.preview.empty() && arguments.scenario.empty();
    if (normal_dock) {
        // The default-drawer test needs a genuine no-argument launch.
        auto directory = test_directory_override(L"LAUNCHER_TEST_RECOVERY_DIRECTORY");
        if (!directory && arguments.test_ui)  directory = initial_log().file.parent_path();
        recovery_.emplace(directory.value_or(paths.user_directory));
    }
    auto files = recovery_ ? recovery_->load(std::move(*profile), lookup, !handoff_.restarting())
                           : launcher::load_configuration_files(std::move(*profile), lookup);
    settings_phase_ = SettingsPhase::initializing_dock;
    configure_logging(files);
    if (arguments.preview_edge) { files.configuration.dock.edge = *arguments.preview_edge; }
    return std::move(files.configuration);
}

void LauncherApplication::configure_logging(launcher::ConfigurationFiles& files)
{
    const auto& destination = initial_log();
    if (destination.override_profile)  files.configuration.logging.file = destination.file;
    auto& logger = log();
    logger.configure(files.configuration.logging, configuration_path_.parent_path(), *file_context_);
    log_configured_ = true;
    // A staged replacement keeps buffering until the old process has exited.
    if (handoff_.restarting()) { logger.prepare(); }
    else { logger.resume(); }
    for (const auto& source : files.color_sources) { logger.write("Color definitions: ", source, "."); }
    for (const auto& source : files.icon_sources) { logger.write("Icon file: ", source, "."); }
    for (const auto& warning : files.icon_warnings) { logger.write("Icon unavailable; generic fallback: ", warning); }
}

void LauncherApplication::initialize_window(Window& window, const Arguments& arguments)
{
    const bool offscreen = arguments.smoke_test || !arguments.preview.empty();
    const bool report_runtime_errors = !offscreen && arguments.scenario.empty();
    const HRESULT result = window.initialize(offscreen, arguments.test_ui, handoff_.delay_reveal(), report_runtime_errors,
        handoff_.updating());
    settings_phase_ = SettingsPhase::inactive;
    if (FAILED(result)) {
        log().result("Window initialization failed", result);
        throw std::runtime_error("The drawing window could not be initialized.");
    }
}

void LauncherApplication::finish_profile_startup(Window& window) noexcept
{
    auto recovery = std::exchange(recovery_, std::nullopt);
    if (!recovery)  return;
    if (const auto& error = recovery->problem()) {
        jmd::try_diagnostic([&] { log().write("Using the last working profile after a configuration error. ", error->what()); });
        if (!arguments_.suppress_dialog() && !jmd::try_diagnostic([&] { window.show_recovery(*error); }))
            MessageBoxW(nullptr, L"Launcher is using the last working profile. Your file is unchanged.",
                L"Launcher configuration recovery", MB_OK | MB_ICONWARNING);
        return;
    }
    // The dock is already usable. A storage failure can only be a warning.
    jmd::try_diagnostic([&] {
        try { recovery->publish(*file_context_); }
        catch (const std::exception& error) {
            log().write("Could not save the last working profile. ", error.what());
        }
    });
}

void LauncherApplication::finish_delayed_reveal(Window& window, launcher::DefaultDrawer* default_drawer)
{
    const bool restart = handoff_.restarting();
    if (restart) {
        if (default_drawer)  default_drawer->reserve_restart();
        const auto completed = handoff_.complete_restart();
        if (!completed.success)  throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message))));
    }
    handoff_.wait_before_reveal();
    arguments_.startup_completed();
    if (restart) {
        if (default_drawer)  default_drawer->finish_restart();
        log().resume();
        log().write("Restart handoff complete: previous Launcher exited; replacement is ready.");
    }
    window.reveal_after_restart();
}

void LauncherApplication::finish_update_startup(Window& window)
{
    const auto completed = handoff_.complete_update();
    if (!completed.success) { throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message)))); }
    arguments_.startup_completed();
    if (handoff_.delay_reveal()) {
        handoff_.wait_before_reveal();
        window.reveal_after_restart();
    }
    finish_profile_startup(window);
    window.show_pending_runtime_error();
}

int LauncherApplication::run_message_loop(Window& window, HANDLE reveal_event)
{
    const std::array waits{background_.executor().completion_event(), reveal_event};
    const DWORD wait_count = reveal_event ? 2 : 1;
    for (;;) {
        // A modal loop can dispatch a file notification. Only this outer
        // loop may act on it or close the current dock for its replacement.
        window.process_reloads();
        const DWORD ready = MsgWaitForMultipleObjectsEx(wait_count, waits.data(), INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_FAILED) { throw jmd::last_error("Windows message wait failed"); }
        if (ready == WAIT_OBJECT_0) { window.collect_background(); }
        if (reveal_event && ready == WAIT_OBJECT_0 + 1) { window.reveal_from_launch(); }
        // Bound each dispatch batch so busy input cannot starve completed
        // searches. A manual-reset completion remains set during modal UI.
        MSG message{};
        for (unsigned int count = 0; count != 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count) {
#if LAUNCHER_VERSION_TEST_HOOKS
            if (handle_scenario_command(window, message)) { continue; }
#endif
            if (message.message == WM_QUIT) {
                log().write("Launcher exited normally.");
                return static_cast<int>(message.wParam);
            }
            if (handoff_.updating() && !message.hwnd && message.message == kUpdateStartupReadyMessage) {
                finish_update_startup(window);
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
            window.adopt_background();
        }
    }
}

#if LAUNCHER_VERSION_TEST_HOOKS
bool LauncherApplication::handle_scenario_command(Window& window, const MSG& message)
{
    if (!scenario_) { return false; }
    const auto command = scenario_->command(message.message, message.wParam, message.lParam);
    if (!command) { return false; }
    if (command->kind == launcher::VersionScenarioCommandKind::fatal_error) {
        throw std::runtime_error("Injected version scenario fatal error.");
    }
    window.scenario_control(*command);
    window.adopt_background();
    return true;
}
#endif

void LauncherApplication::report_fatal_error(const std::exception* error) noexcept
{
    const bool monitored = handoff_.updating();
    const auto* settings = settings_phase_ == SettingsPhase::inactive ? nullptr :
        dynamic_cast<const launcher::ConfigError*>(error);
    std::wstring_view settings_file;
    if (settings && !settings->source_file.empty()) { settings_file = settings->source_file.native(); }
    else if (settings && settings_phase_ == SettingsPhase::initializing_dock) { settings_file = configuration_path_.native(); }

    // Do all potentially throwing work before consuming either set of handles.
    // The supervisor must still get the classification and location on failure.
    const char* reason = error ? error->what() : "Unexpected C++ exception.";
    std::optional<std::wstring> message;
    jmd::try_diagnostic([&] { message.emplace(launcher::diagnostic_text(reason)); });
    const wchar_t* text = message && !message->empty() ? message->c_str() : launcher::StartupDiagnostic::fallback;
    const auto line = settings ? settings->source_line : 0;
    const auto column = settings ? settings->source_column : 0;
    const bool reported = arguments_.supervised() &&
        handoff_.report_failure(settings != nullptr, text, settings_file, line, column);
    if (arguments_.supervised() && !reported)
        OutputDebugStringW(L"Launcher could not send its startup diagnostic.\n");
    if (!handoff_.restarting() && (log_configured_ || (!monitored && !reported))) {
        jmd::try_diagnostic([&] {
            log().resume();
            log().write("Fatal: ", reason);
        });
    }
    // A staged replacement reports settings errors to the running dock.
    // Opening a report here would interrupt the editor on every bad save.
    if (arguments_.suppress_dialog()) { return; }
    const auto* color = dynamic_cast<const launcher::UnknownColorError*>(error);
    if (color && show_color_report_) {
        if (jmd::try_diagnostic([&] { show_color_error(*color); })) { return; }
    }
    MessageBoxW(nullptr, text, L"Launcher", MB_OK | MB_ICONERROR);
}

void LauncherApplication::show_color_error(const launcher::UnknownColorError& error) try
{
    const auto& profile = error.source_file.empty() ? configuration_path_ : error.source_file;
    const auto report = user_data_directory() / std::format(L"available-colors-{}.txt", GetCurrentProcessId());
    write_color_error_report(error, profile, report, file_context_.value_or(launcher::FileLookup({}, {})));
    log().write("Available colors report: ", report.native());
    const auto result = launcher::open_in_editor(error.editor, profile.parent_path(), report);
    if (!result.success) {
        throw std::runtime_error(std::format("'{}': {}", jmd::operator+(utf8(report.native())),
            jmd::operator+(utf8(result.message))));
    }
    if (!result.message.empty()) { log().write("Editor: ", result.message); }
} catch (const std::exception& failure) {
    jmd::try_diagnostic([&] { log().write("Could not open the color report: ", failure.what()); });
    throw;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    return LauncherApplication(instance).run();
}
