// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render {

inline constexpr std::size_t kGraphParams = 48;
inline constexpr std::size_t kGraphInputs = 4;
inline constexpr std::uint32_t kNoGraphSlot = 0xFFFFFFFFU;
inline constexpr std::uint32_t kMaxGraphSlots = 32;
inline constexpr std::uint32_t kMaxGraphPasses = 512;
inline constexpr std::uint32_t kMaxGraphImages = 64;
inline constexpr std::uint32_t kMaxGraphSize = 4096;
inline constexpr std::uint64_t kMaxGraphBytes = std::uint64_t{1} << 30U;
inline constexpr std::size_t kGraphRampAt = 16;
inline constexpr std::size_t kMaxGraphRampPoints = 6;

enum class GraphOp : std::uint8_t {
    Constant = 0,
    Noise = 1,
    Gradient = 2,
    Shape = 3,
    Bricks = 4,
    Checker = 5,
    Waves = 6,
    Image = 7,

    Levels = 8,
    Invert = 9,
    Clamp = 10,
    GradientMap = 11,
    Hsv = 12,
    Blur = 13,
    Sharpen = 14,
    Warp = 15,
    Transform = 16,
    EdgeDetect = 17,
    Grayscale = 18,
    Threshold = 19,
    Posterize = 20,
    Merge = 21,
    Channels = 22,

    NormalFromHeight = 23,
    AoFromHeight = 24,
    CurvatureFromHeight = 25,

    Blend = 26,
    Math = 27,
    Remap = 28,
};

[[nodiscard]] std::string_view graph_op_name(GraphOp op);

struct GraphPass {
    GraphOp op = GraphOp::Constant;
    std::uint32_t out = 0;
    std::array<std::uint32_t, kGraphInputs> in{kNoGraphSlot, kNoGraphSlot, kNoGraphSlot,
                                               kNoGraphSlot};
    std::array<float, kGraphParams> params{};
};

struct GraphImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> texels;
};

struct TextureGraphProgram {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool tiling = false;
    std::uint32_t slots = 0;
    std::vector<GraphPass> passes;
    std::vector<GraphImage> images;
};

using GraphTexels = std::vector<float>;

[[nodiscard]] Result<void> check_texture_graph(const TextureGraphProgram& program);

[[nodiscard]] std::uint64_t texture_graph_bytes(const TextureGraphProgram& program);

[[nodiscard]] Result<std::vector<GraphTexels>>
run_texture_graph(const TextureGraphProgram& program, std::span<const std::uint32_t> outputs,
                  jobs::Pool* pool = nullptr);

}
