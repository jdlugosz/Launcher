// Launcher - src/settings.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/settings.hpp"
#include "launcher/config_text.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

namespace launcher {
namespace {

namespace fs = std::filesystem;
using jmd::operator+;

void require_range(double value, double minimum, double maximum, std::string_view key) {
    if (!std::isfinite(value) || value < minimum || value > maximum) {
        std::ostringstream message;
        message << key << " must be finite and from " << minimum << " through " << maximum;
        throw ConfigError(message.str());
    }
}

void validate_runtime(const RuntimeAdjustments& values) {
    require_range(values.text_scale, min_size_scale, max_adjustment_scale, "runtime text_scale");
    require_range(values.icon_scale, min_size_scale, max_adjustment_scale, "runtime icon_scale");
    require_range(values.spacing_scale, 0, max_adjustment_scale, "runtime spacing_scale");
    if (values.icon_spacing_px && *values.icon_spacing_px > max_icon_spacing_px) {
        throw ConfigError("runtime icon_spacing_px must be from 0 through " +
                          std::to_string(max_icon_spacing_px));
    }
    if (values.edge_position) {
        require_range(*values.edge_position, 0, 1, "runtime dock.position");
    }
    if (values.thickness_dip) {
        require_range(*values.thickness_dip, 0, max_thickness_dip, "runtime appearance.thickness");
    }
    if (values.tab_shadow_scale) {
        require_range(*values.tab_shadow_scale, 0, max_adjustment_scale, "runtime appearance.tab_shadow_scale");
    }
    if (values.outer_shadow_scale) {
        require_range(*values.outer_shadow_scale, 0, max_adjustment_scale, "runtime appearance.outer_shadow_scale");
    }
}

void known_keys(const toml::table& table,
                std::initializer_list<std::string_view> allowed,
                std::string_view location) {
    for (const auto& [key, value] : table) {
        (void)value;
        if (std::find(allowed.begin(), allowed.end(), key.str()) == allowed.end()) {
            throw ConfigError(std::string(location) + ": unknown setting '" + std::string(key.str()) + "'");
        }
    }
}

double number(const toml::table& table, std::string_view key, double fallback) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    if (!node->is_integer() && !node->is_floating_point()) {
        throw ConfigError("runtime '" + std::string(key) + "' must be a number");
    }
    const auto value = node->value<double>();
    if (!value) {
        throw ConfigError("runtime '" + std::string(key) + "' cannot be represented as a number");
    }
    return *value;
}

std::uint32_t spacing_pixels(const toml::table& table) {
    const auto* node = table.get("icon_spacing_px");
    const auto value = node ? node->value<std::int64_t>() : std::nullopt;
    if (!node || !node->is_integer() || !value || *value < 0 ||
        *value > static_cast<std::int64_t>(max_icon_spacing_px)) {
        throw ConfigError("runtime 'icon_spacing_px' must be an integer from 0 through " +
                          std::to_string(max_icon_spacing_px));
    }
    return static_cast<std::uint32_t>(*value);
}

[[noreturn]] void storage_error(std::string_view action, const fs::path& path,
                                const std::error_code& error) {
    throw ConfigError(std::format("{} '{}': {}", action, +path.u8string(), error.message()));
}

class RuntimeStaging {
public:
    explicit RuntimeStaging(const fs::path& parent) {
        static std::atomic<std::uint64_t> sequence = 0;
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            directory_ = parent / std::format(L".launcher-runtime-{}-{}-{}", GetCurrentProcessId(), GetTickCount64(),
                sequence.fetch_add(1, std::memory_order_relaxed));
            std::error_code error;
            if (fs::create_directory(directory_, error)) {
                file_ = directory_ / L"runtime.toml";
                return;
            }
            if (error && error != std::errc::file_exists) {
                storage_error("Cannot stage runtime settings", directory_, error);
            }
        }
        throw ConfigError("Cannot allocate a unique runtime settings staging directory");
    }
    RuntimeStaging(const RuntimeStaging&) = delete;
    RuntimeStaging& operator=(const RuntimeStaging&) = delete;
    ~RuntimeStaging() {
        std::error_code ignored;
        fs::remove(file_, ignored);
        fs::remove(directory_, ignored);
    }
    const fs::path& path() const { return file_; }

private:
    fs::path directory_;
    fs::path file_;
};

