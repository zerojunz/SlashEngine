#include "../engine/render/src/cluster_shadow.hpp"
#include "../engine/render/src/mesh_shading.hpp"
#include "devices.hpp"

#include "slash/core/math.hpp"
#include "slash/render/cluster_cull.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace render = slash::render;
using render::ClusterDesc;
using render::ClusterDrawView;
using render::ClusterGroupDesc;
using render::ClusterIndexRange;
using render::ClusterMeshDesc;
using render::ClusterMeshId;
using render::ClusterMeshPageUpdate;
using render::CullMode;
using render::Image;
using render::Light3D;
using render::LightType;
using render::Mat4;
using render::Material3D;
using render::RenderDevice;
using render::Scene3D;
using render::ShadowCasting;
using render::Transparency;
using render::Vertex3D;

namespace {

using Float3 = std::array<float, 3>;

Mat4 translation_mat(float x, float y, float z) {
    return {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, z, 1.0F};
}

Mat4 scale_translate_mat(float sx, float sy, float sz, float tx, float ty, float tz) {
    return {sx, 0.0F, 0.0F, 0.0F, 0.0F, sy, 0.0F, 0.0F, 0.0F, 0.0F, sz, 0.0F, tx, ty, tz, 1.0F};
}

void append_quad(std::vector<Vertex3D>& verts, std::vector<std::uint32_t>& idx, const Float3& a,
                 const Float3& b, const Float3& c, const Float3& d, const Float3& n,
                 const std::array<std::uint8_t, 4>& rgba = {255, 255, 255, 255}) {
    const auto base = static_cast<std::uint32_t>(verts.size());
    verts.push_back({.position = a, .normal = n, .uv = {0.0F, 0.0F}, .rgba = rgba});
    verts.push_back({.position = b, .normal = n, .uv = {1.0F, 0.0F}, .rgba = rgba});
    verts.push_back({.position = c, .normal = n, .uv = {1.0F, 1.0F}, .rgba = rgba});
    verts.push_back({.position = d, .normal = n, .uv = {0.0F, 1.0F}, .rgba = rgba});
    idx.insert(idx.end(), {base, base + 2U, base + 1U, base, base + 3U, base + 2U});
}

void append_box(std::vector<Vertex3D>& verts, std::vector<std::uint32_t>& idx, float hx, float hy,
                float hz, float cx = 0.0F, float cy = 0.0F, float cz = 0.0F) {
    const float x0 = cx - hx;
    const float x1 = cx + hx;
    const float y0 = cy - hy;
    const float y1 = cy + hy;
    const float z0 = cz - hz;
    const float z1 = cz + hz;
    append_quad(verts, idx, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, {0, 0, 1});
    append_quad(verts, idx, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {0, 0, -1});
    append_quad(verts, idx, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, {-1, 0, 0});
    append_quad(verts, idx, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {1, 0, 0});
    append_quad(verts, idx, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {0, 1, 0});
    append_quad(verts, idx, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {0, -1, 0});
}

struct TwoLevelCaster {
    std::vector<Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> coarse_indices;
    std::vector<std::uint32_t> fine_indices;
    std::vector<ClusterGroupDesc> groups;
    std::vector<ClusterDesc> clusters;
    std::uint32_t coarse_first = 0;
    std::uint32_t coarse_count = 0;
    std::uint32_t fine_first = 0;
    std::uint32_t fine_count = 0;

