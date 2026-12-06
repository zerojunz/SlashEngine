// Grains: a heap of sand poured into a pit, a dormant brick wall that a blast turns to rubble
// where it hits, a lump of flesh on a bone that tears loose when the bone is yanked away, rot
// that spreads through a log by infection, and a clay crate that fills a model's volume and draws
// as one surface. Each is a .grains.json recipe on a Grains3D, stepped by the grains system that
// canvas::install adds.
#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/grains.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace slash;

namespace {

// The recipes, as a game keeps them in its project folder.
const std::map<std::string, std::string, std::less<>> kFiles = {
    {"sand.grains.json", R"({"format": 1, "name": "Sand", "grain_radius": 0.05, "friction": 0.6})"},
    {"brick.grains.json", R"({"format": 1, "name": "Brick", "grain_radius": 0.05,
        "friction": 0.3, "glue": {"reach": 1.5}, "attachment": {"start": "dormant"},
        "look": {"color": [0.62, 0.3, 0.22, 1]}})"},
    {"flesh.grains.json", R"({"format": 1, "name": "Flesh", "grain_radius": 0.05,
        "glue": {"reach": 1.5, "stiffness": 0.4, "break": 0.4, "plasticity": 1},
        "attachment": {"start": "attached", "stiffness": 0.4, "break": 0.25},
        "look": {"color": [0.85, 0.55, 0.5, 1], "wound_mix": 0.8, "upres": 3}})"},
    {"rot.grains.json", R"({"format": 1, "name": "Rotting log", "grain_radius": 0.05,
        "glue": {"reach": 1.5}, "attachment": {"start": "dormant"}, "infection": 3,
        "gravity_scale": 0})"},
    {"clay.grains.json", R"({"format": 1, "name": "Clay", "grain_radius": 0.05,
        "glue": {"reach": 1.5}, "attachment": {"start": "dormant"},
        "look": {"color": [0.7, 0.5, 0.4, 1], "surface": true}})"},
    {"crate.model.json", R"({"format": 1,
        "parts": [{"name": "crate", "shape": "box", "size": [0.6, 0.4, 0.4]}]})"},
};

float top_of(const world::Grains& grains) {
    float top = -1e30F;
    for (const Vec3f& p : grains.position) {
        top = std::max(top, p.y);
    }
    return top;
}

// Free grains lying on the ground (within a grain's width of y 0).
std::size_t on_ground(const world::Grains& grains) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < grains.size(); ++i) {
        if (grains.phase[i] == world::GrainPhase::Free && grains.position[i].y < 0.1F) {
            ++count;
        }
    }
    return count;
}

} // namespace

