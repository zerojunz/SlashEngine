#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/exporter/publish.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace command = slash::command;
namespace exporter = slash::exporter;
namespace json = slash::json;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

class Variable {
public:
    Variable(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* old = SDL_getenv_unsafe(name_.c_str())) {
            old_ = old;
        }
        set(value);
    }
    ~Variable() { set(old_.value_or("")); }
    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;
    Variable(Variable&&) = delete;
    Variable& operator=(Variable&&) = delete;

    void set(const std::string& value) const {
        if (value.empty()) {
            SDL_unsetenv_unsafe(name_.c_str());
        } else {
            SDL_setenv_unsafe(name_.c_str(), value.c_str(), 1);
        }
    }

private:
    std::string name_;
    std::optional<std::string> old_;
};

std::string read(const std::filesystem::path& path) {
    auto text = slash::platform::read_file(path.string());
    return text ? text.value() : std::string();
}

void write_game(const std::string& root, std::string_view stores) {
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"format": 1,
        "name": "Space Game", "main_scene": "main.scene.json", "version": "1.2.0"})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/main.scene.json", R"({"format": 1,
        "entities": {}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/export_presets.json",
                                        std::string(R"({"format": 1, "presets": {
        "mac-release": {"platform": "macos"},
        "pc": {"platform": "windows", "output": "dist/pc"},
        "pi": {"platform": "linux", "linux": {"arch": "arm64"}},
        "phone": {"platform": "ios"}}, "stores": )") +
                                            std::string(stores) + "}")
                .ok());
}

struct Engine {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Engine(command::SessionOptions options) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        exporter::register_export_commands(commands);
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
    }
};

std::vector<std::string> field(const json::Value& builds, std::string_view key) {
    std::vector<std::string> out;
    for (const json::Value& build : builds.as_array()) {
        out.push_back(build.find(key)->as_string());
    }
    return out;
}

}

TEST_CASE("export presets say where stores take each build") {
    CHECK(exporter::itch_channel("macos") == "mac");
    CHECK(exporter::itch_channel("linux", "arm64") == "linux-arm64");
    CHECK(exporter::itch_channel("web") == "html5");
    CHECK(exporter::itch_channel("ios").empty());

    const json::Value good = parse(R"({"format": 1, "presets": {"pc": {"platform": "windows"}},
        "stores": {"itch": {"project": "player/space-game",
                            "channels": {"pc": "windows-beta", "web": "html5"}}}})");
    CHECK(exporter::validate_presets(good).empty());
    const exporter::Stores stores = exporter::parse_stores(good);
    REQUIRE(stores.itch.has_value());
    CHECK(stores.itch->project == "player/space-game");
    CHECK(stores.itch->channels.at("pc") == "windows-beta");

    const json::Value bad = parse(R"({"format": 1, "presets": {"phone": {"platform": "ios"}},
        "stores": {"itch": {"project": "player/space-game",
                            "channels": {"phnoe": "x", "phone": "iphone", "ios": "ios", "web": "html 5"}}}})");
    std::vector<std::string> paths;
    for (const auto& error : exporter::validate_presets(bad)) {
        paths.push_back(error.path + " " + error.message);
    }
    CHECK(paths == std::vector<std::string>{
                       "/stores/itch/channels/ios itch.io doesn't take iOS games",
                       "/stores/itch/channels/phnoe no preset or platform called \"phnoe\"",
                       "/stores/itch/channels/phone itch.io doesn't take iOS games",
                       "/stores/itch/channels/web channel names are letters, digits, '.', '_' "
                       "or '-'"});
    CHECK_FALSE(exporter::validate_presets(parse(R"({"format": 1, "presets": {},
        "stores": {"itch": {"project": "https://player.itch.io/space-game"}}})"))
                    .empty());
    CHECK_FALSE(exporter::validate_presets(parse(R"({"format": 1, "presets": {},
        "stores": {"steem": {}}})"))
                    .empty());
}