    [[nodiscard]] ClusterMeshDesc desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

TwoLevelCaster make_two_level_caster(float fine_error = 0.25F) {
    TwoLevelCaster out;
    append_box(out.vertices, out.indices, 0.45F, 0.25F, 0.45F);
    out.coarse_first = 0U;
    out.coarse_count = static_cast<std::uint32_t>(out.indices.size());
    out.coarse_indices.assign(out.indices.begin(), out.indices.end());

    out.fine_first = out.coarse_count;
    append_box(out.vertices, out.indices, 0.45F, 0.25F, 0.45F);
    append_box(out.vertices, out.indices, 0.45F, 0.25F, 0.45F, 1.4F, 0.0F, 0.0F);
    append_box(out.vertices, out.indices, 0.45F, 0.25F, 0.45F, -1.4F, 0.0F, 0.0F);
    out.fine_count = static_cast<std::uint32_t>(out.indices.size()) - out.fine_first;
    out.fine_indices.assign(out.indices.begin() + static_cast<std::ptrdiff_t>(out.fine_first),
                            out.indices.end());

    out.groups = {
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 2.0F,
         .error = render::detail::kClusterRootError,
         .resident = true},
        {.center = {0.0F, 0.0F, 0.0F}, .radius = 2.0F, .error = fine_error, .resident = true},
    };
    out.clusters = {
        {.first_index = out.coarse_first,
         .index_count = out.coarse_count,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 2.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = out.fine_first,
         .index_count = out.fine_count,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 2.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };
    return out;
}

ClusterMeshDesc single_cluster_mesh(const std::vector<Vertex3D>& verts,
                                    const std::vector<std::uint32_t>& idx,
                                    const Float3& center = {0.0F, 0.0F, 0.0F},
                                    float radius = 2.0F) {
    static std::vector<ClusterGroupDesc> groups;
    static std::vector<ClusterDesc> clusters;
    groups = {{.center = center,
               .radius = radius,
               .error = render::detail::kClusterRootError,
               .resident = true}};
    clusters = {{.first_index = 0,
                 .index_count = static_cast<std::uint32_t>(idx.size()),
                 .center = center,
                 .radius = radius,
                 .cone_apex = center,
                 .cone_axis = {0.0F, 1.0F, 0.0F},
                 .cone_cutoff = 1.0F,
                 .refined = -1,
                 .group = 0}};
    return {.vertices = verts, .indices = idx, .groups = groups, .clusters = clusters};
}

ClusterDrawView far_culled_view(float threshold = 1.0F) {
    ClusterDrawView view;
    view.camera = {0.0F, 0.0F, 500.0F};
    view.projection = 1.7320508F;
    view.height = 64.0F;
    view.near = 0.05F;
    view.threshold = threshold;
    view.scale = 1.0F;
    view.planes[0] = {1.0F, 0.0F, 0.0F, -100.0F};
    view.plane_count = 1U;
    view.cull_back_faces = true;
    view.enable_culling = true;
    return view;
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4U;
    return {image.pixels.at(at), image.pixels.at(at + 1U), image.pixels.at(at + 2U),
            image.pixels.at(at + 3U)};
}

std::size_t count_darker_pixels(const Image& shaded, const Image& unshadowed, int min_delta = 15) {
    REQUIRE(shaded.width == unshadowed.width);
    REQUIRE(shaded.height == unshadowed.height);
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < shaded.height; ++y) {
        for (std::uint32_t x = 0; x < shaded.width; ++x) {
            const auto a = pixel(shaded, x, y);
            const auto b = pixel(unshadowed, x, y);
            if (a[1] + min_delta < b[1]) {
                ++count;
            }
        }
    }
    return count;
}

bool stats_render_equal(const render::Stats& a, const render::Stats& b) {
    return a.draws == b.draws && a.triangles == b.triangles && a.meshes_culled == b.meshes_culled &&
           a.clusters_drawn == b.clusters_drawn && a.clusters_culled == b.clusters_culled &&
           a.visibility_draws == b.visibility_draws &&
           a.small_triangle_draws == b.small_triangle_draws;
}

Image render_floor_with_ordinary(RenderDevice& device, const Scene3D& scene,
                                 const std::vector<Vertex3D>& floor_v,
                                 const std::vector<std::uint32_t>& floor_i,
                                 const std::vector<Vertex3D>* caster_v,
                                 const std::vector<std::uint32_t>* caster_i,
                                 const Mat4& caster_xform, const Material3D& caster_mat,
                                 ShadowCasting shadows = ShadowCasting::On,
                                 std::uint32_t layers = 1U, std::uint32_t size = 64U,
                                 const std::vector<std::uint32_t>* camera_indices = nullptr) {
    auto target = device.create_texture(
        {.width = size, .height = size, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    auto floor_m = device.create_mesh(floor_v, floor_i);
    REQUIRE(floor_m.ok());
    render::MeshId caster_m = render::MeshId::None;
    if (caster_v != nullptr && caster_i != nullptr && !caster_i->empty()) {
        auto made = device.create_mesh(*caster_v, *caster_i);
        REQUIRE(made.ok());
        caster_m = made.value();
    }
    Material3D floor_mat;
    floor_mat.albedo = {0.85F, 0.85F, 0.85F, 1.0F};
    REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
    REQUIRE(device.draw_mesh(floor_m.value(), translation_mat(0, 0, 0), floor_mat).ok());
    if (caster_m != render::MeshId::None) {
        REQUIRE(device.draw_mesh(caster_m, caster_xform, caster_mat, layers, shadows).ok());
        if (camera_indices != nullptr) {
            const auto camera_m = device.create_mesh(*caster_v, *camera_indices);
            REQUIRE(camera_m.ok());
            REQUIRE(device
                        .draw_mesh(camera_m.value(), caster_xform, caster_mat, layers,
                                   ShadowCasting::Off)
                        .ok());
            device.destroy_mesh(camera_m.value());
        }
    }
    REQUIRE(device.end_frame().ok());
    auto img = device.read_texture(target.value());
    REQUIRE(img.ok());
    if (caster_m != render::MeshId::None) {
        device.destroy_mesh(caster_m);
    }
    device.destroy_mesh(floor_m.value());
    device.destroy_texture(target.value());
    return std::move(img).value();
}

Image render_floor_with_cluster(RenderDevice& device, const Scene3D& scene,
                                const std::vector<Vertex3D>& floor_v,
                                const std::vector<std::uint32_t>& floor_i, ClusterMeshId caster_cm,
                                const Mat4& caster_xform, const Material3D& caster_mat,
                                const ClusterDrawView& view,
                                ShadowCasting shadows = ShadowCasting::On,
                                std::uint32_t layers = 1U, std::uint32_t size = 64U,
                                render::Stats* out_delta = nullptr) {
    auto target = device.create_texture(
        {.width = size, .height = size, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    auto floor_m = device.create_mesh(floor_v, floor_i);
    REQUIRE(floor_m.ok());
    Material3D floor_mat;
    floor_mat.albedo = {0.85F, 0.85F, 0.85F, 1.0F};
    const render::Stats before = device.stats();
    REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
    REQUIRE(device.draw_mesh(floor_m.value(), translation_mat(0, 0, 0), floor_mat).ok());
    REQUIRE(
        device.draw_cluster_mesh(caster_cm, caster_xform, caster_mat, view, layers, shadows).ok());
    REQUIRE(device.end_frame().ok());
    const render::Stats after = device.stats();
    if (out_delta != nullptr) {
        *out_delta = {.frames = after.frames - before.frames,
                      .draws = after.draws - before.draws,
                      .triangles = after.triangles - before.triangles,
                      .meshes_culled = after.meshes_culled - before.meshes_culled,
                      .clusters_drawn = after.clusters_drawn - before.clusters_drawn,
                      .clusters_culled = after.clusters_culled - before.clusters_culled,
                      .visibility_draws = after.visibility_draws - before.visibility_draws,
                      .small_triangle_draws =
                          after.small_triangle_draws - before.small_triangle_draws};
    }
    auto img = device.read_texture(target.value());
    REQUIRE(img.ok());
    device.destroy_mesh(floor_m.value());
    device.destroy_texture(target.value());
    return std::move(img).value();
}

void make_floor(std::vector<Vertex3D>& verts, std::vector<std::uint32_t>& idx, float half = 4.0F) {
    append_quad(verts, idx, {-half, 0.0F, half}, {half, 0.0F, half}, {half, 0.0F, -half},
                {-half, 0.0F, -half}, {0.0F, 1.0F, 0.0F});
}

Scene3D make_directional_scene(render::DirectionalShadowMode mode, float max_distance = 16.0F) {
    Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({0.0F, 6.0F, 0.1F}, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 30.0F);
    scene.ambient = {0.15F, 0.15F, 0.15F};
    Light3D sun;
    sun.type = LightType::Directional;
    sun.direction = {0.0F, -1.0F, -0.05F};
    sun.up = {0.0F, 0.05F, -1.0F};
    sun.energy = 3.0F;
    sun.shadow = true;
    sun.shadow_mode = mode;
    sun.shadow_max_distance = max_distance;
    sun.shadow_normal_bias = 0.0F;
    sun.shadow_bias = 0.05F;
    scene.lights = {sun};
    scene.shadows = {.directional_size = 1024, .positional_size = 1024};
    return scene;
}

Scene3D make_spot_scene(const Float3& pos, const Float3& target, float spot_angle = 55.0F,
                        float range = 16.0F) {
    Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({0.0F, 6.0F, 0.1F}, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 30.0F);
    scene.ambient = {0.15F, 0.15F, 0.15F};
    const Float3 d{target[0] - pos[0], target[1] - pos[1], target[2] - pos[2]};
    const float len = std::sqrt((d[0] * d[0]) + (d[1] * d[1]) + (d[2] * d[2]));
    Light3D spot;
    spot.type = LightType::Spot;
    spot.position = pos;
    spot.direction = {d[0] / len, d[1] / len, d[2] / len};
    spot.up =
        std::abs(spot.direction[1]) > 0.9F ? Float3{0.0F, 0.0F, -1.0F} : Float3{0.0F, 1.0F, 0.0F};
    spot.energy = 8.0F;
    spot.range = range;
    spot.attenuation = 0.25F;
    spot.spot_angle = spot_angle;
    spot.shadow = true;
    spot.shadow_bias = 0.02F;
    spot.shadow_normal_bias = 0.0F;
    scene.lights = {spot};
    scene.shadows = {.directional_size = 1024, .positional_size = 1024};
    return scene;
}

}

TEST_CASE("cluster shadow software directional virtual pages match controls and share cuts") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const TwoLevelCaster caster = make_two_level_caster(0.25F);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    const Mat4 caster_xform = translation_mat(0.0F, 2.0F, 0.0F);
    Material3D caster_mat;
    caster_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};

    const Scene3D scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024);
    REQUIRE(plan.passes.size() > 4U);

    const std::vector<render::detail::ClusterShadowCasterInput> planner_inputs{{
        .draw_key = 1U,
        .draw = {.mesh = static_cast<render::MeshId>(1U),
                 .transform = caster_xform,
                 .material = caster_mat,
                 .layers = 1U,
                 .shadows = ShadowCasting::ShadowsOnly},
        .group_count = static_cast<std::uint32_t>(caster.groups.size()),
        .cluster_count = static_cast<std::uint32_t>(caster.clusters.size()),
        .index_capacity = static_cast<std::uint32_t>(caster.indices.size()),
        .residency_revision = 0U,
        .mesh_max_extent = render::detail::cluster_mesh_max_extent(caster.desc()),
    }};
    const render::detail::ClusterShadowCutPlan cut_plan =
        render::detail::plan_cluster_shadow_cuts(plan.passes, planner_inputs, 1.0F, {}, &scene);
    CHECK(cut_plan.cuts.size() <= render::kVirtualShadowLevels);
    CHECK(cut_plan.cuts.size() < plan.passes.size());
    CHECK(cut_plan.assignments.size() == plan.passes.size());
    bool found_distinct_page_clips = false;
    for (std::size_t i = 1; i < cut_plan.assignments.size(); ++i) {
        if (cut_plan.assignments[i].cut_index == cut_plan.assignments[0].cut_index &&
            cut_plan.assignments[i].clip.planes != cut_plan.assignments[0].clip.planes) {
            found_distinct_page_clips = true;
            break;
        }
    }
    CHECK(found_distinct_page_clips);

    const Image absent = render_floor_with_ordinary(*device, scene, floor_v, floor_i, nullptr,
                                                    nullptr, caster_xform, caster_mat);
    const Image fine_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &caster.vertices, &caster.fine_indices, caster_xform,
        caster_mat, ShadowCasting::ShadowsOnly);
    const Image coarse_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &caster.vertices, &caster.coarse_indices, caster_xform,
        caster_mat, ShadowCasting::ShadowsOnly);
    CHECK(count_darker_pixels(fine_ref, absent) > 150U);
    CHECK(count_darker_pixels(fine_ref, coarse_ref) > 100U);

    auto cm = device->create_cluster_mesh(caster.desc());
    REQUIRE(cm.ok());

    render::Stats floor_only_stats{};
    {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        const render::Stats before = device->stats();
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                    .ok());
        REQUIRE(device->end_frame().ok());
        const render::Stats after = device->stats();
        floor_only_stats = {.frames = after.frames - before.frames,
                            .draws = after.draws - before.draws,
                            .triangles = after.triangles - before.triangles,
                            .meshes_culled = after.meshes_culled - before.meshes_culled,
                            .clusters_drawn = after.clusters_drawn - before.clusters_drawn,
                            .clusters_culled = after.clusters_culled - before.clusters_culled,
                            .visibility_draws = after.visibility_draws - before.visibility_draws,
                            .small_triangle_draws =
                                after.small_triangle_draws - before.small_triangle_draws};
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
    }

    render::Stats on_shadowed_stats{};
    render::Stats on_unshadowed_stats{};
    render::Stats shadow_only_stats{};
    Scene3D unshadowed_scene = scene;
    unshadowed_scene.lights[0].shadow = false;
    const Image off_cam_on = render_floor_with_cluster(
        *device, scene, floor_v, floor_i, cm.value(), caster_xform, caster_mat,
        far_culled_view(1.0F), ShadowCasting::On, 1U, 64U, &on_shadowed_stats);
    const Image off_cam_on_unshadowed = render_floor_with_cluster(
        *device, unshadowed_scene, floor_v, floor_i, cm.value(), caster_xform, caster_mat,
        far_culled_view(1.0F), ShadowCasting::On, 1U, 64U, &on_unshadowed_stats);
    (void)off_cam_on_unshadowed;
    const Image off_cam_only = render_floor_with_cluster(
        *device, scene, floor_v, floor_i, cm.value(), caster_xform, caster_mat,
        far_culled_view(1.0F), ShadowCasting::ShadowsOnly, 1U, 64U, &shadow_only_stats);
    const Image coarse_threshold =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1000.0F), ShadowCasting::ShadowsOnly);

    CHECK(off_cam_on.pixels == fine_ref.pixels);
    CHECK(off_cam_only.pixels == fine_ref.pixels);
    CHECK(coarse_threshold.pixels == coarse_ref.pixels);
    CHECK(count_darker_pixels(off_cam_only, absent) > 150U);
    CHECK(stats_render_equal(shadow_only_stats, floor_only_stats));
    CHECK(stats_render_equal(on_shadowed_stats, on_unshadowed_stats));
    CHECK(shadow_only_stats.clusters_drawn == 0U);
    CHECK(shadow_only_stats.clusters_culled == 0U);
    CHECK(shadow_only_stats.visibility_draws == 0U);

    const Scene3D ortho_scene =
        make_directional_scene(render::DirectionalShadowMode::Orthogonal, 16.0F);
    const Scene3D cascade_scene =
        make_directional_scene(render::DirectionalShadowMode::Parallel4Splits, 16.0F);
    const Image ortho_ref = render_floor_with_ordinary(
        *device, ortho_scene, floor_v, floor_i, &caster.vertices, &caster.fine_indices,
        caster_xform, caster_mat, ShadowCasting::ShadowsOnly);
    const Image ortho_img =
        render_floor_with_cluster(*device, ortho_scene, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    const Image cascade_ref = render_floor_with_ordinary(
        *device, cascade_scene, floor_v, floor_i, &caster.vertices, &caster.fine_indices,
        caster_xform, caster_mat, ShadowCasting::ShadowsOnly);
    const Image cascade_img = render_floor_with_cluster(
        *device, cascade_scene, floor_v, floor_i, cm.value(), caster_xform, caster_mat,
        far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    CHECK(ortho_img.pixels == ortho_ref.pixels);
    CHECK(cascade_img.pixels == cascade_ref.pixels);

    Scene3D angled_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 24.0F);
    angled_scene.camera =
        render::look_at({-1.5F, 2.0F, 3.0F}, {-1.5F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    angled_scene.projection = render::perspective(45.0F, 1.0F, 0.1F, 30.0F);
    angled_scene.lights[0].direction = {-0.70710677F, -0.70710677F, 0.0F};
    angled_scene.lights[0].up = {-0.70710677F, 0.70710677F, 0.0F};
    const Mat4 off_frustum_xform = translation_mat(1.5F, 3.0F, 0.0F);
    const ClusterDrawView real_cam_view{
        .camera = {-1.5F, 2.0F, 3.0F},
        .projection = angled_scene.projection[5],
        .height = 64.0F,
        .near = 0.1F,
        .threshold = 1.0F,
        .scale = 1.0F,
        .enable_culling = true,
    };
    const Image off_frustum_absent = render_floor_with_ordinary(
        *device, angled_scene, floor_v, floor_i, nullptr, nullptr, off_frustum_xform, caster_mat);
    const Image off_frustum_ref = render_floor_with_ordinary(
        *device, angled_scene, floor_v, floor_i, &caster.vertices, &caster.fine_indices,
        off_frustum_xform, caster_mat, ShadowCasting::ShadowsOnly);
    const Image off_frustum_cl =
        render_floor_with_cluster(*device, angled_scene, floor_v, floor_i, cm.value(),
                                  off_frustum_xform, caster_mat, real_cam_view, ShadowCasting::On);
    CHECK(count_darker_pixels(off_frustum_ref, off_frustum_absent) > 100U);
    CHECK(off_frustum_cl.pixels == off_frustum_ref.pixels);

    device->destroy_cluster_mesh(cm.value());
}

TEST_CASE("cluster shadow software spot and omni cuts follow light view and share omni faces") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const TwoLevelCaster caster = make_two_level_caster(0.25F);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    const Mat4 caster_xform = translation_mat(0.0F, 2.0F, 0.0F);
    Material3D caster_mat;
    caster_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};

    const Scene3D spot_close =
        make_spot_scene({0.0F, 4.5F, 0.01F}, {0.0F, 0.0F, 0.0F}, 60.0F, 14.0F);
    auto cm = device->create_cluster_mesh(caster.desc());
    REQUIRE(cm.ok());

    const Image spot_absent = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, nullptr, nullptr, caster_xform, caster_mat);
    const Image spot_fine_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices, caster_xform,
        caster_mat, ShadowCasting::ShadowsOnly);
    const Image spot_coarse_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.coarse_indices,
        caster_xform, caster_mat, ShadowCasting::ShadowsOnly);
    CHECK(count_darker_pixels(spot_fine_ref, spot_absent) > 200U);
    CHECK(count_darker_pixels(spot_fine_ref, spot_coarse_ref) > 100U);

    const Image spot_fine =
        render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1.0F), ShadowCasting::On);
    const Image spot_coarse =
        render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(500.0F), ShadowCasting::On);
    CHECK(spot_fine.pixels == spot_fine_ref.pixels);
    CHECK(spot_coarse.pixels == spot_coarse_ref.pixels);

    {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        const Mat4 left_xform = translation_mat(-2.0F, 2.0F, 0.0F);
        const Mat4 right_xform = translation_mat(2.0F, 2.0F, 0.0F);
        const Image two_ref = [&]() {
            auto t2 = device->create_texture({.width = 64,
                                              .height = 64,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
            auto m_fine = device->create_mesh(caster.vertices, caster.fine_indices);
            auto m_coarse = device->create_mesh(caster.vertices, caster.coarse_indices);
            REQUIRE(t2.ok());
            REQUIRE(m_fine.ok());
            REQUIRE(m_coarse.ok());
            REQUIRE(
                device->begin_frame({.target = t2.value(), .clear = {}, .scene = spot_close}).ok());
            REQUIRE(device
                        ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                    {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                        .ok());
            REQUIRE(device
                        ->draw_mesh(m_fine.value(), left_xform, caster_mat, 1U,
                                    ShadowCasting::ShadowsOnly)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(m_coarse.value(), right_xform, caster_mat, 1U,
                                    ShadowCasting::ShadowsOnly)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(t2.value());
            REQUIRE(img.ok());
            device->destroy_mesh(m_fine.value());
            device->destroy_mesh(m_coarse.value());
            device->destroy_texture(t2.value());
            return std::move(img).value();
        }();
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = spot_close}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cm.value(), left_xform, caster_mat, far_culled_view(1.0F),
                                        1U, ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cm.value(), right_xform, caster_mat,
                                        far_culled_view(500.0F), 1U, ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device->end_frame().ok());
        auto got = device->read_texture(target.value());
        REQUIRE(got.ok());
        CHECK(got.value().pixels == two_ref.pixels);
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
    }

    struct OmniFace {
        Float3 wall_center;
        Float3 wall_normal;
        Float3 wall_u;
        Float3 wall_v;
        Float3 caster_pos;
        Float3 cam_up;
    };
    const std::array<OmniFace, 6> faces{{
        {{4, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 1, 0}, {2, 0, 0}, {0, 1, 0}},
        {{-4, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {-2, 0, 0}, {0, 1, 0}},
        {{0, 4, 0}, {0, -1, 0}, {1, 0, 0}, {0, 0, 1}, {0, 2, 0}, {0, 0, -1}},
        {{0, -4, 0}, {0, 1, 0}, {1, 0, 0}, {0, 0, -1}, {0, -2, 0}, {0, 0, 1}},
        {{0, 0, 4}, {0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, {0, 0, 2}, {0, 1, 0}},
        {{0, 0, -4}, {0, 0, 1}, {1, 0, 0}, {0, 1, 0}, {0, 0, -2}, {0, 1, 0}},
    }};
    std::vector<Vertex3D> small_v;
    std::vector<std::uint32_t> small_i;
    append_box(small_v, small_i, 0.5F, 0.5F, 0.5F);
    const ClusterMeshDesc omni_desc = single_cluster_mesh(small_v, small_i, {0, 0, 0}, 1.0F);
    auto omni_cm = device->create_cluster_mesh(omni_desc);
    REQUIRE(omni_cm.ok());

    for (std::size_t f = 0; f < faces.size(); ++f) {
        CAPTURE(f);
        const OmniFace& face = faces.at(f);
        std::vector<Vertex3D> wall_v;
        std::vector<std::uint32_t> wall_i;
        const auto pt = [&](float su, float sv) {
            return Float3{face.wall_center[0] + (face.wall_u[0] * su) + (face.wall_v[0] * sv),
                          face.wall_center[1] + (face.wall_u[1] * su) + (face.wall_v[1] * sv),
                          face.wall_center[2] + (face.wall_u[2] * su) + (face.wall_v[2] * sv)};
        };
        append_quad(wall_v, wall_i, pt(-3.0F, -3.0F), pt(3.0F, -3.0F), pt(3.0F, 3.0F),
                    pt(-3.0F, 3.0F), face.wall_normal);

        Scene3D omni_scene;
        omni_scene.method = render::RenderMethod::ForwardPlus;
        const Float3 cam_pos{face.wall_center[0] * 0.25F, face.wall_center[1] * 0.25F,
                             face.wall_center[2] * 0.25F};
        omni_scene.camera = render::look_at(cam_pos, face.wall_center, face.cam_up);
        omni_scene.projection = render::perspective(90.0F, 1.0F, 0.1F, 20.0F);
        omni_scene.ambient = {0.1F, 0.1F, 0.1F};
        Light3D omni;
        omni.type = LightType::Omni;
        omni.position = {0.0F, 0.0F, 0.0F};
        omni.energy = 10.0F;
        omni.range = 12.0F;
        omni.attenuation = 0.25F;
        omni.shadow = true;
        omni.shadow_bias = 0.05F;
        omni.shadow_normal_bias = 0.0F;
        omni_scene.lights = {omni};
        omni_scene.shadows = {.directional_size = 512, .positional_size = 1024};

        const Mat4 xform =
            translation_mat(face.caster_pos[0], face.caster_pos[1], face.caster_pos[2]);
        const render::detail::ShadowPlan plan = render::detail::plan_shadows(omni_scene, 1024);
        REQUIRE(plan.passes.size() == 6U);
        const std::vector<render::detail::ClusterShadowCasterInput> inputs{{
            .draw_key = 42U,
            .draw = {.mesh = static_cast<render::MeshId>(42U),
                     .transform = xform,
                     .material = caster_mat,
                     .layers = 1U,
                     .shadows = ShadowCasting::ShadowsOnly},
            .group_count = static_cast<std::uint32_t>(omni_desc.groups.size()),
            .cluster_count = static_cast<std::uint32_t>(omni_desc.clusters.size()),
            .index_capacity = static_cast<std::uint32_t>(omni_desc.indices.size()),
            .mesh_max_extent = render::detail::cluster_mesh_max_extent(omni_desc),
        }};
        const render::detail::ClusterShadowCutPlan omni_plan =
            render::detail::plan_cluster_shadow_cuts(plan.passes, inputs, 1.0F, {}, &omni_scene);
        CHECK(omni_plan.cuts.size() == 1U);
        CHECK(omni_plan.cuts[0].pass_ref_count == 6U);
        REQUIRE(omni_plan.assignments.size() == 6U);
        for (std::size_t a = 0; a < 6U; ++a) {
            for (std::size_t b = a + 1U; b < 6U; ++b) {
                CHECK(omni_plan.assignments[a].clip.planes != omni_plan.assignments[b].clip.planes);
            }
        }

        const Image abs_img = render_floor_with_ordinary(*device, omni_scene, wall_v, wall_i,
                                                         nullptr, nullptr, xform, caster_mat);
        const Image ref_img =
            render_floor_with_ordinary(*device, omni_scene, wall_v, wall_i, &small_v, &small_i,
                                       xform, caster_mat, ShadowCasting::ShadowsOnly);
        const Image cl_img = render_floor_with_cluster(
            *device, omni_scene, wall_v, wall_i, omni_cm.value(), xform, caster_mat,
            far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
        CHECK(count_darker_pixels(ref_img, abs_img) > 100U);
        CHECK(cl_img.pixels == ref_img.pixels);
    }

    device->destroy_cluster_mesh(omni_cm.value());
    device->destroy_cluster_mesh(cm.value());
}

TEST_CASE("cluster shadow software streaming feedback union and eviction re-entry") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const TwoLevelCaster caster = make_two_level_caster(0.25F);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    const Mat4 caster_xform = translation_mat(0.0F, 2.0F, 0.0F);
    Material3D caster_mat;
    caster_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};

    const Scene3D dir_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    const Image fine_ref = render_floor_with_ordinary(
        *device, dir_scene, floor_v, floor_i, &caster.vertices, &caster.fine_indices, caster_xform,
        caster_mat, ShadowCasting::ShadowsOnly);
    const Image coarse_ref = render_floor_with_ordinary(
        *device, dir_scene, floor_v, floor_i, &caster.vertices, &caster.coarse_indices,
        caster_xform, caster_mat, ShadowCasting::ShadowsOnly);

    auto cm = device->create_cluster_mesh(caster.desc());
    REQUIRE(cm.ok());

    const Image res1 =
        render_floor_with_cluster(*device, dir_scene, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1.0F), ShadowCasting::On);
    CHECK(res1.pixels == fine_ref.pixels);
    auto fb1 = device->read_cluster_feedback(cm.value());
    REQUIRE(fb1.ok());
    REQUIRE(fb1.value().size() == 2U);
    CHECK((fb1.value()[1] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb1.value()[1] & render::kClusterFeedbackWanted) == 0U);

    const std::array<ClusterIndexRange, 2> evicted_ranges{{
        {.first_index = 0U, .index_count = caster.coarse_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> evicted_resident{{1U, 0U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(cm.value(), {.vertices = caster.vertices,
                                                         .indices = caster.coarse_indices,
                                                         .cluster_ranges = evicted_ranges,
                                                         .group_resident = evicted_resident})
                .ok());
    const Image res2 =
        render_floor_with_cluster(*device, dir_scene, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1.0F), ShadowCasting::On);
    CHECK(res2.pixels == coarse_ref.pixels);
    auto fb2 = device->read_cluster_feedback(cm.value());
    REQUIRE(fb2.ok());
    CHECK((fb2.value()[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb2.value()[1] & render::kClusterFeedbackUsed) == 0U);

    const std::array<ClusterIndexRange, 2> restored_ranges{{
        {.first_index = caster.coarse_first, .index_count = caster.coarse_count},
        {.first_index = caster.fine_first, .index_count = caster.fine_count},
    }};
    const std::array<std::uint8_t, 2> restored_resident{{1U, 1U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(cm.value(), {.vertices = caster.vertices,
                                                         .indices = caster.indices,
                                                         .cluster_ranges = restored_ranges,
                                                         .group_resident = restored_resident})
                .ok());
    const Image res3 =
        render_floor_with_cluster(*device, dir_scene, floor_v, floor_i, cm.value(), caster_xform,
                                  caster_mat, far_culled_view(1.0F), ShadowCasting::On);
    CHECK(res3.pixels == fine_ref.pixels);
    device->destroy_cluster_mesh(cm.value());

    std::vector<Vertex3D> split_v;
    std::vector<std::uint32_t> split_i;
    append_box(split_v, split_i, 0.12F, 0.12F, 0.12F, -5.0F, 0.0F, 0.0F);
    const auto c0_count = static_cast<std::uint32_t>(split_i.size());
    append_box(split_v, split_i, 0.12F, 0.12F, 0.12F, 5.0F, 0.0F, 0.0F);
    const auto c1_count = static_cast<std::uint32_t>(split_i.size()) - c0_count;
    std::vector<Vertex3D> mixed_v = split_v;
    std::vector<std::uint32_t> mixed_i = split_i;
    const auto c2_first = static_cast<std::uint32_t>(mixed_i.size());
    append_box(mixed_v, mixed_i, 0.28F, 0.28F, 0.28F, -5.0F, 0.0F, 0.0F);
    const auto c2_count = static_cast<std::uint32_t>(mixed_i.size()) - c2_first;
    const std::vector<ClusterGroupDesc> split_groups{
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 6.0F,
         .error = render::detail::kClusterRootError,
         .resident = true},
        {.center = {-5.0F, 0.0F, 0.0F}, .radius = 0.5F, .error = 0.05F, .resident = false},
        {.center = {5.0F, 0.0F, 0.0F}, .radius = 0.5F, .error = 0.05F, .resident = false},
    };
    const std::vector<ClusterDesc> split_clusters{
        {.first_index = 0U,
         .index_count = c0_count,
         .center = {-5.0F, 0.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {-5.0F, 0.0F, 0.0F},
         .cone_axis = {0, 1, 0},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = c0_count,
         .index_count = c1_count,
         .center = {5.0F, 0.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {5.0F, 0.0F, 0.0F},
         .cone_axis = {0, 1, 0},
         .cone_cutoff = 1.0F,
         .refined = 2,
         .group = 0},
        {.first_index = 0U,
         .index_count = 0U,
         .center = {-5.0F, 0.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {-5.0F, 0.0F, 0.0F},
         .cone_axis = {0, 1, 0},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
        {.first_index = 0U,
         .index_count = 0U,
         .center = {5.0F, 0.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {5.0F, 0.0F, 0.0F},
         .cone_axis = {0, 1, 0},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 2},
    };
    auto split_cm = device->create_cluster_mesh({.vertices = split_v,
                                                 .indices = split_i,
                                                 .groups = split_groups,
                                                 .clusters = split_clusters});
    REQUIRE(split_cm.ok());
    Scene3D union_scene = make_spot_scene({5.0F, 2.0F, 0.01F}, {5.0F, 0.0F, 0.0F}, 45.0F, 8.0F);
    union_scene.shadows = {.directional_size = 256, .positional_size = 256};
    union_scene.ambient = {0.6F, 0.6F, 0.6F};
    union_scene.camera =
        render::look_at({-5.0F, 2.5F, 0.1F}, {-5.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
    Scene3D cam_only_scene = union_scene;
    cam_only_scene.lights[0].shadow = false;
    ClusterDrawView cam_left;
    cam_left.camera = {-5.0F, 2.0F, 0.0F};
    cam_left.projection = 1.7320508F;
    cam_left.height = 64.0F;
    cam_left.near = 0.05F;
    cam_left.threshold = 1.0F;
    cam_left.scale = 1.0F;
    cam_left.enable_culling = true;

    (void)render_floor_with_cluster(*device, cam_only_scene, floor_v, floor_i, split_cm.value(),
                                    translation_mat(0, 0, 0), caster_mat, cam_left,
                                    ShadowCasting::On);
    auto fb_cam = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_cam.ok());
    REQUIRE(fb_cam.value().size() == 3U);
    CHECK((fb_cam.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb_cam.value()[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_cam.value()[1] & render::kClusterFeedbackUsed) == 0U);
    CHECK(fb_cam.value()[2] == 0U);

    (void)render_floor_with_cluster(*device, union_scene, floor_v, floor_i, split_cm.value(),
                                    translation_mat(0, 0, 0), caster_mat, cam_left,
                                    ShadowCasting::ShadowsOnly);
    auto fb_light = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_light.ok());
    REQUIRE(fb_light.value().size() == 3U);
    CHECK((fb_light.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK(fb_light.value()[1] == 0U);
    CHECK((fb_light.value()[2] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_light.value()[2] & render::kClusterFeedbackUsed) == 0U);

    const Image pre_mixed_img = render_floor_with_cluster(
        *device, union_scene, floor_v, floor_i, split_cm.value(), translation_mat(0, 0, 0),
        caster_mat, cam_left, ShadowCasting::On);
    auto fb_union = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_union.ok());
    REQUIRE(fb_union.value().size() == 3U);
    for (std::size_t g = 0; g < 3U; ++g) {
        CHECK(fb_union.value().at(g) ==
              render::merge_cluster_feedback(fb_cam.value().at(g), fb_light.value().at(g)));
    }

    const std::array<std::uint8_t, 3> half_resident{{1U, 1U, 0U}};
    const std::array<ClusterIndexRange, 4> half_ranges{{
        {.first_index = 0U, .index_count = c0_count},
        {.first_index = c0_count, .index_count = c1_count},
        {.first_index = c2_first, .index_count = c2_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    REQUIRE(device
                ->update_cluster_mesh_pages(split_cm.value(), {.vertices = mixed_v,
                                                               .indices = mixed_i,
                                                               .cluster_ranges = half_ranges,
                                                               .group_resident = half_resident})
                .ok());
    (void)render_floor_with_cluster(*device, cam_only_scene, floor_v, floor_i, split_cm.value(),
                                    translation_mat(0, 0, 0), caster_mat, cam_left,
                                    ShadowCasting::On);
    auto fb_mixed_cam = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_mixed_cam.ok());
    CHECK((fb_mixed_cam.value()[1] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb_mixed_cam.value()[1] & render::kClusterFeedbackWanted) == 0U);
    CHECK(fb_mixed_cam.value()[2] == 0U);

    (void)render_floor_with_cluster(*device, union_scene, floor_v, floor_i, split_cm.value(),
                                    translation_mat(0, 0, 0), caster_mat, cam_left,
                                    ShadowCasting::ShadowsOnly);
    auto fb_mixed_light = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_mixed_light.ok());
    CHECK(fb_mixed_light.value()[1] == 0U);
    CHECK((fb_mixed_light.value()[2] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_mixed_light.value()[2] & render::kClusterFeedbackUsed) == 0U);

    const Image mixed_img = render_floor_with_cluster(*device, union_scene, floor_v, floor_i,
                                                      split_cm.value(), translation_mat(0, 0, 0),
                                                      caster_mat, cam_left, ShadowCasting::On);
    auto fb_mixed = device->read_cluster_feedback(split_cm.value());
    REQUIRE(fb_mixed.ok());
    REQUIRE(fb_mixed.value().size() == 3U);
    for (std::size_t g = 0; g < 3U; ++g) {
        CHECK(fb_mixed.value().at(g) ==
              render::merge_cluster_feedback(fb_mixed_cam.value().at(g),
                                             fb_mixed_light.value().at(g)));
    }
    CHECK(mixed_img.pixels != pre_mixed_img.pixels);
    device->destroy_cluster_mesh(split_cm.value());
}

TEST_CASE("cluster shadow software flags alpha displacement order hzb and fallbacks") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    const Scene3D scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    const Mat4 caster_xform = translation_mat(0.0F, 2.0F, 0.0F);

    std::vector<Vertex3D> slab_v;
    std::vector<std::uint32_t> slab_i;
    append_quad(slab_v, slab_i, {-1.5F, 0.0F, -1.5F}, {1.5F, 0.0F, -1.5F}, {1.5F, 0.0F, 1.5F},
                {-1.5F, 0.0F, 1.5F}, {0.0F, -1.0F, 0.0F});
    const ClusterMeshDesc slab_desc = single_cluster_mesh(slab_v, slab_i, {0, 0, 0}, 2.5F);
    auto slab_cm = device->create_cluster_mesh(slab_desc);
    REQUIRE(slab_cm.ok());

    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Back;
    const Image absent = render_floor_with_ordinary(*device, scene, floor_v, floor_i, nullptr,
                                                    nullptr, caster_xform, mat);

    const Image on_ref = render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v,
                                                    &slab_i, caster_xform, mat, ShadowCasting::On);
    const Image on_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(), caster_xform,
                                  mat, far_culled_view(), ShadowCasting::On);
    CHECK(on_cl.pixels == on_ref.pixels);

    const Image ds_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i, caster_xform,
                                   mat, ShadowCasting::DoubleSided);
    const Image ds_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(), caster_xform,
                                  mat, far_culled_view(), ShadowCasting::DoubleSided);
    CHECK(ds_cl.pixels == ds_ref.pixels);
    CHECK(count_darker_pixels(ds_cl, absent) > 200U);

    Scene3D rev_scene = scene;
    rev_scene.lights[0].shadow_reverse_cull_face = true;
    const Image rev_ref = render_floor_with_ordinary(*device, rev_scene, floor_v, floor_i, &slab_v,
                                                     &slab_i, caster_xform, mat, ShadowCasting::On);
    const Image rev_cl =
        render_floor_with_cluster(*device, rev_scene, floor_v, floor_i, slab_cm.value(),
                                  caster_xform, mat, far_culled_view(), ShadowCasting::On);
    CHECK(rev_cl.pixels == rev_ref.pixels);
    CHECK(count_darker_pixels(rev_cl, absent) > 200U);

    Scene3D masked_scene = scene;
    masked_scene.lights[0].shadow_caster_mask = 2U;
    const Image mask_skip = render_floor_with_cluster(
        *device, masked_scene, floor_v, floor_i, slab_cm.value(), caster_xform, mat,
        far_culled_view(), ShadowCasting::DoubleSided, 1U);
    const Image mask_hit_ref =
        render_floor_with_ordinary(*device, masked_scene, floor_v, floor_i, &slab_v, &slab_i,
                                   caster_xform, mat, ShadowCasting::DoubleSided, 2U);
    const Image mask_hit = render_floor_with_cluster(
        *device, masked_scene, floor_v, floor_i, slab_cm.value(), caster_xform, mat,
        far_culled_view(), ShadowCasting::DoubleSided, 2U);
    const Image mask_absent = render_floor_with_ordinary(*device, masked_scene, floor_v, floor_i,
                                                         nullptr, nullptr, caster_xform, mat);
    CHECK(mask_skip.pixels == mask_absent.pixels);
    CHECK(mask_hit.pixels == mask_hit_ref.pixels);
    CHECK(count_darker_pixels(mask_hit, mask_absent) > 200U);

    render::Image alpha_img{
        .width = 2, .height = 1, .pixels = {255, 255, 255, 0, 255, 255, 255, 255}};
    auto alpha_tex =
        device->create_texture({.width = 2, .height = 1, .filter = render::Filter::Nearest});
    REQUIRE(alpha_tex.ok());
    REQUIRE(device->update_texture(alpha_tex.value(), alpha_img.pixels).ok());
    Material3D scissor_mat = mat;
    scissor_mat.transparency = Transparency::AlphaScissor;
    scissor_mat.alpha_scissor_threshold = 0.5F;
    scissor_mat.albedo_texture = {.texture = alpha_tex.value(), .repeat = false};
    const Image sc_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i, caster_xform,
                                   scissor_mat, ShadowCasting::DoubleSided);
    const Image sc_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(), caster_xform,
                                  scissor_mat, far_culled_view(), ShadowCasting::DoubleSided);
    CHECK(sc_cl.pixels == sc_ref.pixels);
    CHECK(count_darker_pixels(sc_cl, absent) > 50U);
    CHECK(count_darker_pixels(ds_ref, sc_cl) > 50U);

    Material3D hash_mat = mat;
    hash_mat.transparency = Transparency::AlphaHash;
    hash_mat.alpha_hash_scale = 1.0F;
    hash_mat.albedo.at(3) = 0.5F;
    const Image ah_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i, caster_xform,
                                   hash_mat, ShadowCasting::DoubleSided);
    const Image ah_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(), caster_xform,
                                  hash_mat, far_culled_view(), ShadowCasting::DoubleSided);
    CHECK(ah_cl.pixels == ah_ref.pixels);
    device->destroy_texture(alpha_tex.value());

    render::ShaderSource src;
    src.path = "shaders/shadow_disp.hlsl";
    src.type = render::ShaderType::Spatial;
    src.code = R"(
void vertex() {
    VERTEX.x -= 20.0;
}
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto compiled = slash::shader_compiler::compile(src);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    auto disp_shader = device->create_shader(compiled.value());
    REQUIRE(disp_shader.ok());
    Material3D disp_mat;
    disp_mat.shader = disp_shader.value();
    disp_mat.cull = CullMode::Disabled;
    const Mat4 shifted_xform = translation_mat(20.0F, 2.0F, 0.0F);
    const Image disp_expected =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i, caster_xform,
                                   mat, ShadowCasting::DoubleSided);
    const Image disp_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(), shifted_xform,
                                  disp_mat, far_culled_view(), ShadowCasting::ShadowsOnly);
    CHECK(count_darker_pixels(disp_cl, absent) > 200U);
    CHECK(disp_cl.pixels == disp_expected.pixels);
    device->destroy_shader(disp_shader.value());

    const Mat4 reflected_xform = scale_translate_mat(-1.0F, 1.0F, 1.0F, 0.0F, 2.0F, 0.0F);
    const Image refl_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i,
                                   reflected_xform, mat, ShadowCasting::DoubleSided);
    const Image refl_cl = render_floor_with_cluster(*device, scene, floor_v, floor_i,
                                                    slab_cm.value(), reflected_xform, mat,
                                                    far_culled_view(), ShadowCasting::DoubleSided);
    CHECK(refl_cl.pixels == refl_ref.pixels);

    const Mat4 nonuniform_xform = scale_translate_mat(1.5F, 1.0F, 0.75F, 0.0F, 2.0F, 0.0F);
    const Image nu_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &slab_v, &slab_i,
                                   nonuniform_xform, mat, ShadowCasting::DoubleSided);
    const Image nu_cl = render_floor_with_cluster(*device, scene, floor_v, floor_i, slab_cm.value(),
                                                  nonuniform_xform, mat, far_culled_view(),
                                                  ShadowCasting::DoubleSided);
    CHECK(nu_cl.pixels == nu_ref.pixels);

    const TwoLevelCaster two = make_two_level_caster(0.25F);
    auto two_cm = device->create_cluster_mesh(two.desc());
    REQUIRE(two_cm.ok());
    const Image two_fine_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &two.vertices, &two.fine_indices, caster_xform, mat,
        ShadowCasting::ShadowsOnly);
    const Image neg_thresh =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, two_cm.value(), caster_xform,
                                  mat, far_culled_view(-1.0F), ShadowCasting::ShadowsOnly);
    CHECK(neg_thresh.pixels == two_fine_ref.pixels);

    const Mat4 singular_xform = scale_translate_mat(1.0F, 0.0F, 1.0F, 0.0F, 2.0F, 0.0F);
    const Image sing_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &two.vertices, &two.fine_indices, singular_xform, mat,
        ShadowCasting::ShadowsOnly);
    const Image sing_cl =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, two_cm.value(), singular_xform,
                                  mat, far_culled_view(1000.0F), ShadowCasting::ShadowsOnly);
    CHECK(sing_cl.pixels == sing_ref.pixels);

    {
        Scene3D two_light = scene;
        Light3D extra_spot = make_spot_scene({0.0F, 5.0F, 0.1F}, {0.0F, 0.0F, 0.0F}).lights[0];
        two_light.lights.push_back(extra_spot);
        const render::detail::ShadowPlan plan = render::detail::plan_shadows(two_light, 1024);
        const std::vector<render::detail::ClusterShadowCasterInput> inputs{{
            .draw_key = 9U,
            .draw = {.mesh = static_cast<render::MeshId>(9U),
                     .transform = caster_xform,
                     .material = mat,
                     .layers = 1U,
                     .shadows = ShadowCasting::ShadowsOnly},
            .group_count = static_cast<std::uint32_t>(two.groups.size()),
            .cluster_count = static_cast<std::uint32_t>(two.clusters.size()),
            .index_capacity = static_cast<std::uint32_t>(two.indices.size()),
            .mesh_max_extent = render::detail::cluster_mesh_max_extent(two.desc()),
        }};
        const render::detail::ClusterShadowCutBudget tiny{.max_cuts = 1U};
        const render::detail::ClusterShadowCutPlan capped =
            render::detail::plan_cluster_shadow_cuts(plan.passes, inputs, 1.0F, tiny, &two_light);
        CHECK(capped.assignments.size() == plan.passes.size());
        CHECK(capped.rejected_overflow > 0U);
        const bool any_fallback = std::ranges::any_of(capped.cuts, [](const auto& c) {
            return c.allocation.used_fallback && !c.allocation.allocated;
        });
        CHECK(any_fallback);
        const render::detail::ClusterShadowCutBudget zero_cuts{.max_cuts = 0U};
        const render::detail::ClusterShadowCutPlan zero_plan =
            render::detail::plan_cluster_shadow_cuts(plan.passes, inputs, 1.0F, zero_cuts,
                                                     &two_light);
        CHECK(zero_plan.assignments.size() == plan.passes.size());
        CHECK(zero_plan.rejected_overflow == zero_plan.cuts.size());
    }

    {
        std::vector<Vertex3D> hzb_v;
        std::vector<std::uint32_t> hzb_i;
        append_box(hzb_v, hzb_i, 0.25F, 0.25F, 0.25F);
        const auto hzb_coarse_count = static_cast<std::uint32_t>(hzb_i.size());
        const std::vector<std::uint32_t> hzb_coarse_indices(hzb_i.begin(), hzb_i.end());
        append_box(hzb_v, hzb_i, 0.25F, 0.25F, 0.25F);
        append_box(hzb_v, hzb_i, 0.15F, 0.20F, 0.15F, 0.0F, 0.0F, -0.35F);
        append_box(hzb_v, hzb_i, 0.15F, 0.20F, 0.15F, 0.0F, 0.0F, 0.35F);
        const auto hzb_fine_count = static_cast<std::uint32_t>(hzb_i.size()) - hzb_coarse_count;
        const std::vector<ClusterGroupDesc> hzb_groups{
            {.center = {0.0F, 0.0F, 0.0F},
             .radius = 0.65F,
             .error = render::detail::kClusterRootError,
             .resident = true},
            {.center = {0.0F, 0.0F, 0.0F}, .radius = 0.65F, .error = 0.08F, .resident = true},
        };
        const std::vector<ClusterDesc> hzb_clusters{
            {.first_index = 0U,
             .index_count = hzb_coarse_count,
             .center = {0.0F, 0.0F, 0.0F},
             .radius = 0.65F,
             .cone_apex = {0.0F, 0.0F, 0.0F},
             .cone_axis = {0.0F, 1.0F, 0.0F},
             .cone_cutoff = 1.0F,
             .refined = 1,
             .group = 0},
            {.first_index = hzb_coarse_count,
             .index_count = hzb_fine_count,
             .center = {0.0F, 0.0F, 0.0F},
             .radius = 0.65F,
             .cone_apex = {0.0F, 0.0F, 0.0F},
             .cone_axis = {0.0F, 1.0F, 0.0F},
             .cone_cutoff = 1.0F,
             .refined = -1,
             .group = 1},
        };
        const ClusterMeshDesc hzb_desc{
            .vertices = hzb_v, .indices = hzb_i, .groups = hzb_groups, .clusters = hzb_clusters};
        std::vector<Vertex3D> wide_floor_v;
        std::vector<std::uint32_t> wide_floor_i;
        make_floor(wide_floor_v, wide_floor_i, 6.0F);
        std::vector<Vertex3D> wall_v;
        std::vector<std::uint32_t> wall_i;
        append_quad(wall_v, wall_i, {-1.2F, -1.2F, 0.0F}, {1.2F, -1.2F, 0.0F}, {1.2F, 1.2F, 0.0F},
                    {-1.2F, 1.2F, 0.0F}, {0.0F, 0.0F, 1.0F});
        Scene3D hzb_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
        hzb_scene.camera =
            render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        hzb_scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 30.0F);
        hzb_scene.lights[0].direction = {-1.0F, -0.15F, 0.0F};
        hzb_scene.lights[0].up = {0.0F, 1.0F, 0.0F};
        const auto invert_rigid = [](const Mat4& m) {
            const float tx = m[12];
            const float ty = m[13];
            const float tz = m[14];
            return Mat4{m[0],
                        m[4],
                        m[8],
                        0.0F,
                        m[1],
                        m[5],
                        m[9],
                        0.0F,
                        m[2],
                        m[6],
                        m[10],
                        0.0F,
                        -((m[0] * tx) + (m[1] * ty) + (m[2] * tz)),
                        -((m[4] * tx) + (m[5] * ty) + (m[6] * tz)),
                        -((m[8] * tx) + (m[9] * ty) + (m[10] * tz)),
                        1.0F};
        };
        const Mat4 blocker_xf =
            render::multiply(invert_rigid(hzb_scene.camera), translation_mat(0.0F, 0.0F, -4.0F));
        const Mat4 hzb_caster_xf = translation_mat(0.0F, 0.5F, 0.0F);
        Material3D blocker_mat;
        blocker_mat.albedo = {0.2F, 0.4F, 0.7F, 1.0F};
        blocker_mat.cull = CullMode::Disabled;
        const auto run_hzb_scenario = [&](bool culling, ShadowCasting caster_shadow,
                                          bool use_coarse_ord = false) {
            auto hzb_dev = render::create_software_device();
            REQUIRE(hzb_dev != nullptr);
            auto hzb_target = hzb_dev->create_texture({.width = 64,
                                                       .height = 64,
                                                       .filter = render::Filter::Nearest,
                                                       .render_target = true});
            auto hzb_floor = hzb_dev->create_mesh(wide_floor_v, wide_floor_i);
            auto hzb_wall = hzb_dev->create_mesh(wall_v, wall_i);
            auto hzb_cm = hzb_dev->create_cluster_mesh(hzb_desc);
            auto hzb_coarse_m = hzb_dev->create_mesh(hzb_v, hzb_coarse_indices);
            REQUIRE(hzb_target.ok());
            REQUIRE(hzb_floor.ok());
            REQUIRE(hzb_wall.ok());
            REQUIRE(hzb_cm.ok());
            REQUIRE(hzb_coarse_m.ok());
            const ClusterDrawView hzb_view{
                .camera = {0.0F, 6.0F, 6.0F},
                .projection = hzb_scene.projection[5],
                .height = 64.0F,
                .near = 0.1F,
                .threshold = 1.0F,
                .scale = 1.0F,
                .enable_culling = culling,
            };
            std::pair<std::uint64_t, std::uint64_t> last_clusters{};
            for (int f = 0; f < 2; ++f) {
                const render::Stats before = hzb_dev->stats();
                REQUIRE(hzb_dev
                            ->begin_frame(
                                {.target = hzb_target.value(), .clear = {}, .scene = hzb_scene})
                            .ok());
                REQUIRE(hzb_dev
                            ->draw_mesh(hzb_floor.value(), translation_mat(0, 0, 0),
                                        {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}}, 1U,
                                        ShadowCasting::Off)
                            .ok());
                REQUIRE(hzb_dev
                            ->draw_mesh(hzb_wall.value(), blocker_xf, blocker_mat, 1U,
                                        ShadowCasting::Off)
                            .ok());
                if (use_coarse_ord) {
                    REQUIRE(hzb_dev
                                ->draw_mesh(hzb_coarse_m.value(), hzb_caster_xf, mat, 1U,
                                            ShadowCasting::ShadowsOnly)
                                .ok());
                } else {
                    REQUIRE(hzb_dev
                                ->draw_cluster_mesh(hzb_cm.value(), hzb_caster_xf, mat, hzb_view,
                                                    1U, caster_shadow)
                                .ok());
                }
                REQUIRE(hzb_dev->end_frame().ok());
                const render::Stats after = hzb_dev->stats();
                last_clusters = {after.clusters_drawn - before.clusters_drawn,
                                 after.clusters_culled - before.clusters_culled};
            }
            auto img = hzb_dev->read_texture(hzb_target.value());
            REQUIRE(img.ok());
            return std::pair{std::move(img).value(), last_clusters};
        };
        const auto [hzb_on_img, hzb_on_stats] = run_hzb_scenario(true, ShadowCasting::On);
        const auto [ref_on_img, ref_on_stats] = run_hzb_scenario(false, ShadowCasting::On);
        const auto [hzb_off_img, hzb_off_stats] = run_hzb_scenario(true, ShadowCasting::Off);
        const auto [coarse_shadow_img, coarse_stats] =
            run_hzb_scenario(true, ShadowCasting::ShadowsOnly, true);
        (void)ref_on_stats;
        (void)hzb_off_stats;
        (void)coarse_stats;
        CHECK(hzb_on_stats.first == 0U);
        CHECK(hzb_on_stats.second == 1U);
        CHECK(hzb_on_img.pixels == ref_on_img.pixels);
        CHECK(count_darker_pixels(hzb_on_img, hzb_off_img) > 0U);
        CHECK(hzb_on_img.pixels != coarse_shadow_img.pixels);
    }

    {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        auto ord_m = device->create_mesh(slab_v, slab_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        REQUIRE(ord_m.ok());
        const Image ref = [&]() {
            auto t2 = device->create_texture({.width = 64,
                                              .height = 64,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
            auto m_two = device->create_mesh(two.vertices, two.fine_indices);
            REQUIRE(t2.ok());
            REQUIRE(m_two.ok());
            REQUIRE(device->begin_frame({.target = t2.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                    {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                        .ok());
            REQUIRE(device
                        ->draw_mesh(ord_m.value(), translation_mat(-1.0F, 2.5F, 0.0F), mat, 1U,
                                    ShadowCasting::DoubleSided)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(m_two.value(), translation_mat(0.5F, 1.5F, 0.0F), mat, 1U,
                                    ShadowCasting::ShadowsOnly)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(ord_m.value(), translation_mat(1.5F, 2.0F, 0.0F), mat, 1U,
                                    ShadowCasting::DoubleSided)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(t2.value());
            REQUIRE(img.ok());
            device->destroy_mesh(m_two.value());
            device->destroy_texture(t2.value());
            return std::move(img).value();
        }();
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                    .ok());
        REQUIRE(device
                    ->draw_mesh(ord_m.value(), translation_mat(-1.0F, 2.5F, 0.0F), mat, 1U,
                                ShadowCasting::DoubleSided)
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(two_cm.value(), translation_mat(0.5F, 1.5F, 0.0F), mat,
                                        far_culled_view(), 1U, ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device
                    ->draw_mesh(ord_m.value(), translation_mat(1.5F, 2.0F, 0.0F), mat, 1U,
                                ShadowCasting::DoubleSided)
                    .ok());
        REQUIRE(device->end_frame().ok());
        auto got = device->read_texture(target.value());
        REQUIRE(got.ok());
        CHECK(got.value().pixels == ref.pixels);
        device->destroy_mesh(ord_m.value());
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
    }

    device->destroy_cluster_mesh(two_cm.value());
    device->destroy_cluster_mesh(slab_cm.value());
}

TEST_CASE("cluster shadow software retains single triangle across float spacing boundary") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    const auto make_scene = [](float spot_x, float receiver_x, float cam_x) {
        Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera =
            render::look_at({cam_x, 0.989F, 0.0F}, {receiver_x, 0.989F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(40.0F, 1.0F, 0.01F, 1.0F);
        scene.ambient = {0.1F, 0.1F, 0.1F};
        Light3D spot;
        spot.type = LightType::Spot;
        spot.position = {spot_x, 0.0F, 0.0F};
        spot.direction = {1.0F, 0.0F, 0.0F};
        spot.up = {0.0F, 1.0F, 0.0F};
        spot.energy = 1.0F;
        spot.range = 12.0F;
        spot.attenuation = 0.25F;
        spot.spot_angle = 45.0F;
        spot.spot_attenuation = 0.005F;
        spot.shadow = true;
        spot.shadow_bias = 0.0F;
        spot.shadow_normal_bias = 0.0F;
        scene.lights = {spot};
        scene.shadows = {.directional_size = 512,
                         .positional_size = 1024,
                         .positional_quality = render::ShadowQuality::Hard};
        return scene;
    };

    const auto make_receiver = [](float receiver_x, std::vector<Vertex3D>& verts,
                                  std::vector<std::uint32_t>& idx) {
        verts.clear();
        idx.clear();
        append_quad(verts, idx, {receiver_x, 0.97F, -0.015F}, {receiver_x, 0.97F, 0.015F},
                    {receiver_x, 1.00F, 0.015F}, {receiver_x, 1.00F, -0.015F}, {-1.0F, 0.0F, 0.0F});
    };

    const auto make_tri_verts = [](float local_x) {
        return std::vector<Vertex3D>{
            {.position = {local_x, -0.0006F, -0.00072F},
             .normal = {1.0F, 0.0F, 0.0F},
             .uv = {0.0F, 0.0F},
             .rgba = {255, 255, 255, 255}},
            {.position = {local_x, -0.0006F, 0.00072F},
             .normal = {1.0F, 0.0F, 0.0F},
             .uv = {1.0F, 0.0F},
             .rgba = {255, 255, 255, 255}},
            {.position = {local_x, 0.00085F, 0.0F},
             .normal = {1.0F, 0.0F, 0.0F},
             .uv = {0.5F, 1.0F},
             .rgba = {255, 255, 255, 255}},
        };
    };
    const std::vector<std::uint32_t> tri_idx{0U, 1U, 2U};

    const std::vector<Vertex3D> tri_verts = make_tri_verts(0.016F);
    const std::vector<ClusterGroupDesc> tri_groups{{
        .center = {0.016F, 0.0F, 0.0F},
        .radius = 0.001F,
        .error = render::detail::kClusterRootError,
        .resident = true,
    }};
    const std::vector<ClusterDesc> tri_clusters{{
        .first_index = 0U,
        .index_count = 3U,
        .center = {0.016F, 0.0F, 0.0F},
        .radius = 0.001F,
        .cone_apex = {0.016F, 0.0F, 0.0F},
        .cone_axis = {0.0F, 0.0F, -1.0F},
        .cone_cutoff = 1.0F,
        .refined = -1,
        .group = 0,
    }};
    const ClusterMeshDesc tight_desc{
        .vertices = tri_verts, .indices = tri_idx, .groups = tri_groups, .clusters = tri_clusters};
    const ClusterMeshDesc widened_desc{.vertices = tri_verts,
                                       .indices = tri_idx,
                                       .groups = tri_groups,
                                       .clusters = tri_clusters,
                                       .low = {-1.0F, -1.0F, -1.0F},
                                       .high = {1.0F, 1.0F, 1.0F}};

    const Scene3D scene = make_scene(131071.875F, 131072.875F, 131072.8125F);
    const Mat4 model = translation_mat(131071.9921875F, 0.139F, 0.0F);
    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Disabled;
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024, false);
    REQUIRE(plan.passes.size() == 1U);
    const render::detail::MeshDraw draw{.mesh = static_cast<render::MeshId>(1U),
                                        .transform = model,
                                        .material = mat,
                                        .layers = 1U,
                                        .shadows = ShadowCasting::DoubleSided};
    REQUIRE_FALSE(render::detail::shadow_pass_draws(
        plan.passes[0], draw, render::detail::resolve_cluster_mesh_bounds(tight_desc)));
    REQUIRE(render::detail::shadow_pass_draws(
        plan.passes[0], draw, render::detail::resolve_cluster_mesh_bounds(widened_desc)));

    std::vector<Vertex3D> recv_v;
    std::vector<std::uint32_t> recv_i;
    make_receiver(131072.875F, recv_v, recv_i);
    auto tight_cm = device->create_cluster_mesh(tight_desc);
    auto widened_cm = device->create_cluster_mesh(widened_desc);
    REQUIRE(tight_cm.ok());
    REQUIRE(widened_cm.ok());

    const auto render_scene = [&](const Scene3D& sc, const std::vector<Vertex3D>& rv,
                                  const std::vector<std::uint32_t>& ri, ClusterMeshId cm_id,
                                  const std::vector<Vertex3D>* ord_v,
                                  const std::vector<std::uint32_t>* ord_i, const Mat4& xf) {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto recv_m = device->create_mesh(rv, ri);
        REQUIRE(target.ok());
        REQUIRE(recv_m.ok());
        render::MeshId ord_m = render::MeshId::None;
        if (ord_v != nullptr && ord_i != nullptr) {
            auto made = device->create_mesh(*ord_v, *ord_i);
            REQUIRE(made.ok());
            ord_m = made.value();
        }
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = sc}).ok());
        REQUIRE(device
                    ->draw_mesh(recv_m.value(), translation_mat(0, 0, 0),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .cull = CullMode::Disabled},
                                1U, ShadowCasting::Off)
                    .ok());
        if (cm_id != ClusterMeshId::None) {
            REQUIRE(device
                        ->draw_cluster_mesh(cm_id, xf, mat, far_culled_view(1.0F), 1U,
                                            ShadowCasting::DoubleSided)
                        .ok());
        } else if (ord_m != render::MeshId::None) {
            REQUIRE(device->draw_mesh(ord_m, xf, mat, 1U, ShadowCasting::DoubleSided).ok());
        }
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        if (ord_m != render::MeshId::None) {
            device->destroy_mesh(ord_m);
        }
        device->destroy_mesh(recv_m.value());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };

    const Image absent =
        render_scene(scene, recv_v, recv_i, ClusterMeshId::None, nullptr, nullptr, model);
    const Image tight_img =
        render_scene(scene, recv_v, recv_i, tight_cm.value(), nullptr, nullptr, model);
    const Image widened_img =
        render_scene(scene, recv_v, recv_i, widened_cm.value(), nullptr, nullptr, model);
    CHECK(count_darker_pixels(tight_img, absent) > 20U);
    CHECK(tight_img.pixels == widened_img.pixels);

    const Scene3D rebased_scene = make_scene(-0.125F, 0.875F, 0.8125F);
    const std::vector<Vertex3D> rebased_verts = make_tri_verts(0.0F);
    const Mat4 rebased_model = translation_mat(0.015625F, 0.139F, 0.0F);
    const render::detail::ShadowPlan rebased_plan =
        render::detail::plan_shadows(rebased_scene, 1024, false);
    REQUIRE(rebased_plan.passes.size() == 1U);
    REQUIRE(render::detail::shadow_pass_draws(rebased_plan.passes[0],
                                              {.mesh = static_cast<render::MeshId>(2U),
                                               .transform = rebased_model,
                                               .material = mat,
                                               .layers = 1U,
                                               .shadows = ShadowCasting::DoubleSided},
                                              render::detail::mesh_bounds(rebased_verts)));
    std::vector<Vertex3D> rebased_recv_v;
    std::vector<std::uint32_t> rebased_recv_i;
    make_receiver(0.875F, rebased_recv_v, rebased_recv_i);
    const Image rebased_absent = render_scene(rebased_scene, rebased_recv_v, rebased_recv_i,
                                              ClusterMeshId::None, nullptr, nullptr, rebased_model);
    const Image rebased_ref =
        render_scene(rebased_scene, rebased_recv_v, rebased_recv_i, ClusterMeshId::None,
                     &rebased_verts, &tri_idx, rebased_model);
    CHECK(count_darker_pixels(rebased_ref, rebased_absent) > 20U);
    auto wide_ordinary = tri_verts;
    wide_ordinary.push_back(tri_verts.front());
    wide_ordinary.back().position[1] -= 0.04F;
    const Image same_origin =
        render_scene(scene, recv_v, recv_i, ClusterMeshId::None, &wide_ordinary, &tri_idx, model);
    CHECK(std::ranges::equal(tight_img.pixels, same_origin.pixels));
    CHECK(count_darker_pixels(same_origin, absent) > 20U);

    device->destroy_cluster_mesh(widened_cm.value());
    device->destroy_cluster_mesh(tight_cm.value());
}

TEST_CASE("cluster shadow software retains outward cluster under negative shadow bias") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    const auto make_bias_scene = [](float shadow_bias) {
        Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera =
            render::look_at({0.0F, 0.6F, 0.01F}, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 30.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        Light3D sun;
        sun.type = LightType::Directional;
        sun.direction = {0.0F, -1.0F, 0.0F};
        sun.up = {0.0F, 0.0F, -1.0F};
        sun.energy = 3.0F;
        sun.shadow = true;
        sun.shadow_mode = render::DirectionalShadowMode::Virtual;
        sun.shadow_max_distance = 16.0F;
        sun.shadow_pancake_size = 20.0F;
        sun.shadow_bias = shadow_bias;
        sun.shadow_normal_bias = 0.0F;
        scene.lights = {sun};
        scene.shadows = {.directional_size = 1024, .positional_size = 1024};
        return scene;
    };

    const Scene3D neg_scene = make_bias_scene(-0.1F);
    const Scene3D zero_scene = make_bias_scene(0.0F);
    const render::detail::ShadowPlan neg_plan = render::detail::plan_shadows(neg_scene, 1024);
    std::size_t page_index = neg_plan.passes.size();
    double best_dist2 = std::numeric_limits<double>::infinity();
    std::array<double, 16> best_inv{};
    for (std::size_t p = 0; p < neg_plan.passes.size(); ++p) {
        const auto& pass = neg_plan.passes[p];
        if (pass.uniforms.projection[0] < 6.0F) {
            continue;
        }
        const std::array<double, 16> inv = render::detail::inverse_matrix(pass.uniforms.view);
        const double dist2 = (inv[12] * inv[12]) + (inv[14] * inv[14]);
        if (dist2 < best_dist2) {
            best_dist2 = dist2;
            page_index = p;
            best_inv = inv;
        }
    }
    REQUIRE(page_index < neg_plan.passes.size());
    REQUIRE(neg_plan.passes[page_index].uniforms.options[0] == doctest::Approx(-0.028F));

    const auto page_to_world = [&](double vx, double vy, double vz) {
        return Float3{static_cast<float>((best_inv[0] * vx) + (best_inv[4] * vy) +
                                         (best_inv[8] * vz) + best_inv[12]),
                      static_cast<float>((best_inv[1] * vx) + (best_inv[5] * vy) +
                                         (best_inv[9] * vz) + best_inv[13]),
                      static_cast<float>((best_inv[2] * vx) + (best_inv[6] * vy) +
                                         (best_inv[10] * vz) + best_inv[14])};
    };
    const auto add_tri = [&](std::vector<Vertex3D>& verts, std::vector<std::uint32_t>& idx,
                             const Float3& center) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        verts.push_back({.position = {center[0] - 0.0085F, center[1], center[2] - 0.005F},
                         .normal = {0.0F, -1.0F, 0.0F},
                         .uv = {0.0F, 0.0F},
                         .rgba = {255, 255, 255, 255}});
        verts.push_back({.position = {center[0] + 0.0085F, center[1], center[2] - 0.005F},
                         .normal = {0.0F, -1.0F, 0.0F},
                         .uv = {1.0F, 0.0F},
                         .rgba = {255, 255, 255, 255}});
        verts.push_back({.position = {center[0], center[1], center[2] + 0.0095F},
                         .normal = {0.0F, -1.0F, 0.0F},
                         .uv = {0.5F, 1.0F},
                         .rgba = {255, 255, 255, 255}});
        idx.insert(idx.end(), {base, base + 1U, base + 2U});
    };

    const Float3 c0 = page_to_world(0.158, 0.0, -0.2);
    const Float3 c1 = page_to_world(0.0, 0.0, -0.2);
    std::vector<Vertex3D> verts;
    std::vector<std::uint32_t> both_idx;
    add_tri(verts, both_idx, c0);
    add_tri(verts, both_idx, c1);
    const std::vector<std::uint32_t> c1_only_idx{3U, 4U, 5U};
    const std::vector<ClusterGroupDesc> groups{{
        .center = page_to_world(0.079, 0.0, -0.2),
        .radius = 0.1F,
        .error = render::detail::kClusterRootError,
        .resident = true,
    }};
    const std::vector<ClusterDesc> clusters{
        {.first_index = 0U,
         .index_count = 3U,
         .center = c0,
         .radius = 0.01F,
         .cone_apex = c0,
         .cone_axis = {0.0F, -1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 0},
        {.first_index = 3U,
         .index_count = 3U,
         .center = c1,
         .radius = 0.01F,
         .cone_apex = c1,
         .cone_axis = {0.0F, -1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 0},
    };
    const ClusterMeshDesc desc{
        .vertices = verts, .indices = both_idx, .groups = groups, .clusters = clusters};
    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Disabled;
    const Mat4 identity = translation_mat(0.0F, 0.0F, 0.0F);
    const render::detail::ClusterShadowView page_view = render::detail::derive_cluster_shadow_view(
        neg_plan.passes[page_index],
        {.mesh = static_cast<render::MeshId>(1U),
         .transform = identity,
         .material = mat,
         .layers = 1U,
         .shadows = ShadowCasting::DoubleSided},
        1.0F, nullptr, page_index, render::detail::cluster_mesh_max_extent(desc));
    REQUIRE(page_view.clip.enabled);
    bool c0_outside = false;
    for (std::uint32_t pi = 0U; pi < page_view.clip.plane_count; ++pi) {
        const auto& pl = page_view.clip.planes.at(pi);
        const float d0 = (pl[0] * c0[0]) + (pl[1] * c0[1]) + (pl[2] * c0[2]) + pl[3];
        if (d0 < -0.01F) {
            c0_outside = true;
        }
        const float d1 = (pl[0] * c1[0]) + (pl[1] * c1[1]) + (pl[2] * c1[2]) + pl[3];
        CHECK(d1 >= -0.01F);
    }
    REQUIRE(c0_outside);

    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    auto cm = device->create_cluster_mesh(desc);
    REQUIRE(cm.ok());

    const auto render_bias = [&](const Scene3D& sc, ClusterMeshId cm_id,
                                 const std::vector<std::uint32_t>* ord_i) {
        auto target = device->create_texture({.width = 128,
                                              .height = 128,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        render::MeshId ord_m = render::MeshId::None;
        if (ord_i != nullptr) {
            auto made = device->create_mesh(verts, *ord_i);
            REQUIRE(made.ok());
            ord_m = made.value();
        }
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = sc}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), identity, {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}},
                                1U, ShadowCasting::Off)
                    .ok());
        if (cm_id != ClusterMeshId::None) {
            REQUIRE(device
                        ->draw_cluster_mesh(cm_id, identity, mat, far_culled_view(1.0F), 1U,
                                            ShadowCasting::DoubleSided)
                        .ok());
        } else if (ord_m != render::MeshId::None) {
            REQUIRE(device->draw_mesh(ord_m, identity, mat, 1U, ShadowCasting::DoubleSided).ok());
        }
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        if (ord_m != render::MeshId::None) {
            device->destroy_mesh(ord_m);
        }
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };

    const Image neg_cl = render_bias(neg_scene, cm.value(), nullptr);
    const Image neg_ord_both = render_bias(neg_scene, ClusterMeshId::None, &both_idx);
    const Image neg_ord_c1 = render_bias(neg_scene, ClusterMeshId::None, &c1_only_idx);
    const Image zero_cl = render_bias(zero_scene, cm.value(), nullptr);
    const Image zero_ord_both = render_bias(zero_scene, ClusterMeshId::None, &both_idx);
    CHECK(neg_cl.pixels == neg_ord_both.pixels);
    CHECK(count_darker_pixels(neg_cl, neg_ord_c1) > 0U);
    CHECK(zero_cl.pixels == zero_ord_both.pixels);
    CHECK(neg_cl.pixels != zero_cl.pixels);

    device->destroy_cluster_mesh(cm.value());
}

