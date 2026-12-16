// Launcher (icons) - src/icon_images.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef __INTELLISENSE__
module;
#endif

#include "launcher/windows_pch.hpp"
#include <shlwapi.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
module launcher.icons;
import std;
import jmd.files;
#else
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "launcher/icons.hpp"
#include "launcher/jmd_files.hpp"
#endif

// These declarations are shared with ordinary translation units.
extern "C++" {
#include "launcher/config_error.hpp"
#include "file_access.hpp"
}

namespace launcher::inline icons {
namespace {

using Microsoft::WRL::ComPtr;
constexpr std::uint64_t cache_byte_limit = 32ULL * 1024 * 1024;
constexpr std::size_t image_byte_limit = 32 * 1024 * 1024;
constexpr std::size_t cache_entry_limit = 128;

// Prefer exact, then the nearest larger size; only upscale when all are smaller.
// For duplicate dimensions, prefer the higher color depth.
bool better_frame(UINT size, UINT depth, UINT best_size, UINT best_depth, UINT requested)
{
    if (best_size == 0) { return true; }
    if (size == best_size) { return depth > best_depth; }
    if ((size >= requested) != (best_size >= requested)) { return size >= requested; }
    return size >= requested ? size < best_size : size > best_size;
}

unsigned word(std::span<const BYTE> bytes, std::size_t offset)
{
    return bytes[offset] | (static_cast<unsigned>(bytes[offset + 1]) << 8);
}

struct ModuleCloser final {
    void operator()(HMODULE module) const { FreeLibrary(module); }
};
struct IconCloser final {
    void operator()(HICON icon) const { DestroyIcon(icon); }
};
using Module = std::unique_ptr<std::remove_pointer_t<HMODULE>, ModuleCloser>;
using Icon = std::unique_ptr<std::remove_pointer_t<HICON>, IconCloser>;

template<class Visitor>
struct GroupEnumeration final {
    Visitor& visit;
    int index = 0;
    std::exception_ptr failure{};
};

template<class Visitor>
BOOL CALLBACK visit_group(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR parameter) noexcept
{
    auto& state = *reinterpret_cast<GroupEnumeration<Visitor>*>(parameter);
    try {
        return state.visit(state.index++, name) ? TRUE : FALSE;
    } catch (...) {
        state.failure = std::current_exception();
        return FALSE;
    }
}

template<class Visitor>
DWORD visit_icon_groups(HMODULE module, Visitor visit)
{
    GroupEnumeration<Visitor> state{visit};
    const auto result = EnumResourceNamesW(module, RT_GROUP_ICON, visit_group<Visitor>, reinterpret_cast<LONG_PTR>(&state));
    const auto error = result ? ERROR_SUCCESS : GetLastError();
    if (state.failure) { std::rethrow_exception(state.failure); }
    return error;
}

HRSRC group_at_index(HMODULE module, int index)
{
    HRSRC result = nullptr;
    visit_icon_groups(module, [&](int current, LPCWSTR name) {
        if (current != index) { return true; }
        result = FindResourceW(module, name, RT_GROUP_ICON);
        return false;
    });
    return result;
}

template<class Visitor>
void visit_group_frames(HMODULE module, HRSRC group, Visitor visit)
{
    if (!group) { return; }
    const DWORD length = SizeofResource(module, group);
    const auto* data = static_cast<const BYTE*>(LockResource(LoadResource(module, group)));
    if (!data || length < 6) { return; }
    const std::span bytes(data, length);
    const unsigned count = word(bytes, 4);
    if (word(bytes, 0) != 0 || word(bytes, 2) != 1 || count == 0 || count > (length - 6) / 14) { return; }
    for (auto entry = 0uz; entry < count; ++entry) {
        const auto offset = 6 + entry * 14;
        const UINT width = bytes[offset] == 0 ? 256 : bytes[offset];
        const UINT height = bytes[offset + 1] == 0 ? 256 : bytes[offset + 1];
        const UINT depth = word(bytes, offset + 6);
        const auto resource = FindResourceW(module, MAKEINTRESOURCEW(word(bytes, offset + 12)), RT_ICON);
        if (resource) { visit(IconGroupFrame{width, height, depth}, resource); }
    }
}

struct ShellIconLocation final {
    std::filesystem::path file;
    int index = 0;
    bool ordinary_executable = false;
};

HRESULT shortcut_icon_location(const std::filesystem::path& path, ShellIconLocation& location)
{
    ComPtr<IShellLinkW> shortcut;
    ComPtr<IPersistFile> persistent;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(shortcut.GetAddressOf()));
    if (SUCCEEDED(result)) { result = shortcut.As(&persistent); }
    if (SUCCEEDED(result)) { result = persistent->Load(path.c_str(), STGM_READ); }
    if (FAILED(result)) { return result; }

