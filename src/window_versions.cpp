// Launcher - src/window_versions.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <exception>
#endif

#include "window_impl.hpp"
#include "application_reports.hpp"
#include "application_text.hpp"
#include "launcher/adobe_cc.hpp"
#include "launcher/jmd_files.hpp"

namespace launcher::app {

bool Window::Impl::versioned_item(const launcher::Item& item) const
{
    return version_search(item).has_value();
}

std::optional<launcher::VersionSearchKey> Window::Impl::version_search(const launcher::Item& item) const
{
    if (!item.launch) { return std::nullopt; }
    if (item.launch->handler == u8"adobeCC") { return launcher::adobe_cc_search_key(*item.launch, config_directory_); }
    if (const auto pattern = launcher::version_target_pattern(*item.launch, config_directory_)) {
        auto identity = launcher::normalize_target_version_pattern(*pattern).native();
        CharLowerBuffW(identity.data(), static_cast<DWORD>(identity.size()));
        return launcher::VersionSearchKey{launcher::VersionSearchKind::target_pattern, {std::move(identity)}, 1};
    }
    return std::nullopt;
}

std::vector<launcher::VersionSearchKey> Window::Impl::page_version_searches() const
{
    std::vector<launcher::VersionSearchKey> keys;
    for (const auto& item : configuration_.tabs[active_tab_].items) {
        if (const auto key = version_search(item); key && std::find(keys.begin(), keys.end(), *key) == keys.end()) { keys.push_back(*key); }
        if (item.shift_launch && item.shift_launch->handler == u8"adobeCC") {
            const auto adobe = launcher::adobe_cc_search_key(*item.shift_launch, config_directory_);
            if (std::find(keys.begin(), keys.end(), adobe) == keys.end()) { keys.push_back(adobe); }
        }
    }
    return keys;
}

std::shared_ptr<const std::vector<launcher::TargetVersion>> Window::Impl::item_catalog(const launcher::Item& item) const
{
    const auto key = version_search(item);
    if (!key) { return {}; }
    // A discovery result can be newer than this binding's prepared image
    // and action. Menus/default selection use this icon's coherent revision.
    const auto& items = configuration_.tabs[active_tab_].items;
    for (const auto& icon : icons_) {
        if (&items.at(icon.item_index) == &item) { return icon.catalog; }
    }
    const auto same_binding = [&](const launcher::Item& configured) {
        if (!configured.launch || !item.launch) { return false; }
        const auto& left = *configured.launch;
        const auto& right = *item.launch;
        return left.handler == right.handler && left.target == right.target && left.arguments == right.arguments &&
            left.working_directory == right.working_directory && left.show == right.show && left.include_beta == right.include_beta && left.root_paths == right.root_paths &&
            configured.icon_source == item.icon_source && configured.label == item.label &&
            configured.icon_explicit == item.icon_explicit && configured.label_explicit == item.label_explicit;
    };
    for (const auto& icon : icons_) {
        if (same_binding(items.at(icon.item_index))) { return icon.catalog; }
    }
    const auto found = version_presentations_.find(*key);
    return found == version_presentations_.end() ? nullptr : found->second.snapshot;
}

launcher::ItemVersionCatalog Window::Impl::item_version_catalog(const launcher::Item& item) const
{
    const auto catalog = item_catalog(item);
    if (!item.launch || !catalog) { return {}; }
    for (const auto& icon : icons_) {
        const auto& configured = configuration_.tabs[active_tab_].items.at(icon.item_index);
        if (icon.versions.snapshot() == catalog && configured.launch &&
                configured.launch->handler == item.launch->handler && configured.launch->target == item.launch->target &&
                configured.launch->include_beta == item.launch->include_beta && configured.launch->root_paths == item.launch->root_paths) { return icon.versions; }
    }
    return launcher::ItemVersionCatalog(*item.launch, catalog);
}

std::vector<launcher::TargetVersion> Window::Impl::item_versions(const launcher::Item& item) const
{
    const auto catalog = item_version_catalog(item);
    const auto versions = catalog.versions();
    return {versions.begin(), versions.end()};
}

std::optional<launcher::TargetVersion> Window::Impl::latest_item_version(const launcher::Item& item) const
{
    const auto catalog = item_version_catalog(item);
    const auto latest = catalog.latest();
    return latest ? std::optional(*latest) : std::nullopt;
}

std::optional<std::filesystem::path> Window::Impl::default_item_version(const launcher::Item& item) const
{
    if (!item.launch || active_versions_.empty()) { return std::nullopt; }
    // Presentation, tooltip and ordinary-click callers use the configured
    // item itself. Menus and pending intents carry their source explicitly.
    for (std::size_t tab = 0; tab < configuration_.tabs.size(); ++tab) {
        const auto& items = configuration_.tabs[tab].items;
        for (std::size_t index = 0; index < items.size(); ++index) {
            if (&items[index] == &item) {
                return launcher::active_version(active_versions_, launcher::version_item_identity(configuration_, tab, index));
            }
        }
    }
    return std::nullopt;
}

std::optional<launcher::TargetVersion> Window::Impl::selected_item_version(const launcher::Item& item) const
{
    const auto catalog = item_version_catalog(item);
    const auto selected = catalog.select(default_item_version(item));
    return selected.version ? std::optional(*selected.version) : std::nullopt;
}

launcher::PreparedLaunch Window::Impl::prepared_icon_launch(std::size_t index) const
{
    const auto& icon = icons_.at(index);
    const auto& item = configuration_.tabs[active_tab_].items.at(icon.item_index);
    // A saved choice can change before its replacement image is ready.
    // Never dispatch a cached action prepared for the previous choice.
    return icon.pinned_version == default_item_version(item) ? icon.launch : launcher::PreparedLaunch{};
}

bool Window::Impl::change_default_version(ItemBinding source, const std::optional<std::filesystem::path>& executable)
{
    try {
        const auto identity = launcher::version_item_identity(configuration_, source.first, source.second);
        if (executable) { launcher::set_active_version(runtime_path_, identity, *executable, files_); }
        else { launcher::reset_active_version(runtime_path_, identity, files_); }
        active_versions_ = launcher::load_active_versions(runtime_path_, files_);
        load_icons();
        const auto& item = configuration_.tabs[source.first].items[source.second];
        log_.write((executable ? "Default version saved: " : "Automatic latest version restored: "),
            "tab=", configuration_.tabs[source.first].name, "; item=", item.label,
            "; target=", item.launch->target, ".");
        scenario_checkpoint("default-version-changed");
        return true;
    } catch (const std::exception& error) {
        log_.write("Could not save default version: ", error.what());
        jmd::try_diagnostic([&] {
            MessageBoxW(window_, (L"Could not save the default version.\n\n" + diagnostic_text(error.what())).c_str(), L"Launcher", MB_OK | MB_ICONERROR);
        });
        return false;
    }
}

std::wstring Window::Impl::version_description(const launcher::Item& item) const
{
    const auto pinned = default_item_version(item);
    const auto selected = selected_item_version(item);
    auto version = selected ? (pinned ? L"Active version " : L"Version ") + selected->product_version +
        (selected->beta ? L" (Beta)" : L"") : pinned && item_catalog(item) ? L"Active version unavailable" : std::wstring{};
    const auto key = version_search(item);
    if (!key) { return {}; }
    const auto found = version_presentations_.find(*key);
    if (found == version_presentations_.end()) { return L"Not checked yet"; }
    const auto& state = found->second;
    if (!selected && state.snapshot && item_catalog(item) != state.snapshot &&
            launcher::ItemVersionCatalog(*item.launch, state.snapshot).select(pinned).version) {
        version = L"Preparing active version...";
    }
    if (state.activity != launcher::VersionDiscoveryActivity::idle) {
        return version.empty() ? L"Checking installed versions..." : version + L"\nChecking installed versions...";
    }
    if (state.last_attempt && (state.last_attempt->failure != launcher::VersionDiscoveryFailure::none ||
            state.last_attempt->observation.status != launcher::TargetScanStatus::complete)) {
        return version.empty() ? L"Could not check installed versions" : version + L"\nCould not refresh; using previous results";
    }
    if (!version.empty()) { return version; }
    if (state.snapshot && item_catalog(item) != state.snapshot) {
        if (launcher::ItemVersionCatalog(*item.launch, state.snapshot).select(pinned).version) { return L"Preparing installed version..."; }
    }
    return state.snapshot ? L"Not installed" : L"Not checked yet";
}

std::optional<launcher::LaunchAction> Window::Impl::resolved_item_action(const launcher::Item& item,
    const launcher::TargetVersion* installation) const
{
    if (!item.launch) { return std::nullopt; }
    auto action = *item.launch;
    if (versioned_item(item)) {
        const auto latest = installation ? std::optional<launcher::TargetVersion>(*installation)
            : selected_item_version(item);
        if (!latest) { return std::nullopt; }
        action.handler = u8"shell";
        action.target = latest->executable.u8string();
        action.include_beta = false;
        action.root_paths.clear();
    }
    return action;
}

std::wstring Window::Impl::resolved_item_label(const launcher::Item& item,
    const launcher::PreparedLaunch* prepared) const
{
    // Smoke-only independent expectations. Production presentation uses
    // prepare_item_presentation on a worker and never calls this helper.
    if (item.label_explicit || !item.label.empty() || !item.launch) { return utf16(item.label); }
    if (prepared == nullptr) {
        const auto action = resolved_item_action(item);
        const auto resolved = action ? launcher::prepare_launch_action(*action, config_directory_)
            : launcher::PreparedLaunch{};
        return resolved_item_label(item, &resolved);
    }
    if (prepared->action) { return launcher::launch_display_label(*prepared->action); }
    launcher::NativeLaunchAction fallback;
    fallback.target = utf16(item.launch->target);
    return launcher::launch_display_label(fallback);
}

void Window::Impl::refresh_version_icons()
{
    clear_icon_tooltips(false);
    load_icons();
    sync_icon_tooltips();
    InvalidateRect(window_, nullptr, FALSE);
}

bool Window::Impl::active_page_has_versions() const
{
    const auto& items = configuration_.tabs[active_tab_].items;
    return std::any_of(items.begin(), items.end(), [this](const auto& item) {
        return versioned_item(item);
    });
}

bool Window::Impl::version_adoption_held() const noexcept
{
    return window_ == nullptr || menu_active_ || interaction_hold_ || drag_ || pressed_icon_ ||
        version_gesture_dispatch_ || version_adopting_ || version_view_rebuilding_ || arranging_ || taskbar_transition_;
}

void Window::Impl::cancel_version_intents() noexcept
{
    for (const auto& intent : pending_version_launches_) {
        if (!intent.terminal) { versions_->release_pending(intent.search); }
    }
    pending_version_launches_.clear();
}

std::optional<launcher::LaunchResult> Window::Impl::version_check_failure(const std::optional<launcher::VersionDiscoveryState>& state) const
{
    if (state && state->last_attempt && state->last_attempt->failure == launcher::VersionDiscoveryFailure::none &&
            state->last_attempt->observation.status == launcher::TargetScanStatus::complete) { return std::nullopt; }
    std::uint32_t error = ERROR_GEN_FAILURE;
    if (state && state->last_attempt && !state->last_attempt->observation.diagnostics.empty()) {
        error = static_cast<std::uint32_t>(state->last_attempt->observation.diagnostics.front().error.value());
    }
    return launcher::LaunchResult{false, error,
        L"Installed versions could not be checked. Hide and reveal this page to try again."};
}

std::optional<launcher::LaunchResult> Window::Impl::version_selection_failure(const std::optional<launcher::VersionDiscoveryState>& state,
    const std::optional<std::filesystem::path>& pinned) const
{
    if (const auto failure = version_check_failure(state)) { return failure; }
    if (pinned) {
        return launcher::LaunchResult{false, ERROR_FILE_NOT_FOUND, L"Active version unavailable:\n" + pinned->wstring() +
            L"\n\nChoose another installed version or select Always use latest."};
    }
    return std::nullopt;
}

void Window::Impl::capture_version_results(bool admit_queued)
{
    versions_->collect_ready(admit_queued);
    if (filesystem_diagnostics_->write_failed.exchange(false, std::memory_order_relaxed)) {
        log_.write("Filesystem error log could not be written: ", filesystem_diagnostics_->journal.path().native(), ".");
    }
    std::vector<launcher::PerSearchNoticeState*> notices;
    for (const auto& key : version_keys_) {
        const auto state = versions_->state(key);
        if (!state || !state->last_attempt || logged_version_attempts_[key] == state->last_attempt) { continue; }
        logged_version_attempts_[key] = state->last_attempt;
        const auto& attempt = *state->last_attempt;
        if (filesystem_notification_) {
            auto& notice = filesystem_notice_states_[key];
            if (notice.observe(attempt.observation)) { notices.push_back(&notice); }
        }
        const auto status = attempt.observation.status;
        const char* outcome = status == launcher::TargetScanStatus::complete ? "complete" :
            status == launcher::TargetScanStatus::incomplete ? "incomplete" : "failed";
        log_.write("Version discovery attempt: id=", attempt.id, "; search=",
            (key.kind == launcher::VersionSearchKind::adobe_catalog ? L"<Adobe catalog>" : std::wstring_view(key.locations.front())),
            "; status=", outcome, "; retained=",
            (state->snapshot && status != launcher::TargetScanStatus::complete ? "yes" : "no"),
            "; observed=", attempt.observation.versions.size(), "; error=",
            attempt.observation.diagnostics.empty() ? 0 : attempt.observation.diagnostics.front().error.value(), ".");
        if (attempt.observation.omitted_diagnostics != 0) {
            log_.write("Version discovery diagnostics omitted: id=", attempt.id,
                "; count=", attempt.observation.omitted_diagnostics, ".");
        }
        if (attempt.failure != launcher::VersionDiscoveryFailure::none) {
            log_.write("Version discovery failure: id=", attempt.id, "; stage=",
                (attempt.failure == launcher::VersionDiscoveryFailure::start ? "start" : "scanner"), "; reason=", attempt.error, ".");
        }
    }
    if (!notices.empty()) {
        const auto result = filesystem_notification_->show(filesystem_diagnostics_->journal.path());
        if (SUCCEEDED(result)) {
            for (const auto notice : notices) { notice->mark_shown(); }
            log_.write("Filesystem notification requested; details=", filesystem_diagnostics_->journal.path().native(), ".");
            scenario_checkpoint("filesystem-notification-requested");
        } else { log_.result("Windows filesystem notification could not be requested", result); }
    }
    for (auto& intent : pending_version_launches_) {
        if (intent.terminal) { continue; }
        const auto state = versions_->state(intent.search);
        if (state && state->activity != launcher::VersionDiscoveryActivity::idle) { continue; }
        // A terminal attempt is consumed now, even if a menu/press defers
        // its action. A later visit can never revive this original intent.
        if (state && state->last_attempt && state->last_attempt != intent.previous_attempt && state->snapshot &&
            state->last_attempt->failure == launcher::VersionDiscoveryFailure::none &&
            state->last_attempt->observation.status == launcher::TargetScanStatus::complete) {
            const launcher::ItemVersionCatalog catalog(*intent.item.launch, state->snapshot);
            if (const auto selected = catalog.select(intent.pinned_version).version) { intent.resolved = resolved_item_action(intent.item, selected); }
        }
        if (!intent.resolved) { intent.failure = version_selection_failure(state, intent.pinned_version); }
        intent.terminal = true;
        versions_->release_pending(intent.search);
    }
}

void Window::Impl::report_unmatched_adobe_targets(const launcher::VersionSearchKey& key, const launcher::VersionDiscoveryState& state)
{
    if (smoke_mode_ || test_ui_mode_ || !state.snapshot || version_check_failure(state)) { return; }
#if LAUNCHER_VERSION_TEST_HOOKS
    if (scenario_) { return; }
#endif
    std::vector<std::wstring> unmatched;
    for (const auto& tab : configuration_.tabs) {
        for (const auto& item : tab.items) {
            for (const auto* action : {&item.launch, &item.shift_launch}) {
                if (!*action || (*action)->handler != u8"adobeCC") { continue; }
                if (launcher::adobe_cc_search_key(**action, config_directory_) != key) { continue; }
                const auto target = utf16((*action)->target);
                if (std::find(reported_adobe_targets_.begin(), reported_adobe_targets_.end(), std::pair{key, target}) == reported_adobe_targets_.end() &&
                        std::find(unmatched.begin(), unmatched.end(), target) == unmatched.end() &&
                        launcher::adobe_cc_versions(*state.snapshot, target).empty()) { unmatched.push_back(target); }
            }
        }
    }
    if (unmatched.empty()) { return; }
    const auto report = launcher::adobe_cc_tab_report(*state.snapshot, unmatched, key.locations);
    auto completion = std::make_shared<LaunchCompletion>();
    completion->label = L"Available AdobeCC applications";
    launch_completions_.push_back(completion);
    try {
        background_.start([completion, report, editor = configuration_.configuration_editor, directory = config_directory_] {
            try {
                const auto path = write_adobe_cc_report(report);
                completion->result = launcher::open_in_editor(editor, directory, path);
            } catch (const std::exception& error) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                assign_diagnostic(completion->result.message, error);
            } catch (...) {
                completion->result.error_code = ERROR_GEN_FAILURE;
                jmd::diagnostic_failure();
            }
            completion->ready.store(true, std::memory_order_release);
        });
        for (const auto& target : unmatched) { reported_adobe_targets_.emplace_back(key, target); }
        log_.write("Unmatched AdobeCC targets; opening the complete installed-applications tab in the editor.");
    } catch (...) {
        completion->result.error_code = ERROR_NOT_ENOUGH_MEMORY;
        jmd::try_diagnostic([&] { completion->result.message = L"Cannot start the AdobeCC report worker."; });
        completion->ready.store(true, std::memory_order_release);
    }
}

