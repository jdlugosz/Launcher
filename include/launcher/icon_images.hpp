// Launcher (icons) - include/launcher/icon_images.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

// Part of module launcher.icons. See src/launcher.icons.ixx for prerequisites.

#pragma once

#include "launcher/windows_pch.hpp"

#ifdef __INTELLISENSE__
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "launcher/icon_source.hpp"
#endif

namespace launcher::inline icons {

// Physical pixels after resizing. Even a full square fits WIC's UINT byte count.
inline constexpr int max_icon_raster_side = 4096;
static_assert(4ULL * max_icon_raster_side * max_icon_raster_side <= 64ULL * 1024 * 1024);

struct IconGroupFrame final {
    UINT width;
    UINT height;
    UINT bits_per_pixel;
};

struct IconGroupInfo final {
    IconIndex index;
    std::variant<IconResourceId, std::wstring> resource;
    std::vector<IconGroupFrame> frames;
};

// Enumerates native icon groups in the same order used by IconIndex. Named
// groups are addressed by index. Listed frames have corresponding RT_ICON entries.
std::vector<IconGroupInfo> enumerate_icon_groups(const std::filesystem::path& path);

// The backing file selector reported by the Shell for a named stock icon.
[[nodiscard]] std::optional<IconSource> stock_icon_file_reference(StockIcon stock);

// Device-independent, fully decoded images at their final physical-pixel size.
// Direct2D bitmaps belong to the window's render target and are cached there.
// Entries are limited to 128 images / 32 MiB and invalidated by source-file
// size and timestamp. Raster and vector loaders share this size interface.
// Encoded images are bounded at 32 MiB; larger ordinary files use the Shell.
class IconImages final {
public:
    void initialize(IWICImagingFactory* factory);
    // Explicit files are opened at their exact path before decoding. Filesystem
    // errors throw ConfigError; invalid image data throws std::system_error.
    void load(const IconSource& source, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output, const std::filesystem::path& directory = {});
    // Returns the explicit file selector used by the Shell renderer, if that
    // artwork can be decoded at this size. Generated Shell images have no selector.
    [[nodiscard]] std::optional<IconSource> shell_file_reference(const ShellItemIcon& source, UINT size);
    void clear();

private:
    struct Entry final {
        IconSource source;
        UINT size;
        std::uint64_t modified;
        std::uint64_t file_size;
        std::uint64_t used;
        std::uint64_t bytes;
        Microsoft::WRL::ComPtr<IWICBitmapSource> image;
    };

    HRESULT convert(IWICBitmapSource* source, Microsoft::WRL::ComPtr<IWICBitmapSource>& output, bool allow_transparent = false);
    HRESULT resize(IWICBitmapSource* source, UINT size, double crop, Microsoft::WRL::ComPtr<IWICBitmapSource>& output);
    HRESULT file_image(const std::wstring& path, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output);
    HRESULT encoded_image(std::span<const BYTE> bytes, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output);
    HRESULT decode_image(IWICBitmapDecoder* decoder, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output);
    HRESULT shell_image(const ShellItemIcon& source, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output,
        bool prefer_app_svg, std::optional<IconSource>* reference = nullptr);
    HRESULT pe_resource_image(const PeResourceIcon& source, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output, bool svg_only = false);
    HRESULT group_image(const std::filesystem::path& path, const IconGroupSelector& selector, UINT size,
        Microsoft::WRL::ComPtr<IWICBitmapSource>& output, bool prefer_app_svg = false, std::optional<IconSource>* reference = nullptr);
    HRESULT stock_image(StockIcon stock, UINT size, Microsoft::WRL::ComPtr<IWICBitmapSource>& output);

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory_;
    std::vector<Entry> entries_;
    std::uint64_t clock_ = 0;
    std::uint64_t bytes_ = 0;
};

} // namespace launcher::icons
