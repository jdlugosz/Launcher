// Launcher - src/window.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>

#ifdef __INTELLISENSE__
#include <cstddef>
#include <filesystem>
#include <memory>
#endif

#ifndef LAUNCHER_VERSION_TEST_HOOKS
#define LAUNCHER_VERSION_TEST_HOOKS 0
#endif

namespace launcher {

class ConfigError;
struct Configuration;
class FileLookup;
class Log;
class NativeBackgroundExecutor;
#if LAUNCHER_VERSION_TEST_HOOKS
struct VersionScenarioCommand;
class VersionScenarios;
#endif

} // namespace launcher

namespace launcher::app {

class Window final {
public:
    Window(HINSTANCE instance, launcher::Configuration configuration,
        std::filesystem::path config_path, launcher::FileLookup files, Log& log, launcher::NativeBackgroundExecutor& background
#if LAUNCHER_VERSION_TEST_HOOKS
        , std::shared_ptr<launcher::VersionScenarios> scenario, std::filesystem::path scenario_path
#endif
        );
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    static DWORD drawer_process(HWND window) noexcept;
    static int stop_owned_instances(const std::filesystem::path& executable, Log& log);

    HRESULT initialize(bool smoke_test, bool test_ui, bool restart_pending, bool report_runtime_errors, bool monitor_startup);
    void show_pending_runtime_error();
    void enable_instance_requests(bool recovered, const std::wstring& scope);
    void show_recovery(const launcher::ConfigError& error);
    void reveal_after_restart();
    void collect_background();
    void adopt_background();
    void process_reloads();
    void enable_snapshot_hotkey();
    HRESULT render_preview(const std::filesystem::path& path, std::size_t page);
    HRESULT smoke_test();
#if LAUNCHER_VERSION_TEST_HOOKS
    void scenario_control(const launcher::VersionScenarioCommand& command);
#endif

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace launcher::app