TEST_CASE("publish plans each build's channel and push") {
    const std::string root = "publish_plan_project";
    write_game(root, R"({"itch": {"project": "player/space-game"}})");
    exporter::PublishOptions options;
    options.store = "itch";
    options.project = root;

    exporter::PublishResult plan = exporter::publish_game(options);
    REQUIRE_MESSAGE(plan.ok, json::write(plan.json));
    CHECK(plan.json.find("version")->as_string() == "1.2.0");
    CHECK_FALSE(plan.json.find("upload")->as_bool());
    const json::Value& builds = *plan.json.find("builds");
    CHECK(field(builds, "preset") == std::vector<std::string>{"mac-release", "pc", "pi"});
    CHECK(field(builds, "channel") == std::vector<std::string>{"mac", "windows", "linux-arm64"});
    CHECK(field(builds, "output") ==
          std::vector<std::string>{"build/export/mac-release", "dist/pc", "build/export/pi"});
    CHECK(*builds.as_array()[1].find("command") ==
          parse(R"(["butler", "push", "dist/pc", "player/space-game:windows", "--userversion",
                    "1.2.0", "--if-changed"])"));

    write_game(root, R"({"itch": {"project": "player/space-game",
                                  "channels": {"pc": "windows-beta", "web": "html5"}}})");
    plan = exporter::publish_game(options);
    REQUIRE(plan.ok);
    CHECK(field(*plan.json.find("builds"), "target") ==
          std::vector<std::string>{"player/space-game:windows-beta", "player/space-game:html5"});
    options.targets = {"mac-release", "pc"};
    options.version = "1.2.1-beta";
    plan = exporter::publish_game(options);
    REQUIRE(plan.ok);
    CHECK(field(*plan.json.find("builds"), "channel") ==
          std::vector<std::string>{"mac", "windows-beta"});
    CHECK(plan.json.find("version")->as_string() == "1.2.1-beta");

    options.targets = {"phone"};
    plan = exporter::publish_game(options);
    REQUIRE_FALSE(plan.ok);
    CHECK(contains(json::write(plan.json), "which itch.io doesn't take"));
    options.targets = {"mac-relase"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "did you mean \\\"mac-release\\\""));
    options.targets = {"pc", "windows"};
    write_game(root, R"({"itch": {"project": "player/space-game"}})");
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "two builds go to the itch.io channel \\\"windows\\\""));
    options.targets.clear();
    options.store = "ich";
    plan = exporter::publish_game(options);
    CHECK(plan.json.find("error")->find("step")->as_string() == "options");
    CHECK(contains(json::write(plan.json), "did you mean \\\"itch\\\""));
    write_game(root, "{}");
    options.store = "itch";
    CHECK(contains(json::write(exporter::publish_game(options).json), "has no stores.itch"));
    std::filesystem::remove_all(root);
}

TEST_CASE("publish uploads exports through butler") {
    const std::string root = "publish_upload_project";
    write_game(root, R"({"itch": {"project": "player/space-game",
                                  "channels": {"mac-release": "mac", "pc": "windows"}}})");
    const std::filesystem::path log = std::filesystem::absolute(root + "-butler.log");
    std::filesystem::remove(log);
    Variable butler(std::string(exporter::kButlerPath), SLASH_FAKE_BUTLER);
    Variable key(std::string(exporter::kButlerApiKey), "");
    Variable record("FAKE_BUTLER_LOG", log.string());
    Variable refuse("FAKE_BUTLER_FAIL", "");
    exporter::PublishOptions options;
    options.store = "itch";
    options.project = root;
    options.upload = true;
    options.build = false;

    exporter::PublishResult result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(result.json.find("error")->find("step")->as_string() == "setup");
    CHECK(contains(result.json.find("error")->find("message")->as_string(), "BUTLER_API_KEY"));
    key.set("test-key");

    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "there's no export of \"mac-release\""));
    CHECK(result.json.find("pushed") == nullptr);

    REQUIRE(slash::platform::create_directories(root + "/build/export/mac-release/Space Game.app")
                .ok());
    REQUIRE(slash::platform::write_file(
                root + "/build/export/mac-release/Space Game.app/Info.plist", "<plist/>")
                .ok());
    REQUIRE(slash::platform::create_directories(root + "/dist/pc").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/Space Game.exe", "MZ").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/game.pck", "data").ok());
    result = exporter::publish_game(options);
    REQUIRE_MESSAGE(result.ok, json::write(result.json));
    CHECK(result.json.find("upload")->as_bool());
    const json::Array& builds = result.json.find("builds")->as_array();
    REQUIRE(builds.size() == 2);
    CHECK(contains(builds[1].find("push")->find("tail")->as_string(),
                   "For channel `player/space-game:windows`: pushing 2 files"));
    std::istringstream lines(read(log));
    std::string mac;
    std::string pc;
    std::getline(lines, mac);
    std::getline(lines, pc);
    CHECK(contains(mac, "build/export/mac-release player/space-game:mac --userversion 1.2.0 "
                        "--if-changed 1"));
    CHECK(contains(pc, "dist/pc player/space-game:windows --userversion 1.2.0 --if-changed 2"));

    options.targets = {"pc", "mac-release"};
    refuse.set("");
    std::filesystem::remove_all(root + "/build/export/mac-release");
    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(*result.json.find("pushed") == parse(R"(["player/space-game:windows"])"));
    refuse.set("the project is in draft");
    options.targets = {"pc"};
    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    const json::Value& error = *result.json.find("error");
    CHECK(error.find("step")->as_string() == "push");
    CHECK(error.find("exit_code")->as_int() == 1);
    CHECK(contains(error.find("tail")->as_string(), "the project is in draft"));
    CHECK(std::filesystem::exists(root + "/.slash/publish/itch-pc.log"));
    std::filesystem::remove_all(root);
    std::filesystem::remove(log);
}

