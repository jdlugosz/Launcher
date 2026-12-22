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

static Arguments parse(std::initializer_list<const wchar_t*> argv)
{
    Arguments result;
    result.read_command_line({argv.begin(), argv.size()});
    return result;
}

TEST_CASE("One optional operation follows the optional supervisor", "[arguments]") {
    CHECK(parse({L"Launcher"}).normal_dock());
    CHECK(parse({L"Launcher", L"stop"}).config == L"stop");
    CHECK(parse({L"Launcher", L"+supervised", L"work.toml"}).normal_dock());
    CHECK(parse({L"Launcher", L"+supervised", L"+stop", L"--test-ui"}).operation() == Operation::stop);
    CHECK(parse({L"Launcher", L"+notification-activated", L"-Embedding"}).operation() == Operation::notification);
    CHECK(parse({L"Launcher", L"+notification-activated"}).operation() == Operation::notification);
    CHECK_FALSE(parse({L"Launcher", L"--color-demo"}).normal_dock());
    CHECK(parse({L"Launcher", L"+smoke-test", L"--color-demo", L"--edge", L"left"}).isolated);
    CHECK(parse({L"Launcher", L"+smoke-test", L"work.toml"}).operation() == Operation::smoke_test);

    for (const auto verb : {L"+smoke-test", L"+stop", L"+show-all", L"+adobe-list", L"+notification-activated"}) {
        CAPTURE(verb);
        for (const auto other : {L"+supervised", L"+stop", L"+preview", L"+show-all", L"+smoke-test",
                 L"+adobe-list", L"+notification-activated", L"+unknown"}) {
            CAPTURE(other);
            CHECK_THROWS_AS(parse({L"Launcher", verb, other}), std::runtime_error);
        }
        CHECK_THROWS_AS(parse({L"Launcher", L"--test-ui", verb}), std::runtime_error);
        CHECK_THROWS_AS(parse({L"Launcher", L"work.toml", verb}), std::runtime_error);
    }
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview", L"--output", L"x.png", L"+stop"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+supervised", L"+supervised"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+supervised", L"+unknown"}), std::runtime_error);
}

TEST_CASE("Only a recognized supervisor can suppress a command line error", "[arguments]") {
    for (const auto option : {L"+", L"+unknown", L"+supervisedx", L"+smoke-test", L"+stop", L"+notification-activated"}) {
        CAPTURE(option);
        Arguments arguments;
        const wchar_t* argv[]{L"Launcher", option, L"--unknown"};
        REQUIRE_THROWS_AS(arguments.read_command_line(argv), std::runtime_error);
        CHECK_FALSE(arguments.supervised());
        CHECK_FALSE(arguments.suppress_dialog());
    }
    Arguments supervised;
    const wchar_t* invalid[]{L"Launcher", L"+supervised", L"+stop", L"--config", L"work.toml"};
    REQUIRE_THROWS_AS(supervised.read_command_line(invalid), std::runtime_error);
    CHECK(supervised.supervised());
    CHECK(supervised.suppress_dialog());
}

TEST_CASE("Options belong to their selected operation", "[arguments]") {
    for (auto verb : {L"+stop", L"+show-all", L"+adobe-list", L"+notification-activated"}) {
        CAPTURE(verb);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"work.toml"}), std::runtime_error);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--config", L"work.toml"}), std::runtime_error);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--color-demo"}), std::runtime_error);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--edge", L"left"}), std::runtime_error);
    }
    for (auto verb : {L"+stop", L"+show-all", L"+adobe-list", L"+notification-activated", L"+smoke-test"}) {
        CAPTURE(verb);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--page", L"0"}), std::runtime_error);
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--isolated"}), std::runtime_error);
    }
    CHECK_THROWS_AS(parse({L"Launcher", L"--page", L"0"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"--edge", L"top"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"-Embedding"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+smoke-test", L"--output", L"image.png"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+stop", L"--output", L"stop.txt"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+adobe-list", L"--report"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+show-all", L"--test-ui"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview", L"--output", L"x.png", L"--report"}), std::runtime_error);
    for (auto old : {L"--stop", L"--smoke-test", L"--render-preview", L"--show-all", L"--adobe-cc-list"})
        CHECK_THROWS_AS(parse({L"Launcher", old}), std::runtime_error);
}

TEST_CASE("A preview requires a destination and the last valid setting wins", "[arguments]") {
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview", L"--output", L""}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview", L"--output", L"+stop"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+preview", L"--edge", L"bad", L"--edge", L"top",
        L"--output", L"x.png"}), std::runtime_error);
    const auto basic = parse({L"Launcher", L"+preview", L"--output", L"image.png"});
    CHECK(basic.preview_page == 0);
    CHECK_FALSE(basic.isolated);
    const auto preview = parse({L"Launcher", L"+preview", L"--edge", L"top", L"--output", L"a.png",
        L"--page", L"4", L"--config", L"work.toml", L"--page", L"0", L"--edge", L"left",
        L"--isolated", L"--output", L"b.png"});
    CHECK(preview.operation() == Operation::preview);
    CHECK(preview.offscreen());
    CHECK(preview.isolated);
    CHECK(preview.preview_page == 0);
    CHECK(preview.preview_edge == launcher::Edge::left);
    CHECK(preview.output == L"b.png");
    CHECK(preview.config == L"work.toml");
}

