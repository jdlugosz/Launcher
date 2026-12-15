// Launcher (testing) - tests/shadow_masks_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "shadow_masks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace launcher::app;

TEST_CASE("Scrolled key shadows match a crop without allocating the whole sheet", "[shadows][scroll]")
{
    const std::array<ShadowEdge, 2> edges{{{{5, 5}, {100, 5}}, {{100, 5}, {100, 100}}}};
    const auto full = key_shadow_mask(edges, 4, 1);
    const RECT clip{83, 0, 104, 24};
    const auto part = key_shadow_mask(edges, 4, 1, &clip);
    REQUIRE(part.width == 21);
    REQUIRE(part.height == 24);
    for (int y = 0; y < part.height; ++y) {
        for (int x = 0; x < part.width; ++x) {
            CHECK(part.alpha[y * part.width + x] ==
                full.alpha[(y + part.top - full.top) * full.width + x + part.left - full.left]);
        }
    }
    const std::array<ShadowEdge, 2> huge{{{{0, 0}, {100000, 0}}, {{0, 0}, {0, 100000}}}};
    const RECT middle{50000, 50000, 51000, 51000};
    CHECK(key_shadow_mask(huge, 4, 1, &middle).alpha.empty());
}

TEST_CASE("Ambient contours turn all four corners at the same strength as the sides", "[shadows]")
{
    for (const int scale : {1, 2}) {
        const int width = 160 * scale;
        const int low = 60 * scale;
        const int high = 100 * scale;
        std::vector<BYTE> alpha(width * width);
        const auto at = [&](int x, int y) -> BYTE& { return alpha[y * width + x]; };
        for (int y = low; y <= high; ++y) {
            for (int x = low; x <= high; ++x)  at(x, y) = 255;
        }
        shade_ambient(alpha, width, 54 * scale, 0.6);
        const int mid = width / 2;
        REQUIRE(at(mid, low - 1) > 20);
        REQUIRE(at(mid, low - 15 * scale) >= 8);
        REQUIRE(at(mid, low - 54 * scale) == 0);
        for (int d = 1; d < 54 * scale; ++d) {
            const auto shade = at(mid, low - d);
            REQUIRE(shade <= at(mid, low - d + 1));
            REQUIRE(at(high + d, mid) == shade);
            REQUIRE(at(mid, high + d) == shade);
            REQUIRE(at(low - d, mid) == shade);
        }
        // Points on a 3:4:5 triangle have exactly equal Euclidean distance.
        for (int step = scale; step <= 10 * scale; step += scale) {
            const auto side = at(mid, low - 5 * step);
            REQUIRE(at(high + 3 * step, low - 4 * step) == side);
            REQUIRE(at(low - 3 * step, low - 4 * step) == side);
            REQUIRE(at(high + 4 * step, high + 3 * step) == side);
            REQUIRE(at(low - 4 * step, high + 3 * step) == side);
        }
    }
}

TEST_CASE("Ambient shading follows the closest part of an irregular silhouette", "[shadows]")
{
    constexpr int width = 57, height = 42, radius = 18;
    constexpr std::array<POINT, 7> dots{{{4, 0}, {38, 5}, {8, 10}, {8, 18}, {13, 21}, {45, 24}, {56, 41}}};
    std::vector<BYTE> alpha(width * height);
    for (auto p : dots)  alpha[p.y * width + p.x] = 255;
    shade_ambient(alpha, width, radius, 1.0);
    // Use an exhaustive search as an independent check on the row sweep.
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double distance = radius;
            for (auto p : dots)  distance = std::min(distance, std::hypot(x - p.x, y - p.y));
            const auto expected = std::lround(255 * 0.16 * std::erfc(std::max(0.0, distance - 0.5) / (6 * std::sqrt(2.0))));
            REQUIRE(alpha[y * width + x] == expected);
        }
    }
    std::ranges::fill(alpha, BYTE{});
    shade_ambient(alpha, width, radius, 4.0);
    REQUIRE(std::ranges::all_of(alpha, [](BYTE a) { return !a; }));
}

TEST_CASE("Key shadow fades around the whole end and never darkens twice at joins", "[shadows]")
{
    const std::array<ShadowEdge, 2> edges{{
        {{0.5F, 0.5F}, {60.5F, 0.5F}}, {{0.5F, 0.5F}, {0.5F, 32.5F}}}};
    REQUIRE(key_shadow_mask(edges, 0, 1).alpha.empty());
    REQUIRE(key_shadow_mask(edges, 4, 0).alpha.empty());
    for (const int thickness : {2, 4, 8}) {
        const auto mask = key_shadow_mask(edges, thickness, 1);
        const auto at = [&](int x, int y) {
            return mask.alpha.at((y - mask.top) * mask.width + x - mask.left);
        };
        REQUIRE(at(0, 0) == at(30, 0));
        REQUIRE(at(0, 0) == at(0, 20));
        REQUIRE(at(30, 0) > 50);
        for (int d = 1; d <= 2 * thickness; ++d) {
            REQUIRE(at(60 + d, 0) == at(30, -d));
            REQUIRE(at(60 + d, -1) <= at(60 + d - 1, -1));
        }
        REQUIRE(at(60 + thickness, -1) > 0);
        REQUIRE(at(60 + 2 * thickness, -1) <= 1);
        if (thickness >= 4)  REQUIRE(at(63, -4) == at(30, -5));
    }
}

TEST_CASE("Sloped key shadows are independent of winding and split points", "[shadows]")
{
    const std::array<ShadowEdge, 1> slope{{{{-12.5F, 1.5F}, {19.5F, 25.5F}}}};
    const std::array<ShadowEdge, 2> split{{
        {{19.5F, 25.5F}, {3.5F, 13.5F}}, {{3.5F, 13.5F}, {-12.5F, 1.5F}}}};
    const auto full = key_shadow_mask(slope, 4, 4);
    const auto parts = key_shadow_mask(split, 4, 4);
    REQUIRE(parts.left == full.left);
    REQUIRE(parts.top == full.top);
    REQUIRE(parts.width == full.width);
    REQUIRE(parts.height == full.height);
    REQUIRE(parts.alpha == full.alpha);
    // The brightest possible key mask stays below the silhouette threshold.
    REQUIRE(std::ranges::max(full.alpha) < 240);
}
