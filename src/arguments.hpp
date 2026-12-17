// Launcher - src/arguments.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <ranges>
#include <string_view>
#endif

#include "launcher/config.hpp"
#include "launcher/restart.hpp"

namespace launcher::app {

class Arguments final {
    using Options = std::ranges::subrange<const wchar_t* const*>;

    std::uintptr_t* synchronization_slot(std::wstring_view option) noexcept;
    bool is_unattended_option(std::wstring_view option) noexcept;
    void parse_options(Options options);
    void validate() const;

    bool configuration_supplied_ = false;
    bool embedding_ = false;
    bool suppress_dialog_ = false;

public:
    // The caller can still query suppress_dialog() if parsing throws.
    void read_command_line();
    [[nodiscard]] bool suppress_dialog() const noexcept;
    void update_startup_completed() noexcept { suppress_dialog_ = false; }

    bool no_arguments = false;
    bool notification_activated = false;
    bool smoke_test = false;
    bool stop = false;
    bool test_ui = false;
    bool color_demo = false;
    bool adobe_cc_list = false;
    std::filesystem::path adobe_cc_output;
    launcher::RestartHandles restart;
    launcher::UpdateStartupHandles update_startup;
    std::filesystem::path config;
    std::filesystem::path scenario;
    std::filesystem::path preview;
    std::size_t preview_page = 0;
    std::optional<launcher::Edge> preview_edge;
};

} // namespace launcher::app
