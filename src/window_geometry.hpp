// Launcher - src/window_geometry.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"
#include "launcher/dock.hpp"

#include <array>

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
