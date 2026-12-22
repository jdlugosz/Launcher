// Launcher - include/launcher/toml_encoding.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#endif

#include "launcher/jmd_text.hpp"
#include <toml++/toml.hpp>

namespace launcher {

struct TomlEncodingError {
    toml::source_position position;
    std::size_t byte_offset;

    std::string message(std::string_view filename = {}) const {
        auto text = std::format("Invalid UTF-8 at line {}, column {} (byte offset {})",
            position.line, position.column, byte_offset);
        if (!filename.empty())  text += std::format(" in '{}'", filename);
        return text + ". Save the file as UTF-8.";
    }
};

// Called only after a parse failure. Find the reported line by LF bytes,
// without decoding earlier lines. A leading BOM occupies bytes but no column.
inline std::optional<TomlEncodingError> locate_encoding_error(
        std::u8string_view source, toml::source_position reported) {
    if (!reported)  return std::nullopt;
    constexpr std::u8string_view bom = u8"\uFEFF";
    auto remaining = source;
    if (remaining.starts_with(bom))  remaining.remove_prefix(bom.size());
    for (auto line = 1u; line < reported.line; ++line) {
        const auto lf = remaining.find(u8'\n');
        if (lf == remaining.npos)  return std::nullopt;
        remaining.remove_prefix(lf + 1);
    }

    // toml++ can point to the last successfully decoded character. Inspect
    // one more character, even when that puts us at column one of the next line.
    toml::source_position position{reported.line, 1};
    auto characters = remaining | jmd::decode_utf8;
    for (auto it = characters.begin(); it != characters.end(); ++it) {
        if (jmd::is_decode_error(*it))
            return TomlEncodingError{position, source.size() - remaining.size() + it.offset()};
        if (position > reported)  break;
        if (*it == U'\n')  position = {position.line + 1, 1};
        else  ++position.column;
    }
    return std::nullopt;
}

} // namespace launcher
