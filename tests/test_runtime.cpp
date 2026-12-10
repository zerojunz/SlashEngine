#include "slash/core/json.hpp"
#include "slash/input/input.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/process.hpp"
#include "slash/platform/run.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/runtime/game.hpp"
#include "slash/runtime/project.hpp"
#include "slash/services/services.hpp"
#include "slash/world/components.hpp"
#include "slash/world/server.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace json = slash::json;
namespace runtime = slash::runtime;
namespace platform = slash::platform;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

// An analytics backend an SDK package's glue code could register, counting flushes.
int analytics_flushes = 0;

class CountingAnalytics final : public slash::services::AnalyticsBackend {
public:
    [[nodiscard]] std::string_view name() const override { return "counting"; }
    void log_event(std::string_view /*name*/, const json::Value& /*params*/) override {}
    void flush() override { ++analytics_flushes; }
};

void register_counting(slash::services::Backends& backends) {
    backends.analytics.push_back(std::make_unique<CountingAnalytics>());
}

std::vector<std::string> error_paths(std::string_view project) {
    std::vector<std::string> paths;
    for (const auto& error : runtime::validate_project(parse(project))) {
        paths.push_back(error.path);
    }
    return paths;
}

} // namespace

TEST_CASE("a minimal project gets the defaults") {
    auto project = runtime::parse_project(
        parse(R"({"format": 1, "name": "Space Pong 2", "main_scene": "scenes/main.scene.json"})"));
    REQUIRE(project.ok());
    CHECK(project.value().version == "0.1.0");
    CHECK(project.value().window_width == 1280);
    CHECK(project.value().tick_hz == doctest::Approx(60.0));
    CHECK(project.value().binary_name() == "SpacePong2");
    CHECK(project.value().bundle_id() == "com.example.spacepong2");
    CHECK(project.value().clear_color == std::array<float, 4>{0.3F, 0.3F, 0.3F, 1.0F});
    CHECK(project.value().rendering_driver == "auto");
    CHECK(project.value().fallback_to_opengl);
    CHECK(project.value().vsync_mode == "enabled");
    CHECK(project.value().linux_display_driver == "x11");
    CHECK(project.value().max_fps == 0);
    CHECK(project.value().gui_theme.empty());

    project = runtime::parse_project(parse(R"({"format": 1, "name": "?!", "id": "org.me.game",
        "main_scene": "a.scene.json", "window": {"width": 320, "vsync_mode": "mailbox",
        "linux_display_driver": "wayland"},
        "tick_hz": 30, "max_fps": 120, "rendering": {"clear_color": [0, 0.5, 1, 1],
        "driver": "null", "fallback_to_opengl": false}, "ui": {"theme": "ui/game.theme.json"}})"));
    REQUIRE(project.ok());
    CHECK(project.value().gui_theme == "ui/game.theme.json");
    CHECK(project.value().vsync_mode == "mailbox");
    CHECK(project.value().linux_display_driver == "wayland");
    CHECK(project.value().max_fps == 120);
    CHECK(project.value().clear_color == std::array<float, 4>{0.0F, 0.5F, 1.0F, 1.0F});
    CHECK(project.value().rendering_driver == "null");
    CHECK_FALSE(project.value().fallback_to_opengl);
    CHECK(project.value().binary_name() == "Game");
    CHECK(project.value().bundle_id() == "org.me.game");
    CHECK(project.value().window_width == 320);
    CHECK(project.value().window_height == 720);
    CHECK(project.value().tick_hz == doctest::Approx(30.0));
}

