// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "checks.hpp"

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;
using Float3 = std::array<float, 3>;

inline constexpr std::size_t kGlowLevels = 4;

enum class PostPass : std::uint8_t { GlowFilter, GlowDownsample, GlowUpsample, Post };

inline constexpr std::uint32_t kCorrection1D = 1;
inline constexpr std::uint32_t kCorrection3D = 2;

struct PostUniforms {
    Float4 pixel{};
    Float4 glow{};
    Float4 grade{};
    Float4 adjust{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(PostUniforms) == 80);

[[nodiscard]] bool post_processes(const PostProcess& post);

[[nodiscard]] float color_stage(const Scene3D& scene);

struct PostSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
[[nodiscard]] std::array<PostSize, kGlowLevels> glow_sizes(std::uint32_t width,
                                                           std::uint32_t height);

[[nodiscard]] std::uint32_t correction_kind(std::uint32_t width, std::uint32_t height);

[[nodiscard]] PostUniforms post_uniforms(const PostProcess& post, PostPass pass,
                                         std::uint32_t width, std::uint32_t height,
                                         std::uint32_t lut_width = 0, std::uint32_t lut_height = 0);

[[nodiscard]] Float3 srgb_to_linear(const Float3& color);
[[nodiscard]] Float3 linear_to_srgb(const Float3& color);
[[nodiscard]] Float3 tonemap(const Float3& color, float white, Tonemapper tonemapper);

void run_post_pass(const PostUniforms& uniforms, const Image& source, const Image& glow,
                   const Image& lut, Image& target);

template <typename Known, typename SizeOf>
[[nodiscard]] Result<void> check_post(const PostProcess& post, TextureId target, const Known& known,
                                      const SizeOf& size_of) {
    if (static_cast<std::size_t>(post.tonemapper) >= kTonemapperNames.size()) {
        return make_error(ErrorCode::InvalidArgument, "a scene's tonemapper is one of five");
    }
    if (static_cast<std::size_t>(post.glow_blend_mode) >= kGlowBlendModeNames.size()) {
        return make_error(ErrorCode::InvalidArgument, "a scene's glow blend mode is one of five");
    }
    for (const float value :
         {post.exposure, post.white, post.agx_contrast, post.glow_intensity, post.glow_strength,
          post.glow_mix, post.glow_bloom, post.glow_hdr_threshold, post.glow_hdr_scale,
          post.glow_hdr_luminance_cap, post.brightness, post.contrast, post.saturation}) {
        if (!std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scene's tonemap, glow and adjustment numbers are finite");
        }
    }
    for (const float level : post.glow_levels) {
        if (!std::isfinite(level) || level < 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scene's glow levels are finite and at least 0");
        }
    }
    for (const float value : {post.auto_exposure_scale, post.auto_exposure_min,
                              post.auto_exposure_max, post.auto_exposure_adjust}) {
        if (!std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scene's auto exposure numbers are finite");
        }
    }
    if (post.color_correction == TextureId::None) {
        return {};
    }
    if (post.adjustments && post.color_correction == target) {
        return make_error(ErrorCode::InvalidArgument,
                          "color correction cannot sample the current render target");
    }
    if (!known(post.color_correction)) {
        return unknown_texture(post.color_correction);
    }
    const auto [width, height] = size_of(post.color_correction);
    if (correction_kind(width, height) == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a color correction texture is 1 texel tall, or as wide as its height "
                          "squared, not " +
                              std::to_string(width) + "x" + std::to_string(height));
    }
    return {};
}

}
