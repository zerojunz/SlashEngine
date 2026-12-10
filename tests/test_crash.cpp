// Crash reports (slash/platform/crash.hpp): a report written on demand and one a real fault
// writes, then crash.analyze grouping reports and naming the cause in the game's sources.

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/platform/crash.hpp"
#include "slash/platform/file.hpp"
#include "slash/runtime/game.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#define SLASH_TEST_FORK 1
#endif

namespace command = slash::command;
namespace json = slash::json;
namespace platform = slash::platform;
namespace runtime = slash::runtime;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return parsed.value();
}

std::string fresh(const std::string& name) {
    std::filesystem::remove_all(name);
    return name;
}

std::vector<std::string> reports_in(const std::string& folder) {
    std::vector<std::string> out;
    if (auto files = platform::list_files(folder); files) {
        for (const std::string& file : files.value()) {
            if (file.ends_with(".crash.json")) {
                out.push_back(folder + "/" + file);
            }
        }
    }
    return out;
}

json::Value read_json(const std::string& path) {
    auto text = platform::read_file(path);
    REQUIRE(text.ok());
    return parse(text.value());
}

// Restores whatever the test found: no handler.
struct Uninstall {
    Uninstall() = default;
    Uninstall(const Uninstall&) = delete;
    Uninstall& operator=(const Uninstall&) = delete;
    Uninstall(Uninstall&&) = delete;
    Uninstall& operator=(Uninstall&&) = delete;
    ~Uninstall() { platform::uninstall_crash_handler(); }
};

} // namespace

TEST_CASE("A crash report written on demand has the game, the stack and the last log lines") {
    platform::uninstall_crash_handler();
    CHECK_FALSE(platform::crash_handler_installed());
    CHECK_FALSE(platform::write_crash_report("test").ok());

    const std::string folder = fresh("crash_reports_demand");
    const Uninstall uninstall;
    platform::install_crash_handler(
        {.folder = folder, .game = "Crasher", .game_version = "1.2.3", .log_lines = 4});
    CHECK(platform::crash_handler_installed());
    for (int i = 0; i < 6; ++i) {
        slash::log::info("before the crash", {{"step", i}});
    }
    auto written = platform::write_crash_report("test \"quoted\"");
    REQUIRE_MESSAGE(written.ok(), (written.ok() ? std::string() : written.error().message));
    CHECK(written.value().starts_with(folder + "/crash-"));
    CHECK(written.value().ends_with(".crash.json"));

    const json::Value report = read_json(written.value());
    CHECK(report.find("format")->as_int() == platform::kCrashFormat);
    CHECK(report.find("reason")->as_string() == "test \"quoted\"");
    CHECK(report.find("game")->as_string() == "Crasher");
    CHECK(report.find("game_version")->as_string() == "1.2.3");
    CHECK_FALSE(report.find("engine")->as_string().empty());
    CHECK_FALSE(report.find("platform")->as_string().empty());
    CHECK(report.find("time")->as_string().size() == 20);
    // The last four lines, oldest first.
    const json::Array& lines = report.find("log")->as_array();
    REQUIRE(lines.size() == 4);
    CHECK(lines.front().as_string().find(R"("step":2)") != std::string::npos);
    CHECK(lines.back().as_string().find(R"("step":5)") != std::string::npos);
#if !defined(__EMSCRIPTEN__)
    // The stack starts in this test, which the test program holds.
    const json::Array& frames = report.find("frames")->as_array();
    REQUIRE_FALSE(frames.empty());
    CHECK(frames.front().find("module")->as_string().find("slash_tests") != std::string::npos);
#endif

    platform::uninstall_crash_handler();
    CHECK_FALSE(platform::crash_handler_installed());
    CHECK_FALSE(platform::write_crash_report("test").ok());
}

#if defined(SLASH_TEST_FORK)
TEST_CASE("A fault writes a crash report, then the process dies of it as it would have") {
    const std::string folder = fresh("crash_reports_fault");
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        // The child dies of the fault, with no test framework's handler after ours.
        std::signal(SIGSEGV, SIG_DFL);
        std::signal(SIGBUS, SIG_DFL);
        platform::install_crash_handler(
            {.folder = folder, .game = "Faulty", .game_version = "1.0.0"});
        slash::log::info("about to fault");
        volatile int* nowhere = nullptr;
        *nowhere = 1; // NOLINT(clang-analyzer-core.NullDereference): the crash under test
        _exit(0);
    }
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFSIGNALED(status));
    CHECK((WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS));

    const std::vector<std::string> reports = reports_in(folder);
    REQUIRE(reports.size() == 1);
    const json::Value report = read_json(reports.front());
    const std::string reason = report.find("reason")->as_string();
    CHECK((reason == "SIGSEGV" || reason == "SIGBUS"));
    CHECK(report.find("game")->as_string() == "Faulty");
    CHECK(report.find("log")->as_array().back().as_string().find("about to fault") !=
          std::string::npos);
    const json::Array& frames = report.find("frames")->as_array();
    REQUIRE_FALSE(frames.empty());
    CHECK(frames.front().find("module")->as_string().find("slash_tests") != std::string::npos);
}
#endif