TEST_CASE("project files are checked field by field") {
    const std::string base = R"("format": 1, "name": "Pong", "main_scene": "main.scene.json")";
    CHECK(error_paths("{" + base + "}").empty());
    CHECK(error_paths(R"({"format": 1, "main_scene": "main.scene.json"})") ==
          std::vector<std::string>{""});
    CHECK(error_paths("{" + base + R"(, "id": "pong"})") == std::vector<std::string>{"/id"});
    CHECK(error_paths("{" + base + R"(, "id": "com.example.pong!"})") ==
          std::vector<std::string>{"/id"});
    CHECK(error_paths("{" + base + R"(, "version": "1.0"})") ==
          std::vector<std::string>{"/version"});
    CHECK(error_paths("{" + base + R"(, "window": {"width": 0}})") ==
          std::vector<std::string>{"/window/width"});
    CHECK(error_paths("{" + base + R"(, "tick_hz": 0})") == std::vector<std::string>{"/tick_hz"});
    CHECK(error_paths("{" + base + R"(, "window": {"vsync": "on"}})") ==
          std::vector<std::string>{"/window/vsync"});
    CHECK(error_paths("{" + base + R"(, "window": {"linux_display_driver": "xorg"}})") ==
          std::vector<std::string>{"/window/linux_display_driver"});
    CHECK(error_paths("{" + base + R"(, "max_fps": 1001})") ==
          std::vector<std::string>{"/max_fps"});
    CHECK(error_paths("{" + base + R"(, "max_fps": -1})") == std::vector<std::string>{"/max_fps"});
    CHECK(error_paths("{" + base + R"(, "rendering": {"clear_color": [0, 0, 2, 1]}})") ==
          std::vector<std::string>{"/rendering/clear_color/2"});
    CHECK(error_paths("{" + base + R"(, "rendering": {"clear_color": [0, 0, 0]}})") ==
          std::vector<std::string>{"/rendering/clear_color"});
    CHECK(error_paths("{" + base + R"(, "rendering": {"driver": "webgl"}})") ==
          std::vector<std::string>{"/rendering/driver"});
    CHECK(error_paths("{" + base + R"(, "rendering": {"driver": "opengl"}})").empty());
    CHECK(error_paths("{" + base + R"(, "rendering": {"driver": "opengl_es"}})").empty());
    CHECK(error_paths("{" + base + R"(, "rendering": {"fallback_to_opengl": "yes"}})") ==
          std::vector<std::string>{"/rendering/fallback_to_opengl"});
    CHECK(error_paths("{" + base + R"(, "ui": {"theme": "../game.theme.json"}})") ==
          std::vector<std::string>{"/ui/theme"});
    CHECK(error_paths("{" + base + R"(, "ui": {"theme": "game.json"}})") ==
          std::vector<std::string>{"/ui/theme"});
    CHECK(error_paths("{" + base + R"(, "ui": {"theme": ""}})").empty());
    for (const std::string_view scene :
         {"/abs.scene.json", "../up.scene.json", "a/./b.scene.json", "c:/x.scene.json",
          "dir\\\\x.scene.json", "scenes/main.json"}) {
        CHECK(error_paths(R"({"format": 1, "name": "Pong", "main_scene": ")" + std::string(scene) +
                          R"("})") == std::vector<std::string>{"/main_scene"});
    }

    const auto errors = runtime::validate_project(parse("{" + base + R"(, "tickhz": 30})"));
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().path == "/tickhz");
    CHECK(errors.front().message.find("did you mean \"tick_hz\"") != std::string::npos);

    auto parsed = runtime::parse_project(parse("{" + base + R"(, "version": "x"})"));
    REQUIRE_FALSE(parsed.ok());
    CHECK(parsed.error().message.find("/version") != std::string::npos);
}

TEST_CASE("new projects are valid") {
    const json::Value project = runtime::new_project("My Game", "scenes/main.scene.json");
    CHECK(runtime::validate_project(project).empty());
    CHECK(runtime::validate_project(runtime::project_schema()).size() > 0);
}

TEST_CASE("game arguments") {
    auto options = runtime::parse_game_args({"--headless", "--ticks", "30", "--data", "game"});
    REQUIRE(options.ok());
    CHECK(options.value().headless);
    CHECK(options.value().max_ticks == 30);
    CHECK(options.value().data_dir == "game");

    // Launchers add their own single-dash arguments; those are ignored.
    CHECK(runtime::parse_game_args({"-NSDocumentRevisionsDebugMode", "YES"}).ok());
    CHECK_FALSE(runtime::parse_game_args({"--headless"}).ok());
    // A server runs until stopped, so it needs no --ticks.
    auto server = runtime::parse_game_args({"--server"});
    REQUIRE(server.ok());
    CHECK(server.value().server);
    CHECK(server.value().max_ticks == 0);
    CHECK(runtime::parse_game_args({"--headless", "--server"}).ok());
    CHECK_FALSE(runtime::parse_game_args({"--ticks", "ten"}).ok());
    auto typo = runtime::parse_game_args({"--tick", "3"});
    REQUIRE_FALSE(typo.ok());
    CHECK(typo.error().message.find("did you mean \"--ticks\"") != std::string::npos);
}

