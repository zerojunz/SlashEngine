#include "slash/npc/crowd.hpp"

#include "slash/core/math.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <utility>

namespace slash::npc {

namespace {

// Each tier moves its agents every this many ticks: near, middle, far, culled.
constexpr std::array<std::uint64_t, 4> kTierPeriods{1, 4, 16, 16};

// A number from 0 to 1 that depends only on its inputs, the same on every platform.
float hash01(std::uint32_t seed, std::uint32_t index, std::uint32_t salt) {
    std::uint32_t x = seed ^ (index * 0x9E3779B9U) ^ (salt * 0x85EBCA6BU);
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return static_cast<float>(x >> 8U) / static_cast<float>(1U << 24U);
}

float span(Vec3 v) {
    const auto x = static_cast<double>(v.x);
    const auto y = static_cast<double>(v.y);
    const auto z = static_cast<double>(v.z);
    return static_cast<float>(std::sqrt((x * x) + (y * y) + (z * z)));
}

float flat_span(Vec3 v) {
    const auto x = static_cast<double>(v.x);
    const auto z = static_cast<double>(v.z);
    return static_cast<float>(std::sqrt((x * x) + (z * z)));
}

// The tier of an agent this far from the viewer: 0 near, 1 middle, 2 far, 3 culled.
std::uint8_t tier_of(const world::Crowd3D& crowd, float away) {
    if (away > static_cast<float>(crowd.lod_distances.z)) {
        return 3;
    }
    if (away > static_cast<float>(crowd.lod_distances.y)) {
        return 2;
    }
    if (away > static_cast<float>(crowd.lod_distances.x)) {
        return 1;
    }
    return 0;
}

Vec3 read3(const std::vector<float>& agents, std::size_t at) {
    return {static_cast<real_t>(agents[at]), static_cast<real_t>(agents[at + 1]),
            static_cast<real_t>(agents[at + 2])};
}

void write3(std::vector<float>& agents, std::size_t at, Vec3 v) {
    agents[at] = static_cast<float>(v.x);
    agents[at + 1] = static_cast<float>(v.y);
    agents[at + 2] = static_cast<float>(v.z);
}

// The speed of agent index: the crowd's, varied.
float speed_of(const world::Crowd3D& crowd, std::size_t index) {
    const float vary = (hash01(crowd.seed, static_cast<std::uint32_t>(index), 1) * 2.0F) - 1.0F;
    return crowd.speed * std::max(0.0F, 1.0F + (vary * crowd.speed_variation));
}

// A random place in the crowd's box.
Vec3 place_in_box(const world::Crowd3D& crowd, std::uint32_t index, std::uint32_t salt) {
    const auto side = [&](float extent, std::uint32_t axis) {
        return static_cast<real_t>(((hash01(crowd.seed, index, salt + axis) * 2.0F) - 1.0F) *
                                   extent);
    };
    return {side(crowd.extents.x, 0), side(crowd.extents.y, 1), side(crowd.extents.z, 2)};
}

// The crowd system's view of one crowd for a tick.
class Mover {
public:
    Mover(world::World& world, entt::entity entity, world::Crowd3D& crowd,
          const world::Tree3D& tree)
        : world_(world), crowd_(crowd) {
        if (world.ecs().all_of<world::Transform3D>(entity)) {
            to_world_ = tree.global(entity);
            to_local_ = to_world_.inverse();
        }
        cell_ = std::max(crowd.radius * 4.0F, 0.5F);
    }

    // The next goal for agent index, which has reached arrivals goals so far.
    Vec3 next_goal(std::size_t index, std::uint64_t salt) const {
        const auto i = static_cast<std::uint32_t>(index);
        const auto s = static_cast<std::uint32_t>(salt);
        if (!crowd_.goals.empty()) {
            const auto pick = static_cast<std::size_t>(hash01(crowd_.seed, i, 101U + s) *
                                                       static_cast<float>(crowd_.goals.size()));
            return crowd_.goals[std::min(pick, crowd_.goals.size() - 1)];
        }
        return place_in_box(crowd_, i, 200U + (s * 3U));
    }

