#pragma once

#include "slash/core/expression.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::world {

inline constexpr std::size_t kMaxParticleAttributes = 8;

[[nodiscard]] std::uint64_t morton_code(std::int32_t x, std::int32_t y, std::int32_t z);

class NeighborIndex {
public:
    void build(std::span<const Vec3f> points, float radius, bool flat);

    template <typename Visit>
    void around(Vec3f p, Visit&& visit) const {
        const std::array<std::int32_t, 3> c = cell(p);
        const std::int32_t z_low = flat_ ? 0 : -1;
        const std::int32_t z_high = flat_ ? 0 : 1;
        for (std::int32_t dz = z_low; dz <= z_high; ++dz) {
            for (std::int32_t dy = -1; dy <= 1; ++dy) {
                for (std::int32_t dx = -1; dx <= 1; ++dx) {
                    const auto [first, last] = range(morton_code(c[0] + dx, c[1] + dy, c[2] + dz));
                    for (std::size_t i = first; i < last; ++i) {
                        visit(sorted_[i].second);
                    }
                }
            }
        }
    }

    [[nodiscard]] std::vector<std::uint32_t> order() const;
    [[nodiscard]] std::size_t size() const { return sorted_.size(); }

private:
    [[nodiscard]] std::array<std::int32_t, 3> cell(Vec3f p) const;
    [[nodiscard]] std::pair<std::size_t, std::size_t> range(std::uint64_t code) const;

    std::vector<std::pair<std::uint64_t, std::uint32_t>> sorted_;
    float inverse_ = 1.0F;
    bool flat_ = false;
};

[[nodiscard]] Vec3f curl_noise(Vec3f p, float time, std::uint32_t seed, bool flat);

struct SimParticle {
    Vec3f position;
    Vec3f velocity;
    float age = 0.0F;
    float lifetime = 1.0F;
    float random = 0.0F;
    std::uint32_t index = 0;
    bool alive = true;
    bool born = false;
    bool collided = false;
    int neighbors = 0;
    std::array<float, kMaxParticleAttributes> attributes{};
};

struct SimContact {
    bool collided = false;
    Vec3f normal;
    float depth = 0.0F;
};

struct SimInputs {
    float delta = 0.0F;
    double time = 0.0;
    std::uint32_t seed = 0;
    bool flat = false;
    std::function<SimContact(Vec3f position, float radius)> contact;
    std::function<Vec3f(Vec3f position)> force;
    std::function<Vec3f(Vec3f position)> to_world;
};

struct SimEvent {
    std::size_t rule = 0;
    Vec3f position;
    Vec3f velocity;
    std::uint32_t particle = 0;
};

struct ParticleStages {
    ParticleSimulation settings;
    std::vector<Expression> attributes;
    int size_attribute = -1;
    int alpha_attribute = -1;
    int kill_attribute = -1;
};

[[nodiscard]] Result<ParticleStages> compile_stages(const ParticleSimulation& settings);

void run_stages(const ParticleStages& stages, std::span<SimParticle> particles,
                const SimInputs& inputs, std::vector<SimEvent>& events, std::string& failed);

void add_death_events(const ParticleStages& stages, const SimParticle& particle,
                      const SimInputs& inputs, std::vector<SimEvent>& events);

[[nodiscard]] float attribute_or(const ParticleStages& stages, const SimParticle& particle,
                                 int attribute, float fallback);

[[nodiscard]] float sim_random(std::uint32_t seed, std::uint32_t a, std::uint32_t b);

[[nodiscard]] Vec3f sim_direction(float u, float v, bool flat);

}
