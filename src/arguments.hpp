// Launcher - src/arguments.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <filesystem>
#include <optional>
#endif

#include "launcher/config.hpp"
#include "launcher/restart.hpp"

namespace launcher::app {

struct Arguments final {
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

Arguments parse_arguments(bool& suppress_dialog);

} // namespace launcher::app
