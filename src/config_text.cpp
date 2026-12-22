// Launcher - src/config_text.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#else
#include <algorithm>
#include <format>
#include <ranges>
#include <stdexcept>
#include <utility>
#endif

#include "launcher/config_text.hpp"
#include "launcher/config.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/toml_encoding.hpp"

namespace launcher {

using std::size_t;
using std::string_view;
using std::u8string;
using std::u8string_view;

ConfigError error_at(const toml::source_region& source, string_view context, string_view reason) {
    const auto [line, column] = source.begin;
    std::string message = std::format("{}: {} (line {}, column {}", context, reason, line, column);
    if (source.path && !source.path->empty()) {
        message += std::format(" in '{}'", *source.path);
    }
    message += ')';
    ConfigError error(message);
    error.source_line = line;
    error.source_column = column;
    return error;
}

void check_keys(const toml::table& table, std::initializer_list<string_view> allowed, string_view context) {
    for (const auto& [key, value] : table) {
        if (std::ranges::find(allowed, key.str()) == allowed.end()) {
            throw error_at(key.source(), context, "unknown setting");
        }
    }
}

namespace {

bool is_stop_directive(u8string_view line, bool first_line) {
    if (first_line && line.starts_with(u8"\uFEFF")) { line.remove_prefix(3); }
    return line.starts_with(u8"%STOP") && (line.size() == 5 ||
        line[5] == u8' ' || line[5] == u8'\t' || line[5] == u8'\r');
}

} // namespace

config_text_builder::config_text_builder(const std::filesystem::path& filename, const FileLookup& files) {
    auto loaded = files.read_text(filename, FileLookupMode::exact_path);
    source_name_ = loaded.source.source_name();
    append(std::move(loaded.text));
}

config_text_builder config_text_builder::from_text(string_view source, string_view source_name) {
    return from_text(u8string(source.begin(), source.end()), u8string(source_name.begin(), source_name.end()));
}

config_text_builder config_text_builder::from_text(u8string source, u8string_view source_name) {
    config_text_builder builder;
    builder.source_name_ = source_name;
    builder.append(std::move(source));
    return builder;
}

void config_text_builder::append(u8string source) {
    size_t start = 0;
    // Preprocessing is independent of TOML strings, comments and containers.
    for (const auto line_range : source | std::views::split(u8'\n')) {
        const u8string_view line(line_range);
        if (is_stop_directive(line, start == 0)) {
            source.resize(start);
            break;
        }
        start += line.size() + 1;
    }
    pieces_.push_back(std::move(source));
}

u8string config_text_builder::build() {
    if (pieces_.size() == 1) {
        return std::move(pieces_.front());
    }
    size_t length = 0;
    for (const auto& piece : pieces_) {
        length += piece.size();
    }
    u8string result;
    result.reserve(length);
    for (const auto& piece : pieces_) { result.append(piece); }
    return result;
}

toml::table config_text_builder::parse() {
    const auto source = build();
    try {
        return toml::parse(std::u8string_view(source), jmd::operator+(source_name_));
    } catch (const toml::parse_error& error) {
        // toml++ can include the offending token in its description.
        const auto& region = error.source();
        if (const auto fault = locate_encoding_error(source, region.begin)) {
            ConfigError diagnostic(fault->message(jmd::operator+(source_name_)));
            diagnostic.source_line = fault->position.line;
            diagnostic.source_column = fault->position.column;
            throw diagnostic;
        }
        throw error_at(region, "Invalid TOML", "check syntax");
    }
}

} // namespace launcher
