// Launcher - src/config_text.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "launcher/config_text.hpp"
#include "launcher/config.hpp"
#include "launcher/file_lookup.hpp"

#include <ranges>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace launcher {

using std::size_t;
using std::string_view;
using std::u8string;
using std::u8string_view;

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
        std::ostringstream message;
        message << "Invalid TOML: " << error;
        ConfigError diagnostic(message.str());
        diagnostic.source_line = error.source().begin.line;
        diagnostic.source_column = error.source().begin.column;
        throw diagnostic;
    }
}

} // namespace launcher
