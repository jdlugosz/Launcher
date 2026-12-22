// Launcher - src/config.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include <windows.h>
#include <shlobj.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <climits>
#include <cmath>
#include <format>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <ranges>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#endif

#include "launcher/config.hpp"
#include "launcher/config_text.hpp"
#include "launcher/environment_text.hpp"
#include "launcher/file_lookup.hpp"
#include "config_integer.hpp"
#include "win32/ordinal.hpp"

#include "launcher/jmd_files.hpp"

namespace launcher {

using std::size_t;
using std::string;
using std::string_view;
using std::u8string;
using std::u8string_view;
using jmd::operator+;

u8string expand_environment_text(u8string_view text) {
    if (text.size() > INT_MAX || text.contains(u8'\0')) {
        throw std::system_error(ERROR_INVALID_PARAMETER, std::system_category(), "Environment text");
    }
    const auto source = jmd::cvt_UTF16{}(text);
    return jmd::cvt_UTF8{}(jmd::expand_environment_strings(source));
}

u8string expand_editor_argument(u8string_view text, u8string_view file, std::uint32_t line, std::uint32_t column) {
    u8string result;
    result.reserve(text.size());
    const auto append_number = [&](std::uint32_t number) {
        const auto digits = std::to_string(number);
        result.append(digits.begin(), digits.end());
    };
    for (size_t index = 0; index < text.size(); ++index) {
        const auto character = text[index];
        if (character != u8'{' && character != u8'}') {
            result += character;
            continue;
        }
        if (index + 1 < text.size() && text[index + 1] == character) {
            result += character;
            ++index;
            continue;
        }
        if (character == u8'}') { throw ConfigError("Unmatched '}' in editor argument."); }
        const auto end = text.find_first_of(u8"{}", index + 1);
        if (end == text.npos || text[end] != u8'}') { throw ConfigError("Unmatched '{' in editor argument."); }
        const auto field = text.substr(index + 1, end - index - 1);
        if (field == u8"file") { result += file; }
        else if (field == u8"line" || field == u8"line0") {
            if (!line) { throw ConfigError("Editor argument requires a line number."); }
            append_number(line - (field == u8"line0"));
        } else if (field == u8"col" || field == u8"column" || field == u8"col0" || field == u8"column0") {
            if (!column) { throw ConfigError("Editor argument requires a column number."); }
            append_number(column - (field == u8"col0" || field == u8"column0"));
        } else { throw ConfigError("Unknown editor argument field. Use {file}, {line} or {column}."); }
        index = end;
    }
    return result;
}

namespace {

std::mutex color_configuration_mutex;

[[noreturn]] void invalid(string_view location, string_view message) {
    throw ConfigError(string(location) + ": " + string(message));
}

u8string read_string(const toml::table& table,
                        string_view key,
                        string_view location,
                         u8string fallback = {}) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    if (!node->is_string()) {
        throw error_at(node->source(), location, std::format("'{}' must be a string", key));
    }
    return *node->value<u8string>();
}

void check_launch_string(u8string_view value, string_view key, string_view location, const toml::node& node) {
    if (value.contains(u8'\0')) {
        throw error_at(node.source(), location, std::format("'{}' contains embedded NUL", key));
    }
}

u8string read_launch_string(const toml::table& table,
                               string_view key,
                               string_view location,
                               u8string fallback = {}) {
    auto value = read_string(table, key, location, std::move(fallback));
    if (const auto* node = table.get(key)) { check_launch_string(value, key, location, *node); }
    return value;
}

constexpr bool identifier_start(char8_t character) noexcept {
    return (character >= 'A' && character <= 'Z') ||
        (character >= 'a' && character <= 'z') || character == '_';
}

constexpr bool identifier_character(char8_t character) noexcept {
    return identifier_start(character) || (character >= '0' && character <= '9');
}

constexpr bool braced_identifier(u8string_view text) noexcept {
    return text.size() >= 3 && text.front() == u8'{' && text.back() == u8'}' &&
        identifier_start(text[1]) && std::ranges::all_of(text.substr(2, text.size() - 3), identifier_character);
}

enum class TextUse { path, arguments, directory };
using PathVariables = std::map<string, u8string, std::less<>>;

u8string decode_dollar_symbols(u8string_view value) {
    u8string result;
    result.reserve(value.size());
    for (size_t position = 0; position < value.size(); ++position) {
        if (value[position] == '$' && position + 1 < value.size()) {
            const auto symbol = value[position + 1];
            if (symbol == '$' || symbol == '/') {
                result += symbol == '$' ? '$' : '%';
                ++position;
                continue;
            }
        }
        result += value[position];
    }
    return result;
}

u8string expand_path_string(const toml::node& node, string_view key,
    string_view location, const PathVariables& paths, TextUse use = TextUse::path) {
    if (!node.is_string()) { throw error_at(node.source(), location, std::format("'{}' must be a string", key)); }
    const auto value = *node.value<u8string_view>();
    check_launch_string(value, key, location, node);
    u8string expanded;
    size_t position = 0;
    const size_t prefix = use == TextUse::arguments && !value.empty() && value.front() == '"' ? 1 : 0;
    if (use != TextUse::directory && value.size() > prefix + 1 && value[prefix] == '$' && identifier_start(value[prefix + 1])) {
        size_t end = prefix + 2;
        while (end < value.size() && identifier_character(value[end])) { ++end; }
        const auto identifier = +value.substr(prefix + 1, end - prefix - 1);
        const auto replacement = paths.find(identifier);
        if (replacement == paths.end()) {
            throw error_at(node.source(), location, std::format("'{}' refers to an undefined path", key));
        }
        expanded = value.substr(0, prefix);
        expanded += replacement->second;
        position = end;
    }
    // Validate item syntax without decoding it. Inserted values are data, and
    // named macros are never recognized again after the leading substitution.
    for (size_t check = position; use != TextUse::directory && check < value.size(); ++check) {
        if (value[check] != '$') { continue; }
        if (check + 1 < value.size() && (value[check + 1] == '$' || value[check + 1] == '/')) {
            ++check;
        } else {
            throw error_at(node.source(), location, "'" + string(key) + "' uses a reserved '$'; "
                "use '$$' for a literal dollar sign or '$/' for a literal percent");
        }
    }
    expanded += value.substr(position);
    // Keep $/ and $$ intact for the complete Windows environment pass. Decode
    // symbols only afterward, once; neither replacement is rescanned.
    if (use != TextUse::arguments) { expanded = expand_environment_text(expanded); }
    return decode_dollar_symbols(expanded);
}

u8string read_path_string(const toml::table& table, string_view key,
    string_view location, const PathVariables& paths, TextUse use = TextUse::path) {
    const auto* node = table.get(key);
    return node ? expand_path_string(*node, key, location, paths, use) : u8string{};
}

template<jmd::checked_integer T>
T icon_integer(const toml::table& table, string_view key, string_view location) {
    const auto value = nonnegative_integer<T>(table.get(key));
    if (!value) {
        throw error_at(table.get(key)->source(), location, std::format("'{}' must be an integer from 0 through {}", key, max_config_integer<T>));
    }
    return *value;
}

IconSource read_icon_source(const toml::table& item, string_view location, const PathVariables& paths)
{
    const auto* node = item.get("icon");
    if (!node) { return StockIcon::application; }
    const auto icon_location = string(location) + ".icon";
    const auto reject_unknown_placeholder = [&](u8string_view text, const toml::node& field) {
        if (braced_identifier(text)) {
            throw error_at(field.source(), icon_location, "unknown icon placeholder; prefix a literal filename with '.\\'");
        }
    };
    const auto file_path = [&](const toml::table& table, string_view key) {
        const auto field_location = key == "icon" ? location : string_view(icon_location);
        const auto text = read_path_string(table, key, field_location, paths);
        if (text.empty()) { throw error_at(table.get(key)->source(), icon_location, "'" + string(key) + "' must not be empty"); }
        return std::filesystem::path(text);
    };
    if (node->is_string()) {
        const auto text = *node->value<u8string_view>();
        if (text == u8"{SVG}") { return TargetResourceIcon{u8"SVG", u8"APP_ICON", std::nullopt}; }
        reject_unknown_placeholder(text, *node);
        return FileIcon{file_path(item, "icon")};
    }
    const auto* table = node->as_table();
    if (!table) { throw error_at(node->source(), icon_location, "must be a filename string or a table"); }
    check_keys(*table, {"stock", "file", "index", "id", "type", "name", "language", "crop"}, icon_location);
    if (table->contains("stock")) {
        if (table->size() != 1) { throw error_at(node->source(), icon_location, "'stock' cannot be combined with file or icon selectors"); }
        const auto name = read_launch_string(*table, "stock", icon_location);
        const auto stock = stock_icon_named(+name);
        if (!stock) { throw error_at(table->get("stock")->source(), icon_location, "unknown stock icon"); }
        return *stock;
    }
    double crop = centered_icon_crop;
    if (const auto* crop_node = table->get("crop")) {
        const auto value = crop_node->value<double>();
        if (!crop_node->is_number() || !value || !(*value >= 0 && *value <= 100)) {
            throw error_at(crop_node->source(), icon_location, "'crop' must be a percentage from 0 through 100");
        }
        crop = *value;
    }
    const auto* file = table->get("file");
    const auto configured_file = file ? file->value<u8string_view>() : std::nullopt;
    const bool use_target = !file || configured_file == u8"{target}";
    if (!use_target && configured_file) { reject_unknown_placeholder(*configured_file, *file); }
    if (table->contains("type")) {
        const auto numeric = [&](string_view key) {
            return icon_integer<std::uint16_t>(*table, key, icon_location);
        };
        const auto named = [&](string_view key) {
            auto text = read_launch_string(*table, key, icon_location);
            if (text.empty() || text.front() == u8'#') {
                throw error_at(node->source(), icon_location, "'" + string(key) + "' must be a nonempty literal name without a leading '#'; use integers for numeric IDs");
            }
            return text;
        };
        const bool has_name = table->contains("name");
        const bool has_id = table->contains("id");
        ResourceIdentifier type = table->get("type")->is_string() ? ResourceIdentifier{named("type")} : ResourceIdentifier{numeric("type")};
        const auto* named_type = std::get_if<u8string>(&type);
        const bool svg = named_type && *named_type == u8"SVG";
        if (table->contains("index") || (has_name && has_id) || (!has_name && !has_id && !svg)) {
            throw error_at(node->source(), icon_location, "a resource 'type' requires exactly one of 'name' or 'id', and cannot use 'index'");
        }
        ResourceIdentifier name = u8"APP_ICON";
        if (has_name) { name = named("name"); }
        else if (has_id) { name = numeric("id"); }
        const auto language = table->contains("language") ? std::optional{numeric("language")} : std::nullopt;
        if (use_target) { return TargetResourceIcon{std::move(type), std::move(name), language, crop}; }
        return PeResourceIcon{file_path(*table, "file"), std::move(type), std::move(name), language, crop};
    }
    if (!file) { throw error_at(node->source(), icon_location, "requires 'stock', 'file', or a resource 'type'"); }
    if (use_target) { throw error_at(node->source(), icon_location, "file '{target}' requires a resource 'type'"); }
    auto path = file_path(*table, "file");
    if (table->contains("name") || table->contains("language")) {
        throw error_at(node->source(), icon_location, "'name' and 'language' require a resource 'type'");
    }
    const bool has_index = table->contains("index");
    const bool has_id = table->contains("id");
    if (has_index && has_id) { throw error_at(node->source(), icon_location, "specify either 'index' or 'id', not both"); }
    if (!has_index && !has_id) { return FileIcon{std::move(path), crop}; }
    if (has_index) {
        return IconGroup{std::move(path), IconIndex{icon_integer<int>(*table, "index", icon_location)}, crop};
    }
    return IconGroup{std::move(path), IconResourceId{icon_integer<std::uint16_t>(*table, "id", icon_location)}, crop};
}

bool read_boolean(const toml::table& table,
                  string_view key,
                  string_view location,
                  bool fallback) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    if (!node->is_boolean()) {
        throw error_at(node->source(), location, std::format("'{}' must be a Boolean", key));
    }
    return *node->value<bool>();
}