    std::wstring file(32768, L'\0');
    result = shortcut->GetIconLocation(file.data(), static_cast<int>(file.size()), &location.index);
    if (FAILED(result)) { return result; }
    if (file.front() == L'\0') {
        result = shortcut->GetPath(file.data(), static_cast<int>(file.size()), nullptr, SLGP_RAWPATH);
        if (FAILED(result)) { return result; }
        if (_wcsicmp(std::filesystem::path(file.c_str()).extension().c_str(), L".exe") != 0) { return E_FAIL; }
        location.index = 0;
        location.ordinary_executable = true;
    }
    location.file = file.c_str();
    return S_OK;
}

HRESULT shell_icon_location(IShellItem* item, const ShellItemIcon& source, bool prefer_app_svg, ShellIconLocation& location)
{
    ComPtr<IExtractIconW> extractor;
    HRESULT result = item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(extractor.GetAddressOf()));
    if (FAILED(result)) { return result; }
    std::wstring file(32768, L'\0');
    UINT flags = 0;
    result = extractor->GetIconLocation(0, file.data(), static_cast<UINT>(file.size()), &location.index, &flags);
    if (FAILED(result)) { return result; }
    if (result != S_OK || ((flags & GIL_SIMULATEDOC) && !source.resource)) { return E_FAIL; }

    const auto& path = source.path;
    const auto extension = path.extension();
    const bool is_shortcut = _wcsicmp(extension.c_str(), L".lnk") == 0;
    if (flags & GIL_NOTFILENAME) {
        // Windows can return an opaque cache index for the executable itself.
        // Its application icon is the first native group.
        if (_wcsicmp(extension.c_str(), L".exe") == 0 && _wcsicmp(path.c_str(), file.c_str()) == 0) { location.index = 0; }
        else if (is_shortcut) { return shortcut_icon_location(path, location); }
        else { return E_FAIL; }
    }

    location.file = file.c_str();
    location.ordinary_executable = prefer_app_svg && location.file.is_absolute() &&
        _wcsicmp(location.file.extension().c_str(), L".exe") == 0;
    if (location.ordinary_executable && is_shortcut) {
        // A concrete EXE location alone does not distinguish a link's default
        // application icon from a deliberately selected custom icon group.
        ShellIconLocation shortcut;
        location.ordinary_executable = SUCCEEDED(shortcut_icon_location(path, shortcut)) && shortcut.ordinary_executable &&
            _wcsicmp(shortcut.file.c_str(), location.file.c_str()) == 0;
    }
    return location.file.empty() ? E_FAIL : S_OK;
}

SHSTOCKICONID stock_id(StockIcon stock)
{
    switch (stock) {
    case StockIcon::application: return SIID_APPLICATION;
    case StockIcon::folder: return SIID_FOLDER;
    case StockIcon::document: return SIID_DOCNOASSOC;
    case StockIcon::computer: return SIID_DESKTOPPC;
    case StockIcon::world: return SIID_WORLD;
    case StockIcon::find: return SIID_FIND;
    case StockIcon::shield: return SIID_SHIELD;
    case StockIcon::recycle: return SIID_RECYCLERFULL;
    case StockIcon::settings: return SIID_SETTINGS;
    case StockIcon::information: return SIID_INFO;
    case StockIcon::drive: return SIID_DRIVEFIXED;
    case StockIcon::network: return SIID_MYNETWORK;
    case StockIcon::audio: return SIID_AUDIOFILES;
    case StockIcon::image: return SIID_IMAGEFILES;
    case StockIcon::video: return SIID_VIDEOFILES;
    }
    return SIID_APPLICATION;
}

} // namespace

