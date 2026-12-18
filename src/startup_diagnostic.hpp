// Launcher - src/startup_diagnostic.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#endif

namespace launcher {

// One UTF-16LE message with a kind, optional named metadata and a terminal
// details field. Everything after its label is display text, including LFs.
// Views borrow their input. No allocation is needed even on the fatal path.
struct StartupDiagnostic final {
    static constexpr auto byte_limit = 4096;
    using Buffer = std::array<wchar_t, byte_limit / sizeof(wchar_t)>;
    static constexpr auto fallback = L"Launcher could not report the error details.";

    bool settings;
    std::wstring_view detail;
    std::wstring_view source = {};
    std::uint32_t line = 0;
    std::uint32_t column = 0;

    [[nodiscard]] std::wstring_view encode(Buffer& buffer) const noexcept;
    [[nodiscard]] static std::optional<StartupDiagnostic> decode(std::wstring_view message) noexcept;
};

} // namespace launcher
