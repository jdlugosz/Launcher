// Launcher (testing) - tests/config_text_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#else
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#endif

#include "launcher/config_text.hpp"
#include "launcher/config.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

class TemporaryTomlFile {
public:
    TemporaryTomlFile() {
        static std::atomic<unsigned> sequence = 0;
        const auto parent = std::filesystem::temp_directory_path();
        const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            const auto directory = parent / ("LauncherConfigText-" + std::to_string(timestamp) + "-" + std::to_string(sequence++));
            std::error_code error;
            if (std::filesystem::create_directory(directory, error)) {
                path_ = directory / "document.toml";
                return;
            }
            if (error && error != std::errc::file_exists) { throw std::runtime_error(error.message()); }
        }
        throw std::runtime_error("Cannot allocate a temporary TOML directory");
    }
    TemporaryTomlFile(const TemporaryTomlFile&) = delete;
    TemporaryTomlFile& operator=(const TemporaryTomlFile&) = delete;
    ~TemporaryTomlFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
        std::filesystem::remove(path_.parent_path(), ignored);
    }
    const std::filesystem::path& path() const { return path_; }
    void write(std::string_view source) const {
        std::ofstream file(path_, std::ios::binary);
        file.write(source.data(), static_cast<std::streamsize>(source.size()));
        file.close();
        REQUIRE(file.good());
    }
    std::string read() const {
        std::ifstream file(path_, std::ios::binary);
        REQUIRE(file.good());
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

private:
    std::filesystem::path path_;
};

} // namespace

TEST_CASE("Config text builder owns its source and preserves the retained bytes", "[config-text][stop]") {
    const std::string retained = "\xEF\xBB\xBF" "answer=42\r\n# Keep this formatting\r\n";
    std::string source = retained + "%STOP notes\r\nUnparsed examples [";
    auto builder = launcher::config_text_builder::from_text(source);
    source.clear();
    SECTION("Build retains the exact bytes") {
        REQUIRE(builder.build() == std::u8string(retained.begin(), retained.end()));
        REQUIRE(launcher::config_text_builder::from_text("").build().empty());
    }
    SECTION("Parse reads the retained TOML") {
        REQUIRE(builder.parse()["answer"].value<int>() == 42);
    }
}

TEST_CASE("Config text tables have no Launcher schema", "[config-text]") {
    const auto document = launcher::config_text_builder::from_text("answer=42\n[arbitrary]\nvalue='text'").parse();
    REQUIRE(document["answer"].value<int>() == 42);
    REQUIRE(document["arbitrary"]["value"].value<std::string>() == "text");
}

TEST_CASE("Config text builder loads a file without modifying it", "[config-text][storage][stop]") {
    TemporaryTomlFile file;
    const std::string retained = "answer=42\nname='\xF0\x9F\x8E\xB5'\n";
    const auto source = retained + "%STOP\nUnparsed examples [";
    file.write(source);
    launcher::config_text_builder builder(file.path());
    SECTION("Build retains the exact bytes") {
        REQUIRE(builder.build() == std::u8string(retained.begin(), retained.end()));
    }
    SECTION("Parse reads the retained TOML") {
        const auto document = builder.parse();
        REQUIRE(document["answer"].value<int>() == 42);
        REQUIRE(document["name"].value<std::string>() == "\xF0\x9F\x8E\xB5");
    }
    REQUIRE(file.read() == source);
}

TEST_CASE("Config text parser reports its filename and original line number", "[config-text][storage]") {
    TemporaryTomlFile file;
    const std::string source = "answer=42\n[unfinished\n%STOP\nIgnored examples";
    file.write(source);
    try {
        (void)launcher::config_text_builder(file.path()).parse();
        FAIL("Malformed TOML must be rejected");
    } catch (const launcher::ConfigError& error) {
        const std::string message = error.what();
        REQUIRE(message.find("document.toml") != message.npos);
        REQUIRE(message.find("line 2") != message.npos);
    }
    REQUIRE(file.read() == source);
}

