#include "../engine/render/src/cluster_shadow.hpp"
#include "../engine/render/src/mesh_shading.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/cluster_cull.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = slash::render::detail;

namespace {

render::Mat4 translation(float x, float y, float z) {
    return {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, z, 1.0F};
}

render::Mat4 scale_mat(float sx, float sy, float sz) {
    return {sx,   0.0F, 0.0F, 0.0F, 0.0F, sy,   0.0F, 0.0F,
            0.0F, 0.0F, sz,   0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
}

render::Mat4 shear_xy(float s) {
    return {1.0F, 0.0F, 0.0F, 0.0F, s,    1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
}

render::Mat4 rotate_y(float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    return {c, 0.0F, -s, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, s, 0.0F, c, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
}

render::Light3D make_light(render::LightType type) {
    render::Light3D light{.type = type, .shadow = true};
    if (type == render::LightType::Directional) {
        light.direction = {0.70710677F, -0.70710677F, 0.0F};
        light.up = {0.70710677F, 0.70710677F, 0.0F};
        light.shadow_normal_bias = 3.0F;
        light.shadow_max_distance = 40.0F;
    } else {
        light.position = {-1.5F, 3.0F, 0.5F};
        light.range = 12.0F;
        light.direction = {0.6401844F, -0.7682213F, 0.0F};
        light.up = {0.7682213F, 0.6401844F, 0.0F};
        light.spot_angle = 45.0F;
    }
    return light;
}

render::Scene3D make_scene(const std::vector<render::Light3D>& lights,
                           const std::array<float, 3>& eye = {0.0F, 4.0F, 10.0F},
                           const std::array<float, 3>& target = {0.0F, 0.0F, 0.0F}) {
    render::Scene3D scene;
    scene.camera = render::look_at(eye, target, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 50.0F);
    scene.lights = lights;
    scene.shadows = {.directional_size = 1024, .positional_size = 1024};
    return scene;
}

struct ThreeLevelHierarchy {
    std::vector<render::ClusterGroupDesc> groups;
    std::vector<render::ClusterDesc> clusters;
    std::vector<std::uint32_t> packed_groups;
    std::vector<std::uint32_t> packed_clusters;
};

ThreeLevelHierarchy make_three_level_hierarchy(float mid_error = 0.5F, float leaf_error = 0.05F,
                                               bool mid_resident = true,
                                               bool leaf_resident = true) {
    ThreeLevelHierarchy h;
    h.groups = {
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .error = std::numeric_limits<float>::max(),
         .resident = true},
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .error = mid_error,
         .resident = mid_resident},
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .error = leaf_error,
         .resident = leaf_resident},
    };
    h.clusters = {
        {.first_index = 0U,
         .index_count = 3U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 3U,
         .index_count = mid_resident ? 6U : 0U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = 2,
         .group = 1},
        {.first_index = 9U,
         .index_count = leaf_resident ? 12U : 0U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 1.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 2},
    };
    h.packed_groups = detail::pack_cluster_groups(h.groups);
    h.packed_clusters = detail::pack_cluster_descs(h.clusters);
    return h;
}

bool planes_equal(const detail::ClusterShadowClip& a, const detail::ClusterShadowClip& b) {
    if (a.plane_count != b.plane_count) {
        return false;
    }
    for (std::uint32_t i = 0U; i < a.plane_count; ++i) {
        for (std::size_t c = 0; c < 4; ++c) {
            if (std::abs(a.planes.at(i).at(c) - b.planes.at(i).at(c)) > 1e-4F) {
                return false;
            }
        }
    }
    return true;
}

void check_clip_matches_shadow_pass_draws(const detail::ShadowPass& pass,
                                          const detail::MeshDraw& base_draw,
                                          const detail::Bounds& unit,
                                          const std::vector<std::array<float, 3>>& offsets) {
    for (const std::array<float, 3>& off : offsets) {
        detail::MeshDraw d = base_draw;
        d.transform[12] = off[0];
        d.transform[13] = off[1];
        d.transform[14] = off[2];
        const detail::ClusterShadowView view =
            detail::derive_cluster_shadow_view(pass, d, 1.0F, nullptr, 0, 0.87);
        REQUIRE_FALSE(view.uses_fallback());
        REQUIRE(view.clip.plane_count == 5U);
        const render::ClusterFixedParams fp = render::make_cluster_fixed_params(
            view.draw_view.camera, view.draw_view.projection, view.draw_view.height,
            view.draw_view.near, view.draw_view.threshold, view.draw_view.scale, 10.0,
            std::span(view.clip.planes).first(view.clip.plane_count));
        const bool culled = render::cluster_sphere_cone_culled(
            {0.0F, 0.0F, 0.0F}, 0.87F, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 1.0F,
            view.draw_view.camera, fp, false);
        const bool drawn = detail::shadow_pass_draws(pass, d, unit);
        if (drawn) {
            CHECK_FALSE(culled);
        }
    }
}

void check_fifth_plane_far_convention(const detail::ShadowPass& pass, float far_dist,
                                      float bypass_view_z, float bypass_half,
                                      const std::array<float, 3>* light_origin = nullptr) {
    const render::Mat4& v = pass.uniforms.view;
    const render::Mat4& p = pass.uniforms.projection;
    const std::array<float, 3> rx{v[0], v[4], v[8]};
    const std::array<float, 3> ry{v[1], v[5], v[9]};
    const std::array<float, 3> rz{v[2], v[6], v[10]};
    const std::array<float, 3> origin{
        -((v[12] * rx[0]) + (v[13] * ry[0]) + (v[14] * rz[0])),
        -((v[12] * rx[1]) + (v[13] * ry[1]) + (v[14] * rz[1])),
        -((v[12] * rx[2]) + (v[13] * ry[2]) + (v[14] * rz[2])),
    };
    const auto at_view_z = [&](float z_v) {
        return std::array<float, 3>{origin[0] + (z_v * rz[0]), origin[1] + (z_v * rz[1]),
                                    origin[2] + (z_v * rz[2])};
    };
    const auto check_point = [&](float z_v, float half, bool expect_drawn, bool expect_bypass) {
        const std::array<float, 3> pos = at_view_z(z_v);
        detail::MeshDraw d;
        d.transform = translation(pos[0], pos[1], pos[2]);
        const detail::ClusterShadowView view = detail::derive_cluster_shadow_view(
            pass, d, 1.0F, light_origin, 0, static_cast<double>(half));
        REQUIRE_FALSE(view.uses_fallback());
        REQUIRE(view.clip.plane_count == 5U);

        std::array<double, 4> z_world{};
        for (std::size_t col = 0; col < 4; ++col) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += static_cast<double>(p.at((k * 4) + 2)) *
                       static_cast<double>(v.at((col * 4) + k));
            }
            z_world.at(col) = sum;
        }
        const double len_z = std::sqrt((z_world[0] * z_world[0]) + (z_world[1] * z_world[1]) +
                                       (z_world[2] * z_world[2]));
        REQUIRE(len_z > 0.0);
        const render::Mat4 to_clip = render::multiply(p, v);
        const detail::Float4 clip = {
            (to_clip[0] * pos[0]) + (to_clip[4] * pos[1]) + (to_clip[8] * pos[2]) + to_clip[12],
            (to_clip[1] * pos[0]) + (to_clip[5] * pos[1]) + (to_clip[9] * pos[2]) + to_clip[13],
            (to_clip[2] * pos[0]) + (to_clip[6] * pos[1]) + (to_clip[10] * pos[2]) + to_clip[14],
            (to_clip[3] * pos[0]) + (to_clip[7] * pos[1]) + (to_clip[11] * pos[2]) + to_clip[15],
        };
        CHECK(view.clip.planes[4][0] ==
              doctest::Approx(static_cast<float>(z_world[0] / len_z)).epsilon(1e-4F));
        CHECK(view.clip.planes[4][1] ==
              doctest::Approx(static_cast<float>(z_world[1] / len_z)).epsilon(1e-4F));
        CHECK(view.clip.planes[4][2] ==
              doctest::Approx(static_cast<float>(z_world[2] / len_z)).epsilon(1e-4F));
        CHECK(view.clip.planes[4][3] ==
              doctest::Approx(static_cast<float>(static_cast<double>(clip[2]) / len_z))
                  .epsilon(1e-4F));
        const float normal_dot_rz = (view.clip.planes[4][0] * rz[0]) +
                                    (view.clip.planes[4][1] * rz[1]) +
                                    (view.clip.planes[4][2] * rz[2]);
        CHECK(normal_dot_rz == doctest::Approx(1.0F).epsilon(1e-4F));

        REQUIRE(clip[3] > std::abs(clip[0]));
        REQUIRE(clip[3] > std::abs(clip[1]));
        if (expect_drawn) {
            CHECK(clip[2] > 0.0F);
        } else {
            CHECK(clip[2] < 0.0F);
        }
        if (expect_bypass) {
            CHECK(clip[2] > clip[3]);
        }

        const detail::Bounds box{.low = {-half, -half, -half}, .high = {half, half, half}};
        const float radius = half * std::sqrt(3.0F) * 1.01F;
        const double max_extent =
            render::cluster_draw_max_extent(static_cast<double>(radius), view.draw_view.camera);
        const render::ClusterFixedParams fp = render::make_cluster_fixed_params(
            view.draw_view.camera, view.draw_view.projection, view.draw_view.height,
            view.draw_view.near, view.draw_view.threshold, view.draw_view.scale, max_extent,
            std::span(view.clip.planes).first(view.clip.plane_count));
        const bool culled = render::cluster_sphere_cone_culled(
            {0.0F, 0.0F, 0.0F}, radius, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 1.0F,
            view.draw_view.camera, fp, false);
        const bool drawn = detail::shadow_pass_draws(pass, d, box);
        CHECK(drawn == expect_drawn);
        CHECK(culled == !expect_drawn);
    };
    check_point(-0.5F * far_dist, 0.5F, true, false);
    check_point(-far_dist - 5.0F, 0.5F, false, false);
    check_point(bypass_view_z, bypass_half, true, true);
}

void check_lateral_sides_inside_and_outside(const detail::ShadowPass& pass, float probe_view_z,
                                            const std::array<float, 3>* light_origin = nullptr) {
    const render::Mat4& v = pass.uniforms.view;
    const render::Mat4& p = pass.uniforms.projection;
    const std::array<float, 3> rx{v[0], v[4], v[8]};
    const std::array<float, 3> ry{v[1], v[5], v[9]};
    const std::array<float, 3> rz{v[2], v[6], v[10]};
    const std::array<float, 3> origin{
        -((v[12] * rx[0]) + (v[13] * ry[0]) + (v[14] * rz[0])),
        -((v[12] * rx[1]) + (v[13] * ry[1]) + (v[14] * rz[1])),
        -((v[12] * rx[2]) + (v[13] * ry[2]) + (v[14] * rz[2])),
    };
    const bool is_ortho = p[15] != 0.0F;
    const float hx = is_ortho ? std::abs(p[15] / p[0]) : (std::abs(probe_view_z) / std::abs(p[0]));
    const float hy = is_ortho ? std::abs(p[15] / p[5]) : (std::abs(probe_view_z) / std::abs(p[5]));
    REQUIRE(hx > 0.0F);
    REQUIRE(hy > 0.0F);
    const std::array<std::array<float, 3>, 4> dirs{{
        rx,
        {-rx[0], -rx[1], -rx[2]},
        ry,
        {-ry[0], -ry[1], -ry[2]},
    }};
    const std::array<float, 4> halfs{hx, hx, hy, hy};
    for (std::size_t side = 0; side < 4; ++side) {
        const float half = halfs.at(side);
        const float radius = 0.05F * half;
        const float box_half = radius / std::sqrt(3.0F) * 0.99F;
        const detail::Bounds box{.low = {-box_half, -box_half, -box_half},
                                 .high = {box_half, box_half, box_half}};
        for (const bool expect_inside : {true, false}) {
            const float mag = (expect_inside ? 0.5F : 1.5F) * half;
            const std::array<float, 3> pos{
                origin[0] + (probe_view_z * rz[0]) + (mag * dirs.at(side)[0]),
                origin[1] + (probe_view_z * rz[1]) + (mag * dirs.at(side)[1]),
                origin[2] + (probe_view_z * rz[2]) + (mag * dirs.at(side)[2]),
            };
            detail::MeshDraw d;
            d.transform = translation(pos[0], pos[1], pos[2]);
            const detail::ClusterShadowView view = detail::derive_cluster_shadow_view(
                pass, d, 1.0F, light_origin, 0, static_cast<double>(radius));
            REQUIRE_FALSE(view.uses_fallback());
            REQUIRE(view.clip.plane_count == 5U);
            const double max_extent =
                render::cluster_draw_max_extent(static_cast<double>(radius), view.draw_view.camera);
            const render::ClusterFixedParams fp = render::make_cluster_fixed_params(
                view.draw_view.camera, view.draw_view.projection, view.draw_view.height,
                view.draw_view.near, view.draw_view.threshold, view.draw_view.scale, max_extent,
                std::span(view.clip.planes).first(view.clip.plane_count));
            const bool culled = render::cluster_sphere_cone_culled(
                {0.0F, 0.0F, 0.0F}, radius, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 1.0F,
                view.draw_view.camera, fp, false);
            const bool drawn = detail::shadow_pass_draws(pass, d, box);
            CHECK(drawn == expect_inside);
            CHECK(culled == !expect_inside);
        }
    }
}

float expected_ortho_density(const detail::ShadowPass& pass) {
    const render::Mat4& p = pass.uniforms.projection;
    const auto p15 = static_cast<double>(p[15]);
    const double tx =
        std::abs(static_cast<double>(p[0]) / p15) * 0.5 * static_cast<double>(pass.rect.width);
    const double ty =
        std::abs(static_cast<double>(p[5]) / p15) * 0.5 * static_cast<double>(pass.rect.height);
    return static_cast<float>(std::max(tx, ty));
}

