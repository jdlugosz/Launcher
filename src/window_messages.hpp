// Launcher - src/window_messages.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>

namespace launcher::app {

// Private to Launcher. Setup and other processes use the registered
// instance_invitation in launcher/instance_pipe.hpp to contact a drawer.
inline constexpr UINT kFullscreenMessage = WM_APP + 1;
inline constexpr UINT kReconfigureMessage = WM_APP + 2;
// +3 was kLaunchCompleteMessage.
inline constexpr UINT kDesktopSwitchMessage = WM_APP + 4;
inline constexpr UINT kUpdaterRetryChangedMessage = WM_APP + 5;
inline constexpr UINT kUpdateStartupReadyMessage = WM_APP + 6;
inline constexpr UINT kDesktopIconSizeChangedMessage = WM_APP + 7;
inline constexpr UINT kSettingsChangedMessage = WM_APP + 8;
inline constexpr UINT kInstanceRevealMessage = WM_APP + 9;

} // namespace launcher::app
