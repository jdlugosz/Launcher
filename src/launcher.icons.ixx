// Launcher (icons) - src/launcher.icons.ixx
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifdef __INTELLISENSE__
#include "launcher/icons.hpp"
#else
module;

#include "launcher/windows_pch.hpp"

export module launcher.icons;

import std;
export import launcher.icon_source;

export {
#include "launcher/icons.hpp"
}
#endif