double read_number(const toml::table& table, string_view key,
                   string_view location, double fallback,
                   double minimum, double maximum, bool positive = false) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    const auto value = node->value<double>();
    if ((!node->is_integer() && !node->is_floating_point()) || !value ||
        !std::isfinite(*value) || *value < minimum || *value > maximum ||
        (positive && (*value <= 0 || static_cast<float>(*value) <= 0))) {
        std::ostringstream description;
        description << "'" << key << "' must be finite "
                    << (positive ? "and positive, at most " : "and in the range ")
                    << (positive ? maximum : minimum);
        if (!positive) {
            description << " through " << maximum;
        }
        throw error_at(node->source(), location, description.str());
    }
    return *value;
}

std::uint32_t read_delay(const toml::table& table,
                         string_view key,
                         string_view location,
                         std::uint32_t fallback,
                         std::uint32_t maximum) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    const auto value = nonnegative_integer<std::uint32_t>(node);
    if (value && *value <= maximum)  return *value;
    throw error_at(node->source(), location, "'" + string(key) + "' must be an integer from 0 to " +
                        std::to_string(maximum) + " milliseconds");
}

std::uint32_t read_item_flags(const toml::table& table, string_view location) {
    const auto* node = table.get("flags");
    if (!node) { return 0; }
    const auto value = nonnegative_integer<std::uint32_t>(node);
    if (!value) {
        throw error_at(node->source(), location, "'flags' must be an integer from 0 through 4294967295");
    }
    return *value;
}

