
#include "slash/canvas/gpu_particles.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/gpu_particles.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

void check(const slash::Result<void>& result) {
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        std::exit(1);
    }
}

void write_swirl() {
    constexpr int kSide = 4;
    constexpr std::size_t kBytes = std::size_t{8} * 8 * 4;
    render::Image image{.width = 8, .height = 8, .pixels = std::vector<std::uint8_t>(kBytes)};
    for (int z = 0; z < kSide; ++z) {
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                const float px = ((static_cast<float>(x) + 0.5F) / 2.0F) - 1.0F;
                const float pz = ((static_cast<float>(z) + 0.5F) / 2.0F) - 1.0F;
                const float length = std::sqrt((px * px) + (pz * pz));
                const std::array<float, 3> push{-pz / length, 0.0F, px / length};
                const int column = ((z % 2) * kSide) + x;
                const int row = ((z / 2) * kSide) + y;
                const auto at = static_cast<std::size_t>((row * 8) + column) * 4;
                for (std::size_t c = 0; c < 3; ++c) {
                    image.pixels[at + c] =
                        static_cast<std::uint8_t>(std::lround((push.at(c) + 1.0F) * 0.5F * 255.0F));
                }
                image.pixels[at + 3] = 255;
            }
        }
    }
    check(slash::platform::write_file("swirl.png", render::encode_png(image).value()));
    std::puts("wrote swirl.png: 8x8, 4 slices of 4x4");
}

json::Value call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
    return reply.value;
}

void validate(const command::Session& session) {
    const auto problems = slash::scene3d::check_meshes(session.world());
    std::printf("problems: %zu\n", problems.size());
    for (const auto& problem : problems) {
        std::printf("  %s%s: %s\n", std::string(session.world().id_of(problem.entity)).c_str(),
                    problem.path.c_str(), problem.message.c_str());
    }
}

void count_swirl(command::Session& session) {
    const world::World& world = session.world();
    const entt::entity dust = world.find("dust");
    const auto& emitter = world.ecs().get<const world::GpuEmitter3D>(dust);
    const auto process =
        session.assets().load<slash::canvas::ProcessMaterial>(emitter.particle_rules);
    if (!process) {
        std::exit(1);
    }
    int inside = 0;
    int turning = 0;
    for (const render::Particle3D& particle :
         slash::scene3d::gpu_particles_3d(world, dust, process.value()->space)) {
        const float rx = particle.origin.x - 2.0F;
        const float rz = particle.origin.z;
        if (rx < -1.0F || rx > 1.0F || rz < -1.0F || rz > 1.0F || particle.origin.y < -0.5F ||
            particle.origin.y > 0.5F) {
            continue;
        }
        ++inside;
        turning += (rz * particle.velocity.x) - (rx * particle.velocity.z) < 0.0F ? 1 : 0;
    }
    std::printf("in the swirl: %d particles, %d of them turning round it\n", inside, turning);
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

    write_swirl();
    call(session, "scene.open", R"({"path": "main.scene.json"})");

    call(session, "particles.eval", R"({"id": "dust", "time": 1})");
    call(session, "step", R"({"ticks": 60})");
    call(session, "particles.eval", R"({"id": "dust"})");
    call(session, "particles.eval", R"({"id": "dust", "list": true, "max_results": 3})");
    count_swirl(session);

    call(session, "component.set",
         R"({"id": "well", "components": {"ParticleAttractorSphere3D": {"cull_mask": 2}}})");
    call(session, "step", R"({"ticks": 60})");
    call(session, "particles.eval", R"({"id": "dust"})");

    call(session, "component.set",
         R"({"id": "swirl", "components": {"ParticleFlowField3D":
             {"slices_horizontal": 16}}})");
    validate(session);
    return 0;
}
