// Launcher (icons) - src/launcher.icon_source.ixx
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifdef __INTELLISENSE__
#include "launcher/icon_source.hpp"
#else
export module launcher.icon_source;

import std;

extern "C++" {
#include "launcher/resource_identifier.hpp"
}

export {
#include "launcher/icon_source.hpp"
}
#endif