std::optional<size_t> read_dimension(const toml::table& table,
                                     string_view key,
                                     std::optional<size_t> fallback) {
    const auto* node = table.get(key);
    if (!node) {
        return fallback;
    }
    if (node->value<std::u8string_view>() == u8"auto") {
        return std::nullopt;
    }
    const auto value = nonnegative_integer<size_t>(node);
    if (value && *value > 0 && *value <= max_grid_dimension)  return value;
    throw error_at(node->source(), "grid", "'" + string(key) + "' must be an integer from 1 to " +
                        std::to_string(max_grid_dimension) + " or 'auto'");
}

size_t cell_count(const Tab& tab) {
    return static_cast<size_t>(std::count_if(
        tab.items.begin(), tab.items.end(),
        [](const Item& item) { return item.kind != ItemKind::line_break; }));
}

struct LayoutAttempt {
    TabLayout layout;
    bool overflow = false;
};

LayoutAttempt place_tab(const Tab& tab,
                        Flow flow,
                        size_t run_capacity,
                        std::optional<size_t> cross_capacity) {
    LayoutAttempt result;
    result.layout.placements.reserve(cell_count(tab));
    size_t run_position = 0;
    size_t cross_position = 0;

    for (size_t index = 0; index < tab.items.size(); ++index) {
        if (tab.items[index].kind == ItemKind::line_break) {
            if (run_position != 0) {
                run_position = 0;
                ++cross_position;
            }
            continue;
        }
        if (cross_capacity && cross_position >= *cross_capacity) {
            result.overflow = true;
            return result;
        }

        const auto column = flow == Flow::row_major ? run_position : cross_position;
        const auto row = flow == Flow::row_major ? cross_position : run_position;
        result.layout.placements.push_back({index, column, row});
        result.layout.used_columns = std::max(result.layout.used_columns, column + 1);
        result.layout.used_rows = std::max(result.layout.used_rows, row + 1);

        ++run_position;
        if (run_position == run_capacity) {
            run_position = 0;
            ++cross_position;
        }
    }
    return result;
}

bool all_tabs_fit(const Configuration& configuration,
                  size_t run_capacity,
                  size_t cross_capacity) {
    return std::all_of(configuration.tabs.begin(), configuration.tabs.end(),
                       [&](const Tab& tab) {
                           return !place_tab(tab, configuration.grid.flow,
                                             run_capacity, cross_capacity).overflow;
                       });
}

// Section and item readers for parse_configuration.
std::filesystem::path process_executable_path() try {
    return jmd::module_filename();
} catch (const std::system_error& error) {
    throw ConfigError("Cannot locate the running executable for '$EXE' and '$SELF': " + error.code().message());
}

std::filesystem::path process_user_data_directory() try {
    return jmd::known_folder(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY) / L"Długosz" / L"Launcher";
} catch (const std::system_error& error) {
    throw ConfigError("Cannot locate the Launcher profile for '$USERDATA': " + error.code().message());
}

u8string literal_path_prefix(const std::filesystem::path& path) {
    u8string result;
    // Actual executable and profile paths are data. Protect their symbols from the
    // environment expansion and final dollar decoding used by authored prefixes.
    auto out = jmd::encode_utf8(std::back_inserter(result));
    for (const auto c : path.native() | jmd::decode_utf16 | std::views::transform(jmd::reject_decode_error)) {
        if (c == U'$')  result += u8"$$";
        else if (c == U'%')  result += u8"$/";
        else  *out++ = c;
    }
    return result;
}

PathVariables read_paths(const toml::table& document, const FileLookup& files) {
    const auto* paths = document["paths"].as_table();
    if (document.contains("paths") && !paths) {
        throw error_at(document.get("paths")->source(), "configuration", "'paths' must be a table");
    }
    PathVariables result;
    if (paths) {
        for (const auto& [key, node] : *paths) {
            const auto identifier = key.str();
            if (identifier == "EXE" || identifier == "SELF" || identifier == "USERDATA") {
                throw error_at(key.source(), "paths", "built-in identifiers cannot be redefined");
            }
            if (identifier.empty() || !identifier_start(identifier.front()) ||
                !std::all_of(identifier.begin() + 1, identifier.end(), identifier_character)) {
                throw error_at(key.source(), "paths", "expected an identifier "
                    "starting with a letter or underscore, followed by letters, digits or underscores");
            }
            auto value = node.value<u8string>();
            if (!value) { throw error_at(node.source(), "paths", "expected a string"); }
            check_launch_string(*value, "path", "paths", node);
            result.emplace(identifier, std::move(*value));
        }
    }
    const auto executable = files.executable().empty() ? process_executable_path() :
        std::filesystem::absolute(files.executable()).lexically_normal();
    const auto user_directory = files.user_directory().empty() ? process_user_data_directory() :
        std::filesystem::absolute(files.user_directory()).lexically_normal();
    result.emplace("EXE", literal_path_prefix(executable.parent_path()));
    result.emplace("SELF", literal_path_prefix(executable));
    result.emplace("USERDATA", literal_path_prefix(user_directory));
    return result;
}

