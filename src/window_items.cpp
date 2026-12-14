// Launcher - src/window_items.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "window_impl.hpp"
#include "application_text.hpp"
#include "window_geometry.hpp"
#include "launcher/pending_overlay.hpp"
#include "launcher/jmd_files.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <type_traits>
#include <variant>

namespace launcher::app {

namespace {

std::string icon_description(const launcher::IconSource& source)
{
    if (const auto* stock = std::get_if<launcher::StockIcon>(&source)) {
        return "stock '" + std::string(launcher::stock_icon_names.at(static_cast<std::size_t>(*stock))) + "'";
    }
    return std::visit([](const auto& value) -> std::string {
        using Icon = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Icon, launcher::StockIcon>) { return {}; }
        else {
            std::string description;
            if constexpr (std::is_same_v<Icon, launcher::TargetResourceIcon>) {
                description = "resolved target's Shell icon source";
            } else { description = std::format("file '{}'", jmd::operator+(utf8(value.path.wstring()))); }
            if constexpr (std::is_same_v<Icon, launcher::IconGroup>) {
                if (const auto* index = std::get_if<launcher::IconIndex>(&value.selector)) {
                    description += " index=" + std::to_string(index->value);
                } else { description += " id=" + std::to_string(std::get<launcher::IconResourceId>(value.selector).value); }
            } else if constexpr (std::is_same_v<Icon, launcher::PeResourceIcon> ||
                    std::is_same_v<Icon, launcher::TargetResourceIcon>) {
                const auto identifier = [](const launcher::ResourceIdentifier& key) {
                    if (const auto* id = std::get_if<std::uint16_t>(&key)) { return std::to_string(*id); }
                    return std::format("'{}'", jmd::operator+(std::get<std::u8string>(key)));
                };
                description += " type=" + identifier(value.type) + " name/id=" + identifier(value.name);
                if (value.language) { description += " language=" + std::to_string(*value.language); }
            }
            return description;
        }
    }, source);
}

} // namespace

void Window::Impl::load_icons()
{
    // Bound one page's decoded data as well as admitted workers. Extremely
    // large grids use a smaller raster, scaled by Direct2D at display time.
    const auto per_icon = (64ULL * 1024 * 1024) / std::max<std::size_t>(1, icons_.size());
    const int maximum = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(per_icon / 4))), 1, 4096);
    const UINT size = static_cast<UINT>(std::clamp(pixels(drawn_icon_size_dip_ * fit_scale_, dpi_), 1, maximum));
    prepare_pending_overlay(size);
    for (auto& icon : icons_) {
        const auto& item = configuration_.tabs[active_tab_].items.at(icon.item_index);
        auto& record = item_presentations_[{active_tab_, icon.item_index}];
        if (record.adopted && icon.presentation_generation != record.adopted->generation) {
            bind_item_presentation(icon, *record.adopted);
        }
        if (!icon.image) {
            icon.label = cold_item_label(item);
            icon.image = fallback_item_image(size);
        }
        // A batch can contain a new catalog for one item and a failed
        // check for another. The latter keeps its image but needs new text.
        icon.tooltip = icon.label.empty() ? L"" : icon.label + (versioned_item(item) ? L"\n" + version_description(item) : L"");
        queue_item_presentation(icon, size);
    }
    trim_item_presentations();
    admit_item_presentations();
}

std::wstring Window::Impl::cold_item_label(const launcher::Item& item) const
{
    if (item.label_explicit || !item.label.empty() || !item.launch) { return utf16(item.label); }
    auto target = utf16(item.launch->target);
    // This path is deliberately lexical; no version resource or Shell
    // provider is consulted while the initial presentation is unavailable.
    if (item.launch->handler == u8"shell" && target.find(L':') == 1) {
        return std::filesystem::path(target).filename().wstring();
    }
    if (item.launch->handler == u8"shell" && target.find(L':') == std::wstring::npos) {
        const auto filename = std::filesystem::path(target).filename().wstring();
        if (!filename.empty()) { return filename; }
    }
    return target;
}

ComPtr<IWICBitmapSource> Window::Impl::fallback_item_image(UINT size)
{
    // Embedded, device-independent artwork: no filesystem or Shell access.
    if (fallback_item_size_ != size || !fallback_item_image_) {
        static constexpr std::string_view artwork =
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 32 32'>"
            "<rect x='3' y='4' width='26' height='24' rx='3' fill='#c5ccd4'/>"
            "<path d='M3 8V7a3 3 0 013-3h20a3 3 0 013 3v1z' fill='#667687'/>"
            "<path d='M8 13h16v10H8z' fill='#edf0f4'/></svg>";
        ComPtr<IWICBitmapSource> image;
        const HRESULT result = launcher::icons::render_svg_data(wic_factory_.Get(), artwork, size, image);
        if (SUCCEEDED(result)) { fallback_item_image_ = std::move(image); fallback_item_size_ = size; }
        else { log_.result("Embedded pending icon failed", result); }
    }
    return fallback_item_image_;
}

