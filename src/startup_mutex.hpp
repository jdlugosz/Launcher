// Launcher - src/startup_mutex.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include <windows.h>
#ifndef __INTELLISENSE__
import jmd.handle;
#else
#include <filesystem>
#include <memory>
#include <string>
#include <jmd/handle.hpp>
#endif

namespace launcher {

// A short-lived, thread-affine lock. The next launch must see either an
// answerable drawer or no drawer at all, including after startup failure.
class StartupMutex final {
public:
    explicit StartupMutex(const std::filesystem::path& installation);
    ~StartupMutex() { ReleaseMutex(mutex_.get()); }
    StartupMutex(const StartupMutex&) = delete;
    StartupMutex& operator=(const StartupMutex&) = delete;

    // Also identifies participating windows for exactly this user and installation.
    [[nodiscard]] const std::wstring& name() const noexcept { return name_; }

private:
    std::wstring name_;
    jmd::OwnedHandle mutex_;
};

} // namespace launcher
