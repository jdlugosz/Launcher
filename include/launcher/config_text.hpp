// Launcher - include/launcher/config_text.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef __INTELLISENSE__
#include "launcher/seenthemall.hh"
#else
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>
#endif

#include "launcher/config_error.hpp"
#include "launcher/file_lookup.hpp"

#include <toml++/toml.hpp>

namespace launcher {

// Describe the expected input, never interpolate the offending spelling.
// File loaders supply the actual editable path separately from the source label.
ConfigError error_at(const toml::source_region& source, std::string_view context, std::string_view reason);
void check_keys(const toml::table& table, std::initializer_list<std::string_view> allowed, std::string_view context);

// Schema-independent TOML preprocessing. Only column-one %STOP is implemented.
// Future include expansion belongs here so file-loading callers stay unchanged.
class config_text_builder {
public:
    explicit config_text_builder(const std::filesystem::path& filename, const FileLookup& files = FileLookup({}, {}));
    static config_text_builder from_text(std::string_view source, std::string_view source_name = {});
    static config_text_builder from_text(std::u8string source, std::u8string_view source_name = {});

    std::u8string build();
    toml::table parse();

private:
    config_text_builder() = default;
    void append(std::u8string source);

    std::vector<std::u8string> pieces_;
    std::u8string source_name_;
};

} // namespace launcher
