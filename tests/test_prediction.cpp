#include "slash/command/builtin.hpp"
#include "slash/command/session.hpp"
#include "slash/net/local.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

using namespace slash;

namespace {

constexpr double kTick = 1.0 / 60.0;

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

// Walks an entity along x at input "x" times 60 units a second, stopping at a "wall" entity's x
// when the world has one: the server's world has a wall the client's doesn't know of.
void walk(world::World& world, entt::entity entity, const json::Value& input, double seconds) {
    const json::Value* x = input.is_object() ? input.find("x") : nullptr;
    if (x == nullptr) {
        return;
    }
    auto& place = world.ecs().get<world::Transform2D>(entity).position;
    place.x += static_cast<real_t>(x->as_double() * 60.0 * seconds);
    if (const entt::entity wall = world.find("wall"); wall != entt::null) {
        place.x = std::min(place.x, world.ecs().get<world::Transform2D>(wall).position.x);
    }
}

// One machine: a player the client with ID 2 controls, and a target the server moves.
struct Game {
    world::ComponentRegistry components;
    std::unique_ptr<world::World> world;
    std::vector<world::Event> events;

    explicit Game(bool with_wall = false) {
        world::register_builtin_components(components);
        world = std::make_unique<world::World>(components);
        std::string scene = R"({"entities": {
            "player": {"components": {"Transform2D": {}, "NetPredict": {
                "function": "walk", "controller": 2, "state": ["Transform2D/position"]}}},
            "target": {"components": {"Transform2D": {"position": [0, 100]},
                "NetPredict": {"function": "walk", "state": ["Transform2D/position"]},
                "NetRewind": {}, "StaticBody2D": {},
                "Collider2D": {"shape": "rectangle", "size": [10, 10]}}})";
        if (with_wall) {
            scene += R"(, "wall": {"components": {"Transform2D": {"position": [5, 0]}}})";
        }
        scene += R"(}, "format": 1})";
        REQUIRE(world::load_scene(*world, parse(scene)));
        world->set_event_listener([this](const world::Event& event) { events.push_back(event); });
        net::install(*world);
        physics2d::install(*world);
        multiplayer().add_prediction("walk", walk);
    }

    [[nodiscard]] net::Multiplayer& multiplayer() const { return net::multiplayer(*world); }

    [[nodiscard]] double x(std::string_view id) const {
        return static_cast<double>(
            world->ecs().get<world::Transform2D>(world->find(id)).position.x);
    }

    [[nodiscard]] net::PredictionStatus status(std::string_view id) const {
        for (const net::PredictionStatus& status : multiplayer().predictions()) {
            if (status.entity == id) {
                return status;
            }
        }
        return {};
    }

    [[nodiscard]] int count(std::string_view kind) const {
        int n = 0;
        for (const world::Event& event : events) {
            n += event.kind == kind ? 1 : 0;
        }
        return n;
    }
};

void steps(std::initializer_list<Game*> games, int count) {
    for (int i = 0; i < count; ++i) {
        for (Game* game : games) {
            game->world->step(kTick);
        }
    }
}

// A server and two clients, 2 and 3, on a local network.
void connect(net::LocalNetwork& network, Game& server, Game& a, Game& b) {
    REQUIRE(server.multiplayer().set_peer(network.host().value()));
    REQUIRE(a.multiplayer().set_peer(network.join().value()));
    REQUIRE(b.multiplayer().set_peer(network.join().value()));
    for (int i = 0; i < 40 && b.multiplayer().peer_ids().size() < 2; ++i) {
        steps({&server, &a, &b}, 1);
    }
    REQUIRE(server.multiplayer().peer_ids() == std::vector<int>{2, 3});
    REQUIRE(a.multiplayer().unique_id() == 2);
    REQUIRE(b.multiplayer().peer_ids() == std::vector<int>{1, 2});
}

} // namespace

