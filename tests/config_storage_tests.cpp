// Launcher (testing) - tests/config_storage_tests.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#ifndef __INTELLISENSE__
#include "launcher/std_header_macros.hh"
import std;
import jmd.handle;
#include "launcher/seenthemall.hh"
#else
#include <atomic>
#include <barrier>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <jmd/handle.hpp>
#endif

#include "launcher/config_storage.hpp"
#include "launcher/file_lookup.hpp"
#include "launcher/resource_module.hpp"
#include "launcher/settings.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

namespace fs = std::filesystem;

constexpr std::string_view valid_default = R"toml(# Bundled default
schema_version = 1
[[tabs]]
name = "General"
items = [{ label = "Dummy", icon = { stock = "folder" } }]
)toml";

class TemporaryFixture {
public:
    TemporaryFixture() : parent_(fs::weakly_canonical(fs::temp_directory_path())) {
        static std::atomic<unsigned> sequence = 0;
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root_ = parent_ / ("LauncherConfigStorageTests-" +
                std::to_string(GetCurrentProcessId()) + "-" + std::to_string(stamp) + "-" +
                std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            std::error_code error;
            if (fs::create_directory(root_, error)) {
                return;
            }
            if (error && error != std::errc::file_exists) {
                throw std::runtime_error("Cannot create isolated configuration-storage fixture: " +
                                         error.message());
            }
        }
        throw std::runtime_error("Cannot allocate an isolated configuration-storage fixture");
    }

    TemporaryFixture(const TemporaryFixture&) = delete;
    TemporaryFixture& operator=(const TemporaryFixture&) = delete;

    ~TemporaryFixture() {
        std::error_code error;
        const auto resolved = fs::weakly_canonical(root_, error);
        // Verify the absolute target is the exact directory this fixture
        // exclusively created, under the chosen temporary parent.
        if (!error && resolved == root_ && resolved.parent_path() == parent_) {
            fs::remove_all(resolved, error);
        }
    }

    fs::path path(std::string_view name) const { return root_ / name; }

private:
    fs::path parent_;
    fs::path root_;
};

void write_bytes(const fs::path& path, std::string_view content) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.good());
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    file.close();
    REQUIRE(file.good());
}

std::string read_bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void require_only_configuration(const fs::path& directory) {
    std::size_t entries = 0;
    for (const auto& entry : fs::directory_iterator(directory)) {
        REQUIRE(entry.path().filename() == "Launcher.toml");
        ++entries;
    }
    REQUIRE(entries == 1);
}

class ExclusiveFileLock {
public:
    explicit ExclusiveFileLock(const fs::path& path)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ExclusiveFileLock(const ExclusiveFileLock&) = delete;
    ExclusiveFileLock& operator=(const ExclusiveFileLock&) = delete;
    ~ExclusiveFileLock() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }
    bool valid() const { return handle_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

class ReadOnlyFixtureFile {
public:
    explicit ReadOnlyFixtureFile(fs::path path)
        : path_(std::move(path)), original_attributes_(GetFileAttributesW(path_.c_str())) {
        if (original_attributes_ != INVALID_FILE_ATTRIBUTES) {
            applied_ = SetFileAttributesW(path_.c_str(),
                                          original_attributes_ | FILE_ATTRIBUTE_READONLY) != 0;
        }
    }
    ReadOnlyFixtureFile(const ReadOnlyFixtureFile&) = delete;
    ReadOnlyFixtureFile& operator=(const ReadOnlyFixtureFile&) = delete;
    ~ReadOnlyFixtureFile() {
        // Restore only this test's own template, before its fixture is removed.
        if (applied_) {
            SetFileAttributesW(path_.c_str(), original_attributes_);
        }
    }
    bool valid() const { return applied_; }
    DWORD readonly_attributes() const { return original_attributes_ | FILE_ATTRIBUTE_READONLY; }

private:
    fs::path path_;
    DWORD original_attributes_ = INVALID_FILE_ATTRIBUTES;
    bool applied_ = false;
};

fs::path installed_executable() {
    PWSTR program_files = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DONT_VERIFY, nullptr, &program_files);
    const auto executable = SUCCEEDED(result) ? fs::path(program_files) / L"Długosz/Launcher/Launcher.exe" : fs::path{};
    CoTaskMemFree(program_files);
    REQUIRE(SUCCEEDED(result));
    return executable;
}

} // namespace

TEST_CASE("First startup seeds and validates the user configuration", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user") / "nested";
    const auto source = std::string(valid_default) + "\n%STOP ===========examples below\nUnfinished example {\n";
    write_bytes(bundled, source);

    const auto result = launcher::ensure_user_configuration(directory, bundled);
    REQUIRE(result == directory / "Launcher.toml");
    REQUIRE(read_bytes(result) == source);
    REQUIRE(launcher::load_configuration(result).tabs[0].name == u8"General");
    require_only_configuration(directory);
}

