#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/services/online.hpp"
#include "slash/services/services.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace command = slash::command;
namespace json = slash::json;
namespace services = slash::services;
namespace world = slash::world;

namespace {

constexpr double kTick = 1.0 / 60.0;

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

using Lines = std::vector<std::string>;

services::LobbyMember member(std::string name) {
    services::LobbyMember out;
    out.name = std::move(name);
    return out;
}

// A world with the services on the test online backend, and the online events it hears.
struct Scene {
    world::ComponentRegistry components;
    world::World world{components};

    explicit Scene(services::OnlineTestSettings settings = {}) {
        world::register_builtin_components(components);
        services::install(world);
        services::use_test_online(world, std::move(settings));
    }

    // The events of the next ticks, as "kind id key=value...".
    Lines run(int ticks = 1) {
        Lines out;
        for (int i = 0; i < ticks; ++i) {
            world.step(kTick);
            for (const services::OnlineEvent& event : services::online_events(world)) {
                std::string line = event.kind + " " + event.id;
                if (event.data.is_object()) {
                    for (const auto& [key, value] : event.data.as_object()) {
                        line += " " + key + "=" + json::write(value, json::Style::Compact);
                    }
                }
                out.push_back(std::move(line));
            }
        }
        return out;
    }
};

// A backend that remembers the calls made to it, as an SDK package's would be made.
class Recorder final : public services::OnlineBackend {
public:
    explicit Recorder(std::shared_ptr<Lines> calls) : calls_(std::move(calls)) {}
    [[nodiscard]] std::string_view name() const override { return "recorder"; }
    void start(const std::shared_ptr<services::OnlineReports>& reports) override {
        reports->logged_in("epic-1", "Player");
        calls_->push_back("start");
    }
    void create_lobby(const services::LobbySpec& spec) override {
        calls_->push_back("create " + spec.bucket);
    }
    void find_lobbies(const services::LobbyQuery& query) override {
        calls_->push_back("find " + query.bucket);
    }
    void join_lobby(std::string_view id) override { calls_->push_back("join " + std::string(id)); }
    void leave_lobby(std::string_view id) override {
        calls_->push_back("leave " + std::string(id));
    }
    void set_lobby_attribute(std::string_view, std::string_view key, const json::Value&) override {
        calls_->push_back("set " + std::string(key));
    }
    void set_member_attribute(std::string_view, std::string_view key, const json::Value&) override {
        calls_->push_back("member " + std::string(key));
    }
    void kick(std::string_view, std::string_view player) override {
        calls_->push_back("kick " + std::string(player));
    }
    void set_input_muted(std::string_view, bool muted) override {
        calls_->push_back(muted ? "mic off" : "mic on");
    }
    void set_player_muted(std::string_view, std::string_view player, bool) override {
        calls_->push_back("mute " + std::string(player));
    }

private:
    std::shared_ptr<Lines> calls_;
};

} // namespace

TEST_CASE("the player logs in, creates a lobby others join, and hears who talks") {
    services::OnlineTestSettings settings;
    settings.joiners = {"Ana", "Bo"};
    settings.join_ticks = 10;
    settings.talkers = {"Bo"};
    Scene scene(settings);
    // The test service logs the player in at once, with no event.
    CHECK(services::online_status(scene.world) == services::OnlineStatus::LoggedIn);
    CHECK(services::online_player_id(scene.world) == "test-player");

    services::LobbySpec spec;
    spec.bucket = "race:eu";
    spec.max_members = 3;
    spec.attributes = {{"track", json::Value("canyon")}};
    REQUIRE(services::create_lobby(scene.world, spec).ok());
    CHECK(scene.run() == Lines{R"(lobby_joined lobby-1 members=1 owner="test-player")"});
    const services::Lobby* lobby = services::lobby(scene.world, "lobby-1");
    REQUIRE(lobby != nullptr);
    CHECK(lobby->attributes.at("track") == json::Value("canyon"));
    CHECK(scene.run(10) ==
          Lines{R"(member_joined lobby-1 name="Ana" player="test-Ana")", "lobby_updated lobby-1"});
    CHECK(scene.run(10) ==
          Lines{R"(member_joined lobby-1 name="Bo" player="test-Bo")", "lobby_updated lobby-1"});
    CHECK(scene.run() == Lines{R"(voice_talking lobby-1 player="test-Bo" talking=true)"});
    CHECK(services::lobby(scene.world, "lobby-1")->members.size() == 3);

    // The owner changes the lobby, mutes Bo for themselves and kicks Ana.
    REQUIRE(
        services::set_lobby_attribute(scene.world, "lobby-1", "track", json::Value("coast")).ok());
    REQUIRE(services::set_player_muted(scene.world, "lobby-1", "test-Bo", true).ok());
    REQUIRE(services::kick_member(scene.world, "lobby-1", "test-Ana").ok());
    CHECK(scene.run() == Lines{"lobby_updated lobby-1", "lobby_updated lobby-1",
                               R"(member_left lobby-1 name="Ana" player="test-Ana")",
                               "lobby_updated lobby-1"});
    lobby = services::lobby(scene.world, "lobby-1");
    CHECK(lobby->attributes.at("track") == json::Value("coast"));
    CHECK(lobby->members.size() == 2);
    CHECK(lobby->members[1].muted);

    // What can't work fails at once.
    CHECK(services::kick_member(scene.world, "lobby-1", "test-player").error().message ==
          "the owner can't kick themselves; leave");
    CHECK(services::join_lobby(scene.world, "lobby-1").error().message ==
          "the player is already in lobby \"lobby-1\"");
    CHECK(services::set_lobby_attribute(scene.world, "lobby-1", "9lives", json::Value(1))
              .error()
              .message.starts_with("an attribute key starts with a letter"));
    CHECK(services::leave_lobby(scene.world, "lobby-7").error().message ==
          "the player isn't in lobby \"lobby-7\"");

    REQUIRE(services::leave_lobby(scene.world, "lobby-1").ok());
    CHECK(scene.run() == Lines{R"(lobby_left lobby-1 why="left")"});
    CHECK(services::lobbies(scene.world).empty());
}