TEST_CASE("a local network connects through its lag, relays, and loses only unreliable packets") {
    net::LocalNetwork network({.latency = 3});
    Game server;
    Game a;
    Game b;
    REQUIRE(server.multiplayer().set_peer(network.host().value()));
    REQUIRE(a.multiplayer().set_peer(network.join().value()));
    REQUIRE(b.multiplayer().set_peer(network.join(7).value()));
    CHECK(network.join(7).error().message.find("not taken") != std::string::npos);
    // Hello, then welcome: four polls each way.
    steps({&server, &a, &b}, 4);
    CHECK(server.multiplayer().peer_ids() == std::vector<int>{2, 7});
    CHECK(a.multiplayer().peer().connection_status() == net::ConnectionStatus::Connecting);
    steps({&server, &a, &b}, 4);
    CHECK(a.multiplayer().peer().connection_status() == net::ConnectionStatus::Connected);
    steps({&server, &a, &b}, 10);
    CHECK(a.multiplayer().peer_ids() == std::vector<int>{1, 7});

    // A client's bytes reach the other through the server, a lag each way.
    const std::vector<std::uint8_t> hello{1, 2, 3};
    REQUIRE(a.multiplayer().send_bytes(hello, 7));
    steps({&server, &a, &b}, 8);
    const auto packets = b.multiplayer().take_packets();
    REQUIRE(packets.size() == 1);
    CHECK(packets[0].peer == 2);
    CHECK(packets[0].bytes == hello);

    // All of the unreliable lost, none of the reliable.
    network.set_link({.latency = 0, .loss = 1.0F});
    REQUIRE(a.multiplayer().send_bytes(hello, 1, net::TransferMode::Unreliable));
    REQUIRE(a.multiplayer().send_bytes(hello, 1, net::TransferMode::Reliable));
    steps({&server, &a, &b}, 2);
    CHECK(server.multiplayer().take_packets().size() == 1);

    // Leaving: the others hear it.
    a.multiplayer().peer().close();
    steps({&server, &a, &b}, 3);
    CHECK(server.multiplayer().peer_ids() == std::vector<int>{7});
    CHECK(b.multiplayer().peer_ids() == std::vector<int>{1});
}

TEST_CASE("a controller predicts its inputs at once and the server agrees") {
    net::LocalNetwork network({.latency = 3});
    Game server;
    Game a;
    Game b;
    connect(network, server, a, b);
    // Only the controller and the server may give inputs.
    CHECK(b.multiplayer().input("player", parse(R"({"x": 1})")).error().message ==
          "\"player\" is controlled by peer 2, not this one");
    CHECK(a.multiplayer().input("ghost", {}).error().code == ErrorCode::NotFound);

    for (int tick = 0; tick < 30; ++tick) {
        REQUIRE(a.multiplayer().input("player", parse(R"({"x": 1})")));
        steps({&server, &a, &b}, 1);
        // The controller moves at once; the server only once the input arrives.
        CHECK(a.x("player") == doctest::Approx(tick + 1.0));
    }
    CHECK(server.x("player") < a.x("player"));
    CHECK(a.status("player").pending > 0);
    steps({&server, &a, &b}, 30);
    CHECK(server.x("player") == doctest::Approx(30.0));
    CHECK(a.x("player") == doctest::Approx(30.0));
    CHECK(b.x("player") == doctest::Approx(30.0));
    const net::PredictionStatus status = a.status("player");
    CHECK(status.pending == 0);
    CHECK(status.acked == 30);
    CHECK(status.corrections == 0);
    CHECK(status.error == doctest::Approx(0.0));
    CHECK(a.count("prediction_corrected") == 0);
}

TEST_CASE("the server corrects a wrong prediction and the controller replays its inputs") {
    net::LocalNetwork network({.latency = 2});
    Game server(/*with_wall=*/true); // only the server's world has the wall at x 5
    Game a;
    Game b;
    connect(network, server, a, b);
    for (int tick = 0; tick < 12; ++tick) {
        REQUIRE(a.multiplayer().input("player", parse(R"({"x": 1})")));
        steps({&server, &a, &b}, 1);
    }
    CHECK(server.x("player") == doctest::Approx(5.0));
    steps({&server, &a, &b}, 20);
    // The controller took the server's word.
    CHECK(a.x("player") == doctest::Approx(5.0));
    CHECK(a.status("player").corrections > 0);
    CHECK(a.count("prediction_corrected") == a.status("player").corrections);
    const auto corrected = std::ranges::find(a.events, "prediction_corrected", &world::Event::kind);
    REQUIRE(corrected != a.events.end());
    CHECK(corrected->id == "player");
    CHECK(corrected->data.find("error")->as_double() > 0.0);
    CHECK(corrected->data.find("replayed") != nullptr);
}

TEST_CASE("other peers show a predicted entity behind the server, blended") {
    net::LocalNetwork network({.latency = 1});
    Game server;
    Game a;
    Game b;
    connect(network, server, a, b);
    // The server moves the target, which it controls, a unit a tick.
    std::vector<double> shown;
    for (int tick = 0; tick < 40; ++tick) {
        REQUIRE(server.multiplayer().input("target", parse(R"({"x": 1})")));
        steps({&server, &a, &b}, 1);
        shown.push_back(b.x("target"));
    }
    // b shows it 0.1 seconds (6 ticks) behind, and the link's 1 more, moving every tick.
    CHECK(server.x("target") == doctest::Approx(40.0));
    CHECK(b.x("target") < 36.0);
    CHECK(b.x("target") > 28.0);
    for (std::size_t i = 20; i < shown.size(); ++i) {
        CHECK(shown[i] > shown[i - 1]);
    }
    const double behind = b.multiplayer().view_tick(1);
    CHECK(behind < static_cast<double>(server.world->tick()));
    steps({&server, &a, &b}, 20);
    CHECK(b.x("target") == doctest::Approx(40.0));

    // With no interpolation, the newest state.
    b.world->ecs().get<world::NetPredict>(b.world->find("target")).interpolation = 0.0F;
    REQUIRE(server.multiplayer().input("target", parse(R"({"x": 1})")));
    steps({&server, &a, &b}, 3);
    CHECK(b.x("target") == doctest::Approx(41.0));
}