std::vector<IconGroupInfo> enumerate_icon_groups(const std::filesystem::path& path)
{
    const auto selected_path = file_access::require_exact_file(path);
    const Module module(LoadLibraryExW(selected_path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE));
    if (!module) {
        const auto error = GetLastError();
        throw std::system_error(static_cast<int>(error ? error : ERROR_GEN_FAILURE), std::system_category(), "Map icon groups");
    }
    std::vector<IconGroupInfo> result;
    const auto error = visit_icon_groups(module.get(), [&](int index, LPCWSTR name) {
        IconGroupInfo entry{IconIndex{index}, {}, {}};
        if (IS_INTRESOURCE(name)) {
            entry.resource = IconResourceId{static_cast<std::uint16_t>(reinterpret_cast<ULONG_PTR>(name))};
        } else {
            entry.resource = std::wstring(name);
        }
        const auto group = FindResourceW(module.get(), name, RT_GROUP_ICON);
        visit_group_frames(module.get(), group, [&](IconGroupFrame frame, HRSRC) { entry.frames.push_back(frame); });
        result.push_back(std::move(entry));
        return true;
    });
    if (error != ERROR_SUCCESS && error != ERROR_RESOURCE_TYPE_NOT_FOUND && error != ERROR_RESOURCE_DATA_NOT_FOUND) {
        throw std::system_error(static_cast<int>(error), std::system_category(), "Enumerate icon groups");
    }
    return result;
}

std::optional<IconSource> stock_icon_file_reference(StockIcon stock)
{
    SHSTOCKICONINFO information{};
    information.cbSize = sizeof(information);
    if (FAILED(SHGetStockIconInfo(stock_id(stock), SHGSI_ICONLOCATION, &information))) { return std::nullopt; }
    const std::filesystem::path path(information.szPath);
    if (!path.is_absolute()) { return std::nullopt; }
    if (_wcsicmp(path.extension().c_str(), L".ico") == 0) { return FileIcon{path}; }
    if (information.iIcon >= 0) { return IconGroup{path, IconIndex{information.iIcon}}; }
    if (information.iIcon < -65535) { return std::nullopt; }
    return IconGroup{path, IconResourceId{static_cast<std::uint16_t>(-information.iIcon)}};
}

void IconImages::initialize(IWICImagingFactory* factory)
{
    clear();
    factory_ = factory;
}

void IconImages::clear()
{
    entries_.clear();
    clock_ = 0;
    bytes_ = 0;
}

