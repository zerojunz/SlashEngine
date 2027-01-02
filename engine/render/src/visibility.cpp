#include "visibility.hpp"

#include <algorithm>
#include <cmath>

namespace slash::render::detail {

bool is_visibility_eligible(const Scene3D& scene, const MeshDraw& draw,
                            bool has_cluster_job) noexcept {
    if (!has_cluster_job) {
        return false;
    }
    if (scene.method != RenderMethod::ForwardPlus) {
        return false;
    }
    if (scene.capture.has_value() || scene.path_trace.has_value()) {
        return false;
    }
    if (scene.sdfgi.enabled || scene.ray_tracing.shadows || scene.ray_tracing.ambient_occlusion ||
        scene.ray_tracing.reflections || scene.ray_tracing.global_illumination ||
        scene.ray_tracing.many_lights) {
        return false;
    }
    if ((draw.layers & scene.camera_layer_mask) == 0U) {
        return false;
    }
    if (draw.material.transparency != Transparency::Disabled) {
        return false;
    }
    if (draw.material.shader != ShaderId::None) {
        return false;
    }
    if (draw.material.terrain.enabled) {
        return false;
    }
    if (draw.material.look == SurfaceLook::Eye || draw.material.look == SurfaceLook::Enamel) {
        return false;
    }
    if (draw.material.look != SurfaceLook::Standard &&
        draw.material.skin.scatter_texture.texture != TextureId::None) {
        return false;
    }
    if (draw.shadows == ShadowCasting::ShadowsOnly) {
        return false;
    }
    return true;
}

VisWriteUniforms make_vis_write_uniforms(std::uint32_t job_id_plus_1, std::uint32_t vis_index_base,
                                         std::uint32_t first_vertex_offset) noexcept {
    return VisWriteUniforms{.params = {job_id_plus_1, vis_index_base, first_vertex_offset, 0U}};
}

VisPassUniforms make_vis_pass_uniforms(const MeshCameraUniforms& camera,
                                       const MeshInstanceUniforms& instance,
                                       std::uint32_t job_id_plus_1, std::uint32_t vis_index_base,
                                       std::uint32_t width, std::uint32_t height,
                                       std::uint32_t blend_slot) noexcept {
    const float inv_w = width > 0U ? 1.0F / static_cast<float>(width) : 0.0F;
    const float inv_h = height > 0U ? 1.0F / static_cast<float>(height) : 0.0F;
    return VisPassUniforms{.camera = camera,
                           .instance = instance,
                           .params = {job_id_plus_1, vis_index_base, width, height},
                           .viewport = {inv_w, inv_h, 0.0F, 0.0F},
                           .extra = {blend_slot, 0U, 0U, 0U}};
}

VisBarycentrics eval_vis_barycentrics(const Float4& c0, const Float4& c1, const Float4& c2,
                                      float pixel_center_x, float pixel_center_y, float inv_width,
                                      float inv_height) noexcept {
    VisBarycentrics out;
    if (!(inv_width > 0.0F) || !(inv_height > 0.0F) || !std::isfinite(inv_width) ||
        !std::isfinite(inv_height) || !std::isfinite(pixel_center_x) ||
        !std::isfinite(pixel_center_y)) {
        return out;
    }
    const float max_w = std::max({std::fabs(c0[3]), std::fabs(c1[3]), std::fabs(c2[3])});
    if (!(max_w > 0.0F) || !std::isfinite(max_w)) {
        return out;
    }
    const float scale = 1.0F / max_w;
    const float ndc_x = (pixel_center_x * inv_width) * 2.0F - 1.0F;
    const float ndc_y = 1.0F - (pixel_center_y * inv_height) * 2.0F;

    const auto shift = [&](const Float4& c) -> std::array<float, 3> {
        const float w = c[3] * scale;
        return {(c[0] * scale) - (ndc_x * w), (c[1] * scale) - (ndc_y * w), w};
    };
    const std::array<float, 3> r0 = shift(c0);
    const std::array<float, 3> r1 = shift(c1);
    const std::array<float, 3> r2 = shift(c2);

    const float q0 = (r1[0] * r2[1]) - (r1[1] * r2[0]);
    const float q1 = (r2[0] * r0[1]) - (r2[1] * r0[0]);
    const float q2 = (r0[0] * r1[1]) - (r0[1] * r1[0]);
    const float sum = (q0 + q1) + q2;
    if (!(std::fabs(sum) > 1.0e-20F) || !std::isfinite(sum)) {
        return out;
    }

    const float inv_sum = 1.0F / sum;
    const float b0 = q0 * inv_sum;
    const float b1 = q1 * inv_sum;
    const float b2 = q2 * inv_sum;
    if (!std::isfinite(b0) || !std::isfinite(b1) || !std::isfinite(b2)) {
        return out;
    }

    const float e0x = (r1[1] * r2[2]) - (r1[2] * r2[1]);
    const float e1x = (r2[1] * r0[2]) - (r2[2] * r0[1]);
    const float e2x = (r0[1] * r1[2]) - (r0[2] * r1[1]);

    const float e0y = (r1[2] * r2[0]) - (r1[0] * r2[2]);
    const float e1y = (r2[2] * r0[0]) - (r2[0] * r0[2]);
    const float e2y = (r0[2] * r1[0]) - (r0[0] * r1[2]);

    const float kx = 2.0F * inv_width;
    const float ky = -2.0F * inv_height;

    const float dq0_dx = e0x * kx;
    const float dq1_dx = e1x * kx;
    const float dq2_dx = e2x * kx;
    const float ds_dx = (dq0_dx + dq1_dx) + dq2_dx;

    const float dq0_dy = e0y * ky;
    const float dq1_dy = e1y * ky;
    const float dq2_dy = e2y * ky;
    const float ds_dy = (dq0_dy + dq1_dy) + dq2_dy;

    const float db0_dx = (dq0_dx - (b0 * ds_dx)) * inv_sum;
    const float db1_dx = (dq1_dx - (b1 * ds_dx)) * inv_sum;
    const float db2_dx = (dq2_dx - (b2 * ds_dx)) * inv_sum;

    const float db0_dy = (dq0_dy - (b0 * ds_dy)) * inv_sum;
    const float db1_dy = (dq1_dy - (b1 * ds_dy)) * inv_sum;
    const float db2_dy = (dq2_dy - (b2 * ds_dy)) * inv_sum;

    if (!std::isfinite(db0_dx) || !std::isfinite(db1_dx) || !std::isfinite(db2_dx) ||
        !std::isfinite(db0_dy) || !std::isfinite(db1_dy) || !std::isfinite(db2_dy)) {
        return out;
    }

    const float det_j = (db1_dx * db2_dy) - (db1_dy * db2_dx);
    if (!std::isfinite(det_j) || det_j == 0.0F) {
        return out;
    }

    out.b = {b0, b1, b2};
    out.db_dx = {db0_dx, db1_dx, db2_dx};
    out.db_dy = {db0_dy, db1_dy, db2_dy};
    out.front = det_j > 0.0F;
    out.valid = true;
    return out;
}

}