TEST_CASE("lag compensation checks a client's shot where that client saw its target") {
    net::LocalNetwork network({.latency = 2});
    Game server;
    Game a;
    Game b;
    connect(network, server, a, b);
    for (int tick = 0; tick < 60; ++tick) {
        REQUIRE(server.multiplayer().input("target", parse(R"({"x": 1})")));
        steps({&server, &a, &b}, 1);
    }
    // b aims at the target where it sees it, a fair way behind where the server has it.
    const double seen_x = b.x("target");
    CHECK(server.x("target") - seen_x > 6.0);
    const auto shot = [&] {
        return physics2d::raycast(*server.world, {static_cast<real_t>(seen_x), 0.0F},
                                  {static_cast<real_t>(seen_x), 200.0F});
    };
    CHECK_FALSE(shot().has_value()); // where the server has it now: a miss
    const double tick = server.multiplayer().view_tick(3);
    CHECK(tick < static_cast<double>(server.world->tick()) - 6.0);
    bool hit = false;
    const double used = server.multiplayer().rewind(tick, [&] { hit = shot().has_value(); });
    CHECK(used == doctest::Approx(tick));
    CHECK(hit);
    // Put back afterward.
    CHECK(server.x("target") == doctest::Approx(60.0));
    CHECK_FALSE(shot().has_value());
}

TEST_CASE("net commands play a predicted game on local sessions") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::register_run_commands(commands);
    const auto session = [&] {
        command::SessionOptions options;
        options.capture_logs = false;
        auto made = std::make_unique<command::Session>(components, commands, std::move(options));
        net::multiplayer(made->world()).add_prediction("walk", walk);
        return made;
    };
    const auto ok = [](command::Session& s, std::string_view name, std::string_view params) {
        command::Reply reply = s.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    };
    const char* const scene = R"({"entities": {"player": {"components": {"Transform2D": {},
        "NetPredict": {"function": "walk", "controller": 2,
                       "state": ["Transform2D/position"]}}}}, "format": 1})";
    auto server = session();
    auto client = session();
    for (command::Session* s : {server.get(), client.get()}) {
        REQUIRE(world::load_scene(s->world(), parse(scene)));
    }
    const json::Value hosted =
        ok(*server, "net.host", R"({"transport": "local", "latency": 2, "loss": 0})");
    CHECK(hosted.find("transport")->as_string() == "local");
    const std::string port = std::to_string(hosted.find("port")->as_int());
    CHECK(server->call("net.host", parse(R"({"transport": "local", "port": )" + port + "}"))
              .message.find("already has a local server") != std::string::npos);
    CHECK(server->call("net.host", parse(R"({"latency": 2})")).message ==
          "/latency: only the local transport has emulated lag and loss");
    CHECK(client->call("net.join", parse(R"({"transport": "local", "port": 999})"))
              .message.find("no local server on port 999") != std::string::npos);
    ok(*client, "net.join", R"({"transport": "local", "port": )" + port + "}");
    for (int i = 0; i < 10; ++i) {
        ok(*server, "step", "{}");
        ok(*client, "step", "{}");
    }
    CHECK(ok(*client, "net.state", "{}").find("id")->as_int() == 2);

    const json::Value given =
        ok(*client, "net.input", R"({"entity": "player", "input": {"x": 2}})");
    CHECK(given == parse(R"({"input": 1, "pending": 1})"));
    CHECK(server->call("net.input", parse(R"({"entity": "nobody"})")).code ==
          command::code::kNotFound);
    for (int i = 0; i < 8; ++i) {
        ok(*client, "step", "{}");
        ok(*server, "step", "{}");
    }
    CHECK(
        ok(*client, "net.state", "{}").find("predicted")->find("player")->find("acked")->as_int() ==
        1);
    CHECK(static_cast<double>(server->world()
                                  .ecs()
                                  .get<world::Transform2D>(server->world().find("player"))
                                  .position.x) == doctest::Approx(2.0));

    // net.rewind runs read commands only, on the server.
    const json::Value rewound = ok(*server, "net.rewind",
                                   R"({"peer": 2, "command": "entity.get",
                                       "params": {"id": "player"}})");
    CHECK(rewound.find("result")->find("id") != nullptr);
    CHECK(server->call("net.rewind", parse(R"({"command": "step"})")).message ==
          "/command: \"step\" changes the world; rewind runs read commands only");
    CHECK(client->call("net.rewind", parse(R"({"command": "entity.get"})")).message ==
          "only the server keeps what to rewind");
    ok(*server, "net.close", "{}");
}
