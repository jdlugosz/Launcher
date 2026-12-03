// Launcher (Icon Browser) - tools/icon-browser/runtime.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "runtime.hpp"

#include "../drop-target/entry.hpp"

#include <toml++/toml.hpp>

#include <cmath>
#include <fstream>
#include <limits>

namespace launcher::browser {
namespace {

using std::filesystem::path;

constexpr std::pair<SourceKind, std::string_view> source_kinds[] = {
    {SourceKind::file, "file"}, {SourceKind::directory, "directory"}, {SourceKind::shell_item, "shell"}
};

std::string utf8(const path& text)
{
    const auto bytes = text.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

path from_utf8(std::string_view text)
{
    return path(std::u8string(text.begin(), text.end()));
}

std::optional<Source> read_source(const toml::node& entry)
{
    const auto* table = entry.as_table();
    if (!table) { return std::nullopt; }
    const auto kind = (*table)["kind"].value_or(std::string_view{});
    const auto label = (*table)["label"].value_or(std::string_view{});
    const auto address = (*table)["location"].value_or(std::string_view{});
    if (label.empty() || address.empty() || label.contains('\0') || address.contains('\0')) { return std::nullopt; }
    auto location = from_utf8(address);
    for (const auto& [source_kind, name] : source_kinds) {
        if (kind == name && (source_kind == SourceKind::shell_item || location.is_absolute())) {
            return Source{from_utf8(label).wstring(), source_kind, std::move(location), {}};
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

} // namespace

path runtime_path()
{
    PWSTR folder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &folder);
    const drop::TaskString owned(folder);
    if (FAILED(result) || !owned) { throw std::runtime_error("Cannot locate local AppData."); }
    return path(owned.get()) / L"Długosz" / L"Launcher" / L"IconBrowser.runtime.toml";
}

RuntimeSettings read_runtime(const path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        if (!std::filesystem::exists(file)) { return {}; }
        throw std::runtime_error("Cannot read the Icon Browser runtime file.");
    }
    const auto document = toml::parse(input);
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
                entries.push_back(toml::table{{"kind", name}, {"label", utf8(source.label)}, {"location", utf8(source.location)}});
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
