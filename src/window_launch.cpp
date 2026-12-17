// Launcher - src/window_launch.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"
#include <mmsystem.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <exception>
#include <format>
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher_resource.h"

#if LAUNCHER_VERSION_TEST_HOOKS
#include "launcher/version_scenarios.hpp"
#endif

namespace launcher::app {

void Window::Impl::launch_icon(std::size_t index, std::u8string verb, bool from_menu,
    bool reveal, const launcher::TargetVersion* installation,
    const launcher::PreparedLaunch* snapshot, bool alternate)
{
    if (index >= icons_.size() || (!from_menu && !icon_tooltips_permitted())) { return; }
    const auto item_index = icons_[index].item_index;
    const auto& item = configuration_.tabs[active_tab_].items.at(item_index);
    const auto& action = alternate ? item.shift_launch : item.launch;
    if (!action) {
        if (smoke_mode_) { ++smoke_chirp_count_; }
        else { PlaySoundW(MAKEINTRESOURCEW(IDW_NO_ACTION_DING), GetModuleHandleW(nullptr), SND_RESOURCE | SND_ASYNC | SND_NODEFAULT | SND_NOSTOP); }
        return;
    }
    if (smoke_mode_) {
        ++smoke_launch_count_;
        smoke_last_launch_ = std::pair{active_tab_, item_index};
        smoke_cached_launch_ = action;
        if (!alternate) { return; } // Drawing tests never execute configured programs.
    }
    const auto label = icons_[index].label;
    if (alternate) {
        // Alternate activation owns its action immediately. Never reuse the
        // normal target's prepared launch or its pinned version selection.
        start_item_launch(item, label, verb, reveal, nullptr, nullptr, &*action, true);
        return;
    }
    const auto prepared = snapshot ? *snapshot : installation ? launcher::PreparedLaunch{} : prepared_icon_launch(index);
    // Mouse-up has already cleared pressed_icon_. Keep this action's
    // displayed target frozen through attention, collection and dispatch.
    const bool previous_hold = std::exchange(version_gesture_dispatch_, true);
    struct GestureHold final { bool& value; bool previous; ~GestureHold() { value = previous; } } hold{version_gesture_dispatch_, previous_hold};
    if (const auto key = version_search(item); key && !from_menu) {
        request_item_versions(item);
        if (!prepared.action) {
            const auto state = versions_->state(*key);
            if (state && state->activity != launcher::VersionDiscoveryActivity::idle) {
                const auto source = std::pair{active_tab_, item_index};
                const auto duplicate = std::find_if(pending_version_launches_.begin(), pending_version_launches_.end(),
                    [&](const auto& intent) { return intent.source == source && intent.verb == verb && intent.reveal == reveal; });
                if (duplicate != pending_version_launches_.end()) { return; }
                PendingVersionLaunch intent{item, label, std::move(verb), reveal, *key, state->last_attempt};
                intent.source = source;
                intent.pinned_version = default_item_version(item);
                pending_version_launches_.push_back(std::move(intent));
                if (versions_->retain_pending(*key)) {
                    log_.write("Version launch queued for initial discovery: label=", item.label, ".");
                    capture_version_results();
                    return;
                }
                pending_version_launches_.pop_back();
            }
            // A cold action consumes this visit's terminal outcome. Never
            // feed an unresolved pattern back to the synchronous preparer.
            std::optional<launcher::LaunchAction> resolved;
            if (state && state->snapshot && state->last_attempt &&
                state->last_attempt->failure == launcher::VersionDiscoveryFailure::none &&
                state->last_attempt->observation.status == launcher::TargetScanStatus::complete) {
                const launcher::ItemVersionCatalog catalog(*item.launch, state->snapshot);
                if (const auto selected = catalog.select(default_item_version(item)).version) { resolved = resolved_item_action(item, selected); }
            }
            const auto failure = resolved ? std::nullopt : version_selection_failure(state, default_item_version(item));
            start_item_launch(item, label, verb, reveal, nullptr, nullptr, resolved ? &*resolved : nullptr, true,
                failure ? &*failure : nullptr);
            return;
        }
    }
    start_item_launch(item, label, verb, reveal, installation, installation ? nullptr : &prepared);
}

void Window::Impl::start_item_launch(const launcher::Item& item, const std::wstring& label,
    const std::u8string& verb, bool reveal, const launcher::TargetVersion* installation,
    const launcher::PreparedLaunch* snapshot, const launcher::LaunchAction* resolved_override,
    bool resolved_only, const launcher::LaunchResult* resolution_failure)
{
    if (window_ == nullptr) { return; }
    const auto resolved = snapshot && snapshot->action ? item.launch : resolved_only
        ? resolved_override ? std::optional(*resolved_override) : std::nullopt
        : resolved_item_action(item, installation);
    if (smoke_mode_) {
        smoke_cached_launch_ = resolved;
        smoke_cached_launch_label_ = label;
        return; // Queued-click smoke checks never activate configured targets.
    }
    auto completion = std::make_shared<LaunchCompletion>();
    completion->label = label;
    if (!resolved) {
        completion->result = resolution_failure ? *resolution_failure : launcher::LaunchResult{false, ERROR_FILE_NOT_FOUND,
            L"No installed version matches \"" + utf16(item.launch->target) + L"\"."};
        completion->ready.store(true, std::memory_order_release);
        launch_completions_.push_back(completion);
        finish_launch();
        return;
    }
    const auto action = *resolved;
    // A missing presentation is not a reason to perform path/registry work
    // on the UI thread. Its explicit action is prepared by this worker.
    const auto prepared = snapshot && snapshot->action ? std::optional(*snapshot) : std::nullopt;
    const auto directory = config_directory_;
    const auto editor = action.handler == u8"configuration_editor" ? std::optional(configuration_.configuration_editor) : std::nullopt;
#if LAUNCHER_VERSION_TEST_HOOKS
    const auto scenario = scenario_;
#endif
    launch_completions_.push_back(completion);
    try {
        // Shell activation can wait for another app or extension. Keep it
        // off the drawing thread; the worker owns all data it references.
        background_.start([completion, prepared, action, directory, verb, reveal, editor
#if LAUNCHER_VERSION_TEST_HOOKS
            , scenario
#endif
            ] {
            try {
                const auto launch = prepared ? *prepared : launcher::prepare_launch_action(action, directory);
                if (!launch.action) {
                    completion->result = launch.result;
#if LAUNCHER_VERSION_TEST_HOOKS
                } else if (scenario) {
                    scenario->capture_action(launch, jmd::operator+(verb), reveal);
                    completion->result = {true, 0, {}};
#endif
                } else if (reveal) {
                    completion->result = launcher::reveal_launch_target(*launch.action, 0);
                } else {
                    completion->result = launcher::launch_prepared_action(*launch.action, 0, verb, editor ? &*editor : nullptr);
                }
            } catch (const std::exception& error) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                assign_diagnostic(completion->result.message, error);
            } catch (...) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                jmd::diagnostic_failure();
            }
            completion->ready.store(true, std::memory_order_release);
        });
    } catch (const std::exception&) {
        completion->result.error_code = ERROR_NOT_ENOUGH_MEMORY;
        jmd::try_diagnostic([&] { completion->result.message = L"Cannot start a launch worker."; });
        completion->ready.store(true, std::memory_order_release);
        finish_launch();
        return;
    }

    const auto log_request = [&](const auto& target) {
        log_.write("Launch requested: label=", item.label, "; handler=", action.handler, "; target=", target, ".");
    };
    if (prepared) { log_request(prepared->action->target); }
    else { log_request(action.target); }
}

