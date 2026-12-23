// Launcher (testing) - tests/exclusive_file.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/jmd_files.hpp"

namespace launcher::test {

// Deny sharing for the lifetime of the returned file.
[[nodiscard]] inline jmd::OpenedFile open_exclusive(std::filesystem::path path) {
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
        throw std::filesystem::filesystem_error("Cannot open test file exclusively", path, error);
    }
    return {std::move(path), jmd::hold(handle)};
}

} // namespace launcher::test
