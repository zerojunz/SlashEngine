
#include "slash/canvas/gpu_particles.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/scene3d/gpu_particles.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

json::Value call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
    return reply.value;
}

std::vector<render::Particle3D> live(command::Session& session, std::string_view id) {
    const world::World& world = session.world();
    const entt::entity entity = world.find(id);
    const auto& emitter = world.ecs().get<const world::GpuEmitter3D>(entity);
    const auto process =
        session.assets().load<slash::canvas::ProcessMaterial>(emitter.particle_rules);
    if (!process) {
        std::exit(1);
    }
    return slash::scene3d::gpu_particles_3d(world, entity, process.value()->space);
}

void count_sparks(command::Session& session) {
    int below = 0;
    int resting = 0;
    const std::vector<render::Particle3D> sparks = live(session, "sparks");
    for (const render::Particle3D& spark : sparks) {
        below += spark.origin.y < -0.05F ? 1 : 0;
        resting += spark.origin.y < 0.1F && std::abs(spark.velocity.y) < 0.5F ? 1 : 0;
    }
    std::printf("sparks: %zu alive, %d below the floor, %d resting on it\n", sparks.size(), below,
                resting);
}

void count_rain(command::Session& session) {
    int under = 0;
    int beside = 0;
    for (const render::Particle3D& drop : live(session, "rain")) {
        const float dx = drop.origin.x - 3.0F;
        const float dz = drop.origin.z;
        if (drop.origin.y > 1.0F) {
            continue;
        }
        if ((dx * dx) + (dz * dz) < 0.5F) {
            ++under;
        } else {
            ++beside;
        }
    }
    std::printf("rain below the umbrella's middle: %d under it, %d beside it\n", under, beside);
}

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "scene.open", R"({"path": "main.scene.json"})");

    call(session, "step", R"({"ticks": 120})");
    call(session, "particles.eval", R"({"id": "sparks"})");
    count_sparks(session);
    count_rain(session);

    call(session, "component.set",
         R"({"id": "umbrella", "components": {"ParticleColliderSphere3D": {"cull_mask": 2}}})");
    call(session, "step", R"({"ticks": 60})");
    count_rain(session);
    return 0;
}
