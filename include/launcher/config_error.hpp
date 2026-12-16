// Launcher - include/launcher/config_error.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#endif

#include "launcher/configuration_editor.hpp"

namespace launcher {

class ConfigError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;

    // Populated by the loader that selected the file, independent of diagnostic text.
    std::filesystem::path source_file;
    std::uint32_t source_line = 0;
    std::uint32_t source_column = 0;
};

class UnknownColorError : public ConfigError {
public:
    explicit UnknownColorError(std::string color_name, std::string location = {})
        : ConfigError((location.empty() ? std::string{} : location + ": ") +
              "unknown color palette '" + color_name + "'"), name(std::move(color_name)) {}

    std::string name;
    std::vector<std::u8string> sources;
    // Keep the editor from the same profile snapshot that failed to load.
    ConfigurationEditor editor;
};

} // namespace launcher