    // The next corner on the way from a place to a goal: the navigation map's path's, or the
    // goal itself.
    Vec3 corner_to(Vec3 from, Vec3 goal) {
        if (!crowd_.use_navigation) {
            return goal;
        }
        navigation::PathOptions options;
        options.navigation_layers = crowd_.navigation_layers;
        const navigation::Path<Vec3> path =
            navigation::query_path(world_, to_world_.apply(from), to_world_.apply(goal), options);
        for (const Vec3 point : path.points) {
            const Vec3 local = to_local_.apply(point);
            if (flat_span(local - from) > crowd_.arrive_distance * 0.5F) {
                return local;
            }
        }
        return path.points.empty() ? goal : to_local_.apply(path.points.back());
    }

    // Makes or drops agents until there are count.
    void fill() {
        const auto wanted = static_cast<std::size_t>(std::max(crowd_.count, 0));
        std::vector<float>& agents = crowd_.agents;
        const std::size_t have = agents.size() / kCrowdAgentFloats;
        agents.resize(wanted * kCrowdAgentFloats, 0.0F);
        for (std::size_t i = have; i < wanted; ++i) {
            const std::size_t at = i * kCrowdAgentFloats;
            Vec3 start = place_in_box(crowd_, static_cast<std::uint32_t>(i), 10U);
            if (crowd_.use_navigation) {
                const navigation::ClosestPoint3D near =
                    navigation::closest_point(world_, to_world_.apply(start));
                if (near.owner != entt::null) {
                    start = to_local_.apply(near.point);
                }
            }
            const Vec3 goal = next_goal(i, 0);
            write3(agents, at, start);
            agents[at + 3] = 0.0F;
            agents[at + 4] = 0.0F;
            write3(agents, at + 5, goal);
            write3(agents, at + 8, corner_to(start, goal));
        }
    }

    // Which tier each agent is in, by its distance from the viewer.
    std::vector<std::uint8_t> tiers(std::optional<Vec3> viewer) const {
        const std::size_t n = crowd_.agents.size() / kCrowdAgentFloats;
        std::vector<std::uint8_t> out(n, 0);
        if (!viewer) {
            return out;
        }
        const Vec3 at = to_local_.apply(*viewer);
        for (std::size_t i = 0; i < n; ++i) {
            const float away = span(read3(crowd_.agents, i * kCrowdAgentFloats) - at);
            out[i] = tier_of(crowd_, away);
        }
        return out;
    }

    // Moves the agents whose turn it is this tick.
    void step(double seconds, std::uint64_t tick, const std::vector<std::uint8_t>& tier) {
        std::vector<float>& agents = crowd_.agents;
        const std::size_t n = agents.size() / kCrowdAgentFloats;
        build_grid();
        const float reach = crowd_.radius * 4.0F;
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t period = kTierPeriods[tier[i]];
            if ((tick + i) % period != 0) {
                continue;
            }
            const auto dt = static_cast<float>(seconds * static_cast<double>(period));
            const std::size_t at = i * kCrowdAgentFloats;
            Vec3 position = read3(agents, at);
            Vec3 goal = read3(agents, at + 5);
            Vec3 corner = read3(agents, at + 8);
            const float speed = speed_of(crowd_, i);
            // Arrived at the goal: pick another. At a corner: find the next.
            if (flat_span(goal - position) <= crowd_.arrive_distance) {
                ++crowd_.arrived;
                goal = next_goal(i, static_cast<std::uint64_t>(crowd_.arrived));
                write3(agents, at + 5, goal);
                corner = corner_to(position, goal);
            } else if (flat_span(corner - position) <= crowd_.arrive_distance * 0.5F) {
                corner = corner_to(position, goal);
            }
            write3(agents, at + 8, corner);
            Vec3 way = corner - position;
            way.y = 0.0F;
            const float length = flat_span(way);
            Vec3 desired{};
            if (length > 1e-4F) {
                desired = way * static_cast<real_t>(speed / length);
            }
            // Steer apart from neighbours, the near ones harder; far tiers don't.
            Vec3 push{};
            if (crowd_.separation > 0.0F && tier[i] <= 1 && reach > 0.0F) {
                visit_neighbours(position, [&](std::size_t other) {
                    if (other == i) {
                        return;
                    }
                    Vec3 apart = position - read3(agents, other * kCrowdAgentFloats);
                    apart.y = 0.0F;
                    const float d = flat_span(apart);
                    if (d >= reach) {
                        return;
                    }
                    if (d < 1e-4F) {
                        // On top of each other: part by index.
                        const float angle = static_cast<float>(i) * 2.399963F;
                        const slash::Vec2f turn = slash::cos_sin(angle);
                        apart = {static_cast<real_t>(turn.x), 0.0F, static_cast<real_t>(turn.y)};
                        push = push + apart;
                        return;
                    }
                    push = push + (apart * static_cast<real_t>((1.0F - (d / reach)) / d));
                });
            }
            Vec3 velocity = desired + (push * static_cast<real_t>(crowd_.separation * speed));
            const float fast = flat_span(velocity);
            if (fast > speed * 1.5F && fast > 0.0F) {
                velocity = velocity * static_cast<real_t>(speed * 1.5F / fast);
            }
            position = position + (velocity * static_cast<real_t>(dt));
            // Follow the slope to the corner.
            if (length > 1e-4F) {
                const auto rise = static_cast<float>(corner.y - position.y);
                const float step = std::min(1.0F, flat_span(velocity) * dt / length);
                position.y += static_cast<real_t>(rise * step);
            }
            write3(agents, at, position);
            agents[at + 3] = static_cast<float>(velocity.x);
            agents[at + 4] = static_cast<float>(velocity.z);
        }
    }

