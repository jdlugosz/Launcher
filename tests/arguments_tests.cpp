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
using launcher::app::Operation;

TEST_CASE("Operation selection is independent of supervision", "[arguments]") {
    const auto read = [](std::initializer_list<const wchar_t*> argv) {
        Arguments arguments;
        arguments.read_command_line({argv.begin(), argv.size()});
        return arguments;
    };
    CHECK(read({L"Launcher"}).normal_dock());
    CHECK(read({L"Launcher", L"+supervised", L"--config", L"work.toml"}).normal_dock());
    CHECK_FALSE(read({L"Launcher", L"--color-demo"}).normal_dock());
    CHECK(read({L"Launcher", L"--stop"}).operation() == Operation::stop);
    CHECK(read({L"Launcher", L"-Embedding", L"--notification-activated"}).operation() == Operation::notification);
    CHECK(read({L"Launcher", L"+supervised", L"--smoke-test"}).operation() == Operation::smoke_test);

    const auto interactive = read({L"Launcher", L"--adobe-cc-list"});
    const auto file = read({L"Launcher", L"--adobe-cc-list-output", L"list.txt"});
    CHECK(interactive.operation() == Operation::list_adobe_cc);
    CHECK_FALSE(interactive.suppress_dialog());
    CHECK(file.operation() == interactive.operation());
    CHECK(file.suppress_dialog());

    const auto implicit = read({L"Launcher", L"--render-preview", L"image.png"});
    const auto first = read({L"Launcher", L"--preview-page", L"0", L"--render-preview", L"image.png"});
    CHECK(implicit.operation() == Operation::preview);
    CHECK(implicit.offscreen());
    CHECK_FALSE(implicit.preview_page);
    CHECK(first.preview_page == 0);
    CHECK(first.operation() == implicit.operation());
}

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

TEST_CASE("Show-all is a separate operation with an optional report", "[arguments]") {
    Arguments listing;
    const wchar_t* report[]{L"Launcher", L"--show-all-report"};
    listing.read_command_line(report);
    CHECK(listing.operation() == Operation::show_all);
    CHECK(listing.show_all_report);
    CHECK(listing.show_all_output.empty());

    Arguments output;
    const wchar_t* save[]{L"Launcher", L"+supervised", L"--show-all-output", L"my list.txt"};
    output.read_command_line(save);
    CHECK(output.show_all_report);
    CHECK(output.show_all_output == L"my list.txt");
    CHECK(output.suppress_dialog());

    for (auto extra : {L"--stop", L"--show-all-report", L"--adobe-cc-list", L"dock.toml"}) {
        Arguments mixed;
        const wchar_t* bad[]{L"Launcher", L"--show-all", extra};
        CHECK_THROWS_AS(mixed.read_command_line(bad), std::runtime_error);
    }
    Arguments missing;
    const wchar_t* bad[]{L"Launcher", L"--show-all-output", L"--stop"};
    CHECK_THROWS_AS(missing.read_command_line(bad), std::runtime_error);
}

TEST_CASE("A launch mode occupies only the first argument after the executable", "[arguments]") {
    Arguments defaults;
    const wchar_t* mode[]{L"Launcher", L"+supervised"};
    defaults.read_command_line(mode);
    CHECK(defaults.config.empty());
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