TEST_CASE("A headless game catches crashes into the project's crash folder until it ends") {
    const std::string root = fresh("crash_reports_game");
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(
        platform::write_file(root + "/main.scene.json", R"({"entities": {}, "format": 1})").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "Crashy", "version": "0.4.0",)"
                                 R"( "main_scene": "main.scene.json"})")
                .ok());
    {
        auto game = runtime::Game::start({.data_dir = root, .headless = true, .max_ticks = 1});
        REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
        CHECK(platform::crash_handler_installed());
        auto written = platform::write_crash_report("test");
        REQUIRE(written.ok());
        CHECK(written.value().starts_with(platform::project_crash_folder(root)));
        const json::Value report = read_json(written.value());
        CHECK(report.find("game")->as_string() == "Crashy");
        CHECK(report.find("game_version")->as_string() == "0.4.0");
    }
    CHECK_FALSE(platform::crash_handler_installed());
    CHECK(platform::project_crash_folder("game") == "game/.slash/crashes/");
}

namespace {

// A report as a game writes one, with frames of (module, offset, symbol).
std::string synthetic(std::string_view reason, std::string_view time, std::string_view version,
                      std::string_view frames) {
    return R"({"format": 1, "reason": ")" + std::string(reason) + R"(", "time": ")" +
           std::string(time) + R"(", "game": "Crashy", "game_version": ")" + std::string(version) +
           R"(", "engine": "0.1.0", "platform": "linux", "arch": "x86_64", "frames": [)" +
           std::string(frames) + R"(], "log": ["one", "two"]})";
}

} // namespace

TEST_CASE("crash.analyze groups reports by cause and names the function in the game's code") {
    const std::string root = fresh("crash_analyze");
    REQUIRE(platform::create_directories(root + "/src").ok());
    REQUIRE(platform::create_directories(root + "/.slash/crashes").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "Crashy", "version": "1.0.0",)"
                                 R"( "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(platform::write_file(root + "/src/enemy.cpp", "#include \"enemy.hpp\"\n"
                                                          "\n"
                                                          "namespace game {\n"
                                                          "\n"
                                                          "void Enemy::update(float dt) {\n"
                                                          "    target_->hit(dt);\n"
                                                          "}\n"
                                                          "\n"
                                                          "} // namespace game\n")
                .ok());
    // A fault in the C library, called from the game's Enemy::update, twice; an abort once.
    const std::string fault =
        R"({"module": "/lib/libc.so.6", "offset": 1000, "symbol": "memcpy"},)"
        R"({"module": "/game/libgame.so", "offset": 2000, "symbol": "_ZN4game5Enemy6updateEf"},)"
        R"({"module": "/game/slash-game", "offset": 3000})";
    const std::string abort = R"({"module": "/lib/libc.so.6", "offset": 500, "symbol": "abort"},)"
                              R"({"module": "/game/libgame.so", "offset": 4000})";
    const std::string crashes = root + "/.slash/crashes/";
    REQUIRE(platform::write_file(crashes + "crash-1-1.crash.json",
                                 synthetic("SIGSEGV", "2026-11-01T10:00:00Z", "1.0.0", fault))
                .ok());
    REQUIRE(platform::write_file(crashes + "crash-2-2.crash.json",
                                 synthetic("SIGSEGV", "2026-11-03T10:00:00Z", "1.0.1", fault))
                .ok());
    REQUIRE(platform::write_file(crashes + "crash-3-3.crash.json",
                                 synthetic("SIGABRT", "2026-11-04T10:00:00Z", "1.0.1", abort))
                .ok());
    REQUIRE(platform::write_file(crashes + "crash-4-4.crash.json", "{not json").ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, {.project_root = root, .write_files = false});
    const command::Reply reply = session.call("crash.analyze", parse("{}"));
    REQUIRE_MESSAGE(reply.ok, json::write(reply.value));
    const json::Value& out = reply.value;
    CHECK(out.find("reports")->as_int() == 3);
    CHECK(out.find("group_count")->as_int() == 2);
    CHECK(*out.find("unreadable") == parse(R"(["crash-4-4.crash.json"])"));
    const json::Array& groups = out.find("groups")->as_array();
    REQUIRE(groups.size() == 2);

    const json::Value& segv = groups[0];
    CHECK(segv.find("reason")->as_string() == "SIGSEGV");
    CHECK(segv.find("count")->as_int() == 2);
    CHECK(segv.find("first")->as_string() == "2026-11-01T10:00:00Z");
    CHECK(segv.find("last")->as_string() == "2026-11-03T10:00:00Z");
    CHECK(*segv.find("game_versions") == parse(R"(["1.0.0", "1.0.1"])"));
    CHECK(*segv.find("log") == parse(R"(["one", "two"])"));
    const json::Array& frames = segv.find("frames")->as_array();
    REQUIRE(frames.size() == 3);
    CHECK(frames[0].find("module")->as_string() == "libc.so.6");
    CHECK(frames[2].find("offset")->as_int() == 3000);
#if defined(__GNUC__) || defined(__clang__)
    // Demangled, the frame names the function src/enemy.cpp defines.
    CHECK(frames[1].find("function")->as_string() == "game::Enemy::update(float)");
    const json::Value* cause = segv.find("cause");
    REQUIRE(cause != nullptr);
    CHECK(*cause == parse(R"({"frame": 1, "function": "game::Enemy::update",)"
                          R"( "file": "src/enemy.cpp", "line": 5, "from": "definition"})"));
#endif
    const json::Value& abort_group = groups[1];
    CHECK(abort_group.find("reason")->as_string() == "SIGABRT");
    CHECK(abort_group.find("count")->as_int() == 1);
    CHECK(abort_group.find("cause") == nullptr);

    // Another folder, and a limit.
    const json::Value one = session.call("crash.analyze", parse(R"({"limit": 1})")).value;
    CHECK(one.find("groups")->as_array().size() == 1);
    const json::Value none =
        session.call("crash.analyze", parse(R"({"folder": "player-crashes"})")).value;
    CHECK(none.find("reports")->as_int() == 0);
    CHECK(none.find("groups")->as_array().empty());
    CHECK_FALSE(session.call("crash.analyze", parse(R"({"folder": "../elsewhere"})")).ok);
    // Naming frames from debug information needs a binary in the project.
    CHECK_FALSE(session.call("crash.analyze", parse(R"({"symbols": "build/missing"})")).ok);
}