TEST_CASE("publish.run plans without asking and uploads only with the capabilities") {
    const std::string root = "publish_command_project";
    write_game(root, R"({"itch": {"project": "player/space-game"}})");
    command::SessionOptions options;
    options.project_root = root;
    options.capabilities = {command::Capability::Read, command::Capability::Filesystem};
    Engine engine(options);
    command::Reply reply =
        engine.session->call("publish.run", parse(R"({"store": "itch", "presets": ["pc"]})"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(field(*reply.value.find("builds"), "target") ==
          std::vector<std::string>{"player/space-game:windows"});
    CHECK(*reply.value.find("needs") ==
          parse(R"(["butler on PATH or in SLASH_BUTLER_PATH", "BUTLER_API_KEY"])"));

    reply = engine.session->call("publish.run", parse(R"({"store": "itch", "upload": true})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kPermissionDenied);
    CHECK(reply.data.find("capability")->as_string() == "build");

    reply =
        engine.session->call("publish.run", parse(R"({"store": "itch", "presets": ["phone"]})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kInvalidArgument);
    CHECK(reply.data.find("step")->as_string() == "options");
    CHECK(engine.session->call("publish.run", parse(R"({"store": "steem"})")).code ==
          command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("export presets say which Steam depot takes each build") {
    CHECK(exporter::steam_takes("windows"));
    CHECK(exporter::steam_takes("linux"));
    CHECK_FALSE(exporter::steam_takes("web"));

    const json::Value good = parse(R"({"format": 1, "presets": {"pc": {"platform": "windows"}},
        "stores": {"steam": {"app": "480", "depots": {"pc": "481", "macos": "482"},
                             "branch": "beta"}}})");
    CHECK(exporter::validate_presets(good).empty());
    const exporter::Stores stores = exporter::parse_stores(good);
    REQUIRE(stores.steam.has_value());
    CHECK(stores.steam->app == "480");
    CHECK(stores.steam->depots.at("macos") == "482");
    CHECK(stores.steam->branch == "beta");

    const json::Value bad = parse(R"({"format": 1, "presets": {"phone": {"platform": "ios"}},
        "stores": {"steam": {"app": "app-480", "branch": "default",
                             "depots": {"pc": "481", "windows": "x1", "phone": "483",
                                        "web": "484"}}}})");
    std::vector<std::string> paths;
    for (const auto& error : exporter::validate_presets(bad)) {
        paths.push_back(error.path + " " + error.message);
    }
    CHECK(paths ==
          std::vector<std::string>{
              "/stores/steam/app expected the app id's digits, from Steamworks",
              "/stores/steam/depots/pc no preset or platform called \"pc\"",
              "/stores/steam/depots/phone Steam takes Windows, macOS and Linux builds, not ios "
              "ones",
              "/stores/steam/depots/web Steam takes Windows, macOS and Linux builds, not web ones",
              "/stores/steam/depots/windows expected the depot id's digits, from Steamworks",
              "/stores/steam/branch Steam sets the default branch live only from Steamworks: "
              "leave branch out and set the build live there"});
    CHECK_FALSE(exporter::validate_presets(parse(R"({"format": 1, "presets": {},
        "stores": {"steam": {"app": "480"}}})"))
                    .empty());
}

TEST_CASE("publish plans one Steam app build for every depot") {
    const std::string root = "publish_steam_plan_project";
    write_game(root, R"({"steam": {"app": "480", "branch": "beta",
        "depots": {"mac-release": "481", "pc": "482", "pi": "483"}}})");
    exporter::PublishOptions options;
    options.store = "steam";
    options.project = root;

    exporter::PublishResult plan = exporter::publish_game(options);
    REQUIRE_MESSAGE(plan.ok, json::write(plan.json));
    CHECK(plan.json.find("app")->as_string() == "480");
    CHECK(plan.json.find("branch")->as_string() == "beta");
    const json::Value& builds = *plan.json.find("builds");
    CHECK(field(builds, "preset") == std::vector<std::string>{"mac-release", "pc", "pi"});
    CHECK(field(builds, "depot") == std::vector<std::string>{"481", "482", "483"});
    CHECK(field(builds, "output") ==
          std::vector<std::string>{"build/export/mac-release", "dist/pc", "build/export/pi"});
    CHECK(plan.json.find("script")->find("path")->as_string() ==
          ".slash/publish/steam/app_build_480.vdf");
    const std::string script = plan.json.find("script")->find("text")->as_string();
    CHECK(contains(script, "\"AppID\" \"480\""));
    CHECK(contains(script, "\"Desc\" \"1.2.0\""));
    CHECK(contains(script, "\"SetLive\" \"beta\""));
    CHECK(contains(script, "\"482\"\n\t\t{\n\t\t\t\"FileMapping\"\n\t\t\t{\n\t\t\t\t\"LocalPath\" "
                           "\"dist/pc/*\""));
    CHECK(*plan.json.find("command") ==
          parse(R"(["steamcmd", "+login", "$STEAM_USERNAME", "+run_app_build",
                    ".slash/publish/steam/app_build_480.vdf", "+quit"])"));
    CHECK(*plan.json.find("needs") ==
          parse(R"(["steamcmd on PATH or in SLASH_STEAMCMD_PATH", "STEAM_USERNAME"])"));

    write_game(root, R"({"steam": {"app": "480", "depots": {"windows": "482"}}})");
    options.targets = {"pc"};
    plan = exporter::publish_game(options);
    REQUIRE(plan.ok);
    CHECK(field(*plan.json.find("builds"), "depot") == std::vector<std::string>{"482"});
    CHECK(plan.json.find("branch") == nullptr);

    options.targets = {"phone"};
    CHECK(contains(json::write(exporter::publish_game(options).json), "which Steam doesn't take"));
    options.targets = {"pc", "windows"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "two builds go to Steam depot 482"));
    options.targets = {"mac-release"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "\\\"mac-release\\\" has no Steam depot"));
    write_game(root, R"({"itch": {"project": "player/space-game"}})");
    options.targets.clear();
    CHECK(contains(json::write(exporter::publish_game(options).json), "has no stores.steam"));
    std::filesystem::remove_all(root);
}

TEST_CASE("publish uploads exports to Steam through steamcmd") {
    const std::string root = "publish_steam_upload_project";
    write_game(root, R"({"steam": {"app": "480", "depots": {"mac-release": "481", "pc": "482"}}})");
    const std::filesystem::path log = std::filesystem::absolute(root + "-steamcmd.log");
    std::filesystem::remove(log);
    Variable steamcmd(std::string(exporter::kSteamcmdPath), root + "/no-steamcmd");
    Variable user(std::string(exporter::kSteamUser), "");
    Variable record("FAKE_STEAMCMD_LOG", log.string());
    Variable refuse("FAKE_STEAMCMD_FAIL", "");
    exporter::PublishOptions options;
    options.store = "steam";
    options.project = root;
    options.upload = true;
    options.build = false;

    exporter::PublishResult result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(result.json.find("error")->find("step")->as_string() == "setup");
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "SLASH_STEAMCMD_PATH names"));
    steamcmd.set(SLASH_FAKE_STEAMCMD);
    result = exporter::publish_game(options);
    CHECK(contains(result.json.find("error")->find("message")->as_string(), "STEAM_USERNAME"));
    user.set("builder");

    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "there's no export of \"mac-release\""));

    REQUIRE(slash::platform::create_directories(root + "/build/export/mac-release/Space Game.app")
                .ok());
    REQUIRE(slash::platform::write_file(
                root + "/build/export/mac-release/Space Game.app/Info.plist", "<plist/>")
                .ok());
    REQUIRE(slash::platform::create_directories(root + "/dist/pc").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/Space Game.exe", "MZ").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/game.pck", "data").ok());
    result = exporter::publish_game(options);
    REQUIRE_MESSAGE(result.ok, json::write(result.json));
    CHECK(result.json.find("push")->find("build_id")->as_string() == "7654321");
    CHECK(std::filesystem::exists(root + "/.slash/publish/steam/app_build_480.vdf"));
    std::string line;
    std::istringstream lines(read(log));
    std::getline(lines, line);
    CHECK(line == "builder 480 481 1 482 2");

    refuse.set("Invalid depot ID");
    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    const json::Value& error = *result.json.find("error");
    CHECK(error.find("step")->as_string() == "push");
    CHECK(contains(error.find("tail")->as_string(), "Invalid depot ID"));
    CHECK(std::filesystem::exists(root + "/.slash/publish/steam.log"));
    std::filesystem::remove_all(root);
    std::filesystem::remove(log);
}

