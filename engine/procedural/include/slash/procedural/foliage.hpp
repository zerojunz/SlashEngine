#pragma once


#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/procedural/scatter.hpp"
#include "slash/world/components.hpp"
#include "slash/world/foliage.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::procedural {

inline constexpr std::size_t kFoliageFloats3D = 7;
inline constexpr std::size_t kFoliageFloats2D = 4;

struct FoliagePlace3D {
    Vec3 position;
    Vec3 rotation;
    float scale = 1.0F;
};
struct FoliagePlace2D {
    Vec2 position;
    float rotation = 0.0F;
    float scale = 1.0F;
};

[[nodiscard]] std::size_t foliage_count(const world::FoliageGroup3D& group);
[[nodiscard]] std::size_t foliage_count(const world::FoliageGroup2D& group);
[[nodiscard]] FoliagePlace3D foliage_place(const world::FoliageGroup3D& group, std::size_t index);
[[nodiscard]] FoliagePlace2D foliage_place(const world::FoliageGroup2D& group, std::size_t index);
void add_foliage(world::FoliageGroup3D& group, const FoliagePlace3D& place);
void add_foliage(world::FoliageGroup2D& group, const FoliagePlace2D& place);
void remove_foliage(world::FoliageGroup3D& group, std::size_t index);
void remove_foliage(world::FoliageGroup2D& group, std::size_t index);

[[nodiscard]] std::shared_ptr<const world::FoliageType>
foliage_type(const world::World& world, const std::string& path, std::string* problem = nullptr);

struct FoliageStroke {
    Vec3 center;
    float radius = 1.0F;
    float strength = 1.0F;
    std::uint32_t seed = 0;
};
struct FoliagePainted {
    std::vector<FoliagePlace3D> places;
    int wanted = 0;
    int slope = 0;
    int height = 0;
    int spacing = 0;
};
[[nodiscard]] FoliagePainted paint_foliage(const world::FoliageType& type,
                                           const FoliageStroke& stroke,
                                           std::span<const ScatterTriangle> ground,
                                           std::span<const Vec3> avoid);

[[nodiscard]] std::uint32_t foliage_hash(entt::entity entity, std::size_t group, std::size_t index);

[[nodiscard]] Vec2 foliage_wind_lean(const world::FoliageType& type, Vec2 wind, std::uint32_t hash,
                                     float downwind_distance, double time);

[[nodiscard]] Vec2 foliage_lean_3d(const world::World& world, entt::entity entity,
                                   std::size_t group, std::size_t index,
                                   const world::FoliageType& type, Vec3 base, Vec3 wind);
[[nodiscard]] float foliage_lean_2d(const world::World& world, entt::entity entity,
                                    std::size_t group, std::size_t index,
                                    const world::FoliageType& type, Vec2 base, Vec2 wind);

struct FoliagePush {
    entt::entity entity = entt::null;
    std::size_t group = 0;
    std::size_t index = 0;
    Vec2 lean;
};
[[nodiscard]] std::vector<FoliagePush> foliage_pushes(const world::World& world);

void install_foliage(world::World& world);

}
