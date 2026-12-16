// Launcher - src/main.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#endif

#include "application_reports.hpp"
#include "application_text.hpp"
#include "arguments.hpp"
#include "default_drawer.hpp"
#include "window.hpp"
#include "launcher/about.hpp"
#include "launcher/adobe_cc.hpp"
#include "launcher/app_notification.hpp"
#include "launcher/config_storage.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/jmd_files.hpp"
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
using launcher::app::filesystem_log_action;
using launcher::app::parse_arguments;
using launcher::app::utf16;
using launcher::app::utf8;
using launcher::app::write_adobe_cc_report;

constexpr UINT kUpdateStartupReadyMessage = WM_APP + 6;
constexpr bool kScenarioBuild = LAUNCHER_VERSION_TEST_HOOKS != 0;

int activate_filesystem_notification()
{
    // COM launches this small mode after the dock has exited. Do not load any
    // configuration or create a second dock just to open the retained journal.
    launcher::AppNotification notification;
    const auto registered = notification.register_server(jmd::module_filename(), kScenarioBuild);
    if (FAILED(registered)) { return 1; }
    const HANDLE activation = notification.activation_event();
    const auto deadline = GetTickCount64() + 30000;
    for (;;) {
        if (const auto journal = notification.take_activation()) {
            return launcher::launch_prepared_action(filesystem_log_action(*journal)).success ? 0 : 1;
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

const std::filesystem::path& user_data_directory()
{
    static const std::filesystem::path directory = [] {
        return jmd::known_folder(FOLDERID_LocalAppData, KF_FLAG_CREATE) / L"D\u0142ugosz" / L"Launcher";
    }();
    return directory;
}

std::optional<std::filesystem::path> test_log_directory_override()
{
    constexpr wchar_t name[] = L"LAUNCHER_TEST_LOG_DIRECTORY";
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (!required) { return std::nullopt; }
    std::wstring value(required, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, value.data(), required);
    if (!length || length >= required) {
        throw std::runtime_error("Cannot read LAUNCHER_TEST_LOG_DIRECTORY.");
    }
    value.resize(length);
    std::filesystem::path directory(std::move(value));
    if (!directory.is_absolute()) {
        throw std::runtime_error("LAUNCHER_TEST_LOG_DIRECTORY must be an absolute path.");
    }
    return directory;
}

class ComApartment final {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComApartment()
    {
        if (SUCCEEDED(result_)) {
            CoUninitialize();
        }
    }
    HRESULT result() const noexcept { return result_; }
private:
    HRESULT result_;
};

std::filesystem::path write_color_error_report(const launcher::UnknownColorError& error,
    const std::filesystem::path& configuration_path, const launcher::FileLookup& files) {
    const auto directory = user_data_directory();
    std::filesystem::create_directories(directory);
    const auto report = directory / (L"available-colors-" + std::to_wstring(GetCurrentProcessId()) + L".txt");
    std::ostringstream output;
    output << "\xEF\xBB\xBF" << error.what() << "\nSettings: " << jmd::operator+(utf8(configuration_path.wstring())) << "\n\nLoaded color definitions:\n";
    for (const auto& source : error.sources) { output << "  " << jmd::operator+(source) << '\n'; }
    output << '\n' << launcher::color_library_report(error.name, error.sources);
    files.write_text(report, output.view());

    const auto editor = jmd::system_directory() / L"notepad.exe";
    const std::wstring arguments = L"\"" + report.wstring() + L"\"";
    ComApartment com;
    SHELLEXECUTEINFOW operation{};
    operation.cbSize = sizeof(operation);
    operation.fMask = SEE_MASK_FLAG_NO_UI;
    operation.lpVerb = L"open";
    operation.lpFile = editor.c_str();
    operation.lpParameters = arguments.c_str();
    operation.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&operation)) {
        throw std::runtime_error(std::format("Notepad could not open {}.", jmd::operator+(utf8(report.wstring()))));
    }
    return report;
}

// This owner is constructed before logging/COM/UI and destroyed after their
// explicit cleanup. A provider may still be blocked in native I/O at that point;
// do not run CRT/static teardown concurrently with such a C++ worker.
class BackgroundLifetime final {
public:
    launcher::NativeVersionDiscoveryExecutor& executor()
    {
        if (!executor_) { executor_ = std::make_unique<launcher::NativeVersionDiscoveryExecutor>(); }
        return *executor_;
    }
    void remember_exit_code(int code) noexcept { exit_code_ = static_cast<unsigned int>(code); }
    ~BackgroundLifetime() noexcept
    {
        if (executor_) { executor_->finish_process_if_busy(exit_code_); }
    }
private:
    std::unique_ptr<launcher::NativeVersionDiscoveryExecutor> executor_;
    unsigned int exit_code_ = 1;
};

int list_adobe_cc(const std::filesystem::path& output)
{
    const auto report = launcher::adobe_cc_tab_report(launcher::scan_adobe_cc());
    const auto path = write_adobe_cc_report(report, output);
    if (output.empty()) {
        const auto result = launcher::launch_prepared_action(filesystem_log_action(path));
        if (!result.success) { throw std::runtime_error("Cannot open the AdobeCC report in Notepad."); }
    }
    return 0;
}

struct StartupPaths {
    std::filesystem::path executable;
    std::filesystem::path user_directory;
    std::filesystem::path initial_log;
    bool override_profile_log;
};

void log_startup(Log& log, const std::filesystem::path& profile, const launcher::FileLookup& lookup)
{
    const auto& build = launcher::current_build_info();
    log.write("Starting Launcher ", utf8(LAUNCHER_VERSION_WSTRING), "; config=", utf8(profile.wstring()), ".");
    log.write("File lookup: mode=", lookup.portable() ? "portable" : "installed",
        "; configuration=", lookup.explicitly_named() ? "explicit" : "default", ".");
    log.write("Build: ", utf8(build.configuration), "; built=", utf8(build.built), "; git=", utf8(build.git_version),
        "; commit=", utf8(build.commit), "; source=", utf8(build.source_state), "; instrumentation=", utf8(build.instrumentation), ".");
}

class LauncherApplication final {
public:
    explicit LauncherApplication(HINSTANCE instance) : instance_(instance) {}
#if LAUNCHER_VERSION_TEST_HOOKS
    ~LauncherApplication() noexcept;
#endif
    int run();

private:
    int run_requested_mode();
    void apply_launch_options(const Arguments& arguments);
    StartupPaths resolve_startup_paths(const Arguments& arguments, const std::filesystem::path& executable) const;
    int run_dock(const Arguments& arguments, const StartupPaths& paths, launcher::DefaultDrawer* default_drawer);
    std::optional<launcher::FileText> resolve_profile_source(const Arguments& arguments, const StartupPaths& paths) const;
    std::optional<launcher::Configuration> load_dock_configuration(const Arguments& arguments, const StartupPaths& paths);
    void configure_logging(launcher::ConfigurationFiles& files, const StartupPaths& paths);
    void initialize_window(Window& window, const Arguments& arguments);
    void finish_restart(Window& window, launcher::DefaultDrawer* default_drawer);
    void finish_update_startup(Window& window);
    int run_message_loop(Window& window, HANDLE reveal_event);
#if LAUNCHER_VERSION_TEST_HOOKS
    bool handle_scenario_command(Window& window, const MSG& message);
#endif
    void report_fatal_error(const std::exception& error);
    void show_fatal_error(const std::exception& error, bool monitored);

    // Destroy the executor last, after the log and all other application owners.
    BackgroundLifetime background_;
    HINSTANCE instance_;
    std::optional<Log> startup_log_;
#if LAUNCHER_VERSION_TEST_HOOKS
    std::shared_ptr<launcher::VersionScenarios> scenario_;
#endif

    // Even malformed command lines in the isolated build must run unattended.
    bool suppress_dialog_ = kScenarioBuild;
    bool show_color_report_ = false;
    launcher::RestartHandles restart_;
    launcher::UpdateStartupHandles update_startup_;
    // The handoff consumes its handles before drawer ownership is settled.
    bool staged_restart_ = false;

    // Only a successfully loaded profile can supply a missing error location.
    enum class SettingsPhase { inactive, loading_profile, initializing_dock };
    SettingsPhase settings_phase_ = SettingsPhase::inactive;
    bool log_configured_ = false;
    std::filesystem::path configuration_path_;
    std::optional<launcher::FileLookup> file_context_;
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

int LauncherApplication::run()
{
    int exit_code = 1;
    try {
        exit_code = run_requested_mode();
    } catch (const std::exception& error) {
        report_fatal_error(error);
    }
    background_.remember_exit_code(exit_code);
    return exit_code;
}

int LauncherApplication::run_requested_mode()
{
    const Arguments arguments = parse_arguments(suppress_dialog_);
    if (arguments.notification_activated) { return activate_filesystem_notification(); }
    apply_launch_options(arguments);

    ComApartment com;
    if (arguments.adobe_cc_list) { return list_adobe_cc(arguments.adobe_cc_output); }

    const auto executable = jmd::module_filename();
    std::optional<launcher::DefaultDrawer> default_drawer;
    const bool default_handoff = arguments.config.empty() && !arguments.test_ui && arguments.scenario.empty() &&
        (staged_restart_ || update_startup_.ready != 0);
    if (arguments.no_arguments || default_handoff) {
        default_drawer.emplace(executable.parent_path());
        if (!staged_restart_ && !default_drawer->start(arguments.no_arguments)) { return 0; }
    }

    const auto paths = resolve_startup_paths(arguments, executable);
    Log& log = startup_log_.emplace(paths.initial_log);
    if (arguments.stop) {
        log.resume();
        return Window::stop_owned_instances(executable, log);
    }
    if (FAILED(com.result())) {
        log.result("COM initialization failed", com.result());
        throw std::runtime_error("Windows COM initialization failed.");
    }
    return run_dock(arguments, paths, default_drawer ? &*default_drawer : nullptr);
}

void LauncherApplication::apply_launch_options(const Arguments& arguments)
{
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!arguments.scenario.empty()) { scenario_ = launcher::VersionScenarios::load(arguments.scenario, arguments.config); }
#endif
    restart_ = arguments.restart;
    update_startup_ = arguments.update_startup;
    staged_restart_ = restart_.parent != 0;

    // A staged replacement reports settings errors to the running dock.
    // Opening Notepad here would interrupt the editor on every bad save.
    const bool unattended = staged_restart_ || arguments.smoke_test || arguments.stop ||
        !arguments.preview.empty() || !arguments.scenario.empty();
    suppress_dialog_ = suppress_dialog_ || unattended;
    show_color_report_ = !unattended && !arguments.test_ui;
}

StartupPaths LauncherApplication::resolve_startup_paths(
    const Arguments& arguments, const std::filesystem::path& executable) const
{
    const bool test_mode = arguments.smoke_test || arguments.test_ui;
    const auto test_log_override = test_mode ? test_log_directory_override() : std::nullopt;
    std::filesystem::path test_directory;
    if (test_log_override) {
        test_directory = *test_log_override;
    } else if (test_mode) {
        test_directory = jmd::temp_directory() / L"Launcher-test-logs" /
            (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    }
    // Smoke-test lookups use a disposable profile fallback. Test UI can
    // still open a real profile for interactive debugging.
    const auto user_directory = arguments.smoke_test ? test_directory : user_data_directory();
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) { return {executable, user_directory, scenario_->output_directory() / L"launcher.log", true}; }
#endif
    return {executable, user_directory, (test_mode ? test_directory : user_directory) / L"launcher.log",
        test_log_override.has_value()};
}

int LauncherApplication::run_dock(
    const Arguments& arguments, const StartupPaths& paths, launcher::DefaultDrawer* default_drawer)
{
    auto configuration = load_dock_configuration(arguments, paths);
    if (!configuration) { return 0; } // Starter configuration declined.

    Window window(instance_, std::move(*configuration), configuration_path_, *file_context_, *startup_log_, background_.executor()
#if LAUNCHER_VERSION_TEST_HOOKS
        , scenario_, arguments.scenario
#endif
        );
    initialize_window(window, arguments);
    if (!arguments.preview.empty()) {
        return SUCCEEDED(window.render_preview(arguments.preview, arguments.preview_page)) ? 0 : 1;
    }
    if (arguments.smoke_test) { return SUCCEEDED(window.smoke_test()) ? 0 : 1; }

    if (staged_restart_) { finish_restart(window, default_drawer); }
    window.enable_snapshot_hotkey();
    // Even a fullscreen-suppressed dock renders a first frame. Report
    // readiness from the main pump only, after all startup work returns.
    if (update_startup_.ready && !PostThreadMessageW(GetCurrentThreadId(), kUpdateStartupReadyMessage, 0, 0)) {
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

    const auto offer_creation = [this](const std::filesystem::path& destination) {
        if (suppress_dialog_) {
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
    log_startup(*startup_log_, configuration_path_, lookup);

    auto files = launcher::load_configuration_files(std::move(*profile), lookup);
    settings_phase_ = SettingsPhase::initializing_dock;
    configure_logging(files, paths);
    if (arguments.preview_edge) { files.configuration.dock.edge = *arguments.preview_edge; }
    return std::move(files.configuration);
}

void LauncherApplication::configure_logging(launcher::ConfigurationFiles& files, const StartupPaths& paths)
{
    if (paths.override_profile_log) { files.configuration.logging.file = paths.initial_log; }
    Log& log = *startup_log_;
    log.configure(files.configuration.logging, configuration_path_.parent_path(), *file_context_);
    log_configured_ = true;
    // A staged replacement keeps buffering until the old process has exited.
    if (staged_restart_) { log.prepare(); }
    else { log.resume(); }
    for (const auto& source : files.color_sources) { log.write("Color definitions: ", jmd::operator+(source), "."); }
    for (const auto& source : files.icon_sources) { log.write("Icon file: ", jmd::operator+(source), "."); }
    for (const auto& warning : files.icon_warnings) { log.write("Icon unavailable; generic fallback: ", warning); }
}

void LauncherApplication::initialize_window(Window& window, const Arguments& arguments)
{
    const bool offscreen = arguments.smoke_test || !arguments.preview.empty();
    const bool report_runtime_errors = !offscreen && arguments.scenario.empty();
    const HRESULT result = window.initialize(offscreen, arguments.test_ui, staged_restart_, report_runtime_errors,
        update_startup_.ready != 0);
    settings_phase_ = SettingsPhase::inactive;
    if (FAILED(result)) {
        startup_log_->result("Window initialization failed", result);
        throw std::runtime_error("The drawing window could not be initialized.");
    }
}

void LauncherApplication::finish_restart(Window& window, launcher::DefaultDrawer* default_drawer)
{
    if (default_drawer) { default_drawer->reserve_restart(); }
    const auto completed = launcher::complete_restart_handoff(std::exchange(restart_, {}));
    if (!completed.success) { throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message)))); }
    if (default_drawer) { default_drawer->finish_restart(); }
    staged_restart_ = false;
    startup_log_->resume();
    startup_log_->write("Restart handoff complete: previous Launcher exited; replacement is ready.");
    window.reveal_after_restart();
}