void Window::Impl::finish_launch()
{
    if (launch_dialog_active_ || menu_active_ || pressed_icon_ || drag_ || version_gesture_dispatch_) { return; }
    while (window_ != nullptr) {
        const auto ready = std::find_if(launch_completions_.begin(), launch_completions_.end(),
            [](const auto& completion) { return completion->ready.load(std::memory_order_acquire); });
        if (ready == launch_completions_.end()) { return; }
        const auto completion = *ready;
        launch_completions_.erase(ready);
        // Shell can switch to the secure desktop even for an ordinary Open
        // of a program requiring elevation. Recover on every completion,
        // including cancellation, without reloading the cached Shell icons.
        recover_drawing();
        if (completion->result.success) {
            log_.write("Launch accepted: label=", completion->label, ".");
            if (completion->result.message.empty()) { continue; }
        } else if (completion->result.cancelled()) {
            log_.write("Icon action canceled: label=", completion->label, ".");
            continue;
        } else {
            jmd::try_diagnostic([&] {
                log_.result(std::format("Launch failed: label={}", jmd::operator+(utf8(completion->label))),
                    completion->result.as_hresult());
            });
#if LAUNCHER_VERSION_TEST_HOOKS
            if (scenario_) { scenario_->capture_action_failure(completion->result); continue; }
#endif
        }
        std::optional<std::wstring> failure;
        const wchar_t* message = completion->result.message.c_str();
        if (!completion->result.success) {
            jmd::try_diagnostic([&] {
                failure.emplace(std::format(L"Could not complete the action for \"{}\".\n\n{}", completion->label,
                    completion->result.message.empty() ? L"Windows could not complete the launch." : message));
            });
            message = failure ? failure->c_str() : L"Windows could not complete the launch.";
        }
        launch_dialog_active_ = true;
        set_interaction_hold(true);
        MessageBoxW(window_, message, L"Launcher", MB_OK | (completion->result.success ? MB_ICONWARNING : MB_ICONERROR));
        set_interaction_hold(false);
        launch_dialog_active_ = false;
    }
}