void Window::Impl::adopt_version_results()
{
    if (version_adoption_held()) { return; }
    struct AdoptionHold final { bool& value; ~AdoptionHold() { value = false; } } hold{version_adopting_};
    version_adopting_ = true;
    bool catalog_changed = false;
    bool presentation_changed = false;
    const auto visible = page_version_searches();
    for (const auto& key : version_keys_) {
        const auto state = versions_->state(key);
        if (!state) { continue; }
        const auto existing = version_presentations_.find(key);
        if (existing != version_presentations_.end()) {
            const auto& shown = existing->second;
            if (shown.activity == state->activity && shown.snapshot == state->snapshot &&
                    shown.last_attempt == state->last_attempt && shown.catalog_revision == state->catalog_revision &&
                    shown.checked_this_activation == state->checked_this_activation) { continue; }
        }
        if (key.kind == launcher::VersionSearchKind::adobe_catalog) { report_unmatched_adobe_targets(key, *state); }
        presentation_changed = true;
        const auto prior_snapshot = existing == version_presentations_.end() ? nullptr : existing->second.snapshot;
        if (prior_snapshot != state->snapshot && std::find(visible.begin(), visible.end(), key) != visible.end()) { catalog_changed = true; }
        version_presentations_[key] = *state;
    }
    if (catalog_changed && !hidden_to_taskbar_ && !display_layout_failed_) {
        refresh_version_icons();
    } else if (presentation_changed) {
        // Freshness/error text can change without invalidating the icon or
        // its drawing resources, including an unchanged successful scan.
        clear_icon_tooltips(false);
        for (auto& icon : icons_) {
            const auto& item = configuration_.tabs[active_tab_].items[icon.item_index];
            if (!versioned_item(item)) { continue; }
            icon.tooltip = icon.label.empty() ? L"" : icon.label + L"\n" + version_description(item);
        }
        sync_icon_tooltips();
        // Pending artwork must disappear on an unchanged or failed scan,
        // even if no image completion or pointer movement follows it.
        if (hovered_icon_) { InvalidateRect(window_, nullptr, FALSE); }
    }
    while (window_ != nullptr) {
        const auto intent = std::find_if(pending_version_launches_.begin(), pending_version_launches_.end(),
            [](const auto& candidate) { return candidate.terminal; });
        if (intent == pending_version_launches_.end()) { break; }
        auto ready = std::move(*intent);
        pending_version_launches_.erase(intent);
        start_item_launch(ready.item, ready.label, ready.verb, ready.reveal, nullptr, nullptr,
            ready.resolved ? &*ready.resolved : nullptr, true, ready.failure ? &*ready.failure : nullptr);
    }
}

