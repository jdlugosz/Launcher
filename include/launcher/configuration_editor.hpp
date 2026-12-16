// Launcher - include/launcher/configuration_editor.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <optional>
#include <string>
#include <vector>
#endif

namespace launcher {

struct ConfigurationEditorAction {
    std::u8string target;
    std::vector<std::u8string> arguments{u8"{file}"};
};

struct ConfigurationEditor {
    std::optional<ConfigurationEditorAction> edit;
    std::optional<ConfigurationEditorAction> edit_at;
};

} // namespace launcher
