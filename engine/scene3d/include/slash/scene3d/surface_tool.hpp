// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

class SurfaceTool {
public:
    void set_color(Vec4 color) { color_ = color; }
    void set_normal(Vec3 normal) { normal_ = normal; }
    void set_tangent(Vec4 tangent) { tangent_ = tangent; }
    void set_uv(Vec2 uv) { uv_ = uv; }
    void set_uv2(Vec2 uv) { uv2_ = uv; }
    static constexpr std::uint32_t kFlat = std::numeric_limits<std::uint32_t>::max();
    void set_smooth_group(std::uint32_t group) { smooth_group_ = group; }
    void set_material(const world::Surface3D& material) { material_ = material; }

    void add_vertex(Vec3 position);
    void add_index(std::uint32_t index) { indices_.push_back(index); }

    void index();
    void deindex();
    void generate_normals(bool flip = false);
    void generate_tangents();

    [[nodiscard]] std::size_t vertex_count() const { return vertices_.size(); }
    [[nodiscard]] const std::vector<std::uint32_t>& indices() const { return indices_; }

    Result<void> commit(Model& model);
    void clear() { *this = SurfaceTool(); }

private:
    struct Vertex {
        render::Vertex3D vertex;
        std::uint32_t smooth_group = 0;
    };

    Vec4 color_{1.0F, 1.0F, 1.0F, 1.0F};
    Vec3 normal_{0.0F, 1.0F, 0.0F};
    Vec4 tangent_{1.0F, 0.0F, 0.0F, 1.0F};
    Vec2 uv_;
    Vec2 uv2_;
    std::uint32_t smooth_group_ = 0;
    std::optional<world::Surface3D> material_;
    std::vector<Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
};

Result<std::string> make_mesh(world::World& world, std::string_view name, Model model);

}