void read_dock(const toml::table& document, DockOptions& options) {
    const auto* dock_node = document.get("dock");
    if (!dock_node) { return; }
    const auto* dock = dock_node->as_table();
    if (!dock) {
        throw error_at(dock_node->source(), "configuration", "'dock' must be a table");
    }
    check_keys(*dock, {"edge", "display", "auto_hide", "hover_delay_ms",
                       "hide_delay_ms", "reveal_duration_ms", "hide_duration_ms",
                       "suppress_fullscreen", "position"}, "dock");
    const auto edge = read_string(*dock, "edge", "dock", u8"right");
    if (edge == u8"top") {
        options.edge = Edge::top;
    } else if (edge == u8"bottom") {
        options.edge = Edge::bottom;
    } else if (edge == u8"left") {
        options.edge = Edge::left;
    } else if (edge == u8"right") {
        options.edge = Edge::right;
    } else {
        throw error_at(dock->get("edge")->source(), "dock", "'edge' must be 'top', 'bottom', 'left', or 'right'");
    }
    if (const auto* display = dock->get("display")) {
        if (const auto* number = display->as_integer(); number && number->get() > 0) {
            options.display = number->get();
        } else if (auto name = display->value<u8string>(); name && !name->empty()) {
            options.display = std::move(*name);
        } else {
            throw error_at(display->source(), "dock", "'display' must be a positive integer, 'primary', or a nonempty display name");
        }
    }
    options.auto_hide = read_boolean(*dock, "auto_hide", "dock", options.auto_hide);
    options.hover_delay_ms = read_delay(*dock, "hover_delay_ms", "dock", options.hover_delay_ms, max_dock_delay_ms);
    options.hide_delay_ms = read_delay(*dock, "hide_delay_ms", "dock", options.hide_delay_ms, max_dock_delay_ms);
    options.reveal_duration_ms = read_delay(*dock, "reveal_duration_ms", "dock", options.reveal_duration_ms, max_dock_delay_ms);
    options.hide_duration_ms = read_delay(*dock, "hide_duration_ms", "dock", options.reveal_duration_ms, max_dock_delay_ms);
    options.suppress_fullscreen = read_boolean(*dock, "suppress_fullscreen", "dock", options.suppress_fullscreen);
    options.position = read_number(*dock, "position", "dock", 0.5, 0, 1);
}

void read_grid(const toml::table& document, GridOptions& options) {
    const auto* grid_node = document.get("grid");
    if (!grid_node) { return; }
    const auto* grid = grid_node->as_table();
    if (!grid) {
        throw error_at(grid_node->source(), "configuration", "'grid' must be a table");
    }
    check_keys(*grid, {"columns", "rows", "flow", "icon_size_dip", "icon_spacing_dip"}, "grid");
    options.columns = read_dimension(*grid, "columns", options.columns);
    options.rows = read_dimension(*grid, "rows", options.rows);
    const auto flow = read_string(*grid, "flow", "grid", u8"row-major");
    if (flow == u8"row-major") {
        options.flow = Flow::row_major;
    } else if (flow == u8"column-major") {
        options.flow = Flow::column_major;
    } else {
        throw error_at(grid->get("flow")->source(), "grid", "'flow' must be 'row-major' or 'column-major'");
    }
    if (const auto* icon_size = grid->get("icon_size_dip")) {
        if (icon_size->value<std::u8string_view>() == u8"desktop") {
            options.icon_size_dip = std::nullopt;
        } else {
            options.icon_size_dip = static_cast<float>(read_number(*grid, "icon_size_dip", "grid", 0, 0, max_icon_size_dip, true));
        }
    }
    options.icon_spacing_dip = read_number(*grid, "icon_spacing_dip", "grid",
        options.icon_spacing_dip, 0, max_icon_spacing_dip);
}

void read_appearance(const toml::table& document, AppearanceOptions& options) {
    const auto* appearance_node = document.get("appearance");
    if (!appearance_node) { return; }
    const auto* appearance = appearance_node->as_table();
    if (!appearance) {
        throw error_at(appearance_node->source(), "configuration", "'appearance' must be a table");
    }
    check_keys(*appearance, {"font_family", "font_weight", "text_size_pt", "text_size_dip",
                            "tooltip_delay_ms", "thickness",
                            "reverse_thickness", "sideways_text", "tab_shadow_scale",
                            "outer_shadow_scale", "reverse_stacking_order"}, "appearance");
    options.font_family = read_string(*appearance, "font_family", "appearance", options.font_family);
    if (options.font_family.empty()) {
        throw error_at(appearance->get("font_family")->source(), "appearance", "'font_family' must not be empty");
    }
    if (const auto* weight = appearance->get("font_weight")) {
        const auto value = nonnegative_integer<std::uint32_t>(weight);
        if (!value || *value < 1 || *value > 999) {
            throw error_at(weight->source(), "appearance", "'font_weight' must be an integer from 1 through 999");
        }
        options.font_weight = *value;
    }
    if (appearance->contains("text_size_pt") && appearance->contains("text_size_dip")) {
        throw error_at(appearance->get("text_size_dip")->source(), "appearance", "use only 'text_size_pt' or legacy 'text_size_dip', not both");
    }
    if (appearance->contains("text_size_dip")) {
        const auto legacy_dip = read_number(*appearance, "text_size_dip", "appearance", 16, 0, max_text_size_dip, true);
        options.text_size_pt = static_cast<float>(legacy_dip * 72.0 / 96.0);
        if (options.text_size_pt <= 0) {
            throw error_at(appearance->get("text_size_dip")->source(), "appearance", "legacy 'text_size_dip' must remain positive after conversion to points");
        }
    } else {
        options.text_size_pt = static_cast<float>(read_number(*appearance, "text_size_pt", "appearance", 9, 0, max_text_size_pt, true));
    }
    options.thickness_dip = read_number(*appearance, "thickness", "appearance", 2, 0, max_thickness_dip);
    options.tab_shadow_scale = read_number(*appearance, "tab_shadow_scale", "appearance", 1, 0, max_adjustment_scale);
    options.outer_shadow_scale = read_number(*appearance, "outer_shadow_scale", "appearance", 0, 0, max_adjustment_scale);
    options.reverse_thickness = read_boolean(*appearance, "reverse_thickness", "appearance", false);
    options.reverse_stacking_order = read_boolean(*appearance, "reverse_stacking_order", "appearance", false);
    const auto sideways = read_string(*appearance, "sideways_text", "appearance", u8"like_top");
    if (sideways == u8"like_top") {
        options.sideways_text = SidewaysText::like_top;
    } else if (sideways == u8"like_bottom") {
        options.sideways_text = SidewaysText::like_bottom;
    } else {
        throw error_at(appearance->get("sideways_text")->source(), "appearance", "'sideways_text' must be 'like_top' or 'like_bottom'");
    }
    options.tooltip_delay_ms = read_delay(*appearance, "tooltip_delay_ms", "appearance", options.tooltip_delay_ms, max_tooltip_delay_ms);
}

