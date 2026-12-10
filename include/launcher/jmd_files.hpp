// Launcher - include/launcher/jmd_files.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
import jmd.files;
#else
#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

#include <jmd/files.hpp>
#endif