void Window::Impl::prepare_pending_overlay(UINT size)
{
    const float extent = drawn_icon_size_dip_ * fit_scale_;
    const auto slats = launcher::pending_overlay_slats(extent);
    if (pending_overlay_size_ == size && pending_overlay_slats_ == slats) { return; }
    pending_overlay_size_ = size;
    pending_overlay_slats_ = slats;
    pending_overlay_image_.Reset();
    pending_overlay_bitmap_.Reset();
    const HRESULT result = launcher::render_pending_overlay(wic_factory_.Get(), extent, size, pending_overlay_image_);
    if (FAILED(result)) { log_.result("Pending version overlay unavailable", result); }
    if (drawing_target_ && pending_overlay_image_) {
        const HRESULT bitmap = drawing_target_->CreateBitmapFromWicBitmap(pending_overlay_image_.Get(), nullptr, pending_overlay_bitmap_.GetAddressOf());
        if (FAILED(bitmap)) { log_.result("Pending version overlay bitmap unavailable", bitmap); }
    }
}

bool Window::Impl::pending_overlay_visible(std::size_t icon_index) const
{
    if (highlighted_icon() != icon_index || icon_index >= icons_.size()) { return false; }
    const auto& item = configuration_.tabs[active_tab_].items.at(icons_[icon_index].item_index);
    const auto key = version_search(item);
    if (!key) { return false; }
    const auto shown = version_presentations_.find(*key);
    return shown != version_presentations_.end() && shown->second.activity != launcher::VersionDiscoveryActivity::idle;
}

void Window::Impl::bind_item_presentation(IconVisual& icon, const ItemPresentationJob& job, bool reuse_image)
{
    if (!job.result) { return; }
    const auto& value = *job.result;
    if (!reuse_image || !icon.image) {
        ComPtr<IWICBitmap> image;
        if (!value.pixels.empty()) {
            const HRESULT result = wic_factory_->CreateBitmapFromMemory(value.width, value.height, GUID_WICPixelFormat32bppPBGRA,
                value.stride, static_cast<UINT>(value.pixels.size()), const_cast<BYTE*>(value.pixels.data()), image.GetAddressOf());
            if (FAILED(result)) { log_.result("Create owned presentation image", result); }
        }
        icon.image = image ? ComPtr<IWICBitmapSource>(image) : fallback_item_image(job.request.pixel_size);
        icon.bitmap.Reset();
    }
    icon.launch = value.launch;
    icon.label = value.label;
    icon.catalog = job.catalog;
    icon.versions = job.versions;
    icon.pinned_version = job.pinned_version;
    icon.can_admin = value.can_admin;
    icon.can_reveal = value.can_reveal;
    icon.presentation_generation = job.generation;
    const auto& item = configuration_.tabs[active_tab_].items.at(icon.item_index);
    icon.tooltip = icon.label.empty() ? L"" : icon.label + (versioned_item(item) ? L"\n" + version_description(item) : L"");
    if (drawing_target_ && icon.image && !icon.bitmap) {
        const HRESULT result = drawing_target_->CreateBitmapFromWicBitmap(icon.image.Get(), nullptr, icon.bitmap.GetAddressOf());
        if (FAILED(result)) { discard_device_resources(); }
    }
}

void Window::Impl::queue_item_presentation(const IconVisual& icon, UINT size)
{
    const auto& item = configuration_.tabs[active_tab_].items.at(icon.item_index);
    const auto pinned = default_item_version(item);
    std::shared_ptr<const std::vector<launcher::TargetVersion>> catalog;
    if (const auto key = version_search(item)) {
        const auto state = version_presentations_.find(*key);
        if (state != version_presentations_.end()) { catalog = state->second.snapshot; }
    }
    auto& record = item_presentations_[{active_tab_, icon.item_index}];
    bool startup_can_join = false;
    if (record.desired && record.desired->visit == 0) {
        const auto& startup = *record.desired;
        startup_can_join = !startup.ready.load(std::memory_order_acquire) ||
            (startup.result && startup.error.empty() && startup.result->diagnostics.empty() &&
             (!startup.request.action || startup.result->launch.result.success));
    }
    if (record.desired && record.desired->catalog == catalog && record.desired->pinned_version == pinned && record.desired->request.pixel_size == size &&
            (record.desired->visit == presentation_visit_ || startup_can_join)) {
        // Startup preparation joins the first visible visit. Subsequent
        // visits refresh file-sensitive images, labels, and failed facts.
        record.desired->visit = presentation_visit_;
        return;
    }
    auto job = std::make_shared<ItemPresentationJob>();
    job->generation = ++record.generation;
    job->visit = presentation_visit_;
    job->catalog = std::move(catalog);
    job->pinned_version = pinned;
    if (item.launch) { job->versions = launcher::ItemVersionCatalog(*item.launch, job->catalog); }
    job->request = {item, {}, icon.source, config_directory_, size};
    if (item.launch) {
        if (!versioned_item(item)) { job->request.action = item.launch; }
        else if (job->catalog) {
            if (const auto selected = job->versions.select(pinned).version) { job->request.action = resolved_item_action(item, selected); }
        }
    }
    job->bytes = static_cast<std::uint64_t>(size) * size * 4;
    record.desired = std::move(job);
}

