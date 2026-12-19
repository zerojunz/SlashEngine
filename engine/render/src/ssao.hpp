// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "post_shading.hpp"

#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_ssao(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && scene.ssao.enabled;
}

enum class SsaoPass : std::uint8_t {
    Depth,
    Gather,
    GatherBase,
    GatherAdaptive,
    ImportanceGenerate,
    ImportanceA,
    ImportanceB,
    ImportanceRows,
    ImportanceSum,
    BlurPlain,
    BlurSmart,
    BlurWide,
    InterleavePlain,
    InterleaveSmart,
    InterleaveHalf,
};
[[nodiscard]] std::string_view ssao_pass_name(SsaoPass pass);

inline constexpr std::uint32_t kSsaoDepthLevels = 4;
inline constexpr std::uint32_t kSsaoAo = 16;
inline constexpr std::uint32_t kSsaoPong = 20;
inline constexpr std::uint32_t kSsaoImportance = 24;
inline constexpr std::uint32_t kSsaoImportancePong = 25;
inline constexpr std::uint32_t kSsaoRows = 26;
inline constexpr std::uint32_t kSsaoSum = 27;
inline constexpr std::uint32_t kSsaoFinal = 28;
inline constexpr std::uint32_t kSsaoTextures = 29;
inline constexpr std::uint32_t kSsaoDepthBuffer = 29;
inline constexpr std::uint32_t kSsaoNormals = 30;
inline constexpr std::uint32_t kSsaoUnbound = 31;

[[nodiscard]] constexpr std::uint32_t ssao_depth(std::uint32_t slice, std::uint32_t level) {
    return (slice * kSsaoDepthLevels) + level;
}

enum class SsaoFormat : std::uint8_t { R16F, RG8, R8, R32F };
[[nodiscard]] SsaoFormat ssao_format(std::uint32_t texture);
[[nodiscard]] std::uint32_t ssao_channels(SsaoFormat format);

inline constexpr std::uint32_t kSsaoSlots = 12;

struct SsaoStep {
    SsaoPass pass = SsaoPass::Depth;
    std::uint32_t slice = 0;
    std::uint32_t level = 0;
    std::uint32_t target = 0;
    std::array<std::uint32_t, kSsaoSlots> slots{};
};

struct SsaoPlan {
    std::array<PostSize, kSsaoTextures> sizes{};
    std::uint32_t levels = 1;
    std::vector<SsaoStep> steps;
};
[[nodiscard]] SsaoPlan ssao_plan(const SsaoSettings& settings, std::uint32_t width,
                                 std::uint32_t height);

struct SsaoUniforms {
    std::array<std::uint32_t, 4> options{};
    std::array<std::uint32_t, 4> frame{};
    std::array<std::uint32_t, 4> buffers{};
    std::array<std::uint32_t, 4> layout{};
    Float4 pixel{};
    Float4 ndc{};
    Float4 shadow{};
    Float4 fade{};
    Float4 adaptive{};
    Float4 pass_offset{};
    Float4 depth{};
    Float4 blur{};
    Float4 importance{};
    std::array<Float4, 20> rotation{};
};
static_assert(sizeof(SsaoUniforms) == 528);

[[nodiscard]] SsaoUniforms ssao_uniforms(const Ssao3D& ssao, const SsaoStep& step,
                                         const std::array<float, 16>& projection,
                                         std::uint32_t width, std::uint32_t height);

struct SsaoImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t channels = 1;
    std::vector<float> values;
};

struct SsaoInputs {
    std::span<const float> depth;
    const SsaoImage* normals = nullptr;
};

void run_ssao_pass(const SsaoUniforms& uniforms, const SsaoStep& step,
                   std::span<const SsaoImage> textures, const SsaoInputs& inputs,
                   SsaoImage& target);
[[nodiscard]] SsaoImage run_ssao(const Ssao3D& ssao, const std::array<float, 16>& projection,
                                 std::uint32_t width, std::uint32_t height,
                                 const SsaoInputs& inputs);

}
