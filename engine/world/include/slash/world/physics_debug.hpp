#pragma once


#include "slash/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace slash::world {

class World;

struct DebugContact {
    std::string a;
    std::string b;
    Vec3 point;
    Vec3 normal;
    float depth = 0.0F;
    float speed = 0.0F;
    float impulse = 0.0F;
};

struct DebugJoint {
    std::string id;
    std::string kind;
    std::string a;
    std::string b;
    float force = 0.0F;
    float stretch = 0.0F;
};

struct DebugField {
    std::string body;
    Vec3 force;
    std::optional<Vec3> velocity;
    float strain = 0.0F;
    bool anchored = false;
    bool killed = false;
};

struct PhysicsDebugStep {
    std::uint64_t tick = 0;
    int dimensions = 3;
    std::vector<DebugContact> contacts;
    std::vector<DebugJoint> joints;
    std::vector<DebugField> fields;
    int awake = 0;
    int sleeping = 0;
};

class PhysicsDebug {
public:
    explicit PhysicsDebug(std::size_t keep) : keep_(keep) {}

    [[nodiscard]] std::size_t keep() const noexcept { return keep_; }
    [[nodiscard]] const std::deque<PhysicsDebugStep>& steps() const noexcept { return steps_; }
    PhysicsDebugStep& add(std::uint64_t tick, int dimensions);

private:
    std::size_t keep_;
    std::deque<PhysicsDebugStep> steps_;
};

void record_physics(World& world, std::size_t keep);
[[nodiscard]] const PhysicsDebug* physics_debug(const World& world);
[[nodiscard]] PhysicsDebug* physics_debug(World& world);

}