    // Puts an instance per agent not culled in the entity's ModelInstances3D.
    void draw(entt::entity entity, const std::vector<std::uint8_t>& tier) {
        auto* instances = world_.ecs().try_get<world::ModelInstances3D>(entity);
        if (instances == nullptr) {
            return;
        }
        const std::vector<float>& agents = crowd_.agents;
        const std::size_t n = agents.size() / kCrowdAgentFloats;
        std::vector<world::MultiMeshInstance> shown;
        shown.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (tier[i] == 3) {
                continue;
            }
            const std::size_t at = i * kCrowdAgentFloats;
            const float vx = agents[at + 3];
            const float vz = agents[at + 4];
            world::MultiMeshInstance instance;
            instance.position = read3(agents, at);
            // Models face -z: turn each to the way it walks.
            if ((vx * vx) + (vz * vz) > 1e-6F) {
                instance.rotation.y = static_cast<real_t>(slash::atan2(-vx, -vz));
            }
            shown.push_back(instance);
        }
        if (instances->instances != shown) {
            instances->instances = std::move(shown);
            instances->visible_instance_count = -1;
        }
    }

private:
    std::int64_t key(Vec3 p) const {
        const auto x = static_cast<std::int64_t>(std::floor(static_cast<float>(p.x) / cell_));
        const auto z = static_cast<std::int64_t>(std::floor(static_cast<float>(p.z) / cell_));
        return (x * 73856093) ^ (z * 19349663);
    }

    void build_grid() {
        grid_.clear();
        const std::size_t n = crowd_.agents.size() / kCrowdAgentFloats;
        for (std::size_t i = 0; i < n; ++i) {
            grid_[key(read3(crowd_.agents, i * kCrowdAgentFloats))].push_back(i);
        }
    }

    template <typename F>
    void visit_neighbours(Vec3 p, F&& visit) const {
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dz = -1; dz <= 1; ++dz) {
                const Vec3 q{p.x + static_cast<real_t>(static_cast<float>(dx) * cell_), p.y,
                             p.z + static_cast<real_t>(static_cast<float>(dz) * cell_)};
                const auto found = grid_.find(key(q));
                if (found == grid_.end()) {
                    continue;
                }
                for (const std::size_t other : found->second) {
                    visit(other);
                }
            }
        }
    }

    world::World& world_;
    world::Crowd3D& crowd_;
    world::Affine3D to_world_;
    world::Affine3D to_local_;
    float cell_ = 1.0F;
    std::unordered_map<std::int64_t, std::vector<std::size_t>> grid_;
};