void read_adjustments(const toml::table& document, AdjustmentFactors& options) {
    const auto* adjustment_node = document.get("adjustments");
    if (!adjustment_node) { return; }
    const auto* adjustments = adjustment_node->as_table();
    if (!adjustments) {
        throw error_at(adjustment_node->source(), "configuration", "'adjustments' must be a table");
    }
    check_keys(*adjustments, {"text_scale", "icon_scale"}, "adjustments");
    options.text_scale = read_number(*adjustments, "text_scale", "adjustments", 1, min_size_scale, max_adjustment_scale);
    options.icon_scale = read_number(*adjustments, "icon_scale", "adjustments", 1, min_size_scale, max_adjustment_scale);
}

void read_logging(const toml::table& document, LoggingOptions& options) {
    const auto* node = document.get("logging");
    if (!node) { return; }
    const auto* logging = node->as_table();
    if (!logging) { throw error_at(node->source(), "configuration", "'logging' must be a table"); }
    check_keys(*logging, {"file"}, "logging");
    if (!logging->contains("file")) { return; }
    const auto text = read_launch_string(*logging, "file", "logging");
    if (text.empty()) { throw error_at(logging->get("file")->source(), "logging", "'file' must not be empty"); }
    const std::filesystem::path file(text);
    if (file.has_root_path() && !file.is_absolute()) {
        throw error_at(logging->get("file")->source(), "logging", "'file' must be absolute or relative without a drive or root");
    }
    options.file = file;
}

void read_configuration_options(const toml::table& document, Configuration& configuration) {
    configuration.auto_reload = read_boolean(document, "auto_reload", "configuration", configuration.auto_reload);
    read_dock(document, configuration.dock);
    read_grid(document, configuration.grid);
    read_appearance(document, configuration.appearance);
    read_adjustments(document, configuration.adjustments);
    read_logging(document, configuration.logging);
}

LaunchAction read_launch_action(const toml::table& table, const string& location, const PathVariables& paths, u8string target, bool adobe_cc) {
    LaunchAction action;
    auto handler = read_launch_string(table, "handler", location, adobe_cc ? u8string(u8"adobeCC") : std::move(action.handler));
    if (adobe_cc && handler != u8"adobeCC") {
        throw error_at(table.get("handler")->source(), location, "Adobe CC entries cannot override handler 'adobeCC'");
    }
    if (table.contains("include_beta") && handler != u8"adobeCC") {
        throw error_at(table.get("include_beta")->source(), location, "'include_beta' requires handler 'adobeCC'");
    }
    action.include_beta = read_boolean(table, "include_beta", location, handler == u8"adobeCC");
    if (const auto* roots = table.get("root_path")) {
        if (handler != u8"adobeCC") { throw error_at(roots->source(), location, "'root_path' requires handler 'adobeCC'"); }
        const auto append = [&](const toml::node& node) {
            if (!node.is_string()) { throw error_at(node.source(), location, "'root_path' must be a string or an array of strings"); }
            const auto text = expand_path_string(node, "root_path", location, paths);
            if (text.empty()) { throw error_at(node.source(), location, "'root_path' entries must not be empty"); }
            const std::filesystem::path path(text);
            const auto& native = path.native();
            const auto start = native.starts_with(L"\\\\?\\") ? 4U : 0U;
            if (native.find_first_of(L"*?", start) != std::wstring::npos || (!path.is_absolute() && (path.has_root_name() || path.has_root_directory()))) {
                throw error_at(node.source(), location, "'root_path' entries must be directories without wildcards, absolute or relative without a drive or root");
            }
            action.root_paths.push_back(path);
        };
        if (const auto* list = roots->as_array()) { for (const auto& entry : *list) { append(entry); } }
        else { append(*roots); }
    }
    action.arguments = read_path_string(table, "arguments", location, paths, TextUse::arguments);
    action.working_directory = read_path_string(table, "working_directory", location, paths, TextUse::directory);
    const auto show = read_launch_string(table, "show", location, u8"normal");
    if (target.empty() || handler.empty()) {
        invalid(location, "launch entries need a nonempty target and handler");
    }
    if (handler == u8"adobeCC") {
        const std::filesystem::path target_path(target);
        const auto extension = target_path.extension().native();
        if (win32::equal_insensitive(extension, L".exe") &&
                (target_path.has_parent_path() || target.contains(u8':'))) {
            invalid(location, "Adobe executable targets must be filenames; put search directories in 'root_path'");
        }
    }
    if (show == u8"normal") {
        action.show = LaunchShow::normal;
    } else if (show == u8"hidden") {
        action.show = LaunchShow::hidden;
    } else if (show == u8"minimized") {
        action.show = LaunchShow::minimized;
    } else {
        throw error_at(table.get("show")->source(), location, "'show' must be 'normal', 'hidden', or 'minimized'");
    }
    action.target = std::move(target);
    action.handler = std::move(handler);
    return action;
}

void read_context_verbs(const toml::table& table, Item& item, const string& location) {
    const auto* verbs_node = table.get("context_verbs");
    if (!verbs_node) { return; }
    if (!item.launch || (item.launch->handler != u8"shell" && item.launch->handler != u8"adobeCC")) {
        throw error_at(verbs_node->source(), location, "'context_verbs' requires a target with handler 'shell' or 'adobeCC'");
    }
    const auto* verbs = verbs_node->as_array();
    if (!verbs) {
        throw error_at(verbs_node->source(), location, "'context_verbs' must be an array of tables");
    }
    item.context_verbs.reserve(verbs->size());
    for (size_t verb_index = 0; verb_index < verbs->size(); ++verb_index) {
        const auto verb_location = location + ".context_verbs[" + std::to_string(verb_index) + "]";
        const auto* verb_table = (*verbs)[verb_index].as_table();
        if (!verb_table) {
            throw error_at((*verbs)[verb_index].source(), verb_location, "context verb must be a table");
        }
        check_keys(*verb_table, {"label", "verb"}, verb_location);
        ContextVerb verb{read_launch_string(*verb_table, "label", verb_location),
            read_launch_string(*verb_table, "verb", verb_location)};
        if (verb.label.empty() || verb.verb.empty()) {
            throw error_at((*verbs)[verb_index].source(), verb_location, "context verbs need a nonempty label and verb");
        }
        item.context_verbs.push_back(std::move(verb));
    }
}

