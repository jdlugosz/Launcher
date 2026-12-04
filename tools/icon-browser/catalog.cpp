// Launcher (Icon Browser) - tools/icon-browser/catalog.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "catalog.hpp"
#include "../drop-target/entry.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
import launcher.icons;
#else
#include "launcher/icons.hpp"
#endif

#include <algorithm>
#include <format>
#include <iterator>
#include <limits>
#include <system_error>
#include <type_traits>

namespace launcher::browser {
namespace {

using Microsoft::WRL::ComPtr;
using std::filesystem::path;

enum class FileKind { image, module, other };

FileKind file_kind(const path& file)
{
    const auto extension = file.extension().wstring();
    for (const auto* value : {L".ico", L".svg", L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tiff", L".tif"}) {
        if (_wcsicmp(extension.c_str(), value) == 0) { return FileKind::image; }
    }
    for (const auto* value : {L".exe", L".dll", L".mun", L".mui", L".icl", L".cpl", L".ocx"}) {
        if (_wcsicmp(extension.c_str(), value) == 0) { return FileKind::module; }
    }
    return FileKind::other;
}

std::wstring wide(const std::string& text)
{
    if (text.empty()) { return {}; }
    const auto length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (size == 0) { throw std::system_error(GetLastError(), std::system_category(), "Read UTF-8"); }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), size);
    return result;
}

std::wstring selector(const ResourceIdentifier& value)
{
    if (const auto* id = std::get_if<std::uint16_t>(&value)) { return std::to_wstring(*id); }
    return drop::quoted_value(wide(std::get<std::string>(value)), false);
}

std::wstring portable_shell_path(const path& file)
{
    const auto& absolute = file.native();
    for (const auto* variable : {L"ProgramFiles", L"ProgramFiles(x86)", L"SystemRoot"}) {
        wchar_t root[MAX_PATH]{};
        const auto size = GetEnvironmentVariableW(variable, root, MAX_PATH);
        if (size == 0 || size >= MAX_PATH || absolute.size() <= size || absolute[size] != L'\\' ||
            _wcsnicmp(absolute.c_str(), root, size) != 0) { continue; }
        const auto tail = absolute.substr(size);
        if (tail.find_first_of(L"$%") == tail.npos) { return L"%" + std::wstring(variable) + L"%" + tail; }
    }
    return {};
}

IconRecord file_record(const path& file, std::wstring config_path = {})
{
    return {FileIcon{file}, file.filename().wstring(), file.wstring(), L"", std::move(config_path)};
}

void append_images(std::vector<IconRecord>& records, const path& folder, const std::wstring& prefix = {})
{
    std::vector<IconRecord> files;
    std::error_code error;
    std::filesystem::directory_iterator entries(folder, std::filesystem::directory_options::skip_permission_denied, error);
    for (const std::filesystem::directory_iterator end; entries != end && !error; entries.increment(error)) {
        std::error_code item_error;
        if (entries->is_regular_file(item_error) && file_kind(entries->path()) == FileKind::image) {
            // Retain a portable spelling for ordinary bundled names. Other names
            // use the exact path and Launcher Drop's escaping for literal paths.
            const auto name = entries->path().filename().wstring();
            files.push_back(file_record(entries->path(), prefix.empty() || name.find_first_of(L"$%") != name.npos
                ? std::wstring{} : prefix + L"\\" + name));
        }
    }
    std::ranges::sort(files, {}, &IconRecord::label);
    records.insert(records.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));
}

void append_svg_resource(std::vector<IconRecord>& records, const path& module, const char* name, std::wstring config_path = {})
{
    const PeResourceIcon source{module, std::string("SVG"), std::string(name), std::nullopt};
    try {
        if (icons::is_svg_image(icons::read_pe_resource(source))) {
            records.push_back({source, wide(name), module.wstring(), L"Embedded SVG", std::move(config_path)});
        }
    } catch (const std::runtime_error&) {
        // A bundled or opened executable can omit this resource.
    }
}

std::wstring dimensions(unsigned width, unsigned height)
{
    return std::to_wstring(width) + L" × " + std::to_wstring(height) + L" px";
}

unsigned largest_frame(const std::vector<icons::IconGroupFrame>& frames)
{
    unsigned largest = 0;
    for (const auto& frame : frames) { largest = std::max(largest, std::min(frame.width, frame.height)); }
    return largest;
}

unsigned largest_group_frame(const IconGroup& icon)
{
    const auto groups = icons::enumerate_icon_groups(icon.path);
    const auto group = std::ranges::find_if(groups, [&icon](const auto& entry) {
        if (const auto* index = std::get_if<IconIndex>(&icon.selector)) { return entry.index == *index; }
        const auto* id = std::get_if<IconResourceId>(&entry.resource);
        return id && *id == std::get<IconResourceId>(icon.selector);
    });
    return group == groups.end() ? 0 : largest_frame(group->frames);
}