TEST_CASE("export presets say which Epic Games Store artifact takes each build") {
    CHECK(exporter::epic_platform("windows") == "Windows");
    CHECK(exporter::epic_platform("macos") == "Mac");
    CHECK(exporter::epic_platform("linux").empty());

    const json::Value good = parse(R"({"format": 1, "presets": {"pc": {"platform": "windows"}},
        "stores": {"epic": {"organization": "o-abc", "product": "p1",
                            "artifacts": {"pc": "a1", "macos": "a1"},
                            "label": "Live", "sandbox": "s1"}}})");
    CHECK(exporter::validate_presets(good).empty());
    const exporter::Stores stores = exporter::parse_stores(good);
    REQUIRE(stores.epic.has_value());
    CHECK(stores.epic->organization == "o-abc");
    CHECK(stores.epic->artifacts.at("pc") == "a1");
    CHECK(stores.epic->label == "Live");
    CHECK(stores.epic->sandbox == "s1");

    const json::Value bad = parse(R"({"format": 1, "presets": {"pi": {"platform": "linux"}},
        "stores": {"epic": {"organization": "o abc", "product": "p1", "label": "Live!",
                            "artifacts": {"pc": "a1", "pi": "a2", "windows": "a/3"}}}})");
    std::vector<std::string> paths;
    for (const auto& error : exporter::validate_presets(bad)) {
        paths.push_back(error.path + " " + error.message);
    }
    CHECK(paths ==
          std::vector<std::string>{
              "/stores/epic/organization expected the id from the Epic Developer Portal: "
              "letters, digits, '-' or '_'",
              "/stores/epic/artifacts/pc no preset or platform called \"pc\"",
              "/stores/epic/artifacts/pi the Epic Games Store takes Windows and macOS builds, "
              "not linux ones",
              "/stores/epic/artifacts/windows expected the artifact id from the Epic Developer "
              "Portal: letters, digits, '-' or '_'",
              "/stores/epic/label labels are letters, digits, '.', '_' or '-', such as Live",
              "/stores/epic label and sandbox go together: a label sets builds live in a "
              "sandbox, such as Live in the game's Live sandbox"});
    CHECK_FALSE(exporter::validate_presets(parse(R"({"format": 1, "presets": {},
        "stores": {"epic": {"organization": "o-abc", "product": "p1"}}})"))
                    .empty());
}