TEST_CASE("An existing customized configuration is never overwritten", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    fs::create_directory(directory);
    const auto configuration = directory / "Launcher.toml";
    const std::string custom = "# Keep this comment and formatting\n[dock]\nedge='left'\n"
                               "[[tabs]]\nname='My Custom Tab'\n";
    write_bytes(configuration, custom);
    const auto original_time = fs::last_write_time(configuration);
    write_bytes(bundled, valid_default);

    REQUIRE(launcher::ensure_user_configuration(directory, bundled) == configuration);
    REQUIRE(read_bytes(configuration) == custom);
    REQUIRE(fs::last_write_time(configuration) == original_time);
    require_only_configuration(directory);
}

TEST_CASE("An existing malformed configuration is preserved without fallback or validation", "[config][storage]") {
    TemporaryFixture fixture;
    const auto directory = fixture.path("user");
    fs::create_directory(directory);
    const auto configuration = directory / "Launcher.toml";
    const std::string malformed = "[dock\nedge = 'left'\n";
    write_bytes(configuration, malformed);
    const auto original_time = fs::last_write_time(configuration);

    SECTION("Even when the bundled default is missing") {
        REQUIRE(launcher::ensure_user_configuration(directory, fixture.path("missing.toml")) ==
                configuration);
    }
    SECTION("Even when the bundled default is also malformed") {
        const auto bundled = fixture.path("invalid-default.toml");
        write_bytes(bundled, "tabs = 'invalid'\n");
        REQUIRE(launcher::ensure_user_configuration(directory, bundled) == configuration);
    }
    REQUIRE(read_bytes(configuration) == malformed);
    REQUIRE(fs::last_write_time(configuration) == original_time);
    REQUIRE_THROWS_AS(launcher::load_configuration(configuration), launcher::ConfigError);
    require_only_configuration(directory);
}

TEST_CASE("A missing or unreadable bundled default never publishes a user configuration", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    SECTION("Missing file") {
        REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                          launcher::ConfigError);
    }
    SECTION("File held without read sharing") {
        write_bytes(bundled, valid_default);
        ExclusiveFileLock lock(bundled);
        REQUIRE(lock.valid());
        REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                          launcher::ConfigError);
    }
    REQUIRE_FALSE(fs::exists(directory / "Launcher.toml"));
    REQUIRE(fs::is_empty(directory));
}

TEST_CASE("An invalid bundled default is rejected before publication", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    SECTION("Malformed TOML") {
        write_bytes(bundled, "[dock\nedge = 'left'\n");
    }
    SECTION("Invalid typed configuration") {
        write_bytes(bundled, "[dock]\nhover_delay_ms = -1\n[[tabs]]\nname='General'\n");
    }
    SECTION("Invalid fixed layout") {
        write_bytes(bundled, "[grid]\ncolumns=1\nrows=1\n[[tabs]]\nname='General'\n"
                            "items=[{label='One'}, {label='Two'}]\n");
    }
    REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                      launcher::ConfigError);
    REQUIRE_FALSE(fs::exists(directory / "Launcher.toml"));
    REQUIRE(fs::is_empty(directory));
}

TEST_CASE("Storage directory and destination collisions preserve existing content", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    write_bytes(bundled, valid_default);

    SECTION("The requested user directory is a file") {
        write_bytes(directory, "Leave this file alone");
        REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                          launcher::ConfigError);
        REQUIRE(read_bytes(directory) == "Leave this file alone");
    }
    SECTION("Launcher.toml is a directory") {
        fs::create_directories(directory / "Launcher.toml");
        write_bytes(directory / "Launcher.toml" / "sentinel.txt", "Preserve this directory");
        REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                          launcher::ConfigError);
        REQUIRE(read_bytes(directory / "Launcher.toml" / "sentinel.txt") ==
                "Preserve this directory");
    }
}

TEST_CASE("Concurrent first startups publish one complete configuration without clobbering", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    write_bytes(bundled, valid_default);
    std::barrier start(2);
    const auto initialize = [&] {
        start.arrive_and_wait();
        return launcher::ensure_user_configuration(directory, bundled);
    };
    auto first = std::async(std::launch::async, initialize);
    auto second = std::async(std::launch::async, initialize);
    const auto first_path = first.get();
    const auto second_path = second.get();

    REQUIRE(first_path == directory / "Launcher.toml");
    REQUIRE(second_path == first_path);
    REQUIRE(read_bytes(first_path) == valid_default);
    require_only_configuration(directory);
}

TEST_CASE("Selected configuration text remains authoritative after pathname replacement", "[config][storage][opened-file]") {
    TemporaryFixture fixture;
    const auto program = fixture.path("program");
    fs::create_directory(program);
    const auto path = program / "Launcher.toml";
    write_bytes(path, valid_default);
    const launcher::FileLookup files(program / "Launcher.exe", fixture.path("user"));
    auto source = launcher::resolve_configuration_source({}, files);
    REQUIRE(source);
    REQUIRE(*source->source.file_path() == path);
    // This is intentionally invalid TOML. Loading the retained source must not
    // go back to the pathname, even after it has been replaced.
    write_bytes(path, "[[ invalid replacement");
    const auto loaded = launcher::load_configuration_files(std::move(*source), files);
    REQUIRE(loaded.configuration.tabs.size() == 1);
    REQUIRE(loaded.configuration.tabs.front().name == u8"General");
}

