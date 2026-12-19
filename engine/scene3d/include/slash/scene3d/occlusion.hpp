// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

struct Problem;

struct OccluderMesh {
    std::vector<Vec3> vertices;
    std::vector<int> indices;
};

[[nodiscard]] Result<OccluderMesh> occluder_mesh(const world::Occluder3D& occluder);

[[nodiscard]] std::vector<Problem> check_occluders(const world::World& world);

[[nodiscard]] std::vector<std::array<Vec3, 3>> occluder_triangles(const world::World& world,
                                                                  const world::Tree3D& tree);

class OccluderScene {
public:
    void build(std::vector<std::array<Vec3, 3>> triangles);
    [[nodiscard]] bool empty() const noexcept { return triangles_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return triangles_.size(); }
    [[nodiscard]] float cast(Vec3 origin, Vec3 dir, float near, float far) const;

private:
    struct Node {
        Bounds box;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };

    std::vector<std::array<Vec3, 3>> triangles_;
    std::vector<std::array<Vec3, 3>> order_;
    std::vector<Node> nodes_;
};

struct OcclusionCamera {
    world::Affine3D transform;
    std::array<float, 16> projection{};
    float near = 0.05F;
    float far = 4000.0F;
    bool orthogonal = false;
};

inline constexpr int kOcclusionThreads = 8;

class OcclusionBuffer {
public:
    [[nodiscard]] static std::array<int, 2> size_for(int width, int height, int rays_per_thread);

    void resize(int width, int height);
    [[nodiscard]] bool empty() const noexcept { return sizes_.empty(); }
    [[nodiscard]] std::size_t levels() const noexcept { return sizes_.size(); }
    [[nodiscard]] std::array<int, 2> size(std::size_t level = 0) const { return sizes_.at(level); }
    [[nodiscard]] float depth(std::size_t level, int x, int y) const;

    void update(const OccluderScene& scene, const OcclusionCamera& camera, std::uint64_t frame,
                bool jitter);

    [[nodiscard]] bool occluded(const Bounds& box, std::uint64_t& timeout) const;

private:
    [[nodiscard]] bool hidden(const Bounds& box) const;

    std::vector<std::array<int, 2>> sizes_;
    std::vector<std::vector<float>> levels_;
    OcclusionCamera camera_;
    world::Affine3D inverse_;
    std::uint64_t frame_ = 0;
    bool jitter_ = false;
};

[[nodiscard]] OccluderMesh bake_occluder(const world::World& world, entt::entity occluder,
                                         const ModelLoader& models, std::vector<Problem>& problems);

}
