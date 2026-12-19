#pragma once

#include "slash/render/particles.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

using Word = std::array<std::uint32_t, 4>;

inline constexpr std::uint32_t kCurveWords = kMaxParticleCurvePoints / 2;
inline constexpr std::uint32_t kCurves = kParticleParams + 3;
inline constexpr std::uint32_t kGradientWords =
    (kMaxParticleCurvePoints / 4) + kMaxParticleCurvePoints;
inline constexpr std::uint32_t kCurveCountsAt = 15;
inline constexpr std::uint32_t kGradientCountsAt = kCurveCountsAt + ((kCurves + 3) / 4);
inline constexpr std::uint32_t kTurbulenceAt = kGradientCountsAt + 1;
inline constexpr std::uint32_t kCollisionAt = kTurbulenceAt + 2;
inline constexpr std::uint32_t kSubEmitterAt = kCollisionAt + 1;
inline constexpr std::uint32_t kCurvesAt = kSubEmitterAt + 1;
inline constexpr std::uint32_t kGradientsAt = kCurvesAt + (kCurves * kCurveWords);
inline constexpr std::uint32_t kPointsAt = kGradientsAt + (2 * kGradientWords);
static_assert(kCurveCountsAt == 15 && kGradientCountsAt == 20 && kTurbulenceAt == 21);
static_assert(kCollisionAt == 23 && kSubEmitterAt == 24 && kCurvesAt == 25);
static_assert(kGradientsAt == 313 && kPointsAt == 393);
inline constexpr std::uint32_t kGraphHeaderWords = 2;
inline constexpr std::uint32_t kStepWords = 9;
inline constexpr std::uint32_t kStepEmitting = 1U;
inline constexpr std::uint32_t kStepFractionalDelta = 2U;
inline constexpr std::uint32_t kStepClear = 4U;

inline constexpr std::uint32_t kEmissionWords = 3;
inline constexpr std::uint32_t kChainTakes = 1U;
inline constexpr std::uint32_t kChainEmits = 2U;
inline constexpr std::uint32_t kEmitThreads = 256;

void pack_curve_counts(std::span<const ParticleCurve* const> curves, std::size_t words,
                       std::vector<Word>& out);
void pack_curve_points(std::span<const ParticleCurve* const> curves, std::vector<Word>& out);
void pack_gradients(const ParticleGradient& color_ramp, const ParticleGradient& initial_ramp,
                    std::vector<Word>& out);
void pack_particle_process(const ParticleProcess& process, std::vector<Word>& out);
[[nodiscard]] std::vector<std::uint32_t> pack_particle_shapes(std::span<const ParticleStep> steps,
                                                              std::span<const ParticleShape> shapes,
                                                              std::vector<Word>& out);
void pack_particle_steps(std::span<const ParticleStep> steps,
                         std::span<const std::uint32_t> shape_at, std::vector<Word>& out);

[[nodiscard]] inline float particle_phase_step(std::uint32_t amount) {
    return 1.0F / static_cast<float>(amount);
}

struct ProcessUniforms {
    std::uint32_t amount = 0;
    std::uint32_t material = 0;
    std::uint32_t steps = 0;
    std::uint32_t step_count = 0;
    std::uint32_t reset = 0;
    std::uint32_t chain = 0;
    std::uint32_t trail = 1;
    std::uint32_t history = 0;
    float phase_step = 0.0F;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
};

struct EmitUniforms {
    std::uint32_t parents = 0;
    std::uint32_t size = 0;
    std::uint32_t tag = 0;
    std::uint32_t clear = 0;
};

struct DrawUniforms {
    std::array<float, 4> transform_a{};
    std::array<float, 4> transform_b{};
    std::array<float, 4> modulate{};
    std::array<float, 4> look{};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> trail{};
};

[[nodiscard]] DrawUniforms draw_uniforms(const ParticleDraw& look, std::uint32_t amount,
                                         std::uint32_t trail, std::uint32_t first_vertex);

}
