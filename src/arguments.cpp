// Launcher - src/arguments.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.process;
#else
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <future>
#include <limits>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include <jmd/process.hpp>
#endif

#include "arguments.hpp"

#ifndef LAUNCHER_VERSION_TEST_HOOKS
#define LAUNCHER_VERSION_TEST_HOOKS 0
#endif

namespace launcher::app {
namespace {

using namespace std::literals::string_view_literals;

constexpr std::wstring_view unattended_options[]{
    L"--smoke-test"sv, L"--stop"sv, L"--render-preview"sv,
    L"--notification-activated"sv, L"--adobe-cc-list-output"sv,
#if LAUNCHER_VERSION_TEST_HOOKS
    L"--version-scenario"sv,
#endif
};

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

} // namespace

void Arguments::read_command_line()
{
    const auto argv = jmd::GetWindowsArgs();
    const auto options = Options{argv}.next();
    no_arguments = options.empty();

    // An earlier malformed option must not hide a handoff and leave the
    // parent waiting on a dialog. Scan before consuming any operands.
    for (const std::wstring_view option : options) {
        if (is_unattended_option(option)) {
            suppress_dialog_ = true;
            break;
        }
    }
    parse_options(options);
    validate();
}

bool Arguments::suppress_dialog() const noexcept
{
    // The isolated build stays unattended even after a successful update.
    return LAUNCHER_VERSION_TEST_HOOKS != 0 || suppress_dialog_;
}

bool Arguments::is_unattended_option(std::wstring_view option) noexcept
{
    return std::ranges::contains(unattended_options, option) || synchronization_slot(option) != nullptr;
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
        const bool has_operand = remaining.size() > 1;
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
        } else if (value == L"--adobe-cc-list-output" && has_operand) {
            adobe_cc_list = true;
            adobe_cc_output = remaining.advance(1).front();
            if (adobe_cc_output.empty()) { throw std::runtime_error("AdobeCC output filename must not be empty."); }
#if LAUNCHER_VERSION_TEST_HOOKS
        } else if (value == L"--version-scenario" && has_operand) {
            if (!scenario.empty()) { throw std::runtime_error("Supply only one version scenario."); }
            scenario = remaining.advance(1).front();
#endif
        } else if (value == L"--render-preview" && has_operand) {
            preview = remaining.advance(1).front();
            if (preview.empty()) { throw std::runtime_error("Preview output filename must not be empty."); }
        } else if (value == L"--preview-edge" && has_operand) {
            const std::wstring_view edge(remaining.advance(1).front());
            if (edge == L"top") { preview_edge = launcher::Edge::top; }
            else if (edge == L"right") { preview_edge = launcher::Edge::right; }
            else if (edge == L"bottom") { preview_edge = launcher::Edge::bottom; }
            else if (edge == L"left") { preview_edge = launcher::Edge::left; }
            else { throw std::runtime_error("Preview edge must be top, right, bottom, or left."); }
        } else if (value == L"--preview-page" && has_operand) {
            const std::wstring_view page(remaining.advance(1).front());
            if (page.empty() || !std::all_of(page.begin(), page.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
                { throw std::runtime_error("Preview page must be a zero-based integer."); }
            preview_page = std::stoull(std::wstring(page));
        } else if (auto* destination = synchronization_slot(value); destination && has_operand) {
            const std::wstring_view handle(remaining.advance(1).front());
            if (*destination != 0 || handle.empty() ||
                    !std::all_of(handle.begin(), handle.end(),
                        [](wchar_t character) { return character >= L'0' && character <= L'9'; })) {
                throw std::runtime_error("Invalid startup synchronization handle.");
            }
            const auto numeric = std::stoull(std::wstring(handle));
            if (numeric == 0 || numeric > std::numeric_limits<std::uintptr_t>::max()) {
                throw std::runtime_error("Invalid startup synchronization handle.");
            }
            *destination = static_cast<std::uintptr_t>(numeric);
        } else if (value == L"--config" && has_operand) {
            if (configuration_supplied_) {
                throw std::runtime_error("Supply only one configuration path.");
            }
            config = remaining.advance(1).front();
            configuration_supplied_ = true;
        } else if ((value.empty() || value.front() != L'-') && !configuration_supplied_) {
            config = value;
            configuration_supplied_ = true;
        } else {
            const auto index = options.size() - remaining.size() + 1;
            throw std::runtime_error(std::format("Unknown or incomplete command line option at argument {}.", index));
        }
    }
}

void Arguments::validate() const
{
    if (configuration_supplied_ && config.empty()) { throw std::runtime_error("Configuration filename must not be empty."); }
    const bool restarting = restart.parent || restart.ready || restart.cancel || restart.error;
    const bool monitor_startup = update_startup.ready || update_startup.error;
    if (monitor_startup && (!update_startup.ready || !update_startup.error)) {
        throw std::runtime_error("Update startup requires both synchronization handles.");
    }
    if (monitor_startup && (embedding_ || restarting || notification_activated || stop ||
            smoke_test || color_demo || adobe_cc_list || !preview.empty())) {
        throw std::runtime_error("Update startup requires a normal Launcher launch.");
    }
    if (adobe_cc_list && (configuration_supplied_ || color_demo || notification_activated ||
            embedding_ || restarting || stop || smoke_test || test_ui || !scenario.empty() ||
            !preview.empty() || preview_edge || preview_page != 0)) {
        throw std::runtime_error("AdobeCC listing cannot be combined with normal Launcher options.");
    }
    if (color_demo && (configuration_supplied_ || stop || restarting)) {
        throw std::runtime_error("--color-demo cannot be combined with a configuration path, stop or restart handoff.");
    }
    if (notification_activated) {
        if (configuration_supplied_ || color_demo || restarting || stop || smoke_test || test_ui ||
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
    if (!scenario.empty() && (!configuration_supplied_ || !config.is_absolute() ||
            !scenario.is_absolute() || stop || smoke_test || !preview.empty())) {
        throw std::runtime_error("Version scenarios require explicit absolute scenario/configuration paths and cannot use stop, smoke, or preview.");
    }
    if (scenario.empty()) { throw std::runtime_error("The instrumented build requires --version-scenario and an explicit fixture configuration."); }
#endif
}

} // namespace launcher::app