TEST_CASE("Profile recovery publishes the parsed text only after successful startup", "[config][storage][recovery]") {
    TemporaryFixture fixture;
    const auto user = fixture.path("user");
    const auto directory = user / "Recovery";
    const auto path = fixture.path("Launcher.toml");
    const launcher::FileLookup files(fixture.path("Launcher.exe"), user, path.parent_path(), true);
    write_bytes(path, valid_default);
    launcher::ProfileRecovery startup(user);
    const auto loaded = startup.load(files.read_text(path), files, true);
    REQUIRE(loaded.configuration.tabs.front().name == u8"General");
    REQUIRE_FALSE(fs::exists(directory));
    const std::string broken = "# error on line two\nbroken = [";
    write_bytes(path, broken);
    startup.publish(files);
    const auto saved = fs::directory_iterator(directory)->path();
    REQUIRE(read_bytes(saved) == valid_default);
    REQUIRE(read_bytes(path) == broken);

    SECTION("a live reload must fail even with a good copy") {
        launcher::ProfileRecovery reload(user);
        REQUIRE_THROWS_AS(reload.load(files.read_text(path), files, false), launcher::ConfigError);
        CHECK(read_bytes(saved) == valid_default);
    }
    SECTION("a fresh start retains the original location and leaves both files alone") {
        auto stamp = fs::last_write_time(saved);
        launcher::ProfileRecovery retry(user);
        const auto recovered = retry.load(files.read_text(path), files, true);
        REQUIRE(recovered.configuration.tabs.front().name == u8"General");
        REQUIRE(retry.problem());
        CHECK(retry.problem()->source_file == path);
        CHECK(retry.problem()->source_line == 2);
        CHECK(retry.problem()->source_column == 11);
        retry.publish(files);
        CHECK(fs::last_write_time(saved) == stamp);
        CHECK(read_bytes(path) == broken);
        const std::string corrected = "[[tabs]]\nname = 'Corrected'\nitems = []\n";
        write_bytes(path, corrected);
        {
            launcher::ProfileRecovery canceled(user);
            canceled.load(files.read_text(path), files, false);
        }
        CHECK(read_bytes(saved) == valid_default);
        launcher::ProfileRecovery replacement(user);
        replacement.load(files.read_text(path), files, false);
        replacement.publish(files);
        CHECK(read_bytes(saved) == corrected);
        CHECK(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}) == 1);
    }
    SECTION("the same filename in another folder has independent contents") {
        const auto other = fixture.path("other/Launcher.toml");
        fs::create_directory(other.parent_path());
        write_bytes(other, broken);
        launcher::ProfileRecovery second(user);
        REQUIRE_THROWS_AS(second.load(files.read_text(other), files, true), launcher::ConfigError);
        write_bytes(other, "[[tabs]]\nname = 'Other'\nitems = []\n");
        second.load(files.read_text(other), files, true);
        second.publish(files);
        write_bytes(other, broken);
        CHECK(second.load(files.read_text(other), files, true).configuration.tabs.front().name == u8"Other");
        CHECK(read_bytes(saved) == valid_default);
        CHECK(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}) == 2);
    }
    SECTION("an unusable copy cannot obscure the original failure") {
        write_bytes(saved, "bad = [");
        launcher::ProfileRecovery retry(user);
        try {
            retry.load(files.read_text(path), files, true);
            FAIL("Expected both attempts to fail");
        } catch (const launcher::ConfigError& error) {
            CHECK(error.source_file == path);
            CHECK(error.source_line == 2);
            CHECK(error.source_column == 11);
            CHECK(std::string_view(error.what()).contains("last working copy"));
        }
        CHECK(read_bytes(path) == broken);
        CHECK(read_bytes(saved) == "bad = [");
    }
    SECTION("a failed replacement leaves the previous copy and no staging files") {
        write_bytes(path, "[[tabs]]\nname = 'Other'\nitems = []\n");
        launcher::ProfileRecovery replacement(user);
        replacement.load(files.read_text(path), files, true);
        auto lock = jmd::hold(CreateFileW(saved.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        REQUIRE(lock);
        REQUIRE_THROWS_AS(replacement.publish(files), launcher::ConfigError);
        lock.reset();
        CHECK(read_bytes(saved) == valid_default);
        CHECK(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}) == 1);
    }
}

