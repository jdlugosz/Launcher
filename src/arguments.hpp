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

namespace launcher::app {

// What the process will do, independently of who is supervising it.
enum class Operation { dock, stop, show_all, notification, list_adobe_cc, preview, smoke_test };

class Arguments final {
    using Argv = std::span<const wchar_t* const>;
    using Options = std::ranges::subrange<Argv::iterator>;

    void read_launch_mode(Options& remaining);
    static std::wstring_view require_operand(Options& remaining, std::string_view expected);
    struct Requests;
    Requests parse_options(Options options);
    Operation select_operation(const Requests& requests) const;

    Operation operation_ = Operation::dock;
    bool supervised_ = false;

public:
    // argv includes the executable. Only the launch mode takes effect
    // before validation succeeds. All retained values are owned.
    void read_command_line(Argv argv);
    [[nodiscard]] Operation operation() const noexcept { return operation_; }
    [[nodiscard]] bool offscreen() const noexcept { return operation_ == Operation::preview || operation_ == Operation::smoke_test; }
    [[nodiscard]] bool normal_dock() const noexcept { return operation_ == Operation::dock && !color_demo; }
    [[nodiscard]] bool supervised() const noexcept { return supervised_; }
    [[nodiscard]] bool suppress_dialog() const noexcept;
    void startup_completed() noexcept { supervised_ = false; }

    bool show_all_report = false;
    std::filesystem::path show_all_output;
    bool smoke_test = false; // Also isolates files when rendering a preview.
    bool test_ui = false;
    bool color_demo = false;
    std::filesystem::path adobe_cc_output;
    std::uintptr_t wait_before_reveal = 0;
    std::filesystem::path config;
    std::filesystem::path scenario;
    std::filesystem::path preview;
    std::optional<std::size_t> preview_page;
    std::optional<launcher::Edge> preview_edge;
};

} // namespace launcher::app