TEST_CASE("publish plans each build's Epic Games Store upload and label") {
    const std::string root = "publish_epic_plan_project";
    write_game(root, R"({"epic": {"organization": "o-abc", "product": "p1",
        "artifacts": {"mac-release": "a1", "windows": "a1"}, "label": "Live", "sandbox": "s1"}})");
    exporter::PublishOptions options;
    options.store = "epic";
    options.project = root;

    exporter::PublishResult plan = exporter::publish_game(options);
    REQUIRE_MESSAGE(plan.ok, json::write(plan.json));
    CHECK(plan.json.find("organization")->as_string() == "o-abc");
    CHECK(plan.json.find("label")->as_string() == "Live");
    const json::Value& builds = *plan.json.find("builds");
    CHECK(field(builds, "preset") == std::vector<std::string>{"mac-release", "windows"});
    CHECK(field(builds, "artifact") == std::vector<std::string>{"a1", "a1"});
    CHECK(field(builds, "build_version") == std::vector<std::string>{"1.2.0-Mac", "1.2.0-Windows"});
    CHECK(field(builds, "app_launch") ==
          std::vector<std::string>{"SpaceGame.app/Contents/MacOS/SpaceGame", "SpaceGame.exe"});
    const json::Value& commands = *builds.as_array()[1].find("commands");
    CHECK(commands == parse(R"([["BuildPatchTool", "-OrganizationId=o-abc", "-ProductId=p1",
                     "-ArtifactId=a1", "-ClientId=$EPIC_CLIENT_ID",
                     "-ClientSecretEnvVar=EPIC_CLIENT_SECRET", "-mode=UploadBinary",
                     "-BuildRoot=build/export/windows", "-CloudDir=.slash/publish/epic/cloud",
                     "-BuildVersion=1.2.0-Windows", "-AppLaunch=SpaceGame.exe", "-AppArgs="],
                    ["BuildPatchTool", "-OrganizationId=o-abc", "-ProductId=p1",
                     "-ArtifactId=a1", "-ClientId=$EPIC_CLIENT_ID",
                     "-ClientSecretEnvVar=EPIC_CLIENT_SECRET", "-mode=LabelBinary",
                     "-BuildVersion=1.2.0-Windows", "-Label=Live", "-Platform=Windows",
                     "-SandboxId=s1"]])"));
    CHECK(*plan.json.find("needs") ==
          parse(R"(["BuildPatchTool on PATH or in SLASH_BUILDPATCHTOOL_PATH", "EPIC_CLIENT_ID",
                    "EPIC_CLIENT_SECRET"])"));

    write_game(root, R"({"epic": {"organization": "o-abc", "product": "p1",
        "artifacts": {"pc": "a2"}}})");
    options.version = "2.0";
    plan = exporter::publish_game(options);
    REQUIRE(plan.ok);
    CHECK(plan.json.find("label") == nullptr);
    const json::Value& pc = plan.json.find("builds")->as_array()[0];
    CHECK(pc.find("build_version")->as_string() == "2.0-Windows");
    CHECK(pc.find("commands")->as_array().size() == 1);

    options.targets = {"pi"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "which the Epic Games Store doesn't take"));
    options.targets = {"pc", "pc"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "two builds go to Epic artifact a2 as 2.0-Windows"));
    options.targets = {"mac-release"};
    CHECK(contains(json::write(exporter::publish_game(options).json),
                   "\\\"mac-release\\\" has no Epic Games Store artifact"));
    write_game(root, R"({"itch": {"project": "player/space-game"}})");
    options.targets.clear();
    CHECK(contains(json::write(exporter::publish_game(options).json), "has no stores.epic"));
    std::filesystem::remove_all(root);
}

