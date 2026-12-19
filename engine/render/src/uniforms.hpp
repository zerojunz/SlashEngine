#pragma once

#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace slash::render::detail {

struct ProgramUniforms {
    std::array<Instruction, kMaxInstructions> code{};
    std::array<std::array<float, 4>, kMaxConstants> constants{};
    std::array<float, 4> texel{};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::int32_t, 4> shading{};
    std::array<float, 4> specular{};
    std::array<float, 4> field{};
    std::array<std::int32_t, 4> layer{};
    std::array<float, 4> ambient{};
    std::array<float, 4> to_lights_x{};
    std::array<float, 4> to_lights_y{};
};
static_assert(sizeof(ProgramUniforms) == 1680);

struct VertexProgramUniforms {
    std::array<std::array<float, 4>, kMaxConstants> constants{};
    std::array<float, 4> texel{};
};
static_assert(sizeof(VertexProgramUniforms) == 528);

struct LightUniform {
    std::array<float, 4> color{};
    std::array<float, 4> position{};
    std::array<float, 4> texture_u{};
    std::array<float, 4> texture_v{};
    std::array<float, 4> atlas{};
    std::array<float, 4> shadow{};
    std::array<float, 4> shadow_origin{};
    std::array<float, 4> shadow_color{};
    std::array<std::uint32_t, 4> flags{};
    std::array<std::int32_t, 4> range{};
};
static_assert(sizeof(LightUniform) == 160);

struct LightsUniforms {
    std::array<std::uint32_t, 4> count{};
    std::array<LightUniform, kMaxLights> lights{};
};
static_assert(sizeof(LightsUniforms) == 16 + (160 * kMaxLights));

inline constexpr std::size_t kMaterialSamplers = kMaterialTextureSlots + 4;

[[nodiscard]] bool uses_material_shader(const Material& material);

[[nodiscard]] ProgramUniforms program_uniforms(const Material& material,
                                               const std::array<float, 4>& texel);

[[nodiscard]] VertexProgramUniforms vertex_program_uniforms(const Material& material,
                                                            const std::array<float, 4>& texel);
[[nodiscard]] LightsUniforms lights_uniforms(const Lighting& lighting);

}
