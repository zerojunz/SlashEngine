// Client-side prediction and lag compensation over a slow link: three worlds in one program, a
// server and two clients on a local network with 6 ticks (100 ms) of lag each way. The first
// client drives the player: it moves at once on its screen, the server runs its inputs when they
// arrive, and the second client, the watcher, shows it a little behind, smoothly. The server then
// shuts a gate the driver hasn't heard about: the driver's prediction runs through it, the
// server's answer stops it, and the driver takes the server's word and replays its inputs. Last,
// the watcher shoots where it sees the player, and the server checks the shot where the watcher
// saw it.
#include "slash/net/local.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

using namespace slash;

namespace {

constexpr double kTick = 1.0 / 60.0;

constexpr std::string_view kScene = R"({"entities": {
  "player": {"components": {"Transform2D": {}, "StaticBody2D": {},
    "Collider2D": {"size": [10, 20]}, "NetRewind": {},
    "NetPredict": {"function": "walk", "controller": 2, "state": ["Transform2D/position"]}}},
  "gate": {"components": {"Transform2D": {"position": [100, 0]},
    "Collider2D": {"size": [4, 40], "disabled": true},
    "NetSync": {"properties": [{"path": "Collider2D/disabled", "replication_mode": "on_change"}]}}}
}, "format": 1})";

// The prediction function every peer registers: one input, one tick. It walks the player along
// x and stops it at the gate while the gate is shut.
void walk(world::World& world, entt::entity entity, const json::Value& input, double seconds) {
    auto& place = world.ecs().get<world::Transform2D>(entity).position;
    place.x += static_cast<real_t>(input.find("x")->as_double() * 60.0 * seconds);
    const entt::entity gate = world.find("gate");
    if (!world.ecs().get<world::Collider2D>(gate).disabled) {
        const real_t stop = world.ecs().get<world::Transform2D>(gate).position.x - 7.0F;
        place.x = std::min(place.x, stop);
    }
}

struct Machine {
    world::ComponentRegistry components;
    std::unique_ptr<world::World> world;
    int corrections = 0;

    Machine() {
        world::register_builtin_components(components);
        world = std::make_unique<world::World>(components);
        (void)world::load_scene(*world, json::parse(kScene).value());
        world->set_event_listener([this](const world::Event& event) {
            corrections += event.kind == "prediction_corrected" ? 1 : 0;
        });
        net::install(*world);
        physics2d::install(*world);
        net::multiplayer(*world).add_prediction("walk", walk);
    }

    [[nodiscard]] net::Multiplayer& mp() const { return net::multiplayer(*world); }
    [[nodiscard]] double x() const {
        return static_cast<double>(
            world->ecs().get<world::Transform2D>(world->find("player")).position.x);
    }
};

struct Game {
    net::LocalNetwork network{{.latency = 6}};
    Machine server;
    Machine driver;
    Machine watcher;

    void step() {
        for (Machine* machine : {&server, &driver, &watcher}) {
            machine->world->step(kTick);
        }
    }
};

void print_tick(Game& game) {
    const Machine& server = game.server;
    const Machine& driver = game.driver;
    const Machine& watcher = game.watcher;
    const net::PredictionStatus mine = driver.mp().predictions().front();
    std::printf("tick %3llu: server %6.2f | driver %6.2f, %2d inputs pending | watcher %6.2f, "
                "showing server tick %.1f\n",
                static_cast<unsigned long long>(server.world->tick()), server.x(), driver.x(),
                mine.pending, watcher.x(), watcher.mp().view_tick(1));
}

// A ray down through x, on the server.
bool hits(const Machine& server, double x) {
    const auto ray = physics2d::raycast(*server.world, {static_cast<real_t>(x), -50.0F},
                                        {static_cast<real_t>(x), 50.0F});
    return ray.has_value();
}

} // namespace

int main() {
    Game game;
    net::LocalNetwork& network = game.network;
    Machine& server = game.server;
    const Machine& driver = game.driver;
    const Machine& watcher = game.watcher;
    (void)server.mp().set_peer(network.host().value());
    (void)driver.mp().set_peer(network.join().value());
    (void)watcher.mp().set_peer(network.join().value());
    while (watcher.mp().peer_ids().size() < 2) {
        game.step();
    }
    std::printf("connected: driver %d, watcher %d, at tick %llu\n", driver.mp().unique_id(),
                watcher.mp().unique_id(), static_cast<unsigned long long>(server.world->tick()));

    // The driver walks right, a unit a tick; the server shuts the gate when the driver has already
    // walked past where it stops the player, before the driver can hear of it.
    const std::uint64_t start = server.world->tick();
    double aim = 0.0;
    std::uint64_t shot = 0;
    for (int tick = 1; tick <= 120; ++tick) {
        (void)driver.mp().input("player", json::Object{{"x", 1}});
        if (tick == 95) {
            server.world->ecs().get<world::Collider2D>(server.world->find("gate")).disabled = false;
            std::printf("tick %3llu: the server shuts the gate at x 100, with the driver at %.2f\n",
                        static_cast<unsigned long long>(server.world->tick()), driver.x());
        }
        game.step();
        if (tick == 25) {
            // The watcher shoots where it sees the player; the shot reaches the server 6 ticks on.
            aim = watcher.x();
            shot = watcher.world->tick();
        }
        if (tick == 31) {
            const double then = server.mp().view_tick(3);
            bool rewound = false;
            (void)server.mp().rewind(then, [&] { rewound = hits(server, aim); });
            std::printf("tick %3llu: the watcher's shot at x %.2f, from tick %llu, reaches the "
                        "server, which has the player at %.2f: %s now, %s at the watcher's tick "
                        "%.1f\n",
                        static_cast<unsigned long long>(server.world->tick()), aim,
                        static_cast<unsigned long long>(shot), server.x(),
                        hits(server, aim) ? "a hit" : "a miss", rewound ? "a hit" : "a miss", then);
        }
        if (tick % 10 == 0) {
            print_tick(game);
        }
    }
    for (int tick = 0; tick < 20; ++tick) {
        game.step();
    }
    print_tick(game);
    const net::PredictionStatus mine = driver.mp().predictions().front();
    std::printf("the driver took the server's word %d time%s (%d prediction_corrected); "
                "the server ran its inputs up to %u of 120, from tick %llu\n",
                mine.corrections, mine.corrections == 1 ? "" : "s", driver.corrections, mine.acked,
                static_cast<unsigned long long>(start));
    return 0;
}
