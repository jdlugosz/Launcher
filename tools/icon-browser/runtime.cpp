// Launcher (Icon Browser) - tools/icon-browser/runtime.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#else
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#endif

#include "runtime.hpp"
#include "launcher/jmd_files.hpp"
#include "launcher/toml_encoding.hpp"

namespace launcher::browser {
namespace {

using std::filesystem::path;

constexpr std::pair<SourceKind, std::u8string_view> source_kinds[] = {
    {SourceKind::file, u8"file"}, {SourceKind::directory, u8"directory"}, {SourceKind::shell_item, u8"shell"}
};

std::optional<Source> read_source(const toml::node& entry)
{
    const auto* table = entry.as_table();
    if (!table) { return std::nullopt; }
    const auto kind = (*table)["kind"].value_or(std::u8string_view{});
    const auto label = (*table)["label"].value_or(std::u8string_view{});
    const auto address = (*table)["location"].value_or(std::u8string_view{});
    if (label.empty() || address.empty() || label.contains(u8'\0') || address.contains(u8'\0')) { return std::nullopt; }
    path location(address);
    for (const auto& [source_kind, name] : source_kinds) {
        if (kind == name && (source_kind == SourceKind::shell_item || location.is_absolute())) {
            return Source{jmd::cvt_UTF16{}(label), source_kind, std::move(location), {}};
        }
    }
    return std::nullopt;
}

std::optional<WindowPosition> read_position(const toml::table& document)
{
    const auto window = document["window"];
    const auto left = window["left"].value<LONG>();
    const auto top = window["top"].value<LONG>();
    const auto right = window["right"].value<LONG>();
    const auto bottom = window["bottom"].value<LONG>();
    if (!left || !top || !right || !bottom) { return std::nullopt; }
    const auto width = static_cast<long long>(*right) - *left;
    const auto height = static_cast<long long>(*bottom) - *top;
    if (width <= 0 || height <= 0 || width > std::numeric_limits<LONG>::max() || height > std::numeric_limits<LONG>::max()) {
        return std::nullopt;
    }
    return WindowPosition{{*left, *top, *right, *bottom}, window["maximized"].value_or(false)};
}

toml::table parse_runtime(std::u8string_view text) try
{
    return toml::parse(text);
} catch (const toml::parse_error& error) {
    const auto position = error.source().begin;
    if (const auto fault = locate_encoding_error(text, position))  throw std::runtime_error(fault->message());
    throw std::runtime_error(std::format("Invalid TOML at line {}, column {}. Check syntax.",
        position.line, position.column));
}

} // namespace

path runtime_path()
{
    return jmd::known_folder(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY) / LR"(Długosz\Launcher\IconBrowser.runtime.toml)";
}

RuntimeSettings read_runtime(const path& file)
{
    const auto text = jmd::TextSource::from_file(file).try_load();
    if (!text) { return {}; }
    const auto document = parse_runtime(*text);
    RuntimeSettings settings;
    const auto zoom = document["gallery_size_dip"].value_or(settings.gallery_size_dip);
    if (std::isfinite(zoom) && zoom > 0) { settings.gallery_size_dip = zoom; }
    settings.window = read_position(document);
    if (const auto* entries = document["sources"].as_array()) {
        for (const auto& entry : *entries) {
            if (auto source = read_source(entry)) { settings.sources.push_back(std::move(*source)); }
        }
    }
    return settings;
}

void write_runtime(const path& file, std::span<const Source> sources,
    const std::optional<WindowPosition>& window, double gallery_size_dip)
{
    toml::array entries;
    for (const auto& source : sources) {
        for (const auto& [kind, name] : source_kinds) {
            if (source.kind == kind) {
                entries.push_back(toml::table{{"kind", name}, {"label", jmd::cvt_UTF8{}(source.label)}, {"location", source.location.u8string()}});
                break;
            }
        }
    }
    toml::table document{{"gallery_size_dip", gallery_size_dip}, {"sources", std::move(entries)}};
    if (window) {
        const auto& [normal, maximized] = *window;
        document.insert("window", toml::table{{"left", normal.left}, {"top", normal.top},
            {"right", normal.right}, {"bottom", normal.bottom}, {"maximized", maximized}});
    }

    const auto directory = file.parent_path();
    std::filesystem::create_directories(directory);
    struct StagingFile final {
        wchar_t name[MAX_PATH]{};
        ~StagingFile() { if (*name) { DeleteFileW(name); } }
    } staged;
    if (!GetTempFileNameW(directory.c_str(), L"IBR", 0, staged.name)) {
        throw std::runtime_error("Cannot stage the Icon Browser runtime file.");
    }
    std::ofstream output(staged.name, std::ios::binary);
    output << toml::toml_formatter{document} << '\n';
    output.close();
    if (!output || !MoveFileExW(staged.name, file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::runtime_error("Cannot save the Icon Browser runtime file.");
    }
    staged.name[0] = L'\0';
}

} // namespace launcher::browser
