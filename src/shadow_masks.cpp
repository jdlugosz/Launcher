// Launcher - src/shadow_masks.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "shadow_masks.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>

namespace launcher::app {
namespace {

// At column x the nearest opaque pixel in column c is at squared distance
// (x - c)^2 + vertical_squared. Each candidate wins one interval of the row.
struct Candidate {
    int column;
    int vertical_squared;
    double start;
};

void shade_row(std::span<BYTE> row, std::span<const int> vertical, int radius,
    std::span<const BYTE> falloff, std::vector<Candidate>& nearest)
{
    nearest.clear();
    const int width = static_cast<int>(row.size());
    for (int x = 0; x < width; ++x) {
        if (vertical[x] >= radius)  continue;
        const int squared = vertical[x] * vertical[x];
        // Intersect with the previous parabola. Discard columns that can
        // no longer be closest anywhere. Each enters and leaves at most once.
        double start = 0;
        while (!nearest.empty()) {
            const auto& last = nearest.back();
            start = 0.5 * (x + last.column + static_cast<double>(squared - last.vertical_squared) / (x - last.column));
            if (start > last.start)  break;
            nearest.pop_back();
        }
        nearest.push_back({x, squared, nearest.empty() ? 0.0 : start});
    }
    if (nearest.empty()) {
        std::ranges::fill(row, BYTE{});
        return;
    }
    auto closest = nearest.begin();
    for (int x = 0; x < width; ++x) {
        while (closest + 1 != nearest.end() && (closest + 1)->start <= x)  ++closest;
        const int dx = std::abs(x - closest->column);
        const int squared = dx < radius ? dx * dx + closest->vertical_squared : radius * radius;
        row[x] = squared < radius * radius ? falloff[squared] : 0;
    }
}

} // namespace

void shade_ambient(std::span<BYTE> mask, int width, int radius, double strength)
{
    assert(width > 0 && mask.size() % width == 0 && radius > 0);
    assert(strength >= 0 && strength <= 4);
    // A blurred rectangle loses half its edge shading at a convex corner.
    // Use the straight-edge Gaussian profile at the distance to the closest
    // opaque pixel instead. Equal shades then follow the entire silhouette.
    const double sigma = radius / 3.0;
    std::vector<BYTE> falloff(radius * radius);
    for (int squared = 0; squared < radius * radius; ++squared) {
        const double distance = std::max(0.0, std::sqrt(squared) - 0.5);
        const double fraction = std::erfc(distance / (std::numbers::sqrt2 * sigma));
        falloff[squared] = static_cast<BYTE>(std::lround(255 * 0.16 * strength * fraction));
    }

    // First find the nearest opaque pixel above or below each position.
    // The two vertical sweeps and the row envelopes are all linear in area.
    const int height = static_cast<int>(mask.size() / width);
    std::vector<int> vertical(mask.size(), radius);
    for (int y = 0; y < height; ++y) {
        const int first = y * width;
        for (int i = first; i < first + width; ++i) {
            if (mask[i])  vertical[i] = 0;
            else if (y)  vertical[i] = std::min(radius, vertical[i - width] + 1);
        }
    }
    std::vector<Candidate> nearest;
    nearest.reserve(width);
    for (int y = height - 1; y >= 0; --y) {
        const int first = y * width;
        if (y + 1 < height) {
            for (int i = first; i < first + width; ++i) {
                vertical[i] = std::min(vertical[i], vertical[i + width] + 1);
            }
        }
        shade_row(mask.subspan(first, width), std::span(vertical).subspan(first, width), radius, falloff, nearest);
    }
}

KeyShadowMask key_shadow_mask(std::span<const ShadowEdge> edges, int thickness, double strength,
    const RECT* clip)
{
    assert(thickness >= 0 && strength >= 0 && strength <= 4);
    if (edges.empty() || !thickness || !strength)  return {};
    // One continuous fade per sheet. The nearest point can lie on an edge
    // or at its endpoint, so the whole profile turns the corner together.
    const float radius = 2.25F * thickness;
    const float inverse_square = 1.0F / (radius * radius);
    const auto bounds = [radius, clip](ShadowEdge edge) -> RECT {
        const auto [a, b] = edge;
        RECT strip{static_cast<LONG>(std::floor(std::min(a.x, b.x) - radius)),
            static_cast<LONG>(std::floor(std::min(a.y, b.y) - radius)),
            static_cast<LONG>(std::ceil(std::max(a.x, b.x) + radius)),
            static_cast<LONG>(std::ceil(std::max(a.y, b.y) + radius))};
        if (clip)  IntersectRect(&strip, &strip, clip);
        return strip;
    };
    RECT box{};
    for (const auto edge : edges) {
        const auto strip = bounds(edge);
        UnionRect(&box, &box, &strip);
    }
    if (IsRectEmpty(&box))  return {};
    KeyShadowMask mask{box.left, box.top, box.right - box.left, box.bottom - box.top, {}};
    mask.alpha.resize(static_cast<std::size_t>(mask.width) * mask.height);
    const float peak = static_cast<float>(255 * 0.22 * strength);
    for (const auto edge : edges) {
        const auto [a, b] = edge;
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float length_squared = dx * dx + dy * dy;
        if (length_squared == 0)  continue;
        const auto strip = bounds(edge);
        for (int y = strip.top; y < strip.bottom; ++y) {
            auto row = mask.alpha.data() + static_cast<std::size_t>(y - mask.top) * mask.width;
            const float py = y + 0.5F - a.y;
            for (int x = strip.left; x < strip.right; ++x) {
                const float px = x + 0.5F - a.x;
                const float t = std::clamp((px * dx + py * dy) / length_squared, 0.0F, 1.0F);
                const float u = px - t * dx, v = py - t * dy;
                const float f = 1 - (u * u + v * v) * inverse_square;
                if (f <= 0)  continue;
                // Take the strongest coverage once, even at a shared vertex.
                auto& alpha = row[x - mask.left];
                alpha = std::max(alpha, static_cast<BYTE>(peak * f * f * f + 0.5F));
            }
        }
    }
    return mask;
}

} // namespace launcher::app