Item read_item(const toml::table& table, const string& location, const PathVariables& paths) {
    check_keys(table, {"kind", "label", "icon", "target", "shift_target", "arguments",
        "working_directory", "show", "handler", "context_verbs", "include_beta", "root_path", "flags"}, location);
    Item item;
    item.flags = read_item_flags(table, location);
    const auto kind = read_string(table, "kind", location, u8"icon");
    if (kind == u8"icon" || kind == u8"adobeCC") {
        const bool adobe_cc = kind == u8"adobeCC";
        if (adobe_cc && !table.contains("target") && !table.contains("shift_target")) {
            invalid(location, "Adobe CC entries require 'target' or 'shift_target' with a product name");
        }
        auto target = read_path_string(table, "target", location, paths);
        item.label = read_string(table, "label", location, adobe_cc ? target : u8string{});
        item.label_explicit = table.contains("label");
        item.icon_source = read_icon_source(table, location, paths);
        item.icon_explicit = table.contains("icon");
        if (table.contains("target")) {
            item.launch = read_launch_action(table, location, paths, std::move(target), adobe_cc);
        }
        if (table.contains("shift_target")) {
            item.shift_launch = read_launch_action(table, location, paths,
                read_path_string(table, "shift_target", location, paths), adobe_cc);
        }
        if (!item.launch && !item.shift_launch && (table.contains("arguments") ||
                   table.contains("working_directory") ||
                   table.contains("show") || table.contains("handler") ||
                   table.contains("include_beta") || table.contains("root_path"))) {
            invalid(location, "launch settings require 'target' or 'shift_target'");
        }
        read_context_verbs(table, item, location);
    } else if (kind == u8"edit") {
        check_keys(table, {"kind", "label", "icon", "target", "shift_target", "flags"}, location);
        const auto read_target = [&](string_view key) -> std::optional<LaunchAction> {
            if (!table.contains(key)) { return std::nullopt; }
            LaunchAction action;
            action.handler = u8"configuration_editor";
            action.target = read_path_string(table, key, location, paths);
            if (action.target.empty()) { invalid(location, "'" + string(key) + "' must name a file to edit"); }
            return action;
        };
        item.launch = read_target("target");
        item.shift_launch = read_target("shift_target");
        if (!item.launch && !item.shift_launch) { invalid(location, "edit entries require 'target' or 'shift_target'"); }
        item.label = read_string(table, "label", location);
        item.label_explicit = table.contains("label");
        item.icon_explicit = table.contains("icon");
        item.icon_source = item.icon_explicit ? read_icon_source(table, location, paths) : IconSource{StockIcon::document};
    } else if (kind == u8"spacer" || kind == u8"break") {
        item.kind = kind == u8"spacer" ? ItemKind::spacer : ItemKind::line_break;
        if (table.size() != (table.contains("flags") ? 2uz : 1uz)) {
            invalid(location, "structural entries accept only 'kind' and 'flags'");
        }
    } else {
        throw error_at(table.get("kind")->source(), location, "'kind' must be 'icon', 'adobeCC', 'edit', 'spacer', or 'break'");
    }
    if (std::holds_alternative<TargetResourceIcon>(item.icon_source) && !item.launch && !item.shift_launch) {
        invalid(location + ".icon", "a target resource icon requires 'target' or 'shift_target'");
    }
    return item;
}

std::vector<Item> read_items(const toml::table& table, const string& location, const PathVariables& paths) {
    std::vector<Item> result;
    const auto* items_node = table.get("items");
    if (!items_node) { return result; }
    const auto* items = items_node->as_array();
    if (!items) {
        throw error_at(items_node->source(), location, "'items' must be an array of tables");
    }
    result.reserve(items->size());
    for (size_t item_index = 0; item_index < items->size(); ++item_index) {
        const auto item_location = location + ".items[" + std::to_string(item_index) + "]";
        const auto* item_table = (*items)[item_index].as_table();
        if (!item_table) {
            throw error_at((*items)[item_index].source(), item_location, "item must be a table");
        }
        result.push_back(read_item(*item_table, item_location, paths));
    }
    return result;
}

Tab read_tab(const toml::table& table, const string& location, const PathVariables& paths) {
    check_keys(table, {"name", "short_name", "color", "items"}, location);
    Tab tab;
    tab.name = read_string(table, "name", location);
    tab.short_name = read_string(table, "short_name", location, tab.name);
    if (tab.name.empty() || tab.short_name.empty()) {
        throw error_at(table.source(), location, "'name' and 'short_name' must not be empty");
    }
    const auto* color = table.get("color");
    const auto& origin = color ? color->source() : table.source();
    const auto spelling = read_string(table, "color", location, u8"salmon");
    try {
        const auto color_name = normalize_color_name(spelling);
        tab.colors = find_color(color_name);
        tab.color_rgb = tab.colors.page.gradient.front().rgb;
    } catch (const UnknownColorError& error) {
        throw UnknownColorError(error_at(origin, location, error.what()));
    } catch (const ConfigError& error) {
        throw error_at(origin, location, error.what());
    }
    tab.items = read_items(table, location, paths);
    return tab;
}

std::vector<Tab> read_tabs(const toml::table& document, const PathVariables& paths) {
    std::vector<Tab> result;
    const auto* tabs = document["tabs"].as_array();
    if (!tabs || tabs->empty()) {
        invalid("configuration", "'tabs' must contain at least one tab");
    }
    result.reserve(tabs->size());
    for (size_t tab_index = 0; tab_index < tabs->size(); ++tab_index) {
        const auto location = "tabs[" + std::to_string(tab_index) + "]";
        const auto* table = (*tabs)[tab_index].as_table();
        if (!table) {
            throw error_at((*tabs)[tab_index].source(), location, "tab must be a table");
        }
        result.push_back(read_tab(*table, location, paths));
    }
    return result;
}

