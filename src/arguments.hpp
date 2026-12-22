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

    void read_supervision(Options& remaining);
    static std::wstring_view require_operand(Options& remaining, std::string_view expected);
    bool read_option(Operation operation, Options& remaining);
    bool read_test_ui(std::wstring_view option);
    bool read_output(Options& remaining);
    bool read_render_option(Options& remaining);
    bool read_profile_option(Options& remaining);
    void validate(Operation operation) const;

    Operation operation_ = Operation::dock;
    bool supervised_ = false;

public:
    // argv includes the executable. Supervision applies even to parse errors.
    // Commit the operation only after validating the entire command line.
    void read_command_line(Argv argv);
    [[nodiscard]] Operation operation() const noexcept { return operation_; }
    [[nodiscard]] bool offscreen() const noexcept { return operation_ == Operation::preview || operation_ == Operation::smoke_test; }
    [[nodiscard]] bool normal_dock() const noexcept { return operation_ == Operation::dock && !color_demo; }
    [[nodiscard]] bool supervised() const noexcept { return supervised_; }
    [[nodiscard]] bool suppress_dialog() const noexcept;
    void startup_completed() noexcept { supervised_ = false; }

    bool show_all_report = false;
    bool isolated = false;
    bool test_ui = false;
    bool color_demo = false;
    std::filesystem::path output;
    std::uintptr_t wait_before_reveal = 0;
    std::filesystem::path config;
    std::filesystem::path scenario;
    std::size_t preview_page = 0;
    std::optional<launcher::Edge> preview_edge;
};

} // namespace launcher::app
