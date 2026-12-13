// Launcher - src/arguments.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "arguments.hpp"
#include "application_text.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef LAUNCHER_VERSION_TEST_HOOKS
#define LAUNCHER_VERSION_TEST_HOOKS 0
#endif

namespace launcher::app {

Arguments parse_arguments(bool& suppress_dialog)
{
    int count = 0;
    LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
    if (values == nullptr) {
        throw std::runtime_error("Cannot read the command line.");
    }
    // Discover bounded runs before validating any option. A malformed argument
    // must not leave an unattended export or smoke test waiting on a dialog.
    for (int index = 1; index < count; ++index) {
        const std::wstring_view value(values[index]);
        if (value == L"--smoke-test" || value == L"--stop" || value == L"--render-preview" || value == L"--notification-activated" || value == L"--adobe-cc-list-output" ||
                value == L"--update-ready" || value == L"--update-error"
#if LAUNCHER_VERSION_TEST_HOOKS
                || value == L"--version-scenario"
#endif
                ) {
            suppress_dialog = true;
        }
    }
    Arguments arguments;
    arguments.no_arguments = count == 1;
    bool configuration_supplied = false;
    bool embedding = false;
    try {
        for (int index = 1; index < count; ++index) {
            const std::wstring_view value(values[index]);
            if (value == L"--notification-activated") {
                arguments.notification_activated = true;
            } else if (value == L"-Embedding" || value == L"/Embedding" || value == L"-embedding" || value == L"/embedding") {
                embedding = true;
            } else if (value == L"--smoke-test") {
                arguments.smoke_test = true;
            } else if (value == L"--stop") {
                arguments.stop = true;
            } else if (value == L"--test-ui") {
                arguments.test_ui = true;
            } else if (value == L"--color-demo") {
                arguments.color_demo = true;
            } else if (value == L"--adobe-cc-list") {
                arguments.adobe_cc_list = true;
            } else if (value == L"--adobe-cc-list-output" && index + 1 < count) {
                arguments.adobe_cc_list = true;
                arguments.adobe_cc_output = values[++index];
                if (arguments.adobe_cc_output.empty()) { throw std::runtime_error("AdobeCC output filename must not be empty."); }
                suppress_dialog = true;
#if LAUNCHER_VERSION_TEST_HOOKS
            } else if (value == L"--version-scenario" && index + 1 < count) {
                if (!arguments.scenario.empty()) { throw std::runtime_error("Supply only one version scenario."); }
                arguments.scenario = values[++index];
#endif
            } else if (value == L"--render-preview" && index + 1 < count) {
                arguments.preview = values[++index];
            } else if (value == L"--preview-edge" && index + 1 < count) {
                const std::wstring_view edge(values[++index]);
                if (edge == L"top") { arguments.preview_edge = launcher::Edge::top; }
                else if (edge == L"right") { arguments.preview_edge = launcher::Edge::right; }
                else if (edge == L"bottom") { arguments.preview_edge = launcher::Edge::bottom; }
                else if (edge == L"left") { arguments.preview_edge = launcher::Edge::left; }
                else { throw std::runtime_error("Preview edge must be top, right, bottom, or left."); }
            } else if (value == L"--preview-page" && index + 1 < count) {
                const std::wstring_view page(values[++index]);
                if (page.empty() || !std::all_of(page.begin(), page.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
                    { throw std::runtime_error("Preview page must be a zero-based integer."); }
                arguments.preview_page = std::stoull(std::wstring(page));
            } else if ((value == L"--restart-wait" || value == L"--restart-ready" ||
                        value == L"--restart-cancel" || value == L"--restart-error" ||
                        value == L"--update-ready" || value == L"--update-error") && index + 1 < count) {
                auto& destination = value == L"--restart-wait" ? arguments.restart.parent :
                    value == L"--restart-ready" ? arguments.restart.ready :
                    value == L"--restart-cancel" ? arguments.restart.cancel :
                    value == L"--restart-error" ? arguments.restart.error :
                    value == L"--update-ready" ? arguments.update_startup.ready : arguments.update_startup.error;
                const std::wstring_view handle(values[++index]);
                if (destination != 0 || handle.empty() ||
                        !std::all_of(handle.begin(), handle.end(),
                            [](wchar_t character) { return character >= L'0' && character <= L'9'; })) {
                    throw std::runtime_error("Invalid startup synchronization handle.");
                }
                const auto numeric = std::stoull(std::wstring(handle));
                if (numeric == 0 || numeric > std::numeric_limits<std::uintptr_t>::max()) {
                    throw std::runtime_error("Invalid startup synchronization handle.");
                }
                destination = static_cast<std::uintptr_t>(numeric);
            } else if (value == L"--config" && index + 1 < count) {
                if (configuration_supplied) {
                    throw std::runtime_error("Supply only one configuration path.");
                }
                arguments.config = values[++index];
                configuration_supplied = true;
            } else if ((value.empty() || value.front() != L'-') && !configuration_supplied) {
                arguments.config = values[index];
                configuration_supplied = true;
            } else {
                throw std::runtime_error(std::format("Unknown or incomplete command line option: {}", jmd::operator+(utf8(value))));
            }
        }
    } catch (...) {
        LocalFree(values);
        throw;
    }
    LocalFree(values);
    if (configuration_supplied && arguments.config.empty()) { throw std::runtime_error("Configuration filename must not be empty."); }
    const bool restart = arguments.restart.parent || arguments.restart.ready || arguments.restart.cancel || arguments.restart.error;
    const bool monitor_startup = arguments.update_startup.ready || arguments.update_startup.error;
    if (monitor_startup && (!arguments.update_startup.ready || !arguments.update_startup.error)) {
        throw std::runtime_error("Update startup requires both synchronization handles.");
    }
    if (monitor_startup && (embedding || restart || arguments.notification_activated || arguments.stop ||
            arguments.smoke_test || arguments.color_demo || arguments.adobe_cc_list || !arguments.preview.empty())) {
        throw std::runtime_error("Update startup requires a normal Launcher launch.");
    }
    if (arguments.adobe_cc_list && (configuration_supplied || arguments.color_demo || arguments.notification_activated ||
            embedding || restart || arguments.stop || arguments.smoke_test || arguments.test_ui || !arguments.scenario.empty() ||
            !arguments.preview.empty() || arguments.preview_edge || arguments.preview_page != 0)) {
        throw std::runtime_error("AdobeCC listing cannot be combined with normal Launcher options.");
    }
    if (arguments.color_demo && (configuration_supplied || arguments.stop || restart)) {
        throw std::runtime_error("--color-demo cannot be combined with a configuration path, stop or restart handoff.");
    }
    if (arguments.notification_activated) {
        if (configuration_supplied || arguments.color_demo || restart || arguments.stop || arguments.smoke_test || arguments.test_ui ||
                !arguments.scenario.empty() || !arguments.preview.empty() || arguments.preview_edge || arguments.preview_page != 0) {
            throw std::runtime_error("Notification activation cannot be combined with normal Launcher options.");
        }
        return arguments;
    }
    if (embedding) { throw std::runtime_error("COM embedding requires notification activation."); }
    if (restart && (!arguments.restart.parent || !arguments.restart.ready || !arguments.restart.cancel || !arguments.restart.error)) {
        throw std::runtime_error("Restart requires all synchronization handles.");
    }
    if (restart && (arguments.stop || arguments.smoke_test || !arguments.preview.empty())) {
        throw std::runtime_error("Restart handoff cannot be combined with stop or smoke-test.");
    }
    if (arguments.preview_edge && arguments.preview.empty() && !arguments.smoke_test) {
        throw std::runtime_error("--preview-edge requires --render-preview or --smoke-test.");
    }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (!arguments.scenario.empty() && (!configuration_supplied || !arguments.config.is_absolute() ||
            !arguments.scenario.is_absolute() || arguments.stop || arguments.smoke_test || !arguments.preview.empty())) {
        throw std::runtime_error("Version scenarios require explicit absolute scenario/configuration paths and cannot use stop, smoke, or preview.");
    }
    if (arguments.scenario.empty()) { throw std::runtime_error("The instrumented build requires --version-scenario and an explicit fixture configuration."); }
#endif
    return arguments;
}

} // namespace launcher::app