TEST_CASE("a game loads its main scene and runs headless") {
    auto game = runtime::Game::start(
        {.data_dir = SLASH_TEST_DATA_DIR "/game", .headless = true, .max_ticks = 25});
    REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
    CHECK(game.value()->project().name == "Test Game");
    int frames = 0;
    while (game.value()->frame()) {
        ++frames;
    }
    CHECK(frames == 24);
    const json::Value summary = game.value()->summary();
    CHECK(summary.find("ticks")->as_int() == 25);
    CHECK(summary.find("entities")->as_int() == 3);
    CHECK(summary.find("scene")->as_string() == "scenes/main.scene.json");
    CHECK(summary.find("renderer")->as_string() == "null"); // headless
    CHECK(game.value()->renderer().stats().frames == 0);
    // spawn_point extends prefabs/marker.prefab.json.
    const auto& world = game.value()->world();
    CHECK(world.ecs().get<slash::world::Transform2D>(world.find("spawn_point")).position.y ==
          100.0F);
    CHECK_FALSE(summary.find("quit_requested")->as_bool());
    CHECK_FALSE(game.value()->frame());
}

TEST_CASE("a dedicated server runs headless in real time, draws nothing and says it is one") {
    {
        auto game = runtime::Game::start({.data_dir = SLASH_TEST_DATA_DIR "/game",
                                          .headless = false,
                                          .server = true,
                                          .max_ticks = 6});
        REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
        CHECK(game.value()->server());
        CHECK(game.value()->headless());
        CHECK(slash::world::is_dedicated_server(game.value()->world()));
        CHECK(game.value()->loop().real_time());
        const auto started = std::chrono::steady_clock::now();
        while (game.value()->frame()) {
        }
        // Six ticks at the project's 50 a second take a tenth of a second or more, by the clock.
        CHECK(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(80));
        const json::Value summary = game.value()->summary();
        CHECK(summary.find("ticks")->as_int() == 6);
        CHECK(summary.find("server")->as_bool());
        CHECK(summary.find("sprites")->as_int() == 0);
    }
    // A game that isn't one says so.
    auto player = runtime::Game::start(
        {.data_dir = SLASH_TEST_DATA_DIR "/game", .headless = true, .max_ticks = 1});
    REQUIRE_MESSAGE(player.ok(), (player.ok() ? std::string() : player.error().message));
    CHECK_FALSE(slash::world::is_dedicated_server(player.value()->world()));
    CHECK(player.value()->summary().find("server") == nullptr);
}

TEST_CASE("a game starts with the project's V-Sync mode and frame cap") {
    const std::string root = "runtime_frame_settings";
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(
        platform::write_file(root + "/main.scene.json", R"({"entities": {}, "format": 1})").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "G", "main_scene": "main.scene.json",
                                     "window": {"vsync_mode": "disabled"}, "max_fps": 30})")
                .ok());
    auto game = runtime::Game::start({.data_dir = root, .headless = true, .max_ticks = 1});
    REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
    CHECK(game.value()->loop().max_fps() == 30);
    CHECK(game.value()->renderer().vsync() == slash::render::VsyncMode::Disabled);
}

TEST_CASE("a headless game plays animations and counts the sprites it would draw") {
    const std::string root = "runtime_sprites";
    REQUIRE(platform::create_directories(root).ok());
    slash::render::Image image;
    image.width = 4;
    image.height = 2;
    image.pixels.assign(4 * 2 * 4, 255);
    REQUIRE(
        platform::write_file(root + "/hero.png", slash::render::encode_png(image).value()).ok());
    REQUIRE(platform::write_file(root + "/hero.frames.json",
                                 R"({"format": 1, "animations": {"default": {
                                     "texture": "hero.png", "hframes": 2, "fps": 30}}})")
                .ok());
    REQUIRE(platform::write_file(root + "/main.scene.json", R"({"entities": {
        "hero": {"components": {"Transform2D": {}, "Flipbook2D": {
            "sprite_frames": "hero.frames.json"}}},
        "rock": {"components": {"Transform2D": {}, "Sprite2D": {"texture": "hero.png"}}},
        "ghost": {"components": {"Transform2D": {}, "Sprite2D": {"texture": "gone.png"}}}
    }, "format": 1})")
                .ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "G", "main_scene": "main.scene.json"})")
                .ok());
    auto game = runtime::Game::start({.data_dir = root, .headless = true, .max_ticks = 3});
    REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
    while (game.value()->frame()) {
    }
    // The hero and the rock; the ghost's texture is missing, so it is left out with a warning.
    CHECK(game.value()->summary().find("sprites")->as_int() == 2);
    // Three ticks of 1/60 s at 30 frames per second: frame 1, halfway through.
    const auto& world = game.value()->world();
    const entt::entity hero = world.find("hero");
    CHECK(world.ecs().get<slash::world::Flipbook2D>(hero).frame == 1);
    CHECK(world.ecs().get<slash::world::Sprite2D>(hero).frame == 1);
}