TEST_CASE("publish uploads exports to the Epic Games Store through BuildPatchTool") {
    const std::string root = "publish_epic_upload_project";
    write_game(root, R"({"epic": {"organization": "o-abc", "product": "p1",
        "artifacts": {"mac-release": "a1", "pc": "a1"}, "label": "Live", "sandbox": "s1"}})");
    const std::filesystem::path log = std::filesystem::absolute(root + "-bpt.log");
    std::filesystem::remove(log);
    Variable tool(std::string(exporter::kBuildPatchToolPath), root + "/no-tool");
    Variable client(std::string(exporter::kEpicClientId), "");
    Variable secret(std::string(exporter::kEpicClientSecret), "");
    Variable record("FAKE_BUILDPATCHTOOL_LOG", log.string());
    Variable refuse("FAKE_BUILDPATCHTOOL_FAIL", "");
    exporter::PublishOptions options;
    options.store = "epic";
    options.project = root;
    options.upload = true;
    options.build = false;

    exporter::PublishResult result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(result.json.find("error")->find("step")->as_string() == "setup");
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "SLASH_BUILDPATCHTOOL_PATH names"));
    tool.set(SLASH_FAKE_BUILD_PATCH_TOOL);
    client.set("client1");
    result = exporter::publish_game(options);
    CHECK(contains(result.json.find("error")->find("message")->as_string(), "EPIC_CLIENT_SECRET"));
    secret.set("hidden");

    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "there's no export of \"mac-release\""));

    const std::string app = root + "/build/export/mac-release/SpaceGame.app/Contents";
    REQUIRE(slash::platform::create_directories(app + "/MacOS").ok());
    REQUIRE(slash::platform::write_file(app + "/MacOS/SpaceGame", "game").ok());
    REQUIRE(slash::platform::write_file(app + "/Info.plist", "<plist/>").ok());
    REQUIRE(slash::platform::create_directories(root + "/dist/pc").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/SpaceGame.exe", "MZ").ok());
    result = exporter::publish_game(options);
    REQUIRE_MESSAGE(result.ok, json::write(result.json));
    std::vector<std::string> lines;
    std::istringstream text(read(log));
    for (std::string line; std::getline(text, line);) {
        lines.push_back(line);
    }
    CHECK(lines == std::vector<std::string>{
                       "upload client1 a1 1.2.0-Mac 2 SpaceGame.app/Contents/MacOS/SpaceGame",
                       "label a1 1.2.0-Mac Live Mac s1",
                       "upload client1 a1 1.2.0-Windows 1 SpaceGame.exe",
                       "label a1 1.2.0-Windows Live Windows s1"});
    const json::Value& pushed = *result.json.find("builds")->as_array()[1].find("push");
    CHECK(contains(pushed.find("tail")->as_string(), "Labeled binary 1.2.0-Windows"));
    CHECK_FALSE(contains(json::write(result.json), "hidden"));

    refuse.set("LabelBinary");
    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    const json::Value& error = *result.json.find("error");
    CHECK(error.find("step")->as_string() == "push");
    CHECK(contains(error.find("message")->as_string(), "couldn't label it Live"));
    CHECK(contains(error.find("tail")->as_string(), "LabelBinary was refused"));
    CHECK(*result.json.find("pushed") == parse(R"(["artifact a1 as 1.2.0-Mac"])"));
    std::filesystem::remove_all(root);
    std::filesystem::remove(log);
}