IconInspection inspect_bitmap(IWICBitmapDecoder* decoder, std::wstring details, bool show_frames)
{
    IconInspection result{std::move(details)};
    UINT count = 0;
    if (FAILED(decoder->GetFrameCount(&count))) { return result; }
    const UINT listed_frames = show_frames ? 24 : 1;
    for (UINT index = 0; index < count; ++index) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        if (SUCCEEDED(decoder->GetFrame(index, frame.GetAddressOf())) && SUCCEEDED(frame->GetSize(&width, &height))) {
            result.largest_raster_pixels = std::max(result.largest_raster_pixels, std::min(width, height));
            if (index < listed_frames) { result.details += L"\r\n" + dimensions(width, height); }
        }
    }
    return result;
}

void append_groups(std::vector<IconRecord>& records, const path& module, const std::wstring& config_path)
{
    for (const auto& group : icons::enumerate_icon_groups(module)) {
        if (group.frames.empty()) { continue; }
        auto label = L"#" + std::to_wstring(group.index.value);
        auto metadata = L"Icon group index " + std::to_wstring(group.index.value);
        IconGroupSelector address = group.index;
        if (const auto* id = std::get_if<IconResourceId>(&group.resource)) {
            label = L"ID " + std::to_wstring(id->value);
            metadata += L"  ·  Resource " + std::to_wstring(id->value);
            address = *id;
        } else {
            label = std::get<std::wstring>(group.resource);
        }
        for (const auto& frame : group.frames) {
            metadata += L"\r\n" + dimensions(frame.width, frame.height) + L"  ·  " + std::to_wstring(frame.bits_per_pixel) + L" bpp";
        }
        records.push_back({IconGroup{module, address}, std::move(label), module.wstring(), std::move(metadata), config_path,
            largest_frame(group.frames)});
    }
}

} // namespace

struct Catalog::State final {
    explicit State(path folder) : package(std::move(folder))
    {
        const HRESULT result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.GetAddressOf()));
        if (FAILED(result)) { throw std::system_error(result, std::system_category(), "Initialize image decoder"); }
        images.initialize(factory.Get());
    }

    path package;
    ComPtr<IWICImagingFactory> factory;
    icons::IconImages images;
};

Catalog::Catalog(path package) : state_(std::make_unique<State>(std::move(package))) {}
Catalog::~Catalog() = default;

std::vector<Source> Catalog::built_in_sources() const
{
    std::vector<Source> result{{L"Launcher stock", SourceKind::stock_collection, {}, {}}};
    wchar_t system[MAX_PATH]{};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (size > 0 && size < MAX_PATH) {
        for (const auto* file : {L"imageres.dll", L"shell32.dll"}) {
            result.push_back({file, SourceKind::file, path(system) / file, std::wstring(L"%SystemRoot%\\System32\\") + file});
        }
    }
    return result;
}

std::vector<IconRecord> Catalog::icons_in(const Source& source) const
{
    std::vector<IconRecord> result;
    switch (source.kind) {
    case SourceKind::stock_collection:
        append_svg_resource(result, state_->package / L"Launcher.exe", "LAUNCHER_GUIDE", L"$SELF");
        append_svg_resource(result, state_->package / L"Launcher.exe", "GUIDE_PAGE", L"$SELF");
        append_svg_resource(result, state_->package / L"Launcher.exe", "FOLDER_SETTINGS", L"$SELF");
        append_svg_resource(result, state_->package / L"LauncherDrop.exe", "APP_ICON", L"$EXE\\LauncherDrop.exe");
        append_svg_resource(result, state_->package / L"LauncherSvgExtractor.exe", "APP_ICON", L"$EXE\\LauncherSvgExtractor.exe");
        append_svg_resource(result, state_->package / L"LauncherIconBrowser.exe", "APP_ICON", L"$EXE\\LauncherIconBrowser.exe");
        append_images(result, state_->package / L"resources", L"$EXE\\resources");
        append_images(result, state_->package / L"examples" / L"Icons", L"$EXE\\examples\\Icons");
        for (const auto name : icons::stock_icon_names) {
            result.push_back({*icons::stock_icon_named(name), std::wstring(name.begin(), name.end()), L"Windows stock icons", L"Named stock icon", {}});
        }
        break;
    case SourceKind::directory:
        append_images(result, source.location);
        break;
    case SourceKind::file:
        if (file_kind(source.location) == FileKind::module) {
            append_svg_resource(result, source.location, "APP_ICON", source.config_path);
            append_groups(result, source.location, source.config_path);
            if (result.empty() && !source.config_path.empty()) {
                // Recent Windows installations can store the icon groups in a
                // companion SystemResources file. Emit the file actually read.
                const auto name = source.location.filename().wstring() + L".mun";
                const auto module = source.location.parent_path().parent_path() / L"SystemResources" / name;
                std::error_code error;
                if (std::filesystem::is_regular_file(module, error)) {
                    append_groups(result, module, L"%SystemRoot%\\SystemResources\\" + name);
                }
            }
        } else {
            result.push_back(file_record(source.location));
        }
        break;
    case SourceKind::shell_item: {
        const ShellItemIcon item{source.location};
        IconRecord record{item, source.label, source.location.wstring(), L"Windows Shell preview", {}};
        if (auto reference = state_->images.shell_file_reference(item, 32)) {
            record.image = std::move(*reference);
            record.metadata = L"Windows Shell icon source";
            std::visit([&record](const auto& icon) {
                using T = std::decay_t<decltype(icon)>;
                if constexpr (std::is_same_v<T, FileIcon> || std::is_same_v<T, IconGroup> || std::is_same_v<T, PeResourceIcon>) {
                    record.origin += L"\r\n" + icon.path.wstring();
                    record.config_path = portable_shell_path(icon.path);
                }
                if constexpr (std::is_same_v<T, IconGroup>) {
                    if (const auto* id = std::get_if<IconResourceId>(&icon.selector)) {
                        record.metadata += L"\r\nResource ID " + std::to_wstring(id->value);
                    } else {
                        record.metadata += L"\r\nIcon group index " + std::to_wstring(std::get<IconIndex>(icon.selector).value);
                    }
                } else if constexpr (std::is_same_v<T, PeResourceIcon>) {
                    record.metadata += L"\r\nResource " + selector(icon.type) + L" / " + selector(icon.name);
                }
            }, record.image);
        }
        result.push_back(std::move(record));
        break;
    }
    }
    return result;
}

