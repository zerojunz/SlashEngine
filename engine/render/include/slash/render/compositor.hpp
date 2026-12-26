// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

enum class DepthCompare : std::uint8_t {
    Never,
    Less,
    LessEqual,
    Equal,
    GreaterEqual,
    Greater,
    NotEqual,
    Always
};

[[nodiscard]] std::string_view depth_compare_name(DepthCompare compare);
[[nodiscard]] std::optional<DepthCompare> parse_depth_compare(std::string_view name);

enum class MeshPassQueue : std::uint8_t { Opaque, Transparent, All };

[[nodiscard]] std::string_view mesh_pass_queue_name(MeshPassQueue queue);
[[nodiscard]] std::optional<MeshPassQueue> parse_mesh_pass_queue(std::string_view name);

inline constexpr std::uint32_t kCompositorTextures = 4;
inline constexpr std::size_t kMaxCompositorEffects = 16;
inline constexpr std::size_t kMaxCompositorTextures = 16;
inline constexpr std::size_t kMaxCompositorOutputs = 4;
inline constexpr std::uint32_t kMaxMeshPasses = 16;
inline constexpr std::int32_t kCompositorOutputNone = -2;
inline constexpr std::int32_t kCompositorOutputScreen = -1;

enum class CompositorTextureFormat : std::uint8_t { Rgba16f, Rgba8, Rg16f, R16f, R8 };

enum class CompositorSizeSpace : std::uint8_t { Scene, Output };

enum class CompositorFilter : std::uint8_t { Linear, Nearest };

struct CompositorTextureDesc {
    std::string name;
    CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
    CompositorSizeSpace size_space = CompositorSizeSpace::Scene;
    CompositorFilter filter = CompositorFilter::Linear;
    float scale = 1.0F;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool history = false;

    bool operator==(const CompositorTextureDesc&) const = default;
};

struct CompositorEffect3D {
    ShaderId shader{};
    EffectCallback callback = EffectCallback::PostTransparent;
    std::array<std::array<float, 4>, 32> constants{};
    std::array<TextureId, kCompositorTextures> textures{};
    bool normal_roughness = false;
    std::array<std::int32_t, kCompositorTextures> named_textures{-1, -1, -1, -1};
    std::array<std::int32_t, kMaxCompositorOutputs> outputs{
        kCompositorOutputScreen, kCompositorOutputNone, kCompositorOutputNone,
        kCompositorOutputNone};
    std::uint32_t output_count = 1;
    std::uint32_t order = 0;

    bool operator==(const CompositorEffect3D&) const = default;
};

struct CompositorUniforms {
    std::array<std::array<float, 4>, 32> constants{};
    std::array<float, 16> projection{};
    std::array<float, 16> inv_projection{};
    std::array<float, 16> view{};
    std::array<float, 16> inv_view{};
    std::array<float, 4> screen{};
    std::array<float, 4> target{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(CompositorUniforms) == 816);

namespace cpu_compositor {
inline constexpr std::uint32_t kFragCoord = 0;
inline constexpr std::uint32_t kOutColor = 0;
inline constexpr std::uint32_t kScreenBinding = 0;
inline constexpr std::uint32_t kDepthBinding = 1;
inline constexpr std::uint32_t kNormalBinding = 2;
inline constexpr std::uint32_t kFirstParamBinding = 3;
}

}