TEST_CASE("Configuration loaders reject embedded NUL before resolving a filename", "[config][storage][arguments]") {
    TemporaryFixture fixture;
    const auto path = fixture.path("existing.toml");
    write_bytes(path, valid_default);
    auto invalid_name = path.native();
    invalid_name.push_back(L'\0');
    invalid_name += L"different-file.toml";
    const fs::path invalid_path(std::move(invalid_name));

    SECTION("Single-configuration convenience loader") {
        const auto loaded = launcher::load_configuration(path);
        REQUIRE(loaded.tabs.size() == 1);
        REQUIRE(loaded.tabs.front().name == u8"General");
        REQUIRE_THROWS_AS(launcher::load_configuration(invalid_path), launcher::ConfigError);
    }
    SECTION("Three-argument configuration-files loader") {
        const auto loaded = launcher::load_configuration_files(path, {}, {});
        REQUIRE(loaded.configuration.tabs.size() == 1);
        REQUIRE(loaded.configuration.tabs.front().name == u8"General");
        REQUIRE_THROWS_AS(launcher::load_configuration_files(invalid_path, {}, {}), launcher::ConfigError);
    }
}

TEST_CASE("Configuration arguments use uniform lookup without creating explicit files", "[config][storage][arguments]") {
    TemporaryFixture fixture;
    const auto user = fixture.path("user") / L"D\u0142ugosz" / L"Launcher";
    const auto program = fixture.path("program");
    fs::create_directory(program);
    const auto bundled = program / "Launcher.default.toml";
    write_bytes(bundled, valid_default);
    const launcher::FileLookup files(program / "Launcher.exe", user);

    SECTION("Omitted or empty selects and seeds the normal default") {
        const auto source = launcher::resolve_configuration_source({}, files);
        REQUIRE(source);
        const auto path = *source->source.file_path();
        REQUIRE(path == program / "Launcher.toml");
        REQUIRE(jmd::operator+(source->text) == valid_default);
        REQUIRE(read_bytes(path) == valid_default);
        write_bytes(path, "# My existing settings\n");
        const auto existing = launcher::resolve_configuration_source({}, files);
        REQUIRE(existing);
        REQUIRE(*existing->source.file_path() == path);
        REQUIRE(existing->text == u8"# My existing settings\n");
        REQUIRE(read_bytes(path) == "# My existing settings\n");
    }
    SECTION("Absolute selects that file without seeding user settings") {
        const auto explicit_path = fixture.path("absolute.toml");
        REQUIRE_THROWS_AS(launcher::resolve_configuration_source(explicit_path, files), launcher::ConfigError);
        write_bytes(explicit_path, "# explicit\n");
        const auto source = launcher::resolve_configuration_source(explicit_path, files);
        REQUIRE(source);
        REQUIRE(*source->source.file_path() == explicit_path);
        REQUIRE(source->text == u8"# explicit\n");
        REQUIRE_FALSE(fs::exists(user));
    }
    SECTION("Relative preserves its subtree beneath the search roots") {
        fs::create_directories(user / "test configs");
        write_bytes(user / "test configs" / "alternate.toml", "# alternate\n");
        const auto source = launcher::resolve_configuration_source("test configs/alternate.toml", files);
        REQUIRE(source);
        REQUIRE(*source->source.file_path() == user / "test configs" / "alternate.toml");
        REQUIRE(source->text == u8"# alternate\n");
        REQUIRE_THROWS_AS(launcher::resolve_configuration_source("Launcher.toml", files), launcher::ConfigError);
        REQUIRE_FALSE(fs::exists(program / "Launcher.toml"));
    }
    SECTION("Ambiguous Windows drive-relative paths report an error") {
        REQUIRE_THROWS_AS(launcher::resolve_configuration_source("C:alternate.toml", files), launcher::ConfigError);
        REQUIRE_THROWS_AS(launcher::resolve_configuration_source("\\alternate.toml", files), launcher::ConfigError);
    }
}

TEST_CASE("A read-only bundled default seeds editable settings and stays unchanged", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    write_bytes(bundled, valid_default);
    ReadOnlyFixtureFile readonly_default(bundled);
    REQUIRE(readonly_default.valid());

    const auto configuration = launcher::ensure_user_configuration(directory, bundled);
    const auto user_attributes = GetFileAttributesW(configuration.c_str());
    REQUIRE(user_attributes != INVALID_FILE_ATTRIBUTES);
    REQUIRE((user_attributes & FILE_ATTRIBUTE_READONLY) == 0);
    REQUIRE(GetFileAttributesW(bundled.c_str()) == readonly_default.readonly_attributes());
    REQUIRE(read_bytes(bundled) == valid_default);

    const std::string customized = "# User can customize this file\n" + std::string(valid_default);
    write_bytes(configuration, customized);
    REQUIRE(read_bytes(configuration) == customized);
    REQUIRE(read_bytes(bundled) == valid_default);
    require_only_configuration(directory);
}

