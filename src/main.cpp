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
#include "running_drawers.hpp"
#include "startup_mutex.hpp"
#include "startup_handoff.hpp"
#include "startup_diagnostic.hpp"
#include "window.hpp"
#include "window_messages.hpp"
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
using launcher::app::Operation;
using launcher::app::Window;
using launcher::app::kUpdateStartupReadyMessage;
using launcher::app::utf16;
using launcher::app::utf8;
using launcher::app::write_text_report;
using launcher::app::write_color_error_report;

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

void publish_report(std::u8string_view report, const std::filesystem::path& output)
{
    const auto path = write_text_report(report, output);
    if (!output.empty())  return;
    const auto result = open_standalone_report(path);
    if (!result.success)
        throw std::runtime_error(std::format("Cannot open the report '{}': {}",
            jmd::operator+(utf8(path.native())), jmd::operator+(utf8(result.message))));
}

int list_adobe_cc(const std::filesystem::path& output)
{
    publish_report(launcher::adobe_cc_tab_report(launcher::scan_adobe_cc()), output);
    return 0;
}

struct StartupPaths {
    std::filesystem::path executable;
    std::filesystem::path user_directory;
};

int show_all(const Arguments& arguments, const std::filesystem::path& installation)
{
    const auto drawers = launcher::reveal_all_drawers(launcher::StartupMutex(installation));
    if (arguments.show_all_report) {
        std::u8string report;
        for (const auto& path : drawers.paths)  report += utf8(path) + u8"\r\n";
        if (drawers.unavailable)  report += u8"Some Launcher drawers did not respond.\r\n";
        if (report.empty())  report = u8"No Launcher drawers are running.\r\n";
        publish_report(report, arguments.show_all_output);
    }
    if (drawers.unavailable)  throw std::runtime_error("Some Launcher drawers did not respond.");
    return 0;
}

struct LoadedProfile {
    launcher::Configuration configuration;
    std::filesystem::path path;
    launcher::FileLookup lookup;
    std::optional<launcher::ProfileRecovery> recovery;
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
    int run_dock(const Arguments& arguments, const StartupPaths& paths);
    std::optional<launcher::FileText> resolve_profile_source(const Arguments& arguments, const StartupPaths& paths) const;
    std::optional<LoadedProfile> load_profile(const Arguments& arguments, const StartupPaths& paths,
        const std::optional<launcher::StartupMutex>& startup);
    void configure_logging(launcher::ConfigurationFiles& files, const std::filesystem::path& profile);
    void initialize_window(Window& window, const Arguments& arguments);
    void finish_profile_startup(Window& window) noexcept;
    void finish_delayed_reveal(Window& window);
    void finish_update_startup(Window& window);
    int run_message_loop(Window& window, std::optional<launcher::StartupMutex>& startup);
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
    launcher::StartupHandoff handoff_;

    // Engaged only while diagnosing profile and window initialization. A
    // fallback filename becomes available once the profile has loaded.
    std::optional<std::filesystem::path> settings_source_;
    bool log_configured_ = false;
    std::optional<launcher::ProfileRecovery> pending_recovery_;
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
    if (arguments.operation() == Operation::notification)  return activate_filesystem_notification();

    const jmd::ComApartment com(COINIT_APARTMENTTHREADED);
    if (arguments.operation() == Operation::list_adobe_cc)  return list_adobe_cc(arguments.adobe_cc_output);

    const auto executable = jmd::module_filename();
    if (arguments.operation() == Operation::stop) {
        log().resume();
        return Window::stop_owned_instances(executable, log());
    }
    if (FAILED(com.result())) {
        log().result("COM initialization failed", com.result());
        throw std::runtime_error("Windows COM initialization failed.");
    }
    if (arguments.operation() == Operation::show_all)  return show_all(arguments, executable.parent_path());
    // Smoke tests use the same disposable directory for logs and profile
    // lookup. Test UI can still open a real profile for interactive debugging.
    const StartupPaths paths{executable, arguments.smoke_test ? initial_log().file.parent_path() : user_data_directory()};
    return run_dock(arguments, paths);
}

void LauncherApplication::apply_launch_options(const Arguments& arguments)
{
    if (arguments.supervised()) {
        handoff_ = launcher::StartupHandoff(arguments.wait_before_reveal, launcher::StartupHandoff::standard_channel());
        if ((handoff_.restarting() || handoff_.updating()) && !arguments.normal_dock())
            throw std::runtime_error("A monitored startup requires a normal Launcher dock.");
    }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!arguments.scenario.empty()) { scenario_ = launcher::VersionScenarios::load(arguments.scenario, arguments.config); }