void Window::Impl::admit_item_presentations()
{
    if (restart_pending_ || version_view_rebuilding_ || window_ == nullptr || display_layout_failed_) { return; }
    constexpr std::size_t active_limit = 4;
    constexpr std::uint64_t pixel_limit = 64ULL * 1024 * 1024;
    for (const auto& icon : icons_) {
        auto& record = item_presentations_[{active_tab_, icon.item_index}];
        const auto job = record.desired;
        if (!job || record.running || job->ready.load(std::memory_order_acquire)) { continue; }
        if (active_presentations_ >= active_limit || admitted_presentation_bytes_ + job->bytes > pixel_limit) { continue; }
        record.running = job;
        ++active_presentations_;
        admitted_presentation_bytes_ += job->bytes;
        try {
            background_.start([job] {
                try { job->result = launcher::prepare_item_presentation(job->request); }
                catch (const std::exception& error) { job->error = error.what(); }
                catch (...) { job->error = "Unknown presentation preparation failure."; }
                job->ready.store(true, std::memory_order_release);
            });
        } catch (const std::exception& error) {
            job->error = error.what();
            job->ready.store(true, std::memory_order_release);
            --active_presentations_;
            admitted_presentation_bytes_ -= job->bytes;
            record.running.reset();
            log_.write("Item presentation could not start: ", job->error);
        }
    }
}

void Window::Impl::collect_item_presentations()
{
    for (auto& [binding, record] : item_presentations_) {
        const auto job = record.running;
        if (!job || !job->ready.load(std::memory_order_acquire)) { continue; }
        if (!job->error.empty()) { log_.write("Item presentation failed: ", job->error); }
        if (job->result) {
            for (const auto& diagnostic : job->result->diagnostics) { log_.write(diagnostic); }
        }
        --active_presentations_;
        admitted_presentation_bytes_ -= job->bytes;
        record.running.reset();
        if (binding.first != active_tab_ && record.desired == job) { record.desired.reset(); }
    }
    admit_item_presentations();
}

void Window::Impl::adopt_item_presentations()
{
    if (version_adoption_held()) { return; }
    struct AdoptionHold final { bool& value; ~AdoptionHold() { value = false; } } hold{version_adopting_};
    version_adopting_ = true;
    bool changed = false;
    for (auto& icon : icons_) {
        auto& record = item_presentations_[{active_tab_, icon.item_index}];
        const auto job = record.desired;
        if (!job || record.running == job || !job->ready.load(std::memory_order_acquire) || !job->result ||
                icon.presentation_generation == job->generation) { continue; }
        const auto previous = record.adopted;
        const bool reuse_image = previous && previous->result && icon.image &&
            previous->result->width == job->result->width && previous->result->height == job->result->height &&
            previous->result->stride == job->result->stride && previous->result->pixels == job->result->pixels;
        if (!changed) { clear_icon_tooltips(false); }
        record.adopted = job;
        bind_item_presentation(icon, *job, reuse_image);
        changed = true;
    }
    if (changed) {
        sync_icon_tooltips();
        InvalidateRect(window_, nullptr, FALSE);
        trim_item_presentations();
    }
}

void Window::Impl::trim_item_presentations()
{
    constexpr std::uint64_t cache_limit = 64ULL * 1024 * 1024;
    std::uint64_t bytes = 0;
    for (auto& [binding, record] : item_presentations_) {
        if (binding.first != active_tab_) {
            if (record.desired != record.running) { record.desired.reset(); }
        }
        if (record.adopted && record.adopted->result) { bytes += record.adopted->result->pixels.size(); }
    }
    for (auto& [binding, record] : item_presentations_) {
        if (bytes <= cache_limit) { break; }
        if (binding.first == active_tab_ || !record.adopted) { continue; }
        bytes -= record.adopted->result ? record.adopted->result->pixels.size() : 0;
        record.adopted.reset();
    }
}

} // namespace launcher::app