void Window::Impl::finish_version_discovery()
{
    capture_version_results();
    adopt_version_results();
    collect_item_presentations();
    adopt_item_presentations();
}

void Window::Impl::sync_version_activation()
{
    if (!versions_ || window_ == nullptr || version_view_rebuilding_) { return; }
    const bool shown = peek_.state() == launcher::DockState::expanded && !hidden_to_taskbar_ &&
        !taskbar_transition_ && !restart_pending_ && !display_layout_failed_;
    if (shown && shown_version_tab_ == active_tab_) { return; }
    if (!shown && !shown_version_tab_) { return; }
    // Freeze old terminal intents before a new visit can replace their
    // attempt. Do not admit the tab's now-obsolete queued searches here.
    capture_version_results(false);
    if (shown) {
        shown_version_tab_ = active_tab_;
        const auto keys = page_version_searches();
        // Leave a result published since the pre-transition drain attached
        // to its running job. This visit joins it before the next capture,
        // so an original cold intent cannot follow a replacement attempt.
        const auto token = versions_->begin_activation(keys, false);
        presentation_visit_ = token;
        load_icons(); // One preparation check per shown-page visit, never per hover or repaint.
        log_.write("Version tab activation: token=", token, "; tab=", active_tab_,
            "; searches=", keys.size(), ".");
    } else {
        shown_version_tab_.reset();
        versions_->deactivate();
    }
    finish_version_discovery();
}

void Window::Impl::request_item_versions(const launcher::Item& item)
{
    const auto key = version_search(item);
    if (!key || !shown_version_tab_ || *shown_version_tab_ != active_tab_) { return; }
    capture_version_results(false);
    versions_->ensure_checked(*key, versions_->activation(), launcher::VersionRequestReason::attention);
    finish_version_discovery();
}

} // namespace launcher::app
