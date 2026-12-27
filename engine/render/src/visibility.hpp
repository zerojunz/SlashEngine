#pragma once

#include "mesh_shading.hpp"

#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>

namespace slash::render::detail {

static_assert(sizeof(Vertex3D) == 60);

struct VisWriteUniforms {
    std::array<std::uint32_t, 4> params{};
};
static_assert(sizeof(VisWriteUniforms) == 16);

struct VisPassUniforms {
    MeshCameraUniforms camera{};
    MeshInstanceUniforms instance{};
    std::array<std::uint32_t, 4> params{};
    std::array<float, 4> viewport{};
    std::array<std::uint32_t, 4> extra{};
};
static_assert(sizeof(VisPassUniforms) == 416);

struct VisBarycentrics {
    std::array<float, 3> b{1.0F, 0.0F, 0.0F};
    std::array<float, 3> db_dx{};
    std::array<float, 3> db_dy{};
    bool front = true;
    bool valid = false;
};

[[nodiscard]] bool is_visibility_eligible(const Scene3D& scene, const MeshDraw& draw,
                                          bool has_cluster_job) noexcept;

[[nodiscard]] VisWriteUniforms make_vis_write_uniforms(std::uint32_t job_id_plus_1,
                                                       std::uint32_t vis_index_base,
                                                       std::uint32_t first_vertex_offset) noexcept;

[[nodiscard]] VisPassUniforms make_vis_pass_uniforms(const MeshCameraUniforms& camera,
                                                     const MeshInstanceUniforms& instance,
                                                     std::uint32_t job_id_plus_1,
                                                     std::uint32_t vis_index_base,
                                                     std::uint32_t width, std::uint32_t height,
                                                     std::uint32_t blend_slot = 0U) noexcept;

[[nodiscard]] VisBarycentrics eval_vis_barycentrics(const Float4& c0, const Float4& c1,
                                                    const Float4& c2, float pixel_center_x,
                                                    float pixel_center_y, float inv_width,
                                                    float inv_height) noexcept;

}
