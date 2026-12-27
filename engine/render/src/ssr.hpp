// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "compositor.hpp"
#include "post_shading.hpp"
#include "ssao.hpp"
#include "taa.hpp"

#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_ssr(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && scene.ssr.enabled;
}

[[nodiscard]] inline bool uses_prepass(const Scene3D& scene, TextureId target) {
    return uses_ssao(scene) || uses_ssr(scene) || uses_motion_vectors(scene, target) ||
           effects_need_normals(scene);
}

enum class SsrPass : std::uint8_t {
    DownsampleDepth,
    DownsampleNormals,
    CopyDepth,
    Hiz,
    CopyLevels,
    Trace,
    FilterRows,
    FilterColumns,
    Resolve,
    Mip,
    LastFrame,
};
[[nodiscard]] std::string_view ssr_pass_name(SsrPass pass);

inline constexpr std::uint32_t kSsrMaxLevels = 16;
inline constexpr std::uint32_t kSsrHiz = 0;
inline constexpr std::uint32_t kSsrColor = 16;
inline constexpr std::uint32_t kSsrRows = 32;
inline constexpr std::uint32_t kSsrNormalsHalf = 48;
inline constexpr std::uint32_t kSsrMipLevel = 49;
inline constexpr std::uint32_t kSsrFinal = 50;
inline constexpr std::uint32_t kSsrTextures = 51;
inline constexpr std::uint32_t kSsrDepthBuffer = 51;
inline constexpr std::uint32_t kSsrNormals = 52;
inline constexpr std::uint32_t kSsrHizMips = 53;
inline constexpr std::uint32_t kSsrColorMips = 54;
inline constexpr std::uint32_t kSsrLastFrame = 55;
inline constexpr std::uint32_t kSsrWorld = 56;
inline constexpr std::uint32_t kSsrUnbound = 57;

enum class SsrFormat : std::uint8_t { R32F, RGBA8, RGBA16F, RGBA32F, R8 };
[[nodiscard]] SsrFormat ssr_format(std::uint32_t texture);
[[nodiscard]] std::uint32_t ssr_channels(SsrFormat format);

inline constexpr std::uint32_t kSsrSlots = 8;

struct SsrStep {
    SsrPass pass = SsrPass::CopyDepth;
    std::uint32_t level = 0;
    std::uint32_t target = 0;
    std::array<std::uint32_t, kSsrSlots> slots{};
};

struct SsrPlan {
    std::array<PostSize, kSsrTextures> sizes{};
    PostSize size{};
    std::uint32_t levels = 1;
    std::vector<SsrStep> steps;
};
[[nodiscard]] SsrPlan ssr_plan(const SsrSettings& settings, std::uint32_t width,
                               std::uint32_t height);
[[nodiscard]] SsrStep ssr_last_frame_step();

struct SsrCamera {
    Mat4 projection{};
    Mat4 camera{};
};
[[nodiscard]] SsrCamera ssr_camera(const Scene3D& scene);

struct SsrUniforms {
    std::array<std::uint32_t, 4> options{};
    std::array<std::uint32_t, 4> sizes{};
    std::array<std::uint32_t, 4> frame{};
    std::array<std::uint32_t, 4> steps{};
    Float4 fade{};
    Mat4 projection{};
    Mat4 inv_projection{};
    Mat4 reprojection{};
};
static_assert(sizeof(SsrUniforms) == 272);
inline constexpr std::uint32_t kSsrOddWidth = 1;
inline constexpr std::uint32_t kSsrOddHeight = 2;
inline constexpr std::uint32_t kSsrOrthogonal = 4;

[[nodiscard]] SsrUniforms ssr_uniforms(const Ssr3D& ssr, const SsrStep& step,
                                       const SsrCamera& camera, const SsrCamera& last,
                                       std::uint32_t width, std::uint32_t height);

struct SsrImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t channels = 1;
    std::vector<float> values;
};

struct SsrInputs {
    std::span<const float> depth;
    const SsrImage* normals = nullptr;
    const SsrImage* last_frame = nullptr;
    const SsrImage* world = nullptr;
};

void run_ssr_pass(const SsrUniforms& uniforms, const SsrStep& step,
                  std::span<const SsrImage> textures, const SsrInputs& inputs, SsrImage& target);
[[nodiscard]] SsrImage run_ssr(const Ssr3D& ssr, const SsrCamera& camera, const SsrCamera& last,
                               std::uint32_t width, std::uint32_t height, const SsrInputs& inputs);
[[nodiscard]] SsrImage ssr_last_frame(const SsrSettings& settings, std::uint32_t width,
                                      std::uint32_t height, std::span<const float> world);

}