void IconImages::load(const IconSource& requested_source, UINT size, ComPtr<IWICBitmapSource>& output, const std::filesystem::path& directory)
{
    output.Reset();
    if (!factory_ || size == 0 || size > max_icon_raster_side) { throw jmd::hresult_error(E_INVALIDARG, "Icon image arguments"); }
    auto source = requested_source;
    const auto crop = icon_crop_position(source);
    if (!(crop >= 0 && crop <= 100)) { throw jmd::hresult_error(E_INVALIDARG, "Icon crop position"); }
    if (std::holds_alternative<TargetResourceIcon>(source)) {
        throw ConfigError("An icon resource selector requires a resolved Shell target.");
    }
    // Substitutions are complete before decoding. Prepared Shell items may name
    // virtual folders, so only explicit filesystem sources need a base directory.
    std::visit([&](auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (!std::is_same_v<T, StockIcon> && !std::is_same_v<T, ShellItemIcon> &&
                !std::is_same_v<T, TargetResourceIcon>) {
            resolve_icon_path(value.path, directory);
            value.path = file_access::require_exact_file(value.path);
        }
    }, source);
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    const auto* path = std::visit([](const auto& value) -> const std::filesystem::path* {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, StockIcon> || std::is_same_v<T, TargetResourceIcon>) { return nullptr; }
        else { return &value.path; }
    }, source);
    if (path) { GetFileAttributesExW(path->c_str(), GetFileExInfoStandard, &attributes); }
    const std::uint64_t modified = (static_cast<std::uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
        attributes.ftLastWriteTime.dwLowDateTime;
    const std::uint64_t file_size = (static_cast<std::uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
    for (auto& entry : entries_) {
        if (entry.source == source && entry.size == size &&
                entry.modified == modified && entry.file_size == file_size) {
            entry.used = ++clock_;
            output = entry.image;
            return;
        }
    }
    ComPtr<IWICBitmapSource> original;
    HRESULT loaded = E_INVALIDARG;
    if (const auto* stock = std::get_if<StockIcon>(&source)) {
        loaded = stock_image(*stock, size, original);
    } else if (const auto* file = std::get_if<FileIcon>(&source)) {
        const bool svg = _wcsicmp(file->path.extension().c_str(), L".svg") == 0;
        loaded = svg ? render_svg_image(factory_.Get(), file->path.wstring(), size, original)
            : file_size > image_byte_limit ? HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)
            : file_image(file->path.wstring(), size, original);
        if (SUCCEEDED(loaded) && svg) { loaded = convert(original.Get(), original); }
        if (FAILED(loaded) && !svg) { loaded = shell_image(ShellItemIcon{file->path}, size, original, false); }
    } else if (const auto* group = std::get_if<IconGroup>(&source)) {
        loaded = group_image(group->path, group->selector, size, original);
    } else if (const auto* resource = std::get_if<PeResourceIcon>(&source)) {
        loaded = pe_resource_image(*resource, size, original);
    } else if (const auto* item = std::get_if<ShellItemIcon>(&source)) {
        loaded = shell_image(*item, size, original, !item->resource);
        if (FAILED(loaded) && item->resource) { throw jmd::hresult_error(loaded, "Load resource from the Shell icon source"); }
    }
    if (FAILED(loaded)) { throw jmd::hresult_error(loaded, "Load icon image"); }
    const HRESULT result = resize(original.Get(), size, crop, output);
    if (FAILED(result)) { throw jmd::hresult_error(result, "Resize icon image"); }
    const UINT bytes = size * size * 4;
    if (bytes <= cache_byte_limit) {
        while (!entries_.empty() && (entries_.size() >= cache_entry_limit || bytes_ + bytes > cache_byte_limit)) {
            const auto oldest = std::min_element(entries_.begin(), entries_.end(),
                [](const auto& left, const auto& right) { return left.used < right.used; });
            bytes_ -= oldest->bytes;
            entries_.erase(oldest);
        }
        entries_.push_back({source, size, modified, file_size, ++clock_, bytes, output});
        bytes_ += bytes;
    }
}

HRESULT IconImages::convert(IWICBitmapSource* source, ComPtr<IWICBitmapSource>& output, bool allow_transparent)
{
    ComPtr<IWICFormatConverter> converter;
    HRESULT result = factory_->CreateFormatConverter(converter.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    ComPtr<IWICBitmap> copied;
    if (SUCCEEDED(result)) { result = factory_->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad, copied.GetAddressOf()); }
    if (FAILED(result)) { return result; }
    UINT width = 0;
    UINT height = 0;
    result = copied->GetSize(&width, &height);
    if (FAILED(result) || width == 0 || height == 0) { return FAILED(result) ? result : E_FAIL; }
    if (allow_transparent) { output = std::move(copied); return S_OK; }
    ComPtr<IWICBitmapLock> locked;
    result = copied->Lock(nullptr, WICBitmapLockRead, locked.GetAddressOf());
    if (FAILED(result)) { return result; }
    UINT stride = 0;
    UINT length = 0;
    BYTE* bytes = nullptr;
    result = locked->GetStride(&stride);
    if (SUCCEEDED(result)) { result = locked->GetDataPointer(&length, &bytes); }
    if (FAILED(result)) { return result; }
    // A decoder may pad each scanline, and omit padding after the last one.
    if (!bytes || width > stride / 4)  return E_FAIL;
    const UINT row_bytes = width * 4;
    const std::uint64_t preceding_rows = height - 1;
    if (preceding_rows * stride + row_bytes > length)  return E_FAIL;
    const std::span pixels(bytes, length);
    for (auto y = 0uz; y < height; ++y) {
        const auto row = pixels.subspan(y * stride, row_bytes);
        const auto alpha = row.subspan(3) | std::views::stride(4);
        if (std::ranges::any_of(alpha, [](BYTE a) { return a != 0; })) {
            output = copied;
            return S_OK;
        }
    }
    return E_FAIL;
}