void LauncherApplication::finish_update_startup(Window& window)
{
    const auto completed = launcher::complete_update_startup(std::exchange(update_startup_, {}));
    if (!completed.success) { throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message)))); }
    suppress_dialog_ = kScenarioBuild;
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
                startup_log_->write("Launcher exited normally.");
                return static_cast<int>(message.wParam);
            }
            if (update_startup_.ready && !message.hwnd && message.message == kUpdateStartupReadyMessage) {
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
        suppress_dialog_ = true;
        throw std::runtime_error("Injected version scenario fatal error.");
    }
    window.scenario_control(*command);
    window.adopt_background();
    return true;
}
#endif

void LauncherApplication::report_fatal_error(const std::exception& error)
{
    const bool monitored = update_startup_.ready != 0;
    const auto* settings = settings_phase_ == SettingsPhase::inactive ? nullptr :
        dynamic_cast<const launcher::ConfigError*>(&error);
    std::wstring_view settings_file;
    if (settings && !settings->source_file.empty()) { settings_file = settings->source_file.native(); }
    else if (settings && settings_phase_ == SettingsPhase::initializing_dock) { settings_file = configuration_path_.native(); }
    if (monitored) {
        launcher::report_update_startup_failure(std::exchange(update_startup_, {}),
            settings != nullptr, utf16(error.what()), settings_file,
            settings ? settings->source_line : 0, settings ? settings->source_column : 0);
    }
    if (startup_log_) {
        // An ordinary launch logs early failures to the default log.
        // A handoff reports them to its supervisor instead of mixing them
        // into the default log when it has no configured destination yet.
        if (!staged_restart_ && (!monitored || log_configured_)) { startup_log_->resume(); }
        startup_log_->write("Fatal: ", error.what());
    }
    if (restart_.parent != 0) {
        launcher::report_restart_failure(std::exchange(restart_, {}), utf16(error.what()), settings_file,
            settings ? settings->source_line : 0, settings ? settings->source_column : 0);
    }
    show_fatal_error(error, monitored);
}

void LauncherApplication::show_fatal_error(const std::exception& error, bool monitored)
{
    std::string message = error.what();
    const auto* color_error = dynamic_cast<const launcher::UnknownColorError*>(&error);
    if (color_error && show_color_report_ && !monitored) {
        try {
            const auto report = write_color_error_report(*color_error, configuration_path_,
                file_context_.value_or(launcher::FileLookup({}, {})));
            if (startup_log_) { startup_log_->write("Available colors report: ", utf8(report.wstring())); }
            return;
        } catch (const std::exception& report_error) {
            message += "\nCould not open the color report: " + std::string(report_error.what());
            if (startup_log_) { startup_log_->write(message); }
        }
    }
    if (!suppress_dialog_) {
        const std::wstring text = utf16(message);
        MessageBoxW(nullptr, text.c_str(), L"Launcher", MB_OK | MB_ICONERROR);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    return LauncherApplication(instance).run();
}