void Window::Impl::open_filesystem_error_log(const std::filesystem::path& journal)
{
    if (!launcher::AppNotification::valid_journal_path(journal)) { return; }
    auto completion = std::make_shared<LaunchCompletion>();
    completion->label = L"Filesystem error log";
    launch_completions_.push_back(completion);
    try {
        background_.start([completion, journal, editor = configuration_.configuration_editor, directory = config_directory_] {
            try { completion->result = launcher::open_in_editor(editor, directory, journal); }
            catch (...) { completion->result = {false, ERROR_GEN_FAILURE, L"Windows could not open the filesystem error log."}; }
            completion->ready.store(true, std::memory_order_release);
        });
        log_.write("Filesystem notification clicked; opening error log.");
        scenario_checkpoint("filesystem-notification-open-log");
    } catch (...) {
        completion->result = {false, ERROR_NOT_ENOUGH_MEMORY, L"Cannot start an error-log opening worker."};
        completion->ready.store(true, std::memory_order_release);
        finish_launch();
    }
}

void Window::Impl::start_properties(const launcher::NativeLaunchAction& target, const std::wstring& label)
{
    if (smoke_mode_) { smoke_properties_target_ = target.target; return; }
    auto completion = std::make_shared<LaunchCompletion>();
    completion->label = label;
    launch_completions_.push_back(completion);
#if LAUNCHER_VERSION_TEST_HOOKS
    const auto scenario = scenario_;
#endif
    try {
        background_.start([completion, target
#if LAUNCHER_VERSION_TEST_HOOKS
            , scenario
#endif
            ] {
            try {
#if LAUNCHER_VERSION_TEST_HOOKS
                if (scenario) {
                    launcher::PreparedLaunch captured{target, {true, 0, {}}};
                    scenario->capture_action(captured, "properties", false);
                    completion->result = {true, 0, {}};
                } else
#endif
                completion->result = launcher::show_target_properties(target);
            }
            catch (...) { completion->result = {false, ERROR_GEN_FAILURE, L"Windows could not show file properties."}; }
            completion->ready.store(true, std::memory_order_release);
        });
    } catch (...) {
        completion->result = {false, ERROR_NOT_ENOUGH_MEMORY, L"Cannot start a Properties worker."};
        completion->ready.store(true, std::memory_order_release);
        finish_launch();
    }
}

} // namespace launcher::app