void check_plan_assignments_match(const std::vector<detail::ShadowPass>& passes,
                                  const std::vector<detail::ClusterShadowCasterInput>& casters,
                                  const detail::ClusterShadowCutPlan& plan) {
    std::size_t expected_eligible = 0U;
    std::size_t expected_ineligible = 0U;
    for (const detail::ShadowPass& pass : passes) {
        for (const detail::ClusterShadowCasterInput& caster : casters) {
            if (detail::shadow_pass_eligible(pass, caster.draw)) {
                ++expected_eligible;
            } else {
                ++expected_ineligible;
            }
        }
    }
    CHECK(plan.assignments.size() == expected_eligible);
    CHECK(plan.skipped_ineligible == expected_ineligible);
    std::vector<std::uint32_t> cut_refs(plan.cuts.size(), 0U);
    std::set<std::pair<std::size_t, std::size_t>> seen_pairs;
    std::map<std::pair<std::size_t, std::size_t>, std::set<std::uint32_t>> ortho_densities;
    std::map<std::pair<std::size_t, std::size_t>, std::set<std::size_t>> ortho_cuts;
    for (const detail::ClusterShadowAssignment& a : plan.assignments) {
        REQUIRE(a.pass_index < passes.size());
        REQUIRE(a.draw_index < casters.size());
        REQUIRE(a.cut_index < plan.cuts.size());
        CHECK(seen_pairs.emplace(a.pass_index, a.draw_index).second);
        const detail::ShadowPass& pass = passes[a.pass_index];
        const detail::ClusterShadowCasterInput& caster = casters[a.draw_index];
        const detail::ClusterShadowSharedCut& cut = plan.cuts[a.cut_index];
        CHECK(detail::shadow_pass_eligible(pass, caster.draw));
        CHECK(a.draw_key == caster.draw_key);
        CHECK(a.clip.pass_index == a.pass_index);
        CHECK(a.clip.light == pass.light);
        CHECK(a.clip.rect.x == pass.rect.x);
        CHECK(a.clip.rect.y == pass.rect.y);
        CHECK(a.clip.rect.width == pass.rect.width);
        CHECK(cut.key.draw_key == caster.draw_key);
        CHECK(a.clip.rect.height == pass.rect.height);
        CHECK(cut.key.draw_index == a.draw_index);
        CHECK(cut.key.light == pass.light);
        CHECK(cut.key.residency_revision == caster.residency_revision);
        CHECK(cut.view.projection_kind == (pass.positional
                                               ? detail::ClusterShadowProjection::Perspective
                                               : detail::ClusterShadowProjection::Orthographic));
        CHECK(cut.group_count == caster.group_count);
        CHECK(cut.cluster_count == caster.cluster_count);
        CHECK(cut.index_capacity == caster.index_capacity);
        if (!pass.positional && !cut.view.uses_fallback()) {
            const float density = expected_ortho_density(pass);
            const std::uint32_t density_bits =
                density == 0.0F ? 0U : slash::bit_cast<std::uint32_t>(density);
            CHECK(cut.view.texels_per_world == density);
            CHECK(cut.key.density_or_proj_bits == density_bits);
            const std::pair<std::size_t, std::size_t> slot_light{a.draw_index, pass.light};
            ortho_densities[slot_light].insert(density_bits);
            ortho_cuts[slot_light].insert(a.cut_index);
        }
        ++cut_refs[a.cut_index];
    }
    for (const auto& [slot_light, densities] : ortho_densities) {
        CHECK(ortho_cuts[slot_light].size() == densities.size());
    }
    for (std::size_t i = 0; i < plan.cuts.size(); ++i) {
        CHECK(plan.cuts[i].pass_ref_count == cut_refs[i]);
    }
}

std::uint64_t expected_scratch_bytes_for(std::uint32_t group_count, std::uint32_t cluster_count) {
    return ((3ULL * detail::kClusterArgsWords) + (2ULL * group_count) + (5ULL * cluster_count)) *
           sizeof(std::uint32_t);
}

}

TEST_CASE("cluster shadow scale handles uniform, nonuniform, reflected, shear, and singular") {
    const detail::ClusterShadowScale id = detail::analyze_cluster_shadow_scale(scale_mat(1, 1, 1));
    CHECK_FALSE(id.singular);
    CHECK_FALSE(id.reflected);
    CHECK(id.max_scale == 1.0F);
    CHECK(id.min_scale == 1.0F);

    const detail::ClusterShadowScale nonuni =
        detail::analyze_cluster_shadow_scale(scale_mat(2.0F, 0.5F, 4.0F));
    CHECK_FALSE(nonuni.singular);
    CHECK_FALSE(nonuni.reflected);
    CHECK(nonuni.max_scale == 4.0F);
    CHECK(nonuni.min_scale == 0.5F);

    const detail::ClusterShadowScale refl =
        detail::analyze_cluster_shadow_scale(scale_mat(-2.0F, 3.0F, 1.0F));
    CHECK_FALSE(refl.singular);
    CHECK(refl.reflected);
    CHECK(refl.max_scale == 3.0F);
    CHECK(refl.min_scale == 1.0F);

    const detail::ClusterShadowScale rot =
        detail::analyze_cluster_shadow_scale(render::multiply(rotate_y(0.7F), scale_mat(2, 2, 2)));
    CHECK_FALSE(rot.singular);
    CHECK_FALSE(rot.reflected);
    CHECK(rot.max_scale >= 2.0F);
    CHECK(rot.max_scale == doctest::Approx(2.0F).epsilon(1e-4F));
    CHECK(rot.min_scale == doctest::Approx(2.0F).epsilon(1e-4F));

    const detail::ClusterShadowScale shear = detail::analyze_cluster_shadow_scale(shear_xy(1.0F));
    CHECK_FALSE(shear.singular);
    CHECK_FALSE(shear.reflected);
    const float max_col = std::sqrt(2.0F);
    const float golden = (1.0F + std::sqrt(5.0F)) * 0.5F;
    const float inv_golden = (std::sqrt(5.0F) - 1.0F) * 0.5F;
    CHECK(shear.max_scale > max_col);
    CHECK(shear.max_scale >= golden);
    CHECK(shear.max_scale == doctest::Approx(golden).epsilon(1e-4F));
    CHECK(shear.min_scale <= inv_golden);
    CHECK(shear.min_scale == doctest::Approx(inv_golden).epsilon(1e-4F));

    const render::Mat4 refl_shear = render::multiply(scale_mat(-2.0F, 1.0F, 1.0F), shear_xy(1.0F));
    const detail::ClusterShadowScale rs = detail::analyze_cluster_shadow_scale(refl_shear);
    CHECK_FALSE(rs.singular);
    CHECK(rs.reflected);
    CHECK(rs.max_scale > 2.0F);

    const detail::ClusterShadowScale far_t =
        detail::analyze_cluster_shadow_scale(translation(1e7F, -2e7F, 5e6F));
    CHECK_FALSE(far_t.singular);
    CHECK(far_t.max_scale == 1.0F);

    const detail::ClusterShadowScale huge_ctrl_pos =
        detail::analyze_cluster_shadow_scale(scale_mat(1e12F, 1e12F, 1e12F));
    CHECK_FALSE(huge_ctrl_pos.singular);
    CHECK_FALSE(huge_ctrl_pos.reflected);
    CHECK(std::isfinite(huge_ctrl_pos.determinant));
    CHECK(huge_ctrl_pos.determinant == doctest::Approx(1e36F).epsilon(1e-4F));
    const detail::ClusterShadowScale huge_ctrl_neg =
        detail::analyze_cluster_shadow_scale(scale_mat(-1e12F, 1e12F, 1e12F));
    CHECK_FALSE(huge_ctrl_neg.singular);
    CHECK(huge_ctrl_neg.reflected);
    CHECK(std::isfinite(huge_ctrl_neg.determinant));
    CHECK(huge_ctrl_neg.determinant == doctest::Approx(-1e36F).epsilon(1e-4F));
    for (const float s : {1e13F, 1e20F, 1e38F}) {
        const detail::ClusterShadowScale pos =
            detail::analyze_cluster_shadow_scale(scale_mat(s, s, s));
        CHECK_FALSE(pos.singular);
        CHECK_FALSE(pos.reflected);
        CHECK(std::isfinite(pos.determinant));
        CHECK(pos.determinant == std::numeric_limits<float>::max());
        const detail::ClusterShadowScale neg =
            detail::analyze_cluster_shadow_scale(scale_mat(-s, s, s));
        CHECK_FALSE(neg.singular);
        CHECK(neg.reflected);
        CHECK(std::isfinite(neg.determinant));
        CHECK(neg.determinant == -std::numeric_limits<float>::max());
    }

    CHECK(detail::analyze_cluster_shadow_scale(scale_mat(0.0F, 0.0F, 0.0F)).singular);
    CHECK(detail::analyze_cluster_shadow_scale(scale_mat(1.0F, 0.0F, 1.0F)).singular);
    CHECK(detail::analyze_cluster_shadow_scale(scale_mat(1.0F, 1e-8F, 1.0F)).singular);
    render::Mat4 nan_m = scale_mat(1.0F, 1.0F, 1.0F);
    nan_m[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(detail::analyze_cluster_shadow_scale(nan_m).singular);
    render::Mat4 inf_m = scale_mat(1.0F, 1.0F, 1.0F);
    inf_m[12] = std::numeric_limits<float>::infinity();
    CHECK(detail::analyze_cluster_shadow_scale(inf_m).singular);
    render::Mat4 proj_m = scale_mat(1.0F, 1.0F, 1.0F);
    proj_m[3] = 1.0F;
    CHECK(detail::analyze_cluster_shadow_scale(proj_m).singular);

    render::Light3D dir = make_light(render::LightType::Directional);
    dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const render::Scene3D scene = make_scene({dir});
    const detail::ShadowPlan plan = detail::plan_shadows(scene, 512, false);
    REQUIRE(plan.passes.size() == 1U);
    detail::MeshDraw singular_draw;
    singular_draw.transform = scale_mat(1.0F, 0.0F, 1.0F);
    const detail::ClusterShadowView fb_view =
        detail::derive_cluster_shadow_view(plan.passes[0], singular_draw, 1.0F);
    CHECK(fb_view.uses_fallback());
    CHECK(fb_view.fallback == detail::ClusterShadowFallback::SingularTransform);
    CHECK_FALSE(fb_view.clip.enabled);
    CHECK_FALSE(fb_view.clip.use_camera_cone);
    CHECK_FALSE(fb_view.clip.use_hzb);
    CHECK_FALSE(fb_view.draw_view.enable_culling);
    CHECK(fb_view.draw_view.threshold == 0.0F);

    const ThreeLevelHierarchy h = make_three_level_hierarchy(0.5F, 0.05F, true, true);
    const detail::ClusterShadowCutSelection sel =
        detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, fb_view, 2.0);
    CHECK(sel.cut_clusters == std::vector<std::uint32_t>{2U});
    CHECK(sel.cut_index_count == 12U);
}

TEST_CASE("cluster shadow density matches directional cascades and virtual pages once") {
    render::Light3D dir = make_light(render::LightType::Directional);
    dir.shadow_mode = render::DirectionalShadowMode::Parallel4Splits;
    const render::Scene3D cascade_scene = make_scene({dir});
    const detail::ShadowPlan cascades = detail::plan_shadows(cascade_scene, 1024, false);
    REQUIRE(cascades.passes.size() == 4U);
    detail::MeshDraw draw;
    draw.transform = translation(0.0F, 0.0F, 0.0F);
    for (double unknown : {-1.0, std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()}) {
        const auto unbounded =
            detail::derive_cluster_shadow_view(cascades.passes[0], draw, 1.0F, nullptr, 0, unknown);
        CHECK_FALSE(unbounded.uses_fallback());
        CHECK_FALSE(unbounded.clip.enabled);
        CHECK(unbounded.clip.plane_count == 0U);
        CHECK_FALSE(unbounded.draw_view.enable_culling);
        CHECK(unbounded.texels_per_world > 0.0F);
    }
    float prev_density = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < cascades.passes.size(); ++i) {
        const detail::ShadowPass& pass = cascades.passes[i];
        const detail::ClusterShadowView view =
            detail::derive_cluster_shadow_view(pass, draw, 1.0F, nullptr, i, 1.0);
        REQUIRE_FALSE(view.uses_fallback());
        CHECK(view.projection_kind == detail::ClusterShadowProjection::Orthographic);
        CHECK_FALSE(view.clip.use_camera_cone);
        CHECK_FALSE(view.clip.use_hzb);
        CHECK(view.clip.plane_count == 5U);
        CHECK(view.clip.reverse_cull == pass.reverse_cull);
        CHECK(view.clip.caster_mask == pass.caster_mask);
        CHECK(view.clip.cull_mode == render::CullMode::Back);
        const float expected_density =
            pass.uniforms.projection[0] * 0.5F * static_cast<float>(pass.rect.width);
        CHECK(view.texels_per_world == doctest::Approx(expected_density).epsilon(1e-5F));
        CHECK(view.texels_per_world < prev_density);
        prev_density = view.texels_per_world;
    }

    const detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    check_clip_matches_shadow_pass_draws(cascades.passes[0], draw, unit,
                                         {{0.0F, 0.0F, 0.0F}, {500.0F, 0.0F, 0.0F}});
    render::Light3D ortho_light = make_light(render::LightType::Directional);
    ortho_light.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const render::Scene3D ortho_scene = make_scene({ortho_light});
    const detail::ShadowPlan ortho_plan = detail::plan_shadows(ortho_scene, 512, false);
    REQUIRE(ortho_plan.passes.size() == 1U);
    const float ortho_far = 1.0F / ortho_plan.passes[0].uniforms.projection[10];
    check_fifth_plane_far_convention(ortho_plan.passes[0], ortho_far, 5.0F, 0.5F);

    render::Light3D virt = make_light(render::LightType::Directional);
    virt.shadow_mode = render::DirectionalShadowMode::Virtual;
    const render::Scene3D virt_a = make_scene({virt}, {0.0F, 4.0F, 10.0F}, {0.0F, 0.0F, 0.0F});
    const render::Scene3D virt_b = make_scene({virt}, {15.0F, 8.0F, -12.0F}, {15.0F, 0.0F, -22.0F});
    const detail::ShadowPlan vp_a = detail::plan_shadows(virt_a, 1024, true);
    const detail::ShadowPlan vp_b = detail::plan_shadows(virt_b, 1024, true);
    REQUIRE_FALSE(vp_a.passes.empty());
    REQUIRE_FALSE(vp_b.passes.empty());

    const auto pages = static_cast<float>(render::kVirtualShadowPages);
    const std::uint32_t tile = vp_a.passes[0].rect.width;
    REQUIRE(tile > 2U * render::kVirtualShadowBorder);
    const auto interior = static_cast<float>(tile - (2U * render::kVirtualShadowBorder));
    const auto& dir_u = vp_a.uniforms->directional[0];
    std::array<float, render::kVirtualShadowLevels> level_densities{};
    for (std::size_t lvl = 0; lvl < render::kVirtualShadowLevels; ++lvl) {
        const float page_world = dir_u.splits.at(lvl) * 2.0F / pages;
        level_densities.at(lvl) = interior / page_world;
        const float from_bias = virt.shadow_normal_bias / dir_u.normal_bias.at(lvl);
        CHECK(level_densities.at(lvl) == doctest::Approx(from_bias).epsilon(1e-4F));
        const float without_border = static_cast<float>(tile) / page_world;
        const float double_border = (interior * interior) / (page_world * static_cast<float>(tile));
        CHECK(std::abs(level_densities.at(lvl) - without_border) > 0.01F * level_densities.at(lvl));
        CHECK(std::abs(level_densities.at(lvl) - double_border) > 0.01F * level_densities.at(lvl));
    }

    const ThreeLevelHierarchy h = make_three_level_hierarchy(0.5F, 0.05F, true, true);
    for (const detail::ShadowPass& pass : vp_a.passes) {
        const detail::ClusterShadowView view = detail::derive_cluster_shadow_view(pass, draw, 1.0F);
        REQUIRE_FALSE(view.uses_fallback());
        bool matched_level = false;
        for (const float expected : level_densities) {
            if (std::abs(view.texels_per_world - expected) <= 1e-4F * expected) {
                matched_level = true;
            }
        }
        CHECK(matched_level);
    }

    const detail::ClusterShadowView va0 =
        detail::derive_cluster_shadow_view(vp_a.passes[0], draw, 1.0F);
    const detail::ClusterShadowView vb0 =
        detail::derive_cluster_shadow_view(vp_b.passes[0], draw, 1.0F);
    CHECK(va0.texels_per_world == vb0.texels_per_world);
    const detail::ClusterShadowCutKey ka0 = detail::make_cluster_shadow_cut_key(1U, 0U, 0U, va0);
    const detail::ClusterShadowCutKey kb0 = detail::make_cluster_shadow_cut_key(1U, 0U, 0U, vb0);
    CHECK(ka0 == kb0);
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, va0, 2.0)
              .cut_clusters ==
          detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, vb0, 2.0)
              .cut_clusters);

    const detail::ShadowPass& p_near = vp_a.passes[0];
    detail::MeshDraw d_close = draw;
    detail::MeshDraw d_far = draw;
    d_close.transform = translation(0.0F, 0.0F, 2.0F);
    d_far.transform = translation(0.0F, 0.0F, 200.0F);
    const detail::ClusterShadowView v_close =
        detail::derive_cluster_shadow_view(p_near, d_close, 1.0F);
    const detail::ClusterShadowView v_far = detail::derive_cluster_shadow_view(p_near, d_far, 1.0F);
    CHECK(v_close.texels_per_world == v_far.texels_per_world);
    CHECK(detail::make_cluster_shadow_cut_key(1U, 0U, 0U, v_close) ==
          detail::make_cluster_shadow_cut_key(1U, 0U, 0U, v_far));
}

