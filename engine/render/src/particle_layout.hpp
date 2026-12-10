#pragma once

#include "slash/render/particles.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// How the GPU device hands a process material and steps to shaders/particles_process.hlsl, and a
// draw to particles_draw.hlsl: as 16-byte words of 32-bit values, floats as their bits. The
// shaders read them at the same places; a change here goes there too.
namespace slash::render::detail {

using Word = std::array<std::uint32_t, 4>;

// A process material's words: a header, the curves, the gradients, two words a point, then its
// particle graphs, if it has any, where word 2's w says: a word of {start code, start constants,
// process code, process constants} counts, one of {start outputs, process outputs, 0, 0}, then
// each program's instructions, a word each, and constants, start's first.
inline constexpr std::uint32_t kCurveWords = kMaxParticleCurvePoints / 2; // two points a word
// The parameters' curves, then velocity_limit_curve, alpha_curve and emission_curve.
inline constexpr std::uint32_t kCurves = kParticleParams + 3;
inline constexpr std::uint32_t kGradientWords =
    (kMaxParticleCurvePoints / 4) + kMaxParticleCurvePoints;
// Words 0 to 6 hold the settings, 7 to 14 the parameters' ranges, then a word for every four
// curves' point counts, one for the gradients' stop counts, two for turbulence, one for collision
// and one for sub-emitters.
inline constexpr std::uint32_t kCurveCountsAt = 15;
inline constexpr std::uint32_t kGradientCountsAt = kCurveCountsAt + ((kCurves + 3) / 4);
inline constexpr std::uint32_t kTurbulenceAt = kGradientCountsAt + 1;
inline constexpr std::uint32_t kCollisionAt = kTurbulenceAt + 2;
inline constexpr std::uint32_t kSubEmitterAt = kCollisionAt + 1;
inline constexpr std::uint32_t kCurvesAt = kSubEmitterAt + 1;
inline constexpr std::uint32_t kGradientsAt = kCurvesAt + (kCurves * kCurveWords);
inline constexpr std::uint32_t kPointsAt = kGradientsAt + (2 * kGradientWords);
// The places particles_process.hlsl reads them at.
static_assert(kCurveCountsAt == 15 && kGradientCountsAt == 20 && kTurbulenceAt == 21);
static_assert(kCollisionAt == 23 && kSubEmitterAt == 24 && kCurvesAt == 25);
static_assert(kGradientsAt == 313 && kPointsAt == 393);
// The words before a process material's graphs' programs.
inline constexpr std::uint32_t kGraphHeaderWords = 2;
// A step's words.
inline constexpr std::uint32_t kStepWords = 9;
// A step's flags, in its last word.
inline constexpr std::uint32_t kStepEmitting = 1U;
inline constexpr std::uint32_t kStepFractionalDelta = 2U;
inline constexpr std::uint32_t kStepClear = 4U;

// A chain's emission buffer, which a system's step writes for the next system to take: a header
// {base, count, odd, particles} that particles_emit.hlsl writes, then kEmissionWords a particle:
// {count, offset, keep_velocity, 0}, {origin, velocity} and its basis.
inline constexpr std::uint32_t kEmissionWords = 3;
// The flags of particles_process.hlsl's chain uniform.
inline constexpr std::uint32_t kChainTakes = 1U;
inline constexpr std::uint32_t kChainEmits = 2U;
// Threads in particles_emit.hlsl's one group.
inline constexpr std::uint32_t kEmitThreads = 256;

// Appends a word for every four curves' point counts, words of them, the ones past curves zero.
void pack_curve_counts(std::span<const ParticleCurve* const> curves, std::size_t words,
                       std::vector<Word>& out);
// Appends each curve's points, kCurveWords words a curve, the ones past its size zero.
void pack_curve_points(std::span<const ParticleCurve* const> curves, std::vector<Word>& out);
// Appends the two gradients' offsets and colors, kGradientWords words each.
void pack_gradients(const ParticleGradient& color_ramp, const ParticleGradient& initial_ramp,
                    std::vector<Word>& out);
// Appends a process material's words.
void pack_particle_process(const ParticleProcess& process, std::vector<Word>& out);
// Appends the shapes the steps collide with, each a word {point count, closed, 0, 0} then its
// points two a word, and returns where each of shapes starts (0 for those no step names).
[[nodiscard]] std::vector<std::uint32_t> pack_particle_shapes(std::span<const ParticleStep> steps,
                                                              std::span<const ParticleShape> shapes,
                                                              std::vector<Word>& out);
// Appends steps' words, with shape_at from pack_particle_shapes.
void pack_particle_steps(std::span<const ParticleStep> steps,
                         std::span<const std::uint32_t> shape_at, std::vector<Word>& out);

// The restart phase from one particle to the next, 1 / amount: the CPU divides it for the shader
// too, since Metal's fast division rounds it otherwise.
[[nodiscard]] inline float particle_phase_step(std::uint32_t amount) {
    return 1.0F / static_cast<float>(amount);
}

// particles_process.hlsl's uniforms: offsets are in words.
struct ProcessUniforms {
    std::uint32_t amount = 0;
    std::uint32_t material = 0;
    std::uint32_t steps = 0;
    std::uint32_t step_count = 0;
    std::uint32_t reset = 0;   // clears every particle first
    std::uint32_t chain = 0;   // kChainTakes and kChainEmits
    std::uint32_t trail = 1;   // particles a trail
    std::uint32_t history = 0; // steps before the first to run, which only copies run
    float phase_step = 0.0F;   // particle_phase_step(amount)
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
};

// particles_emit.hlsl's uniforms.
struct EmitUniforms {
    std::uint32_t parents = 0; // particles in the system before
    std::uint32_t size = 0;    // in the sub-emitter
    std::uint32_t tag = 0;     // the sub-emitter's step's cycle, plus 1
    std::uint32_t clear = 0;   // the step starts it over
};

// particles_draw.hlsl's uniforms.
struct DrawUniforms {
    std::array<float, 4> transform_a{}; // ParticleDraw::transform[0..3]
    std::array<float, 4> transform_b{}; // [4], [5], then size
    std::array<float, 4> modulate{};
    std::array<float, 4> look{};           // remainder, hframes, vframes, anim_loop
    std::array<std::uint32_t, 4> counts{}; // amount, order, lifetime_split, first vertex
    std::array<std::uint32_t, 4> trail{};  // trail, subdivisions, trail_steps, step_delta
};

[[nodiscard]] DrawUniforms draw_uniforms(const ParticleDraw& look, std::uint32_t amount,
                                         std::uint32_t trail, std::uint32_t first_vertex);

} // namespace slash::render::detail