std::optional<ConfigurationEditorAction> read_editor_action(const toml::table& editor,
    string_view key, const PathVariables& paths, bool positioned) {
    const auto* node = editor.get(key);
    if (!node) { return std::nullopt; }
    const auto location = "configuration_editor." + string(key);
    const auto* table = node->as_table();
    if (!table) { throw error_at(node->source(), location, "must be a table"); }
    check_keys(*table, {"target", "arguments"}, location);
    ConfigurationEditorAction action;
    action.target = read_path_string(*table, "target", location, paths);
    if (action.target.empty()) { invalid(location, "'target' must name an executable"); }
    if (const auto* arguments = table->get("arguments")) {
        const auto* array = arguments->as_array();
        if (!array) { throw error_at(arguments->source(), location, "'arguments' must be an array of strings"); }
        action.arguments.clear();
        for (const auto& item : *array) {
            if (!item.is_string()) { throw error_at(item.source(), location, "'arguments' must be an array of strings"); }
            auto argument = *item.value<u8string>();
            check_launch_string(argument, "arguments", location, item);
            try { (void)expand_editor_argument(argument, u8"", positioned ? 1 : 0, positioned ? 1 : 0); }
            catch (const ConfigError& error) { throw error_at(item.source(), location, error.what()); }
            action.arguments.push_back(std::move(argument));
        }
    }
    return action;
}

ConfigurationEditor read_editor(const toml::table& document, const PathVariables& paths) {
    const auto* editor = document.get("configuration_editor");
    if (!editor) { return {}; }
    const auto* table = editor->as_table();
    if (!table) { throw error_at(editor->source(), "configuration_editor", "must be a table"); }
    check_keys(*table, {"edit", "edit_at"}, "configuration_editor");
    return {read_editor_action(*table, "edit", paths, false),
            read_editor_action(*table, "edit_at", paths, true)};
}

Configuration read_configuration(const toml::table& document, const FileLookup& files) {
    check_keys(document, {"schema_version", "auto_reload", "colors", "paths", "dock", "grid", "appearance",
                          "adjustments", "logging", "configuration_editor", "tabs"},
               "configuration");
    if (const auto* version = document.get("schema_version")) {
        if (!version->is_integer() || version->value<std::int64_t>() != 1) {
            throw error_at(version->source(), "configuration", "'schema_version' must be 1");
        }
    }

    const auto paths = read_paths(document, files);
    Configuration configuration;
    read_configuration_options(document, configuration);
    configuration.configuration_editor = read_editor(document, paths);
    try {
        configuration.tabs = read_tabs(document, paths);
    } catch (UnknownColorError& error) {
        error.editor = std::move(configuration.configuration_editor);
        throw;
    }
    return configuration;
}

std::vector<u8string> read_color_sets(const toml::table& document, const std::filesystem::path& source_file) try {
    std::vector<u8string> sets;
    const auto* node = document.get("colors");
    if (!node) { return sets; }
    const auto append = [&](const toml::node& value) {
        if (!value.is_string()) { throw error_at(value.source(), "configuration", "'colors' must be a string or an array of strings"); }
        u8string name;
        try { name = normalize_color_name(*value.value<u8string_view>()); }
        catch (const ConfigError& error) { throw error_at(value.source(), "colors", error.what()); }
        if (name.find_first_of(u8"/\\:<>\"|?*") != u8string::npos) {
            throw error_at(value.source(), "configuration", "'colors' entries must be basenames without filename separators");
        }
        if (name == u8"." || name == u8".." || name.back() == u8'.' || name.back() == u8' ') {
            throw error_at(value.source(), "configuration", "'colors' basenames must not end in a period or space");
        }
        sets.push_back(std::move(name));
    };
    if (const auto* array = node->as_array()) {
        for (const auto& value : *array) { append(value); }
    } else { append(*node); }
    return sets;
} catch (ConfigError& error) {
    error.source_file = source_file;
    throw;
}

void resolve_icon_files(ConfigurationFiles& loaded, const FileLookup& files) {
    const auto record = [](auto& entries, auto value) {
        if (std::ranges::find(entries, value) == entries.end()) { entries.push_back(std::move(value)); }
    };
    for (auto& tab : loaded.configuration.tabs) {
        for (auto& item : tab.items) {
            if (!item.icon_explicit) { continue; }
            std::visit([&](auto& icon) {
                using Icon = std::remove_cvref_t<decltype(icon)>;
                if constexpr (std::is_same_v<Icon, FileIcon> || std::is_same_v<Icon, IconGroup> || std::is_same_v<Icon, PeResourceIcon>) {
                    if (const auto found = files.find(icon.path)) {
                        icon.path = *found;
                        record(loaded.icon_sources, icon.path.u8string());
                    } else {
                        record(loaded.icon_warnings, files.missing_message(icon.path));
                        // Keep the decoder's generic fallback, anchored to the
                        // first searched directory rather than its caller's CWD.
                        if (!icon.path.is_absolute()) {
                            const auto root = files.directories().empty() ? files.executable().parent_path() : files.directories().front();
                            if (root.empty()) { throw ConfigError("Cannot anchor a missing icon without a file search directory"); }
                            icon.path = root / icon.path;
                        }
                    }
                }
            }, item.icon_source);
        }
    }
}

ConfigurationFiles read_configuration_files(const toml::table& document, const FileLookup& files, bool resolve_icons,
    const std::filesystem::path& source_file = {}) {
    const std::lock_guard lock(color_configuration_mutex);
    color_library.clear();
    auto sets = read_color_sets(document, source_file);
    std::vector<u8string> sources;
    for (const auto filename : {u8"basic_colors.toml", u8"extra_colors.toml"}) {
        sources.push_back(load_colors(filename, files));
    }
    for (const auto& basename : sets) {
        sources.push_back(load_colors(u8"colors-" + basename + u8".toml", files));
    }
    try {
        ConfigurationFiles loaded{read_configuration(document, files), std::move(sources), {}, {}};
        loaded.configuration.color_sets = std::move(sets);
        if (resolve_icons) { resolve_icon_files(loaded, files); }
        return loaded;
    } catch (UnknownColorError& error) {
        error.sources = std::move(sources);
        error.source_file = source_file;
        throw;
    } catch (ConfigError& error) {
        error.source_file = source_file;
        throw;
    }
}

} // namespace

ConfigurationEditor read_configuration_editor(FileText profile, const FileLookup& files) {
    const auto document = config_text_builder::from_text(std::move(profile.text), profile.source.source_name()).parse();
    return read_editor(document, read_paths(document, files));
}

