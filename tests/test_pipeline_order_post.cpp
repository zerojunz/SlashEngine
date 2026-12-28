#include "../engine/render/src/forward_post.hpp"
#include "../engine/render/src/fsr2.hpp"
#include "../engine/render/src/gpu_device.hpp"
#include "devices.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipeline_order.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;

namespace {

constexpr render::Mat4 kIdentity{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};

render::PipelineOrder resolve_order(std::initializer_list<std::string_view> names) {
    const std::vector<std::string_view> list(names);
    const render::PipelineOrderResult resolved = render::resolve_pipeline_order(list);
    REQUIRE(resolved.ok());
    return resolved.order;
}

int max_diff(const render::Image& a, const render::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    REQUIRE(a.pixels.size() == b.pixels.size());
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
    }
    return worst;
}

std::vector<render::Vertex3D> make_quad(float x0, float x1, float y0, float y1, float z) {
    const auto v = [z](float x, float y) {
        return render::Vertex3D{.position = {x, y, z},
                                .normal = {0.0F, 0.0F, 1.0F},
                                .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                                .uv = {0.0F, 0.0F}};
    };
    return {v(x0, y1), v(x1, y1), v(x1, y0), v(x0, y1), v(x1, y0), v(x0, y0)};
}

render::Material3D emissive(const std::array<float, 3>& rgb, float energy) {
    return render::Material3D{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                              .emission = rgb,
                              .emission_energy = energy,
                              .cull = render::CullMode::Disabled};
}

render::Mat4 multiply_mat(const render::Mat4& a, const render::Mat4& b) {
    render::Mat4 out{};
    for (std::size_t c = 0; c < 4; ++c) {
        for (std::size_t r = 0; r < 4; ++r) {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += a.at((k * 4) + r) * b.at((c * 4) + k);
            }
            out.at((c * 4) + r) = sum;
        }
    }
    return out;
}

detail::HdrImage run_ref_dof(const render::Scene3D& scene, const detail::HdrImage& src,
                             std::span<const float> depth) {
    const std::vector<detail::DofStep> plan = detail::dof_plan(scene.post, src.width, src.height);
    if (plan.empty()) {
        return src;
    }
    std::array<detail::HdrImage, 5> textures;
    const auto texture = [&](detail::DofTexture which) -> detail::HdrImage& {
        return textures.at(static_cast<std::size_t>(which) - 1);
    };
    for (const detail::DofStep& step : plan) {
        const detail::ForwardPostUniforms uniforms =
            detail::dof_uniforms(scene.post, step, scene.projection, {});
        if (step.pass == detail::ForwardPass::DofSize) {
            detail::run_dof_size_pass(uniforms, src, depth, texture(step.target));
        } else if (step.pass == detail::ForwardPass::DofComposite) {
            detail::run_dof_composite_pass(uniforms, src, depth, texture(step.source),
                                           texture(step.target));
        } else {
            detail::run_dof_blur_pass(uniforms, texture(step.source), src, texture(step.target));
        }
    }
    return std::move(texture(detail::DofTexture::Out));
}

detail::HdrImage run_ref_motion_blur(const render::Scene3D& scene, const detail::HdrImage& src,
                                     std::span<const float> depth, std::span<const float> motion,
                                     const render::Mat4& prev_vp) {
    const render::Mat4 vp = multiply_mat(scene.projection, scene.camera);
    detail::HdrImage out;
    detail::run_motion_blur_pass(detail::motion_blur_uniforms(scene.post, src.width, src.height,
                                                              detail::reprojection(vp, prev_vp), {},
                                                              motion.empty()),
                                 src, depth, motion, out);
    return out;
}

std::vector<detail::HdrImage> run_ref_glow(const render::PostProcess& post,
                                           const detail::HdrImage& src, float luminance) {
    const detail::GlowPlan plan = detail::forward_glow_plan(post, src.width, src.height);
    std::vector<detail::HdrImage> levels(plan.count);
    detail::HdrImage horiz;
    for (std::size_t i = 0; i < plan.count; ++i) {
        const detail::PostSize sz = plan.sizes.at(i);
        const detail::ForwardPass kind =
            i == 0 ? detail::ForwardPass::GlowFirst : detail::ForwardPass::GlowNext;
        detail::run_forward_glow_pass(detail::forward_post_uniforms(post, kind, sz.width, sz.height,
                                                                    src.width, src.height, 0, 0,
                                                                    true),
                                      i == 0 ? src : levels.at(i - 1), horiz, luminance);
        detail::run_forward_glow_pass(detail::forward_post_uniforms(post, kind, sz.width, sz.height,
                                                                    src.width, src.height, 0, 0,
                                                                    false),
                                      horiz, levels.at(i), luminance);
    }
    return levels;
}

render::Image run_ref_tonemap(const render::PostProcess& post, const detail::HdrImage& src,
                              std::span<const detail::HdrImage> glow_levels, float luminance) {
    render::Image out;
    out.width = src.width;
    out.height = src.height;
    const render::Image none;
    detail::run_forward_tonemap_pass(
        detail::forward_post_uniforms(post, detail::ForwardPass::Tonemap, src.width, src.height,
                                      src.width, src.height, 0, 0),
        src, glow_levels, none, out, luminance);
    return out;
}

struct SplitResult {
    render::Image image;
    render::Stats stats;
    detail::FrameGraphReport graph{};
};

