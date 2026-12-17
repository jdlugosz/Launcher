// Launcher - src/arguments.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#endif

#include "launcher/config.hpp"
#include "launcher/restart.hpp"

namespace launcher::app {

class Arguments final {
    using Argv = std::span<const wchar_t* const>;
    using Options = std::ranges::subrange<Argv::iterator>;

    std::uintptr_t* synchronization_slot(std::wstring_view option) noexcept;
    void read_launch_mode(Options& remaining);
    static std::wstring_view require_operand(Options& remaining, std::string_view expected);
    void parse_options(Options options);
    void validate() const;

    bool embedding_ = false;
    bool supervised_ = false;
    bool unattended_ = false;

public:
    // argv includes the executable. Only the launch mode takes effect
    // before validation succeeds. All retained values are owned.
    void read_command_line(Argv argv);
    [[nodiscard]] bool supervised() const noexcept { return supervised_; }
    [[nodiscard]] bool suppress_dialog() const noexcept;
    void startup_completed() noexcept { supervised_ = unattended_ = false; }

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
