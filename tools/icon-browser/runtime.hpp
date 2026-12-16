// Launcher (Icon Browser) - tools/icon-browser/runtime.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <optional>
#include <span>
#endif

#include "catalog.hpp"

namespace launcher::browser {

struct WindowPosition final {
    RECT normal;
    bool maximized;
};

struct RuntimeSettings final {
    std::vector<Source> sources;
    std::optional<WindowPosition> window;
    double gallery_size_dip = 40;
};

std::filesystem::path runtime_path();
RuntimeSettings read_runtime(const std::filesystem::path& file);
void write_runtime(const std::filesystem::path& file, std::span<const Source> sources,
    const std::optional<WindowPosition>& window, double gallery_size_dip);

} // namespace launcher::browser
