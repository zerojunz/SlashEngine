#pragma once

#include "particle_layout.hpp"

#include "slash/render/particles3d.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kCurves3D = kParticleParams + 3 + 12;
inline constexpr std::uint32_t kCurveCountsAt3D = 20;
inline constexpr std::uint32_t kGradientCountsAt3D = kCurveCountsAt3D + ((kCurves3D + 3) / 4);
inline constexpr std::uint32_t kCurvesAt3D = kGradientCountsAt3D + 1;
inline constexpr std::uint32_t kGradientsAt3D = kCurvesAt3D + (kCurves3D * kCurveWords);
inline constexpr std::uint32_t kPointsAt3D = kGradientsAt3D + (2 * kGradientWords);
inline constexpr std::uint32_t kPointWords3D = 3;
static_assert(kCurves3D == 30 && kGradientCountsAt3D == 28 && kCurvesAt3D == 29);
static_assert(kGradientsAt3D == 509 && kPointsAt3D == 589);
inline constexpr std::uint32_t kProcessAlignY = 1U;
inline constexpr std::uint32_t kProcessRotateY = 2U;
inline constexpr std::uint32_t kProcessDisableZ = 4U;
inline constexpr std::uint32_t kProcessDampingAsFriction = 8U;
inline constexpr std::uint32_t kProcessTurbulence = 16U;
inline constexpr std::uint32_t kProcessDirectionalGlobal = 32U;
inline constexpr std::uint32_t kProcessAttractors = 64U;
inline constexpr std::uint32_t kProcessCollisionUseScale = 128U;
inline constexpr std::uint32_t kProcessCollisionRigid = 256U;
inline constexpr std::uint32_t kProcessCollisionHide = 512U;
inline constexpr std::uint32_t kStepWords3D = 8;
inline constexpr std::uint32_t kStepAttractorShift = 8;
inline constexpr std::uint32_t kStepColliderShift = 16;
inline constexpr std::uint32_t kAttractorWords3D = 5;
inline constexpr std::uint32_t kColliderWords3D = 5;

void pack_particle_process_3d(const ParticleProcess3D& process, std::vector<Word>& out);
void pack_particle_steps_3d(std::span<const ParticleStep3D> steps, std::vector<Word>& out);
void pack_particle_vertices_3d(std::span<const Vertex3D> vertices, std::vector<Word>& out);

inline constexpr std::uint32_t kVertexWords3D = 15;
static_assert(sizeof(Vertex3D) == std::size_t{kVertexWords3D} * 4);

struct ProcessUniforms3D {
    std::uint32_t amount = 0;
    std::uint32_t material = 0;
    std::uint32_t steps = 0;
    std::uint32_t step_count = 0;
    std::uint32_t reset = 0;
    float phase_step = 0.0F;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
};

struct SortUniforms3D {
    std::uint32_t amount = 0;
    std::uint32_t size = 0;
    std::uint32_t j = 0;
    std::uint32_t k = 0;
    std::uint32_t stage = 0;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
    std::array<float, 4> sort_direction{};
};

[[nodiscard]] std::vector<std::array<std::uint32_t, 2>> bitonic_steps(std::uint32_t size);
[[nodiscard]] std::uint32_t sort_size(std::uint32_t amount);

struct StagesUniforms3D {
    std::uint32_t amount = 0;
    std::uint32_t size = 0;
    std::uint32_t stage = 0;
    std::uint32_t max_neighbors = 0;
    std::uint32_t seed = 0;
    std::uint32_t flat = 0;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
    float neighbor_radius = 0.0F;
    float separation = 0.0F;
    float cohesion = 0.0F;
    float alignment = 0.0F;
    float curl_strength = 0.0F;
    float curl_scale = 0.0F;
    float curl_time = 0.0F;
    float drag = 0.0F;
    float min_speed = 0.0F;
    float max_speed = 0.0F;
    float delta = 0.0F;
    float pad2 = 0.0F;
};
static_assert(sizeof(StagesUniforms3D) == 80);

[[nodiscard]] StagesUniforms3D stages_uniforms_3d(const ParticleStep3D& step, std::uint32_t amount,
                                                  bool flat);

[[nodiscard]] bool steps_have_stages(std::span<const ParticleStep3D> steps);

struct MeshUniforms3D {
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> look{};
    std::array<float, 4> frames{};
    std::array<std::array<float, 4>, 3> transform{};
    std::array<std::array<float, 4>, 3> camera{};
    std::array<float, 4> sort_direction{};
    std::array<float, 4> align_up{};
    std::array<float, 4> uv{};
};
inline constexpr std::uint32_t kMeshKeepScale = 1U;
inline constexpr std::uint32_t kMeshAnimLoop = 2U;
inline constexpr std::uint32_t kMeshSorted = 4U;
inline constexpr std::uint32_t kMeshLifetime = 8U;
inline constexpr std::uint32_t kMeshReverseLifetime = 16U;
inline constexpr std::uint32_t kParticleThreads3D = 64;

[[nodiscard]] std::array<std::uint32_t, 2> mesh_groups(std::uint32_t threads);
[[nodiscard]] MeshUniforms3D mesh_uniforms_3d(const ParticleMeshDraw3D& draw, std::uint32_t amount,
                                              std::uint32_t corners, std::uint32_t source_at);

}