TEST_CASE("An invalid read-only default leaves no published configuration or staging files", "[config][storage]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled.toml");
    const auto directory = fixture.path("user");
    const std::string malformed = "[dock\nedge='left'\n";
    write_bytes(bundled, malformed);
    ReadOnlyFixtureFile readonly_default(bundled);
    REQUIRE(readonly_default.valid());

    REQUIRE_THROWS_AS(launcher::ensure_user_configuration(directory, bundled),
                      launcher::ConfigError);
    REQUIRE_FALSE(fs::exists(directory / "Launcher.toml"));
    REQUIRE(fs::is_empty(directory));
    REQUIRE(GetFileAttributesW(bundled.c_str()) == readonly_default.readonly_attributes());
    REQUIRE(read_bytes(bundled) == malformed);
}

TEST_CASE("The portable color demo keeps its original configuration and sibling runtime", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto program = fixture.path("portable");
    const auto user = fixture.path("user");
    fs::create_directories(program / "examples");
    const auto bundled = program / "examples" / "demo_many_colors.toml";
    write_bytes(bundled, valid_default);
    const launcher::FileLookup files(program / "Launcher.exe", user);
    REQUIRE(files.portable());
    const auto runtime = files.runtime_path(bundled);
    const std::string original_runtime = "[dock]\nposition=0.37\n";
    write_bytes(runtime, original_runtime);

    REQUIRE(launcher::resolve_color_demo_configuration(bundled, files) == bundled);
    REQUIRE(read_bytes(bundled) == valid_default);
    REQUIRE(read_bytes(runtime) == original_runtime);
    REQUIRE(launcher::load_runtime_adjustments(runtime, files).edge_position == 0.37);
    REQUIRE_FALSE(fs::exists(user));
    REQUIRE_THROWS_AS(launcher::resolve_color_demo_configuration(program / "missing.toml", files), launcher::ConfigError);
    REQUIRE_FALSE(fs::exists(user));
}

TEST_CASE("Configuration recovery chooses the installed starter only in installed mode", "[config][storage][installed-starter]") {
    TemporaryFixture fixture;
    const auto program = fixture.path("program");
    const auto user = fixture.path("user");
    fs::create_directory(program);
    const auto portable_template = program / "Launcher.default.toml";
    const auto installed_template = program / "Launcher.installed.default.toml";
    const auto portable_text = "# Portable starter\n" + std::string(valid_default);
    const auto installed_text = "# Installed starter\n" + std::string(valid_default) +
        "\n[[tabs]]\nname='Demo'\nitems=[{target='$SELF'}]\n";
    write_bytes(portable_template, portable_text);
    write_bytes(installed_template, installed_text);
    fs::create_directory(program / "examples");
    const auto demo_template = program / "examples" / "demo_many_colors.toml";
    const auto demo_text = "# Personal demo seed\n" + std::string(valid_default);
    write_bytes(demo_template, demo_text);
    const auto bundled_icons = program / "examples" / "Icons";
    fs::create_directories(bundled_icons / "nested");
    write_bytes(bundled_icons / "many-colors.svg", "<svg/>");
    write_bytes(bundled_icons / "desktop.ini", "[.ShellClassInfo]\r\nIconFile=folder-icons.ico\r\nIconIndex=0\r\n");
    write_bytes(bundled_icons / "folder-icons.ico", std::string_view("\0\1\0\2", 4));
    write_bytes(bundled_icons / "nested" / "sample.svg", "<svg><!-- nested --></svg>");
    const auto demo_configuration = user / "Demos" / "demo_many_colors.toml";
    const launcher::FileLookup installed_files(installed_executable(), user);
    const launcher::FileLookup portable_files(program / "Launcher.exe", user);
    fs::path result;
    SECTION("Installed recovery uses the installed variant") {
        result = launcher::ensure_user_configuration(user, portable_template, installed_files);
        REQUIRE(read_bytes(result) == installed_text);
        REQUIRE(read_bytes(demo_configuration).find("All bundled color names") != std::string::npos);
        const auto icons = user / "Icons";
        for (const auto& file : {"many-colors.svg", "desktop.ini", "folder-icons.ico", "nested/sample.svg"}) {
            REQUIRE(read_bytes(icons / file) == read_bytes(bundled_icons / file));
        }
        constexpr DWORD ini_flags = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
        REQUIRE((GetFileAttributesW((icons / "desktop.ini").c_str()) & ini_flags) == ini_flags);
        REQUIRE((GetFileAttributesW(icons.c_str()) & FILE_ATTRIBUTE_READONLY) != 0);
        REQUIRE_FALSE(fs::exists(installed_files.runtime_path(demo_configuration)));
        const auto loaded = launcher::load_configuration_files(result, installed_files);
        const auto executable = installed_files.executable().u8string();
        REQUIRE(loaded.configuration.tabs.back().items.front().launch->target == executable);
    }
    SECTION("Portable first use retains the original portable starter") {
        result = launcher::ensure_user_configuration(user, portable_template, portable_files);
        REQUIRE(read_bytes(result) == portable_text);
        REQUIRE_FALSE(fs::exists(user / "Demos"));
        REQUIRE_FALSE(fs::exists(user / "Icons"));
    }
    SECTION("An older installed payload falls back when no installed variant exists") {
        fs::remove(installed_template);
        result = launcher::ensure_user_configuration(user, portable_template, installed_files);
        REQUIRE(read_bytes(result) == portable_text);
        REQUIRE_FALSE(fs::exists(user / "Demos"));
    }
    SECTION("Other template names retain their exact source") {
        const auto other_template = program / "demo_many_colors.toml";
        write_bytes(other_template, portable_text);
        result = launcher::ensure_user_configuration(user, other_template, installed_files);
        REQUIRE(read_bytes(result) == portable_text);
    }
    SECTION("An existing user configuration is preserved without reading templates") {
        fs::create_directory(user);
        const auto existing = user / "Launcher.toml";
        write_bytes(existing, "# Preserve an unfinished personal edit\n[tabs\n");
        fs::remove(installed_template);
        fs::create_directory(installed_template);
        result = launcher::ensure_user_configuration(user, portable_template, installed_files);
        REQUIRE(result == existing);
        REQUIRE(read_bytes(result) == "# Preserve an unfinished personal edit\n[tabs\n");
    }
    SECTION("A present invalid installed starter never selects the portable fallback") {
        write_bytes(installed_template, "[tabs\n");
        REQUIRE_THROWS_AS(launcher::ensure_user_configuration(user, portable_template, installed_files), launcher::ConfigError);
        REQUIRE_FALSE(fs::exists(user / "Launcher.toml"));
    }
    SECTION("Installed recovery preserves an existing edited demo and runtime") {
        fs::create_directories(demo_configuration.parent_path());
        write_bytes(demo_configuration, "# Preserve edited demo\n[tabs\n");
        const auto runtime = installed_files.runtime_path(demo_configuration);
        write_bytes(runtime, "[dock]\nposition=0.27\n");
        result = launcher::ensure_user_configuration(user, portable_template, installed_files);
        REQUIRE(read_bytes(result) == installed_text);
        REQUIRE(read_bytes(demo_configuration) == "# Preserve edited demo\n[tabs\n");
        REQUIRE(read_bytes(runtime) == "[dock]\nposition=0.27\n");
    }
    SECTION("A missing installed demo file uses the embedded default") {
        fs::remove(demo_template);
        result = launcher::ensure_user_configuration(user, portable_template, installed_files);
        REQUIRE(read_bytes(result) == installed_text);
        REQUIRE(fs::exists(demo_configuration));
    }
    REQUIRE(read_bytes(portable_template) == portable_text);
}

