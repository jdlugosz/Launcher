// Launcher - src/arguments.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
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

std::uintptr_t reveal_handle(std::wstring_view text)
{
    constexpr auto error = "Expected +supervised(0x...) with a nonzero process handle.";
    constexpr auto prefix = L"(0x"sv;
    if (!text.starts_with(prefix) || !text.ends_with(L')'))  throw std::runtime_error(error);
    text.remove_prefix(prefix.size());
    text.remove_suffix(1);
    std::intptr_t value = 0;
    for (auto ch : text) {
        if (ch >= L'A' && ch <= L'F')  ch += L'a' - L'A';
        const auto digit = ch >= L'0' && ch <= L'9' ? ch - L'0' :
            ch >= L'a' && ch <= L'f' ? ch - L'a' + 10 : -1;
        if (digit < 0 || value > (std::numeric_limits<std::intptr_t>::max() >> 4))
            throw std::runtime_error(error);
        value = value * 16 + digit;
    }
    if (!value)  throw std::runtime_error(error);
    return static_cast<std::uintptr_t>(value);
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

// These switches matter only until we select a single operation.
struct Arguments::Requests {
    bool notification = false;
    bool embedding = false;
    bool stop = false;
    bool list_adobe_cc = false;
    bool show_all = false;
};

void Arguments::read_command_line(Argv argv)
{
    auto options = Options{argv}.next();
    read_launch_mode(options);
    // A malformed ordinary command line always deserves a diagnostic.
    const auto requests = parse_options(options);
    operation_ = select_operation(requests);
}

void Arguments::read_launch_mode(Options& remaining)
{
    if (remaining.empty())  return;
    std::wstring_view mode = remaining.front();
    if (!mode.starts_with(L'+'))  return;
    mode.remove_prefix(1);
    constexpr auto name = L"supervised"sv;
    const auto word = std::wstring_view(mode.begin(), std::ranges::find(mode, L'('));
    if (word != name)  throw std::runtime_error("Unknown Launcher launch mode at argument 1.");
    supervised_ = true; // Malformed process handles also go to the supervisor.
    mode.remove_prefix(name.size());
    if (!mode.empty())  wait_before_reveal = reveal_handle(mode);
    remaining.advance(1);
}

bool Arguments::suppress_dialog() const noexcept
{
    // The isolated build stays unattended even after a successful update.
    if (LAUNCHER_VERSION_TEST_HOOKS || supervised_)  return true;
    if (operation_ == Operation::show_all)  return !show_all_output.empty();
    if (operation_ == Operation::list_adobe_cc)  return !adobe_cc_output.empty();
    return operation_ != Operation::dock;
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

Arguments::Requests Arguments::parse_options(Options options)
{
    Requests requests;
    for (auto remaining = options; remaining; remaining.advance(1)) {
        const std::wstring_view value(remaining.front());
        if (value == L"--notification-activated") {
            requests.notification = true;
        } else if (value == L"-Embedding") {
            requests.embedding = true;
        } else if (value == L"--smoke-test") {
            smoke_test = true;
        } else if (value == L"--show-all" || value == L"--show-all-report" || value == L"--show-all-output") {
            if (requests.show_all)  throw std::runtime_error("Select just one show-all option.");
            requests.show_all = true;
            show_all_report = value != L"--show-all";
            if (value == L"--show-all-output")  show_all_output = require_operand(remaining, "an output filename");
        } else if (value == L"--stop") {
            requests.stop = true;
        } else if (value == L"--test-ui") {
            test_ui = true;
        } else if (value == L"--color-demo") {
            color_demo = true;
        } else if (value == L"--adobe-cc-list") {
            requests.list_adobe_cc = true;
        } else if (value == L"--adobe-cc-list-output") {
            requests.list_adobe_cc = true;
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
    return requests;
}

Operation Arguments::select_operation(const Requests& requests) const
{
    const bool dock_options = !config.empty() || color_demo || requests.stop || smoke_test || test_ui ||
        !scenario.empty() || !preview.empty() || preview_edge || preview_page.value_or(0) != 0;
    if (requests.show_all && (dock_options || requests.list_adobe_cc || requests.notification ||
            requests.embedding || wait_before_reveal || preview_page))
        throw std::runtime_error("Show-all cannot be combined with other operations.");
    if (requests.list_adobe_cc && (dock_options || requests.notification || requests.embedding)) {
        throw std::runtime_error("AdobeCC listing cannot be combined with normal Launcher options.");
    }
    if (color_demo && (!config.empty() || requests.stop)) {
        throw std::runtime_error("--color-demo cannot be combined with a configuration path or stop.");
    }
    if (requests.notification) {
        if (dock_options) {
            throw std::runtime_error("Notification activation cannot be combined with normal Launcher options.");
        }
        return Operation::notification;
    }
    if (requests.embedding)  throw std::runtime_error("COM embedding requires notification activation.");
    if (preview_edge && preview.empty() && !smoke_test) {
        throw std::runtime_error("--preview-edge requires --render-preview or --smoke-test.");
    }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!scenario.empty() && (!config.is_absolute() ||
            !scenario.is_absolute() || requests.stop || smoke_test || !preview.empty())) {
        throw std::runtime_error("Version scenarios require explicit absolute scenario/configuration paths and cannot use stop, smoke, or preview.");
    }
    if (scenario.empty()) { throw std::runtime_error("The instrumented build requires --version-scenario and an explicit fixture configuration."); }
#endif
    if (requests.show_all)  return Operation::show_all;
    if (requests.list_adobe_cc)  return Operation::list_adobe_cc;
    if (requests.stop)  return Operation::stop;
    if (!preview.empty())  return Operation::preview;
    if (smoke_test)  return Operation::smoke_test;
    return Operation::dock;
}

} // namespace launcher::app
