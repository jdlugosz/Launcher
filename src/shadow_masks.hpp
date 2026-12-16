// Launcher - src/shadow_masks.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/windows_pch.hpp"

#ifdef __INTELLISENSE__
#include <span>
#include <vector>
#endif

namespace launcher::app {

// Single-channel opacity masks, one byte per physical pixel.
// Replace the padded silhouette with a soft falloff around its boundary.
void shade_ambient(std::span<BYTE> mask, int width, int radius, double strength);

struct ShadowEdge {
    D2D1_POINT_2F first, last;
};

struct KeyShadowMask {
    int left{}, top{}, width{}, height{};
    std::vector<BYTE> alpha;
};

// Edges and returned bounds use the same pixel coordinates.
KeyShadowMask key_shadow_mask(std::span<const ShadowEdge> edges, int thickness, double strength,
    const RECT* clip = nullptr);

} // namespace launcher::app