#endif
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
    const Arguments& arguments, const StartupPaths& paths)
{
    std::optional<launcher::StartupMutex> startup;
    if (!arguments.offscreen() && !arguments.test_ui && arguments.scenario.empty())
        startup.emplace(paths.executable.parent_path());
    auto profile = load_profile(arguments, paths, startup);
    if (!profile)  return 0; // Existing drawer revealed or starter declined.

    Window window(instance_, std::move(profile->configuration), std::move(profile->path),
        std::move(profile->lookup), log(), background_.executor()
#if LAUNCHER_VERSION_TEST_HOOKS
        , scenario_, arguments.scenario
#endif
        );
    initialize_window(window, arguments);
    if (arguments.operation() == Operation::preview) {
        return SUCCEEDED(window.render_preview(arguments.preview, arguments.preview_page.value_or(0))) ? 0 : 1;
    }
    if (arguments.operation() == Operation::smoke_test)  return SUCCEEDED(window.smoke_test()) ? 0 : 1;

    // A monitored start cannot publish the saved text until the message
    // pump acknowledges readiness. A cancelled replacement never publishes.
    pending_recovery_ = std::move(profile->recovery);
    window.enable_instance_requests(pending_recovery_ && pending_recovery_->problem().has_value(), startup ? startup->name() : L"");
    if (handoff_.delay_reveal() && !handoff_.updating())  finish_delayed_reveal(window);
    window.enable_snapshot_hotkey();
    // Even a fullscreen-suppressed dock renders a first frame. Report
    // readiness from the main pump only, after all startup work returns.
    if (handoff_.updating() && !PostThreadMessageW(GetCurrentThreadId(), kUpdateStartupReadyMessage, 0, 0)) {
        throw jmd::last_error("Cannot queue update startup readiness");
    }
    return run_message_loop(window, startup);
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

std::optional<LoadedProfile> LauncherApplication::load_profile(
    const Arguments& arguments, const StartupPaths& paths, const std::optional<launcher::StartupMutex>& startup)
{
    settings_source_.emplace();
    auto profile = resolve_profile_source(arguments, paths);
    if (!profile)  return std::nullopt;

    auto path = *profile->source.file_path();
    if (startup && !handoff_.restarting() && launcher::reveal_matching_drawer(*startup, path)) {
        if (handoff_.updating())  throw std::runtime_error("This Launcher profile is already running.");
        return std::nullopt;
    }
    launcher::FileLookup lookup(paths.executable, paths.user_directory,
        path.parent_path(), !arguments.config.empty() || arguments.color_demo);
    log_startup(log(), path, lookup);

    std::optional<launcher::ProfileRecovery> recovery;
    if (arguments.normal_dock() && arguments.scenario.empty()) {
        // The single-instance test needs a genuine no-argument launch.
        auto directory = test_directory_override(L"LAUNCHER_TEST_RECOVERY_DIRECTORY");
        if (!directory && arguments.test_ui)  directory = initial_log().file.parent_path();
        recovery.emplace(directory.value_or(paths.user_directory));
    }
    auto files = recovery ? recovery->load(std::move(*profile), lookup, !handoff_.restarting())
                          : launcher::load_configuration_files(std::move(*profile), lookup);
    settings_source_ = path;
    configure_logging(files, path);
    if (arguments.preview_edge) { files.configuration.dock.edge = *arguments.preview_edge; }
    return LoadedProfile{std::move(files.configuration), std::move(path), std::move(lookup), std::move(recovery)};
}

void LauncherApplication::configure_logging(launcher::ConfigurationFiles& files, const std::filesystem::path& profile)
{
    const auto& destination = initial_log();
    if (destination.override_profile)  files.configuration.logging.file = destination.file;
    auto& logger = log();
    logger.configure(files.configuration.logging, profile.parent_path());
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
    const bool offscreen = arguments.offscreen();
    const bool report_runtime_errors = !offscreen && arguments.scenario.empty();
    const HRESULT result = window.initialize(offscreen, arguments.test_ui, handoff_.delay_reveal(), report_runtime_errors,
        handoff_.updating());
    settings_source_.reset();
    if (FAILED(result)) {
        log().result("Window initialization failed", result);
        throw std::runtime_error("The drawing window could not be initialized.");
    }
}

void LauncherApplication::finish_profile_startup(Window& window) noexcept
{
    auto recovery = std::exchange(pending_recovery_, std::nullopt);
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
        try { recovery->publish(); }
        catch (const std::exception& error) {
            log().write("Could not save the last working profile. ", error.what());
        }
    });
}

void LauncherApplication::finish_delayed_reveal(Window& window)
{
    const bool restart = handoff_.restarting();
    if (restart) {
        const auto completed = handoff_.complete_restart();
        if (!completed.success)  throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message))));
    }
    handoff_.wait_before_reveal();
    arguments_.startup_completed();
    if (restart) {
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
}

int LauncherApplication::run_message_loop(Window& window, std::optional<launcher::StartupMutex>& startup)
{
    // Release on this thread only once the window can service requests.
    // Recovery and runtime warnings may keep a modal dialog open indefinitely.
    if (!handoff_.updating()) {
        startup.reset();
        window.show_pending_runtime_error();
        finish_profile_startup(window);
    }
    const HANDLE completion = background_.executor().completion_event();
    for (;;) {
        // A modal loop can dispatch a file notification. Only this outer
        // loop may act on it or close the current dock for its replacement.
        window.process_reloads();
        const DWORD ready = MsgWaitForMultipleObjectsEx(1, &completion, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_FAILED) { throw jmd::last_error("Windows message wait failed"); }
        if (ready == WAIT_OBJECT_0) { window.collect_background(); }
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
                startup.reset();
                finish_profile_startup(window);
                window.show_pending_runtime_error();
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
    const auto* settings = settings_source_ ? dynamic_cast<const launcher::ConfigError*>(error) : nullptr;
    std::wstring_view settings_file;
    if (settings)  settings_file = (settings->source_file.empty() ? *settings_source_ : settings->source_file).native();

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
    if (color && !arguments_.test_ui) {
        if (jmd::try_diagnostic([&] { show_color_error(*color); })) { return; }
    }
    MessageBoxW(nullptr, text, L"Launcher", MB_OK | MB_ICONERROR);
}

void LauncherApplication::show_color_error(const launcher::UnknownColorError& error) try
{
    const auto& profile = error.source_file.empty() && settings_source_ ? *settings_source_ : error.source_file;
    const auto report = user_data_directory() / std::format(L"available-colors-{}.txt", GetCurrentProcessId());
    write_color_error_report(error, profile, report);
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