TEST_CASE("Starter icon recovery finishes the folder attributes only for the bundled desktop.ini", "[config][storage][installed-starter]") {
    TemporaryFixture fixture;
    const auto examples = fixture.path("examples");
    const auto bundled_demo = examples / "demo_many_colors.toml";
    const auto bundled_icons = examples / "Icons";
    fs::create_directories(bundled_icons);
    constexpr std::string_view bundled_ini = "[.ShellClassInfo]\r\nIconFile=folder-icons.ico\r\nIconIndex=0\r\n";
    write_bytes(bundled_icons / "desktop.ini", bundled_ini);
    const auto user = fixture.path("user");
    const auto icons = user / "Icons";
    const auto ini = icons / "desktop.ini";
    const launcher::FileLookup files(installed_executable(), user);
    const auto seed = [&] {
        REQUIRE(launcher::resolve_color_demo_configuration(bundled_demo, files) == user / "Demos" / "demo_many_colors.toml");
    };
    constexpr DWORD staged_flags = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;

    SECTION("Retry after the file was published before the folder attribute was set") {
        seed();
        const DWORD ini_before = GetFileAttributesW(ini.c_str());
        REQUIRE(ini_before != INVALID_FILE_ATTRIBUTES);
        REQUIRE((ini_before & staged_flags) == staged_flags);
        const DWORD folder_before = GetFileAttributesW(icons.c_str());
        REQUIRE(folder_before != INVALID_FILE_ATTRIBUTES);
        REQUIRE((folder_before & FILE_ATTRIBUTE_READONLY) != 0);
        REQUIRE(SetFileAttributesW(icons.c_str(), (folder_before & ~FILE_ATTRIBUTE_READONLY) | FILE_ATTRIBUTE_HIDDEN));
        const DWORD interrupted = GetFileAttributesW(icons.c_str());
        REQUIRE(interrupted != INVALID_FILE_ATTRIBUTES);
        REQUIRE((interrupted & FILE_ATTRIBUTE_READONLY) == 0);

        seed();
        REQUIRE(GetFileAttributesW(icons.c_str()) == (interrupted | FILE_ATTRIBUTE_READONLY));
        REQUIRE(GetFileAttributesW(ini.c_str()) == ini_before);
        REQUIRE(read_bytes(ini) == bundled_ini);
    }
    SECTION("An Explorer-style customized file with the staging flags stays intact") {
        constexpr std::string_view custom_ini = "[.ShellClassInfo]\r\nIconFile=custom-icons.ico\r\nIconIndex=0\r\n";
        static_assert(custom_ini.size() == bundled_ini.size());
        fs::create_directories(icons);
        write_bytes(ini, custom_ini);
        REQUIRE(SetFileAttributesW(ini.c_str(), staged_flags));
        const DWORD folder_before = GetFileAttributesW(icons.c_str());
        const DWORD ini_before = GetFileAttributesW(ini.c_str());

        seed();
        REQUIRE(GetFileAttributesW(icons.c_str()) == folder_before);
        REQUIRE(GetFileAttributesW(ini.c_str()) == ini_before);
        REQUIRE(read_bytes(ini) == custom_ini);
    }
    SECTION("An unmarked copy with the bundled content stays intact") {
        fs::create_directories(icons);
        write_bytes(ini, bundled_ini);
        const DWORD folder_before = GetFileAttributesW(icons.c_str());
        const DWORD ini_before = GetFileAttributesW(ini.c_str());

        seed();
        REQUIRE(GetFileAttributesW(icons.c_str()) == folder_before);
        REQUIRE(GetFileAttributesW(ini.c_str()) == ini_before);
        REQUIRE(read_bytes(ini) == bundled_ini);
    }
}