TEST_CASE("a game reads SDL's events as the project's input actions") {
    const std::string root = "runtime_input";
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(
        platform::write_file(root + "/main.scene.json", R"({"entities": {}, "format": 1})").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "G", "main_scene": "main.scene.json",
                                     "input": {"jump": {"events": [
                                         {"type": "key", "key": "Space"}]}}})")
                .ok());
    auto game = runtime::Game::start({.data_dir = root, .headless = true, .max_ticks = 3});
    REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
    const auto& world = game.value()->world();

    // Events SDL hands to the app's event callback...
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_SPACE;
    key.key.scancode = SDL_SCANCODE_SPACE;
    key.key.down = true;
    game.value()->handle_event(key);
    CHECK(game.value()->frame());
    CHECK(slash::input::is_action_just_pressed(world, "jump"));
    CHECK(slash::input::is_action_pressed(world, "ui_accept"));

    // ...and those the loop drains itself.
    key.type = SDL_EVENT_KEY_UP;
    key.key.down = false;
    REQUIRE(SDL_PushEvent(&key));
    CHECK(game.value()->frame());
    CHECK(slash::input::is_action_just_released(world, "jump"));
}

TEST_CASE("a game registers its SDK packages' backends and flushes analytics when it may stop") {
    analytics_flushes = 0;
    {
        auto game = runtime::Game::start({.data_dir = SLASH_TEST_DATA_DIR "/game",
                                          .headless = true,
                                          .max_ticks = 2,
                                          .register_backends = register_counting});
        REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
        const json::Value summary = game.value()->summary();
        REQUIRE(summary.find("services") != nullptr);
        CHECK(json::write(*summary.find("services"), json::Style::Compact) ==
              R"({"ads":"none","analytics":["counting"],"games":"none","purchases":"none"})");
        SDL_Event background{};
        background.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
        game.value()->handle_event(background);
        CHECK(analytics_flushes == 1);
    }
    // And when it quits.
    CHECK(analytics_flushes == 2);
    // A game with no backends leaves the services out of its summary.
    auto plain = runtime::Game::start(
        {.data_dir = SLASH_TEST_DATA_DIR "/game", .headless = true, .max_ticks = 2});
    REQUIRE(plain.ok());
    CHECK(plain.value()->summary().find("services") == nullptr);
}

TEST_CASE("a game explains what is missing") {
    auto missing =
        runtime::Game::start({.data_dir = "no_such_game", .headless = true, .max_ticks = 1});
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().message.find("slash-cli init") != std::string::npos);

    const std::string root = "runtime_test_game";
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"format": 1, "name": "G", "main_scene": "gone.scene.json"})")
                .ok());
    auto no_scene = runtime::Game::start({.data_dir = root, .headless = true, .max_ticks = 1});
    REQUIRE_FALSE(no_scene.ok());
    CHECK(no_scene.error().message.find("gone.scene.json") != std::string::npos);
}

TEST_CASE("a loop can be driven one frame at a time") {
    auto created = platform::Platform::create({.headless = true});
    REQUIRE(created.ok());
    auto loop = platform::Loop::create(created.value(), {.tick_hz = 30.0, .max_ticks = 3});
    REQUIRE(loop.ok());
    int ticks = 0;
    CHECK(loop.value().frame([&](std::uint64_t, double) { ++ticks; }));
    CHECK(loop.value().frame([&](std::uint64_t, double) { ++ticks; }));
    CHECK_FALSE(loop.value().frame([&](std::uint64_t, double) { ++ticks; }));
    CHECK_FALSE(loop.value().frame([&](std::uint64_t, double) { ++ticks; }));
    CHECK(ticks == 3);
    CHECK(loop.value().finished());

    auto stopped = platform::Loop::create(created.value(), {.tick_hz = 30.0, .max_ticks = 100});
    REQUIRE(stopped.ok());
    stopped.value().request_quit();
    CHECK_FALSE(stopped.value().frame(nullptr));
    CHECK(stopped.value().stats().quit_requested);
    CHECK(stopped.value().stats().ticks == 0);
}