#if defined(__GNUC__) || defined(__clang__)
TEST_CASE("crash.analyze names a function defined in a gameplay .inl or .hh file") {
    const std::string root = fresh("crash_analyze_inline_sources");
    REQUIRE(platform::create_directories(root + "/src").ok());
    REQUIRE(platform::create_directories(root + "/.slash/crashes").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "Crashy", "version": "1.0.0",)"
                                 R"( "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(platform::write_file(root + "/src/spawner.inl", "namespace game {\n"
                                                            "\n"
                                                            "void Spawner::spawn(float dt) {\n"
                                                            "    pool_->take(dt);\n"
                                                            "}\n"
                                                            "\n"
                                                            "} // namespace game\n")
                .ok());
    REQUIRE(platform::write_file(root + "/src/mover.hh", "namespace game {\n"
                                                         "\n"
                                                         "void Mover::move(float dt) {\n"
                                                         "    body_->push(dt);\n"
                                                         "}\n"
                                                         "\n"
                                                         "} // namespace game\n")
                .ok());
    const std::string crashes = root + "/.slash/crashes/";
    REQUIRE(platform::write_file(
                crashes + "crash-1-1.crash.json",
                synthetic("SIGSEGV", "2026-11-01T10:00:00Z", "1.0.0",
                          R"({"module": "/lib/libc.so.6", "offset": 1000, "symbol": "memcpy"},)"
                          R"({"module": "/game/libgame.so", "offset": 2000,)"
                          R"( "symbol": "_ZN4game7Spawner5spawnEf"})"))
                .ok());
    REQUIRE(platform::write_file(
                crashes + "crash-2-2.crash.json",
                synthetic("SIGABRT", "2026-11-02T10:00:00Z", "1.0.0",
                          R"({"module": "/lib/libc.so.6", "offset": 500, "symbol": "abort"},)"
                          R"({"module": "/game/libgame.so", "offset": 2500,)"
                          R"( "symbol": "_ZN4game5Mover4moveEf"})"))
                .ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, {.project_root = root, .write_files = false});
    const command::Reply reply = session.call("crash.analyze", parse("{}"));
    REQUIRE_MESSAGE(reply.ok, json::write(reply.value));
    const json::Array& groups = reply.value.find("groups")->as_array();
    REQUIRE(groups.size() == 2);
    bool spawner = false;
    bool mover = false;
    for (const json::Value& group : groups) {
        const json::Value* cause = group.find("cause");
        REQUIRE(cause != nullptr);
        if (group.find("reason")->as_string() == "SIGSEGV") {
            spawner = *cause == parse(R"({"frame": 1, "function": "game::Spawner::spawn",)"
                                      R"( "file": "src/spawner.inl", "line": 3,)"
                                      R"( "from": "definition"})");
        } else {
            mover = *cause == parse(R"({"frame": 1, "function": "game::Mover::move",)"
                                    R"( "file": "src/mover.hh", "line": 3,)"
                                    R"( "from": "definition"})");
        }
    }
    CHECK(spawner);
    CHECK(mover);
}
#endif
