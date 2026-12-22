// Launcher - src/startup_diagnostic.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#endif

namespace launcher {

// Supervised protocol 2. The wire buffer holds one UTF-8 message. Decoded
// field views borrow the caller's UTF-16 buffer, even for multiline details.
// Encoding and decoding stay allocation-free. Only delivery of an oversized
// failure attempts to create a file, after preparing the inline fallback.
struct StartupDiagnostic final {
    static constexpr auto byte_limit = 4096;
    using Buffer = std::array<char8_t, byte_limit>;
    using TextBuffer = std::array<wchar_t, byte_limit>; // ASCII is the worst case.
    static constexpr auto fallback = L"Launcher could not report the error details.";

    bool settings;
    std::wstring_view detail;
    std::wstring_view source = {};
    std::uint32_t line = 0;
    std::uint32_t column = 0;

    [[nodiscard]] std::u8string_view encode(Buffer& buffer) const noexcept;
    // Only the overflow path needs the original, unabridged exception text.
    // An isolated caller can provide its own data directory for the second attempt.
    [[nodiscard]] std::u8string_view prepare_for_delivery(Buffer& buffer, std::string_view original_error,
        const std::filesystem::path& data_directory = {}) const noexcept;
    [[nodiscard]] static std::optional<StartupDiagnostic> decode(std::u8string_view bytes, TextBuffer& storage) noexcept;

private:
    struct InlineRecord {
        std::u8string_view bytes;
        std::size_t details_offset;
        bool overflow;
    };
    [[nodiscard]] InlineRecord encode_inline(Buffer& buffer) const noexcept;
};

} // namespace launcher
