#pragma once


#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace slash::world {

class World;
class Tree2D;
class Tree3D;

enum class FieldType : std::uint8_t {
    RadialForce,
    DirectionalForce,
    RadialVelocity,
    DirectionalVelocity,
    NoiseForce,
    Strain,
    Anchor,
    Kill,
    Sleep,
};

[[nodiscard]] std::optional<FieldType> field_type(std::string_view name);

struct FieldEffect {
    Vec3 force;
    std::optional<Vec3> velocity;
    float strain = 0.0F;
    bool anchored = false;
    bool killed = false;
    std::optional<float> sleep_below;

    [[nodiscard]] bool empty() const {
        return force == Vec3{} && !velocity && strain == 0.0F && !anchored && !killed &&
               !sleep_below;
    }
};

class PhysicsFields3D {
public:
    PhysicsFields3D() = default;
    PhysicsFields3D(const World& world, const Tree3D& tree);

    [[nodiscard]] FieldEffect at(Vec3 position, std::uint32_t layers, std::uint32_t seed,
                                 double time) const;
    [[nodiscard]] Vec3 particle_force(Vec3 position, std::uint32_t seed, double time) const;
    [[nodiscard]] FieldEffect particle_effect(Vec3 position, std::uint32_t seed, double time) const;
    [[nodiscard]] bool empty() const noexcept { return fields_.empty(); }

    struct Field {
        FieldType type = FieldType::RadialForce;
        float magnitude = 0.0F;
        int shape = 0;
        int falloff = 0;
        float radius = 0.0F;
        Vec3 half;
        std::uint32_t mask = 0;
        float noise_frequency = 0.0F;
        bool particles = true;
        std::uint32_t seed = 0;
        Affine3D place;
        Affine3D to_local;
        Vec3 origin;
        Vec3 direction;
        Vec3 plane_normal;
    };

private:
    friend class PhysicsFields2D;
    void add(const Field& field) { fields_.push_back(field); }
    std::vector<Field> fields_;
};

class PhysicsFields2D {
public:
    PhysicsFields2D() = default;
    PhysicsFields2D(const World& world, const Tree2D& tree);

    [[nodiscard]] FieldEffect at(Vec2 position, std::uint32_t layers, std::uint32_t seed,
                                 double time) const;
    [[nodiscard]] Vec2 particle_force(Vec2 position, std::uint32_t seed, double time) const;
    [[nodiscard]] FieldEffect particle_effect(Vec2 position, std::uint32_t seed, double time) const;
    [[nodiscard]] bool empty() const noexcept { return fields_.empty(); }

private:
    PhysicsFields3D fields_;
};

}