TEST_CASE("processes run with their output logged") {
    const std::string log = "process_test.log";
    std::remove(log.c_str());
    platform::ProcessOptions options;
    options.log_path = log;
    options.environment = {{"SLASH_TEST_VALUE", "hello"}};
    options.tail_lines = 2;
    auto result = platform::run_process({SLASH_TEST_CMAKE, "-E", "echo", "one"}, options);
    REQUIRE(result.ok());
    CHECK(result.value().exit_code == 0);
    CHECK(result.value().tail == "one");

    // The environment reaches the child, and nonzero exits are results, not errors.
    result =
        platform::run_process({SLASH_TEST_CMAKE, "-P", SLASH_TEST_DATA_DIR "/fail.cmake"}, options);
    REQUIRE(result.ok());
    CHECK(result.value().exit_code != 0);
    CHECK(result.value().tail.find("value is hello") != std::string::npos);
    auto logged = platform::read_file(log);
    REQUIRE(logged.ok());
    CHECK(logged.value().find("one") != std::string::npos);
    CHECK(logged.value().find("value is hello") != std::string::npos);

    CHECK_FALSE(platform::run_process({"slash-no-such-program-anywhere"}).ok());
    CHECK_FALSE(platform::run_process({}).ok());
}

TEST_CASE("process tails trim long lines unless asked to keep them whole") {
    // A game's summary is one line of JSON that can run past the trimmed length.
    const std::string line(400, 'x');
    auto result = platform::run_process({SLASH_TEST_CMAKE, "-E", "echo", line});
    REQUIRE(result.ok());
    CHECK(result.value().tail == std::string(300, 'x') + "...");

    platform::ProcessOptions whole;
    whole.max_line_length = 0;
    result = platform::run_process({SLASH_TEST_CMAKE, "-E", "echo", line}, whole);
    REQUIRE(result.ok());
    CHECK(result.value().tail == line);
}

TEST_CASE("processes read the input they are given to its end") {
    platform::ProcessOptions options;
    options.input = "b\na\n";
#ifdef _WIN32
    // findstr numbers every line. (sort guesses whether input this short is UTF-16, and "b\na\n"
    // reads as two Gurmukhi letters.)
    auto result = platform::run_process({"findstr", "/n", "^"}, options);
    REQUIRE(result.ok());
    INFO("output: ", result.value().tail);
    CHECK(result.value().exit_code == 0);
    CHECK(result.value().tail.find("1:b") != std::string::npos);
    CHECK(result.value().tail.find("2:a") != std::string::npos);
#else
    // The second read sees the end of the input, so the child doesn't wait for more.
    auto result = platform::run_process(
        {"sh", "-c", "read first; read second; read third || echo \"got $first $second\""},
        options);
    REQUIRE(result.ok());
    CHECK(result.value().exit_code == 0);
    CHECK(result.value().tail == "got b a");
#endif
}

#ifndef _WIN32
TEST_CASE("processes start in the folder they are given, through a shell where spawning can't") {
    const std::filesystem::path folder = std::filesystem::absolute("process test's folder");
    std::filesystem::create_directories(folder);
    platform::ProcessOptions options;
    options.working_directory = folder.string();
    auto result = platform::run_process({"sh", "-c", "pwd -P"}, options);
    REQUIRE(result.ok());
    CHECK(result.value().exit_code == 0);
    const std::string expected = std::filesystem::canonical(folder).string();
    CHECK(result.value().tail == expected);

    // What glibc before 2.29 runs: a shell that changes folder, then runs the program in its
    // place, with arguments that would mean something to a shell passed as they are.
    result = platform::run_process(platform::detail::in_folder(
        {"sh", "-c", "pwd -P; echo \"$1\"", "sh", "$HOME; 'x'"}, folder.string()));
    REQUIRE(result.ok());
    CHECK(result.value().exit_code == 0);
    CHECK(result.value().tail == expected + "\n$HOME; 'x'");
    result = platform::run_process(
        platform::detail::in_folder({"sh", "-c", "pwd"}, (folder / "missing").string()));
    REQUIRE(result.ok());
    CHECK(result.value().exit_code != 0);
}

