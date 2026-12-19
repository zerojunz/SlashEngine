#pragma once


#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/cloth.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct HairRoot {
    std::uint32_t triangle = 0;
    Vec3 bary;
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    std::array<std::pair<std::uint32_t, float>, 4> weights{};
};

struct HairGrowth3D {
    std::shared_ptr<const ClothSection> section;
    std::shared_ptr<const world::Groom> groom;
    std::string key;
    int points = 0;
    std::vector<HairRoot> guides;
    std::vector<Vec3> rest;
    struct Strand {
        std::uint32_t guide = 0;
        Vec3 offset;
        float length = 1.0F;
        float phase = 0.0F;
        float clump = 0.0F;
        Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    };
    std::vector<Strand> strands;
    std::vector<std::uint32_t> vertex_guides;
    std::vector<float> vertex_lengths;
    real_t area = 0.0F;
};

[[nodiscard]] std::string hair_key(const world::World& world, entt::entity entity);

[[nodiscard]] Result<std::shared_ptr<const HairGrowth3D>> hair_growth(const world::World& world,
                                                                      entt::entity entity);

[[nodiscard]] std::vector<world::Affine3D> hair_frames(const world::World& world,
                                                       const world::Tree3D& tree,
                                                       entt::entity entity,
                                                       const HairGrowth3D& growth);
[[nodiscard]] std::vector<Vec3> hair_targets(const HairGrowth3D& growth,
                                             std::span<const world::Affine3D> frames);

void hair_ribbons(const HairGrowth3D& growth, std::span<const Vec3> guides,
                  std::span<const world::Affine3D> frames, Vec3 eye,
                  std::vector<render::Vertex3D>& vertices, std::vector<std::uint32_t>& indices);

void hair_skin(const world::World& world, const world::Tree3D& tree, entt::entity entity,
               const HairGrowth3D& growth, std::vector<Vec3>& positions,
               std::vector<Vec3>& normals);

void hair_shell(const HairGrowth3D& growth, std::span<const Vec3> positions,
                std::span<const Vec3> normals, std::span<const Vec3> guides,
                std::span<const Vec3> targets, int layer, std::vector<render::Vertex3D>& out);

[[nodiscard]] render::Image hair_shell_image();

[[nodiscard]] std::vector<Problem> check_hair(const world::World& world);

}