int main() {
    asset::Assets assets{
        asset::FileSource{.read = [](std::string_view path) -> Result<std::string> {
                              const auto it = kFiles.find(path);
                              if (it == kFiles.end()) {
                                  return make_error(ErrorCode::NotFound, "no such file");
                              }
                              return it->second;
                          },
                          .stamp = [](std::string_view path) -> std::optional<asset::FileStamp> {
                              const auto it = kFiles.find(path);
                              if (it == kFiles.end()) {
                                  return std::nullopt;
                              }
                              return asset::FileStamp{.modified = 1, .size = it->second.size()};
                          }}};
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World w(components);
    canvas::install(w, assets);
    std::map<std::string, int> events;
    w.set_event_listener([&events](const world::Event& event) { ++events[event.kind]; });
    const auto step = [&w](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            w.step(1.0 / 60.0);
        }
    };

    // A column of sand falls into a pit two meters wide and spreads into a heap.
    const entt::entity pit = w.create("pit").value();
    w.ecs().emplace<world::Transform3D>(pit).position = Vec3{0.0F, 1.0F, 0.0F};
    auto& sand = w.ecs().emplace<world::Grains3D>(pit);
    sand.recipe = "sand.grains.json";
    sand.fill_size = Vec3{0.4F, 1.6F, 0.4F};
    sand.bounds_size = Vec3{2.0F, 2.0F, 2.0F};

    // A wall of bricks, dormant: it stands as one piece until something wakes its grains.
    const entt::entity wall = w.create("wall").value();
    w.ecs().emplace<world::Transform3D>(wall).position = Vec3{4.0F, 0.5F, 0.0F};
    auto& bricks = w.ecs().emplace<world::Grains3D>(wall);
    bricks.recipe = "brick.grains.json";
    bricks.fill_size = Vec3{1.2F, 1.0F, 0.2F};
    bricks.bounds_size = Vec3{3.0F, 1.0F, 3.0F}; // the ground under it, at y 0

    // Flesh held to a bone by attachments that break when pulled a quarter meter from home.
    const entt::entity bone = w.create("bone").value();
    w.ecs().emplace<world::Transform3D>(bone).position = Vec3{-4.0F, 1.5F, 0.0F};
    const entt::entity meat = w.create("meat").value();
    w.ecs().emplace<world::Transform3D>(meat).position = Vec3{-4.0F, 1.5F, 0.0F};
    auto& flesh = w.ecs().emplace<world::Grains3D>(meat);
    flesh.recipe = "flesh.grains.json";
    flesh.shape = "sphere";
    flesh.fill_size = Vec3{0.5F, 0.0F, 0.0F};
    flesh.attach_to = "bone";

    // A log in the air whose rot spreads grain to grain once one grain wakes.
    const entt::entity log = w.create("log").value();
    w.ecs().emplace<world::Transform3D>(log).position = Vec3{0.0F, 3.0F, 4.0F};
    auto& rot = w.ecs().emplace<world::Grains3D>(log);
    rot.recipe = "rot.grains.json";
    rot.fill_size = Vec3{1.2F, 0.2F, 0.2F};

    // A crate model filled with clay, drawn as one smooth surface over its grains.
    const entt::entity statue = w.create("statue").value();
    w.ecs().emplace<world::Transform3D>(statue).position = Vec3{0.0F, 0.5F, -4.0F};
    auto& clay = w.ecs().emplace<world::Grains3D>(statue);
    clay.recipe = "clay.grains.json";
    clay.shape = "model";
    clay.model = "crate.model.json";

    step(150);
    const world::Grains& heap = *world::grains_of(w, pit);
    std::printf("Sand:\n  %zu grains poured from 1.6 m up settle into a heap %.1f m high\n",
                heap.size(), static_cast<double>(top_of(heap)));

    const world::Grains& standing = *world::grains_of(w, wall);
    std::printf("\nBricks:\n  %zu grains, %zu glued, %zu dormant: the wall stands as one piece\n",
                standing.size(), standing.intact_links(),
                standing.count(world::GrainPhase::Dormant));
    // A blast half a meter in front of the wall wakes the grains within 0.6 m, throwing them out
    // the back.
    const auto hit = world::wake_grains_area(w, Vec3{4.0F, 0.5F, 0.5F}, 0.6F, false, 3.0F);
    step(90);
    std::printf("  a blast in front of it wakes %zu grains, which break off and fly out the back; "
                "%zu lie on the ground\n",
                hit.empty() ? std::size_t{0} : hit[0].second, on_ground(standing));
    std::printf("  %zu grains still stand dormant\n", standing.count(world::GrainPhase::Dormant));

    const world::Grains& lump = *world::grains_of(w, meat);
    std::printf("\nFlesh:\n  %zu grains on the bone, %zu attached\n", lump.size(),
                lump.count(world::GrainPhase::Attached));
    w.ecs().patch<world::Transform3D>(bone, [](world::Transform3D& t) { t.position.y = 3.0F; });
    step(30);
    std::printf("  yanked 1.5 m up, the bone tears %zu grains loose\n",
                lump.count(world::GrainPhase::Free));
    // It draws as three smaller points a grain, for detail finer than the grains it steps.
    const world::GrainsRecipe& meat_look = *world::load_grains(w, "flesh.grains.json").value();
    std::vector<world::GrainDrawPoint> points;
    world::grain_draw_points(meat_look, lump, points);
    std::printf("  it draws as %zu points, three a grain\n", points.size());

    world::Grains& wood = *world::grains_of_mut(w, log);
    (void)world::wake_grains(wood, wood.position.front(), 0.01F, world::GrainPhase::Free, 0.0F,
                             false);
    step(20);
    const std::size_t early = wood.count(world::GrainPhase::Free);
    step(120);
    std::printf("\nRot:\n  one grain of %zu woken: %zu have caught it a third of a second later, "
                "%zu two seconds after that\n",
                wood.size(), early, wood.count(world::GrainPhase::Free));

    const world::Grains& crate = *world::grains_of(w, statue);
    std::vector<render::Vertex3D> corners;
    std::vector<std::uint32_t> triangles;
    scene3d::grain_surface(*world::load_grains(w, "clay.grains.json").value(), crate, {}, corners,
                           triangles);
    std::printf("\nClay:\n  %zu grains fill the crate model's volume; they draw as one surface of "
                "%zu triangles\n",
                crate.size(), triangles.size() / 3);

    std::printf("\nEvents: grains_woke %d (the blast and each tick the rot spread), "
                "grains_detached %d\n",
                events["grains_woke"], events["grains_detached"]);
    return 0;
}