TEST_CASE("cluster shadow shares cuts across pages and omni faces with distinct per-pass clips") {
    render::Light3D virt = make_light(render::LightType::Directional);
    virt.shadow_mode = render::DirectionalShadowMode::Virtual;
    virt.shadow_reverse_cull_face = true;
    virt.shadow_caster_mask = 0x5U;
    render::Light3D omni = make_light(render::LightType::Omni);
    omni.position = {2.0F, 4.0F, -1.0F};
    render::Light3D spot = make_light(render::LightType::Spot);
    spot.position = {-3.0F, 2.5F, 1.0F};
    const render::Scene3D scene = make_scene({virt, omni, spot});
    const detail::ShadowPlan shadow_plan = detail::plan_shadows(scene, 1024, true);
    REQUIRE(shadow_plan.passes.size() > 10U);

    detail::MeshDraw caster_on;
    caster_on.transform = render::multiply(translation(1.0F, 0.5F, -0.5F), rotate_y(0.4F));
    caster_on.layers = 1U;
    caster_on.shadows = render::ShadowCasting::On;

    detail::MeshDraw caster_double = caster_on;
    caster_double.shadows = render::ShadowCasting::DoubleSided;

    detail::MeshDraw caster_only = caster_on;
    caster_only.shadows = render::ShadowCasting::ShadowsOnly;

    detail::MeshDraw caster_off = caster_on;
    caster_off.shadows = render::ShadowCasting::Off;

    detail::MeshDraw caster_alpha = caster_on;
    caster_alpha.material.transparency = render::Transparency::Alpha;

    detail::MeshDraw caster_masked = caster_on;
    caster_masked.layers = 0x2U;

    const std::vector<detail::ClusterShadowCasterInput> casters{
        {.draw_key = 10U,
         .draw = caster_on,
         .group_count = 3U,
         .cluster_count = 3U,
         .index_capacity = 21U,
         .residency_revision = 7U,
         .mesh_max_extent = 1.0},
        {.draw_key = 11U,
         .draw = caster_double,
         .group_count = 3U,
         .cluster_count = 3U,
         .index_capacity = 21U,
         .residency_revision = 7U,
         .mesh_max_extent = 1.0},
        {.draw_key = 12U,
         .draw = caster_only,
         .group_count = 3U,
         .cluster_count = 3U,
         .index_capacity = 21U,
         .residency_revision = 7U,
         .mesh_max_extent = 1.0},
        {.draw_key = 13U, .draw = caster_off, .group_count = 3U, .cluster_count = 3U},
        {.draw_key = 14U, .draw = caster_alpha, .group_count = 3U, .cluster_count = 3U},
        {.draw_key = 15U, .draw = caster_masked, .group_count = 3U, .cluster_count = 3U},
    };

    const detail::ClusterShadowCutPlan plan =
        detail::plan_cluster_shadow_cuts(shadow_plan.passes, casters, 1.0F, {}, &scene);
    CHECK(plan.skipped_ineligible > 0U);
    CHECK(plan.fallback_cuts == 0U);
    CHECK(plan.rejected_overflow == 0U);
    check_plan_assignments_match(shadow_plan.passes, casters, plan);

    std::size_t virt_cuts_10 = 0U;
    std::size_t omni_cuts_10 = 0U;
    std::size_t spot_cuts_10 = 0U;
    std::size_t virt_cuts_12 = 0U;
    std::size_t omni_cuts_12 = 0U;
    std::size_t spot_cuts_12 = 0U;
    std::vector<detail::ClusterShadowClip> omni_clips_10;
    std::vector<detail::ClusterShadowClip> virt_clips_10;
    for (std::size_t i = 0; i < plan.cuts.size(); ++i) {
        const detail::ClusterShadowSharedCut& cut = plan.cuts[i];
        if (cut.key.draw_key == 10U) {
            if (cut.key.light == 0U) {
                ++virt_cuts_10;
            } else if (cut.key.light == 1U) {
                ++omni_cuts_10;
                CHECK(cut.pass_ref_count == 6U);
            } else if (cut.key.light == 2U) {
                ++spot_cuts_10;
                CHECK(cut.pass_ref_count == 1U);
            }
        } else if (cut.key.draw_key == 12U) {
            if (cut.key.light == 0U) {
                ++virt_cuts_12;
            } else if (cut.key.light == 1U) {
                ++omni_cuts_12;
                CHECK(cut.pass_ref_count == 6U);
            } else if (cut.key.light == 2U) {
                ++spot_cuts_12;
                CHECK(cut.pass_ref_count == 1U);
            }
        }
    }
    CHECK(virt_cuts_10 == render::kVirtualShadowLevels);
    CHECK(omni_cuts_10 == 1U);
    CHECK(spot_cuts_10 == 1U);
    CHECK(virt_cuts_12 == virt_cuts_10);
    CHECK(omni_cuts_12 == 1U);
    CHECK(spot_cuts_12 == 1U);

    bool saw_double_sided = false;
    bool saw_reversed_virt = false;
    std::size_t on_assignments = 0U;
    std::size_t shadows_only_assignments = 0U;
    bool saw_shadows_only_virt = false;
    bool saw_shadows_only_omni = false;
    bool saw_shadows_only_spot = false;
    for (const detail::ClusterShadowAssignment& a : plan.assignments) {
        CHECK_FALSE(a.clip.use_camera_cone);
        CHECK_FALSE(a.clip.use_hzb);
        CHECK(a.draw_key != 13U);
        CHECK(a.draw_key != 14U);
        if (a.draw_key == 10U) {
            ++on_assignments;
        }
        if (a.draw_key == 12U) {
            ++shadows_only_assignments;
            const detail::ShadowPass& pass = shadow_plan.passes[a.pass_index];
            CHECK(a.clip.cull_mode == detail::shadow_cull(pass, caster_only));
            saw_shadows_only_virt = saw_shadows_only_virt || a.clip.light == 0U;
            saw_shadows_only_omni = saw_shadows_only_omni || a.clip.light == 1U;
            saw_shadows_only_spot = saw_shadows_only_spot || a.clip.light == 2U;
        }
        if (a.clip.light == 0U) {
            CHECK(a.draw_key != 15U);
            CHECK(a.clip.reverse_cull);
            CHECK(a.clip.caster_mask == 0x5U);
            saw_reversed_virt = true;
            if (a.draw_key == 10U) {
                CHECK(a.clip.cull_mode == render::CullMode::Front);
                virt_clips_10.push_back(a.clip);
            }
            if (a.draw_key == 11U) {
                CHECK(a.clip.cull_mode == render::CullMode::Disabled);
                saw_double_sided = true;
            }
        } else if (a.clip.light == 1U && a.draw_key == 10U) {
            omni_clips_10.push_back(a.clip);
        }
    }
    CHECK(saw_double_sided);
    CHECK(saw_reversed_virt);
    CHECK(shadows_only_assignments > 0U);
    CHECK(shadows_only_assignments == on_assignments);
    CHECK(saw_shadows_only_virt);
    CHECK(saw_shadows_only_omni);
    CHECK(saw_shadows_only_spot);
    REQUIRE(omni_clips_10.size() == 6U);
    for (std::size_t i = 0; i < omni_clips_10.size(); ++i) {
        for (std::size_t j = i + 1; j < omni_clips_10.size(); ++j) {
            CHECK_FALSE(planes_equal(omni_clips_10[i], omni_clips_10[j]));
        }
    }
    REQUIRE(virt_clips_10.size() > 1U);
    CHECK_FALSE(planes_equal(virt_clips_10[0], virt_clips_10[1]));

    const detail::ShadowPass& spot_pass = shadow_plan.passes.back();
    detail::MeshDraw scaled_spot_draw;
    scaled_spot_draw.transform =
        render::multiply(translation(1.0F, 0.5F, -1.0F), scale_mat(2, 2, 2));
    const detail::ClusterShadowView spot_view =
        detail::derive_cluster_shadow_view(spot_pass, scaled_spot_draw, 1.0F, &spot.position);
    REQUIRE_FALSE(spot_view.uses_fallback());
    CHECK(spot_view.light_origin_local[0] == doctest::Approx((-3.0F - 1.0F) / 2.0F));
    CHECK(spot_view.light_origin_local[1] == doctest::Approx((2.5F - 0.5F) / 2.0F));
    CHECK(spot_view.light_origin_local[2] == doctest::Approx((1.0F + 1.0F) / 2.0F));

    const detail::ClusterShadowCutKey rev_a =
        detail::make_cluster_shadow_cut_key(10U, 2U, 1U, spot_view);
    const detail::ClusterShadowCutKey rev_b =
        detail::make_cluster_shadow_cut_key(10U, 2U, 2U, spot_view);
    CHECK_FALSE(rev_a == rev_b);

    const std::array<float, 3> bad_origin{100.0F, 0.0F, 0.0F};
    CHECK(detail::derive_cluster_shadow_view(spot_pass, scaled_spot_draw, 1.0F, &bad_origin)
              .fallback == detail::ClusterShadowFallback::InvalidLightOrigin);
    CHECK(detail::derive_cluster_shadow_view(spot_pass, scaled_spot_draw, -1.0F, &spot.position)
              .fallback == detail::ClusterShadowFallback::InvalidThreshold);
    detail::ShadowPass zero_rect = spot_pass;
    zero_rect.rect.width = 0U;
    CHECK(detail::derive_cluster_shadow_view(zero_rect, scaled_spot_draw, 1.0F).fallback ==
          detail::ClusterShadowFallback::InvalidRect);

    render::Light3D tiny_spot = spot;
    tiny_spot.range = 0.02F;
    const detail::ShadowPlan tiny_plan = detail::plan_shadows(make_scene({tiny_spot}), 512, false);
    REQUIRE(tiny_plan.passes.size() == 1U);
    CHECK(detail::derive_cluster_shadow_view(tiny_plan.passes[0], scaled_spot_draw, 1.0F,
                                             &tiny_spot.position)
              .fallback == detail::ClusterShadowFallback::SingularProjection);

    detail::ShadowPass bad_view = spot_pass;
    bad_view.uniforms.view = scale_mat(0.0F, 0.0F, 0.0F);
    CHECK(detail::derive_cluster_shadow_view(bad_view, scaled_spot_draw, 1.0F).fallback ==
          detail::ClusterShadowFallback::SingularPassView);

    const detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    check_clip_matches_shadow_pass_draws(spot_pass, scaled_spot_draw, unit,
                                         {{-3.0F, 2.5F, -1.0F}, {50.0F, 50.0F, 50.0F}});
    const float spot_near =
        spot_pass.uniforms.projection[14] / (1.0F + spot_pass.uniforms.projection[10]);
    const float spot_far = spot_pass.uniforms.projection[14] / spot_pass.uniforms.projection[10];
    check_fifth_plane_far_convention(spot_pass, spot_far, -0.5F * spot_near, 0.001F,
                                     &spot.position);
}

