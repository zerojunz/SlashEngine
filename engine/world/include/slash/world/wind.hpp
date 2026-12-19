#pragma once


#include "slash/core/math.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <vector>

namespace slash::world {

class World;
class Tree2D;
class Tree3D;

class WindField {
public:
    WindField() = default;
    WindField(const World& world, const Tree3D& tree);

    [[nodiscard]] Vec3 at(Vec3 position, double time) const;
    [[nodiscard]] bool empty() const noexcept { return sources_.empty(); }

private:
    struct Source {
        WindSource3D settings;
        Vec3 origin;
        Vec3 direction;
        std::uint32_t seed = 0;
    };
    std::vector<Source> sources_;
};

class WindField2D {
public:
    WindField2D() = default;
    WindField2D(const World& world, const Tree2D& tree);

    [[nodiscard]] Vec2 at(Vec2 position, double time) const;
    [[nodiscard]] bool empty() const noexcept { return sources_.empty(); }

private:
    struct Source {
        WindSource2D settings;
        Vec2 origin;
        Vec2 direction;
        std::uint32_t seed = 0;
    };
    std::vector<Source> sources_;
};

[[nodiscard]] double wind_time(const World& world);

void add_wind_system(World& world);

}
