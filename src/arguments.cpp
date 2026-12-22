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
#include <iterator>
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

struct Verb {
    std::wstring_view name;
    Operation operation;
};

constexpr Verb verbs[]{
    {L"+adobe-list"sv, Operation::list_adobe_cc},
    {L"+notification-activated"sv, Operation::notification},
    {L"+preview"sv, Operation::preview},
    {L"+show-all"sv, Operation::show_all},
    {L"+smoke-test"sv, Operation::smoke_test},
    {L"+stop"sv, Operation::stop},
};

Edge parse_edge(std::wstring_view value)
{
    if (value == L"top")  return Edge::top;
    if (value == L"right")  return Edge::right;
    if (value == L"bottom")  return Edge::bottom;
    if (value == L"left")  return Edge::left;
    throw std::runtime_error("Preview edge must be top, right, bottom, or left.");
}

} // namespace

void Arguments::read_command_line(Argv argv)
{
    auto remaining = Options{argv}.next();
    read_supervision(remaining);

    Verb selected{L"ordinary dock startup"sv, Operation::dock};
    if (remaining && std::wstring_view(remaining.front()).starts_with(L'+')) {
        const auto verb = std::ranges::find(verbs, std::wstring_view(remaining.front()), &Verb::name);
        if (verb == std::end(verbs))
            throw std::runtime_error(std::format("Unknown Launcher operation at argument {}.", argv.size() - remaining.size()));
        selected = *verb;
        remaining.advance(1);
    }

    isolated = selected.operation == Operation::smoke_test;
    for (; remaining; remaining.advance(1)) {
        const auto index = argv.size() - remaining.size();
        if (std::wstring_view(remaining.front()).starts_with(L'+'))
            throw std::runtime_error(std::format("Unexpected mode at argument {}. "
                "Use +supervised first and at most one operation before any options.", index));
        if (!read_option(selected.operation, remaining))
            throw std::runtime_error(std::format("Argument {} is not valid for {}.", index, jmd::operator+(utf8(selected.name))));
    }
    validate(selected.operation);
    operation_ = selected.operation;
}

void Arguments::read_supervision(Options& remaining)
{
    if (!remaining)  return;
    std::wstring_view mode = remaining.front();
    constexpr auto name = L"+supervised"sv;
    if (mode != name && !mode.starts_with(L"+supervised("))  return;
    supervised_ = true; // Malformed process handles also go to the supervisor.
    mode.remove_prefix(name.size());
    if (!mode.empty())  wait_before_reveal = reveal_handle(mode);
    remaining.advance(1);
}

bool Arguments::suppress_dialog() const noexcept
{
    // The isolated build stays unattended even after a successful update.
    if (LAUNCHER_VERSION_TEST_HOOKS || supervised_)  return true;
    if (operation_ == Operation::show_all || operation_ == Operation::list_adobe_cc)  return !output.empty();
    return operation_ != Operation::dock;
}

std::wstring_view Arguments::require_operand(Options& remaining, std::string_view expected)
{
    const std::wstring_view option = remaining.front();
    remaining.advance(1);
    const std::wstring_view operand = remaining.empty() ? L"" : remaining.front();
    if (operand.empty() || operand.starts_with(L'+') || operand.starts_with(L"--") || operand == L"-Embedding")
        throw std::runtime_error(std::format("{} requires {}.", jmd::operator+(utf8(option)), expected));
    return operand;
}

bool Arguments::read_profile_option(Options& remaining)
{
    const std::wstring_view option = remaining.front();
    if (option == L"--color-demo") {
        color_demo = true;
    } else if (option == L"--config" || !option.starts_with(L'-')) {
        if (!config.empty())  throw std::runtime_error("Supply only one configuration path.");
        if (option.empty())  throw std::runtime_error("Configuration filename must not be empty.");
        config = option == L"--config" ? require_operand(remaining, "a configuration filename") : option;
    } else {
        return false;
    }
    return true;
}

bool Arguments::read_output(Options& remaining)
{
    if (std::wstring_view(remaining.front()) != L"--output")  return false;
    output = require_operand(remaining, "an output filename");
    return true;
}

bool Arguments::read_render_option(Options& remaining)
{
    if (std::wstring_view(remaining.front()) != L"--edge")  return read_profile_option(remaining);
    preview_edge = parse_edge(require_operand(remaining, "an edge"));
    return true;
}

bool Arguments::read_test_ui(std::wstring_view option)
{
    if (option != L"--test-ui")  return false;
    test_ui = true;
    return true;
}

// Each reader consumes an operand only after recognizing its own option.
bool Arguments::read_option(Operation operation, Options& remaining)
{
    const std::wstring_view option = remaining.front();
    switch (operation) {
    case Operation::dock:
#if LAUNCHER_VERSION_TEST_HOOKS
        if (option == L"--version-scenario") {
            if (!scenario.empty())  throw std::runtime_error("Supply only one version scenario.");
            scenario = require_operand(remaining, "a scenario filename");
            return true;
        }
#endif
        return read_test_ui(option) || read_profile_option(remaining);
    case Operation::stop:
        return read_test_ui(option);
    case Operation::show_all:
        if (option != L"--report")  return read_output(remaining);
        show_all_report = true;
        return true;
    case Operation::list_adobe_cc:
        return read_output(remaining);
    case Operation::preview:
        if (option == L"--page") {
            preview_page = decimal_value<std::size_t>(require_operand(remaining, "a page number"),
                "Preview page must be a zero-based integer.");
        } else if (option == L"--isolated") {
            isolated = true;
        } else {
            return read_output(remaining) || read_render_option(remaining);
        }
        return true;
    case Operation::smoke_test:
        return read_test_ui(option) || read_render_option(remaining);
    case Operation::notification:
        return option == L"-Embedding"; // Windows can append this to the registered COM command.
    }
    return false;
}

void Arguments::validate(Operation operation) const
{
    if (color_demo && !config.empty())
        throw std::runtime_error("--color-demo cannot be combined with a configuration path.");
    if (operation == Operation::preview && output.empty())
        throw std::runtime_error("+preview requires --output and an output filename.");
    if (show_all_report && !output.empty())
        throw std::runtime_error("Use either --report or --output with +show-all.");
    if (wait_before_reveal && operation != Operation::dock)
        throw std::runtime_error("A delayed reveal requires a dock.");
#if LAUNCHER_VERSION_TEST_HOOKS
    if (operation != Operation::notification && (!scenario.is_absolute() || !config.is_absolute()))
        throw std::runtime_error("The instrumented build requires --version-scenario and --config with absolute paths.");
#endif
}

} // namespace launcher::app