HRESULT IconImages::resize(IWICBitmapSource* source, UINT size, double crop, ComPtr<IWICBitmapSource>& output)
{
    UINT width = 0;
    UINT height = 0;
    HRESULT result = source->GetSize(&width, &height);
    if (FAILED(result) || width == 0 || height == 0) { return FAILED(result) ? result : E_FAIL; }
    if (width == size && height == size) { output = source; return S_OK; }
    const UINT side = std::min(width, height);
    const bool cropped = width != height;
    const std::uint64_t long_side = std::max(width, height);
    const auto scaled = (long_side * size + side / 2) / side;
    if (!std::in_range<INT>(scaled)) { return E_INVALIDARG; }
    const auto scaled_long_side = static_cast<UINT>(scaled);
    ComPtr<IWICBitmapScaler> scaler;
    if (size != side) {
        result = factory_->CreateBitmapScaler(scaler.GetAddressOf());
        // Bilinear enlargement smooths tiny raster artwork without contrast
        // overshoot around hard edges. Cubic's negative lobes add visible halos.
        if (SUCCEEDED(result)) {
            const auto scaled_width = width > height ? scaled_long_side : size;
            const auto scaled_height = height > width ? scaled_long_side : size;
            result = scaler->Initialize(source, scaled_width, scaled_height,
                size > side ? WICBitmapInterpolationModeLinear : WICBitmapInterpolationModeFant);
        }
        if (FAILED(result)) { return result; }
        source = scaler.Get();
    }
    if (!cropped) { return convert(source, output); }

    // Clip the scaled image so the filter can sample across the crop boundary.
    const int start = std::lround((scaled_long_side - size) * crop / 100.0);
    const auto length = static_cast<INT>(size);
    const WICRect square{width > height ? start : 0, height > width ? start : 0, length, length};
    ComPtr<IWICBitmapClipper> clipper;
    result = factory_->CreateBitmapClipper(clipper.GetAddressOf());
    if (SUCCEEDED(result)) { result = clipper->Initialize(source, &square); }
    return SUCCEEDED(result) ? convert(clipper.Get(), output, true) : result;
}

HRESULT IconImages::file_image(const std::wstring& path, UINT size, ComPtr<IWICBitmapSource>& output)
{
    const auto bytes = file_access::read_exact_file(path, image_byte_limit);
    return encoded_image(std::span(reinterpret_cast<const BYTE*>(bytes.data()), bytes.size()), size, output);
}

HRESULT IconImages::encoded_image(std::span<const BYTE> bytes, UINT size, ComPtr<IWICBitmapSource>& output)
{
    if (bytes.size() > std::numeric_limits<UINT>::max()) { return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE); }
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!stream) { return E_OUTOFMEMORY; }
    ComPtr<IWICBitmapDecoder> decoder;
    const auto result = factory_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf());
    return SUCCEEDED(result) ? decode_image(decoder.Get(), size, output) : result;
}

HRESULT IconImages::decode_image(IWICBitmapDecoder* decoder, UINT size, ComPtr<IWICBitmapSource>& output)
{
    UINT frames = 0;
    const auto result = decoder->GetFrameCount(&frames);
    if (FAILED(result) || frames == 0) { return FAILED(result) ? result : E_FAIL; }
    UINT best_size = 0;
    UINT best_depth = 0;
    ComPtr<IWICBitmapFrameDecode> selected;
    for (UINT index = 0; index < frames; ++index) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        WICPixelFormatGUID format{};
        if (FAILED(decoder->GetFrame(index, frame.GetAddressOf())) || FAILED(frame->GetSize(&width, &height))) { continue; }
        UINT depth = 0;
        ComPtr<IWICComponentInfo> component;
        ComPtr<IWICPixelFormatInfo> information;
        if (SUCCEEDED(frame->GetPixelFormat(&format)) && SUCCEEDED(factory_->CreateComponentInfo(format, component.GetAddressOf())) &&
                SUCCEEDED(component.As(&information))) { information->GetBitsPerPixel(&depth); }
        const UINT candidate_size = std::min(width, height);
        if (better_frame(candidate_size, depth, best_size, best_depth, size)) {
            selected = frame;
            best_size = candidate_size;
            best_depth = depth;
        }
    }
    return selected ? convert(selected.Get(), output) : E_FAIL;
}