IconInspection Catalog::inspect(const IconRecord& icon) const
{
    if (const auto* file = std::get_if<FileIcon>(&icon.image)) {
        const auto extension = file->path.extension().wstring();
        if (_wcsicmp(extension.c_str(), L".svg") == 0) { return {L"SVG image", 0, true}; }
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(state_->factory->CreateDecoderFromFilename(file->path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf()))) { return {L"File icon"}; }
        const bool ico = _wcsicmp(extension.c_str(), L".ico") == 0;
        return inspect_bitmap(decoder.Get(), ico ? L"ICO frames" : L"Image file", ico);
    }

    IconInspection result{icon.metadata, icon.largest_raster_pixels};
    try {
        if (const auto* resource = std::get_if<PeResourceIcon>(&icon.image)) {
            auto bytes = icons::read_pe_resource(*resource);
            if (icons::is_svg_image(bytes)) { result.vector = true; }
            else if (bytes.size() <= std::numeric_limits<DWORD>::max()) {
                ComPtr<IWICStream> stream;
                ComPtr<IWICBitmapDecoder> decoder;
                if (SUCCEEDED(state_->factory->CreateStream(stream.GetAddressOf())) &&
                    SUCCEEDED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))) &&
                    SUCCEEDED(state_->factory->CreateDecoderFromStream(stream.Get(), nullptr,
                        WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf()))) {
                    return inspect_bitmap(decoder.Get(), std::move(result.details), false);
                }
            }
        } else if (const auto* group = std::get_if<IconGroup>(&icon.image); group && !result.largest_raster_pixels) {
            result.largest_raster_pixels = largest_group_frame(*group);
        } else if (const auto* stock = std::get_if<StockIcon>(&icon.image)) {
            if (const auto reference = icons::stock_icon_file_reference(*stock)) {
                result.largest_raster_pixels = inspect(IconRecord{*reference}).largest_raster_pixels;
            }
        }
    } catch (const std::runtime_error&) {
        // Some Shell artwork does not expose readable source dimensions.
    }
    return result;
}

std::wstring Catalog::assignment(const IconRecord& icon) const
{
    return std::visit([&icon](const auto& source) -> std::wstring {
        using T = std::decay_t<decltype(source)>;
        if constexpr (std::is_same_v<T, StockIcon>) {
            const auto name = icons::stock_icon_names.at(static_cast<std::size_t>(source));
            return L"icon = { stock = '" + std::wstring(name.begin(), name.end()) + L"' }";
        } else if constexpr (std::is_same_v<T, FileIcon> || std::is_same_v<T, IconGroup> || std::is_same_v<T, PeResourceIcon>) {
            auto result = L"icon = { file = " + (icon.config_path.empty()
                ? drop::quoted_value(source.path.wstring(), true) : drop::quoted_value(icon.config_path, false));
            if constexpr (std::is_same_v<T, IconGroup>) {
                if (const auto* id = std::get_if<IconResourceId>(&source.selector)) { result += L", id = " + std::to_wstring(id->value); }
                else { result += L", index = " + std::to_wstring(std::get<IconIndex>(source.selector).value); }
            } else if constexpr (std::is_same_v<T, PeResourceIcon>) {
                result += L", type = " + selector(source.type);
                result += std::holds_alternative<std::uint16_t>(source.name) ? L", id = " : L", name = ";
                result += selector(source.name);
                if (source.language) { result += L", language = " + std::to_wstring(*source.language); }
            }
            if (source.crop != centered_icon_crop) { result += std::format(L", crop = {}", source.crop); }
            return result + L" }";
        } else {
            return {};
        }
    }, icon.image);
}

ComPtr<IWICBitmapSource> Catalog::render(const IconRecord& icon, unsigned pixels)
{
    ComPtr<IWICBitmapSource> image;
    state_->images.load(icon.image, pixels, image);
    return image;
}

void Catalog::clear_image_cache()
{
    state_->images.clear();
}

} // namespace launcher::browser