TEST_CASE("The installed color demo seeds an editable isolated profile and saves its own position", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled-demo.toml");
    const auto user = fixture.path("user");
    fs::create_directory(user);
    const std::string personal = "# Preserve the normal personal configuration\n";
    const std::string personal_runtime = "# Preserve normal saved sizes and position\n";
    write_bytes(user / "Launcher.toml", personal);
    write_bytes(user / "Launcher.runtime.toml", personal_runtime);
    const auto source = std::string(valid_default) + "\n# Preserve bundled formatting and comments\n";
    write_bytes(bundled, source);
    ReadOnlyFixtureFile readonly_demo(bundled);
    REQUIRE(readonly_demo.valid());
    const launcher::FileLookup files(installed_executable(), user);
    REQUIRE_FALSE(files.portable());

    const auto configuration = launcher::resolve_color_demo_configuration(bundled, files);
    REQUIRE(configuration == user / "Demos" / "demo_many_colors.toml");
    launcher::ResourceModule module(nullptr);
    const auto embedded = module.FetchText(std::uint16_t{10}, u8"DEMO_CONFIGURATION");
    REQUIRE(read_bytes(configuration) == embedded);
    REQUIRE(std::distance(fs::directory_iterator(configuration.parent_path()), fs::directory_iterator{}) == 1);
    const auto attributes = GetFileAttributesW(configuration.c_str());
    REQUIRE(attributes != INVALID_FILE_ATTRIBUTES);
    REQUIRE((attributes & FILE_ATTRIBUTE_READONLY) == 0);
    const auto runtime = files.runtime_path(configuration);
    REQUIRE(runtime == configuration.parent_path() / "demo_many_colors.runtime.toml");
    launcher::RuntimeAdjustments moved;
    moved.edge_position = 0.23;
    moved.icon_spacing_dip = 4.5;
    launcher::save_runtime_adjustments(runtime, moved, files);
    REQUIRE(launcher::load_runtime_adjustments(runtime, files).edge_position == moved.edge_position);
    REQUIRE(read_bytes(configuration) == embedded);
    REQUIRE(read_bytes(user / "Launcher.toml") == personal);
    REQUIRE(read_bytes(user / "Launcher.runtime.toml") == personal_runtime);
    REQUIRE(GetFileAttributesW(bundled.c_str()) == readonly_demo.readonly_attributes());
    REQUIRE(read_bytes(bundled) == source);
    REQUIRE_FALSE(fs::exists(files.runtime_path(bundled)));
}

TEST_CASE("Repeated installed color demos preserve edits and runtime even without their template", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto user = fixture.path("user");
    const auto directory = user / "Demos";
    fs::create_directories(directory);
    const auto configuration = directory / "demo_many_colors.toml";
    const auto runtime = directory / "demo_many_colors.runtime.toml";
    const std::string customized = "# Preserve even an unfinished user edit\n[tabs\n";
    const std::string saved = "[dock]\nposition=0.19\n";
    const std::string personal = "# Preserve my main configuration\n";
    const std::string personal_runtime = "# Preserve my main runtime settings\n";
    write_bytes(configuration, customized);
    write_bytes(runtime, saved);
    write_bytes(user / "Launcher.toml", personal);
    write_bytes(user / "Launcher.runtime.toml", personal_runtime);
    const auto original_time = fs::last_write_time(configuration);
    const launcher::FileLookup files(installed_executable(), user);

    REQUIRE(launcher::resolve_color_demo_configuration(fixture.path("missing-demo.toml"), files) == configuration);
    REQUIRE(read_bytes(configuration) == customized);
    REQUIRE(read_bytes(runtime) == saved);
    REQUIRE(fs::last_write_time(configuration) == original_time);
    REQUIRE(read_bytes(user / "Launcher.toml") == personal);
    REQUIRE(read_bytes(user / "Launcher.runtime.toml") == personal_runtime);
}