HRESULT IconImages::pe_resource_image(const PeResourceIcon& source, UINT size, ComPtr<IWICBitmapSource>& output, bool svg_only)
{
    const auto bytes = read_pe_resource(source);
    const bool svg = is_svg_image(bytes);
    if (!svg) { return svg_only ? E_FAIL : encoded_image(bytes, size, output); }
    ComPtr<IWICBitmapSource> rasterized;
    const auto result = render_svg_data(factory_.Get(),
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), size, rasterized);
    return SUCCEEDED(result) ? convert(rasterized.Get(), output) : result;
}

HRESULT IconImages::group_image(const std::filesystem::path& path, const IconGroupSelector& selector, UINT size,
    ComPtr<IWICBitmapSource>& output, bool prefer_app_svg, std::optional<IconSource>* reference)
{
    const auto selected_path = file_access::require_exact_file(path);
    const Module module(LoadLibraryExW(selected_path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE));
    if (!module) {
        const auto error = GetLastError();
        return HRESULT_FROM_WIN32(error ? error : ERROR_GEN_FAILURE);
    }
    HRSRC group = nullptr;
    bool first_group = false;
    if (const auto* id = std::get_if<IconResourceId>(&selector)) {
        group = FindResourceW(module.get(), MAKEINTRESOURCEW(id->value), RT_GROUP_ICON);
        first_group = prefer_app_svg && group && group_at_index(module.get(), 0) == group;
    } else {
        const auto index = std::get<IconIndex>(selector).value;
        if (index < 0) { return E_INVALIDARG; }
        group = group_at_index(module.get(), index);
        first_group = prefer_app_svg && index == 0;
    }
    if (first_group && FindResourceW(module.get(), L"APP_ICON", L"SVG")) {
        try {
            PeResourceIcon artwork{selected_path, u8"SVG", u8"APP_ICON", std::nullopt};
            if (SUCCEEDED(pe_resource_image(artwork, size, output, true))) {
                if (reference) { *reference = std::move(artwork); }
                return S_OK;
            }
        } catch (const ConfigError&) {
        } catch (const std::system_error&) {}
    }
    UINT best_size = 0;
    UINT best_depth = 0;
    UINT best_width = 0;
    UINT best_height = 0;
    HRSRC selected = nullptr;
    visit_group_frames(module.get(), group, [&](const IconGroupFrame& frame, HRSRC resource) {
        const UINT candidate_size = std::min(frame.width, frame.height);
        if (better_frame(candidate_size, frame.bits_per_pixel, best_size, best_depth, size)) {
            selected = resource;
            best_size = candidate_size;
            best_depth = frame.bits_per_pixel;
            best_width = frame.width;
            best_height = frame.height;
        }
    });
    if (!selected) { return E_FAIL; }
    const DWORD image_length = SizeofResource(module.get(), selected);
    auto* image_data = static_cast<BYTE*>(LockResource(LoadResource(module.get(), selected)));
    if (!image_data || image_length == 0) { return E_FAIL; }
    // Decode at the resource's native dimensions. Launcher performs the resizing;
    // no Shell-generated transparent canvas or fallback frame enters the cache.
    Icon icon(CreateIconFromResourceEx(image_data, image_length, TRUE, 0x00030000,
        static_cast<int>(best_width), static_cast<int>(best_height), LR_DEFAULTCOLOR));
    if (!icon) { return E_FAIL; }
    ComPtr<IWICBitmap> bitmap;
    HRESULT result = factory_->CreateBitmapFromHICON(icon.get(), bitmap.GetAddressOf());
    if (SUCCEEDED(result)) { result = convert(bitmap.Get(), output); }
    if (SUCCEEDED(result) && reference) { *reference = IconGroup{selected_path, selector}; }
    return result;
}

