
#pragma once

#include "slash/render/texture_graph.hpp"

#include <array>
#include <cmath>
#include <cstdint>

namespace slash::render::detail {

inline constexpr std::uint32_t kGraphGroup = 8;

struct GraphUniforms {
    std::array<std::uint32_t, 4> head{};
    std::array<std::uint32_t, 4> more{};
    std::array<float, kGraphParams> params{};
};
static_assert(sizeof(GraphUniforms) == 224);

[[nodiscard]] inline GraphUniforms graph_uniforms(const TextureGraphProgram& program,
                                                  const GraphPass& pass) {
    GraphUniforms uniforms;
    uniforms.head = {static_cast<std::uint32_t>(pass.op), program.width, program.height,
                     program.tiling ? 1U : 0U};
    for (std::uint32_t k = 0; k < kGraphInputs; ++k) {
        if (pass.in.at(k) != kNoGraphSlot) {
            uniforms.more[0] |= 1U << k;
        }
    }
    if (pass.op == GraphOp::Image) {
        const GraphImage& image =
            program.images.at(static_cast<std::size_t>(std::lround(pass.params[0])));
        uniforms.more[1] = image.width;
        uniforms.more[2] = image.height;
    }
    uniforms.params = pass.params;
    return uniforms;
}

[[nodiscard]] inline const GraphImage* graph_image(const TextureGraphProgram& program,
                                                   const GraphPass& pass) {
    if (pass.op != GraphOp::Image) {
        return nullptr;
    }
    return &program.images.at(static_cast<std::size_t>(std::lround(pass.params[0])));
}

[[nodiscard]] inline std::array<std::uint32_t, 2> graph_groups(const TextureGraphProgram& program) {
    return {(program.width + kGraphGroup - 1) / kGraphGroup,
            (program.height + kGraphGroup - 1) / kGraphGroup};
}

}