TEST_CASE("Reports open interactively or go to the last output file", "[arguments]") {
    const auto report = parse({L"Launcher", L"+show-all", L"--report", L"--report"});
    CHECK(report.operation() == Operation::show_all);
    CHECK(report.show_all_report);
    CHECK_FALSE(report.suppress_dialog());
    CHECK_FALSE(parse({L"Launcher", L"+show-all"}).show_all_report);
    const auto adobe = parse({L"Launcher", L"+adobe-list"});
    CHECK(adobe.operation() == Operation::list_adobe_cc);
    CHECK_FALSE(adobe.suppress_dialog());
    for (auto verb : {L"+show-all", L"+adobe-list"}) {
        const auto save = parse({L"Launcher", verb, L"--output", L"first", L"--output", L"my list.txt"});
        CHECK(save.output == L"my list.txt");
        CHECK(save.suppress_dialog());
        CHECK_THROWS_AS(parse({L"Launcher", verb, L"--output", L"--stop"}), std::runtime_error);
    }
    CHECK_THROWS_AS(parse({L"Launcher", L"+show-all", L"--output", L"list", L"--report"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"+show-all", L"--report", L"--output", L"list"}), std::runtime_error);
}

TEST_CASE("Profile sources cannot conflict or swallow a mode", "[arguments]") {
    for (auto filename : {LR"(.\--stop)", LR"(.\+supervised)", LR"(.\+stop)"}) {
        CHECK(parse({L"Launcher", filename}).config == filename);
        CHECK(parse({L"Launcher", L"--config", filename}).config == filename);
    }
    for (auto option : {L"+supervised", L"+unknown", L"+stop", L"--stop", L"-Embedding"})
        CHECK_THROWS_AS(parse({L"Launcher", L"--config", option}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"a.toml", L"--config", L"b.toml"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"--config", L"a.toml", L"b.toml"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"--color-demo", L"a.toml"}), std::runtime_error);
    CHECK_THROWS_AS(parse({L"Launcher", L"a.toml", L"--color-demo"}), std::runtime_error);
}

TEST_CASE("Unattended switches take effect only after successful validation", "[arguments]") {
    Arguments smoke;
    const wchar_t* valid[]{L"Launcher", L"+smoke-test"};
    smoke.read_command_line(valid);
    CHECK(smoke.suppress_dialog());

    Arguments malformed;
    const wchar_t* invalid[]{L"Launcher", L"+smoke-test", L"+adobe-list"};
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
        const wchar_t* argv[]{L"Launcher", L"+preview", L"--output", L"p.png", L"--page", value};
        REQUIRE_THROWS_AS(arguments.read_command_line(argv), std::runtime_error);
    }
    Arguments arguments;
    const wchar_t* argv[]{L"Launcher", L"+preview", L"--output", L"p.png", L"--page", L"18446744073709551615"};
    arguments.read_command_line(argv);
    CHECK(arguments.preview_page == std::numeric_limits<std::size_t>::max());
}

TEST_CASE("The optional reveal handle only applies to a dock", "[arguments]") {
    Arguments supervised;
    const wchar_t* operation[]{L"Launcher", L"+supervised(0xDeAdBeEf)", L"work.toml"};
    supervised.read_command_line(operation);
    CHECK(supervised.wait_before_reveal == 0xdeadbeef);
    CHECK(supervised.normal_dock());
    CHECK_THROWS_AS(parse({L"Launcher", L"+supervised(0x2a)", L"+smoke-test"}), std::runtime_error);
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
