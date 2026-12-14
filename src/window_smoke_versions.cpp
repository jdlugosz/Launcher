// Launcher - src/window_smoke_versions.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "launcher/pending_overlay.hpp"
#include "launcher/png.hpp"
#include "launcher/popup_menu.hpp"

#include <algorithm>

namespace launcher::app {

bool Window::Impl::settle_version_discovery()
{
    const auto deadline = GetTickCount64() + 5000;
    for (;;) {
        finish_version_discovery();
        const bool presentation_pending = active_presentations_ != 0 || std::any_of(icons_.begin(), icons_.end(), [this](const auto& icon) {
            const auto record = item_presentations_.find({active_tab_, icon.item_index});
            return record != item_presentations_.end() && record->second.desired &&
                !record->second.desired->ready.load(std::memory_order_acquire);
        });
        if (versions_->active_count() == 0 && versions_->queued_count() == 0 && !presentation_pending) { return true; }
        const auto now = GetTickCount64();
        if (now >= deadline) { log_.write("Smoke version discovery timed out."); return false; }
        const DWORD result = WaitForSingleObject(background_.completion_event(), static_cast<DWORD>(deadline - now));
        if (result != WAIT_OBJECT_0) { log_.write("Smoke version discovery completion wait failed."); return false; }
        collect_background();
    }
}

HRESULT Window::Impl::verify_installed_versions()
{
    launcher::Item missing;
    missing.launch = launcher::LaunchAction{u8"adobeCC", u8"Adobe nonexistent fixture product"};
    if (resolved_item_action(missing)) { return E_FAIL; }
    for (const auto& icon : icons_) {
        const auto& item = configuration_.tabs[active_tab_].items.at(icon.item_index);
        if (!versioned_item(item)) { continue; }
        const auto latest = latest_item_version(item);
        const auto action = resolved_item_action(item);
        const auto expected_tip = icon.label.empty() ? L"" : icon.label + L"\n" + version_description(item);
        if (action.has_value() != latest.has_value() || icon.tooltip != expected_tip) {
            log_.write("Smoke version binding failed: item=", std::to_string(icon.item_index),
                "; action=", std::to_string(action.has_value()), "; latest=", std::to_string(latest.has_value()),
                "; tooltip matches current status=", std::to_string(icon.tooltip == expected_tip), ".");
            return E_FAIL;
        }
        if (action) {
            const auto prepared = launcher::prepare_launch_action(*action, config_directory_);
            if (action->handler != u8"shell" || !prepared.action ||
                    prepared.action->target != latest->executable.wstring()) {
                return E_FAIL;
            }
        }
        const HMENU menu = CreatePopupMenu();
        if (menu == nullptr) { return E_FAIL; }
        struct MenuCleanup final {
            HMENU value;
            ~MenuCleanup() { DestroyMenu(value); }
        } cleanup{menu};
        const auto versions = append_installed_versions(menu, item, action);
        const auto expected = item_versions(item);
        if (icon.versions.multiple() != (expected.size() > 1)) { return E_FAIL; }
        if (versions.size() != std::min(expected.size(),
                static_cast<std::size_t>(kIconShellFirst - kIconVersionFirst)) ||
                GetMenuItemCount(menu) != (versions.empty() ? 0 : static_cast<int>(versions.size()) + 3)) {
            return E_FAIL;
        }
        if (!versions.empty() &&
                (((GetMenuState(menu, 0, MF_BYPOSITION) & MF_SEPARATOR) == 0) ||
                 ((GetMenuState(menu, static_cast<UINT>(versions.size()) + 2, MF_BYPOSITION) & MF_SEPARATOR) == 0))) {
            return E_FAIL;
        }
        if (!versions.empty()) {
            MENUITEMINFOW heading{};
            heading.cbSize = sizeof(heading);
            heading.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_DATA | MIIM_SUBMENU;
            if (!GetMenuItemInfoW(menu, 1, TRUE, &heading) || heading.fType != MFT_STRING ||
                    (heading.fState & MFS_DISABLED) == 0 || (heading.fState & MFS_DEFAULT) != 0 ||
                    heading.wID != 0 || heading.hSubMenu != nullptr ||
                    heading.dwItemData != reinterpret_cast<ULONG_PTR>(kInstalledVersionsHeading) ||
                    GetMenuDefaultItem(menu, FALSE, 0) != static_cast<UINT>(-1)) { return E_FAIL; }
        }
        for (std::size_t index = 0; index < versions.size(); ++index) {
            auto configured = item;
            configured.launch->arguments = u8"\"test project with spaces\"";
            configured.launch->working_directory = u8"Tests";
            configured.launch->show = launcher::LaunchShow::minimized;
            const auto pinned = resolved_item_action(configured, &versions[index]);
            const bool selected = latest && versions[index].executable == latest->executable;
            const auto command = kIconVersionFirst + static_cast<UINT>(index);
            const auto state = GetMenuState(menu, command, MF_BYCOMMAND);
            const int label_size = GetMenuStringW(menu, command, nullptr, 0, MF_BYCOMMAND);
            std::wstring label(static_cast<std::size_t>(label_size) + 1, L'\0');
            label.resize(static_cast<std::size_t>(GetMenuStringW(menu, command, label.data(), label_size + 1, MF_BYCOMMAND)));
            for (std::size_t ampersand = 0; (ampersand = label.find(L"&&", ampersand)) != std::wstring::npos;
                    ++ampersand) {
                label.erase(ampersand, 1);
            }
            const auto expected_label = version_menu_label(versions[index], selected);
            if (!pinned || utf16(pinned->target) != versions[index].executable.wstring() ||
                    pinned->arguments != configured.launch->arguments ||
                    pinned->working_directory != configured.launch->working_directory ||
                    pinned->show != configured.launch->show ||
                    GetMenuItemID(menu, static_cast<int>(index) + 2) != command ||
                    GetSubMenu(menu, static_cast<int>(index) + 2) != nullptr || label != expected_label ||
                    ((state & MF_CHECKED) != 0) != selected) { return E_FAIL; }
            log_.write("Smoke installed versions version: product=", item.launch->target, "; version=",
                utf8(versions[index].product_version), "; beta=", (versions[index].beta ? "yes" : "no"),
                "; default=", (selected ? "yes" : "no"), "; executable=",
                utf8(versions[index].executable.wstring()), ".");
        }
        log_.write("Smoke installed versions passed: product=", item.launch->target,
            "; inline native version menu, tooltip, latest icon target and pinned launch options verified.");
    }
    return S_OK;
}

HRESULT Window::Impl::verify_version_activation()
{
    const auto saved_controller = peek_;
    const auto saved_tab = active_tab_;
    const auto attempts = [this] {
        std::map<launcher::VersionSearchKey, std::shared_ptr<const launcher::VersionDiscoveryAttempt>> result;
        for (const auto& key : version_keys_) {
            const auto state = versions_->state(key);
            if (state) { result.emplace(key, state->last_attempt); }
        }
        return result;
    };
    const auto fail = [&](const char* detail) {
        log_.write("Smoke version activation failed: ", detail, ".");
        select_tab(saved_tab);
        peek_ = saved_controller;
        apply_state(true);
        return E_FAIL;
    };
    if (!settle_version_discovery()) { return fail("initial shown searches did not settle"); }
    const auto original_attempts = attempts();
    const auto original_token = versions_->activation();
    if (!shown_version_tab_ || *shown_version_tab_ != active_tab_ || original_token == 0) {
        return fail("shown page has no activation");
    }
    for (unsigned int repeat = 0; repeat < 3; ++repeat) {
        for (const auto& item : configuration_.tabs[active_tab_].items) { request_item_versions(item); }
        sync_version_activation();
        finish_version_discovery();
    }
    if (attempts() != original_attempts || versions_->activation() != original_token ||
            versions_->active_count() != 0 || versions_->queued_count() != 0 || !select_tab(saved_tab) ||
            versions_->activation() != original_token) { return fail("attention or a no-op tab click started another attempt"); }

    peek_ = launcher::PeekController(true);
    apply_state(true);
    const auto hidden_attempts = attempts();
    const auto hidden_tab = configuration_.tabs.size() > 1 ? (saved_tab + 1) % configuration_.tabs.size() : saved_tab;
    if (shown_version_tab_ || versions_->activation() != 0 || !select_tab(hidden_tab)) {
        return fail("collapse did not deactivate the shown page");
    }
    for (const auto& item : configuration_.tabs[active_tab_].items) { request_item_versions(item); }
    for (unsigned int repeat = 0; repeat < 3; ++repeat) { sync_version_activation(); finish_version_discovery(); }
    if (attempts() != hidden_attempts || shown_version_tab_ || versions_->activation() != 0 ||
            versions_->active_count() != 0 || versions_->queued_count() != 0) {
        return fail("a hidden page or idle drain started discovery");
    }

    peek_.set_menu_open(true);
    apply_state(true);
    const auto revealed_token = versions_->activation();
    if (!shown_version_tab_ || *shown_version_tab_ != hidden_tab || revealed_token == 0 ||
            revealed_token == original_token || !settle_version_discovery()) {
        return fail("revealing the selected page did not start its visit");
    }
    const auto visible = page_version_searches();
    for (const auto& [key, prior] : hidden_attempts) {
        const auto state = versions_->state(key);
        const bool shown = std::find(visible.begin(), visible.end(), key) != visible.end();
        if (!state || (shown ? !state->checked_this_activation || !state->last_attempt || state->last_attempt == prior
                             : state->last_attempt != prior)) {
            return fail("a reveal refreshed the wrong search set");
        }
    }
    const auto revealed_attempts = attempts();
    for (const auto& item : configuration_.tabs[active_tab_].items) { request_item_versions(item); }
    if (!select_tab(active_tab_) || attempts() != revealed_attempts || versions_->activation() != revealed_token ||
            versions_->active_count() != 0 || versions_->queued_count() != 0) {
        return fail("repeated attention did not reuse the revealed visit");
    }
    if (!select_tab(saved_tab) || !settle_version_discovery()) { return fail("restoring the original shown page failed"); }
    peek_ = saved_controller;
    apply_state(true);
    log_.write("Smoke version activation passed: shown-page visits, hidden-tab selection, per-search activation checks, "
        "repeated attention/no-op clicks and idle drains verified; no periodic scan or configured target execution.");
    return S_OK;
}

HRESULT Window::Impl::verify_version_discovery()
{
    const HRESULT activation = verify_version_activation();
    if (FAILED(activation)) { return activation; }
    const auto icon = std::find_if(icons_.begin(), icons_.end(), [this](const auto& candidate) {
        const auto& item = configuration_.tabs[active_tab_].items[candidate.item_index];
        return versioned_item(item) && latest_item_version(item).has_value();
    });
    if (icon == icons_.end()) {
        log_.write("Smoke installed versions discovery service passed: activation verified; no installed target for adoption checks.");
        return S_OK;
    }
    const auto icon_index = static_cast<std::size_t>(icon - icons_.begin());
    const auto item_index = icon->item_index;
    auto clicked = configuration_.tabs[active_tab_].items[item_index];
    const auto key = *version_search(clicked);
    const auto before = versions_->state(key);
    if (!before || !before->snapshot || before->snapshot->empty() || !pending_version_launches_.empty()) { return E_FAIL; }
    const auto original = before->snapshot;
    auto old_catalog = std::make_shared<std::vector<launcher::TargetVersion>>(*original);
    for (auto& installed : *old_catalog) { installed.product_version += L" (old presentation)"; }
    version_presentations_[key].snapshot = old_catalog;
    refresh_version_icons();

    const HMENU menu = CreatePopupMenu();
    if (!menu) { return E_FAIL; }
    struct MenuCleanup final { HMENU value; ~MenuCleanup() { DestroyMenu(value); } } menu_cleanup{menu};
    const auto menu_versions = append_installed_versions(menu, clicked, resolved_item_action(clicked));
    if (menu_versions.empty()) { return E_FAIL; }
    const auto menu_text = [menu] {
        const int count = GetMenuStringW(menu, kIconVersionFirst, nullptr, 0, MF_BYCOMMAND);
        std::wstring result(static_cast<std::size_t>(count) + 1, L'\0');
        result.resize(static_cast<std::size_t>(GetMenuStringW(menu, kIconVersionFirst, result.data(), count + 1, MF_BYCOMMAND)));
        return result;
    };
    const auto frozen_menu_text = menu_text();
    clicked.launch->arguments = u8"\"queued project with spaces\"";
    clicked.launch->working_directory = u8"Queued project directory";
    clicked.launch->show = launcher::LaunchShow::minimized;
    smoke_cached_launch_.reset();
    smoke_cached_launch_label_.clear();
    const bool saved_menu_active = menu_active_;
    const auto saved_press = pressed_icon_;
    struct InteractionCleanup final {
        bool& menu;
        std::optional<std::size_t>& press;
        bool prior_menu;
        std::optional<std::size_t> prior_press;
        ~InteractionCleanup() { menu = prior_menu; press = prior_press; }
    } interaction_cleanup{menu_active_, pressed_icon_, saved_menu_active, saved_press};
    menu_active_ = true;
    const auto keys = page_version_searches();
    versions_->begin_activation(keys);
    if (!versions_->retain_pending(key)) { return E_FAIL; }
    pending_version_launches_.push_back({clicked, L"Original clicked versioned item", {}, false,
        key, before->last_attempt, {}, false, {active_tab_, item_index}});
    if (!settle_version_discovery()) { return E_FAIL; }
    const auto completed = versions_->state(key);
    if (!completed || completed->activity != launcher::VersionDiscoveryActivity::idle ||
            completed->last_attempt == before->last_attempt || completed->snapshot != original ||
            version_presentations_[key].snapshot != old_catalog || menu_text() != frozen_menu_text ||
            pending_version_launches_.size() != 1 || !pending_version_launches_.front().terminal || smoke_cached_launch_) {
        return E_FAIL;
    }
    menu_active_ = false;
    pressed_icon_ = icon_index;
    finish_version_discovery();
    if (version_presentations_[key].snapshot != old_catalog || pending_version_launches_.size() != 1 || smoke_cached_launch_) {
        return E_FAIL;
    }
    pressed_icon_.reset();
    finish_version_discovery();
    if (!settle_version_discovery()) { return E_FAIL; }
    const auto latest = latest_item_version(clicked);
    if (version_presentations_[key].snapshot != original || !pending_version_launches_.empty() || !latest ||
            !smoke_cached_launch_ || utf16(smoke_cached_launch_->target) != latest->executable.wstring() ||
            smoke_cached_launch_->arguments != clicked.launch->arguments ||
            smoke_cached_launch_->working_directory != clicked.launch->working_directory ||
            smoke_cached_launch_->show != clicked.launch->show ||
            smoke_cached_launch_label_ != L"Original clicked versioned item") { return E_FAIL; }
    HRESULT result = render();
    if (result == D2DERR_RECREATE_TARGET) { result = render(); }
    if (FAILED(result)) { return result; }
    const auto surface = drawing_target_;
    const auto bitmap = icons_.at(icon_index).bitmap;
    versions_->begin_activation(keys);
    if (!settle_version_discovery() || versions_->state(key)->snapshot != original ||
            drawing_target_.Get() != surface.Get() || icons_.at(icon_index).bitmap.Get() != bitmap.Get()) { return E_FAIL; }
    log_.write("Smoke installed versions discovery service passed: real per-search completion, frozen native menu, "
        "menu/mouse-press adoption holds, original queued item/options and unchanged drawing resources verified; no real launch.");
    return S_OK;
}

HRESULT Window::Impl::verify_item_presentations()
{
    if (!settle_version_discovery()) { return E_FAIL; }
    if (icons_.empty()) {
        log_.write("Smoke item presentation passed: empty page has no pending presentation work.");
        return S_OK;
    }
    auto& icon = icons_.front();
    const ItemBinding binding{active_tab_, icon.item_index};
    auto& record = item_presentations_.at(binding);
    if (!record.adopted || !record.adopted->result || record.running) { return E_FAIL; }
    const auto old_label = icon.label;
    const auto old_catalog = icon.catalog;
    const auto original_count = active_presentations_;
    const auto original_bytes = admitted_presentation_bytes_;
    struct Restore final {
        ItemPresentationRecord& record;
        ItemPresentationRecord saved_record;
        IconVisual& icon;
        IconVisual saved_icon;
        bool& menu;
        bool saved_menu;
        std::optional<std::size_t>& press;
        std::optional<std::size_t> saved_press;
        std::size_t& active;
        std::size_t saved_active;
        std::uint64_t& bytes;
        std::uint64_t saved_bytes;
        std::uint64_t& visit;
        std::uint64_t saved_visit;
        ~Restore() {
            record = std::move(saved_record); icon = std::move(saved_icon);
            menu = saved_menu; press = saved_press; active = saved_active; bytes = saved_bytes; visit = saved_visit;
        }
    } restore{record, record, icon, icon, menu_active_, menu_active_, pressed_icon_, pressed_icon_,
        active_presentations_, original_count, admitted_presentation_bytes_, original_bytes, presentation_visit_, presentation_visit_};
    auto late = std::make_shared<ItemPresentationJob>();
    late->generation = ++record.generation;
    late->request = record.adopted->request;
    late->catalog = old_catalog;
    late->result = *record.adopted->result;
    late->result->label = L"Late stale generation";
    late->bytes = record.adopted->bytes;
    record.running = late;
    ++active_presentations_;
    admitted_presentation_bytes_ += late->bytes;

    auto current = std::make_shared<ItemPresentationJob>();
    current->generation = ++record.generation;
    current->request = record.adopted->request;
    current->result = *record.adopted->result;
    current->result->label = L"New prepared generation";
    current->bytes = record.adopted->bytes;
    if (old_catalog) { current->catalog = std::make_shared<const std::vector<launcher::TargetVersion>>(*old_catalog); }
    const auto& current_item = configuration_.tabs[active_tab_].items.at(icon.item_index);
    if (current_item.launch) { current->versions = launcher::ItemVersionCatalog(*current_item.launch, current->catalog); }
    current->ready.store(true, std::memory_order_release);
    record.desired = current;
    menu_active_ = true;
    adopt_item_presentations();
    if (icon.label != old_label || icon.catalog != old_catalog) { return E_FAIL; }
    menu_active_ = false;
    pressed_icon_ = 0;
    adopt_item_presentations();
    if (icon.label != old_label || icon.catalog != old_catalog) { return E_FAIL; }
    pressed_icon_.reset();
    adopt_item_presentations();
    if (icon.label != current->result->label || icon.catalog != current->catalog ||
            icon.presentation_generation != current->generation) { return E_FAIL; }
    // Completion A arrives after desired generation B was already adopted.
    // Collection frees its admission, but it must not repaint B's binding.
    late->ready.store(true, std::memory_order_release);
    collect_item_presentations();
    adopt_item_presentations();
    if (record.running || icon.label != current->result->label || icon.catalog != current->catalog ||
            active_presentations_ != original_count || admitted_presentation_bytes_ != original_bytes) { return E_FAIL; }
    auto startup_failure = std::make_shared<ItemPresentationJob>();
    startup_failure->generation = ++record.generation;
    startup_failure->request = restore.saved_record.adopted->request;
    startup_failure->catalog = restore.saved_record.adopted->catalog;
    startup_failure->error = "Injected completed startup preparation failure.";
    startup_failure->ready.store(true, std::memory_order_release);
    record.desired = startup_failure;
    presentation_visit_ = 0;
    queue_item_presentation(icon, startup_failure->request.pixel_size);
    if (record.desired != startup_failure) { return E_FAIL; }
    presentation_visit_ = restore.saved_visit != 0 ? restore.saved_visit : 1;
    queue_item_presentation(icon, startup_failure->request.pixel_size);
    const auto retried = record.desired;
    if (retried == startup_failure || retried->visit == 0 || retried->generation <= startup_failure->generation) { return E_FAIL; }
    queue_item_presentation(icon, startup_failure->request.pixel_size);
    if (record.desired != retried) { return E_FAIL; }
    log_.write("Smoke item presentation passed: owned per-item result, coherent catalog/action adoption, menu/press holds, "
        "late stale generation rejection, released admission and startup-failure retry once per shown visit verified; no filesystem work or target execution.");
    return S_OK;
}

HRESULT Window::Impl::verify_pending_overlay()
{
    const auto found = std::find_if(icons_.begin(), icons_.end(), [this](const auto& icon) {
        return versioned_item(configuration_.tabs[active_tab_].items.at(icon.item_index));
    });
    if (found == icons_.end()) {
        log_.write("Smoke pending overlay passed: no versioned binding on this page.");
        return S_OK;
    }
    const auto index = static_cast<std::size_t>(found - icons_.begin());
    const auto key = *version_search(configuration_.tabs[active_tab_].items.at(found->item_index));
    auto& state = version_presentations_[key];
    struct Restore final {
        launcher::VersionDiscoveryState& state;
        launcher::VersionDiscoveryActivity activity;
        std::optional<std::size_t>& icon;
        std::optional<std::size_t> prior_icon;
        std::optional<std::size_t>& tab;
        std::optional<std::size_t> prior_tab;
        ~Restore() { state.activity = activity; icon = prior_icon; tab = prior_tab; }
    } restore{state, state.activity, hovered_icon_, hovered_icon_, hovered_tab_, hovered_tab_};
    hovered_icon_ = index;
    hovered_tab_.reset();
    state.activity = launcher::VersionDiscoveryActivity::idle;
    if (pending_overlay_visible(index) || FAILED(render()) || !pending_overlay_bitmap_) { return E_FAIL; }
    ComPtr<IWICBitmap> normal;
    if (FAILED(copy_window_image(normal))) { return E_FAIL; }
    const auto overlay = pending_overlay_bitmap_;
    const auto icon_bitmap = found->bitmap;
    state.activity = launcher::VersionDiscoveryActivity::queued;
    // A catalog refresh for another item can reuse this bitmap. The
    // registered tooltip still has to follow this item's activity.
    refresh_version_icons();
    if (!found->label.empty() && !found->tooltip.ends_with(L"Checking installed versions..."))  return E_FAIL;
    if (!pending_overlay_visible(index) || FAILED(render())) { return E_FAIL; }
    ComPtr<IWICBitmap> pending;
    if (FAILED(copy_window_image(pending))) { return E_FAIL; }
    UINT width = 0;
    UINT height = 0;
    if (FAILED(normal->GetSize(&width, &height))) { return E_FAIL; }
    const UINT stride = width * 4;
    std::vector<BYTE> before(static_cast<std::size_t>(stride) * height);
    std::vector<BYTE> after(before.size());
    if (FAILED(normal->CopyPixels(nullptr, stride, static_cast<UINT>(before.size()), before.data())) ||
            FAILED(pending->CopyPixels(nullptr, stride, static_cast<UINT>(after.size()), after.data()))) { return E_FAIL; }
    bool changed = false;
    const auto bounds = icon_client_px_rect(*found);
    for (UINT row = 0; row < height; ++row) {
        for (UINT column = 0; column < width; ++column) {
            const auto offset = static_cast<std::size_t>(row) * stride + column * 4;
            const bool different = !std::equal(before.begin() + offset, before.begin() + offset + 4, after.begin() + offset);
            if (different && !PtInRect(&bounds, POINT{static_cast<LONG>(column), static_cast<LONG>(row)})) { return E_FAIL; }
            changed = changed || different;
        }
    }
    if (!changed || pending_overlay_bitmap_.Get() != overlay.Get() || found->bitmap.Get() != icon_bitmap.Get()) { return E_FAIL; }
    state.activity = launcher::VersionDiscoveryActivity::running;
    if (!pending_overlay_visible(index)) { return E_FAIL; }
    hovered_icon_.reset();
    if (pending_overlay_visible(index)) { return E_FAIL; }
    hovered_icon_ = index;
    state.activity = launcher::VersionDiscoveryActivity::idle;
    refresh_version_icons();
    if (found->tooltip.ends_with(L"Checking installed versions...") || found->bitmap.Get() != icon_bitmap.Get())  return E_FAIL;
    if (pending_overlay_visible(index)) { return E_FAIL; }
    if (FAILED(render()) || FAILED(window_bitmap_->CopyPixels(nullptr, stride, static_cast<UINT>(after.size()), after.data())) ||
            before != after) { return E_FAIL; }
    std::wstring directory(32768, L'\0');
    const auto count = GetEnvironmentVariableW(L"LAUNCHER_HOVER_SMOKE_DIR", directory.data(), static_cast<DWORD>(directory.size()));
    if (count != 0 && count < directory.size()) {
        directory.resize(count);
        if (FAILED(launcher::write_png(wic_factory_.Get(), normal.Get(), std::filesystem::path(directory) / L"version-normal.png", dpi_, files_)) ||
                FAILED(launcher::write_png(wic_factory_.Get(), pending.Get(), std::filesystem::path(directory) / L"version-pending.png", dpi_, files_))) { return E_FAIL; }
    }
    log_.write("Smoke pending overlay passed: queued/running binding only, attention-only visibility, icon clipping, "
        "completion removal and unchanged cached icon/overlay bitmaps; no animation timer.");
    return S_OK;
}

HRESULT Window::Impl::verify_version_menu_pagination()
{
    const auto fail = [this](const char* detail) { log_.write("Smoke version menu pagination failed: ", detail, "."); return E_FAIL; };
    const auto found = std::find_if(icons_.begin(), icons_.end(), [this](const auto& icon) {
        return icon.catalog && !icon.catalog->empty() &&
            latest_item_version(configuration_.tabs[active_tab_].items.at(icon.item_index)).has_value();
    });
    if (found == icons_.end()) {
        log_.write("Smoke version menu pagination passed: no installed version binding for catalog fixture.");
        return S_OK;
    }
    auto catalog = std::make_shared<std::vector<launcher::TargetVersion>>();
    catalog->reserve(4096);
    const auto prototype = *latest_item_version(configuration_.tabs[active_tab_].items.at(found->item_index));
    for (unsigned index = 0; index < 4096; ++index) {
        auto version = prototype;
        version.product_version = std::to_wstring(index) + L".0 资料 & edition";
        version.executable = prototype.executable.parent_path() / (L"Fixture " + std::to_wstring(index) + L".exe");
        catalog->push_back(std::move(version));
    }
    const auto root = std::make_shared<OwnedPopupMenu>();
    if (!root->menu) { return fail("cannot allocate the root menu"); }
    VersionMenuSession session;
    struct Restore final {
        std::shared_ptr<const std::vector<launcher::TargetVersion>>& catalog;
        std::shared_ptr<const std::vector<launcher::TargetVersion>> previous;
        VersionMenuSession*& active;
        VersionMenuSession* prior_active;
        ~Restore() { catalog = std::move(previous); active = prior_active; }
    } restore{found->catalog, found->catalog, active_version_menu_, active_version_menu_};
    found->catalog = catalog;
    const auto& item = configuration_.tabs[active_tab_].items.at(found->item_index);
    session.item = item;
    const auto action = resolved_item_action(item);
    const auto rows = append_installed_versions(root->menu, item, action, &session);
    active_version_menu_ = &session;
    if (rows.size() != 4096 || session.limited || session.pages.size() != 81 || GetMenuItemCount(root->menu) > 56) {
        return fail("catalog count, page count, inline limit or native allocation mismatch");
    }
    std::vector<bool> reached(4096);
    for (int position = 0; position < GetMenuItemCount(root->menu); ++position) {
        if (const auto index = version_menu_row(root->menu, position)) { reached.at(*index) = true; }
    }
    for (const auto& page : session.pages) {
        if (page.count > 50 || page.initialized || GetMenuItemCount(page.menu) != 1) { return fail("a lazy page was already populated or exceeded 50 rows"); }
        initialize_version_page(page.menu);
        if (GetMenuItemCount(page.menu) != static_cast<int>(page.count)) { return fail("a native page did not populate all expected rows"); }
        for (UINT position = 0; position < page.count; ++position) {
            const auto index = version_menu_row(page.menu, position);
            if (!index || *index != page.first + position || reached.at(*index)) { return fail("row identity was missing, duplicated or attached to another page"); }
            reached[*index] = true;
        }
    }
    const auto depth = [](auto&& self, HMENU menu) -> unsigned {
        unsigned result = 0;
        for (int position = 0; position < GetMenuItemCount(menu); ++position) {
            if (const auto child = GetSubMenu(menu, position)) { result = std::max(result, 1 + self(self, child)); }
        }
        return result;
    };
    if (!std::all_of(reached.begin(), reached.end(), [](bool value) { return value; }) || depth(depth, root->menu) > 3) { return fail("some accepted rows were unreachable or grouping depth exceeded three"); }
    log_.write("Smoke version menu pagination passed: all 4096 entries reachable, 50 rows per page, bounded grouping depth, "
        "lazy page construction, Unicode/ampersand labels and checked row identities; no filesystem work or target execution.");
    return S_OK;
}

} // namespace launcher::app
