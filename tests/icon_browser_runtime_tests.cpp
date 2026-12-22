// Launcher (testing) - tests/icon_browser_runtime_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#else
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#endif

#include "../tools/icon-browser/runtime.hpp"
#include "launcher/jmd_files.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Icon Browser distinguishes absent, malformed and unreadable runtime settings", "[icon-browser-runtime]") {
    using namespace launcher::browser;
    namespace fs = std::filesystem;

    const auto temp = fs::temp_directory_path();
    struct TemporaryFile {
        wchar_t name[MAX_PATH]{};
        ~TemporaryFile() { if (*name) { DeleteFileW(name); } }
    } file;
    REQUIRE(GetTempFileNameW(temp.c_str(), L"IBR", 0, file.name));
    const fs::path settings(file.name);

    SECTION("An absent file uses defaults and can be saved") {
        REQUIRE(fs::remove(settings));
        CHECK(read_runtime(settings).gallery_size_dip == 40);
        write_runtime(settings, {}, std::nullopt, 60);
        CHECK(read_runtime(settings).gallery_size_dip == 60);
    }

    SECTION("Malformed TOML reports its location and preserves the original bytes") {
        constexpr std::string_view malformed = "gallery_size_dip = 60\n[window\n";
        std::ofstream output(settings, std::ios::binary);
        output << malformed;
        output.close();
        REQUIRE(output.good());
        try {
            (void)read_runtime(settings);
            FAIL("Reading malformed runtime settings should fail.");
        } catch (const std::runtime_error& error) {
            CHECK(std::string_view(error.what()).starts_with("Invalid TOML at line 2, column "));
        }
        CHECK(jmd::operator+(jmd::TextSource::from_file(settings).load()) == malformed);
    }

    SECTION("An encoding failure at the start of a line points into that line") {
        std::ofstream(settings, std::ios::binary) << "# heading\n\xff";
        try {
            (void)read_runtime(settings);
            FAIL("Expected a UTF-8 diagnostic");
        } catch (const std::runtime_error& error) {
            CHECK(std::string_view(error.what()).starts_with("Invalid UTF-8 at line 2, column 1 (byte offset 10)"));
        }
    }

    SECTION("A directory at the settings path is a read failure") {
        CHECK_THROWS_AS(read_runtime(temp), fs::filesystem_error);
    }
}