TEST_CASE("cluster shadow software displaced two-level caster selects fine cut and requests page") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const TwoLevelCaster caster = make_two_level_caster(0.25F);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    const Scene3D spot_close =
        make_spot_scene({0.0F, 4.5F, 0.01F}, {0.0F, 0.0F, 0.0F}, 60.0F, 14.0F);
    const Mat4 undisplaced_xf = translation_mat(0.0F, 2.0F, 0.0F);
    const Mat4 shifted_xf = translation_mat(3.0F, 2.0F, 0.0F);

    Material3D ref_mat;
    ref_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    ref_mat.cull = CullMode::Disabled;
    const Image fine_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices,
        undisplaced_xf, ref_mat, ShadowCasting::DoubleSided);
    const Image coarse_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.coarse_indices,
        undisplaced_xf, ref_mat, ShadowCasting::DoubleSided);
    const Image coarse_shifted_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.coarse_indices, shifted_xf,
        ref_mat, ShadowCasting::DoubleSided);
    const Image fine_shifted_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices, shifted_xf,
        ref_mat, ShadowCasting::DoubleSided);
    CHECK(count_darker_pixels(fine_ref, coarse_ref) > 100U);
    CHECK(coarse_shifted_ref.pixels != fine_shifted_ref.pixels);

    render::ShaderSource disp_src;
    disp_src.path = "shaders/shadow_disp_two_level.hlsl";
    disp_src.type = render::ShaderType::Spatial;
    disp_src.code = R"(
