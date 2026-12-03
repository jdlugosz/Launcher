#pragma once

#include "catalog.hpp"

#include <optional>
#include <span>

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
