// Launcher - src/arguments.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#endif

#include "application_text.hpp"
#include "arguments.hpp"

#ifndef LAUNCHER_VERSION_TEST_HOOKS
#define LAUNCHER_VERSION_TEST_HOOKS 0
#endif

namespace launcher::app {
namespace {

using namespace std::literals::string_view_literals;

template<class Handles>
struct HandleOption {
    std::wstring_view name;
    std::uintptr_t Handles::* member;
};

template<class Handles, std::size_t N>
consteval auto handle_table(const HandleOption<Handles> (&entries)[N])
{
    auto table = std::to_array(entries);
    constexpr auto key = &HandleOption<Handles>::name;
    std::ranges::sort(table, {}, key);
    if (std::ranges::adjacent_find(table, {}, key) != table.end())  throw "Duplicate synchronization option";
    return table;
}

constexpr auto restart_options = handle_table<RestartHandles>({
    {L"wait"sv,   &RestartHandles::parent},
    {L"ready"sv,  &RestartHandles::ready},
    {L"cancel"sv, &RestartHandles::cancel},
    {L"error"sv,  &RestartHandles::error},
});

constexpr auto update_options = handle_table<UpdateStartupHandles>({
    {L"ready"sv, &UpdateStartupHandles::ready},
    {L"error"sv, &UpdateStartupHandles::error},
});

template<class Handles>
constexpr std::uintptr_t* find_handle(Handles& handles, const auto& table, std::wstring_view name) noexcept
{
    const auto it = std::ranges::lower_bound(table, name, {}, &HandleOption<Handles>::name);
    if (it == table.end() || it->name != name)  return nullptr;
    return &(handles.*it->member);
}

template<std::unsigned_integral Number>
Number decimal_value(std::wstring_view digits, const char* error)
{
    // require_operand has already rejected the empty string.
    Number value = 0;
    for (const auto c : digits) {
        if (c < L'0' || c > L'9')  throw std::runtime_error(error);
        const auto digit = static_cast<Number>(c - L'0');
        if (value > (std::numeric_limits<Number>::max() - digit) / 10)  throw std::runtime_error(error);
        value = value * 10 + digit;
    }
    return value;
}

} // namespace

void Arguments::read_command_line(Argv argv)
{
    auto options = Options{argv}.next();
    read_launch_mode(options);
    no_arguments = options.empty();
    parse_options(options);
    validate();
    // A malformed ordinary command line always deserves a diagnostic.
    // Older supervisors supply the handles without a launch mode.
    unattended_ = smoke_test || stop || notification_activated || !preview.empty() ||
        !adobe_cc_output.empty() || restart.parent || update_startup.ready;
}

void Arguments::read_launch_mode(Options& remaining)
{
    if (remaining.empty())  return;
    std::wstring_view mode = remaining.front();
    if (!mode.starts_with(L'+'))  return;
    mode.remove_prefix(1);
    if (mode != L"supervised"sv)  throw std::runtime_error("Unknown Launcher launch mode at argument 1.");
    supervised_ = true;
    remaining.advance(1);
}

bool Arguments::suppress_dialog() const noexcept
{
    // The isolated build stays unattended even after a successful update.
    return LAUNCHER_VERSION_TEST_HOOKS != 0 || supervised_ || unattended_;
}

std::wstring_view Arguments::require_operand(Options& remaining, std::string_view expected)
{
    const std::wstring_view option = remaining.front();
    remaining.advance(1);
    const std::wstring_view operand = remaining.empty() ? L"" : remaining.front();
    if (operand.empty() || operand.starts_with(L"--") || operand == L"-Embedding") {
        throw std::runtime_error(std::format("{} requires {}.", jmd::operator+(utf8(option)), expected));
    }
    return operand;
}

// Return the address of the destination field, even before it has a value.
std::uintptr_t* Arguments::synchronization_slot(std::wstring_view option) noexcept
{
    constexpr auto restart_prefix = L"--restart-"sv;
    constexpr auto update_prefix = L"--update-"sv;
    if (option.starts_with(restart_prefix)) {
        option.remove_prefix(restart_prefix.size());
        return find_handle(restart, restart_options, option);
    }
    if (option.starts_with(update_prefix)) {
        option.remove_prefix(update_prefix.size());
        return find_handle(update_startup, update_options, option);
    }
    return nullptr;
}

void Arguments::parse_options(Options options)
{
    for (auto remaining = options; remaining; remaining.advance(1)) {
        const std::wstring_view value(remaining.front());
        if (value == L"--notification-activated") {
            notification_activated = true;
        } else if (value == L"-Embedding") {
            embedding_ = true;
        } else if (value == L"--smoke-test") {
            smoke_test = true;
        } else if (value == L"--stop") {
            stop = true;
        } else if (value == L"--test-ui") {
            test_ui = true;
        } else if (value == L"--color-demo") {
            color_demo = true;
        } else if (value == L"--adobe-cc-list") {
            adobe_cc_list = true;
        } else if (value == L"--adobe-cc-list-output") {
            adobe_cc_list = true;
            adobe_cc_output = require_operand(remaining, "an output filename");
#if LAUNCHER_VERSION_TEST_HOOKS
        } else if (value == L"--version-scenario") {
            if (!scenario.empty()) { throw std::runtime_error("Supply only one version scenario."); }
            scenario = require_operand(remaining, "a scenario filename");
#endif
        } else if (value == L"--render-preview") {
            preview = require_operand(remaining, "an output filename");
        } else if (value == L"--preview-edge") {
            const auto edge = require_operand(remaining, "an edge");
            if (edge == L"top") { preview_edge = launcher::Edge::top; }
            else if (edge == L"right") { preview_edge = launcher::Edge::right; }
            else if (edge == L"bottom") { preview_edge = launcher::Edge::bottom; }
            else if (edge == L"left") { preview_edge = launcher::Edge::left; }
            else { throw std::runtime_error("Preview edge must be top, right, bottom, or left."); }
        } else if (value == L"--preview-page") {
            preview_page = decimal_value<std::size_t>(require_operand(remaining, "a page number"),
                "Preview page must be a zero-based integer.");
        } else if (auto* destination = synchronization_slot(value)) {
            constexpr auto error = "Invalid startup synchronization handle.";
            const auto handle = decimal_value<std::uintptr_t>(require_operand(remaining, "a synchronization handle"), error);
            if (*destination || !handle)  throw std::runtime_error(error);
            *destination = handle;
        } else if (value == L"--config") {
            if (!config.empty())  throw std::runtime_error("Supply only one configuration path.");
            config = require_operand(remaining, "a configuration filename");
        } else if (!value.starts_with(L'-') && config.empty()) {
            if (value.empty())  throw std::runtime_error("Configuration filename must not be empty.");
            config = value;
        } else {
            const auto index = options.size() - remaining.size() + (supervised_ ? 2 : 1);
            throw std::runtime_error(std::format("Unknown command line option at argument {}.", index));
        }
    }
}

void Arguments::validate() const
{
    const bool restarting = restart.parent || restart.ready || restart.cancel || restart.error;
    const bool monitor_startup = update_startup.ready || update_startup.error;
    if (monitor_startup && (!update_startup.ready || !update_startup.error)) {
        throw std::runtime_error("Update startup requires both synchronization handles.");
    }
    if (monitor_startup && (embedding_ || restarting || notification_activated || stop ||
            smoke_test || color_demo || adobe_cc_list || !preview.empty())) {
        throw std::runtime_error("Update startup requires a normal Launcher launch.");
    }
    if (adobe_cc_list && (!config.empty() || color_demo || notification_activated ||
            embedding_ || restarting || stop || smoke_test || test_ui || !scenario.empty() ||
            !preview.empty() || preview_edge || preview_page != 0)) {
        throw std::runtime_error("AdobeCC listing cannot be combined with normal Launcher options.");
    }
    if (color_demo && (!config.empty() || stop || restarting)) {
        throw std::runtime_error("--color-demo cannot be combined with a configuration path, stop or restart handoff.");
    }
    if (notification_activated) {
        if (!config.empty() || color_demo || restarting || stop || smoke_test || test_ui ||
                !scenario.empty() || !preview.empty() || preview_edge || preview_page != 0) {
            throw std::runtime_error("Notification activation cannot be combined with normal Launcher options.");
        }
        return;
    }
    if (embedding_) { throw std::runtime_error("COM embedding requires notification activation."); }
    if (restarting && (!restart.parent || !restart.ready || !restart.cancel || !restart.error)) {
        throw std::runtime_error("Restart requires all synchronization handles.");
    }
    if (restarting && (stop || smoke_test || !preview.empty())) {
        throw std::runtime_error("Restart handoff cannot be combined with stop or smoke-test.");
    }
    if (preview_edge && preview.empty() && !smoke_test) {
        throw std::runtime_error("--preview-edge requires --render-preview or --smoke-test.");
    }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!scenario.empty() && (!config.is_absolute() ||
            !scenario.is_absolute() || stop || smoke_test || !preview.empty())) {
        throw std::runtime_error("Version scenarios require explicit absolute scenario/configuration paths and cannot use stop, smoke, or preview.");
    }
    if (scenario.empty()) { throw std::runtime_error("The instrumented build requires --version-scenario and an explicit fixture configuration."); }
#endif
}

} // namespace launcher::app
