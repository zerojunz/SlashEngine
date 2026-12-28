// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "forward_post.hpp"
#include "fsr2.hpp"
#include "mesh_shading.hpp"
#include "post_shading.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_taa(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && scene.use_taa && !scene.capture &&
           !uses_fsr2(scene);
}
[[nodiscard]] inline bool requests_frame_generation(const Scene3D& scene) {
    return scene.frame_generation && scene.method == RenderMethod::ForwardPlus && !scene.capture &&
           !scene.path_trace;
}
[[nodiscard]] inline bool uses_frame_generation(const Scene3D& scene, TextureId target) {
    return target != TextureId::None && requests_frame_generation(scene);
}
[[nodiscard]] inline bool uses_motion_vectors(const Scene3D& scene, TextureId target) {
    return uses_taa(scene) || uses_fsr2(scene) || uses_frame_generation(scene, target) ||
           uses_motion_blur(scene);
}

template <typename MeshMap>
void advance_mesh_history(const Frame& frame, bool success, std::span<const MeshDraw> draws,
                          MeshMap& meshes) {
    if (!success || !frame.scene ||
        !(uses_motion_vectors(*frame.scene, frame.target) ||
          requests_frame_generation(*frame.scene))) {
        return;
    }
    for (const MeshDraw& draw : draws) {
        if (const auto found = meshes.find(draw.mesh); found != meshes.end()) {
            found->second.moved = false;
        }
    }
}

inline constexpr std::uint32_t kTaaPhases = 16;
inline constexpr std::uint32_t kTaaSlots = 5;

[[nodiscard]] float halton(std::uint32_t index, std::uint32_t base);
[[nodiscard]] std::array<float, 2> taa_jitter(std::uint64_t frame, std::uint32_t width,
                                              std::uint32_t height);
[[nodiscard]] Mat4 jittered(const Mat4& projection, const std::array<float, 2>& jitter);

[[nodiscard]] MeshCameraUniforms
taa_camera_uniforms(const Scene3D& scene, const std::array<float, 2>& jitter, const Mat4& previous);

[[nodiscard]] std::array<float, 2> motion_vector(const Float4& clip, const Float4& previous);

struct TaaUniforms {
    std::array<std::uint32_t, 4> size{};
    Float4 params{};
};
static_assert(sizeof(TaaUniforms) == 32);
[[nodiscard]] TaaUniforms taa_uniforms(std::uint32_t width, std::uint32_t height);

struct TaaInputs {
    std::span<const float> color;
    std::span<const float> depth;
    std::span<const float> velocity;
    std::span<const float> last_velocity;
    std::span<const float> history;
};
void run_taa(const TaaUniforms& uniforms, const TaaInputs& inputs, std::span<float> out);

}