TEST_CASE("cluster shadow ortho fixed-point rules handle boundary cases and priority") {
    constexpr std::uint32_t kUsed = render::kClusterFeedbackUsed;
    constexpr std::uint32_t kWanted = render::kClusterFeedbackWanted;
    constexpr std::uint32_t kShift = render::kClusterFeedbackPriorityShift;
    constexpr std::uint32_t kMaxPrio = render::kClusterFeedbackMaxPriority;

    CHECK(detail::cluster_shadow_ortho_feedback(std::numeric_limits<float>::max(), true, 10.0F,
                                                1.0F, 1.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(std::numeric_limits<float>::max(), false, 10.0F,
                                                1.0F, 1.0F) == (kWanted | (kMaxPrio << kShift)));
    CHECK(detail::cluster_shadow_ortho_feedback(std::numeric_limits<float>::quiet_NaN(), false,
                                                10.0F, 1.0F,
                                                1.0F) == (kWanted | (kMaxPrio << kShift)));

    CHECK(detail::cluster_shadow_ortho_feedback(0.0F, true, 10.0F, 1.0F, 1.0F) == 0U);
    CHECK(detail::cluster_shadow_ortho_feedback(-1.0F, true, 10.0F, 1.0F, 1.0F) == 0U);
    CHECK(detail::cluster_shadow_ortho_feedback(slash::bit_cast<float>(0x007FFFFFU), true, 10.0F,
                                                1.0F, 1.0F) == 0U);

    const float flt_min = slash::bit_cast<float>(0x00800000U);
    CHECK(detail::cluster_shadow_ortho_feedback(flt_min, true, 1e38F, 0.5F, 1.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(flt_min, true, 1.0F, 1.0F, 1.0F) == 0U);

    CHECK(detail::cluster_shadow_ortho_feedback(0.1F, true, 10.0F, 0.0F, 1.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(0.1F, false, 10.0F, 0.0F, 1.0F) ==
          (kWanted | ((kMaxPrio - 1U) << kShift)));
    CHECK(detail::cluster_shadow_ortho_feedback(
              0.1F, true, 10.0F, std::numeric_limits<float>::infinity(), 1.0F) == 0U);

    CHECK(detail::cluster_shadow_ortho_feedback(0.1F, true, 0.0F, 1.0F, 1.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(0.1F, true, 10.0F, 1.0F, 0.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(0.1F, false,
                                                std::numeric_limits<float>::quiet_NaN(), 1.0F,
                                                1.0F) == (kWanted | ((kMaxPrio - 1U) << kShift)));

    CHECK(detail::cluster_shadow_ortho_feedback(1.0F, true, 1.0F, 1.0F, 1.0F) == 0U);
    CHECK(detail::cluster_shadow_ortho_feedback(std::nextafter(1.0F, 2.0F), true, 1.0F, 1.0F,
                                                1.0F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(0.5F, true, 2.0F, 1.0F, 1.0F) == 0U);
    CHECK(detail::cluster_shadow_ortho_feedback(1e-20F, true, 1e10F, 1.0F, 1e10F) == 0U);
    CHECK(detail::cluster_shadow_ortho_feedback(1e-20F, true, std::nextafter(1e10F, 2e10F), 1.0F,
                                                1e10F) == kUsed);
    CHECK(detail::cluster_shadow_ortho_feedback(flt_min, true, flt_min, flt_min, flt_min) == 0U);

    const std::uint32_t fb_lo =
        detail::cluster_shadow_ortho_feedback(1.5F, false, 1.0F, 1.0F, 1.0F);
    const std::uint32_t fb_mid =
        detail::cluster_shadow_ortho_feedback(2.0F, false, 1.0F, 1.0F, 1.0F);
    const std::uint32_t fb_hi =
        detail::cluster_shadow_ortho_feedback(4.0F, false, 1.0F, 1.0F, 1.0F);
    const std::uint32_t fb_huge =
        detail::cluster_shadow_ortho_feedback(3.0e38F, false, 100.0F, 1.0F, 1.0F);
    CHECK((fb_lo & kWanted) != 0U);
    CHECK((fb_mid >> kShift) == (65U << 20U));
    CHECK((fb_hi >> kShift) == (66U << 20U));
    CHECK((fb_lo >> kShift) < (fb_mid >> kShift));
    CHECK((fb_mid >> kShift) < (fb_hi >> kShift));
    CHECK((fb_huge >> kShift) <= kMaxPrio - 2U);

    const ThreeLevelHierarchy h = make_three_level_hierarchy(0.5F, 0.05F, true, true);
    detail::ClusterShadowView ortho;
    ortho.projection_kind = detail::ClusterShadowProjection::Orthographic;
    ortho.scale = {.max_scale = 1.0F, .min_scale = 1.0F, .determinant = 1.0F, .singular = false};
    ortho.texels_per_world = 1.0F;
    ortho.threshold = 1.0F;
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, ortho, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{0U});
    ortho.texels_per_world = 4.0F;
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, ortho, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{1U});
    ortho.threshold = 0.1F;
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, ortho, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{2U});
    ortho.threshold = 1.0F;
    ortho.texels_per_world = 1.0F;
    ortho.scale.max_scale = 25.0F;
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, h.packed_clusters, ortho, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{2U});
}

TEST_CASE("cluster shadow selects light-only detail, resident fallback, and anisotropic scale") {
    render::Light3D spot = make_light(render::LightType::Spot);
    spot.position = {0.0F, 1.5F, 0.0F};
    spot.direction = {0.0F, -1.0F, 0.0F};
    spot.up = {0.0F, 0.0F, -1.0F};
    spot.range = 10.0F;
    spot.spot_angle = 45.0F;
    render::Light3D wide_dir = make_light(render::LightType::Directional);
    wide_dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    wide_dir.shadow_max_distance = 100.0F;

    const render::Scene3D scene_a = make_scene({spot, wide_dir}, {0.0F, 2.0F, 30.0F});
    const render::Scene3D scene_b = make_scene({spot, wide_dir}, {20.0F, 15.0F, 40.0F});
    const detail::ShadowPlan plan_a = detail::plan_shadows(scene_a, 512, false);
    const detail::ShadowPlan plan_b = detail::plan_shadows(scene_b, 512, false);
    REQUIRE(plan_a.passes.size() == 2U);
    REQUIRE(plan_b.passes.size() == 2U);

    detail::MeshDraw draw;
    draw.transform = translation(0.0F, 0.0F, 0.0F);
    const ThreeLevelHierarchy full = make_three_level_hierarchy(0.2F, 0.02F, true, true);
    const detail::ClusterShadowView dir_view =
        detail::derive_cluster_shadow_view(plan_a.passes[0], draw, 4.0F);
    const detail::ClusterShadowView spot_view_a =
        detail::derive_cluster_shadow_view(plan_a.passes[1], draw, 4.0F, &spot.position);
    const detail::ClusterShadowView spot_view_b =
        detail::derive_cluster_shadow_view(plan_b.passes[1], draw, 4.0F, &spot.position);
    const detail::ClusterShadowCutSelection dir_sel =
        detail::select_cluster_shadow_cut(full.packed_groups, full.packed_clusters, dir_view, 2.0);
    const detail::ClusterShadowCutSelection spot_sel_a = detail::select_cluster_shadow_cut(
        full.packed_groups, full.packed_clusters, spot_view_a, 2.0);
    const detail::ClusterShadowCutSelection spot_sel_b = detail::select_cluster_shadow_cut(
        full.packed_groups, full.packed_clusters, spot_view_b, 2.0);
    CHECK(dir_sel.cut_clusters == std::vector<std::uint32_t>{0U});
    CHECK(spot_sel_a.cut_clusters == std::vector<std::uint32_t>{2U});
    CHECK(spot_sel_a.cut_clusters == spot_sel_b.cut_clusters);

    const ThreeLevelHierarchy no_leaf = make_three_level_hierarchy(0.2F, 0.02F, true, false);
    REQUIRE(no_leaf.clusters[2].index_count == 0U);
    const detail::ClusterShadowCutSelection fb_mid = detail::select_cluster_shadow_cut(
        no_leaf.packed_groups, no_leaf.packed_clusters, spot_view_a, 2.0);
    CHECK(fb_mid.cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK(fb_mid.cut_index_count == 6U);
    CHECK(fb_mid.used_groups == 2U);
    CHECK(fb_mid.wanted_groups == 1U);
    CHECK((fb_mid.group_feedback[2] & render::kClusterFeedbackWanted) != 0U);

    const ThreeLevelHierarchy root_only = make_three_level_hierarchy(0.2F, 0.02F, false, false);
    REQUIRE(root_only.clusters[1].index_count == 0U);
    REQUIRE(root_only.clusters[2].index_count == 0U);
    const detail::ClusterShadowCutSelection fb_root = detail::select_cluster_shadow_cut(
        root_only.packed_groups, root_only.packed_clusters, spot_view_a, 2.0);
    CHECK(fb_root.cut_clusters == std::vector<std::uint32_t>{0U});
    CHECK(fb_root.cut_index_count == 3U);
    CHECK(fb_root.used_groups == 1U);
    CHECK(fb_root.wanted_groups == 2U);

    render::Light3D z_spot = make_light(render::LightType::Spot);
    z_spot.position = {0.0F, 0.0F, 1.5F};
    z_spot.direction = {0.0F, 0.0F, -1.0F};
    z_spot.up = {0.0F, 1.0F, 0.0F};
    z_spot.range = 12.0F;
    z_spot.spot_angle = 45.0F;
    z_spot.shadow_bias = 0.0F;
    z_spot.shadow_normal_bias = 0.0F;
    const detail::ShadowPlan z_close_plan = detail::plan_shadows(make_scene({z_spot}), 512, false);
    z_spot.position = {0.0F, 0.0F, 6.0F};
    const detail::ShadowPlan z_far_plan = detail::plan_shadows(make_scene({z_spot}), 512, false);
    REQUIRE(z_close_plan.passes.size() == 1U);
    REQUIRE(z_far_plan.passes.size() == 1U);
    const std::array<float, 3> z_close_pos{0.0F, 0.0F, 1.5F};
    const std::array<float, 3> z_far_pos{0.0F, 0.0F, 6.0F};
    const detail::ClusterShadowView z_close_view =
        detail::derive_cluster_shadow_view(z_close_plan.passes[0], draw, 4.0F, &z_close_pos);
    const detail::ClusterShadowView z_far_view =
        detail::derive_cluster_shadow_view(z_far_plan.passes[0], draw, 4.0F, &z_far_pos);
    REQUIRE_FALSE(z_close_view.uses_fallback());
    REQUIRE_FALSE(z_far_view.uses_fallback());
    CHECK(detail::select_cluster_shadow_cut(full.packed_groups, full.packed_clusters, z_close_view,
                                            2.0)
              .cut_clusters == std::vector<std::uint32_t>{2U});
    CHECK(
        detail::select_cluster_shadow_cut(full.packed_groups, full.packed_clusters, z_far_view, 2.0)
            .cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK_FALSE(detail::make_cluster_shadow_cut_key(1U, 0U, 0U, z_close_view) ==
                detail::make_cluster_shadow_cut_key(1U, 0U, 0U, z_far_view));

    z_spot.position = {0.0F, 0.0F, 4.0F};
    const detail::ShadowPlan z_mid_plan = detail::plan_shadows(make_scene({z_spot}), 512, false);
    REQUIRE(z_mid_plan.passes.size() == 1U);
    const ThreeLevelHierarchy radius_h = make_three_level_hierarchy(2.5F / 512.0F, 0.0001F);
    detail::MeshDraw scaled_x;
    scaled_x.transform = scale_mat(2.0F, 1.0F, 1.0F);
    const detail::ClusterShadowView scaled_x_view =
        detail::derive_cluster_shadow_view(z_mid_plan.passes[0], scaled_x, 1.0F, &z_spot.position);
    const detail::ClusterShadowView unscaled_view =
        detail::derive_cluster_shadow_view(z_mid_plan.passes[0], draw, 1.0F, &z_spot.position);
    REQUIRE_FALSE(scaled_x_view.uses_fallback());
    REQUIRE_FALSE(unscaled_view.uses_fallback());
    CHECK(scaled_x_view.scale_ratio == 2.0F);
    CHECK(unscaled_view.scale_ratio == 1.0F);
    CHECK(detail::select_cluster_shadow_cut(radius_h.packed_groups, radius_h.packed_clusters,
                                            scaled_x_view, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK(detail::select_cluster_shadow_cut(radius_h.packed_groups, radius_h.packed_clusters,
                                            unscaled_view, 2.0)
              .cut_clusters == std::vector<std::uint32_t>{0U});

    ThreeLevelHierarchy multi_mid = make_three_level_hierarchy(2.5F / 512.0F, 0.004F, true, false);
    REQUIRE(multi_mid.clusters[2].index_count == 0U);
    multi_mid.clusters[2].first_index = 15U;
    multi_mid.clusters.push_back({.first_index = 9U,
                                  .index_count = 6U,
                                  .center = {0.0F, 0.0F, 0.0F},
                                  .radius = 1.0F,
                                  .cone_apex = {0.0F, 0.0F, 0.0F},
                                  .cone_axis = {0.0F, 0.0F, -1.0F},
                                  .cone_cutoff = 1.0F,
                                  .refined = 2,
                                  .group = 1});
    multi_mid.packed_clusters = detail::pack_cluster_descs(multi_mid.clusters);
    const detail::ClusterShadowCutSelection multi_sel = detail::select_cluster_shadow_cut(
        multi_mid.packed_groups, multi_mid.packed_clusters, scaled_x_view, 2.0);
    CHECK(multi_sel.cut_clusters == std::vector<std::uint32_t>{1U, 3U});
    CHECK(multi_sel.cut_index_count == 12U);
    CHECK(multi_sel.used_groups == 2U);
    CHECK(multi_sel.wanted_groups == 1U);
    CHECK((multi_sel.group_feedback[2] & render::kClusterFeedbackWanted) != 0U);

    detail::MeshDraw aniso_draw;
    aniso_draw.transform = scale_mat(10.0F, 0.1F, 1.0F);
    const detail::ClusterShadowView aniso_view =
        detail::derive_cluster_shadow_view(plan_a.passes[1], aniso_draw, 2.0F, &spot.position);
    REQUIRE_FALSE(aniso_view.uses_fallback());
    CHECK(aniso_view.scale_ratio >= 100.0F);
    CHECK(aniso_view.projection > aniso_view.raw_projection);
    const detail::ClusterShadowCutSelection aniso_sel = detail::select_cluster_shadow_cut(
        full.packed_groups, full.packed_clusters, aniso_view, 2.0);
    CHECK(aniso_sel.cut_clusters == std::vector<std::uint32_t>{2U});
}

TEST_CASE("cluster shadow budget counts distinct cuts and checks byte/offset overflow") {
    render::Light3D virt = make_light(render::LightType::Directional);
    virt.shadow_mode = render::DirectionalShadowMode::Virtual;
    render::Light3D omni = make_light(render::LightType::Omni);
    const render::Scene3D scene = make_scene({virt, omni});
    const detail::ShadowPlan shadow_plan = detail::plan_shadows(scene, 1024, true);
    REQUIRE(shadow_plan.passes.size() > 8U);

    const std::vector<detail::ClusterShadowCasterInput> one_caster{{
        .draw_key = 1U,
        .draw = {.transform = translation(0.0F, 0.0F, 0.0F), .material = {}},
        .group_count = 3U,
        .cluster_count = 3U,
        .index_capacity = 21U,
        .residency_revision = 1U,
    }};
    const detail::ClusterShadowCutPlan unbounded =
        detail::plan_cluster_shadow_cuts(shadow_plan.passes, one_caster, 1.0F, {}, &scene);
    const std::size_t distinct_cuts = unbounded.cuts.size();
    REQUIRE(distinct_cuts >= 2U);
    REQUIRE(distinct_cuts < shadow_plan.passes.size());

    const detail::ClusterShadowCutBudget exact_budget{.max_cuts = distinct_cuts};
    const detail::ClusterShadowCutPlan exact = detail::plan_cluster_shadow_cuts(
        shadow_plan.passes, one_caster, 1.0F, exact_budget, &scene);
    CHECK(exact.rejected_overflow == 0U);
    for (const detail::ClusterShadowSharedCut& cut : exact.cuts) {
        CHECK(cut.allocation.allocated);
        CHECK_FALSE(cut.allocation.used_fallback);
    }

    const detail::ClusterShadowCutBudget one_cut_budget{.max_cuts = 1U};
    const detail::ClusterShadowCutPlan capped = detail::plan_cluster_shadow_cuts(
        shadow_plan.passes, one_caster, 1.0F, one_cut_budget, &scene);
    REQUIRE(capped.cuts.size() == distinct_cuts);
    CHECK(capped.cuts[0].allocation.allocated);
    CHECK(capped.rejected_overflow == distinct_cuts - 1U);
    for (std::size_t i = 1; i < capped.cuts.size(); ++i) {
        CHECK_FALSE(capped.cuts[i].allocation.allocated);
        CHECK(capped.cuts[i].allocation.used_fallback);
    }
    CHECK(capped.total_index_bytes == 21ULL * sizeof(std::uint32_t));
    CHECK(capped.total_indirect_bytes ==
          static_cast<std::uint64_t>(detail::kClusterArgsWords) * sizeof(std::uint32_t));
    const std::uint64_t expected_scratch_bytes =
        ((3ULL * detail::kClusterArgsWords) + (2ULL * 3ULL) + (5ULL * 3ULL)) *
        sizeof(std::uint32_t);
    CHECK(capped.total_scratch_bytes == expected_scratch_bytes);

    const detail::ClusterShadowCutBudget tiny_idx{.max_output_index_bytes = 20ULL * 4ULL};
    CHECK(detail::plan_cluster_shadow_cuts(shadow_plan.passes, one_caster, 1.0F, tiny_idx, &scene)
              .rejected_overflow == distinct_cuts);
    const detail::ClusterShadowCutBudget tiny_scratch{.max_scratch_bytes = 4ULL};
    CHECK(
        detail::plan_cluster_shadow_cuts(shadow_plan.passes, one_caster, 1.0F, tiny_scratch, &scene)
            .rejected_overflow == distinct_cuts);
    const detail::ClusterShadowCutBudget tiny_ind{.max_indirect_bytes = 16ULL};
    CHECK(detail::plan_cluster_shadow_cuts(shadow_plan.passes, one_caster, 1.0F, tiny_ind, &scene)
              .rejected_overflow == distinct_cuts);

    const std::vector<detail::ClusterShadowCasterInput> huge_casters{
        {
            .draw_key = 1U,
            .draw = {.transform = translation(0.0F, 0.0F, 0.0F), .material = {}},
            .group_count = detail::kMaxClusterCullGroups + 1U,
            .cluster_count = 1U,
            .index_capacity = 3U,
        },
        {
            .draw_key = 2U,
            .draw = {.transform = translation(0.0F, 0.0F, 0.0F), .material = {}},
            .group_count = 1U,
            .cluster_count = 1U,
            .index_capacity = std::numeric_limits<std::uint32_t>::max(),
        }};
    const detail::ClusterShadowCutPlan overflowed = detail::plan_cluster_shadow_cuts(
        std::span(shadow_plan.passes).first(1), huge_casters, 1.0F, {}, &scene);
    CHECK(overflowed.rejected_overflow == 2U);
    CHECK(overflowed.total_index_bytes == 0U);
    CHECK(overflowed.total_scratch_bytes == 0U);
    CHECK(overflowed.total_indirect_bytes == 0U);

    const std::vector<std::uint32_t> bad_groups{1U, 2U};
    const std::vector<std::uint32_t> bad_clusters{1U};
    const detail::ClusterShadowView empty_view;
    CHECK(detail::select_cluster_shadow_cut(bad_groups, bad_clusters, empty_view, 1.0)
              .cut_clusters.empty());
    std::vector<std::uint32_t> oob_clusters(detail::kClusterDescWords, 0U);
    oob_clusters[1] = 3U;
    oob_clusters[13] = 99U;
    oob_clusters[14] = 99U;
    const ThreeLevelHierarchy h = make_three_level_hierarchy();
    CHECK(detail::select_cluster_shadow_cut(h.packed_groups, oob_clusters, empty_view, 1.0)
              .cut_clusters.empty());
}

TEST_CASE("cluster shadow separates distinct caster entries with default or duplicate keys") {
    render::Light3D dir = make_light(render::LightType::Directional);
    dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const render::Scene3D ortho_scene = make_scene({dir});
    const detail::ShadowPlan ortho_plan = detail::plan_shadows(ortho_scene, 512, false);
    REQUIRE(ortho_plan.passes.size() == 1U);

    const detail::ClusterShadowCasterInput small_caster{
        .draw = {.mesh = static_cast<render::MeshId>(1),
                 .transform = scale_mat(1.0F, 1.0F, 1.0F),
                 .material = {}},
        .group_count = 1U,
        .cluster_count = 1U,
        .index_capacity = 3U,
    };
    detail::ClusterShadowCasterInput large_caster = small_caster;
    large_caster.draw.mesh = static_cast<render::MeshId>(2);
    large_caster.group_count = 2U;
    large_caster.cluster_count = 3U;
    large_caster.index_capacity = 21U;

    const std::vector<detail::ClusterShadowCasterInput> default_key_casters{small_caster,
                                                                            large_caster};
    const detail::ClusterShadowCutPlan capped =
        detail::plan_cluster_shadow_cuts(ortho_plan.passes, default_key_casters, 1.0F,
                                         {.max_output_index_bytes = 12ULL}, &ortho_scene);
    REQUIRE(capped.cuts.size() == 2U);
    REQUIRE(capped.assignments.size() == 2U);
    check_plan_assignments_match(ortho_plan.passes, default_key_casters, capped);
    CHECK(capped.assignments[0].draw_index == 0U);
    CHECK(capped.assignments[0].cut_index == 0U);
    CHECK(capped.assignments[1].draw_index == 1U);
    CHECK(capped.assignments[1].cut_index == 1U);
    CHECK_FALSE(capped.cuts[0].key == capped.cuts[1].key);
    CHECK(capped.cuts[0].group_count == 1U);
    CHECK(capped.cuts[0].cluster_count == 1U);
    CHECK(capped.cuts[0].index_capacity == 3U);
    CHECK(capped.cuts[1].group_count == 2U);
    CHECK(capped.cuts[1].cluster_count == 3U);
    CHECK(capped.cuts[1].index_capacity == 21U);
    CHECK(capped.cuts[0].allocation.allocated);
    CHECK_FALSE(capped.cuts[0].allocation.used_fallback);
    CHECK(capped.cuts[0].allocation.index_count == 3U);
    CHECK(capped.cuts[0].allocation.index_bytes == 12ULL);
    CHECK(capped.cuts[0].allocation.index_offset_words == 0U);
    CHECK(capped.cuts[0].allocation.scratch_offset_words == 0U);
    CHECK(capped.cuts[0].allocation.indirect_offset_words == 0U);
    CHECK_FALSE(capped.cuts[1].allocation.allocated);
    CHECK(capped.cuts[1].allocation.used_fallback);
    CHECK(capped.rejected_overflow == 1U);
    CHECK(capped.total_index_bytes == 12ULL);

    detail::ClusterShadowCasterInput singular_small = small_caster;
    singular_small.draw.transform = scale_mat(1.0F, 0.0F, 1.0F);
    detail::ClusterShadowCasterInput singular_large = large_caster;
    singular_large.draw.transform = scale_mat(1.0F, 0.0F, 1.0F);
    const std::vector<detail::ClusterShadowCasterInput> fallback_casters{singular_small,
                                                                         singular_large};
    const detail::ClusterShadowCutPlan fallback_plan = detail::plan_cluster_shadow_cuts(
        ortho_plan.passes, fallback_casters, 1.0F, {}, &ortho_scene);
    REQUIRE(fallback_plan.cuts.size() == 2U);
    REQUIRE(fallback_plan.fallback_cuts == 2U);
    check_plan_assignments_match(ortho_plan.passes, fallback_casters, fallback_plan);
    CHECK(fallback_plan.assignments[0].cut_index == 0U);
    CHECK(fallback_plan.assignments[1].cut_index == 1U);
    CHECK_FALSE(fallback_plan.cuts[0].key == fallback_plan.cuts[1].key);
    CHECK(fallback_plan.cuts[0].index_capacity == 3U);
    CHECK(fallback_plan.cuts[1].index_capacity == 21U);

    const detail::ClusterShadowCasterInput dup_caster{
        .draw_key = 7U,
        .draw = {.transform = translation(0.0F, 0.0F, 0.0F), .material = {}},
        .group_count = 3U,
        .cluster_count = 3U,
        .index_capacity = 21U,
        .residency_revision = 4U,
    };
    const std::vector<detail::ClusterShadowCasterInput> dup_casters{dup_caster, dup_caster};
    const std::uint64_t one_index_bytes = 21ULL * sizeof(std::uint32_t);
    const std::uint64_t one_scratch_bytes = expected_scratch_bytes_for(3U, 3U);
    const std::uint64_t one_indirect_bytes =
        static_cast<std::uint64_t>(detail::kClusterArgsWords) * sizeof(std::uint32_t);
    const auto one_scratch_words =
        static_cast<std::uint32_t>(one_scratch_bytes / sizeof(std::uint32_t));

    const detail::ClusterShadowCutPlan dup_exact =
        detail::plan_cluster_shadow_cuts(ortho_plan.passes, dup_casters, 1.0F,
                                         {.max_cuts = 2U,
                                          .max_output_index_bytes = 2ULL * one_index_bytes,
                                          .max_scratch_bytes = 2ULL * one_scratch_bytes,
                                          .max_indirect_bytes = 2ULL * one_indirect_bytes},
                                         &ortho_scene);
    REQUIRE(dup_exact.cuts.size() == 2U);
    check_plan_assignments_match(ortho_plan.passes, dup_casters, dup_exact);
    CHECK(dup_exact.rejected_overflow == 0U);
    CHECK_FALSE(dup_exact.cuts[0].key == dup_exact.cuts[1].key);
    CHECK(dup_exact.cuts[0].allocation.allocated);
    CHECK(dup_exact.cuts[1].allocation.allocated);
    CHECK(dup_exact.cuts[0].allocation.index_offset_words == 0U);
    CHECK(dup_exact.cuts[1].allocation.index_offset_words == 21U);
    CHECK(dup_exact.cuts[0].allocation.scratch_offset_words == 0U);
    CHECK(dup_exact.cuts[1].allocation.scratch_offset_words == one_scratch_words);
    CHECK(dup_exact.cuts[0].allocation.indirect_offset_words == 0U);
    CHECK(dup_exact.cuts[1].allocation.indirect_offset_words == detail::kClusterArgsWords);
    CHECK(dup_exact.total_index_bytes == 2ULL * one_index_bytes);
    CHECK(dup_exact.total_scratch_bytes == 2ULL * one_scratch_bytes);
    CHECK(dup_exact.total_indirect_bytes == 2ULL * one_indirect_bytes);

    const auto check_single_cut_cap = [&](const detail::ClusterShadowCutBudget& budget) {
        const detail::ClusterShadowCutPlan limited = detail::plan_cluster_shadow_cuts(
            ortho_plan.passes, dup_casters, 1.0F, budget, &ortho_scene);
        REQUIRE(limited.cuts.size() == 2U);
        CHECK(limited.cuts[0].allocation.allocated);
        CHECK_FALSE(limited.cuts[1].allocation.allocated);
        CHECK(limited.cuts[1].allocation.used_fallback);
        CHECK(limited.rejected_overflow == 1U);
        CHECK(limited.total_index_bytes == one_index_bytes);
        CHECK(limited.total_scratch_bytes == one_scratch_bytes);
        CHECK(limited.total_indirect_bytes == one_indirect_bytes);
    };
    check_single_cut_cap({.max_cuts = 1U});
    check_single_cut_cap({.max_output_index_bytes = one_index_bytes});
    check_single_cut_cap({.max_scratch_bytes = one_scratch_bytes});
    check_single_cut_cap({.max_indirect_bytes = one_indirect_bytes});

    render::Light3D virt = make_light(render::LightType::Directional);
    virt.shadow_mode = render::DirectionalShadowMode::Virtual;
    render::Light3D omni = make_light(render::LightType::Omni);
    const render::Scene3D multi_scene = make_scene({virt, omni});
    const detail::ShadowPlan multi_plan = detail::plan_shadows(multi_scene, 1024, true);
    REQUIRE(multi_plan.passes.size() > 8U);

    const std::vector<detail::ClusterShadowCasterInput> one_default{
        {.draw = {.transform = translation(0.0F, 0.0F, 0.0F), .material = {}},
         .group_count = 3U,
         .cluster_count = 3U,
         .index_capacity = 21U,
         .residency_revision = 4U}};
    const detail::ClusterShadowCutPlan single_default =
        detail::plan_cluster_shadow_cuts(multi_plan.passes, one_default, 1.0F, {}, &multi_scene);
    check_plan_assignments_match(multi_plan.passes, one_default, single_default);
    std::size_t single_virt_cuts = 0U;
    std::size_t single_omni_cuts = 0U;
    for (const detail::ClusterShadowSharedCut& cut : single_default.cuts) {
        if (cut.key.light == 0U) {
            ++single_virt_cuts;
        } else if (cut.key.light == 1U) {
            ++single_omni_cuts;
            CHECK(cut.pass_ref_count == 6U);
        }
    }
    CHECK(single_virt_cuts == render::kVirtualShadowLevels);
    CHECK(single_omni_cuts == 1U);

    const detail::ClusterShadowCutPlan dup_multi =
        detail::plan_cluster_shadow_cuts(multi_plan.passes, dup_casters, 1.0F, {}, &multi_scene);
    check_plan_assignments_match(multi_plan.passes, dup_casters, dup_multi);
    CHECK(dup_multi.cuts.size() == 2U * single_default.cuts.size());
    CHECK(dup_multi.rejected_overflow == 0U);
    CHECK(dup_multi.total_index_bytes == 2ULL * single_default.total_index_bytes);
    CHECK(dup_multi.total_scratch_bytes == 2ULL * single_default.total_scratch_bytes);
    CHECK(dup_multi.total_indirect_bytes == 2ULL * single_default.total_indirect_bytes);
    std::uint64_t next_idx = 0U;
    std::uint64_t next_scratch = 0U;
    std::uint64_t next_ind = 0U;
    for (const detail::ClusterShadowSharedCut& cut : dup_multi.cuts) {
        REQUIRE(cut.allocation.allocated);
        CHECK(cut.allocation.index_offset_words == next_idx);
        CHECK(cut.allocation.scratch_offset_words == next_scratch);
        CHECK(cut.allocation.indirect_offset_words == next_ind);
        next_idx += cut.allocation.index_count;
        next_scratch += cut.allocation.scratch_bytes / sizeof(std::uint32_t);
        next_ind += cut.allocation.indirect_bytes / sizeof(std::uint32_t);
    }
}

TEST_CASE("cluster shadow matches float transform order at large translation and clips all sides") {
    render::Light3D ortho_light = make_light(render::LightType::Directional);
    ortho_light.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const detail::ShadowPlan ortho_plan =
        detail::plan_shadows(make_scene({ortho_light}), 512, false);
    REQUIRE(ortho_plan.passes.size() == 1U);
    const float ortho_far = 1.0F / ortho_plan.passes[0].uniforms.projection[10];
    check_lateral_sides_inside_and_outside(ortho_plan.passes[0], -0.5F * ortho_far);

    render::Light3D local_spot = make_light(render::LightType::Spot);
    const detail::ShadowPlan local_spot_plan =
        detail::plan_shadows(make_scene({local_spot}), 512, false);
    REQUIRE(local_spot_plan.passes.size() == 1U);
    const float local_far = local_spot_plan.passes[0].uniforms.projection[14] /
                            local_spot_plan.passes[0].uniforms.projection[10];
    check_lateral_sides_inside_and_outside(local_spot_plan.passes[0], -0.5F * local_far,
                                           &local_spot.position);

    render::Light3D spot{.type = render::LightType::Spot, .shadow = true};
    spot.position = {100000.0F, 0.0F, 0.0F};
    spot.direction = {1.0F, 0.0F, -0.01F};
    spot.up = {0.0F, 1.0F, 0.0F};
    spot.spot_angle = 45.0F;
    spot.range = 12.0F;
    spot.shadow_bias = 0.0F;
    spot.shadow_normal_bias = 0.0F;
    const detail::ShadowPlan sp = detail::plan_shadows(make_scene({spot}), 512, false);
    REQUIRE(sp.passes.size() == 1U);
    const detail::ShadowPass& pass = sp.passes[0];

    detail::MeshDraw draw;
    draw.transform = translation(100000.125F, 0.124F, -0.00125F);
    const detail::ClusterShadowView view =
        detail::derive_cluster_shadow_view(pass, draw, 1.0F, &spot.position, 0, 0.001);
    REQUIRE_FALSE(view.uses_fallback());
    REQUIRE(view.clip.plane_count == 5U);

    const float radius = 0.001F;
    const detail::Bounds center_box{.low = {0.0F, 0.0F, 0.0F}, .high = {0.0F, 0.0F, 0.0F}};
    const detail::Bounds sphere_box{.low = {-radius, -radius, -radius},
                                    .high = {radius, radius, radius}};
    CHECK(detail::shadow_pass_draws(pass, draw, center_box));
    CHECK(detail::shadow_pass_draws(pass, draw, sphere_box));

    const double max_extent = render::cluster_draw_max_extent(1.0, view.draw_view.camera);
    const render::ClusterFixedParams fp = render::make_cluster_fixed_params(
        view.draw_view.camera, view.draw_view.projection, view.draw_view.height,
        view.draw_view.near, view.draw_view.threshold, view.draw_view.scale, max_extent,
        std::span(view.clip.planes).first(view.clip.plane_count));
    CHECK_FALSE(render::cluster_sphere_cone_culled({0.0F, 0.0F, 0.0F}, radius, {0.0F, 0.0F, 0.0F},
                                                   {0.0F, 0.0F, 1.0F}, 1.0F, view.draw_view.camera,
                                                   fp, false));

    const float d = 0.0007F;
    const std::array<std::array<float, 3>, 3> tri{{
        {0.0F, -d, -d},
        {0.0F, -d, d},
        {0.0F, d, 0.0F},
    }};
    for (const std::array<float, 3>& v : tri) {
        const float dist = std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
        CHECK(dist <= radius);
        const detail::Float4 world{100000.125F + v[0], 0.124F + v[1], -0.00125F + v[2], 1.0F};
        const detail::Float4 clip = detail::shadow_clip(pass.uniforms, world);
        REQUIRE(clip[3] > 0.0F);
        const float px = (((clip[0] / clip[3]) * 0.5F) + 0.5F) * 512.0F;
        const float py = (0.5F - ((clip[1] / clip[3]) * 0.5F)) * 512.0F;
        const float pz = clip[2] / clip[3];
        CHECK(px >= 0.0F);
        CHECK(px <= 512.0F);
        CHECK(py >= 0.0F);
        CHECK(py <= 512.0F);
        CHECK(pz >= 0.0F);
        CHECK(pz <= 1.0F);
    }

    detail::MeshDraw outside_draw;
    outside_draw.transform = translation(100000.125F, 0.140F, -0.00125F);
    const detail::ClusterShadowView outside_view =
        detail::derive_cluster_shadow_view(pass, outside_draw, 1.0F, &spot.position, 0, 0.001);
    REQUIRE_FALSE(outside_view.uses_fallback());
    REQUIRE(outside_view.clip.plane_count == 5U);
    const render::ClusterFixedParams outside_fp = render::make_cluster_fixed_params(
        outside_view.draw_view.camera, outside_view.draw_view.projection,
        outside_view.draw_view.height, outside_view.draw_view.near,
        outside_view.draw_view.threshold, outside_view.draw_view.scale,
        render::cluster_draw_max_extent(1.0, outside_view.draw_view.camera),
        std::span(outside_view.clip.planes).first(outside_view.clip.plane_count));
    CHECK_FALSE(detail::shadow_pass_draws(pass, outside_draw, sphere_box));
    CHECK(render::cluster_sphere_cone_culled({0.0F, 0.0F, 0.0F}, radius, {0.0F, 0.0F, 0.0F},
                                             {0.0F, 0.0F, 1.0F}, 1.0F,
                                             outside_view.draw_view.camera, outside_fp, false));
}

TEST_CASE("cluster shadow rounds orthogonal scale outward and retains near-isotropic ratio") {
    const render::Mat4 ortho_cols{1.0F, 1.0F, 0.0F, 0.0F, -1.0F, 1.0F, 0.0F, 0.0F,
                                  0.0F, 0.0F, 1.0F, 0.0F, 0.0F,  0.0F, 0.0F, 1.0F};
    const detail::ClusterShadowScale ortho_scale = detail::analyze_cluster_shadow_scale(ortho_cols);
    REQUIRE_FALSE(ortho_scale.singular);
    CHECK(static_cast<double>(ortho_scale.max_scale) > std::sqrt(2.0));
    CHECK(static_cast<double>(ortho_scale.min_scale) <= 1.0);

    detail::ClusterShadowView ortho_view;
    ortho_view.projection_kind = detail::ClusterShadowProjection::Orthographic;
    ortho_view.scale = ortho_scale;
    ortho_view.texels_per_world = 1.0F;
    ortho_view.threshold = std::sqrt(2.0F);
    const ThreeLevelHierarchy ortho_h = make_three_level_hierarchy(1.0F, 0.05F, true, true);
    const detail::ClusterShadowCutSelection ortho_sel = detail::select_cluster_shadow_cut(
        ortho_h.packed_groups, ortho_h.packed_clusters, ortho_view, 2.0);
    CHECK(ortho_sel.cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK((ortho_sel.group_feedback[1] & render::kClusterFeedbackUsed) != 0U);

    render::Light3D spot = make_light(render::LightType::Spot);
    spot.position = {0.0F, 0.0F, 4.0F};
    spot.direction = {0.0F, 0.0F, -1.0F};
    spot.up = {0.0F, 1.0F, 0.0F};
    spot.spot_angle = 45.0F;
    spot.range = 12.0F;
    spot.shadow_bias = 0.0F;
    spot.shadow_normal_bias = 0.0F;
    const detail::ShadowPlan sp = detail::plan_shadows(make_scene({spot}), 512, false);
    REQUIRE(sp.passes.size() == 1U);

    const ThreeLevelHierarchy near_iso_h =
        make_three_level_hierarchy(3.0F / 256.0F, 0.001F, true, true);
    detail::MeshDraw near_iso_draw;
    near_iso_draw.transform = scale_mat(1.000009F, 1.0F, 1.0F);
    const detail::ClusterShadowView near_iso_view =
        detail::derive_cluster_shadow_view(sp.passes[0], near_iso_draw, 1.0F, &spot.position);
    REQUIRE_FALSE(near_iso_view.uses_fallback());
    CHECK(near_iso_view.raw_projection == doctest::Approx(1.0F).epsilon(1e-6F));
    CHECK(near_iso_view.scale.max_scale == 1.000009F);
    CHECK(near_iso_view.scale.min_scale == 1.0F);
    CHECK(near_iso_view.scale_ratio > 1.0F);
    CHECK(near_iso_view.projection > near_iso_view.raw_projection);
    const detail::ClusterShadowCutSelection near_iso_sel = detail::select_cluster_shadow_cut(
        near_iso_h.packed_groups, near_iso_h.packed_clusters, near_iso_view, 2.0);
    CHECK(near_iso_sel.cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK((near_iso_sel.group_feedback[1] & render::kClusterFeedbackUsed) != 0U);

    detail::MeshDraw id_draw;
    id_draw.transform = scale_mat(1.0F, 1.0F, 1.0F);
    const detail::ClusterShadowView id_view =
        detail::derive_cluster_shadow_view(sp.passes[0], id_draw, 1.0F, &spot.position);
    REQUIRE_FALSE(id_view.uses_fallback());
    CHECK(id_view.scale_ratio == 1.0F);
    CHECK(id_view.projection == id_view.raw_projection);
    const detail::ClusterShadowCutSelection id_sel = detail::select_cluster_shadow_cut(
        near_iso_h.packed_groups, near_iso_h.packed_clusters, id_view, 2.0);
    CHECK(id_sel.cut_clusters == std::vector<std::uint32_t>{0U});
    CHECK(id_sel.group_feedback[1] == 0U);

    detail::MeshDraw uni_draw;
    uni_draw.transform = scale_mat(-2.5F, 2.5F, 2.5F);
    const detail::ClusterShadowView uni_view =
        detail::derive_cluster_shadow_view(sp.passes[0], uni_draw, 1.0F, &spot.position);
    REQUIRE_FALSE(uni_view.uses_fallback());
    CHECK(uni_view.scale.reflected);
    CHECK(uni_view.scale.max_scale == 2.5F);
    CHECK(uni_view.scale.min_scale == 2.5F);
    CHECK(uni_view.scale_ratio == 1.0F);
}

TEST_CASE("cluster shadow preserves scaled-down intersecting sphere and rejects outside") {
    render::Light3D spot = make_light(render::LightType::Spot);
    spot.position = {0.0F, 0.0F, 4.0F};
    spot.direction = {0.0F, 0.0F, -1.0F};
    spot.up = {0.0F, 1.0F, 0.0F};
    spot.range = 12.0F;
    spot.spot_angle = 45.0F;
    spot.shadow_bias = 0.0F;
    spot.shadow_normal_bias = 0.0F;
    const render::Scene3D scene = make_scene({spot});
    REQUIRE(detail::check_scene(scene));
    const detail::ShadowPlan sp = detail::plan_shadows(scene, 512, false);
    REQUIRE(sp.passes.size() == 1U);
    const detail::ShadowPass& pass = sp.passes[0];

    const std::vector<render::Vertex3D> vertices{
        {.position = {-0.88F, -0.4F, 0.0F}}, {.position = {-0.88F, 0.4F, 0.0F}},
        {.position = {-0.55F, 0.0F, 0.0F}},  {.position = {0.88F, 0.4F, 0.0F}},
        {.position = {0.88F, -0.4F, 0.0F}},  {.position = {0.55F, 0.0F, 0.0F}},
    };
    const std::vector<std::uint32_t> indices{0U, 1U, 2U, 3U, 4U, 5U};
    const std::vector<render::ClusterGroupDesc> groups{{.center = {0.0F, 0.0F, 0.0F},
                                                        .radius = 1.0F,
                                                        .error = std::numeric_limits<float>::max(),
                                                        .resident = true}};
    const std::vector<render::ClusterDesc> clusters{{.first_index = 0U,
                                                     .index_count = 6U,
                                                     .center = {0.0F, 0.0F, 0.0F},
                                                     .radius = 1.0F,
                                                     .cone_apex = {0.0F, 0.0F, 0.0F},
                                                     .cone_axis = {0.0F, 0.0F, -1.0F},
                                                     .cone_cutoff = 1.0F,
                                                     .refined = -1,
                                                     .group = 0}};
    render::ClusterMeshDesc mesh;
    mesh.vertices = vertices;
    mesh.indices = indices;
    mesh.groups = groups;
    mesh.clusters = clusters;
    REQUIRE(detail::validate_cluster_mesh_desc(mesh));
    const detail::Bounds bounds = detail::resolve_cluster_mesh_bounds(mesh);
    const double mesh_extent = detail::cluster_mesh_max_extent(mesh);
    const std::vector<std::uint32_t> packed_groups = detail::pack_cluster_groups(mesh.groups);
    const std::vector<std::uint32_t> packed_clusters = detail::pack_cluster_descs(mesh.clusters);

    detail::MeshDraw draw;
    draw.shadows = render::ShadowCasting::DoubleSided;
    draw.transform = scale_mat(0.25F, 0.25F, 0.25F);
    draw.transform[12] = 4.125F;
    REQUIRE(detail::shadow_pass_draws(pass, draw, bounds));

    const detail::MeshInstanceUniforms instance =
        detail::mesh_instance_uniforms(draw.transform, draw.material);
    for (std::size_t i = 0; i < 3; ++i) {
        const std::array<float, 3>& p = vertices[i].position;
        CHECK(std::sqrt((p[0] * p[0]) + (p[1] * p[1]) + (p[2] * p[2])) <= 1.0F);
        const detail::Float4 clip =
            detail::shadow_vertex(pass.uniforms, instance, mesh.vertices[i]);
        REQUIRE(clip[3] > 0.0F);
        const float px = (((clip[0] / clip[3]) * 0.5F) + 0.5F) * 512.0F;
        const float py = (0.5F - ((clip[1] / clip[3]) * 0.5F)) * 512.0F;
        const float pz = clip[2] / clip[3];
        CHECK(px >= 0.0F);
        CHECK(px <= 512.0F);
        CHECK(py >= 0.0F);
        CHECK(py <= 512.0F);
        CHECK(pz >= 0.0F);
        CHECK(pz <= 1.0F);
    }

    const detail::ClusterShadowView view =
        detail::derive_cluster_shadow_view(pass, draw, 1.0F, &spot.position, 0, 1.0);
    REQUIRE_FALSE(view.uses_fallback());
    REQUIRE(view.clip.plane_count == 5U);
    CHECK(view.scale.max_scale == 0.25F);
    CHECK(view.draw_view.scale == 0.25F);
    CHECK_FALSE(view.draw_view.cull_back_faces);
    for (std::uint32_t i = 0U; i < view.clip.plane_count; ++i) {
        CHECK(view.draw_view.planes.at(i) == view.clip.planes.at(i));
        const std::array<float, 4>& pl = view.clip.planes.at(i);
        const float nlen = std::sqrt((pl[0] * pl[0]) + (pl[1] * pl[1]) + (pl[2] * pl[2]));
        CHECK(nlen == doctest::Approx(view.scale.max_scale).epsilon(1e-5F));
    }

    const double extent = render::cluster_draw_max_extent(mesh_extent, view.draw_view.camera);
    const detail::ClusterCullUniforms uniforms =
        detail::make_cluster_cull_uniforms(1U, 1U, 6U, 0U, 6U, 0U, true, extent, view.draw_view);
    const detail::ClusterCullOutput out =
        detail::cull_clusters(packed_groups, packed_clusters, mesh.indices, uniforms);
    CHECK(out.cut_args[0] == 6U);
    CHECK(out.vis_args[0] == 6U);
    CHECK(out.clusters_drawn == 1U);
    CHECK(out.clusters_culled == 0U);

    detail::MeshDraw outside_draw = draw;
    outside_draw.transform[12] = 4.5F;
    CHECK_FALSE(detail::shadow_pass_draws(pass, outside_draw, bounds));
    const detail::ClusterShadowView outside_view =
        detail::derive_cluster_shadow_view(pass, outside_draw, 1.0F, &spot.position, 0, 1.0);
    REQUIRE_FALSE(outside_view.uses_fallback());
    REQUIRE(outside_view.clip.plane_count == 5U);
    const double outside_extent =
        render::cluster_draw_max_extent(mesh_extent, outside_view.draw_view.camera);
    const detail::ClusterCullUniforms outside_uniforms = detail::make_cluster_cull_uniforms(
        1U, 1U, 6U, 0U, 6U, 0U, true, outside_extent, outside_view.draw_view);
    const detail::ClusterCullOutput outside_out =
        detail::cull_clusters(packed_groups, packed_clusters, mesh.indices, outside_uniforms);
    CHECK(outside_out.cut_args[0] == 6U);
    CHECK(outside_out.vis_args[0] == 0U);
    CHECK(outside_out.clusters_drawn == 0U);
    CHECK(outside_out.clusters_culled == 1U);

    const std::array<std::array<float, 3>, 2> extra_scales{{
        {2.0F, 2.0F, 2.0F},
        {2.0F, 0.25F, 1.0F},
    }};
    for (const std::array<float, 3>& sc : extra_scales) {
        detail::MeshDraw sd = draw;
        sd.transform = scale_mat(sc[0], sc[1], sc[2]);
        sd.transform[12] = 4.0F + (0.5F * sc[0]);
        const detail::ClusterShadowView sv =
            detail::derive_cluster_shadow_view(pass, sd, 1.0F, &spot.position, 0, 1.0);
        REQUIRE_FALSE(sv.uses_fallback());
        REQUIRE(sv.clip.plane_count == 5U);
        const float expected_max = std::max({sc[0], sc[1], sc[2]});
        CHECK(sv.scale.max_scale == expected_max);
        for (std::uint32_t i = 0U; i < sv.clip.plane_count; ++i) {
            CHECK(sv.draw_view.planes.at(i) == sv.clip.planes.at(i));
            const std::array<float, 4>& pl = sv.clip.planes.at(i);
            const float nlen = std::sqrt((pl[0] * pl[0]) + (pl[1] * pl[1]) + (pl[2] * pl[2]));
            CHECK(nlen == doctest::Approx(expected_max).epsilon(1e-5F));
        }
        const double sext = render::cluster_draw_max_extent(mesh_extent, sv.draw_view.camera);
        const detail::ClusterCullUniforms su =
            detail::make_cluster_cull_uniforms(1U, 1U, 6U, 0U, 6U, 0U, true, sext, sv.draw_view);
        const detail::ClusterCullOutput so =
            detail::cull_clusters(packed_groups, packed_clusters, mesh.indices, su);
        CHECK(so.cut_args[0] == 6U);
        CHECK(so.vis_args[0] == 6U);

        detail::MeshDraw sd_out = sd;
        sd_out.transform[12] = 4.0F + (2.0F * sc[0]);
        CHECK_FALSE(detail::shadow_pass_draws(pass, sd_out, bounds));
        const detail::ClusterShadowView sv_out =
            detail::derive_cluster_shadow_view(pass, sd_out, 1.0F, &spot.position, 0, 1.0);
        REQUIRE_FALSE(sv_out.uses_fallback());
        const double sext_out =
            render::cluster_draw_max_extent(mesh_extent, sv_out.draw_view.camera);
        const detail::ClusterCullUniforms su_out = detail::make_cluster_cull_uniforms(
            1U, 1U, 6U, 0U, 6U, 0U, true, sext_out, sv_out.draw_view);
        const detail::ClusterCullOutput so_out =
            detail::cull_clusters(packed_groups, packed_clusters, mesh.indices, su_out);
        CHECK(so_out.cut_args[0] == 6U);
        CHECK(so_out.vis_args[0] == 0U);
    }

    detail::MeshDraw huge_draw = draw;
    huge_draw.transform = scale_mat(1e38F, 1e38F, 1e38F);
    huge_draw.transform[12] = 100.0F;
    const detail::ClusterShadowView huge_view =
        detail::derive_cluster_shadow_view(pass, huge_draw, 1.0F, &spot.position, 0, 1.0);
    for (std::uint32_t i = 0U; i < huge_view.clip.plane_count; ++i) {
        for (const float c : huge_view.clip.planes.at(i)) {
            CHECK(std::isfinite(c));
        }
    }
}

TEST_CASE("cluster shadow encloses near-dependent shear singular values and selects fine cut") {
    constexpr double kStep = 1.0 / 8388608.0;
    const auto make_sym_shear = [](float d_f, float z_f) {
        return render::Mat4{1.0F, 1.0F, 0.0F, 0.0F, 1.0F, 1.0F + d_f, 0.0F, 0.0F,
                            0.0F, 0.0F, z_f,  0.0F, 0.0F, 0.0F,       0.0F, 1.0F};
    };

    std::size_t accepted_count = 0U;
    for (int i = 1; i <= 400; ++i) {
        const auto d_f = static_cast<float>(static_cast<double>(i) * kStep);
        const auto d = static_cast<double>(d_f);
        const double hi = 1.0 + (0.5 * d) + std::sqrt(1.0 + (0.25 * d * d));
        const double lo = d / hi;
        const detail::ClusterShadowScale s =
            detail::analyze_cluster_shadow_scale(make_sym_shear(d_f, 1.0F));
        if (!s.singular) {
            ++accepted_count;
            CHECK_FALSE(s.reflected);
            CHECK(static_cast<double>(s.max_scale) >= hi);
            CHECK(static_cast<double>(s.min_scale) <= lo);
            CHECK((static_cast<double>(s.max_scale) / static_cast<double>(s.min_scale)) >=
                  (hi / lo));
        }
        if (i == 1 || i == 10) {
            CHECK(s.singular);
        }
    }
    CHECK(accepted_count > 300U);
    CHECK(detail::analyze_cluster_shadow_scale(make_sym_shear(0.0F, 1.0F)).singular);

    const auto d59_f = static_cast<float>(59.0 * kStep);
    const auto d59 = static_cast<double>(d59_f);
    const double hi59 = 1.0 + (0.5 * d59) + std::sqrt(1.0 + (0.25 * d59 * d59));
    const double lo59 = d59 / hi59;
    const render::Mat4 shear59 = make_sym_shear(d59_f, 1.0F);
    const detail::ClusterShadowScale s59 = detail::analyze_cluster_shadow_scale(shear59);
    REQUIRE_FALSE(s59.singular);
    CHECK_FALSE(s59.reflected);
    CHECK(static_cast<double>(s59.max_scale) >= hi59);
    CHECK(static_cast<double>(s59.min_scale) <= lo59);
    CHECK((static_cast<double>(s59.max_scale) / static_cast<double>(s59.min_scale)) >=
          (hi59 / lo59));

    const detail::ClusterShadowScale s59_refl =
        detail::analyze_cluster_shadow_scale(make_sym_shear(d59_f, -1.0F));
    REQUIRE_FALSE(s59_refl.singular);
    CHECK(s59_refl.reflected);
    CHECK(static_cast<double>(s59_refl.max_scale) >= hi59);
    CHECK(static_cast<double>(s59_refl.min_scale) <= lo59);

    const render::Mat4 shear59_yz{1.0F, 0.0F, 0.0F,         0.0F, 0.0F, 1.0F, 1.0F, 0.0F,
                                  0.0F, 1.0F, 1.0F + d59_f, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    const detail::ClusterShadowScale s59_yz = detail::analyze_cluster_shadow_scale(shear59_yz);
    REQUIRE_FALSE(s59_yz.singular);
    CHECK(static_cast<double>(s59_yz.max_scale) >= hi59);
    CHECK(static_cast<double>(s59_yz.min_scale) <= lo59);

    for (int angle_step = 0; angle_step < 12; ++angle_step) {
        const float angle = static_cast<float>(angle_step) * 0.27F;
        const render::Mat4 m = render::multiply(rotate_y(angle), shear59);
        const detail::ClusterShadowScale sm = detail::analyze_cluster_shadow_scale(m);
        if (sm.singular) {
            continue;
        }
        const std::array<std::array<double, 3>, 3> probes{{
            {1.0, 0.0, 0.0},
            {0.0, 1.0, 0.0},
            {0.7071067811865476, -0.7071067811865476, 0.0},
        }};
        for (const std::array<double, 3>& u : probes) {
            double norm2 = 0.0;
            for (std::size_t row = 0; row < 3; ++row) {
                const double y = (static_cast<double>(m.at(row)) * u[0]) +
                                 (static_cast<double>(m.at(4 + row)) * u[1]) +
                                 (static_cast<double>(m.at(8 + row)) * u[2]);
                norm2 += y * y;
            }
            const double stretch = std::sqrt(norm2);
            CHECK(stretch <= static_cast<double>(sm.max_scale));
            CHECK(stretch >= static_cast<double>(sm.min_scale));
        }
    }

    render::Light3D spot = make_light(render::LightType::Spot);
    spot.position = {2.0F, -2.0F, 0.0F};
    spot.direction = {-1.0F, 1.0F, 0.0F};
    spot.up = {0.0F, 0.0F, 1.0F};
    spot.range = 12.0F;
    spot.spot_angle = 0.5F;
    spot.shadow_bias = 0.0F;
    spot.shadow_normal_bias = 0.0F;
    render::Scene3D scene = make_scene({spot});
    scene.shadows = {.directional_size = 1024, .positional_size = 8192};
    REQUIRE(detail::check_scene(scene));
    const detail::ShadowPlan sp = detail::plan_shadows(scene, 8192, false);
    REQUIRE(sp.passes.size() == 1U);
    const detail::ShadowPass& pass = sp.passes[0];

    constexpr float kRadius = 4e-6F;
    constexpr float kMidError = 3.0130984214338e-6F;
    constexpr float kLeafError = 1e-7F;
    const std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = kRadius,
         .error = std::numeric_limits<float>::max(),
         .resident = true},
        {.center = {0.0F, 0.0F, 0.0F}, .radius = kRadius, .error = kMidError, .resident = true},
        {.center = {0.0F, 0.0F, 0.0F}, .radius = kRadius, .error = kLeafError, .resident = true},
    };
    const std::vector<render::ClusterDesc> clusters{
        {.first_index = 0U,
         .index_count = 3U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = kRadius,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 3U,
         .index_count = 6U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = kRadius,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = 2,
         .group = 1},
        {.first_index = 9U,
         .index_count = 12U,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = kRadius,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, -1.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 2},
    };
    const std::vector<std::uint32_t> packed_groups = detail::pack_cluster_groups(groups);
    const std::vector<std::uint32_t> packed_clusters = detail::pack_cluster_descs(clusters);

    detail::MeshDraw draw;
    draw.transform = shear59;
    const detail::MeshInstanceUniforms instance =
        detail::mesh_instance_uniforms(draw.transform, draw.material);
    constexpr float kDispA = 2.1305820609996e-6F;
    CHECK(std::sqrt((kDispA * kDispA) + (kDispA * kDispA)) <= kMidError);
    const detail::Float4 c0 =
        detail::shadow_vertex(pass.uniforms, instance, {.position = {0.0F, 0.0F, 0.0F}});
    const detail::Float4 c1 =
        detail::shadow_vertex(pass.uniforms, instance, {.position = {kDispA, kDispA, 0.0F}});
    REQUIRE(c0[3] > 0.0F);
    REQUIRE(c1[3] > 0.0F);
    const float z0 = c0[2] / c0[3];
    const float z1 = c1[2] / c1[3];
    CHECK(z0 >= 0.0F);
    CHECK(z0 <= 1.0F);
    CHECK(z1 >= 0.0F);
    CHECK(z1 <= 1.0F);
    const float texel_delta = std::abs((c1[0] / c1[3]) - (c0[0] / c0[3])) * 4096.0F;
    CHECK(texel_delta > 1.0F);

    const detail::ClusterShadowView view =
        detail::derive_cluster_shadow_view(pass, draw, 1.0F, &spot.position);
    REQUIRE_FALSE(view.uses_fallback());
    CHECK(view.raw_projection == doctest::Approx(114.58865356445F).epsilon(1e-6F));
    CHECK(static_cast<double>(view.scale_ratio) >= (hi59 / lo59));
    const detail::ClusterShadowCutSelection sel = detail::select_cluster_shadow_cut(
        packed_groups, packed_clusters, view, static_cast<double>(kRadius));
    CHECK(sel.cut_clusters == std::vector<std::uint32_t>{1U});
    CHECK((sel.group_feedback[1] & render::kClusterFeedbackUsed) != 0U);

    detail::MeshDraw id_draw;
    id_draw.transform = scale_mat(1.0F, 1.0F, 1.0F);
    const detail::ClusterShadowView id_view =
        detail::derive_cluster_shadow_view(pass, id_draw, 1.0F, &spot.position);
    REQUIRE_FALSE(id_view.uses_fallback());
    const detail::ClusterShadowCutSelection id_sel = detail::select_cluster_shadow_cut(
        packed_groups, packed_clusters, id_view, static_cast<double>(kRadius));
    CHECK(id_sel.cut_clusters == std::vector<std::uint32_t>{0U});
    CHECK(id_sel.group_feedback[1] == 0U);
}

TEST_CASE("cluster shadow keeps offset off-center caster rounded in world space") {
    constexpr float kCenterX = -0.0024F;
    constexpr float kRadius = 0.0009F;
    const std::vector<render::Vertex3D> vertices{
        {.position = {kCenterX, -0.00075F, -0.00045F}},
        {.position = {kCenterX + 0.0008F, -0.00016F, 0.00036F}},
        {.position = {kCenterX - 0.00006F, 0.0008F, -0.00035F}},
    };
    const std::vector<std::uint32_t> indices{0U, 1U, 2U};
    const std::vector<render::ClusterGroupDesc> groups{{.center = {kCenterX, 0.0F, 0.0F},
                                                        .radius = kRadius,
                                                        .error = std::numeric_limits<float>::max(),
                                                        .resident = true}};
    const std::vector<render::ClusterDesc> clusters{{.first_index = 0U,
                                                     .index_count = 3U,
                                                     .center = {kCenterX, 0.0F, 0.0F},
                                                     .radius = kRadius,
                                                     .cone_apex = {kCenterX, 0.0F, 0.0F},
                                                     .cone_axis = {0.0F, 0.0F, -1.0F},
                                                     .cone_cutoff = 1.0F,
                                                     .refined = -1,
                                                     .group = 0}};
    render::ClusterMeshDesc mesh;
    mesh.vertices = vertices;
    mesh.indices = indices;
    mesh.groups = groups;
    mesh.clusters = clusters;
    REQUIRE(detail::validate_cluster_mesh_desc(mesh));
    const detail::Bounds bounds = detail::resolve_cluster_mesh_bounds(mesh);
    const double mesh_extent = detail::cluster_mesh_max_extent(mesh);
    const std::vector<std::uint32_t> packed_groups = detail::pack_cluster_groups(mesh.groups);
    const std::vector<std::uint32_t> packed_clusters = detail::pack_cluster_descs(mesh.clusters);

    for (const render::Vertex3D& v : vertices) {
        const float dx = v.position[0] - kCenterX;
        const float dy = v.position[1];
        const float dz = v.position[2];
        CHECK(std::sqrt((dx * dx) + (dy * dy) + (dz * dz)) <= kRadius);
    }

    const auto run_probe = [&](float base_x, float draw_y, bool expect_bounds_drawn,
                               std::uint32_t expect_vis, bool check_world_x_snap,
                               bool expect_vertices_in_tile, bool expect_vertices_above_top) {
        render::Light3D spot{.type = render::LightType::Spot, .shadow = true};
        spot.position = {base_x, 0.0F, 0.0F};
        spot.direction = {1.0F, 0.0F, -0.01F};
        spot.up = {0.0F, 1.0F, 0.0F};
        spot.range = 12.0F;
        spot.spot_angle = 45.0F;
        spot.shadow_bias = 0.0F;
        spot.shadow_normal_bias = 0.0F;
        const render::Scene3D scene = make_scene({spot});
        REQUIRE(detail::check_scene(scene));
        const detail::ShadowPlan sp = detail::plan_shadows(scene, 512, false);
        REQUIRE(sp.passes.size() == 1U);
        const detail::ShadowPass& pass = sp.passes[0];

        detail::MeshDraw draw;
        draw.shadows = render::ShadowCasting::DoubleSided;
        draw.transform = translation(base_x + 0.125F, draw_y, -0.00125F);
        CHECK(detail::shadow_pass_draws(pass, draw, bounds) == expect_bounds_drawn);

        const detail::MeshInstanceUniforms instance =
            detail::mesh_instance_uniforms(draw.transform, draw.material);
        for (const render::Vertex3D& v : vertices) {
            if (check_world_x_snap) {
                const float world_x =
                    ((instance.model[0] * v.position[0]) + (instance.model[4] * v.position[1]) +
                     (instance.model[8] * v.position[2])) +
                    instance.model[12];
                CHECK(world_x == base_x + 0.125F);
            }
            const detail::Float4 clip = detail::shadow_vertex(pass.uniforms, instance, v);
            REQUIRE(clip[3] > 0.0F);
            const float px = (((clip[0] / clip[3]) * 0.5F) + 0.5F) * 512.0F;
            const float py = (0.5F - ((clip[1] / clip[3]) * 0.5F)) * 512.0F;
            const float pz = clip[2] / clip[3];
            if (expect_vertices_in_tile) {
                CHECK(px >= 0.0F);
                CHECK(px <= 512.0F);
                CHECK(py >= 0.0F);
                CHECK(py <= 512.0F);
                CHECK(pz >= 0.0F);
                CHECK(pz <= 1.0F);
            }
            if (expect_vertices_above_top) {
                CHECK(py < 0.0F);
            }
        }

        const detail::ClusterShadowView view =
            detail::derive_cluster_shadow_view(pass, draw, 1.0F, &spot.position, 0, mesh_extent);
        REQUIRE_FALSE(view.uses_fallback());
        const double extent = render::cluster_draw_max_extent(mesh_extent, view.draw_view.camera);
        const detail::ClusterCullUniforms uniforms = detail::make_cluster_cull_uniforms(
            1U, 1U, 3U, 0U, 3U, 0U, true, extent, view.draw_view);
        const detail::ClusterCullOutput out =
            detail::cull_clusters(packed_groups, packed_clusters, mesh.indices, uniforms);
        CHECK(out.cut_args[0] == 3U);
        CHECK(out.vis_args[0] == expect_vis);
        CHECK(out.clusters_drawn == (expect_vis > 0U ? 1U : 0U));
        CHECK(out.clusters_culled == (expect_vis > 0U ? 0U : 1U));
    };

    run_probe(100000.0F, 0.124F, true, 3U, true, true, false);
    run_probe(100000.0F, 0.10F, true, 3U, true, true, false);
    run_probe(100000.0F, 0.14F, false, 0U, true, false, true);
    run_probe(0.0F, 0.124F, true, 0U, false, false, true);
    run_probe(0.0F, 0.10F, true, 3U, false, true, false);
    run_probe(0.0F, 0.14F, false, 0U, false, false, true);
}

namespace {

using ShadowPoint = std::array<float, 3>;

std::array<detail::Float4, 6>
check_shadow_extent(float light_x, float sign, const render::Mat4& transform,
                    ShadowPoint group_center, float group_radius,
                    const std::array<ShadowPoint, 2>& centers, float radius,
                    const std::array<ShadowPoint, 3>& offsets, bool both_visible) {
    render::Light3D spot{.type = render::LightType::Spot, .shadow = true};
    spot.position = {light_x, 0, 0};
    spot.direction = {sign, 0, 0};
    spot.up = {0, 1, 0};
    spot.range = 12;
    spot.spot_angle = 45;
    spot.shadow_bias = 0;
    spot.shadow_normal_bias = 0;
    const auto scene = make_scene({spot});
    REQUIRE(detail::check_scene(scene));
    const auto plan = detail::plan_shadows(scene, 512, false);
    REQUIRE(plan.passes.size() == 1U);
    const auto& pass = plan.passes[0];
    detail::MeshDraw draw;
    draw.transform = transform;
    draw.shadows = render::ShadowCasting::DoubleSided;
    const auto instance = detail::mesh_instance_uniforms(transform, draw.material);
    std::array<render::Vertex3D, 6> vertices{};
    constexpr std::array<std::uint32_t, 6> indices{0, 1, 2, 3, 4, 5};
    const std::array<render::ClusterGroupDesc, 1> groups{
        {{.center = group_center,
          .radius = group_radius,
          .error = std::numeric_limits<float>::max(),
          .resident = true}}};
    std::array<render::ClusterDesc, 2> clusters{};
    std::array<detail::Float4, 6> clips{};
    for (std::size_t i = 0; i < centers.size(); ++i) {
        const auto& center = centers.at(i);
        clusters.at(i) = {.first_index = static_cast<std::uint32_t>(3 * i),
                          .index_count = 3,
                          .center = center,
                          .radius = radius,
                          .cone_apex = center,
                          .cone_axis = {0, 0, -1},
                          .cone_cutoff = 1,
                          .refined = -1,
                          .group = 0};
        for (std::size_t j = 0; j < offsets.size(); ++j) {
            auto& vertex = vertices.at(3 * i + j);
            double distance2 = 0;
            for (std::size_t k = 0; k < 3; ++k) {
                vertex.position.at(k) = center.at(k) + offsets.at(j).at(k);
                const double delta = static_cast<double>(vertex.position.at(k)) - center.at(k);
                distance2 += delta * delta;
            }
            REQUIRE(distance2 <= static_cast<double>(radius) * radius);
            const auto clip = detail::shadow_vertex(pass.uniforms, instance, vertex);
            clips.at(3 * i + j) = clip;
            REQUIRE(clip[2] > 0);
            REQUIRE(clip[2] < clip[3]);
            REQUIRE(std::abs(clip[0]) < clip[3]);
            CHECK((std::abs(clip[1]) < clip[3]) == (both_visible || i == 1));
        }
    }
    const render::ClusterMeshDesc mesh{
        .vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    REQUIRE(detail::validate_cluster_mesh_desc(mesh));
    CHECK(detail::shadow_pass_draws(pass, draw, detail::resolve_cluster_mesh_bounds(mesh)));
    const double extent = detail::cluster_mesh_max_extent(mesh);
    const auto direct =
        detail::derive_cluster_shadow_view(pass, draw, 1.0F, &spot.position, 0, extent);
    const std::array<detail::ClusterShadowCasterInput, 1> caster{{{.draw_key = 1,
                                                                   .draw = draw,
                                                                   .group_count = 1,
                                                                   .cluster_count = 2,
                                                                   .index_capacity = 6,
                                                                   .mesh_max_extent = extent}}};
    const auto cuts = detail::plan_cluster_shadow_cuts(plan.passes, caster, 1.0F, {}, &scene);
    REQUIRE(cuts.cuts.size() == 1);
    REQUIRE(cuts.assignments.size() == 1);
    CHECK(cuts.cuts[0].allocation.allocated);
    CHECK(cuts.assignments[0].clip.planes == direct.clip.planes);
    const auto& view = cuts.cuts[0].view;
    REQUIRE_FALSE(view.uses_fallback());
    REQUIRE(view.clip.plane_count == 5U);
    const auto packed_groups = detail::pack_cluster_groups(groups);
    const auto packed_clusters = detail::pack_cluster_descs(clusters);
    const auto selection =
        detail::select_cluster_shadow_cut(packed_groups, packed_clusters, view, extent);
    CHECK(selection.cut_clusters == std::vector<std::uint32_t>{0, 1});
    const auto uniforms = detail::make_cluster_cull_uniforms(
        1, 2, 6, 0, 6, 0, true, render::cluster_draw_max_extent(extent, view.draw_view.camera),
        view.draw_view);
    const auto result = detail::cull_clusters(packed_groups, packed_clusters, indices, uniforms);
    CHECK(result.cut_args[0] == 6U);
    const std::size_t visible = both_visible ? 6U : 3U;
    CHECK(result.vis_args[0] == visible);
    REQUIRE(result.out_indices.size() >= 6 + visible);
    CHECK(std::ranges::equal(std::span(result.out_indices).subspan(6, visible),
                             std::span(indices).last(visible)));
    return clips;
}

}

TEST_CASE("cluster shadow clips use the mesh range across a float spacing boundary") {
    const auto check = [](float tx, float local_x, float y, float scale, float sign, bool both) {
        CAPTURE(tx);
        CAPTURE(y);
        CAPTURE(scale);
        CAPTURE(sign);
        auto model = scale_mat(sign * scale, scale, scale);
        model[12] = sign * tx;
        model[13] = y;
        const float x = local_x / scale;
        return check_shadow_extent(sign * 131071.875F, sign, model, {x, -0.02F / scale, 0},
                                   0.022F / scale, {{{x, 0, 0}, {x, -0.04F / scale, 0}}},
                                   0.001F / scale,
                                   {{{0, -0.0006F / scale, -0.00072F / scale},
                                     {0, -0.0006F / scale, 0.00072F / scale},
                                     {0, 0.00085F / scale, 0}}},
                                   both);
    };
    constexpr float kTranslation = 131071.9921875F;
    for (float y : {0.12F, 0.139F, 0.15F}) {
        const bool both = y < 0.15F;
        const auto original = check(kTranslation, 0.016F, y, 1, 1, both);
        const auto rebased = check(131072, 0.016F - 0.0078125F, y, 1, 1, both);
        const auto scaled = check(kTranslation, 0.016F, y, 0.25F, 1, both);
        CHECK(original == rebased);
        CHECK(original == scaled);
        check(kTranslation, 0.016F, y, 1, -1, both);
    }
}

TEST_CASE("cluster shadow clips bound cancellation in large model products") {
    constexpr float kCenter = 100.0025F;
    constexpr float kHalf = 1.0F / 32768;
    const render::Mat4 model{999, 1000, 0,    0, 1000,      1000,   0, 0,
                             0,   0,    1000, 0, 100.1265F, 0.125F, 0, 1};
    const auto clips = check_shadow_extent(
        0, 1, model, {100.00125F, -100.00125F, 0}, 0.002F,
        {{{kCenter, -kCenter, 0}, {100, -100, 0.00003F}}}, 0.00004F,
        {{{0, -kHalf, -0.000002F}, {0, -kHalf, 0.000002F}, {0, kHalf, 0}}}, true);
    CHECK(clips[0][3] - clips[0][1] == doctest::Approx(0.001502991F));
}

TEST_CASE("displaced shadow cuts follow residency even when the undeformed error is zero") {
    for (const float error : {0.0F, std::numeric_limits<float>::denorm_min()}) {
        for (const std::uint32_t finest : {0U, 1U, 2U}) {
            CAPTURE(error);
            CAPTURE(finest);
            const auto hierarchy =
                make_three_level_hierarchy(error, error, finest >= 1U, finest >= 2U);
            detail::ClusterShadowView view;
            view.fallback = detail::ClusterShadowFallback::SingularTransform;
            const auto regular = detail::select_cluster_shadow_cut(
                hierarchy.packed_groups, hierarchy.packed_clusters, view, 2.0);
            CHECK(regular.cut_clusters == std::vector<std::uint32_t>{0U});
            CHECK(regular.wanted_groups == 0U);
            view.fallback = detail::ClusterShadowFallback::VertexDisplacement;
            const auto cut = detail::select_cluster_shadow_cut(
                hierarchy.packed_groups, hierarchy.packed_clusters, view, 2.0);
            CHECK(cut.cut_clusters == std::vector<std::uint32_t>{finest});
            CHECK(cut.wanted_groups == 2U - finest);
            CHECK(cut.used_groups == finest + 1U);
            const detail::ClusterShadowSelector streamed(hierarchy.packed_groups, view, 2.0);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto descriptor = std::span{hierarchy.packed_clusters}.subspan(
                    i * detail::kClusterDescWords, detail::kClusterDescWords);
                CHECK(streamed.includes(descriptor) == (i == finest));
                CHECK(streamed.feedback(i) == cut.group_feedback.at(i));
                CHECK(((streamed.feedback(i) & render::kClusterFeedbackWanted) != 0U) ==
                      (i > finest));
            }
        }
    }
}
