// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace slash::render {

// NOLINTNEXTLINE(performance-enum-size): matches shader.hpp's declaration
enum class ShaderId : std::uint32_t;
// NOLINTNEXTLINE(performance-enum-size): matches device.hpp's declaration
enum class TextureId : std::uint32_t;

enum class EffectCallback : std::uint8_t {
    PreOpaque,
    PostOpaque,
    PostSky,
    PreTransparent,
    PostTransparent,
    PostUpscale,
    PostTonemap
};
inline constexpr std::size_t kEffectCallbacks = 7;

inline constexpr std::uint32_t kCompositorTextures = 4;
inline constexpr std::size_t kMaxCompositorEffects = 16;

struct CompositorEffect3D {
    ShaderId shader{};
    EffectCallback callback = EffectCallback::PostTransparent;
    std::array<std::array<float, 4>, 32> constants{};
    std::array<TextureId, kCompositorTextures> textures{};
    bool normal_roughness = false;

    bool operator==(const CompositorEffect3D&) const = default;
};

struct CompositorUniforms {
    std::array<std::array<float, 4>, 32> constants{};
    std::array<float, 16> projection{};
    std::array<float, 16> inv_projection{};
    std::array<float, 16> view{};
    std::array<float, 16> inv_view{};
    std::array<float, 4> screen{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(CompositorUniforms) == 800);

namespace cpu_compositor {
inline constexpr std::uint32_t kFragCoord = 0;
inline constexpr std::uint32_t kOutColor = 0;
inline constexpr std::uint32_t kScreenBinding = 0;
inline constexpr std::uint32_t kDepthBinding = 1;
inline constexpr std::uint32_t kNormalBinding = 2;
inline constexpr std::uint32_t kFirstParamBinding = 3;
}

}