SplitResult render_split_scene(render::RenderDevice& device, const render::PipelineOrder& order,
                               const render::PostProcess& post, std::uint32_t size = 32,
                               bool move_camera = true) {
    detail::GpuGraphProbe probe;
    const auto target =
        device.create_texture({.width = size, .height = size, .render_target = true}, {});
    REQUIRE(target.ok());
    const auto left = device.create_mesh(make_quad(-1.5F, 0.25F, -1.5F, 1.5F, -3.0F), {});
    const auto right = device.create_mesh(make_quad(0.25F, 1.5F, -1.5F, 1.5F, 2.0F), {});
    REQUIRE(left.ok());
    REQUIRE(right.ok());
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.post = post;
    scene.pipeline_order = order;

    const auto draw = [&]() {
        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(device.draw_mesh(left.value(), kIdentity, emissive({1, 0, 0}, 0.75F)).ok());
        REQUIRE(device.draw_mesh(right.value(), kIdentity, emissive({0, 1, 1}, 0.5F)).ok());
        REQUIRE(device.end_frame().ok());
    };
    draw();
    if (move_camera) {
        scene.camera =
            render::look_at({0.25F, 0.0F, 5.0F}, {0.25F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        draw();
    }
    const auto img = device.read_texture(target.value());
    REQUIRE(img.ok());
    const render::Stats stats = device.stats();
    device.destroy_mesh(left.value());
    device.destroy_mesh(right.value());
    device.destroy_texture(target.value());
    return {.image = img.value(),
            .stats = stats,
            .graph = device.backend() == render::Backend::Software
                         ? detail::software_graph_report(device)
                         : std::move(probe.report)};
}

SplitResult render_split_scene(const render::PipelineOrder& order, const render::PostProcess& post,
                               std::uint32_t size = 32, bool move_camera = true) {
    auto device = render::create_software_device();
    return render_split_scene(*device, order, post, size, move_camera);
}

SplitResult render_spike_scene(render::RenderDevice& device, const render::PipelineOrder& order,
                               const render::PostProcess& post, int frames = 1,
                               std::uint32_t size = 32, bool resize_second = false) {

    auto target = device.create_texture({.width = size, .height = size, .render_target = true}, {});
    REQUIRE(target.ok());
    const auto spike = device.create_mesh(make_quad(-0.125F, 0.125F, -0.125F, 0.125F, -3.0F), {});
    REQUIRE(spike.ok());
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.post = post;
    scene.pipeline_order = order;

    render::Image last;
    render::Stats stats;
    for (int f = 0; f < frames; ++f) {
        if (resize_second && f == 1) {
            device.destroy_texture(target.value());
            const std::uint32_t next_size = size / 2;
            target = device.create_texture(
                {.width = next_size, .height = next_size, .render_target = true}, {});
            REQUIRE(target.ok());
        }
        if (f == 1) {
            scene.camera =
                render::look_at({0.25F, 0.0F, 5.0F}, {0.25F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        }
        REQUIRE(device
                    .begin_frame({.target = target.value(),
                                  .clear = {0.02F, 0.02F, 0.02F, 1.0F},
                                  .scene = scene})
                    .ok());
        REQUIRE(device.draw_mesh(spike.value(), kIdentity, emissive({1, 1, 0}, 12.0F)).ok());
        REQUIRE(device.end_frame().ok());
        const auto img = device.read_texture(target.value());
        REQUIRE(img.ok());
        last = img.value();
        stats = device.stats();
    }
    device.destroy_mesh(spike.value());
    device.destroy_texture(target.value());
    return {.image = std::move(last), .stats = stats};
}

SplitResult render_spike_scene(const render::PipelineOrder& order, const render::PostProcess& post,
                               int frames = 1, std::uint32_t size = 32,
                               bool resize_second = false) {
    auto device = render::create_software_device();
    return render_spike_scene(*device, order, post, frames, size, resize_second);
}

}

TEST_CASE("explicit default pipeline order matches default software output") {
    const render::PostProcess post{.tonemapper = render::Tonemapper::Filmic,
                                   .glow = true,
                                   .glow_intensity = 0.8F,
                                   .auto_exposure = true,
                                   .auto_exposure_scale = 0.25F,
                                   .auto_exposure_max = 8.0F,
                                   .dof_far = true,
                                   .dof_far_distance = 3.5F,
                                   .dof_far_transition = 2.0F,
                                   .dof_amount = 0.25F,
                                   .motion_blur = 1.0F,
                                   .motion_blur_max = 0.25F};
    const SplitResult implicit = render_split_scene(render::Scene3D{}.pipeline_order, post);
    const SplitResult empty = render_split_scene(resolve_order({}), post);
    const SplitResult explicit_default = render_split_scene(
        resolve_order({"dof", "motion_blur", "auto_exposure", "glow", "tonemap"}), post);
    CHECK(max_diff(implicit.image, empty.image) == 0);
    CHECK(max_diff(implicit.image, explicit_default.image) == 0);
    CHECK(implicit.stats.graph_passes == explicit_default.stats.graph_passes);
    CHECK(implicit.stats.graph_culled == explicit_default.stats.graph_culled);
    CHECK(implicit.stats.graph_groups == explicit_default.stats.graph_groups);
    CHECK(implicit.stats.transient_bytes == explicit_default.stats.transient_bytes);
    CHECK(implicit.stats.transient_allocated_bytes ==
          explicit_default.stats.transient_allocated_bytes);
}

TEST_CASE("reversing dof and motion blur matches independent reference computation") {
    constexpr std::uint32_t kSize = 32;
    const render::PostProcess post{.tonemapper = render::Tonemapper::Linear,
                                   .dof_far = true,
                                   .dof_far_distance = 3.5F,
                                   .dof_far_transition = 1.0F,
                                   .dof_amount = 0.25F,
                                   .motion_blur = 1.0F,
                                   .motion_blur_max = 0.25F};
    const render::PipelineOrder dof_first = resolve_order({"dof", "motion_blur"});
    const render::PipelineOrder blur_first = resolve_order({"motion_blur", "dof"});
    const SplitResult actual_dof_first = render_split_scene(dof_first, post, kSize, true);
    const SplitResult actual_blur_first = render_split_scene(blur_first, post, kSize, true);

    render::Scene3D ref_scene;
    ref_scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    const render::Mat4 prev_vp =
        multiply_mat(ref_scene.projection,
                     render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}));
    ref_scene.camera =
        render::look_at({0.25F, 0.0F, 5.0F}, {0.25F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    ref_scene.post = post;

    detail::HdrImage world{.width = kSize, .height = kSize, .pixels = {}};
    world.pixels.resize(std::size_t{kSize} * kSize * 4);
    std::vector<float> depth(std::size_t{kSize} * kSize, 0.0F);
    std::vector<float> motion(std::size_t{kSize} * kSize * 2, 0.0F);
    const float far_depth = (10.0F - 8.0F) / 9.9F;
    const float focus_depth = (10.0F - 3.0F) / 9.9F;
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const std::size_t i = (std::size_t{y} * kSize) + x;
            const bool is_left = x < kSize / 2;
            const std::array<float, 4> c = is_left ? std::array<float, 4>{0.75F, 0.0F, 0.0F, 1.0F}
                                                   : std::array<float, 4>{0.0F, 0.5F, 0.5F, 1.0F};
            for (std::size_t ch = 0; ch < 4; ++ch) {
                world.pixels[(i * 4) + ch] = c.at(ch);
            }
            depth[i] = is_left ? far_depth : focus_depth;
            motion[i * 2] = 0.125F;
            motion[(i * 2) + 1] = 0.0F;
        }
    }

    const detail::HdrImage ref_dof = run_ref_dof(ref_scene, world, depth);
    const detail::HdrImage ref_dof_then_blur =
        run_ref_motion_blur(ref_scene, ref_dof, depth, motion, prev_vp);
    const render::Image expected_dof_first = run_ref_tonemap(post, ref_dof_then_blur, {}, 1.0F);

    const detail::HdrImage ref_blur = run_ref_motion_blur(ref_scene, world, depth, motion, prev_vp);
    const detail::HdrImage ref_blur_then_dof = run_ref_dof(ref_scene, ref_blur, depth);
    const render::Image expected_blur_first = run_ref_tonemap(post, ref_blur_then_dof, {}, 1.0F);

    CHECK(max_diff(expected_dof_first, expected_blur_first) > 20);
    CHECK(max_diff(actual_dof_first.image, actual_blur_first.image) > 20);
    CHECK(max_diff(actual_dof_first.image, expected_dof_first) <= 1);
    CHECK(max_diff(actual_blur_first.image, expected_blur_first) <= 1);
}

TEST_CASE("auto exposure and glow read the HDR source version in effect at each stage") {
    const render::PostProcess post{.tonemapper = render::Tonemapper::Filmic,
                                   .glow = true,
                                   .glow_intensity = 1.0F,
                                   .glow_hdr_threshold = 1.5F,
                                   .auto_exposure = true,
                                   .auto_exposure_scale = 0.1F,
                                   .auto_exposure_max = 100.0F,
                                   .auto_exposure_log = true,
                                   .dof_far = true,
                                   .dof_far_distance = 3.5F,
                                   .dof_far_transition = 1.0F,
                                   .dof_amount = 0.25F};
    const SplitResult ae_glow_dof =
        render_spike_scene(resolve_order({"auto_exposure", "glow", "dof", "tonemap"}), post);
    const SplitResult ae_dof_glow =
        render_spike_scene(resolve_order({"auto_exposure", "dof", "glow", "tonemap"}), post);
    const SplitResult dof_ae_glow =
        render_spike_scene(resolve_order({"dof", "auto_exposure", "glow", "tonemap"}), post);

    CHECK(max_diff(ae_glow_dof.image, ae_dof_glow.image) > 4);
    CHECK(max_diff(ae_dof_glow.image, dof_ae_glow.image) > 4);
    CHECK(max_diff(ae_glow_dof.image, dof_ae_glow.image) > 4);

    render::PostProcess glow_only = post;
    glow_only.auto_exposure = false;
    glow_only.glow_levels = {1.0F};
    glow_only.glow_hdr_threshold = 0.25F;
    glow_only.glow_hdr_scale = 0.5F;
    const SplitResult glow_then_dof =
        render_spike_scene(resolve_order({"glow", "dof", "tonemap"}), glow_only);
    const SplitResult dof_then_glow =
        render_spike_scene(resolve_order({"dof", "glow", "tonemap"}), glow_only);
    CHECK(max_diff(glow_then_dof.image, dof_then_glow.image) > 4);

    render::Scene3D ref_scene;
    ref_scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    ref_scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    ref_scene.post = glow_only;
    detail::HdrImage spike_world{.width = 32, .height = 32, .pixels = {}};
    spike_world.pixels.resize(std::size_t{32} * 32U * 4U);
    std::vector<float> depth(std::size_t{32} * 32U, 0.0F);
    const float far_depth = (10.0F - 8.0F) / 9.9F;
    for (std::uint32_t y = 0; y < 32; ++y) {
        for (std::uint32_t x = 0; x < 32; ++x) {
            const std::size_t i = (std::size_t{y} * 32U) + x;
            const bool inside = x >= 14 && x < 18 && y >= 14 && y < 18;
            const std::array<float, 4> c = inside
                                               ? std::array<float, 4>{12.0F, 12.0F, 0.0F, 1.0F}
                                               : detail::forward_clear({0.02F, 0.02F, 0.02F, 1.0F});
            for (std::size_t ch = 0; ch < 4; ++ch) {
                spike_world.pixels[(i * 4) + ch] = c.at(ch);
            }
            depth[i] = inside ? far_depth : 0.0F;
        }
    }
    const detail::HdrImage ref_dof = run_ref_dof(ref_scene, spike_world, depth);
    const render::Image expected_glow_then_dof =
        run_ref_tonemap(glow_only, ref_dof, run_ref_glow(glow_only, spike_world, 1.0F), 1.0F);
    const render::Image expected_dof_then_glow =
        run_ref_tonemap(glow_only, ref_dof, run_ref_glow(glow_only, ref_dof, 1.0F), 1.0F);
    CHECK(max_diff(glow_then_dof.image, expected_glow_then_dof) <= 1);
    CHECK(max_diff(dof_then_glow.image, expected_dof_then_glow) <= 1);

    render::PostProcess ae_blur = post;
    ae_blur.glow = false;
    ae_blur.dof_far = false;
    ae_blur.motion_blur = 1.0F;
    ae_blur.motion_blur_max = 0.5F;
    ae_blur.auto_exposure_adjust = 0.5F;
    const auto render_bar_scene = [&](const render::PipelineOrder& order) {
        auto device = render::create_software_device();
        const auto target =
            device->create_texture({.width = 32, .height = 32, .render_target = true}, {});
        REQUIRE(target.ok());
        const auto bar =
            device->create_mesh(make_quad(-0.0625F, 0.0625F, -0.75F, 0.75F, -3.0F), {});
        REQUIRE(bar.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
        scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.post = ae_blur;
        scene.pipeline_order = order;
        for (int f = 0; f < 2; ++f) {
            if (f == 1) {
                scene.camera =
                    render::look_at({0.5F, 0.0F, 5.0F}, {0.5F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
            }
            REQUIRE(device
                        ->begin_frame({.target = target.value(),
                                       .clear = {0.02F, 0.02F, 0.02F, 1.0F},
                                       .scene = scene})
                        .ok());
            REQUIRE(device->draw_mesh(bar.value(), kIdentity, emissive({1, 1, 0}, 12.0F)).ok());
            REQUIRE(device->end_frame().ok());
        }
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        device->destroy_mesh(bar.value());
        device->destroy_texture(target.value());
        return img.value();
    };
    const render::Image ae_before_blur =
        render_bar_scene(resolve_order({"auto_exposure", "motion_blur"}));
    const render::Image blur_before_ae =
        render_bar_scene(resolve_order({"motion_blur", "auto_exposure"}));
    CHECK(max_diff(ae_before_blur, blur_before_ae) > 10);

    const SplitResult resized_a = render_spike_scene(
        resolve_order({"auto_exposure", "glow", "motion_blur", "dof"}), post, 2, 32, true);
    const SplitResult resized_b = render_spike_scene(
        resolve_order({"dof", "motion_blur", "auto_exposure", "glow"}), post, 2, 32, true);
    CHECK(resized_a.image.width == 16);
    CHECK(resized_b.image.width == 16);
    CHECK(max_diff(resized_a.image, resized_b.image) > 4);
}

TEST_CASE("direct pipeline orders reject malformed schedules before rendering and allow retry") {
    using Stage = render::PipelineStage;
    auto device = render::create_software_device();
    const auto target =
        device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
    REQUIRE(target.ok());
    render::Scene3D scene;
    auto& order = scene.pipeline_order;
    const auto reject = [&]() {
        CHECK_FALSE(order.valid());
        const auto frame =
            device->begin_frame({.target = target.value(), .clear = {}, .scene = scene});
        REQUIRE_FALSE(frame.ok());
        CHECK(frame.error().code == slash::ErrorCode::InvalidArgument);
        order = render::default_pipeline_order();
    };
    order.stages.back() = Stage::Glow;
    reject();
    order.stages.front() = std::bit_cast<Stage>(std::uint8_t{255});
    reject();
    std::swap(order.stages.at(order.position(Stage::AutoExposure)),
              order.stages.at(order.position(Stage::Glow)));
    reject();
    std::swap(order.stages.at(order.position(Stage::Prepass)),
              order.stages.at(order.position(Stage::Ssao)));
    reject();
    order = resolve_order({"motion_blur", "dof"});
    CHECK(order.valid());
    REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
    REQUIRE(device->end_frame().ok());
    device->destroy_texture(target.value());
}

namespace {
constexpr render::PostProcess kAllEffects{.tonemapper = render::Tonemapper::Filmic,
                                          .glow = true,
                                          .glow_intensity = 0.6F,
                                          .glow_hdr_threshold = 0.2F,
                                          .glow_hdr_scale = 0.25F,
                                          .auto_exposure = true,
                                          .auto_exposure_scale = 0.25F,
                                          .auto_exposure_max = 8.0F,
                                          .dof_far = true,
                                          .dof_far_distance = 3.5F,
                                          .dof_far_transition = 2.0F,
                                          .dof_amount = 0.25F,
                                          .motion_blur = 1.0F,
                                          .motion_blur_max = 0.25F};
constexpr std::array<std::array<std::string_view, 5>, 12> kOrders{{
    {"dof", "motion_blur", "auto_exposure", "glow", "tonemap"},
    {"dof", "auto_exposure", "motion_blur", "glow", "tonemap"},
    {"dof", "auto_exposure", "glow", "motion_blur", "tonemap"},
    {"motion_blur", "dof", "auto_exposure", "glow", "tonemap"},
    {"motion_blur", "auto_exposure", "dof", "glow", "tonemap"},
    {"motion_blur", "auto_exposure", "glow", "dof", "tonemap"},
    {"auto_exposure", "dof", "motion_blur", "glow", "tonemap"},
    {"auto_exposure", "dof", "glow", "motion_blur", "tonemap"},
    {"auto_exposure", "motion_blur", "dof", "glow", "tonemap"},
    {"auto_exposure", "motion_blur", "glow", "dof", "tonemap"},
    {"auto_exposure", "glow", "dof", "motion_blur", "tonemap"},
    {"auto_exposure", "glow", "motion_blur", "dof", "tonemap"},
}};

void check_post_order(const detail::FrameGraphReport& graph,
                      const std::array<std::string_view, 5>& expected) {
    CHECK(graph.allocated_bytes > 0);
    CHECK(graph.allocated_bytes <= graph.transient_bytes);
    std::vector<std::string_view> actual;
    for (const auto& pass : graph.passes) {
        if (pass.culled) {
            continue;
        }
        std::string_view stage = pass.name;
        if (stage == "luminance") {
            stage = "auto_exposure";
        } else if (stage == "glow_h") {
            stage = "glow";
        }
        if (std::ranges::find(expected, stage) != expected.end() &&
            (actual.empty() || actual.back() != stage)) {
            actual.push_back(stage);
        }
    }
    CHECK(std::ranges::equal(actual, expected));
}

}

TEST_CASE("all twelve valid post-processing permutations execute in the requested graph order") {
    std::uint32_t expected_passes = 0;
    for (std::size_t i = 0; i < kOrders.size(); ++i) {
        const render::PipelineOrderResult resolved = render::resolve_pipeline_order(kOrders.at(i));
        REQUIRE(resolved.ok());
        const SplitResult result = render_split_scene(resolved.order, kAllEffects, 32, true);
        if (i == 0) {
            expected_passes = result.stats.graph_passes;
        }
        CAPTURE(i);
        CHECK(result.stats.graph_passes == expected_passes);
        check_post_order(result.graph, kOrders.at(i));
    }
}

TEST_CASE("GPU post-processing order agrees with software pixels and scheduled passes") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    for (const auto& names : kOrders) {
        CAPTURE(names.at(0));
        CAPTURE(names.at(1));
        CAPTURE(names.at(2));
        CAPTURE(names.at(3));
        const auto resolved = render::resolve_pipeline_order(names);
        REQUIRE(resolved.ok());
        const auto expected = render_split_scene(resolved.order, kAllEffects);
        const auto actual = render_split_scene(*gpu, resolved.order, kAllEffects);
        check_post_order(actual.graph, names);
        CHECK(max_diff(actual.image, expected.image) <= 3);
    }
    const render::PostProcess filters{.tonemapper = render::Tonemapper::Linear,
                                      .dof_far = true,
                                      .dof_far_distance = 3.5F,
                                      .dof_far_transition = 1.0F,
                                      .dof_amount = 0.25F,
                                      .motion_blur = 1.0F,
                                      .motion_blur_max = 0.25F};
    const auto reversed = resolve_order({"motion_blur", "dof"});
    const auto standard = render_split_scene(*gpu, render::default_pipeline_order(), filters);
    const auto swapped = render_split_scene(*gpu, reversed, filters);
    CHECK(max_diff(standard.image, swapped.image) > 20);
    CHECK(max_diff(standard.image,
                   render_split_scene(render::default_pipeline_order(), filters).image) <= 3);
    CHECK(max_diff(swapped.image, render_split_scene(reversed, filters).image) <= 3);
    const auto tiny = render_split_scene(*gpu, reversed, filters, 4);
    CHECK(max_diff(tiny.image, render_split_scene(reversed, filters, 4).image) <= 3);
}

TEST_CASE("glow consumes the current HDR input and stays live across depth of field") {
    auto software = render::create_software_device();
    auto gpu = slash::test::gpu_device();
    const auto early = resolve_order({"auto_exposure", "glow", "dof", "motion_blur", "tonemap"});
    const auto late = resolve_order({"auto_exposure", "dof", "glow", "motion_blur", "tonemap"});
    auto post = kAllEffects;
    post.glow_levels = {1.0F};
    post.glow_intensity = 1.0F;
    post.glow_hdr_threshold = 1.5F;
    post.glow_hdr_scale = 2.0F;
    post.auto_exposure_scale = 0.1F;
    post.auto_exposure_max = 100.0F;
    post.auto_exposure_log = true;
    post.dof_far_transition = 1.0F;
    post.depth_of_field.bokeh_shape = render::BokehShape::Hexagon;
    post.depth_of_field.bokeh_quality = render::BokehQuality::Low;
    const auto run = [&](render::RenderDevice& device) {
        const auto before = render_spike_scene(device, early, post);
        const auto after = render_spike_scene(device, late, post);
        CHECK(max_diff(before.image, after.image) > 6);
        CHECK(before.stats.transient_bytes == after.stats.transient_bytes);
        constexpr std::uint64_t kOneHalfImage = std::uint64_t{16} * 16U * 8U;
        CHECK(before.stats.transient_allocated_bytes ==
              after.stats.transient_allocated_bytes + kOneHalfImage);
        return std::pair{before.image, after.image};
    };
    const auto reference = run(*software);
    if (gpu) {
        const auto actual = run(*gpu);
        CHECK(max_diff(reference.first, actual.first) <= 3);
        CHECK(max_diff(reference.second, actual.second) <= 3);
    }
}

TEST_CASE("post-processing bypass and scaling edge paths stay intact across reordered stages") {
    const render::PostProcess tiny_post{.tonemapper = render::Tonemapper::Filmic,
                                        .glow = true,
                                        .glow_levels = {},
                                        .auto_exposure = true,
                                        .auto_exposure_scale = 0.25F,
                                        .dof_far = true,
                                        .dof_far_distance = 3.5F,
                                        .dof_far_transition = 2.0F,
                                        .dof_amount = 0.25F,
                                        .motion_blur = 1.0F,
                                        .motion_blur_max = 0.25F};
    const SplitResult tiny_default =
        render_split_scene(render::default_pipeline_order(), tiny_post, 4, true);
    const SplitResult tiny_reordered = render_split_scene(
        resolve_order({"auto_exposure", "glow", "motion_blur", "dof"}), tiny_post, 4, true);
    CHECK(tiny_default.stats.graph_passes == tiny_reordered.stats.graph_passes);

    const render::PostProcess tonemap_only{.tonemapper = render::Tonemapper::Filmic};
    const SplitResult plain_default =
        render_split_scene(render::default_pipeline_order(), tonemap_only, 16, false);
    const SplitResult plain_reordered = render_split_scene(
        resolve_order({"auto_exposure", "glow", "motion_blur", "dof"}), tonemap_only, 16, false);
    CHECK(max_diff(plain_default.image, plain_reordered.image) == 0);
    CHECK(plain_default.stats.graph_passes == plain_reordered.stats.graph_passes);

    const auto run_fsr = [&](const render::PipelineOrder& order) {
        auto device = render::create_software_device();
        const auto target =
            device->create_texture({.width = 32, .height = 32, .render_target = true}, {});
        REQUIRE(target.ok());
        const auto left = device->create_mesh(make_quad(-1.5F, 0.25F, -1.5F, 1.5F, -3.0F), {});
        const auto right = device->create_mesh(make_quad(0.25F, 1.5F, -1.5F, 1.5F, 2.0F), {});
        REQUIRE(left.ok());
        REQUIRE(right.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
        scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F};
        scene.post = {.tonemapper = render::Tonemapper::Linear,
                      .dof_far = true,
                      .dof_far_distance = 3.5F,
                      .dof_far_transition = 1.0F,
                      .dof_amount = 0.25F,
                      .motion_blur = 1.0F,
                      .motion_blur_max = 0.25F};
        scene.pipeline_order = order;
        for (int f = 0; f < 2; ++f) {
            if (f == 1) {
                scene.camera =
                    render::look_at({0.25F, 0.0F, 5.0F}, {0.25F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
            }
            REQUIRE(device
                        ->begin_frame({.target = target.value(),
                                       .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                       .scene = scene})
                        .ok());
            REQUIRE(device->draw_mesh(left.value(), kIdentity, emissive({1, 0, 0}, 0.75F)).ok());
            REQUIRE(device->draw_mesh(right.value(), kIdentity, emissive({0, 1, 1}, 0.5F)).ok());
            REQUIRE(device->end_frame().ok());
        }
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        device->destroy_mesh(left.value());
        device->destroy_mesh(right.value());
        device->destroy_texture(target.value());
        return img.value();
    };
    const render::Image fsr_dof_first = run_fsr(resolve_order({"dof", "motion_blur"}));
    const render::Image fsr_blur_first = run_fsr(resolve_order({"motion_blur", "dof"}));
    CHECK(max_diff(fsr_dof_first, fsr_blur_first) > 10);
}

TEST_CASE("opaque pipeline order applies to the SSR prime and changes on a warm target") {
    auto software = render::create_software_device();
    auto gpu = slash::test::gpu_device();
    const auto run = [](render::RenderDevice& device) {
        const auto target =
            device.create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        const auto mesh = device.create_mesh(make_quad(-0.6F, 0.6F, -0.6F, 0.6F, 0.0F), {});
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera = render::look_at({0, 0, 2}, {0, 0, 0}, {0, 1, 0});
        scene.ssr.enabled = true;
        scene.subsurface = {
            .quality = render::SubsurfaceQuality::High, .scale = 0.45F, .depth_scale = 0.0F};
        scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
        scene.lights.push_back({.type = render::LightType::Omni,
                                .color = {1.0F, 0.12F, 0.08F},
                                .energy = 0.45F,
                                .position = {-0.2F, 0, 0.25F},
                                .range = 0.55F});
        scene.lights.push_back(
            {.type = render::LightType::Directional, .energy = 1.0F, .direction = {0, 0, -1}});
        render::Material3D first;
        first.albedo = {0.7F, 0.4F, 0.2F, 1.0F};
        first.cull = render::CullMode::Disabled;
        first.subsurface = 1.0F;
        first.mesh_blend = {.enabled = true, .id = 1, .size = 0.2F};
        auto second = first;
        second.albedo = {0.2F, 0.6F, 0.75F, 1.0F};
        second.mesh_blend.id = 2;
        auto offset = kIdentity;
        offset[12] = 0.68F;
        offset[14] = 0.05F;
        std::array<render::Image, 3> images;
        for (std::size_t frame = 0; frame < images.size(); ++frame) {
            CAPTURE(frame);
            const bool reversed = frame != 1;
            scene.pipeline_order = reversed ? resolve_order({"mesh_blend", "subsurface"})
                                            : render::default_pipeline_order();
            detail::GpuGraphProbe probe;
            REQUIRE(
                device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device.draw_mesh(mesh.value(), kIdentity, first).ok());
            REQUIRE(device.draw_mesh(mesh.value(), offset, second).ok());
            REQUIRE(device.end_frame().ok());
            const auto report = device.backend() == render::Backend::Software
                                    ? detail::software_graph_report(device)
                                    : std::move(probe.report);
            std::vector<std::string_view> order;
            for (const auto& pass : report.passes) {
                if (!pass.culled &&
                    (pass.name == "subsurface light" || pass.name == "mesh blend slots" ||
                     pass.name == "ssr_prime_keep")) {
                    order.push_back(pass.name);
                }
            }
            const std::string_view a = reversed ? "mesh blend slots" : "subsurface light";
            const std::string_view b = reversed ? "subsurface light" : "mesh blend slots";
            std::vector<std::string_view> expected{a, b};
            if (frame == 0) {
                expected.insert(expected.end(), {"ssr_prime_keep", a, b});
            }
            CHECK(order == expected);
            const auto image = device.read_texture(target.value());
            REQUIRE(image.ok());
            images.at(frame) = image.value();
        }
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return images;
    };
    const auto reference = run(*software);
    CHECK(max_diff(reference.at(1), reference.at(2)) > 3);
    if (gpu) {
        const auto actual = run(*gpu);
        CHECK(max_diff(actual.at(1), actual.at(2)) > 3);
        for (std::size_t i = 0; i < actual.size(); ++i) {
            CAPTURE(i);
            CHECK(max_diff(actual.at(i), reference.at(i)) <= 5);
        }
    }
}

TEST_CASE("screen passes can precede shadow maps without changing the lit image") {
    const auto run = [](render::RenderDevice& device) {
        const auto target =
            device.create_texture({.width = 48, .height = 48, .render_target = true}, {});
        const auto mesh = device.create_mesh(make_quad(-0.8F, 0.8F, -0.8F, 0.8F, 0.0F), {});
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera = render::look_at({0, 0, 2}, {0, 0, 0}, {0, 1, 0});
        scene.lights.push_back({.type = render::LightType::Directional,
                                .energy = 1.0F,
                                .direction = {0, -0.6F, -0.8F},
                                .shadow = true});
        scene.shadows.directional_size = 256;
        scene.ssao.enabled = true;
        scene.volumetric_fog = {.enabled = true,
                                .density = 0.08F,
                                .emission = {0.2F, 0.1F, 0.0F},
                                .emission_energy = 1.0F,
                                .length = 8.0F,
                                .temporal_reprojection = false,
                                .settings = {.volume_size = 32, .volume_depth = 32}};
        const auto render_order = [&](const std::array<std::string_view, 4>& names, float caster_x,
                                      bool late = false) {
            const auto order = render::resolve_pipeline_order(names);
            REQUIRE(order.ok());
            scene.pipeline_order = order.order;
            detail::GpuGraphProbe probe;
            REQUIRE(
                device
                    .begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            REQUIRE(device.draw_mesh(mesh.value(), kIdentity, {.cull = render::CullMode::Disabled})
                        .ok());
            auto caster = kIdentity;
            caster[0] = 0.35F;
            caster[5] = 0.35F;
            caster[12] = caster_x;
            caster[13] = 0.3F;
            caster[14] = 0.4F;
            REQUIRE(device
                        .draw_mesh(mesh.value(), caster, {.cull = render::CullMode::Disabled}, 1,
                                   render::ShadowCasting::ShadowsOnly)
                        .ok());
            REQUIRE(device.end_frame().ok());
            const auto report = device.backend() == render::Backend::Software
                                    ? detail::software_graph_report(device)
                                    : std::move(probe.report);
            const auto event = [&](std::string_view name) {
                const auto matches = [&](const auto& pass) {
                    return !pass.culled && pass.name == name;
                };
                CAPTURE(name);
                REQUIRE(std::ranges::count_if(report.passes, matches) == 1);
                return std::ranges::find_if(report.passes, matches)->group;
            };
            const auto shadow_group = event("shadows");
            CHECK(shadow_group < event("volumetric_fog"));
            if (late) {
                const auto replay = event("prepass_replay");
                CHECK(event("hzb_retest") < replay);
                CHECK(replay < shadow_group);
            }
            std::vector<std::string_view> actual;
            for (const auto& pass : report.passes) {
                if (pass.culled) {
                    continue;
                }
                const std::string_view name = pass.name.starts_with("ssao ")
                                                  ? std::string_view{"ssao"}
                                                  : std::string_view{pass.name};
                if (std::ranges::find(names, name) != names.end() &&
                    (actual.empty() || actual.back() != name)) {
                    actual.push_back(name);
                }
            }
            CHECK(std::ranges::equal(actual, names));
            const auto image = device.read_texture(target.value());
            REQUIRE(image.ok());
            return image.value();
        };
        const auto original = render_order({"shadows", "volumetric_fog", "prepass", "ssao"}, -0.4F);
        const auto first =
            render_order({"prepass", "ssao", "shadows", "volumetric_fog"}, 0.4F, true);
        const auto standard = render_order({"shadows", "volumetric_fog", "prepass", "ssao"}, 0.4F);
        const auto interleaved =
            render_order({"shadows", "prepass", "ssao", "volumetric_fog"}, 0.4F);
        CHECK(max_diff(original, standard) > 20);
        CHECK(max_diff(standard, first) <= 1);
        CHECK(max_diff(standard, interleaved) <= 1);
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
    };
    run(*render::create_software_device());
    if (auto gpu = slash::test::gpu_device()) {
        run(*gpu);
    }
}

TEST_CASE("SSR reflects the ordered opaque result on the first frame") {
    const auto render_floor = [](render::RenderDevice& device, bool ssr, bool reversed) {
        const auto target =
            device.create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        const auto quad = device.create_mesh(make_quad(-0.5F, 0.5F, -0.5F, 0.5F, 0.0F), {});
        REQUIRE(quad.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0, 1.0F, 2.5F}, {0, 0.3F, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.ssr.enabled = ssr;
        scene.ssr.settings.half_size = false;
        scene.subsurface = {
            .quality = render::SubsurfaceQuality::High, .scale = 0.45F, .depth_scale = 0.0F};
        scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
        scene.lights.push_back(
            {.type = render::LightType::Directional, .energy = 1.0F, .direction = {0, 0, -1}});
        scene.lights.push_back({.type = render::LightType::Omni,
                                .color = {1.0F, 0.12F, 0.08F},
                                .energy = 0.45F,
                                .position = {-0.1F, 0.45F, -0.25F},
                                .range = 0.6F});
        if (reversed) {
            scene.pipeline_order = resolve_order({"mesh_blend", "subsurface"});
        }
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        constexpr render::Mat4 kFloor{4, 0, 0, 0, 0, 0, -4, 0, 0, 4, 0, 0, 0, 0, 0, 1};
        constexpr render::Mat4 kLeft{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -0.9F, 1, -0.5F, 1};
        constexpr render::Mat4 kRight{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, 1, 1, -0.45F, 1};
        const render::Material3D floor{
            .metallic = 1.0F, .roughness = 0.05F, .cull = render::CullMode::Disabled};
        render::Material3D red;
        red.cull = render::CullMode::Disabled;
        red.albedo = {0.85F, 0.1F, 0.05F, 1.0F};
        red.subsurface = 1.0F;
        red.mesh_blend = {.enabled = true, .id = 1, .size = 0.25F};
        auto blue = red;
        blue.albedo = {0.05F, 0.1F, 0.95F, 1.0F};
        blue.mesh_blend.id = 2;
        REQUIRE(device.draw_mesh(quad.value(), kFloor, floor).ok());
        REQUIRE(device.draw_mesh(quad.value(), kLeft, red).ok());
        REQUIRE(device.draw_mesh(quad.value(), kRight, blue).ok());
        REQUIRE(device.end_frame().ok());
        const auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_texture(target.value());
        device.destroy_mesh(quad.value());
        return image.value();
    };
    const auto difference = [](const render::Image& a, const render::Image& b) {
        int signal = 0;
        for (std::size_t y = 39; y < 53; ++y) {
            for (std::size_t x = 27; x < 37; ++x) {
                for (std::size_t c = 0; c < 3; ++c) {
                    const auto at = (y * 64 + x) * 4 + c;
                    signal += std::abs(int{a.pixels.at(at)} - int{b.pixels.at(at)});
                }
            }
        }
        return signal;
    };
    const auto run = [&](render::RenderDevice& device) {
        const auto off = render_floor(device, false, false);
        const auto off_reversed = render_floor(device, false, true);
        const auto normal = render_floor(device, true, false);
        const auto reversed = render_floor(device, true, true);
        CHECK(difference(off, off_reversed) == 0);
        CHECK(difference(normal, off) > 1000);
        CHECK(difference(normal, reversed) > 100);
        return std::pair{normal, reversed};
    };
    const auto expected = run(*render::create_software_device());
    if (auto gpu = slash::test::gpu_device()) {
        const auto actual = run(*gpu);
        CHECK(difference(expected.first, actual.first) < 420);
        CHECK(difference(expected.second, actual.second) < 420);
    }
}
