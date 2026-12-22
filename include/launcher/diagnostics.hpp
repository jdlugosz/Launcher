// Launcher - include/launcher/diagnostics.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifndef __INTELLISENSE__
import jmd.log;
#else
#include <exception>
#include <string>
#include <string_view>
#include <source_location>
#include <jmd/log.hpp>
#endif

namespace launcher {

// Bounded display text for dialogs and startup diagnostics. Retain the
// original bytes if an oversized failure may need a complete report.
// Pass the original bytes to Log, which escapes its own records exactly once.
std::wstring diagnostic_text(std::string_view message);

// A failed conversion must not prevent a worker from publishing completion,
// or an adjustment from rolling back. Leave an empty message on failure.
void assign_diagnostic(std::wstring& output, const std::exception& error,
    std::source_location where = std::source_location::current()) noexcept;

} // namespace launcher