Configuration parse_configuration(string_view source) {
    return read_configuration_files(config_text_builder::from_text(source).parse(), FileLookup({}, {}), false).configuration;
}

Configuration parse_configuration(u8string_view source) {
    return read_configuration_files(config_text_builder::from_text(u8string(source)).parse(),
        FileLookup({}, {}), false).configuration;
}

Configuration load_configuration(const std::filesystem::path& path) {
    return load_configuration_files(path, {}, {}).configuration;
}

ConfigurationFiles load_configuration_files(const std::filesystem::path& path,
    const std::filesystem::path& user_directory, const std::filesystem::path& executable_directory) {
    const auto full_path = FileLookup({}, {}).exact_path(path);
    const auto executable = executable_directory.empty() ? std::filesystem::path{} : executable_directory / L"Launcher.exe";
    return load_configuration_files(full_path, FileLookup(executable, user_directory, full_path.parent_path(), true));
}

ConfigurationFiles load_configuration_files(const std::filesystem::path& path, const FileLookup& files) {
    return load_configuration_files(files.read_text(path, FileLookupMode::search_roots), files);
}

ConfigurationFiles load_configuration_files(FileText loaded, const FileLookup& files) {
    const auto* path = loaded.source.file_path();
    const auto source_file = path ? *path : std::filesystem::path{};
    const auto document = [&] {
        try { return config_text_builder::from_text(std::move(loaded.text), loaded.source.source_name()).parse(); }
        catch (ConfigError& error) {
            error.source_file = source_file;
            throw;
        }
    }();
    return read_configuration_files(document, files, true, source_file);
}

Layout layout_configuration(const Configuration& configuration) {
    if (configuration.tabs.empty()) {
        invalid("configuration", "at least one tab is required");
    }
    if (configuration.dock.reveal_duration_ms > max_dock_delay_ms ||
            configuration.dock.hide_duration_ms > max_dock_delay_ms) {
        invalid("dock", "movement durations must be from 0 through 5000 milliseconds");
    }
    if ((configuration.grid.columns &&
         (*configuration.grid.columns == 0 ||
          *configuration.grid.columns > max_grid_dimension)) ||
        (configuration.grid.rows &&
         (*configuration.grid.rows == 0 ||
          *configuration.grid.rows > max_grid_dimension))) {
        invalid("grid", "fixed dimensions must be from 1 to " +
                            std::to_string(max_grid_dimension));
    }
    if (configuration.grid.icon_size_dip &&
        (!std::isfinite(*configuration.grid.icon_size_dip) ||
         *configuration.grid.icon_size_dip <= 0 ||
         *configuration.grid.icon_size_dip > max_icon_size_dip)) {
        invalid("grid", "'icon_size_dip' must be finite, positive, and at most " +
                            std::to_string(static_cast<unsigned>(max_icon_size_dip)));
    }
    const auto gap = configuration.grid.icon_spacing_dip;
    if (!std::isfinite(gap) || gap < 0 || gap > max_icon_spacing_dip) {
        invalid("grid", std::format("'icon_spacing_dip' must be finite and from 0 through {}", max_icon_spacing_dip));
    }
    if (configuration.appearance.tooltip_delay_ms > max_tooltip_delay_ms) {
        invalid("appearance", "'tooltip_delay_ms' must be from 0 through " +
                              std::to_string(max_tooltip_delay_ms) + " milliseconds");
    }

    const bool row_major = configuration.grid.flow == Flow::row_major;
    const auto fixed_run = row_major ? configuration.grid.columns : configuration.grid.rows;
    const auto fixed_cross = row_major ? configuration.grid.rows : configuration.grid.columns;
    size_t max_cells = 1;
    for (const auto [index, tab] : configuration.tabs | std::views::enumerate) {
        max_cells = std::max(max_cells, cell_count(tab));
        if (max_cells > max_grid_dimension * max_grid_dimension) {
            invalid(std::format("tabs[{}]", index), "too many cells for the maximum " +
                        std::to_string(max_grid_dimension) + " by " +
                        std::to_string(max_grid_dimension) + " grid");
        }
    }

    size_t run_capacity = 1;
    if (fixed_run) {
        run_capacity = *fixed_run;
    } else if (fixed_cross) {
        const auto max_run = std::min(max_cells, max_grid_dimension);
        if (!all_tabs_fit(configuration, max_run, *fixed_cross)) {
            invalid("grid", "items or explicit breaks cannot fit within the fixed " +
                                string(row_major ? "row" : "column") +
                                " count and the maximum automatic dimension of " +
                                std::to_string(max_grid_dimension));
        }
        size_t lower = 1;
        size_t upper = max_run;
        while (lower < upper) {
            const auto middle = lower + (upper - lower) / 2;
            if (all_tabs_fit(configuration, middle, *fixed_cross)) {
                upper = middle;
            } else {
                lower = middle + 1;
            }
        }
        run_capacity = lower;
    } else {
        // Both-auto uses a stable six-column starting shape, without window sizing.
        run_capacity = row_major ? std::min<size_t>(6, max_cells)
                                 : max_cells / 6 + (max_cells % 6 != 0 ? 1 : 0);
    }
    if (run_capacity > max_grid_dimension) {
        invalid("grid", "automatic dimension exceeds " + std::to_string(max_grid_dimension));
    }

    Layout layout;
    layout.columns = configuration.grid.columns.value_or(1);
    layout.rows = configuration.grid.rows.value_or(1);
    layout.tabs.reserve(configuration.tabs.size());
    for (const auto [index, tab] : configuration.tabs | std::views::enumerate) {
        auto result = place_tab(tab, configuration.grid.flow, run_capacity,
                                fixed_cross.value_or(max_grid_dimension));
        if (result.overflow) {
            invalid(std::format("tabs[{}]", index), fixed_cross
                        ? "items exceed the fixed grid dimensions"
                        : "automatic dimension exceeds " + std::to_string(max_grid_dimension));
        }
        if (!configuration.grid.columns) {
            layout.columns = std::max(layout.columns, result.layout.used_columns);
        }
        if (!configuration.grid.rows) {
            layout.rows = std::max(layout.rows, result.layout.used_rows);
        }
        layout.tabs.push_back(std::move(result.layout));
    }
    return layout;
}

} // namespace launcher
