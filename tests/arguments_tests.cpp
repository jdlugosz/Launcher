// Launcher (testing) - tests/arguments_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#else
#include <initializer_list>
#include <limits>
#include <stdexcept>
#endif

#include "../src/arguments.hpp"

#include <catch2/catch_test_macros.hpp>

using launcher::app::Arguments;

TEST_CASE("Only a recognized launch mode can suppress a command line error", "[arguments]") {
    for (const auto mode : {L"+", L"+unknown"}) {
        Arguments arguments;
        const wchar_t* argv[]{L"Launcher", mode};
        REQUIRE_THROWS_AS(arguments.read_command_line(argv), std::runtime_error);
        CHECK_FALSE(arguments.supervised());
        CHECK_FALSE(arguments.suppress_dialog());
    }

    for (const auto option : {L"--smoke-test", L"--stop", L"--notification-activated"}) {
        CAPTURE(option);
        Arguments arguments;
        const wchar_t* argv[]{L"Launcher", option, L"--unknown"};
        REQUIRE_THROWS_AS(arguments.read_command_line(argv), std::runtime_error);
        CHECK_FALSE(arguments.suppress_dialog());
    }

    Arguments supervised;
    const wchar_t* invalid[]{L"Launcher", L"+supervised", L"--update-ready", L"--stop"};
    REQUIRE_THROWS_AS(supervised.read_command_line(invalid), std::runtime_error);
    CHECK(supervised.supervised());
    CHECK(supervised.suppress_dialog());
}

TEST_CASE("A launch mode occupies only the first argument after the executable", "[arguments]") {
    Arguments defaults;
    const wchar_t* mode[]{L"Launcher", L"+supervised"};
    defaults.read_command_line(mode);
    CHECK(defaults.no_arguments);
    CHECK(defaults.supervised());

    for (const auto filename : {L"+supervised", L"+other", LR"(.\--stop)", LR"(.\+supervised)"}) {
        CAPTURE(filename);
        Arguments profile;
        const wchar_t* argv[]{L"Launcher", L"--config", filename};
        profile.read_command_line(argv);
        CHECK(profile.config == filename);
        CHECK_FALSE(profile.suppress_dialog());
    }
}

TEST_CASE("Unattended switches take effect only after successful validation", "[arguments]") {
    Arguments smoke;
    const wchar_t* valid[]{L"Launcher", L"--smoke-test"};
    smoke.read_command_line(valid);
    CHECK(smoke.suppress_dialog());

    Arguments malformed;
    const wchar_t* invalid[]{L"Launcher", L"--smoke-test", L"--adobe-cc-list"};
    REQUIRE_THROWS_AS(malformed.read_command_line(invalid), std::runtime_error);
    CHECK_FALSE(malformed.suppress_dialog());

    Arguments replacement;
    const wchar_t* handoff[]{L"Launcher", L"+supervised", L"--test-ui"};
    replacement.read_command_line(handoff);
    CHECK(replacement.suppress_dialog());
    replacement.startup_completed();
    CHECK_FALSE(replacement.suppress_dialog());
    CHECK_FALSE(replacement.supervised());
}

TEST_CASE("Numeric operands reject signs, trailing text and overflow", "[arguments]") {
    for (const auto value : {L"", L"-1", L"+1", L"1x", L"18446744073709551616"}) {
        CAPTURE(value);
        Arguments arguments;
        const wchar_t* argv[]{L"Launcher", L"--preview-page", value};
        REQUIRE_THROWS_AS(arguments.read_command_line(argv), std::runtime_error);
    }
    Arguments arguments;
    const wchar_t* argv[]{L"Launcher", L"--preview-page", L"18446744073709551615"};
    arguments.read_command_line(argv);
    CHECK(arguments.preview_page == std::numeric_limits<std::size_t>::max());
}

TEST_CASE("The optional reveal handle is independent of supervised operations", "[arguments]") {
    Arguments supervised;
    const wchar_t* operation[]{L"Launcher", L"+supervised(0xDeAdBeEf)", L"--smoke-test"};
    supervised.read_command_line(operation);
    CHECK(supervised.wait_before_reveal == 0xdeadbeef);
    CHECK(supervised.smoke_test);
    CHECK(supervised.supervised());

    for (const auto mode : {L"+supervised(", L"+supervised()", L"+supervised(1)", L"+supervised(0x0)",
            L"+supervised(0x)", L"+supervised(0x-1)", L"+supervised(0x1)more", L"+supervised(0x1xyz)",
            L"+supervised(0x8000000000000000)", L"+supervised(0x10000000000000000)"}) {
        CAPTURE(mode);
        Arguments invalid;
        const wchar_t* argv[]{L"Launcher", mode};
        CHECK_THROWS_AS(invalid.read_command_line(argv), std::runtime_error);
        CHECK(invalid.suppress_dialog());
    }
}

TEST_CASE("Retired numeric handoff switches are rejected even under supervision", "[arguments]") {
    for (const auto option : {L"--restart-wait", L"--restart-ready", L"--restart-cancel",
            L"--update-ready", L"--restart-error", L"--update-error"}) {
        CAPTURE(option);
        Arguments invalid;
        const wchar_t* argv[]{L"Launcher", L"+supervised", option, L"42"};
        CHECK_THROWS_AS(invalid.read_command_line(argv), std::runtime_error);
        CHECK(invalid.suppress_dialog());
    }
}