// Where the viewer is: the crowd's, or the current camera's; none with neither.
std::optional<Vec3> viewer_of(const world::World& world, const world::Crowd3D& crowd,
                              const world::Tree3D& tree) {
    entt::entity viewer = crowd.viewer;
    if (viewer == entt::null || !world.valid(viewer)) {
        viewer = world::current_camera(world, tree);
    }
    if (viewer == entt::null || !world.valid(viewer) ||
        !world.ecs().all_of<world::Transform3D>(viewer)) {
        return std::nullopt;
    }
    return tree.global(viewer).origin;
}

} // namespace

CrowdAgent crowd_agent(const std::vector<float>& agents, std::size_t index) {
    const std::size_t at = index * kCrowdAgentFloats;
    CrowdAgent out;
    if (at + kCrowdAgentFloats > agents.size()) {
        return out;
    }
    out.position = read3(agents, at);
    out.velocity = {static_cast<real_t>(agents[at + 3]), 0.0F, static_cast<real_t>(agents[at + 4])};
    out.goal = read3(agents, at + 5);
    out.corner = read3(agents, at + 8);
    return out;
}

CrowdStats crowd_stats(const world::World& world, entt::entity entity) {
    CrowdStats out;
    const auto* crowd = world.valid(entity) ? world.ecs().try_get<world::Crowd3D>(entity) : nullptr;
    if (crowd == nullptr) {
        return out;
    }
    const world::Tree3D tree(world);
    const std::size_t n = crowd->agents.size() / kCrowdAgentFloats;
    out.count = static_cast<int>(n);
    out.arrived = crowd->arrived;
    const std::optional<Vec3> viewer = viewer_of(world, *crowd, tree);
    world::Affine3D to_local;
    if (world.ecs().all_of<world::Transform3D>(entity)) {
        to_local = tree.global(entity).inverse();
    }
    double speeds = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const CrowdAgent agent = crowd_agent(crowd->agents, i);
        std::uint8_t tier = 0;
        if (viewer) {
            const float away = span(agent.position - to_local.apply(*viewer));
            tier = tier_of(*crowd, away);
        }
        ++out.lod[static_cast<std::size_t>(tier)];
        const float fast = flat_span(agent.velocity);
        speeds += static_cast<double>(fast);
        if (fast < speed_of(*crowd, i) * 0.1F) {
            ++out.stopped;
        }
        if (i == 0) {
            out.low = agent.position;
            out.high = agent.position;
        }
        out.low = {std::min(out.low.x, agent.position.x), std::min(out.low.y, agent.position.y),
                   std::min(out.low.z, agent.position.z)};
        out.high = {std::max(out.high.x, agent.position.x), std::max(out.high.y, agent.position.y),
                    std::max(out.high.z, agent.position.z)};
    }
    out.average_speed = n > 0 ? static_cast<float>(speeds / static_cast<double>(n)) : 0.0F;
    return out;
}

void install_crowds(world::World& world) {
    world.add_system(
        "crowds",
        [](world::World& w, double tick_seconds) {
            std::vector<entt::entity> crowds;
            for (const entt::entity entity : w.ecs().view<world::Crowd3D>()) {
                crowds.push_back(entity);
            }
            if (crowds.empty()) {
                return;
            }
            std::ranges::reverse(crowds);
            const world::Tree3D tree(w);
            for (const entt::entity entity : crowds) {
                auto& crowd = w.ecs().get<world::Crowd3D>(entity);
                Mover mover(w, entity, crowd, tree);
                mover.fill();
                const std::vector<std::uint8_t> tier = mover.tiers(viewer_of(w, crowd, tree));
                if (crowd.enabled) {
                    mover.step(tick_seconds, w.tick(), tier);
                }
                mover.draw(entity, tier);
            }
        },
        {.doc = "Moves each Crowd3D's agents to their goals along navigation paths, keeping them "
                "apart, near ones every tick and far ones less often, and draws them with its "
                "ModelInstances3D.",
         .priority = 963});
}

} // namespace slash::npc
