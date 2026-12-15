// Launcher - src/main.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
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

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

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

int activate_filesystem_notification()
{
    // COM launches this small mode after the dock has exited. Do not load any
    // configuration or create a second dock just to open the retained journal.
    launcher::AppNotification notification;
    const auto registered = notification.register_server(jmd::module_filename(), LAUNCHER_VERSION_TEST_HOOKS != 0);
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
    int result(int code) noexcept { exit_code_ = static_cast<unsigned int>(code); return code; }
    ~BackgroundLifetime() noexcept
    {
        if (executor_) { executor_->finish_process_if_busy(exit_code_); }
    }
private:
    std::unique_ptr<launcher::NativeVersionDiscoveryExecutor> executor_;
    unsigned int exit_code_ = 1;
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    BackgroundLifetime background;
    std::optional<Log> startup_log;
#if LAUNCHER_VERSION_TEST_HOOKS
    std::shared_ptr<launcher::VersionScenarios> scenario;
    struct ScenarioCleanup final {
        std::shared_ptr<launcher::VersionScenarios>& scenario;
        std::optional<Log>& log;
        ~ScenarioCleanup() noexcept {
            log.reset();
            if (scenario) { try { scenario->checkpoint("owners-cleaned"); } catch (...) {} }
        }
    } scenario_cleanup{scenario, startup_log};
#endif
    bool suppress_dialog = false;
#if LAUNCHER_VERSION_TEST_HOOKS
    // This build exists for unattended, isolated fixtures. Even malformed
    // command lines must not leave an unowned modal failure box behind.
    suppress_dialog = true;
#endif
    bool staged_restart = false;
    bool show_color_report = false;
    bool loading_settings = false;
    bool loading_dock_settings = false;
    bool log_configured = false;
    launcher::RestartHandles restart;
    launcher::UpdateStartupHandles update_startup;
    std::filesystem::path configuration_path;
    std::optional<launcher::FileLookup> file_context;
    try {
        const Arguments arguments = parse_arguments(suppress_dialog);
        if (arguments.notification_activated) { return background.result(activate_filesystem_notification()); }
#if LAUNCHER_VERSION_TEST_HOOKS
        if (!arguments.scenario.empty()) { scenario = launcher::VersionScenarios::load(arguments.scenario, arguments.config); }
#endif
        restart = arguments.restart;
        update_startup = arguments.update_startup;
        staged_restart = restart.parent != 0;
        suppress_dialog = suppress_dialog || arguments.smoke_test || arguments.stop || !arguments.preview.empty() || restart.parent != 0 || !arguments.scenario.empty();
        // A staged replacement reports settings errors to the running dock.
        // Opening Notepad here would interrupt the editor on every bad save.
        show_color_report = !staged_restart && !arguments.smoke_test && !arguments.stop &&
            arguments.preview.empty() && !arguments.test_ui && arguments.scenario.empty();
        ComApartment com;
        if (arguments.adobe_cc_list) {
            const auto report = launcher::adobe_cc_tab_report(launcher::scan_adobe_cc());
            const auto path = write_adobe_cc_report(report, arguments.adobe_cc_output);
            if (!arguments.adobe_cc_output.empty()) { return background.result(0); }
            const auto result = launcher::launch_prepared_action(filesystem_log_action(path));
            if (!result.success) { throw std::runtime_error("Cannot open the AdobeCC report in Notepad."); }
            return background.result(0);
        }
        const std::filesystem::path executable = jmd::module_filename();
        std::optional<launcher::DefaultDrawer> default_drawer;
        const bool default_handoff = arguments.config.empty() && !arguments.test_ui && arguments.scenario.empty() &&
            (staged_restart || update_startup.ready != 0);
        if (arguments.no_arguments || default_handoff) {
            default_drawer.emplace(executable.parent_path());
            if (!staged_restart && !default_drawer->start(arguments.no_arguments)) { return background.result(0); }
        }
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
        // Buffer startup messages until the configuration selects their destination.
        // A staged replacement keeps buffering until the old process has exited.
        Log& log = startup_log.emplace((test_mode ? test_directory : user_directory) / L"launcher.log");
#if LAUNCHER_VERSION_TEST_HOOKS
        if (scenario) { log.configure(launcher::LoggingOptions{scenario->output_directory() / L"launcher.log"}, scenario->output_directory()); }
#endif
        if (arguments.stop) {
            log.resume();
            return background.result(Window::stop_owned_instances(executable, log));
        }
        if (FAILED(com.result())) {
            log.result("COM initialization failed", com.result());
            throw std::runtime_error("Windows COM initialization failed.");
        }
        loading_settings = true;
        const launcher::FileLookup initial_files(executable, user_directory, {}, !arguments.config.empty());
        auto configuration_source = arguments.color_demo ? std::optional{launcher::resolve_color_demo_source(
            executable.parent_path() / L"examples" / L"demo_many_colors.toml", initial_files)} :
            launcher::resolve_configuration_source(arguments.config, initial_files, [&](const auto& destination) {
                if (suppress_dialog) { throw launcher::ConfigError(std::format("Cannot find Launcher.toml; supply --config or create '{}'", jmd::operator+(utf8(destination.wstring())))); }
                const auto text = L"Launcher.toml was not found.\n\nIf you use a configuration with another name, exit and start Launcher with that filename.\n\nCreate a starter configuration here?\n\n" + destination.wstring();
                return MessageBoxW(nullptr, text.c_str(), L"Launcher — Configuration needed", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
            });
        if (!configuration_source) { return background.result(0); }
        const auto config = *configuration_source->source.file_path();
        file_context.emplace(executable, user_directory, config.parent_path(), !arguments.config.empty() || arguments.color_demo);
        const auto& lookup = *file_context;
        configuration_path = config;
        const auto& build = launcher::current_build_info();
        log.write("Starting Launcher ", utf8(LAUNCHER_VERSION_WSTRING), "; config=", utf8(config.wstring()), ".");
        log.write("File lookup: mode=", lookup.portable() ? "portable" : "installed", "; configuration=", lookup.explicitly_named() ? "explicit" : "default", ".");
        log.write("Build: ", utf8(build.configuration), "; built=", utf8(build.built), "; git=", utf8(build.git_version), "; commit=",
            utf8(build.commit), "; source=", utf8(build.source_state), "; instrumentation=", utf8(build.instrumentation), ".");
        auto files = launcher::load_configuration_files(std::move(*configuration_source), lookup);
        loading_dock_settings = true;
        if (test_log_override) { files.configuration.logging.file = test_directory / L"launcher.log"; }
#if LAUNCHER_VERSION_TEST_HOOKS
        if (scenario) { files.configuration.logging.file = scenario->output_directory() / L"launcher.log"; }
#endif
        log.configure(files.configuration.logging, config.parent_path(), lookup);
        log_configured = true;
        if (restart.parent == 0) { log.resume(); }
        else { log.prepare(); }
        for (const auto& source : files.color_sources) { log.write("Color definitions: ", jmd::operator+(source), "."); }
        for (const auto& source : files.icon_sources) { log.write("Icon file: ", jmd::operator+(source), "."); }
        for (const auto& warning : files.icon_warnings) { log.write("Icon unavailable; generic fallback: ", warning); }
        if (arguments.preview_edge) { files.configuration.dock.edge = *arguments.preview_edge; }
        Window window(instance, std::move(files.configuration), config, lookup, log, background.executor()
#if LAUNCHER_VERSION_TEST_HOOKS
            , scenario, arguments.scenario
#endif
            );
        const HRESULT result = window.initialize(arguments.smoke_test || !arguments.preview.empty(), arguments.test_ui,
            restart.parent != 0, !arguments.smoke_test && arguments.preview.empty() && arguments.scenario.empty(),
            update_startup.ready != 0);
        loading_settings = false;
        if (FAILED(result)) {
            log.result("Window initialization failed", result);
            throw std::runtime_error("The drawing window could not be initialized.");
        }
        if (!arguments.preview.empty()) {
            return background.result(SUCCEEDED(window.render_preview(arguments.preview, arguments.preview_page)) ? 0 : 1);
        }
        if (arguments.smoke_test) {
            return background.result(SUCCEEDED(window.smoke_test()) ? 0 : 1);
        }
        if (restart.parent != 0) {
            if (default_drawer) { default_drawer->reserve_restart(); }
            const auto completed = launcher::complete_restart_handoff(std::exchange(restart, {}));
            if (!completed.success) { throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message)))); }
            if (default_drawer) { default_drawer->finish_restart(); }
            staged_restart = false;
            log.resume();
            log.write("Restart handoff complete: previous Launcher exited; replacement is ready.");
            window.reveal_after_restart();
        }
        window.enable_snapshot_hotkey();
        // Even a fullscreen-suppressed dock renders a first frame. Report
        // readiness from the main pump only, after all startup work returns.
        if (update_startup.ready && !PostThreadMessageW(GetCurrentThreadId(), kUpdateStartupReadyMessage, 0, 0)) {
            throw jmd::last_error("Cannot queue update startup readiness");
        }
        const std::array waits{background.executor().completion_event(), default_drawer ? default_drawer->reveal_event() : nullptr};
        const DWORD wait_count = default_drawer ? 2 : 1;
        for (;;) {
            // A modal loop can dispatch a file notification. Only this outer
            // loop may act on it or close the current dock for its replacement.
            window.process_reloads();
            const DWORD ready = MsgWaitForMultipleObjectsEx(wait_count, waits.data(), INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (ready == WAIT_FAILED) { throw jmd::last_error("Windows message wait failed"); }
            if (ready == WAIT_OBJECT_0) { window.collect_background(); }
            if (default_drawer && ready == WAIT_OBJECT_0 + 1) { window.reveal_from_launch(); }
            // Bound each dispatch batch so busy input cannot starve completed
            // searches. A manual-reset completion remains set during modal UI.
            MSG message{};
            for (unsigned int count = 0; count != 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count) {
#if LAUNCHER_VERSION_TEST_HOOKS
                if (scenario) {
                    const auto command = scenario->command(message.message, message.wParam, message.lParam);
                    if (command) {
                        if (command->kind == launcher::VersionScenarioCommandKind::fatal_error) {
                            suppress_dialog = true;
                            throw std::runtime_error("Injected version scenario fatal error.");
                        }
                        window.scenario_control(*command);
                        window.adopt_background();
                        continue;
                    }
                }
#endif
                if (message.message == WM_QUIT) {
                    log.write("Launcher exited normally.");
                    return background.result(static_cast<int>(message.wParam));
                }
                if (update_startup.ready && !message.hwnd && message.message == kUpdateStartupReadyMessage) {
                    const auto completed = launcher::complete_update_startup(std::exchange(update_startup, {}));
                    if (!completed.success) { throw std::runtime_error(std::string(jmd::operator+(utf8(completed.message)))); }
                    suppress_dialog = !arguments.scenario.empty();
                    window.show_pending_runtime_error();
                    continue;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
                window.adopt_background();
            }
        }
    } catch (const std::exception& error) {
        const bool monitored = update_startup.ready != 0;
        const auto* settings = loading_settings ? dynamic_cast<const launcher::ConfigError*>(&error) : nullptr;
        std::wstring_view settings_file;
        if (settings && !settings->source_file.empty()) { settings_file = settings->source_file.native(); }
        else if (settings && loading_dock_settings) { settings_file = configuration_path.native(); }
        if (monitored) {
            launcher::report_update_startup_failure(std::exchange(update_startup, {}),
                settings != nullptr, utf16(error.what()), settings_file,
                settings ? settings->source_line : 0, settings ? settings->source_column : 0);
        }
        if (startup_log) {
            // An ordinary launch logs early failures to the default log.
            // A handoff reports them to its supervisor instead of mixing them
            // into the default log when it has no configured destination yet.
            if (!staged_restart && (!monitored || log_configured)) { startup_log->resume(); }
            startup_log->write("Fatal: ", error.what());
        }
        if (restart.parent != 0) {
            launcher::report_restart_failure(std::exchange(restart, {}), utf16(error.what()), settings_file,
                settings ? settings->source_line : 0, settings ? settings->source_column : 0);
        }
        std::string message = error.what();
        if (const auto* color_error = dynamic_cast<const launcher::UnknownColorError*>(&error); color_error && show_color_report && !monitored) {
            try {
                const auto report = write_color_error_report(*color_error, configuration_path, file_context.value_or(launcher::FileLookup({}, {})));
                if (startup_log) { startup_log->write("Available colors report: ", utf8(report.wstring())); }
                return background.result(1);
            } catch (const std::exception& report_error) {
                message += "\nCould not open the color report: " + std::string(report_error.what());
                if (startup_log) { startup_log->write(message); }
            }
        }
        if (!suppress_dialog) {
            const std::wstring text = utf16(message);
            MessageBoxW(nullptr, text.c_str(), L"Launcher", MB_OK | MB_ICONERROR);
        }
        return background.result(1);
    }
}