TEST_CASE("export presets say what GOG takes") {
    CHECK(exporter::gog_platform("windows") == "windows");
    CHECK(exporter::gog_platform("macos") == "osx");
    CHECK(exporter::gog_platform("linux").empty());

    const json::Value good = parse(R"({"format": 1, "presets": {"pc": {"platform": "windows"}},
        "stores": {"gog": {"product": "1207658924", "presets": ["pc", "macos"],
                           "languages": ["en-US", "pl-PL"], "branch": "staging"}}})");
    CHECK(exporter::validate_presets(good).empty());
    const exporter::Stores stores = exporter::parse_stores(good);
    REQUIRE(stores.gog.has_value());
    CHECK(stores.gog->product == "1207658924");
    CHECK(stores.gog->presets == std::vector<std::string>{"pc", "macos"});
    CHECK(stores.gog->languages == std::vector<std::string>{"en-US", "pl-PL"});
    CHECK(stores.gog->branch == "staging");
    CHECK(exporter::parse_stores(parse(R"({"format": 1, "presets": {},
        "stores": {"gog": {"product": "1"}}})"))
              .gog->languages == std::vector<std::string>{"en-US"});

    const json::Value bad = parse(R"({"format": 1, "presets": {"pi": {"platform": "linux"}},
        "stores": {"gog": {"product": "gog-1", "presets": ["pc", "pi"],
                           "languages": ["en US"], "branch": "Master"}}})");
    std::vector<std::string> paths;
    for (const auto& error : exporter::validate_presets(bad)) {
        paths.push_back(error.path + " " + error.message);
    }
    CHECK(paths ==
          std::vector<std::string>{
              "/stores/gog/product expected the product id's digits, from the GOG Developer "
              "Portal",
              "/stores/gog/presets/0 no preset or platform called \"pc\"",
              "/stores/gog/presets/1 GOG takes Windows and macOS builds, not linux ones",
              "/stores/gog/languages/0 expected a language code, such as en-US",
              "/stores/gog/branch Pipeline Builder publishes to private branches only: leave "
              "branch out and publish the build to master in the Developer Portal"});
}

TEST_CASE("publish plans a Pipeline Builder project for each GOG build") {
    const std::string root = "publish_gog_plan_project";
    write_game(root, R"({"gog": {"product": "1207658924", "branch": "staging"}})");
    exporter::PublishOptions options;
    options.store = "gog";
    options.project = root;

    exporter::PublishResult plan = exporter::publish_game(options);
    REQUIRE_MESSAGE(plan.ok, json::write(plan.json));
    CHECK(plan.json.find("product")->as_string() == "1207658924");
    CHECK(plan.json.find("branch")->as_string() == "staging");
    const json::Value& builds = *plan.json.find("builds");
    CHECK(field(builds, "preset") == std::vector<std::string>{"mac-release", "pc"});
    const json::Value& pc = builds.as_array()[1];
    CHECK(pc.find("project")->find("path")->as_string() == ".slash/publish/gog/pc.json");
    CHECK(*pc.find("project")->find("json") == parse(R"x({"project": {
        "baseProductId": "1207658924", "clientId": "", "clientSecret": "",
        "dependencies": [], "installDirectory": "Space Game", "name": "Space Game",
        "platform": "windows", "scriptInterpreter": true, "version": "1.2.0",
        "products": [{"name": "Space Game", "productId": "1207658924",
            "depots": [{"folder": "dist/pc", "languages": ["en-US"],
                        "name": "Space Game (windows)"}],
            "tasks": [{"type": "FileTask", "category": "game", "name": "Space Game",
                       "path": "SpaceGame.exe", "isPrimary": true, "isHidden": false,
                       "languages": ["*"]}]}]}})x"));
    CHECK(*pc.find("command") ==
          parse(R"(["GOGGalaxyPipelineBuilder", "build-game", ".slash/publish/gog/pc.json",
                    "--username", "$GOG_USERNAME", "--password", "$GOG_PASSWORD",
                    "--version", "1.2.0", "--branch", "staging"])"));
    CHECK(builds.as_array()[0]
              .find("project")
              ->find("json")
              ->find("project")
              ->find("platform")
              ->as_string() == "osx");
    CHECK(*plan.json.find("needs") ==
          parse(R"(["GOGGalaxyPipelineBuilder on PATH or in SLASH_GOG_PIPELINE_BUILDER_PATH",
                    "GOG_USERNAME", "GOG_PASSWORD"])"));

    options.targets = {"pi"};
    CHECK(contains(json::write(exporter::publish_game(options).json), "which GOG doesn't take"));
    options.targets = {"pc", "windows"};
    CHECK(
        contains(json::write(exporter::publish_game(options).json), "two builds are for windows"));
    write_game(root, R"({"steam": {"app": "480", "depots": {"pc": "481"}}})");
    options.targets.clear();
    CHECK(contains(json::write(exporter::publish_game(options).json), "has no stores.gog"));
    std::filesystem::remove_all(root);
}