void vertex() {
    VERTEX.x -= 3.0;
}
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto disp_compiled = slash::shader_compiler::compile(disp_src);
    REQUIRE_MESSAGE(disp_compiled.ok(), (disp_compiled.ok() ? "" : disp_compiled.error().message));
    auto disp_shader = device->create_shader(disp_compiled.value());
    REQUIRE(disp_shader.ok());
    Material3D disp_mat;
    disp_mat.shader = disp_shader.value();
    disp_mat.cull = CullMode::Disabled;

    render::ShaderSource frag_src;
    frag_src.path = "shaders/shadow_frag_only_two_level.hlsl";
    frag_src.type = render::ShaderType::Spatial;
    frag_src.code = R"(
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto frag_compiled = slash::shader_compiler::compile(frag_src);
    REQUIRE_MESSAGE(frag_compiled.ok(), (frag_compiled.ok() ? "" : frag_compiled.error().message));
    auto frag_shader = device->create_shader(frag_compiled.value());
    REQUIRE(frag_shader.ok());
    Material3D frag_mat;
    frag_mat.shader = frag_shader.value();
    frag_mat.cull = CullMode::Disabled;

    auto cm = device->create_cluster_mesh(caster.desc());
    REQUIRE(cm.ok());
    const Image disp_only =
        render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), shifted_xf,
                                  disp_mat, far_culled_view(80.0F), ShadowCasting::ShadowsOnly);
    const Image disp_on =
        render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), shifted_xf,
                                  disp_mat, far_culled_view(80.0F), ShadowCasting::On);
    const Image shadow_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices,
        undisplaced_xf, ref_mat, ShadowCasting::ShadowsOnly);
    const Image displaced_ref = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices, shifted_xf,
        disp_mat, ShadowCasting::ShadowsOnly);
    const Image displaced_visible = render_floor_with_ordinary(
        *device, spot_close, floor_v, floor_i, &caster.vertices, &caster.fine_indices, shifted_xf,
        disp_mat, ShadowCasting::ShadowsOnly, 1U, 64U, &caster.coarse_indices);
    CHECK(std::ranges::equal(disp_only.pixels, shadow_ref.pixels));
    CHECK(std::ranges::equal(disp_only.pixels, displaced_ref.pixels));
    CHECK_FALSE(std::ranges::equal(disp_on.pixels, shadow_ref.pixels));
    CHECK(std::ranges::equal(disp_on.pixels, displaced_visible.pixels));

    const Image frag_only =
        render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), shifted_xf,
                                  frag_mat, far_culled_view(80.0F), ShadowCasting::ShadowsOnly);
    CHECK(frag_only.pixels == coarse_shifted_ref.pixels);

    const std::array<ClusterIndexRange, 2> evicted_ranges{{
        {.first_index = 0U, .index_count = caster.coarse_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> evicted_resident{{1U, 0U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(cm.value(), {.vertices = caster.vertices,
                                                         .indices = caster.coarse_indices,
                                                         .cluster_ranges = evicted_ranges,
                                                         .group_resident = evicted_resident})
                .ok());
    (void)render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), shifted_xf,
                                    disp_mat, far_culled_view(80.0F), ShadowCasting::ShadowsOnly);
    auto fb_disp = device->read_cluster_feedback(cm.value());
    REQUIRE(fb_disp.ok());
    REQUIRE(fb_disp.value().size() == 2U);
    CHECK((fb_disp.value()[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_disp.value()[1] & render::kClusterFeedbackUsed) == 0U);

    (void)render_floor_with_cluster(*device, spot_close, floor_v, floor_i, cm.value(), shifted_xf,
                                    frag_mat, far_culled_view(80.0F), ShadowCasting::ShadowsOnly);
    auto fb_frag = device->read_cluster_feedback(cm.value());
    REQUIRE(fb_frag.ok());
    REQUIRE(fb_frag.value().size() == 2U);
    CHECK((fb_frag.value()[1] & render::kClusterFeedbackWanted) == 0U);

    device->destroy_cluster_mesh(cm.value());
    device->destroy_shader(frag_shader.value());
    device->destroy_shader(disp_shader.value());
}

TEST_CASE("cluster shadow software ray and SDFGI frames exclude shadow-only camera counters") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);

    std::vector<Vertex3D> quad_v;
    std::vector<std::uint32_t> quad_i;
    append_quad(quad_v, quad_i, {-0.75F, 0.0F, -0.75F}, {0.75F, 0.0F, -0.75F}, {0.75F, 0.0F, 0.75F},
                {-0.75F, 0.0F, 0.75F}, {0.0F, -1.0F, 0.0F});
    const ClusterMeshDesc quad_desc = single_cluster_mesh(quad_v, quad_i, {0.0F, 0.0F, 0.0F}, 1.5F);
    auto quad_cm = device->create_cluster_mesh(quad_desc);
    REQUIRE(quad_cm.ok());

    std::vector<Vertex3D> pair_v;
    std::vector<std::uint32_t> pair_i;
    append_quad(pair_v, pair_i, {-1.4F, 0.0F, -0.4F}, {-0.6F, 0.0F, -0.4F}, {-0.6F, 0.0F, 0.4F},
                {-1.4F, 0.0F, 0.4F}, {0.0F, -1.0F, 0.0F});
    const auto pair_c0_count = static_cast<std::uint32_t>(pair_i.size());
    const std::vector<std::uint32_t> pair_c0_idx(pair_i.begin(), pair_i.end());
    append_quad(pair_v, pair_i, {0.6F, 0.0F, -0.4F}, {1.4F, 0.0F, -0.4F}, {1.4F, 0.0F, 0.4F},
                {0.6F, 0.0F, 0.4F}, {0.0F, -1.0F, 0.0F});
    const auto pair_c1_count = static_cast<std::uint32_t>(pair_i.size()) - pair_c0_count;
    const std::vector<std::uint32_t> pair_c1_idx(
        pair_i.begin() + static_cast<std::ptrdiff_t>(pair_c0_count), pair_i.end());
    const std::vector<ClusterGroupDesc> pair_groups{{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 2.0F,
        .error = render::detail::kClusterRootError,
        .resident = true,
    }};
    const std::vector<ClusterDesc> pair_clusters{
        {.first_index = 0U,
         .index_count = pair_c0_count,
         .center = {-1.0F, 0.0F, 0.0F},
         .radius = 0.6F,
         .cone_apex = {-1.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, -1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 0},
        {.first_index = pair_c0_count,
         .index_count = pair_c1_count,
         .center = {1.0F, 0.0F, 0.0F},
         .radius = 0.6F,
         .cone_apex = {1.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, -1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 0},
    };
    auto pair_cm = device->create_cluster_mesh(
        {.vertices = pair_v, .indices = pair_i, .groups = pair_groups, .clusters = pair_clusters});
    REQUIRE(pair_cm.ok());

    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Disabled;
    const Mat4 caster_xf = translation_mat(0.0F, 2.0F, 0.0F);
    ClusterDrawView split_view;
    split_view.camera = {-1.0F, 6.0F, 0.1F};
    split_view.projection = 1.7320508F;
    split_view.height = 32.0F;
    split_view.near = 0.1F;
    split_view.threshold = 1000.0F;
    split_view.scale = 1.0F;
    split_view.planes[0] = {-1.0F, 0.0F, 0.0F, 0.0F};
    split_view.plane_count = 1U;
    split_view.cull_back_faces = false;
    split_view.enable_culling = true;

    const auto stats_delta = [](const render::Stats& before, const render::Stats& after) {
        return render::Stats{
            .frames = after.frames - before.frames,
            .draws = after.draws - before.draws,
            .triangles = after.triangles - before.triangles,
            .meshes_culled = after.meshes_culled - before.meshes_culled,
            .clusters_drawn = after.clusters_drawn - before.clusters_drawn,
            .clusters_culled = after.clusters_culled - before.clusters_culled,
            .visibility_draws = after.visibility_draws - before.visibility_draws,
            .small_triangle_draws = after.small_triangle_draws - before.small_triangle_draws,
        };
    };
    const auto render_case = [&](const Scene3D& sc, ClusterMeshId cm_id, ShadowCasting sh,
                                 const ClusterDrawView& view, render::Stats* out_delta,
                                 const std::vector<Vertex3D>* ord_v = nullptr,
                                 const std::vector<std::uint32_t>* ord0 = nullptr,
                                 const std::vector<std::uint32_t>* ord1 = nullptr,
                                 ShadowCasting ord0_sh = ShadowCasting::On,
                                 ShadowCasting ord1_sh = ShadowCasting::ShadowsOnly) {
        auto target = device->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        render::MeshId m0 = render::MeshId::None;
        render::MeshId m1 = render::MeshId::None;
        if (ord_v != nullptr && ord0 != nullptr) {
            auto made = device->create_mesh(*ord_v, *ord0);
            REQUIRE(made.ok());
            m0 = made.value();
        }
        if (ord_v != nullptr && ord1 != nullptr) {
            auto made = device->create_mesh(*ord_v, *ord1);
            REQUIRE(made.ok());
            m1 = made.value();
        }
        const render::Stats before = device->stats();
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = sc}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), translation_mat(0, 0, 0),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}}, 1U, ShadowCasting::Off)
                    .ok());
        if (cm_id != ClusterMeshId::None) {
            REQUIRE(device->draw_cluster_mesh(cm_id, caster_xf, mat, view, 1U, sh).ok());
        } else {
            if (m0 != render::MeshId::None) {
                REQUIRE(device->draw_mesh(m0, caster_xf, mat, 1U, ord0_sh).ok());
            }
            if (m1 != render::MeshId::None) {
                REQUIRE(device->draw_mesh(m1, caster_xf, mat, 1U, ord1_sh).ok());
            }
        }
        REQUIRE(device->end_frame().ok());
        const render::Stats after = device->stats();
        if (out_delta != nullptr) {
            *out_delta = stats_delta(before, after);
        }
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        if (m1 != render::MeshId::None) {
            device->destroy_mesh(m1);
        }
        if (m0 != render::MeshId::None) {
            device->destroy_mesh(m0);
        }
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };

    Scene3D sdfgi_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    sdfgi_scene.lights[0].shadow = false;
    sdfgi_scene.sdfgi.enabled = true;
    sdfgi_scene.sdfgi.cascades = 1U;
    sdfgi_scene.sdfgi.min_cell_size = 0.5F;
    sdfgi_scene.sdfgi.ray_count = 4U;

    render::Stats sdfgi_floor_stats{};
    render::Stats sdfgi_only_stats{};
    render::Stats sdfgi_on_stats{};
    render::Stats sdfgi_off_stats{};
    (void)render_case(sdfgi_scene, ClusterMeshId::None, ShadowCasting::Off, split_view,
                      &sdfgi_floor_stats);
    (void)render_case(sdfgi_scene, quad_cm.value(), ShadowCasting::ShadowsOnly,
                      far_culled_view(1.0F), &sdfgi_only_stats);
    CHECK(stats_render_equal(sdfgi_only_stats, sdfgi_floor_stats));
    CHECK(sdfgi_only_stats.clusters_drawn == 0U);
    CHECK(sdfgi_only_stats.clusters_culled == 0U);
    (void)render_case(sdfgi_scene, pair_cm.value(), ShadowCasting::On, split_view, &sdfgi_on_stats);
    (void)render_case(sdfgi_scene, pair_cm.value(), ShadowCasting::Off, split_view,
                      &sdfgi_off_stats);
    CHECK(stats_render_equal(sdfgi_on_stats, sdfgi_off_stats));
    CHECK(sdfgi_on_stats.clusters_drawn == 1U);
    CHECK(sdfgi_on_stats.clusters_culled == 1U);

    Scene3D ray_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    ray_scene.lights[0].shadow = true;
    ray_scene.lights[0].shadow_opacity = 1.0F;
    ray_scene.ray_tracing.shadows = true;
    ray_scene.ray_tracing.shadow_samples = 1U;

    render::Stats ray_floor_stats{};
    render::Stats ray_only_stats{};
    render::Stats ray_on_stats{};
    render::Stats ray_off_stats{};
    const Image ray_floor_img = render_case(ray_scene, ClusterMeshId::None, ShadowCasting::Off,
                                            split_view, &ray_floor_stats);
    const Image ray_only_img = render_case(ray_scene, quad_cm.value(), ShadowCasting::ShadowsOnly,
                                           far_culled_view(1.0F), &ray_only_stats);
    const Image ray_only_ref =
        render_case(ray_scene, ClusterMeshId::None, ShadowCasting::ShadowsOnly, split_view, nullptr,
                    &quad_v, &quad_i, nullptr, ShadowCasting::ShadowsOnly);
    CHECK(stats_render_equal(ray_only_stats, ray_floor_stats));
    CHECK(ray_only_stats.clusters_drawn == 0U);
    CHECK(ray_only_stats.clusters_culled == 0U);
    CHECK(count_darker_pixels(ray_only_img, ray_floor_img) > 0U);
    CHECK(ray_only_img.pixels == ray_only_ref.pixels);

    const Image ray_on_img =
        render_case(ray_scene, pair_cm.value(), ShadowCasting::On, split_view, &ray_on_stats);
    const Image ray_off_img =
        render_case(ray_scene, pair_cm.value(), ShadowCasting::Off, split_view, &ray_off_stats);
    const Image ray_on_ref =
        render_case(ray_scene, ClusterMeshId::None, ShadowCasting::On, split_view, nullptr, &pair_v,
                    &pair_c0_idx, &pair_c1_idx, ShadowCasting::On, ShadowCasting::ShadowsOnly);
    CHECK(stats_render_equal(ray_on_stats, ray_off_stats));
    CHECK(ray_on_stats.clusters_drawn == 1U);
    CHECK(ray_on_stats.clusters_culled == 1U);
    CHECK(count_darker_pixels(ray_on_img, ray_off_img) > 0U);
    CHECK(ray_on_img.pixels == ray_on_ref.pixels);

    device->destroy_cluster_mesh(pair_cm.value());
    device->destroy_cluster_mesh(quad_cm.value());
}

