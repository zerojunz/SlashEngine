// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "post_shading.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

enum class ForwardPass : std::uint8_t {
    GlowFirst,
    GlowNext,
    Tonemap,
    LuminanceFirst,
    Luminance,
    LuminanceFinal,
    DofSize,
    DofBox,
    DofHexagon,
    DofCircle,
    DofComposite,
    MotionBlur
};

inline constexpr std::uint32_t kForwardPostTextures = 6 + kMaxGlowLevels;
inline constexpr std::uint32_t kBrightnessSlot = 2 + kMaxGlowLevels;
inline constexpr std::uint32_t kLuminanceSourceSlot = 3 + kMaxGlowLevels;
inline constexpr std::uint32_t kDepthSlot = 4 + kMaxGlowLevels;
inline constexpr std::uint32_t kDofWorldSlot = 5 + kMaxGlowLevels;

inline constexpr std::uint32_t kDofFar = 1;
inline constexpr std::uint32_t kDofNear = 2;
inline constexpr std::uint32_t kDofPhysicalFar = 4;
inline constexpr std::uint32_t kDofPhysicalNear = 8;
inline constexpr std::uint32_t kDofHalf = 16;
inline constexpr std::uint32_t kDofSecond = 32;
inline constexpr std::uint32_t kDofToWorld = 64;
inline constexpr std::uint32_t kDofJitter = 128;

inline constexpr std::uint32_t kForwardAutoExposure = 16;
inline constexpr float kMinLuminance = 0.0001F;

inline constexpr int kMaxFlareGhosts = 8;
inline constexpr std::uint32_t kGrainSeedMask = 0xFFFFFFU;

struct ForwardPostUniforms {
    Float4 target{};
    Float4 glow{};
    Float4 glow_first{};
    Float4 levels_low{};
    Float4 levels_high{};
    Float4 tonemap{};
    Float4 tonemapper{};
    Float4 adjust{};
    Float4 exposure{};
    Float4 source{};
    std::array<std::uint32_t, 4> options{};
    Float4 dof{};
    Float4 dof_blur{};
    Float4 dof_depth{};
    Float4 dof_jitter{};
    std::array<std::uint32_t, 4> dof_options{};
    Float4 lens{};
    Float4 flare{};
    Float4 motion{};
    std::array<Float4, 4> reprojection{};
};
static_assert(sizeof(ForwardPostUniforms) == 368);

struct HdrImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> pixels;
};

[[nodiscard]] float round_half(float value);

[[nodiscard]] Float4 forward_clear(const Color& clear);

struct GlowPlan {
    std::uint32_t count = 0;
    std::array<PostSize, kMaxGlowLevels> sizes{};
};
[[nodiscard]] GlowPlan forward_glow_plan(const PostProcess& post, std::uint32_t width,
                                         std::uint32_t height);

[[nodiscard]] std::vector<PostSize> luminance_plan(std::uint32_t width, std::uint32_t height);

[[nodiscard]] ForwardPostUniforms
forward_post_uniforms(const PostProcess& post, ForwardPass pass, std::uint32_t target_width,
                      std::uint32_t target_height, std::uint32_t frame_width,
                      std::uint32_t frame_height, std::uint32_t lut_width = 0,
                      std::uint32_t lut_height = 0, bool horizontal = false);
[[nodiscard]] ForwardPostUniforms luminance_uniforms(const PostProcess& post, ForwardPass pass,
                                                     PostSize source, PostSize target,
                                                     bool last = false);

enum class DofTexture : std::uint8_t { World, Sized, Secondary, Half0, Half1, Out };

struct DofStep {
    ForwardPass pass = ForwardPass::DofSize;
    DofTexture source = DofTexture::World;
    DofTexture target = DofTexture::Sized;
    PostSize size{};
    bool second = false;
};

[[nodiscard]] bool uses_dof(const PostProcess& post);

[[nodiscard]] std::vector<DofStep> dof_plan(const PostProcess& post, std::uint32_t width,
                                            std::uint32_t height);

[[nodiscard]] ForwardPostUniforms dof_uniforms(const PostProcess& post, const DofStep& step,
                                               const std::array<float, 16>& projection,
                                               PostSize depth = {});

[[nodiscard]] bool uses_motion_blur(const Scene3D& scene);
inline constexpr std::uint32_t kMotionBlurSamples = 8;
[[nodiscard]] ForwardPostUniforms motion_blur_uniforms(const PostProcess& post, std::uint32_t width,
                                                       std::uint32_t height,
                                                       const std::array<Float4, 4>& reprojection,
                                                       PostSize depth = {},
                                                       bool without_motion = false);

struct LuminanceImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> values;
};

void run_forward_glow_pass(const ForwardPostUniforms& uniforms, const HdrImage& source,
                           HdrImage& target, float luminance = 1.0F);
void run_forward_tonemap_pass(const ForwardPostUniforms& uniforms, const HdrImage& world,
                              std::span<const HdrImage> levels, const Image& lut, Image& target,
                              float luminance = 1.0F);
void run_luminance_pass(const ForwardPostUniforms& uniforms, const HdrImage& world,
                        LuminanceImage& target);
void run_luminance_pass(const ForwardPostUniforms& uniforms, const LuminanceImage& source,
                        float previous, LuminanceImage& target);
void run_dof_size_pass(const ForwardPostUniforms& uniforms, const HdrImage& world,
                       std::span<const float> depth, HdrImage& target);
void run_dof_blur_pass(const ForwardPostUniforms& uniforms, const HdrImage& source,
                       const HdrImage& world, HdrImage& target);
void run_dof_composite_pass(const ForwardPostUniforms& uniforms, const HdrImage& world,
                            std::span<const float> depth, const HdrImage& bokeh, HdrImage& target);
void run_motion_blur_pass(const ForwardPostUniforms& uniforms, const HdrImage& world,
                          std::span<const float> depth, std::span<const float> motion,
                          HdrImage& target);

}