TEST_CASE("the player finds lobbies others host and joins one") {
    services::OnlineTestSettings settings;
    settings.player = "Sam";
    services::Lobby open;
    open.bucket = "race:eu";
    open.max_members = 2;
    open.attributes = {{"track", json::Value("canyon")}};
    open.members = {member("Kim")};
    services::Lobby full = open;
    full.members = {member("Lee"), member("Max")};
    services::Lobby other = open;
    other.attributes = {{"track", json::Value("coast")}};
    settings.lobbies = {open, full, other};
    settings.talkers = {"Kim"};
    Scene scene(settings);

    services::LobbyQuery query;
    query.bucket = "race:eu";
    query.attributes = {{"track", json::Value("canyon")}};
    REQUIRE(services::find_lobbies(scene.world, query).ok());
    CHECK(scene.run() == Lines{R"(lobbies_found  lobbies=["hosted-1"])"});
    REQUIRE(services::found_lobbies(scene.world).size() == 1);
    CHECK(services::found_lobbies(scene.world)[0].owner == "test-hosted-1-1");

    REQUIRE(services::join_lobby(scene.world, "hosted-1").ok());
    CHECK(scene.run() == Lines{R"(lobby_joined hosted-1 members=2 owner="test-hosted-1-1")"});
    CHECK(scene.run() == Lines{R"(voice_talking hosted-1 player="test-hosted-1-1" talking=true)"});
    CHECK(services::found_lobbies(scene.world).empty());
    // A member can't change the lobby, but can change their own attributes.
    CHECK(services::set_lobby_attribute(scene.world, "hosted-1", "track", json::Value("x"))
              .error()
              .message == "only the lobby's owner can change its attributes");
    REQUIRE(
        services::set_member_attribute(scene.world, "hosted-1", "car", json::Value("red")).ok());
    scene.run();
    CHECK(services::lobby(scene.world, "hosted-1")->members[1].attributes.at("car") ==
          json::Value("red"));
    // A full lobby fails to join.
    REQUIRE(services::join_lobby(scene.world, "hosted-2").ok());
    CHECK(scene.run() == Lines{R"(lobby_failed hosted-2 error="the lobby is full")"});
}

TEST_CASE("an SDK package's online backend gets the game's requests") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world{components};
    services::install(world);
    // With no backend every request fails.
    world.step(kTick);
    CHECK(services::find_lobbies(world, {}).error().message == "no online backend");

    auto calls = std::make_shared<Lines>();
    services::Backends backends;
    backends.online = std::make_unique<Recorder>(calls);
    services::Backends more;
    more.online = std::make_unique<Recorder>(calls);
    services::merge_backends(backends, std::move(more), "second");
    services::set_backends(world, std::move(backends));
    world.step(kTick);
    CHECK(services::online_player_id(world) == "epic-1");
    services::LobbySpec spec;
    spec.bucket = "duel";
    REQUIRE(services::create_lobby(world, spec).ok());
    services::LobbyQuery query;
    query.bucket = "duel";
    REQUIRE(services::find_lobbies(world, query).ok());
    CHECK(*calls == Lines{"start", "create duel", "find duel"});
    CHECK(services::online_state_json(world)["backend"] == json::Value("recorder"));
}

TEST_CASE("online.test and online.state drive the test service like the game would") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, command::SessionOptions{.capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("online.test", R"({"joiners": ["Ana"], "join_ticks": 5})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["test"]["joiners"] == parse(R"(["Ana"])"));
    // A refused login fails requests.
    REQUIRE(call("online.test", R"({"accept_login": false})").ok);
    reply = call("online.test", R"({"create": {"bucket": "coop"}})");
    CHECK_FALSE(reply.ok);
    CHECK(reply.message == "/create: the player isn't logged in to the online service");
    CHECK(call("online.state", "{}").value["player"] ==
          parse(R"({"error": "the test service refused the login", "status": "failed"})"));
    REQUIRE(call("online.test", R"({"accept_login": true})").ok);
    reply = call("online.test", R"({"create": {"bucket": "coop", "max_members": 2,
        "attributes": {"mode": "story"}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("test") == nullptr);
    REQUIRE(call("step", R"({"ticks": 6})").ok);
    reply = call("online.state", "{}");
    REQUIRE(reply.ok);
    CHECK(reply.value["backend"] == json::Value("test"));
    CHECK(reply.value["player"] ==
          parse(R"({"id": "test-player", "name": "Player", "status": "logged_in"})"));
    CHECK(reply.value["lobbies"] == parse(R"([{"access": "public",
        "attributes": {"mode": "story"}, "bucket": "coop", "id": "lobby-1", "max_members": 2,
        "members": [{"id": "test-player", "muted": false, "name": "Player", "talking": false},
                    {"id": "test-Ana", "muted": false, "name": "Ana", "talking": false}],
        "owner": "test-player", "voice": true}])"));
    reply = call("online.test", R"({"mute": {"lobby": "lobby-1"}, "leave": "lobby-1"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("online.test", R"({"kick": {"lobby": "nope", "player": "x"}})");
    CHECK(reply.message == "/kick: the player isn't in lobby \"nope\"");
}
