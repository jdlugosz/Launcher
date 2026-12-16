// Launcher - src/config_integer.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef __INTELLISENSE__
#include "launcher/seenthemall.hh"
#else
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#endif

#include "launcher/jmd_numeric.hpp"

#include <toml++/toml.hpp>

namespace launcher {

// TOML stores signed 64-bit integers. value<T>() checks the destination range
// but also accepts other node kinds, so require an integer before converting.
template<jmd::checked_integer T>
std::optional<T> nonnegative_integer(const toml::node* node) {
    if (!node || !node->is_integer())  return {};
    const auto value = node->value<T>();
    if (value && std::cmp_less(*value, 0))  return {};
    return value;
}

template<jmd::checked_integer T>
inline constexpr auto max_config_integer =
    jmd::min_extent(std::numeric_limits<T>::max(), std::numeric_limits<std::int64_t>::max());

} // namespace launcher
