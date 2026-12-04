// Launcher (Icon Browser) - tools/icon-browser/catalog.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
import launcher.icon_source;
#else
#include "launcher/icon_source.hpp"
#endif

#include <memory>
#include <vector>

namespace launcher::browser {

enum class SourceKind { stock_collection, directory, file, shell_item };

struct Source final {
    std::wstring label;
    SourceKind kind;
    std::filesystem::path location;
    // Built-in references may intentionally contain Launcher's $EXE or $SELF macros.
    std::wstring config_path;
};

struct IconRecord final {
    IconSource image;
    std::wstring label;
    std::wstring origin;
    std::wstring metadata;
    std::wstring config_path;
    unsigned largest_raster_pixels = 0;
};

struct IconInspection final {
    std::wstring details;
    unsigned largest_raster_pixels = 0;
    bool vector = false;
};

class Catalog final {
public:
    explicit Catalog(std::filesystem::path package);
    ~Catalog();

    [[nodiscard]] std::vector<Source> built_in_sources() const;
    [[nodiscard]] std::vector<IconRecord> icons_in(const Source& source) const;
    [[nodiscard]] IconInspection inspect(const IconRecord& icon) const;
    [[nodiscard]] std::wstring assignment(const IconRecord& icon) const;
    [[nodiscard]] Microsoft::WRL::ComPtr<IWICBitmapSource> render(const IconRecord& icon, unsigned pixels);
    void clear_image_cache();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace launcher::browser