TEST_CASE("cluster shadow software prunes outside casters conservatively and handles sparse mesh") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const TwoLevelCaster caster = make_two_level_caster(0.25F);
    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Disabled;

    auto cm = device->create_cluster_mesh(caster.desc());
    REQUIRE(cm.ok());
    const std::array<ClusterIndexRange, 2> evicted_ranges{{
        {.first_index = 0U, .index_count = caster.coarse_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> evicted_resident{{1U, 0U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(cm.value(), {.vertices = caster.vertices,
                                                         .indices = caster.coarse_indices,
                                                         .cluster_ranges = evicted_ranges,
                                                         .group_resident = evicted_resident})
                .ok());

    Scene3D pos_bias_scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    Scene3D zero_bias_scene = pos_bias_scene;
    zero_bias_scene.lights[0].shadow_bias = 0.0F;
    const Mat4 far_xf = translation_mat(1000.0F, 2.0F, 0.0F);
    const Mat4 near_xf = translation_mat(0.0F, 2.0F, 0.0F);

    (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, cm.value(), far_xf,
                                    mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_far_pos = device->read_cluster_feedback(cm.value());
    REQUIRE(fb_far_pos.ok());
    REQUIRE(fb_far_pos.value().size() == 2U);
    CHECK(fb_far_pos.value()[0] == 0U);
    CHECK(fb_far_pos.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, zero_bias_scene, floor_v, floor_i, cm.value(), far_xf,
                                    mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_far_zero = device->read_cluster_feedback(cm.value());
    REQUIRE(fb_far_zero.ok());
    REQUIRE(fb_far_zero.value().size() == 2U);
    CHECK(fb_far_zero.value()[0] == 0U);
    CHECK(fb_far_zero.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, cm.value(), near_xf,
                                    mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_near = device->read_cluster_feedback(cm.value());
    REQUIRE(fb_near.ok());
    REQUIRE(fb_near.value().size() == 2U);
    CHECK((fb_near.value()[1] & render::kClusterFeedbackWanted) != 0U);
    device->destroy_cluster_mesh(cm.value());

    std::vector<Vertex3D> nr_v;
    std::vector<std::uint32_t> nr_i;
    append_box(nr_v, nr_i, 0.5F, 0.5F, 0.5F, 100.0F, 2.0F, 0.0F);
    const std::vector<ClusterGroupDesc> nr_groups{
        {.center = {100.0F, 2.0F, 0.0F},
         .radius = 1.0F,
         .error = render::detail::kClusterRootError,
         .resident = true},
        {.center = {0.0F, 2.0F, 0.0F}, .radius = 0.5F, .error = 0.25F, .resident = false},
    };
    const std::vector<ClusterDesc> nr_clusters{
        {.first_index = 0U,
         .index_count = static_cast<std::uint32_t>(nr_i.size()),
         .center = {100.0F, 2.0F, 0.0F},
         .radius = 1.0F,
         .cone_apex = {100.0F, 2.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 0U,
         .index_count = 0U,
         .center = {0.0F, 2.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {0.0F, 2.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };
    auto nr_cm = device->create_cluster_mesh(
        {.vertices = nr_v, .indices = nr_i, .groups = nr_groups, .clusters = nr_clusters});
    REQUIRE(nr_cm.ok());
    (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, nr_cm.value(),
                                    translation_mat(0, 0, 0), mat, far_culled_view(1.0F),
                                    ShadowCasting::ShadowsOnly);
    auto fb_nr_pos = device->read_cluster_feedback(nr_cm.value());
    REQUIRE(fb_nr_pos.ok());
    REQUIRE(fb_nr_pos.value().size() == 2U);
    CHECK((fb_nr_pos.value()[1] & render::kClusterFeedbackWanted) != 0U);
    (void)render_floor_with_cluster(*device, zero_bias_scene, floor_v, floor_i, nr_cm.value(),
                                    translation_mat(0, 0, 0), mat, far_culled_view(1.0F),
                                    ShadowCasting::ShadowsOnly);
    auto fb_nr_zero = device->read_cluster_feedback(nr_cm.value());
    REQUIRE(fb_nr_zero.ok());
    REQUIRE(fb_nr_zero.value().size() == 2U);
    CHECK((fb_nr_zero.value()[1] & render::kClusterFeedbackWanted) != 0U);
    device->destroy_cluster_mesh(nr_cm.value());

    constexpr std::uint32_t kSparseIdx0 = 100U;
    constexpr std::uint32_t kSparseIdx1 = 356U;
    constexpr std::uint32_t kSparseIdx2 = 612U;
    constexpr std::uint32_t kSparseIdx3 = 868U;
    std::vector<Vertex3D> sparse_v(4096U);
    sparse_v[kSparseIdx0] = {.position = {-1.0F, 0.0F, -0.8F},
                             .normal = {0.0F, -1.0F, 0.0F},
                             .uv = {0.0F, 0.0F},
                             .rgba = {255, 255, 255, 255}};
    sparse_v[kSparseIdx1] = {.position = {0.0F, 0.0F, -0.8F},
                             .normal = {0.0F, -1.0F, 0.0F},
                             .uv = {1.0F, 0.0F},
                             .rgba = {255, 255, 255, 255}};
    sparse_v[kSparseIdx2] = {.position = {0.0F, 0.0F, 0.8F},
                             .normal = {0.0F, -1.0F, 0.0F},
                             .uv = {1.0F, 1.0F},
                             .rgba = {255, 255, 255, 255}};
    sparse_v[kSparseIdx3] = {.position = {-1.0F, 0.0F, 0.8F},
                             .normal = {0.0F, -1.0F, 0.0F},
                             .uv = {0.0F, 1.0F},
                             .rgba = {255, 255, 255, 255}};
    const std::vector<std::uint32_t> sparse_i{kSparseIdx0, kSparseIdx1, kSparseIdx2,
                                              kSparseIdx0, kSparseIdx2, kSparseIdx3};
    const std::vector<Vertex3D> compact_v{sparse_v[kSparseIdx0], sparse_v[kSparseIdx1],
                                          sparse_v[kSparseIdx2], sparse_v[kSparseIdx3]};
    const std::vector<std::uint32_t> compact_i{0U, 1U, 2U, 0U, 2U, 3U};
    const std::vector<Vertex3D> dense_v{
        {.position = {0.0F, 0.0F, -0.8F},
         .normal = {0.0F, -1.0F, 0.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {1.0F, 0.0F, -0.8F},
         .normal = {0.0F, -1.0F, 0.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {1.0F, 0.0F, 0.8F},
         .normal = {0.0F, -1.0F, 0.0F},
         .uv = {1.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {0.0F, 0.0F, 0.8F},
         .normal = {0.0F, -1.0F, 0.0F},
         .uv = {0.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> dense_i{0U, 1U, 2U, 0U, 2U, 3U};
    const std::vector<ClusterGroupDesc> sparse_groups{{
        .center = {-0.5F, 0.0F, 0.0F},
        .radius = 2.0F,
        .error = render::detail::kClusterRootError,
        .resident = true,
    }};
    const std::vector<ClusterDesc> sparse_clusters{{
        .first_index = 0U,
        .index_count = static_cast<std::uint32_t>(sparse_i.size()),
        .center = {-0.5F, 0.0F, 0.0F},
        .radius = 2.0F,
        .cone_apex = {-0.5F, 0.0F, 0.0F},
        .cone_axis = {0.0F, -1.0F, 0.0F},
        .cone_cutoff = 1.0F,
        .refined = -1,
        .group = 0,
    }};
    auto sparse_cm = device->create_cluster_mesh({.vertices = sparse_v,
                                                  .indices = sparse_i,
                                                  .groups = sparse_groups,
                                                  .clusters = sparse_clusters});
    REQUIRE(sparse_cm.ok());
    const Image sparse_absent = render_floor_with_ordinary(*device, pos_bias_scene, floor_v,
                                                           floor_i, nullptr, nullptr, near_xf, mat);
    const Image sparse_ref =
        render_floor_with_ordinary(*device, pos_bias_scene, floor_v, floor_i, &compact_v,
                                   &compact_i, near_xf, mat, ShadowCasting::ShadowsOnly);
    const Image sparse_cl =
        render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, sparse_cm.value(),
                                  near_xf, mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    CHECK(count_darker_pixels(sparse_cl, sparse_absent) > 50U);
    CHECK(sparse_cl.pixels == sparse_ref.pixels);

    auto compact_m = device->create_mesh(compact_v, compact_i);
    auto dense_m = device->create_mesh(dense_v, dense_i);
    REQUIRE(compact_m.ok());
    REQUIRE(dense_m.ok());
    const Mat4 alt_xf0 = translation_mat(-1.2F, 2.0F, 0.0F);
    const Mat4 alt_xf1 = translation_mat(-1.0F, 2.0F, 0.0F);
    const Mat4 alt_xf2 = translation_mat(1.2F, 2.0F, 0.0F);
    const Mat4 alt_xf3 = translation_mat(1.4F, 2.0F, 0.0F);
    const auto render_alternating = [&](bool use_sparse_cluster, bool include_sparse) -> Image {
        auto target = device->create_texture({.width = 64U,
                                              .height = 64U,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        Material3D floor_mat;
        floor_mat.albedo = {0.85F, 0.85F, 0.85F, 1.0F};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = pos_bias_scene})
                .ok());
        REQUIRE(device->draw_mesh(floor_m.value(), translation_mat(0, 0, 0), floor_mat).ok());
        if (include_sparse) {
            if (use_sparse_cluster) {
                REQUIRE(device
                            ->draw_cluster_mesh(sparse_cm.value(), alt_xf0, mat,
                                                far_culled_view(1.0F), 1U,
                                                ShadowCasting::ShadowsOnly)
                            .ok());
            } else {
                REQUIRE(
                    device
                        ->draw_mesh(compact_m.value(), alt_xf0, mat, 1U, ShadowCasting::ShadowsOnly)
                        .ok());
            }
        }
        REQUIRE(
            device->draw_mesh(dense_m.value(), alt_xf1, mat, 1U, ShadowCasting::ShadowsOnly).ok());
        if (include_sparse) {
            if (use_sparse_cluster) {
                REQUIRE(device
                            ->draw_cluster_mesh(sparse_cm.value(), alt_xf2, mat,
                                                far_culled_view(1.0F), 1U,
                                                ShadowCasting::ShadowsOnly)
                            .ok());
            } else {
                REQUIRE(
                    device
                        ->draw_mesh(compact_m.value(), alt_xf2, mat, 1U, ShadowCasting::ShadowsOnly)
                        .ok());
            }
        }
        REQUIRE(
            device->draw_mesh(dense_m.value(), alt_xf3, mat, 1U, ShadowCasting::ShadowsOnly).ok());
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };
    const Image alt_mixed = render_alternating(true, true);
    const Image alt_ref = render_alternating(false, true);
    const Image alt_dense_only = render_alternating(false, false);
    CHECK(count_darker_pixels(alt_mixed, sparse_absent) > 50U);
    CHECK(count_darker_pixels(alt_mixed, alt_dense_only) > 50U);
    CHECK(alt_mixed.pixels == alt_ref.pixels);
    device->destroy_mesh(dense_m.value());
    device->destroy_mesh(compact_m.value());
    device->destroy_cluster_mesh(sparse_cm.value());
}

TEST_CASE("cluster shadow software retains near-affine fragment-only large-origin caster") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({131072.8125F, 0.989F, 0.0F}, {131072.875F, 0.989F, 0.0F},
                                   {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(40.0F, 1.0F, 0.01F, 1.0F);
    scene.ambient = {0.1F, 0.1F, 0.1F};
    Light3D spot;
    spot.type = LightType::Spot;
    spot.position = {131071.875F, 0.0F, 0.0F};
    spot.direction = {1.0F, 0.0F, 0.0F};
    spot.up = {0.0F, 1.0F, 0.0F};
    spot.energy = 1.0F;
    spot.range = 12.0F;
    spot.attenuation = 0.25F;
    spot.spot_angle = 45.0F;
    spot.spot_attenuation = 0.005F;
    spot.shadow = true;
    spot.shadow_bias = 0.0F;
    spot.shadow_normal_bias = 0.0F;
    scene.lights = {spot};
    scene.shadows = {.directional_size = 512,
                     .positional_size = 1024,
                     .positional_quality = render::ShadowQuality::Hard};

    std::vector<Vertex3D> recv_v;
    std::vector<std::uint32_t> recv_i;
    append_quad(recv_v, recv_i, {131072.875F, 0.97F, -0.015F}, {131072.875F, 0.97F, 0.015F},
                {131072.875F, 1.00F, 0.015F}, {131072.875F, 1.00F, -0.015F}, {-1.0F, 0.0F, 0.0F});

    const std::vector<Vertex3D> tri_verts{
        {.position = {0.016F, -0.0006F, -0.00072F},
         .normal = {1.0F, 0.0F, 0.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {0.016F, -0.0006F, 0.00072F},
         .normal = {1.0F, 0.0F, 0.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {0.016F, 0.00085F, 0.0F},
         .normal = {1.0F, 0.0F, 0.0F},
         .uv = {0.5F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> tri_idx{0U, 1U, 2U};
    const std::vector<ClusterGroupDesc> tri_groups{{
        .center = {0.016F, 0.0F, 0.0F},
        .radius = 0.001F,
        .error = render::detail::kClusterRootError,
        .resident = true,
    }};
    const std::vector<ClusterDesc> tri_clusters{{
        .first_index = 0U,
        .index_count = 3U,
        .center = {0.016F, 0.0F, 0.0F},
        .radius = 0.001F,
        .cone_apex = {0.016F, 0.0F, 0.0F},
        .cone_axis = {0.0F, 0.0F, -1.0F},
        .cone_cutoff = 1.0F,
        .refined = -1,
        .group = 0,
    }};
    const ClusterMeshDesc tight_desc{
        .vertices = tri_verts, .indices = tri_idx, .groups = tri_groups, .clusters = tri_clusters};

    render::ShaderSource frag_src;
    frag_src.path = "shaders/shadow_frag_only_large_origin.hlsl";
    frag_src.type = render::ShaderType::Spatial;
    frag_src.code = R"(
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto frag_compiled = slash::shader_compiler::compile(frag_src);
    REQUIRE_MESSAGE(frag_compiled.ok(), (frag_compiled.ok() ? "" : frag_compiled.error().message));
    auto frag_shader = device->create_shader(frag_compiled.value());
    REQUIRE(frag_shader.ok());
    Material3D frag_mat;
    frag_mat.shader = frag_shader.value();
    frag_mat.cull = CullMode::Disabled;

    const Mat4 model_w1 = translation_mat(131071.9921875F, 0.139F, 0.0F);
    Mat4 model_perturbed = model_w1;
    model_perturbed[15] = std::nextafter(1.0F, 2.0F);
    REQUIRE(model_perturbed[15] > 1.0F);

    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024, false);
    REQUIRE(plan.passes.size() == 1U);
    const render::detail::Bounds tight_bounds =
        render::detail::resolve_cluster_mesh_bounds(tight_desc);
    REQUIRE_FALSE(render::detail::shadow_pass_draws(plan.passes[0],
                                                    {.mesh = static_cast<render::MeshId>(1U),
                                                     .transform = model_w1,
                                                     .material = frag_mat,
                                                     .layers = 1U,
                                                     .shadows = ShadowCasting::ShadowsOnly},
                                                    tight_bounds));
    REQUIRE_FALSE(render::detail::shadow_pass_draws(plan.passes[0],
                                                    {.mesh = static_cast<render::MeshId>(2U),
                                                     .transform = model_perturbed,
                                                     .material = frag_mat,
                                                     .layers = 1U,
                                                     .shadows = ShadowCasting::ShadowsOnly},
                                                    tight_bounds));

    auto tight_cm = device->create_cluster_mesh(tight_desc);
    REQUIRE(tight_cm.ok());

    const auto render_scene = [&](ClusterMeshId cm_id, const Mat4& xf, ShadowCasting shadows) {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto recv_m = device->create_mesh(recv_v, recv_i);
        REQUIRE(target.ok());
        REQUIRE(recv_m.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_mesh(recv_m.value(), translation_mat(0.0F, 0.0F, 0.0F),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .cull = CullMode::Disabled},
                                1U, ShadowCasting::Off)
                    .ok());
        if (cm_id != ClusterMeshId::None) {
            REQUIRE(
                device->draw_cluster_mesh(cm_id, xf, frag_mat, far_culled_view(1.0F), 1U, shadows)
                    .ok());
        }
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        device->destroy_mesh(recv_m.value());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };

    const Image absent = render_scene(ClusterMeshId::None, model_w1, ShadowCasting::Off);
    const Image perturbed_img =
        render_scene(tight_cm.value(), model_perturbed, ShadowCasting::ShadowsOnly);
    auto fb_perturbed = device->read_cluster_feedback(tight_cm.value());
    REQUIRE(fb_perturbed.ok());
    REQUIRE(fb_perturbed.value().size() == 1U);

    const Image w1_img = render_scene(tight_cm.value(), model_w1, ShadowCasting::ShadowsOnly);
    auto fb_w1 = device->read_cluster_feedback(tight_cm.value());
    REQUIRE(fb_w1.ok());
    REQUIRE(fb_w1.value().size() == 1U);

    const Image off_img = render_scene(tight_cm.value(), model_perturbed, ShadowCasting::Off);

    CHECK(std::ranges::equal(off_img.pixels, absent.pixels));
    CHECK(count_darker_pixels(w1_img, off_img) > 20U);
    CHECK(count_darker_pixels(perturbed_img, off_img) > 20U);
    CHECK(std::ranges::equal(perturbed_img.pixels, w1_img.pixels));
    CHECK((fb_w1.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb_w1.value()[0] & render::kClusterFeedbackWanted) == 0U);
    CHECK((fb_perturbed.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb_perturbed.value()[0] & render::kClusterFeedbackWanted) == 0U);

    device->destroy_cluster_mesh(tight_cm.value());
    device->destroy_shader(frag_shader.value());
}

TEST_CASE("cluster shadow software refines zero-error center fan under vertex displacement") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    const std::vector<Vertex3D> verts{
        {.position = {-1.0F, 0.0F, -1.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {1.0F, 0.0F, -1.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {1.0F, 0.0F, 1.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .uv = {1.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {-1.0F, 0.0F, 1.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .uv = {0.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {0.0F, 0.0F, 0.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .uv = {0.5F, 0.5F},
         .rgba = {255, 255, 255, 255}},
    };
    std::vector<Vertex3D> fine_disp_ref_verts = verts;
    fine_disp_ref_verts.push_back({.position = {2.0F, 0.0F, 0.0F},
                                   .normal = {0.0F, 1.0F, 0.0F},
                                   .uv = {1.0F, 0.5F},
                                   .rgba = {255, 255, 255, 255}});
    std::vector<Vertex3D> displaced_verts = verts;
    displaced_verts[4].position = {2.0F, 0.0F, 0.0F};

    const std::vector<std::uint32_t> coarse_indices{0U, 2U, 1U, 0U, 3U, 2U};
    const std::vector<std::uint32_t> fine_indices{0U, 4U, 1U, 1U, 4U, 2U, 2U, 4U, 3U, 3U, 4U, 0U};
    std::vector<std::uint32_t> combined_indices = coarse_indices;
    combined_indices.insert(combined_indices.end(), fine_indices.begin(), fine_indices.end());
    const auto coarse_count = static_cast<std::uint32_t>(coarse_indices.size());
    const auto fine_count = static_cast<std::uint32_t>(fine_indices.size());

    const std::vector<ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 1.5F,
         .error = render::detail::kClusterRootError,
         .resident = true},
        {.center = {0.0F, 0.0F, 0.0F}, .radius = 1.5F, .error = 0.0F, .resident = true},
    };
    const std::vector<ClusterDesc> clusters{
        {.first_index = 0U,
         .index_count = coarse_count,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 1.5F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = coarse_count,
         .index_count = fine_count,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 1.5F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };

    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    Scene3D scene = make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    scene.projection = render::perspective(48.0F, 1.0F, 0.1F, 30.0F);
    scene.shadows.directional_quality = render::ShadowQuality::Hard;
    scene.lights[0].shadow_bias = 0.01F;
    const Mat4 caster_xform = translation_mat(0.0F, 2.0F, 0.0F);
    const Mat4 singular_far_xform = scale_translate_mat(1.0F, 0.0F, 1.0F, 20.0F, 2.0F, 0.0F);

    Material3D ref_mat;
    ref_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    ref_mat.cull = CullMode::Disabled;

    render::ShaderSource disp_src;
    disp_src.path = "shaders/shadow_disp_zero_error_fan.hlsl";
    disp_src.type = render::ShaderType::Spatial;
    disp_src.code = R"(
void vertex() {
    VERTEX.x += 2.0 * (1.0 - VERTEX.x * VERTEX.x);
}
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto disp_compiled = slash::shader_compiler::compile(disp_src);
    REQUIRE_MESSAGE(disp_compiled.ok(), (disp_compiled.ok() ? "" : disp_compiled.error().message));
    auto disp_shader = device->create_shader(disp_compiled.value());
    REQUIRE(disp_shader.ok());
    Material3D disp_mat;
    disp_mat.shader = disp_shader.value();
    disp_mat.cull = CullMode::Disabled;

    render::ShaderSource frag_src;
    frag_src.path = "shaders/shadow_frag_only_zero_error_fan.hlsl";
    frag_src.type = render::ShaderType::Spatial;
    frag_src.code = R"(
void fragment() {
    ALBEDO = float3(0.8, 0.2, 0.2);
}
)";
    auto frag_compiled = slash::shader_compiler::compile(frag_src);
    REQUIRE_MESSAGE(frag_compiled.ok(), (frag_compiled.ok() ? "" : frag_compiled.error().message));
    auto frag_shader = device->create_shader(frag_compiled.value());
    REQUIRE(frag_shader.ok());
    Material3D frag_mat;
    frag_mat.shader = frag_shader.value();
    frag_mat.cull = CullMode::Disabled;

    const Image absent = render_floor_with_ordinary(*device, scene, floor_v, floor_i, nullptr,
                                                    nullptr, caster_xform, ref_mat);
    const Image fine_disp_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &fine_disp_ref_verts, &fine_indices, caster_xform,
        disp_mat, ShadowCasting::ShadowsOnly);
    const Image fine_displaced_geom_ref = render_floor_with_ordinary(
        *device, scene, floor_v, floor_i, &displaced_verts, &fine_indices, caster_xform, ref_mat,
        ShadowCasting::ShadowsOnly);
    const Image coarse_disp_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &verts, &coarse_indices,
                                   caster_xform, disp_mat, ShadowCasting::ShadowsOnly);
    const Image coarse_plain_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &verts, &coarse_indices,
                                   caster_xform, ref_mat, ShadowCasting::ShadowsOnly);
    const Image fine_plain_ref =
        render_floor_with_ordinary(*device, scene, floor_v, floor_i, &verts, &fine_indices,
                                   caster_xform, ref_mat, ShadowCasting::ShadowsOnly);

    CHECK(std::ranges::equal(fine_disp_ref.pixels, fine_displaced_geom_ref.pixels));
    CHECK(std::ranges::equal(coarse_disp_ref.pixels, coarse_plain_ref.pixels));
    CHECK(std::ranges::equal(fine_plain_ref.pixels, coarse_plain_ref.pixels));
    CHECK(count_darker_pixels(coarse_disp_ref, absent) > 100U);
    CHECK(count_darker_pixels(fine_disp_ref, coarse_disp_ref) > 40U);

    auto fan_cm = device->create_cluster_mesh(
        {.vertices = verts, .indices = combined_indices, .groups = groups, .clusters = clusters});
    REQUIRE(fan_cm.ok());

    const ClusterDrawView cam_view{
        .camera = {0.0F, 4.0F, 0.1F},
        .projection = scene.projection[5],
        .height = 64.0F,
        .near = 0.1F,
        .threshold = 1.0F,
        .scale = 1.0F,
        .enable_culling = true,
    };

    const Image disp_res_img =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                  disp_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_disp_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_disp_res.ok());
    REQUIRE(fb_disp_res.value().size() == 2U);
    CHECK(std::ranges::equal(disp_res_img.pixels, fine_disp_ref.pixels));
    CHECK(std::ranges::equal(disp_res_img.pixels, fine_displaced_geom_ref.pixels));
    CHECK_FALSE(std::ranges::equal(disp_res_img.pixels, coarse_disp_ref.pixels));
    CHECK((fb_disp_res.value()[1] & render::kClusterFeedbackUsed) != 0U);
    CHECK((fb_disp_res.value()[1] & render::kClusterFeedbackWanted) == 0U);

    {
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        auto floor_m = device->create_mesh(floor_v, floor_i);
        REQUIRE(target.ok());
        REQUIRE(floor_m.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_mesh(floor_m.value(), translation_mat(0.0F, 0.0F, 0.0F),
                                {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}})
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(fan_cm.value(), singular_far_xform, ref_mat,
                                        far_culled_view(1.0F), 1U, ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(fan_cm.value(), caster_xform, disp_mat,
                                        far_culled_view(1.0F), 1U, ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device->end_frame().ok());
        auto coexist_img = device->read_texture(target.value());
        REQUIRE(coexist_img.ok());
        CHECK(std::ranges::equal(coexist_img.value().pixels, fine_disp_ref.pixels));
        device->destroy_mesh(floor_m.value());
        device->destroy_texture(target.value());
    }

    const Image ord_res_img =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                  ref_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_ord_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_res.ok());
    REQUIRE(fb_ord_res.value().size() == 2U);
    CHECK(std::ranges::equal(ord_res_img.pixels, coarse_plain_ref.pixels));
    CHECK(fb_ord_res.value()[1] == 0U);

    const Image ord_fb_res_img =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                  ref_mat, far_culled_view(-1.0F), ShadowCasting::ShadowsOnly);
    auto fb_ord_fb_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_fb_res.ok());
    REQUIRE(fb_ord_fb_res.value().size() == 2U);
    CHECK(std::ranges::equal(ord_fb_res_img.pixels, coarse_plain_ref.pixels));
    CHECK(fb_ord_fb_res.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(),
                                    singular_far_xform, ref_mat, far_culled_view(1.0F),
                                    ShadowCasting::ShadowsOnly);
    auto fb_ord_sing_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_sing_res.ok());
    REQUIRE(fb_ord_sing_res.value().size() == 2U);
    CHECK(fb_ord_sing_res.value()[1] == 0U);

    const Image frag_res_img =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                  frag_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_frag_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_frag_res.ok());
    REQUIRE(fb_frag_res.value().size() == 2U);
    CHECK(std::ranges::equal(frag_res_img.pixels, coarse_plain_ref.pixels));
    CHECK(fb_frag_res.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                    ref_mat, cam_view, ShadowCasting::Off);
    auto fb_cam_res = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_cam_res.ok());
    REQUIRE(fb_cam_res.value().size() == 2U);
    CHECK((fb_cam_res.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK(fb_cam_res.value()[1] == 0U);

    const std::array<ClusterIndexRange, 2> evicted_ranges{{
        {.first_index = 0U, .index_count = coarse_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> evicted_resident{{1U, 0U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(fan_cm.value(), {.vertices = verts,
                                                             .indices = coarse_indices,
                                                             .cluster_ranges = evicted_ranges,
                                                             .group_resident = evicted_resident})
                .ok());

    const Image disp_ev_img =
        render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                  disp_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_disp_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_disp_ev.ok());
    REQUIRE(fb_disp_ev.value().size() == 2U);
    CHECK(std::ranges::equal(disp_ev_img.pixels, coarse_disp_ref.pixels));
    CHECK((fb_disp_ev.value()[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_disp_ev.value()[1] & render::kClusterFeedbackUsed) == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                    ref_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_ord_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_ev.ok());
    REQUIRE(fb_ord_ev.value().size() == 2U);
    CHECK(fb_ord_ev.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                    ref_mat, far_culled_view(-1.0F), ShadowCasting::ShadowsOnly);
    auto fb_ord_fb_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_fb_ev.ok());
    REQUIRE(fb_ord_fb_ev.value().size() == 2U);
    CHECK(fb_ord_fb_ev.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(),
                                    singular_far_xform, ref_mat, far_culled_view(1.0F),
                                    ShadowCasting::ShadowsOnly);
    auto fb_ord_sing_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_ord_sing_ev.ok());
    REQUIRE(fb_ord_sing_ev.value().size() == 2U);
    CHECK(fb_ord_sing_ev.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                    frag_mat, far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
    auto fb_frag_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_frag_ev.ok());
    REQUIRE(fb_frag_ev.value().size() == 2U);
    CHECK(fb_frag_ev.value()[1] == 0U);

    (void)render_floor_with_cluster(*device, scene, floor_v, floor_i, fan_cm.value(), caster_xform,
                                    ref_mat, cam_view, ShadowCasting::Off);
    auto fb_cam_ev = device->read_cluster_feedback(fan_cm.value());
    REQUIRE(fb_cam_ev.ok());
    REQUIRE(fb_cam_ev.value().size() == 2U);
    CHECK((fb_cam_ev.value()[0] & render::kClusterFeedbackUsed) != 0U);
    CHECK(fb_cam_ev.value()[1] == 0U);

    device->destroy_cluster_mesh(fan_cm.value());
    device->destroy_shader(frag_shader.value());
    device->destroy_shader(disp_shader.value());
}

TEST_CASE("cluster shadow software clips explicit wide bounds before and after page update") {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    std::vector<Vertex3D> floor_v;
    std::vector<std::uint32_t> floor_i;
    make_floor(floor_v, floor_i, 4.0F);
    Material3D mat;
    mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
    mat.cull = CullMode::Disabled;

    const Scene3D pos_bias_scene =
        make_directional_scene(render::DirectionalShadowMode::Virtual, 16.0F);
    Scene3D zero_bias_scene = pos_bias_scene;
    zero_bias_scene.lights[0].shadow_bias = 0.0F;
    const Mat4 far_xf = translation_mat(1000.0F, 2.0F, 0.0F);
    const Mat4 near_xf = translation_mat(0.0F, 2.0F, 0.0F);

    TwoLevelCaster far_caster = make_two_level_caster(0.25F);
    far_caster.groups[1].resident = false;
    far_caster.clusters[1].first_index = 0U;
    far_caster.clusters[1].index_count = 0U;
    const ClusterMeshDesc far_desc{
        .vertices = far_caster.vertices,
        .indices = far_caster.coarse_indices,
        .groups = far_caster.groups,
        .clusters = far_caster.clusters,
        .low = {-4.0F, -4.0F, -4.0F},
        .high = {4.0F, 4.0F, 4.0F},
    };
    REQUIRE(render::detail::cluster_mesh_max_extent(far_desc) == doctest::Approx(2.0));

    auto far_cm = device->create_cluster_mesh(far_desc);
    REQUIRE(far_cm.ok());
    const auto check_far_controls = [&]() {
        (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, far_cm.value(),
                                        far_xf, mat, far_culled_view(1.0F),
                                        ShadowCasting::ShadowsOnly);
        auto fb_far_pos = device->read_cluster_feedback(far_cm.value());
        REQUIRE(fb_far_pos.ok());
        REQUIRE(fb_far_pos.value().size() == 2U);
        CHECK(fb_far_pos.value()[0] == 0U);
        CHECK(fb_far_pos.value()[1] == 0U);

        (void)render_floor_with_cluster(*device, zero_bias_scene, floor_v, floor_i, far_cm.value(),
                                        far_xf, mat, far_culled_view(1.0F),
                                        ShadowCasting::ShadowsOnly);
        auto fb_far_zero = device->read_cluster_feedback(far_cm.value());
        REQUIRE(fb_far_zero.ok());
        REQUIRE(fb_far_zero.value().size() == 2U);
        CHECK(fb_far_zero.value()[0] == 0U);
        CHECK(fb_far_zero.value()[1] == 0U);

        (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, far_cm.value(),
                                        near_xf, mat, far_culled_view(1.0F),
                                        ShadowCasting::ShadowsOnly);
        auto fb_near = device->read_cluster_feedback(far_cm.value());
        REQUIRE(fb_near.ok());
        REQUIRE(fb_near.value().size() == 2U);
        CHECK((fb_near.value()[1] & render::kClusterFeedbackWanted) != 0U);
        CHECK((fb_near.value()[1] & render::kClusterFeedbackUsed) == 0U);
    };

    check_far_controls();

    const std::array<ClusterIndexRange, 2> far_evicted_ranges{{
        {.first_index = 0U, .index_count = far_caster.coarse_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> far_evicted_resident{{1U, 0U}};
    REQUIRE(
        device
            ->update_cluster_mesh_pages(far_cm.value(), {.vertices = far_caster.vertices,
                                                         .indices = far_caster.coarse_indices,
                                                         .cluster_ranges = far_evicted_ranges,
                                                         .group_resident = far_evicted_resident})
            .ok());
    check_far_controls();

    std::vector<Vertex3D> far_grown_v = far_caster.vertices;
    far_grown_v.push_back({.position = {6.0F, 0.0F, 0.0F},
                           .normal = {0.0F, 1.0F, 0.0F},
                           .uv = {0.0F, 0.0F},
                           .rgba = {255, 255, 255, 255}});
    REQUIRE(
        device
            ->update_cluster_mesh_pages(far_cm.value(), {.vertices = far_grown_v,
                                                         .indices = far_caster.coarse_indices,
                                                         .cluster_ranges = far_evicted_ranges,
                                                         .group_resident = far_evicted_resident})
            .ok());
    check_far_controls();
    device->destroy_cluster_mesh(far_cm.value());

    std::vector<Vertex3D> nr_v;
    std::vector<std::uint32_t> nr_i;
    append_box(nr_v, nr_i, 0.5F, 0.5F, 0.5F, 100.0F, 2.0F, 0.0F);
    const auto nr_c0_count = static_cast<std::uint32_t>(nr_i.size());
    const std::vector<ClusterGroupDesc> nr_groups{
        {.center = {100.0F, 2.0F, 0.0F},
         .radius = 1.0F,
         .error = render::detail::kClusterRootError,
         .resident = true},
        {.center = {0.0F, 2.0F, 0.0F}, .radius = 0.5F, .error = 0.25F, .resident = false},
    };
    const std::vector<ClusterDesc> nr_clusters{
        {.first_index = 0U,
         .index_count = nr_c0_count,
         .center = {100.0F, 2.0F, 0.0F},
         .radius = 1.0F,
         .cone_apex = {100.0F, 2.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 0U,
         .index_count = 0U,
         .center = {0.0F, 2.0F, 0.0F},
         .radius = 0.5F,
         .cone_apex = {0.0F, 2.0F, 0.0F},
         .cone_axis = {0.0F, 1.0F, 0.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };
    const ClusterMeshDesc nr_desc{
        .vertices = nr_v,
        .indices = nr_i,
        .groups = nr_groups,
        .clusters = nr_clusters,
        .low = {-4.0F, -4.0F, -4.0F},
        .high = {4.0F, 4.0F, 4.0F},
    };
    REQUIRE(render::detail::cluster_mesh_max_extent(nr_desc) == doctest::Approx(101.0));
    auto nr_cm = device->create_cluster_mesh(nr_desc);
    REQUIRE(nr_cm.ok());
    const auto check_nr_controls = [&]() {
        (void)render_floor_with_cluster(*device, pos_bias_scene, floor_v, floor_i, nr_cm.value(),
                                        translation_mat(0.0F, 0.0F, 0.0F), mat,
                                        far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
        auto fb_nr_pos = device->read_cluster_feedback(nr_cm.value());
        REQUIRE(fb_nr_pos.ok());
        REQUIRE(fb_nr_pos.value().size() == 2U);
        CHECK((fb_nr_pos.value()[1] & render::kClusterFeedbackWanted) != 0U);
        CHECK((fb_nr_pos.value()[1] & render::kClusterFeedbackUsed) == 0U);

        (void)render_floor_with_cluster(*device, zero_bias_scene, floor_v, floor_i, nr_cm.value(),
                                        translation_mat(0.0F, 0.0F, 0.0F), mat,
                                        far_culled_view(1.0F), ShadowCasting::ShadowsOnly);
        auto fb_nr_zero = device->read_cluster_feedback(nr_cm.value());
        REQUIRE(fb_nr_zero.ok());
        REQUIRE(fb_nr_zero.value().size() == 2U);
        CHECK((fb_nr_zero.value()[1] & render::kClusterFeedbackWanted) != 0U);
        CHECK((fb_nr_zero.value()[1] & render::kClusterFeedbackUsed) == 0U);
    };

    check_nr_controls();

    std::vector<Vertex3D> nr_grown_v = nr_v;
    nr_grown_v.push_back({.position = {120.0F, 2.0F, 0.0F},
                          .normal = {0.0F, 1.0F, 0.0F},
                          .uv = {0.0F, 0.0F},
                          .rgba = {255, 255, 255, 255}});
    const std::array<ClusterIndexRange, 2> nr_ranges{{
        {.first_index = 0U, .index_count = nr_c0_count},
        {.first_index = 0U, .index_count = 0U},
    }};
    const std::array<std::uint8_t, 2> nr_resident{{1U, 0U}};
    REQUIRE(device
                ->update_cluster_mesh_pages(nr_cm.value(), {.vertices = nr_grown_v,
                                                            .indices = nr_i,
                                                            .cluster_ranges = nr_ranges,
                                                            .group_resident = nr_resident})
                .ok());
    check_nr_controls();
    device->destroy_cluster_mesh(nr_cm.value());
}

#ifdef SLASH_RENDER_TEST_HOOKS
TEST_CASE("cluster shadow software streams without a cut cache and shares cached views") {
    auto device = render::create_software_device();
    const auto caster = make_two_level_caster();
    const auto mesh = device->create_cluster_mesh(caster.desc());
    REQUIRE(mesh.ok());
    std::vector<Vertex3D> floor;
    std::vector<std::uint32_t> indices;
    make_floor(floor, indices);
    const auto transform = translation_mat(0, 2, 0);
    auto view = far_culled_view(1.0F);
    const auto draw = [&](const Scene3D& scene, render::detail::SoftwareShadowProbe& probe,
                          render::Stats& delta) {
        struct ProbeScope {
            render::detail::SoftwareShadowProbe* previous;
            ~ProbeScope() { render::detail::software_shadow_probe = previous; }
        };
        const ProbeScope scope{render::detail::software_shadow_probe};
        render::detail::software_shadow_probe = &probe;
        const auto image =
            render_floor_with_cluster(*device, scene, floor, indices, mesh.value(), transform, {},
                                      view, ShadowCasting::On, 1U, 64U, &delta);
        const auto feedback = device->read_cluster_feedback(mesh.value());
        REQUIRE(feedback.ok());
        return std::pair{image, feedback.value()};
    };
    const auto scene = make_directional_scene(render::DirectionalShadowMode::Virtual);
    const auto absent =
        render_floor_with_ordinary(*device, scene, floor, indices, nullptr, nullptr, transform, {});
    const std::size_t bytes =
        (caster.groups.size() + caster.clusters.size()) * sizeof(std::uint32_t);
    Image fine_image;
    for (const bool fine : {true, false}) {
        CAPTURE(fine);
        view.threshold = fine ? 1.0F : 1000.0F;
        render::detail::SoftwareShadowProbe cached;
        render::Stats reference_stats{};
        const auto reference = draw(scene, cached, reference_stats);
        CHECK(cached.allocated_bytes == bytes);
        CHECK(cached.streamed == 0U);
        CHECK(cached.cache_hits > 0U);
        CHECK(cached.selections > 0U);
        CHECK(cached.selections <= 4U);
        CHECK(cached.scale_analyses == 1U);
        REQUIRE(reference.second.size() == 2U);
        CHECK(((reference.second[1] & render::kClusterFeedbackUsed) != 0U) == fine);
        if (fine) {
            CHECK(count_darker_pixels(reference.first, absent) > 150U);
            fine_image = reference.first;
        } else {
            CHECK(count_darker_pixels(fine_image, reference.first) > 100U);
            const auto ordinary = render_floor_with_ordinary(
                *device, scene, floor, indices, &caster.vertices, &caster.coarse_indices, transform,
                {}, ShadowCasting::ShadowsOnly);
            CHECK(std::ranges::equal(reference.first.pixels, ordinary.pixels));
        }
        for (const bool deny : {false, true}) {
            CAPTURE(deny);
            render::detail::SoftwareShadowProbe limited;
            limited.byte_limit = deny ? bytes : bytes - 1U;
            limited.deny_cache = deny;
            render::Stats stats{};
            const auto actual = draw(scene, limited, stats);
            CHECK(std::ranges::equal(reference.first.pixels, actual.first.pixels));
            CHECK(reference.second == actual.second);
            CHECK(stats.draws == reference_stats.draws);
            CHECK(stats.triangles == reference_stats.triangles);
            CHECK(stats.clusters_drawn == reference_stats.clusters_drawn);
            CHECK(stats.clusters_culled == reference_stats.clusters_culled);
            CHECK(limited.allocated_bytes == 0U);
            CHECK(limited.cache_hits == 0U);
            CHECK(limited.streamed == cached.cache_hits + cached.selections);
            CHECK(limited.scale_analyses == 1U);
        }
    }
    view.threshold = 1.0F;
    Scene3D omni = scene;
    omni.lights = {
        {.type = LightType::Omni, .position = {0, 2, 0}, .range = 10.0F, .shadow = true}};
    omni.shadows.positional_size = 512;
    render::detail::SoftwareShadowProbe six_faces;
    render::Stats stats{};
    static_cast<void>(draw(omni, six_faces, stats));
    CHECK(six_faces.scale_analyses == 1U);
    CHECK(six_faces.selections == 1U);
    CHECK(six_faces.cache_hits == 5U);
    CHECK(six_faces.allocated_bytes == bytes);
    device->destroy_cluster_mesh(mesh.value());
}
#endif

TEST_CASE("cull_clusters shadow uniform modes match select_cluster_shadow_cut") {
    const auto caster = make_two_level_caster();
    const auto groups = render::detail::pack_cluster_groups(caster.groups);
    const auto clusters = render::detail::pack_cluster_descs(caster.clusters);
    const double extent = 4.0;
    const auto check_mode = [&](const render::detail::ClusterShadowView& view) {
        const auto expected =
            render::detail::select_cluster_shadow_cut(groups, clusters, view, extent);
        const auto u = render::detail::make_cluster_shadow_cull_uniforms(
            static_cast<std::uint32_t>(caster.groups.size()),
            static_cast<std::uint32_t>(caster.clusters.size()),
            static_cast<std::uint32_t>(caster.indices.size()), 0U, 0U, extent, view);
        const auto actual = render::detail::cull_clusters(groups, clusters, caster.indices, u);
        CHECK(actual.group_feedback == expected.group_feedback);
        CHECK(actual.cut_args[0] == expected.cut_index_count);
    };

    render::detail::ClusterShadowView ortho{};
    ortho.projection_kind = render::detail::ClusterShadowProjection::Orthographic;
    ortho.texels_per_world = 32.0F;
    ortho.threshold = 1.0F;
    ortho.scale = {.max_scale = 1.0F, .min_scale = 1.0F, .determinant = 1.0F, .singular = false};
    check_mode(ortho);
    ortho.threshold = 1000.0F;
    check_mode(ortho);

    render::detail::ClusterShadowView persp{};
    persp.projection_kind = render::detail::ClusterShadowProjection::Perspective;
    persp.light_origin_local = {0.0F, 3.0F, 0.0F};
    persp.projection = 1.0F;
    persp.height = 512.0F;
    persp.near = 0.05F;
    persp.threshold = 1.0F;
    persp.scale = {.max_scale = 2.0F, .min_scale = 1.0F, .determinant = 2.0F, .singular = false};
    persp.scale_ratio = 2.0F;
    persp.draw_view = {.camera = persp.light_origin_local,
                       .projection = persp.projection,
                       .height = persp.height,
                       .near = persp.near,
                       .threshold = persp.threshold,
                       .scale = persp.scale.max_scale};
    check_mode(persp);

    render::detail::ClusterShadowView disp{};
    disp.fallback = render::detail::ClusterShadowFallback::VertexDisplacement;
    check_mode(disp);

    render::detail::ClusterShadowView sing{};
    sing.fallback = render::detail::ClusterShadowFallback::SingularTransform;
    check_mode(sing);
}

TEST_CASE("GPU clustered shadow cuts match software across directional VSM, omni, and light-only "
          "feedback") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    auto software = render::create_software_device();
    const auto caster = make_two_level_caster();
    std::vector<Vertex3D> floor;
    std::vector<std::uint32_t> indices;
    make_floor(floor, indices);
    const Mat4 transform = translation_mat(0, 2, 0);
    const ClusterDrawView coarse_camera_view = far_culled_view(1.0F);

    const auto render_clustered = [&](RenderDevice& device, const Scene3D& scene,
                                      const ClusterMeshDesc& desc, ShadowCasting shadows,
                                      render::Stats& out_delta,
                                      std::vector<std::uint32_t>& out_feedback) -> Image {
        const auto cluster_mesh = device.create_cluster_mesh(desc);
        REQUIRE(cluster_mesh.ok());
        const Image img = render_floor_with_cluster(
            device, scene, floor, indices, cluster_mesh.value(), transform, {}, coarse_camera_view,
            shadows, 1U, 64U, &out_delta);
        const auto fb = device.read_cluster_feedback(cluster_mesh.value());
        REQUIRE(fb.ok());
        out_feedback = fb.value();
        device.destroy_cluster_mesh(cluster_mesh.value());
        return img;
    };

    const auto max_channel_diff = [](const Image& a, const Image& b) {
        REQUIRE(a.pixels.size() == b.pixels.size());
        int worst = 0;
        std::size_t diff_pixels = 0;
        for (std::size_t i = 0; i < a.pixels.size(); i += 4) {
            const int d = std::max({std::abs(int{a.pixels[i]} - int{b.pixels[i]}),
                                    std::abs(int{a.pixels[i + 1]} - int{b.pixels[i + 1]}),
                                    std::abs(int{a.pixels[i + 2]} - int{b.pixels[i + 2]})});
            worst = std::max(worst, d);
            if (d > 4) {
                ++diff_pixels;
            }
        }
        return std::pair{worst, diff_pixels};
    };

    const Scene3D vsm = make_directional_scene(render::DirectionalShadowMode::Virtual);
    render::Stats sw_stats{};
    render::Stats gpu_stats{};
    std::vector<std::uint32_t> sw_fb;
    std::vector<std::uint32_t> gpu_fb;
    const Image sw_vsm = render_clustered(*software, vsm, caster.desc(), ShadowCasting::ShadowsOnly,
                                          sw_stats, sw_fb);
    const Image gpu_vsm =
        render_clustered(*gpu, vsm, caster.desc(), ShadowCasting::ShadowsOnly, gpu_stats, gpu_fb);
    const Image gpu_absent =
        render_floor_with_ordinary(*gpu, vsm, floor, indices, nullptr, nullptr, transform, {});
    CHECK(count_darker_pixels(gpu_vsm, gpu_absent) > 150U);
    const auto [vsm_worst, vsm_diff] = max_channel_diff(sw_vsm, gpu_vsm);
    CAPTURE(vsm_worst);
    CHECK(vsm_diff <= 16U);
    CHECK(gpu_stats.draws == sw_stats.draws);
    REQUIRE(gpu_fb.size() == 2U);
    CHECK((gpu_fb[1] & render::kClusterFeedbackUsed) != 0U);

    auto evicted_caster = caster;
    evicted_caster.groups[1].resident = false;
    for (ClusterDesc& c : evicted_caster.clusters) {
        if (c.group == 1) {
            c.first_index = 0U;
            c.index_count = 0U;
        }
    }
    std::vector<std::uint32_t> evicted_fb;
    static_cast<void>(render_clustered(*gpu, vsm, evicted_caster.desc(), ShadowCasting::ShadowsOnly,
                                       gpu_stats, evicted_fb));
    REQUIRE(evicted_fb.size() == 2U);
    CHECK((evicted_fb[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((evicted_fb[1] & render::kClusterFeedbackUsed) == 0U);

    Scene3D omni = vsm;
    omni.lights = {
        {.type = LightType::Omni, .position = {0, 2, 0}, .range = 10.0F, .shadow = true}};
    omni.shadows.positional_size = 512;
    const Image sw_omni = render_clustered(*software, omni, caster.desc(),
                                           ShadowCasting::ShadowsOnly, sw_stats, sw_fb);
    const Image gpu_omni =
        render_clustered(*gpu, omni, caster.desc(), ShadowCasting::ShadowsOnly, gpu_stats, gpu_fb);
    const auto [omni_worst, omni_diff] = max_channel_diff(sw_omni, gpu_omni);
    CAPTURE(omni_worst);
    CHECK(omni_diff <= 16U);
}
