// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "mesh_shading.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_fsr2(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && scene.fsr2.has_value() &&
           scene.fsr2->scale < 1.0F && !scene.capture;
}

[[nodiscard]] std::array<std::uint32_t, 2>
fsr2_render_size(const Scene3D& scene, std::uint32_t width, std::uint32_t height);
[[nodiscard]] std::uint32_t fsr2_phase_count(std::uint32_t render_width,
                                             std::uint32_t display_width);
[[nodiscard]] std::array<float, 2> camera_jitter(std::uint64_t frame, std::uint32_t phases,
                                                 std::uint32_t width, std::uint32_t height);

struct Fsr2Uniforms {
    std::array<std::int32_t, 4> sizes{};
    Float4 jitter_scale{};
    Float4 view_depth{};
    Float4 frame{};
    std::array<std::int32_t, 4> options{};
    std::array<Float4, 4> reprojection{};
};
static_assert(sizeof(Fsr2Uniforms) == 144);

struct Fsr2Frame {
    std::uint32_t render_width = 0;
    std::uint32_t render_height = 0;
    std::uint32_t display_width = 0;
    std::uint32_t display_height = 0;
    std::array<float, 2> jitter{};
    Mat4 projection{};
    Mat4 view_projection{};
    Mat4 previous{};
    float sharpness = 0.2F;
    std::uint32_t frame_index = 0;
    float phases = 0.0F;
};
[[nodiscard]] Fsr2Uniforms fsr2_uniforms(const Fsr2Frame& frame);

inline constexpr float kInvalidMotion = -1.0F;

[[nodiscard]] std::array<Float4, 4> reprojection(const Mat4& view_projection, const Mat4& previous);

[[nodiscard]] std::array<float, 2> derive_motion_vector(const std::array<Float4, 4>& reprojection,
                                                        const std::array<float, 2>& uv,
                                                        float depth);

[[nodiscard]] std::array<std::uint32_t, 2> fsr2_luma_mip_size(std::uint32_t render_width,
                                                              std::uint32_t render_height);

struct Fsr2Clock {
    std::uint32_t frames = 0;
    float phases = 0.0F;
    bool primed = false;

    void advance(std::uint32_t target_phases);
};

struct Fsr2History {
    std::vector<float> color;
    std::vector<float> lock_status;
    std::vector<float> luma_history;
    std::vector<float> dilated_motion;
};

struct Fsr2Inputs {
    std::span<const float> color;
    std::span<const float> depth;
    std::span<const float> motion;
};

void run_fsr2_rcas(const Fsr2Uniforms& uniforms, std::span<const float> color,
                   std::span<float> out);

[[nodiscard]] std::vector<float> run_fsr2_dilate(const Fsr2Uniforms& uniforms,
                                                 const Fsr2Inputs& inputs);

void run_fsr2(const Fsr2Uniforms& uniforms, const Fsr2Inputs& inputs, Fsr2History& history,
              std::span<float> out);

}