TEST_CASE("An existing installed demo source restores its missing icon without changing settings", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto user = fixture.path("user");
    const auto configuration = user / "Demos" / "demo_many_colors.toml";
    const auto runtime = user / "Demos" / "demo_many_colors.runtime.toml";
    const auto icon = user / "Icons" / "many-colors.svg";
    const auto icons = fixture.path("Icons");
    fs::create_directory(icons);
    write_bytes(icons / "many-colors.svg", "<svg><!-- bundled --></svg>");
    fs::create_directories(configuration.parent_path());
    const std::string customized = "# Keep my unfinished edit\n[tabs\n";
    const std::string saved = "[dock]\nposition=0.19\n";
    write_bytes(configuration, customized);
    write_bytes(runtime, saved);
    const auto original_time = fs::last_write_time(configuration);
    const launcher::FileLookup files(installed_executable(), user);
    REQUIRE_FALSE(fs::exists(icon));

    const auto source = launcher::resolve_color_demo_source(fixture.path("missing-demo.toml"), files);
    REQUIRE(*source.source.file_path() == configuration);
    REQUIRE(jmd::operator+(source.text) == customized);
    REQUIRE(read_bytes(configuration) == customized);
    REQUIRE(fs::last_write_time(configuration) == original_time);
    REQUIRE(read_bytes(runtime) == saved);
    REQUIRE(read_bytes(icon) == read_bytes(icons / "many-colors.svg"));

    write_bytes(icon, "# Keep my customized icon\n");
    REQUIRE(jmd::operator+(launcher::resolve_color_demo_source(fixture.path("missing-demo.toml"), files).text) == customized);
    REQUIRE(read_bytes(icon) == "# Keep my customized icon\n");
    REQUIRE_FALSE(fs::exists(user / "Launcher.toml"));
    REQUIRE_FALSE(fs::exists(user / "Launcher.runtime.toml"));
}

TEST_CASE("Legacy installed demo migration keeps edits and saved position", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto user = fixture.path("user");
    const auto legacy = user / "Demos" / "ManyColors" / "Launcher.toml";
    fs::create_directories(legacy.parent_path());
    const std::string edited = "# Preserve my unfinished demo edit\n[tabs\n";
    const std::string runtime = "[dock]\nposition=0.37\n";
    write_bytes(legacy, edited);
    write_bytes(legacy.parent_path() / "Launcher.runtime.toml", runtime);
    const launcher::FileLookup files(installed_executable(), user);
    const auto migrated = launcher::resolve_color_demo_configuration(fixture.path("absent-source.toml"), files);
    REQUIRE(migrated == user / "Demos" / "demo_many_colors.toml");
    REQUIRE(read_bytes(migrated) == edited);
    REQUIRE(read_bytes(files.runtime_path(migrated)) == runtime);
    REQUIRE(read_bytes(legacy) == edited);
}

TEST_CASE("Installed demo creation does not read program directory examples", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled-demo.toml");
    const auto user = fixture.path("user");
    const auto directory = user / "Demos";
    const launcher::FileLookup files(installed_executable(), user);

    SECTION("Missing template") {
        REQUIRE(fs::exists(launcher::resolve_color_demo_configuration(bundled, files)));
    }
    SECTION("Invalid template") {
        write_bytes(bundled, "[dock\nedge='left'\n");
        REQUIRE(fs::exists(launcher::resolve_color_demo_configuration(bundled, files)));
    }
    SECTION("Unreadable template") {
        write_bytes(bundled, valid_default);
        ExclusiveFileLock lock(bundled);
        REQUIRE(lock.valid());
        REQUIRE(fs::exists(launcher::resolve_color_demo_configuration(bundled, files)));
    }
    REQUIRE(fs::exists(directory / "demo_many_colors.toml"));
    REQUIRE_FALSE(fs::exists(user / "Icons"));
    REQUIRE_FALSE(fs::exists(directory / "demo_many_colors.runtime.toml"));
    REQUIRE_FALSE(fs::exists(user / "Launcher.toml"));
    REQUIRE_FALSE(fs::exists(user / "Launcher.runtime.toml"));
}

TEST_CASE("The color demo requires a real user directory in installed mode", "[config][storage][color-demo]") {
    TemporaryFixture fixture;
    const auto bundled = fixture.path("bundled-demo.toml");
    write_bytes(bundled, valid_default);
    const launcher::FileLookup files(installed_executable(), {});
    REQUIRE_FALSE(files.portable());
    REQUIRE_THROWS_AS(launcher::resolve_color_demo_configuration(bundled, files), launcher::ConfigError);
    REQUIRE(read_bytes(bundled) == valid_default);
}