TEST_CASE("publish uploads exports to GOG through Pipeline Builder") {
    const std::string root = "publish_gog_upload_project";
    write_game(root, R"({"gog": {"product": "1207658924", "presets": ["pc"]}})");
    const std::filesystem::path log = std::filesystem::absolute(root + "-pb.log");
    std::filesystem::remove(log);
    Variable builder(std::string(exporter::kGogPipelineBuilderPath), root + "/no-builder");
    Variable user(std::string(exporter::kGogUser), "");
    Variable password(std::string(exporter::kGogPassword), "");
    Variable record("FAKE_PIPELINE_BUILDER_LOG", log.string());
    Variable refuse("FAKE_PIPELINE_BUILDER_FAIL", "");
    exporter::PublishOptions options;
    options.store = "gog";
    options.project = root;
    options.upload = true;
    options.build = false;

    exporter::PublishResult result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    CHECK(result.json.find("error")->find("step")->as_string() == "setup");
    CHECK(contains(result.json.find("error")->find("message")->as_string(),
                   "SLASH_GOG_PIPELINE_BUILDER_PATH names"));
    builder.set(SLASH_FAKE_PIPELINE_BUILDER);
    user.set("builder");
    result = exporter::publish_game(options);
    CHECK(contains(result.json.find("error")->find("message")->as_string(), "GOG_PASSWORD"));
    password.set("hunter22");

    REQUIRE(slash::platform::create_directories(root + "/dist/pc").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/SpaceGame.exe", "MZ").ok());
    REQUIRE(slash::platform::write_file(root + "/dist/pc/game.pck", "data").ok());
    result = exporter::publish_game(options);
    REQUIRE_MESSAGE(result.ok, json::write(result.json));
    CHECK(std::filesystem::exists(root + "/.slash/publish/gog/pc.json"));
    std::string line;
    std::istringstream lines(read(log));
    std::getline(lines, line);
    CHECK(line == "builder windows 1207658924 1.2.0 2 SpaceGame.exe");

    refuse.set("wrong password");
    result = exporter::publish_game(options);
    REQUIRE_FALSE(result.ok);
    const json::Value& error = *result.json.find("error");
    CHECK(error.find("step")->as_string() == "push");
    CHECK(contains(error.find("tail")->as_string(), "Signing in as builder with ***"));
    CHECK_FALSE(contains(json::write(result.json), "hunter22"));
    std::filesystem::remove_all(root);
    std::filesystem::remove(log);
}

TEST_CASE("publish rejects installer and packaged desktop formats for store uploaders") {
    const std::string root = "publish_package_guards_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "Space Game", "version": "1.2.0",
                    "main_scene": "main.scene.json"})")
                .ok());
    REQUIRE(
        slash::platform::write_file(root + "/main.scene.json", R"({"format": 1, "entities": {}})")
            .ok());
    REQUIRE(slash::platform::write_file(root + "/export_presets.json",
                                        R"({"format": 1,
                    "presets": {
                        "mac-dmg": {"platform": "macos", "macos": {"package": "dmg"}},
                        "mac-pkg": {"platform": "macos", "macos": {"package": "pkg"}},
                        "win-msix": {"platform": "windows",
                                     "windows": {"package": "msix", "publisher": "CN=Example"}},
                        "linux-appimage": {"platform": "linux",
                                           "linux": {"package": "appimage"}}
                    },
                    "stores": {
                        "itch": {"project": "player/space-game"},
                        "steam": {"app": "480", "depots": {"mac-dmg": "481", "win-msix": "482",
                                                           "linux-appimage": "483"}},
                        "epic": {"organization": "org", "product": "prod",
                                 "artifacts": {"mac-pkg": "art1", "win-msix": "art2"}},
                        "gog": {"product": "1207658924", "presets": ["mac-dmg", "win-msix"]}
                    }})")
                .ok());

    const auto check_rejected = [&](std::string_view store, std::string_view preset,
                                    std::string_view pkg) {
        exporter::PublishOptions options;
        options.store = std::string(store);
        options.project = root;
        options.upload = false;
        options.build = false;
        options.targets = {std::string(preset)};
        const exporter::PublishResult result = exporter::publish_game(options);
        CHECK_FALSE(result.ok);
        const std::string text = json::write(result.json);
        CHECK(contains(text, pkg));
    };

    check_rejected("itch", "mac-dmg", "dmg");
    check_rejected("itch", "mac-pkg", "pkg");
    check_rejected("itch", "win-msix", "msix");
    check_rejected("itch", "linux-appimage", "appimage");
    check_rejected("steam", "mac-dmg", "dmg");
    check_rejected("steam", "win-msix", "msix");
    check_rejected("steam", "linux-appimage", "appimage");
    check_rejected("epic", "mac-pkg", "pkg");
    check_rejected("epic", "win-msix", "msix");
    check_rejected("gog", "mac-dmg", "dmg");
    check_rejected("gog", "win-msix", "msix");

    std::filesystem::remove_all(root);
}