TEST_CASE("a process ends when it exits, though a program it started keeps its output open") {
    // The background sleep holds the pipe open long after the shell exits, as the trace server
    // Unreal Editor starts does.
    const auto start = std::chrono::steady_clock::now();
    auto result = platform::run_process({"sh", "-c", "sleep 20 & echo started; echo done"});
    REQUIRE(result.ok());
    CHECK(result.value().exit_code == 0);
    CHECK(result.value().tail == "started\ndone");
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}
#endif

TEST_CASE("a program started beside this one prints as it goes and stops when asked") {
    const std::string log = "process_test.log";
    std::remove(log.c_str());
    platform::ProcessOptions options;
    options.log_path = log;
    auto echo = platform::start_process({SLASH_TEST_CMAKE, "-E", "echo", "hello"}, options);
    REQUIRE(echo.ok());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (echo.value()->output().empty() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(echo.value()->output().starts_with("hello"));
    // Once it has ended on its own, stopping it returns its exit code. Its output can come in
    // before it ends, and stopping it then would kill it.
    while (echo.value()->running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(echo.value()->stop() == 0);
    CHECK_FALSE(echo.value()->running());
    auto logged = platform::read_file(log);
    REQUIRE(logged.ok());
    CHECK(logged.value().find("hello") != std::string::npos);

    // One that would run for a minute is killed.
    auto sleeper = platform::start_process({SLASH_TEST_CMAKE, "-E", "sleep", "60"});
    REQUIRE(sleeper.ok());
    CHECK(sleeper.value()->running());
    const auto started = std::chrono::steady_clock::now();
    CHECK(sleeper.value()->stop() != 0);
    CHECK_FALSE(sleeper.value()->running());
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(10));

    CHECK_FALSE(platform::start_process({"slash-no-such-program-anywhere"}).ok());
    CHECK_FALSE(platform::start_process({}).ok());
}

TEST_CASE("environment variables are read") {
    CHECK(platform::environment_variable("SLASH_TEST_UNSET_VARIABLE").empty());
    REQUIRE(SDL_setenv_unsafe("SLASH_TEST_VARIABLE", "set", 1) == 0);
    CHECK(platform::environment_variable("SLASH_TEST_VARIABLE") == "set");
    REQUIRE(SDL_unsetenv_unsafe("SLASH_TEST_VARIABLE") == 0);
    CHECK(platform::environment_variable("SLASH_TEST_VARIABLE").empty());
}

namespace {

// A games backend alone, as an SDK package for Game Center or Play Games registers.
class StubGames final : public slash::services::GamesBackend {
public:
    [[nodiscard]] std::string_view name() const override { return "stub_games"; }
    void sign_in(bool /*interactive*/) override {}
    void load_achievements(std::span<const slash::services::AchievementUnit> /*units*/) override {}
    void unlock(const slash::services::AchievementUnit& /*unit*/) override {}
    void set_steps(const slash::services::AchievementUnit& /*unit*/, int /*steps*/) override {}
    void submit_score(const slash::services::LeaderboardUnit& /*unit*/,
                      std::int64_t /*score*/) override {}
    void load_scores(const slash::services::LeaderboardUnit& /*unit*/,
                     const slash::services::ScoreQuery& /*query*/) override {}
    void show_achievements() override {}
    void show_leaderboards(const slash::services::LeaderboardUnit* /*unit*/) override {}
};

void register_games_only(slash::services::Backends& backends) {
    backends.games = std::make_unique<StubGames>();
}

} // namespace

TEST_CASE("a game's summary lists the services when only a games backend runs") {
    auto game = runtime::Game::start({.data_dir = SLASH_TEST_DATA_DIR "/game",
                                      .headless = true,
                                      .max_ticks = 2,
                                      .register_backends = register_games_only});
    REQUIRE_MESSAGE(game.ok(), (game.ok() ? std::string() : game.error().message));
    const json::Value summary = game.value()->summary();
    REQUIRE(summary.find("services") != nullptr);
    CHECK(json::write(*summary.find("services"), json::Style::Compact) ==
          R"({"ads":"none","analytics":[],"games":"stub_games","purchases":"none"})");
}
