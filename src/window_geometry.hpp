// Launcher - src/window_geometry.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

#ifdef __INTELLISENSE__
#include <algorithm>
#include <array>
#include <cassert>
#include <climits>
#endif

#include "launcher/dock.hpp"

namespace launcher::app {

// The side wall connects a page edge to the same edge on its back face.
inline std::array<D2D1_POINT_2F, 4> prism_wall(D2D1_POINT_2F a, D2D1_POINT_2F b,
    D2D1_POINT_2F extrusion) noexcept
{
    return {a, b, D2D1::Point2F(b.x + extrusion.x, b.y + extrusion.y),
        D2D1::Point2F(a.x + extrusion.x, a.y + extrusion.y)};
}

inline bool contains(D2D1_RECT_F rectangle, D2D1_POINT_2F point) noexcept
{
    return point.x >= rectangle.left && point.x < rectangle.right &&
        point.y >= rectangle.top && point.y < rectangle.bottom;
}

inline int pixels(float dip, UINT dpi) noexcept
{
    return static_cast<int>(dip * static_cast<float>(dpi) / 96.0F + 0.5F);
}

inline launcher::PixelRect pixel_rect(RECT rectangle) noexcept
{
    return {rectangle.left, rectangle.top, rectangle.right, rectangle.bottom};
}

// WIC and Direct2D need a nonempty unsigned size. The content and the
// combined border each fit in int, but their sum may need the extra bit.
inline D2D1_SIZE_U bitmap_size(int width, int height, int padding = 0) noexcept
{
    assert(padding >= 0 && padding <= INT_MAX / 2);
    const auto extent = [border = 2u * padding](int dimension) {
        return static_cast<UINT>(std::max(1, dimension)) + border;
    };
    return {extent(width), extent(height)};
}

inline const char* edge_name(launcher::Edge edge) noexcept
{
    switch (edge) {
    case launcher::Edge::top: return "top";
    case launcher::Edge::bottom: return "bottom";
    case launcher::Edge::left: return "left";
    case launcher::Edge::right: return "right";
    }
    return "unknown";
}

} // namespace launcher::app
