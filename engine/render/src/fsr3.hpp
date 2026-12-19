// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "fsr2.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_fsr3(const Scene3D& scene) {
    return uses_fsr2(scene) && scene.fsr2.has_value() && scene.fsr2->fsr3;
}

struct Fsr3Uniforms {
    Fsr2Uniforms fsr2{};
    Float4 previous{};
};
static_assert(sizeof(Fsr3Uniforms) == 160);

[[nodiscard]] Fsr3Uniforms fsr3_uniforms(const Fsr2Frame& frame,
                                         const std::array<float, 2>& previous_jitter);

[[nodiscard]] std::array<std::uint32_t, 2> fsr3_half_size(std::uint32_t render_width,
                                                          std::uint32_t render_height);
inline constexpr std::uint32_t kFsr3ShadingLevels = 3;
[[nodiscard]] std::array<std::uint32_t, 2>
fsr3_level_size(std::uint32_t render_width, std::uint32_t render_height, std::uint32_t level);

struct Fsr3History {
    std::vector<float> color;
    std::vector<float> accumulation;
    std::vector<float> luma;
    std::vector<float> luma_history;
};

void run_fsr3(const Fsr3Uniforms& uniforms, const Fsr2Inputs& inputs, Fsr3History& history,
              std::span<float> out);

}