float effective_value(double value, double maximum, std::string_view key, bool positive) {
    require_range(value, 0, maximum, key);
    const auto converted = static_cast<float>(value);
    if (positive && converted <= 0) {
        throw ConfigError(std::string(key) + " must be positive");
    }
    return converted;
}

} // namespace

fs::path runtime_settings_path(const fs::path& configuration_path) {
    return FileLookup({}, {}).runtime_path(configuration_path);
}

namespace {


void validate_identity_text(std::u8string_view text, std::string_view field, bool allow_empty = true) {
    if ((!allow_empty && text.empty()) || text.contains(u8'\0')) {
        throw ConfigError("Runtime active version '" + std::string(field) + "' must be a " +
            (allow_empty ? "string" : "nonempty string") + " without NUL characters");
    }
}

std::u8string identity_string(const toml::table& table, std::string_view key, bool allow_empty = true) {
    auto value = table[key].value<std::u8string>();
    if (!value) { throw ConfigError("Runtime active version '" + std::string(key) + "' must be a string"); }
    validate_identity_text(*value, key, allow_empty);
    return std::move(*value);
}

bool identity_boolean(const toml::table& table, std::string_view key) {
    const auto* node = table.get(key);
    const auto value = node ? node->value<bool>() : std::nullopt;
    if (!node || !node->is_boolean() || !value) { throw ConfigError("Runtime active version '" + std::string(key) + "' must be a boolean"); }
    return *value;
}

std::int64_t identity_integer(const toml::table& table, std::string_view key, std::int64_t maximum) {
    const auto* node = table.get(key);
    const auto value = node ? node->value<std::int64_t>() : std::nullopt;
    if (!node || !node->is_integer() || !value || *value < 0 || *value > maximum) {
        throw ConfigError("Runtime active version '" + std::string(key) + "' must be an integer from 0 through " + std::to_string(maximum));
    }
    return *value;
}

const toml::table& identity_table(const toml::table& table, std::string_view key) {
    const auto* node = table.get(key);
    const auto* result = node ? node->as_table() : nullptr;
    if (!result) { throw ConfigError("Runtime active version '" + std::string(key) + "' must be a table"); }
    return *result;
}

fs::path identity_path(const toml::table& table, std::string_view key) {
    // These are already-resolved identity fields, not authored configuration
    // paths. Environment variables and dollar symbols must remain literal.
    return fs::path(identity_string(table, key, false));
}

LaunchAction read_identity_launch(const toml::table& table) {
    known_keys(table, {"handler", "target", "arguments", "working_directory", "show", "include_beta", "root_path"}, "runtime active version launch");
    LaunchAction launch;
    launch.handler = identity_string(table, "handler", false);
    launch.target = identity_string(table, "target", false);
    launch.arguments = identity_string(table, "arguments");
    launch.working_directory = identity_string(table, "working_directory");
    const auto show = identity_string(table, "show");
    if (show == u8"normal") { launch.show = LaunchShow::normal; }
    else if (show == u8"hidden") { launch.show = LaunchShow::hidden; }
    else if (show == u8"minimized") { launch.show = LaunchShow::minimized; }
    else { throw ConfigError("Runtime active version 'show' must be normal, hidden, or minimized"); }
    launch.include_beta = identity_boolean(table, "include_beta");
    if (const auto* node = table.get("root_path")) {
        const auto* roots = node->as_array();
        if (!roots) { throw ConfigError("Runtime active version 'root_path' must be an array of strings"); }
        for (const auto& entry : *roots) {
            const auto text = entry.value<std::u8string_view>();
            if (!text || text->empty() || text->contains(u8'\0')) {
                throw ConfigError("Runtime active version 'root_path' entries must be nonempty strings without NUL");
            }
            launch.root_paths.emplace_back(*text);
        }
    }
    return launch;
}

ResourceIdentifier read_identity_resource(const toml::table& table, std::string_view key) {
    const auto* node = table.get(key);
    if (node && node->is_string()) { return identity_string(table, key, false); }
    return static_cast<std::uint16_t>(identity_integer(table, key, 65535));
}

double identity_crop(const toml::table& table) {
    const auto* node = table.get("crop");
    if (!node) { return centered_icon_crop; }
    const auto crop = node->value<double>();
    if (!node->is_number() || !crop || !(*crop >= 0 && *crop <= 100)) {
        throw ConfigError("Runtime active version icon 'crop' must be a percentage from 0 through 100");
    }
    return *crop;
}

TargetResourceIcon read_identity_resource_selector(const toml::table& table) {
    const auto language = table.contains("language")
        ? std::optional{static_cast<std::uint16_t>(identity_integer(table, "language", 65535))} : std::nullopt;
    return {read_identity_resource(table, "type"), read_identity_resource(table, "name"), language, identity_crop(table)};
}

IconSource read_identity_icon(const toml::table& table) {
    if (table.contains("stock")) {
        known_keys(table, {"stock"}, "runtime active version stock icon");
        const auto stock = stock_icon_named(+identity_string(table, "stock", false));
        if (!stock) { throw ConfigError("Unknown runtime active version stock icon"); }
        return *stock;
    }
    if (table.contains("shell")) {
        known_keys(table, {"shell", "type", "name", "language", "crop"}, "runtime active version shell icon");
        auto path = identity_path(table, "shell");
        if (table.size() > 1) { return ShellItemIcon{std::move(path), read_identity_resource_selector(table)}; }
        return ShellItemIcon{std::move(path)};
    }
    if (table.contains("resource")) {
        known_keys(table, {"resource", "type", "name", "language", "crop"}, "runtime active version resource icon");
        auto selector = read_identity_resource_selector(table);
        return PeResourceIcon{identity_path(table, "resource"), std::move(selector.type), std::move(selector.name), selector.language, selector.crop};
    }
    if (table.contains("type")) {
        known_keys(table, {"type", "name", "language", "crop"}, "runtime active version target resource icon");
        return read_identity_resource_selector(table);
    }
    known_keys(table, {"file", "index", "id", "crop"}, "runtime active version file icon");
    auto path = identity_path(table, "file");
    const auto crop = identity_crop(table);
    if (table.contains("index") && table.contains("id")) {
        throw ConfigError("Runtime active version icon must specify either index or id, not both");
    }
    if (table.contains("index")) {
        return IconGroup{std::move(path), IconIndex{static_cast<int>(identity_integer(table, "index", std::numeric_limits<int>::max()))}, crop};
    }
    if (table.contains("id")) {
        return IconGroup{std::move(path), IconResourceId{static_cast<std::uint16_t>(identity_integer(table, "id", 65535))}, crop};
    }
    return FileIcon{std::move(path), crop};
}

VersionItemIdentity read_item_identity(const toml::table& table) {
    known_keys(table, {"tab", "launch", "label", "label_explicit", "icon_explicit", "icon", "occurrence"}, "runtime active version item");
    VersionItemIdentity item;
    item.tab = identity_string(table, "tab", false);
    item.launch = read_identity_launch(identity_table(table, "launch"));
    item.label = identity_string(table, "label");
    item.label_explicit = identity_boolean(table, "label_explicit");
    item.icon_explicit = identity_boolean(table, "icon_explicit");
    item.icon = read_identity_icon(identity_table(table, "icon"));
    item.occurrence = static_cast<std::size_t>(identity_integer(table, "occurrence", std::numeric_limits<std::int64_t>::max()));
    return item;
}

void validate_active_executable(const fs::path& executable) {
    if (!executable.is_absolute() || executable.filename().empty() || executable.native().find(L'\0') != std::wstring::npos) {
        throw ConfigError("Each runtime active version must name an absolute executable path without NUL characters");
    }
}

ActiveVersions read_active_versions(const toml::table& document) {
    const auto* node = document.get("active_version");
    if (!node) { return {}; }
    const auto* entries = node->as_array();
    if (!entries) { throw ConfigError("runtime 'active_version' must be an array of tables"); }
    ActiveVersions versions;
    for (const auto& entry : *entries) {
        const auto* table = entry.as_table();
        if (!table) { throw ConfigError("Each runtime active version must be a table with an item table and executable path"); }
        known_keys(*table, {"item", "executable"}, "runtime active version");
        auto identity = read_item_identity(identity_table(*table, "item"));
        auto executable = identity_path(*table, "executable");
        validate_active_executable(executable);
        if (std::ranges::any_of(versions, [&](const ActiveVersion& value) { return value.item == identity; })) {
            throw ConfigError(std::format("Duplicate runtime active version item in tab '{}'", +identity.tab));
        }
        versions.push_back({std::move(identity), std::move(executable)});
    }
    return versions;
}

RuntimeAdjustments read_runtime_values(const toml::table& document);
std::vector<AdjustmentPreset> read_presets(const toml::table& document);

toml::table read_runtime_document(const fs::path& path, const FileLookup& files) {
    auto loaded = files.read_optional_text(path, FileLookupMode::exact_path);
    if (!loaded) { return {}; }
    auto document = config_text_builder::from_text(std::move(loaded->text), loaded->source.source_name()).parse();
    known_keys(document, {"adjustments", "dock", "grid", "appearance", "preset", "active_version"}, "runtime settings");
    (void)read_runtime_values(document);
    (void)read_presets(document);
    (void)read_active_versions(document);
    return document;
}

RuntimeAdjustments read_runtime_values(const toml::table& document) {
    RuntimeAdjustments values;
    bool legacy_spacing_explicit = false;
    if (const auto* node = document.get("adjustments")) {
        const auto* adjustments = node->as_table();
        if (!adjustments) {
            throw ConfigError("runtime 'adjustments' must be a table");
        }
        known_keys(*adjustments, {"text_scale", "icon_scale", "spacing_scale"}, "runtime adjustments");
        values.text_scale = number(*adjustments, "text_scale", 1);
        values.icon_scale = number(*adjustments, "icon_scale", 1);
        values.spacing_scale = number(*adjustments, "spacing_scale", 1);
        legacy_spacing_explicit = adjustments->contains("spacing_scale");
    }
    if (const auto* node = document.get("grid")) {
        const auto* grid = node->as_table();
        if (!grid) {
            throw ConfigError("runtime 'grid' must be a table");
        }
        known_keys(*grid, {"icon_spacing_px"}, "runtime grid");
        if (grid->contains("icon_spacing_px")) {
            if (legacy_spacing_explicit) {
                throw ConfigError("runtime 'grid.icon_spacing_px' cannot be combined with "
                                  "legacy 'adjustments.spacing_scale'");
            }
            values.icon_spacing_px = spacing_pixels(*grid);
        }
    }
    if (const auto* node = document.get("dock")) {
        const auto* dock = node->as_table();
        if (!dock) {
            throw ConfigError("runtime 'dock' must be a table");
        }
        known_keys(*dock, {"position"}, "runtime dock");
        if (dock->contains("position")) {
            values.edge_position = number(*dock, "position", 0.5);
        }
    }
    if (const auto* node = document.get("appearance")) {
        const auto* appearance = node->as_table();
        if (!appearance) { throw ConfigError("runtime 'appearance' must be a table"); }
        known_keys(*appearance, {"thickness", "tab_shadow_scale", "outer_shadow_scale"}, "runtime appearance");
        if (appearance->contains("thickness")) {
            values.thickness_dip = number(*appearance, "thickness", 2);
        }
        if (appearance->contains("tab_shadow_scale")) {
            values.tab_shadow_scale = number(*appearance, "tab_shadow_scale", 1);
        }
        if (appearance->contains("outer_shadow_scale")) {
            values.outer_shadow_scale = number(*appearance, "outer_shadow_scale", 0);
        }
    }
    validate_runtime(values);
    return values;
}

void require_snapshot(const RuntimeAdjustments& values) {
    validate_runtime(values);
    // Older presets inherit any missing shadow settings from the base profile.
    if (!values.icon_spacing_px || !values.edge_position || !values.thickness_dip || values.spacing_scale != 1) {
        throw ConfigError("A preset must include pixel spacing, dock position and page thickness");
    }
}

std::vector<AdjustmentPreset> read_presets(const toml::table& document) {
    const auto* node = document.get("preset");
    if (!node) { return {}; }
    const auto* entries = node->as_array();
    if (!entries) { throw ConfigError("runtime 'preset' must be an array of tables"); }
    std::vector<AdjustmentPreset> presets;
    std::set<std::u8string> names;
    for (const auto& entry : *entries) {
        const auto* table = entry.as_table();
        if (!table) { throw ConfigError("Each runtime preset must be a table with a name"); }
        known_keys(*table, {"name", "adjustments", "grid", "dock", "appearance"}, "runtime preset");
        auto name = (*table)["name"].value<std::u8string>();
        if (!name || name->find_first_not_of(u8" \t\r\n") == std::u8string::npos) {
            throw ConfigError("Each runtime preset must have a nonempty string name");
        }
        if (!names.insert(*name).second) {
            throw ConfigError(std::format("Duplicate runtime preset name: '{}'", jmd::operator+(*name)));
        }
        AdjustmentPreset preset{std::move(*name), std::nullopt};
        if (table->size() > 1) {
            if (!(*table)["adjustments"]["text_scale"] || !(*table)["adjustments"]["icon_scale"] ||
                (*table)["adjustments"]["spacing_scale"]) {
                throw ConfigError(std::format("Preset '{}' must contain both scale factors and use pixel spacing", jmd::operator+(preset.name)));
            }
            preset.values = read_runtime_values(*table);
            require_snapshot(*preset.values);
        }
        presets.push_back(std::move(preset));
    }
    return presets;
}

void set_runtime_values(toml::table& document, const RuntimeAdjustments& values) {
    document.insert_or_assign("adjustments", toml::table{{"text_scale", values.text_scale}, {"icon_scale", values.icon_scale}});
    document.insert_or_assign("grid", toml::table{{"icon_spacing_px", *values.icon_spacing_px}});
    if (values.edge_position) { document.insert_or_assign("dock", toml::table{{"position", *values.edge_position}}); }
    else { document.erase("dock"); }
    toml::table appearance;
    if (values.thickness_dip) { appearance.insert("thickness", *values.thickness_dip); }
    if (values.tab_shadow_scale) { appearance.insert("tab_shadow_scale", *values.tab_shadow_scale); }
    if (values.outer_shadow_scale) { appearance.insert("outer_shadow_scale", *values.outer_shadow_scale); }
    if (appearance.empty()) { document.erase("appearance"); }
    else { document.insert_or_assign("appearance", std::move(appearance)); }
}

std::string_view launch_show_name(LaunchShow show) {
    switch (show) {
    case LaunchShow::normal: return "normal";
    case LaunchShow::hidden: return "hidden";
    case LaunchShow::minimized: return "minimized";
    }
    throw ConfigError("Invalid runtime active version launch show value");
}

toml::table identity_launch_table(const LaunchAction& launch) {
    toml::table table{{"handler", launch.handler}, {"target", launch.target}, {"arguments", launch.arguments},
        {"working_directory", launch.working_directory}, {"show", launch_show_name(launch.show)},
        {"include_beta", launch.include_beta}};
    if (!launch.root_paths.empty()) {
        toml::array roots;
        for (const auto& root : launch.root_paths) { roots.push_back(root.u8string()); }
        table.insert("root_path", std::move(roots));
    }
    return table;
}

void insert_resource_identifier(toml::table& table, std::string_view key, const ResourceIdentifier& identifier) {
    std::visit([&](const auto& value) { table.insert(key, value); }, identifier);
}

void insert_resource_selector(toml::table& table, const ResourceIdentifier& type, const ResourceIdentifier& name,
    std::optional<std::uint16_t> language) {
    insert_resource_identifier(table, "type", type);
    insert_resource_identifier(table, "name", name);
    if (language) { table.insert("language", *language); }
}

toml::table identity_icon_table(const IconSource& source) {
    toml::table table;
    if (const auto* stock = std::get_if<StockIcon>(&source)) {
        const auto index = static_cast<std::size_t>(*stock);
        if (index >= stock_icon_names.size()) { throw ConfigError("Invalid runtime active version stock icon"); }
        table.insert("stock", stock_icon_names[index]);
    } else if (const auto* file = std::get_if<FileIcon>(&source)) {
        table.insert("file", file->path.u8string());
    } else if (const auto* group = std::get_if<IconGroup>(&source)) {
        table.insert("file", group->path.u8string());
        if (const auto* index = std::get_if<IconIndex>(&group->selector)) { table.insert("index", index->value); }
        else { table.insert("id", std::get<IconResourceId>(group->selector).value); }
    } else if (const auto* resource = std::get_if<PeResourceIcon>(&source)) {
        table.insert("resource", resource->path.u8string());
        insert_resource_selector(table, resource->type, resource->name, resource->language);
    } else if (const auto* target_resource = std::get_if<TargetResourceIcon>(&source)) {
        insert_resource_selector(table, target_resource->type, target_resource->name, target_resource->language);
    } else {
        const auto& shell = std::get<ShellItemIcon>(source);
        table.insert("shell", shell.path.u8string());
        if (shell.resource) { insert_resource_selector(table, shell.resource->type, shell.resource->name, shell.resource->language); }
    }
    const auto crop = icon_crop_position(source);
    if (crop != centered_icon_crop) { table.insert("crop", crop); }
    return table;
}

toml::table item_identity_table(const VersionItemIdentity& item) {
    if (item.occurrence > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw ConfigError("Runtime active version occurrence is too large");
    }
    return toml::table{{"tab", item.tab}, {"launch", identity_launch_table(item.launch)}, {"label", item.label},
        {"label_explicit", item.label_explicit}, {"icon_explicit", item.icon_explicit},
        {"icon", identity_icon_table(item.icon)}, {"occurrence", static_cast<std::int64_t>(item.occurrence)}};
}

void validate_item_identity(const VersionItemIdentity& item) {
    (void)read_item_identity(item_identity_table(item));
}

void set_active_versions(toml::table& document, const ActiveVersions& versions) {
    if (versions.empty()) {
        document.erase("active_version");
        return;
    }
    toml::array entries;
    for (const auto& version : versions) {
        entries.push_back(toml::table{{"item", item_identity_table(version.item)}, {"executable", version.executable.u8string()}});
    }
    document.insert_or_assign("active_version", std::move(entries));
}

VersionItemIdentity item_identity(std::u8string_view tab, const Item& item) {
    if (item.kind != ItemKind::icon || !item.launch) {
        throw ConfigError("An active version identity requires a launchable icon");
    }
    return {std::u8string(tab), *item.launch, item.label, item.label_explicit, item.icon_explicit, item.icon_source};
}

void write_runtime_document(const fs::path& destination, const toml::table& document, const FileLookup& files) {
    const RuntimeStaging staging(destination.parent_path());
    std::ostringstream content;
    content.imbue(std::locale::classic());
    content << "# Launcher runtime adjustments; the base configuration is never rewritten.\n"
            << "# To merge, copy the text/icon factors into base [adjustments] when its factors are 1.\n"
            << "# Otherwise multiply the existing base factors by these factors, then remove\n"
            << "# the corresponding runtime keys. Keep merged factors within their allowed ranges.\n"
            << "# Alternatively multiply base text_size_pt and numeric icon_size_dip by their\n"
            << "# runtime text_scale and icon_scale respectively, then remove those runtime keys;\n"
            << "# Desktop icon mode should be merged using [adjustments].\n"
            << "# Copy grid.icon_spacing_px into base [grid], then remove the runtime grid key.\n"
            << "# It is an absolute physical-pixel gap; remove legacy base icon_padding_dip and\n"
            << "# spacing_scale when migrating. The outer grid margin uses this same gap.\n"
            << "# Copy runtime dock.position into base [dock] and remove the runtime position.\n"
            << "# Copy thickness and shadow scales into base [appearance] and remove their runtime keys.\n"
            << "# Add [[preset]] entries with name = 'Normal' to define empty preset slots.\n"
            << "# Store fills a named slot; Recall previews it until Apply/OK. Comments are regenerated.\n\n"
            << "# [[active_version]] entries retain exact installation choices; omit an item to use the latest.\n\n"
            << toml::toml_formatter{document} << '\n';
    files.write_text(staging.path(), content.view());
    if (!MoveFileExW(staging.path().c_str(), destination.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        storage_error("Cannot replace runtime settings", destination,
                      {static_cast<int>(GetLastError()), std::system_category()});
    }
}

jmd::FileHandle lock_runtime_directory(const fs::path& destination) {
    const auto directory = destination.parent_path();
    std::error_code error;
    fs::create_directories(directory, error);
    if (error) {
        storage_error("Cannot prepare runtime settings directory for", destination, error);
    }

    // Keep one marker per directory so aliases for the destination cannot
    // acquire different locks. Replacing the runtime file leaves this handle
    // in place, and Windows releases it if the writer exits.
    const auto marker = directory / L".launcher-runtime.lock";
    constexpr DWORD wait_ms = 5'000;
    const auto start = GetTickCount64();
    for (;;) {
        const auto handle = CreateFileW(marker.c_str(), GENERIC_WRITE, 0,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle != INVALID_HANDLE_VALUE) { return jmd::FileHandle(handle); }
        const DWORD code = GetLastError();
        if (code != ERROR_SHARING_VIOLATION || GetTickCount64() - start >= wait_ms) {
            storage_error("Cannot acquire runtime settings write lock for", destination,
                {static_cast<int>(code), std::system_category()});
        }
        Sleep(20);
    }
}

template<class Update>
void update_runtime_document(const fs::path& path, const FileLookup& files, Update update) {
    if (path.empty() || path.filename().empty()) {
        throw ConfigError("Runtime settings path must name a file");
    }
    const auto destination = files.exact_path(path);
    const auto lock = lock_runtime_directory(destination);
    auto document = read_runtime_document(destination, files);
    if (update(document)) { write_runtime_document(destination, document, files); }
}

} // namespace

RuntimeAdjustments load_runtime_adjustments(const fs::path& path, const FileLookup& files) {
    return read_runtime_values(read_runtime_document(path, files));
}

void save_runtime_adjustments(const fs::path& path, const RuntimeAdjustments& values, const FileLookup& files) {
    validate_runtime(values);
    if (!values.icon_spacing_px) {
        throw ConfigError("Resolve legacy spacing at the target display DPI and set runtime icon_spacing_px before saving");
    }
    update_runtime_document(path, files, [&](toml::table& document) {
        set_runtime_values(document, values);
        return true;
    });
}

std::vector<AdjustmentPreset> load_adjustment_presets(const fs::path& path, const FileLookup& files) {
    return read_presets(read_runtime_document(path, files));
}

void store_adjustment_preset(const fs::path& path, std::u8string_view name, const RuntimeAdjustments& values, const FileLookup& files) {
    require_snapshot(values);
    update_runtime_document(path, files, [&](toml::table& document) {
        if (auto* entries = document["preset"].as_array()) {
            for (auto& entry : *entries) {
                auto& table = *entry.as_table();
                if (table["name"].value<std::u8string_view>() == name) {
                    set_runtime_values(table, values);
                    return true;
                }
            }
        }
        throw ConfigError(std::format("Runtime preset no longer exists: '{}'", jmd::operator+(name)));
    });
}

ActiveVersions load_active_versions(const fs::path& path, const FileLookup& files) {
    return read_active_versions(read_runtime_document(path, files));
}

std::optional<fs::path> active_version(const ActiveVersions& versions, const VersionItemIdentity& item_identity) {
    const auto found = std::ranges::find(versions, item_identity, &ActiveVersion::item);
    return found == versions.end() ? std::nullopt : std::optional(found->executable);
}

void set_active_version(const fs::path& path, const VersionItemIdentity& item_identity, const fs::path& executable, const FileLookup& files) {
    validate_item_identity(item_identity);
    validate_active_executable(executable);
    update_runtime_document(path, files, [&](toml::table& document) {
        auto versions = read_active_versions(document);
        const auto found = std::ranges::find(versions, item_identity, &ActiveVersion::item);
        if (found == versions.end()) { versions.push_back({item_identity, executable}); }
        else { found->executable = executable; }
        set_active_versions(document, versions);
        return true;
    });
}

void reset_active_version(const fs::path& path, const VersionItemIdentity& item_identity, const FileLookup& files) {
    validate_item_identity(item_identity);
    update_runtime_document(path, files, [&](toml::table& document) {
        auto versions = read_active_versions(document);
        const auto found = std::ranges::find(versions, item_identity, &ActiveVersion::item);
        if (found == versions.end()) { return false; }
        versions.erase(found);
        set_active_versions(document, versions);
        return true;
    });
}

VersionItemIdentity version_item_identity(const Configuration& configuration, std::size_t tab_index, std::size_t item_index) {
    if (tab_index >= configuration.tabs.size() || item_index >= configuration.tabs[tab_index].items.size()) {
        throw ConfigError("An active version identity requires an existing tab item");
    }
    const auto& selected_tab = configuration.tabs[tab_index];
    auto identity = item_identity(selected_tab.name, selected_tab.items[item_index]);
    std::size_t occurrence = 0;
    for (std::size_t tab = 0; tab <= tab_index; ++tab) {
        if (configuration.tabs[tab].name != selected_tab.name) { continue; }
        const auto& items = configuration.tabs[tab].items;
        const auto limit = tab == tab_index ? item_index : items.size();
        for (std::size_t item = 0; item < limit; ++item) {
            if (items[item].kind == ItemKind::icon && items[item].launch && item_identity(selected_tab.name, items[item]) == identity) {
                ++occurrence;
            }
        }
    }
    identity.occurrence = occurrence;
    return identity;
}

EffectiveSettings resolve_effective_settings(const Configuration& base,
                                              const RuntimeAdjustments& runtime,
                                              float desktop_nominal_dip,
                                              std::uint32_t target_dpi) {
    validate_runtime(runtime);
    if (target_dpi == 0) {
        throw ConfigError("Target display DPI must be positive");
    }
    if (base.grid.icon_spacing_px && *base.grid.icon_spacing_px > max_icon_spacing_px) {
        throw ConfigError("base icon_spacing_px must be from 0 through " +
                          std::to_string(max_icon_spacing_px));
    }
    require_range(base.adjustments.text_scale, min_size_scale, max_adjustment_scale, "base text_scale");
    require_range(base.adjustments.icon_scale, min_size_scale, max_adjustment_scale, "base icon_scale");
    require_range(base.adjustments.spacing_scale, 0, max_adjustment_scale, "base spacing_scale");
    require_range(base.dock.position, 0, 1, "base dock.position");
    require_range(base.appearance.thickness_dip, 0, max_thickness_dip, "base appearance.thickness");
    require_range(base.appearance.tab_shadow_scale, 0, max_adjustment_scale, "base appearance.tab_shadow_scale");
    require_range(base.appearance.outer_shadow_scale, 0, max_adjustment_scale, "base appearance.outer_shadow_scale");
    if (base.appearance.font_family.empty() || base.appearance.font_weight < 1 ||
        base.appearance.font_weight > 999) {
        throw ConfigError("Base font family must be nonempty and its weight from 1 through 999");
    }
    const double nominal_icon = base.grid.icon_size_dip.value_or(desktop_nominal_dip);
    const auto nominal_text_pt = effective_value(base.appearance.text_size_pt, max_text_size_pt,
                                                  "nominal text size in points", true);
    const double nominal_text_dip = static_cast<double>(nominal_text_pt) * 96.0 / 72.0;
    const auto checked_icon = effective_value(nominal_icon, max_icon_size_dip,
                                               "nominal icon size", true);
    (void)effective_value(base.appearance.panel_padding_dip,
                         max_padding_dip, "legacy nominal panel padding", false);
    const auto nominal_icon_padding = effective_value(base.grid.icon_padding_dip,
                                                       max_padding_dip, "nominal icon padding", false);
    const double text_scale = base.adjustments.text_scale * runtime.text_scale;
    const double icon_scale = base.adjustments.icon_scale * runtime.icon_scale;
    std::uint32_t gap = 0;
    if (runtime.icon_spacing_px) {
        gap = *runtime.icon_spacing_px;
    } else {
        const double base_gap = base.grid.icon_spacing_px
            ? static_cast<double>(*base.grid.icon_spacing_px)
            : 2.0 * nominal_icon_padding * base.adjustments.spacing_scale *
                static_cast<double>(target_dpi) / 96.0;
        const double legacy_gap = std::round(base_gap * runtime.spacing_scale);
        require_range(legacy_gap, 0, max_icon_spacing_px, "legacy spacing in pixels");
        gap = static_cast<std::uint32_t>(legacy_gap);
    }
    return {base.appearance.font_family, base.appearance.font_weight,
        effective_value(nominal_text_dip * text_scale, max_text_size_dip, "effective text size", true),
        effective_value(checked_icon * icon_scale, max_icon_size_dip, "effective icon size", true),
        runtime.edge_position.value_or(base.dock.position), gap,
        runtime.thickness_dip.value_or(base.appearance.thickness_dip),
        runtime.tab_shadow_scale.value_or(base.appearance.tab_shadow_scale),
        runtime.outer_shadow_scale.value_or(base.appearance.outer_shadow_scale)};
}

} // namespace launcher