TEST_CASE("Config text builder rejects a missing input file", "[config-text][storage]") {
    TemporaryTomlFile file;
    REQUIRE_THROWS_AS(launcher::config_text_builder(file.path()), launcher::ConfigError);
}

TEST_CASE("Config text locates the first byte of malformed UTF-8", "[config-text][storage]") {
    TemporaryTomlFile file;
    const auto check = [&](std::string prefix, std::string_view suffix, unsigned line, unsigned column) {
        const auto offset = prefix.size();
        prefix += suffix;
        file.write(prefix);
        try {
            (void)launcher::load_configuration(file.path());
            FAIL("Expected a UTF-8 diagnostic");
        } catch (const launcher::ConfigError& error) {
            const std::string_view message = error.what();
            CAPTURE(message);
            CHECK(error.source_file == file.path());
            CHECK(error.source_line == line);
            CHECK(error.source_column == column);
            CHECK(message.starts_with(std::format("Invalid UTF-8 at line {}, column {} (byte offset {})", line, column, offset)));
            CHECK(message.contains("document.toml"));
            CHECK(message.contains("Save the file as UTF-8"));
            CHECK_FALSE(message.contains("NEVER_ECHO"));
        }
        CHECK(file.read() == prefix);
    };
    check("", "\xff\xfe", 1, 1);
    check("# heading\n", "\xff", 2, 1);
    check("# heading\r\n", "\x80", 2, 1);
    check("# heading\nname = 'NEVER_ECHO", "\xff'", 2, 19);
    check("# heading\nname = 'abc", "\xf0\x9f\x98", 2, 12);
    check("\xef\xbb\xbf# 資😀", "\xed\xa0\x80", 1, 5);
    check("# 😀\r\n#\t", "\xc0\xaf", 2, 3);
    check("#" + std::string(30, 'x'), "\xe2\x82!", 1, 32);
    check("#" + std::string(31, 'x'), "\xff", 1, 33);
}

TEST_CASE("Config text keeps syntax diagnostics separate from encoding faults", "[config-text]") {
    const auto ignored = launcher::config_text_builder::from_text("answer=42\n%STOP\n\xff").parse();
    CHECK(ignored["answer"].value<int>() == 42);
    try {
        (void)launcher::config_text_builder::from_text("name = [}\n%STOP\n\xff").parse();
        FAIL("Expected a syntax diagnostic");
    } catch (const launcher::ConfigError& error) {
        const std::string_view message = error.what();
        CHECK(message.starts_with("Invalid TOML:"));
        CHECK_FALSE(message.contains("UTF-8"));
        CHECK(error.source_line == 1);
        CHECK(error.source_column == 9);
    }
}

TEST_CASE("Profile diagnostics identify bad input without copying the offending bytes", "[config-text][config]") {
    TemporaryTomlFile file;
    unsigned expected_line = 2;
    SECTION("unrecognized key") { file.write("# heading\n\"NEVER_ECHO\\nkey\" = 1\n"); }
    SECTION("path name") { file.write("[paths]\n'NEVER_ECHO!' = 'other'\n"); }
    SECTION("syntax error") { file.write("# heading\nNEVER_ECHO = [}\n"); }
    SECTION("malformed UTF-8") { file.write("# heading\nname = 'NEVER_ECHO\xff'\n"); }
    SECTION("icon") {
        expected_line = 3;
        file.write("[[tabs]]\nname = 'tab'\nitems = [{icon={stock='NEVER_ECHO'}}]\n");
    }
    try {
        (void)launcher::load_configuration(file.path());
        FAIL("Expected a configuration error");
    } catch (const launcher::ConfigError& error) {
        const std::string_view reason = error.what();
        CHECK(error.source_file == file.path());
        CHECK(error.source_line == expected_line);
        CHECK(error.source_column > 0);
        CHECK(reason.contains("document.toml"));
        CHECK_FALSE(reason.contains("NEVER_ECHO"));
        CHECK_FALSE(reason.contains('\xFF'));
        CHECK_FALSE(reason.contains('\n'));
    }
}