std::optional<IconSource> IconImages::shell_file_reference(const ShellItemIcon& source, UINT size)
{
    if (!factory_ || size == 0 || size > max_icon_raster_side) { return std::nullopt; }
    ComPtr<IWICBitmapSource> decoded;
    std::optional<IconSource> reference;
    try {
        if (FAILED(shell_image(source, size, decoded, !source.resource, &reference))) { return std::nullopt; }
    } catch (const ConfigError&) { return std::nullopt; }
    catch (const std::system_error&) { return std::nullopt; }
    return reference;
}

HRESULT IconImages::shell_image(const ShellItemIcon& source, UINT size, ComPtr<IWICBitmapSource>& output,
    bool prefer_app_svg, std::optional<IconSource>* reference)
{
    ComPtr<IShellItemImageFactory> item;
    HRESULT result = SHCreateItemFromParsingName(source.path.c_str(), nullptr, IID_PPV_ARGS(item.GetAddressOf()));
    if (FAILED(result)) { return result; }
    ComPtr<IShellItem> shell_item;
    ShellIconLocation location;
    result = item.As(&shell_item);
    if (SUCCEEDED(result)) { result = shell_icon_location(shell_item.Get(), source, prefer_app_svg, location); }
    if (reference && (FAILED(result) || !location.file.is_absolute())) { return E_FAIL; }
    if (source.resource) {
        if (FAILED(result)) { return result; }
        if (!location.file.is_absolute()) { return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME); }
        const auto& resource = *source.resource;
        PeResourceIcon artwork{location.file, resource.type, resource.name, resource.language, resource.crop};
        result = pe_resource_image(artwork, size, output);
        if (SUCCEEDED(result) && reference) { *reference = std::move(artwork); }
        return result;
    }
    if (SUCCEEDED(result)) {
        // Shell locations may be virtual or refer to an unavailable icon
        // resource. Preserve the ordinary Shell image fallback in that case.
        try {
            if (_wcsicmp(location.file.extension().c_str(), L".ico") == 0) {
                if (SUCCEEDED(file_image(location.file.wstring(), size, output))) {
                    if (reference) { *reference = FileIcon{location.file}; }
                    return S_OK;
                }
            } else if (location.index >= -65535) {
                const auto selector = location.index < 0
                    ? IconGroupSelector{IconResourceId{static_cast<std::uint16_t>(-location.index)}}
                    : IconGroupSelector{IconIndex{location.index}};
                if (SUCCEEDED(group_image(location.file, selector, size, output,
                        prefer_app_svg && location.ordinary_executable && location.file.is_absolute(), reference))) { return S_OK; }
            }
        } catch (const ConfigError&) {}
    }
    if (reference) { return E_FAIL; }
    HBITMAP bitmap = nullptr;
    result = item->GetImage(SIZE{static_cast<LONG>(size), static_cast<LONG>(size)},
        static_cast<SIIGBF>(SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK), &bitmap);
    if (FAILED(result)) { return result; }
    ComPtr<IWICBitmap> image;
    result = factory_->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUseAlpha, image.GetAddressOf());
    if (SUCCEEDED(result)) { result = convert(image.Get(), output); }
    DeleteObject(bitmap);
    return result;
}

HRESULT IconImages::stock_image(StockIcon stock, UINT size, ComPtr<IWICBitmapSource>& output)
{
    SHSTOCKICONINFO information{};
    information.cbSize = sizeof(information);
    HRESULT result = SHGetStockIconInfo(stock_id(stock), SHGSI_ICONLOCATION, &information);
    HICON extracted = nullptr;
    if (SUCCEEDED(result)) {
        result = SHDefExtractIconW(information.szPath, information.iIcon, 0, &extracted, nullptr, size);
        if (result != S_OK || !extracted) { result = E_FAIL; }
    }
    Icon icon(extracted);
    if (FAILED(result)) {
        information = {};
        information.cbSize = sizeof(information);
        result = SHGetStockIconInfo(stock_id(stock), SHGSI_ICON | SHGSI_LARGEICON, &information);
        icon.reset(information.hIcon);
    }
    if (FAILED(result) || !icon) { return FAILED(result) ? result : E_FAIL; }
    ComPtr<IWICBitmap> image;
    result = factory_->CreateBitmapFromHICON(icon.get(), image.GetAddressOf());
    return SUCCEEDED(result) ? convert(image.Get(), output) : result;
}

} // namespace launcher::icons
