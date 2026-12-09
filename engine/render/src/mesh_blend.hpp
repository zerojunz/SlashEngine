#pragma once

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// What every device shares to blend a clustered frame's meshes where they meet
// (Scene3D::mesh_blend, Material3D::mesh_blend): which frames and draws take part, the frame's
// table of blending meshes, the uniforms of shaders/mesh_blend.hlsl and the CPU twin of its pass,
// which the software device runs.
//
// After the opaque meshes and subsurface scattering, the blending meshes draw again where they are
// seen (mesh_blend_id.hlsl: the prepass's fragment stage, so alpha scissor and terrain holes cut
// the same pixels, writing each pixel's slot in the frame's table into an RGBA8 texture: its low
// byte in red, its high byte in green). Then the blend pass reads that texture, the depth and a
// copy of the world: each blending pixel searches around itself, in directions and steps as far
// as its size reaches on screen, for the nearest pixel of another mesh it blends with; the distance
// to that seam in meters, over the pair's size (narrowed on a slope, moved by world-space noise and
// the pair's bias), says how much of the other mesh's color it takes, sampled as far past the seam
// as the pixel is before it, so both sides meet halfway with the same color.
namespace slash::render::detail {

using Float4 = std::array<float, 4>;
using Uint4 = std::array<std::uint32_t, 4>;

// Slots in a frame's table: 0 is no blending mesh, so 511 meshes blend at once; past that, meshes
// alike but for their id share a slot when their reach doesn't touch (mesh_blend_table).
inline constexpr std::uint32_t kMeshBlendSlots = 512;
using render::kMaxMeshBlendDirections;
using render::kMaxMeshBlendRefine;
using render::kMaxMeshBlendSteps;

// Whether a scene's frame blends its meshes: in the clustered renderer, with a quality other than
// disabled, when it is no probe's capture and isn't path traced.
[[nodiscard]] bool uses_mesh_blend(const Scene3D& scene);

// Whether a material draws into the blend's slots: an enabled, opaque or alpha scissor material
// with a size and strength above 0. Devices leave out games' shaders with a vertex() too, which
// place their corners where the blend's pass wouldn't.
[[nodiscard]] bool draws_mesh_blend(const Material3D& material);

// The search a frame's settings ask for: its directions and steps along each, clamped.
struct MeshBlendSearch {
    std::uint32_t directions = 8;
    std::uint32_t steps = 6;
};
[[nodiscard]] MeshBlendSearch mesh_blend_search(const MeshBlendSettings& settings);

// The table of a frame's blending meshes, mesh_blend.hlsl's b1 in space3: for each slot its size,
// sharpness, noise and bias, then its id, layers, mask and strength's bits.
struct MeshBlendRecords {
    std::array<Float4, kMeshBlendSlots> params{};
    std::array<Uint4, kMeshBlendSlots> info{};
};
static_assert(sizeof(MeshBlendRecords) == 16384);

// A blending draw: how it blends and its bounds in the world (the render's space).
struct MeshBlendDraw {
    MeshBlendShading blend;
    std::array<float, 3> low{};
    std::array<float, 3> high{};
};

// A frame's table and each draw's slot in it (0 where it couldn't get one). Draws with equal
// shading share a slot; past 511, a draw shares one whose shading differs only by its id when no
// draw in it comes within the two's size of it (so they would have nothing to blend), else it is
// dropped. The largest size is kept for the search of a size rule other than min.
struct MeshBlendTable {
    MeshBlendRecords records{};
    std::vector<std::uint32_t> slots;
    std::uint32_t used = 0;
    std::uint32_t dropped = 0;
    float largest = 0.0F;
};
[[nodiscard]] MeshBlendTable mesh_blend_table(std::span<const MeshBlendDraw> draws);

// A draw of material whose mesh's own bounds are low to high, placed by transform.
[[nodiscard]] MeshBlendDraw mesh_blend_draw(const Material3D& material,
                                            const std::array<float, 3>& low,
                                            const std::array<float, 3>& high,
                                            const Mat4& transform);

// mesh_blend_id.hlsl's b3 in space3: the draw's slot, in x.
struct MeshBlendIdUniforms {
    Uint4 slot{};
};
// The slot's color in the slots' texture: its low byte in red, its high byte in green, alpha 1.
[[nodiscard]] Float4 mesh_blend_slot_color(std::uint32_t slot);

// mesh_blend.hlsl's b0 in space3.
struct MeshBlendUniforms {
    // The frame's width and height, the directions and the steps along each.
    Uint4 size{};
    // The halvings, the debug view, the curve and the size rule.
    Uint4 options{};
    // The frame's dither seed, 1 for an orthogonal camera, then 0.
    Uint4 frame{};
    // The strength, the slope factor, min_pixels and max_pixels.
    Float4 params{};
    // 1 over the noise's tile, its offset, its fade and the depth tolerance.
    Float4 noise{};
    // Where the distance fade starts and ends, pixels per meter at a clip w of 1 (half the height
    // times the projection's y scale), the largest size in the table.
    Float4 fade{};
    // The inverse projection's rows: clip space to the camera's space.
    std::array<Float4, 4> inv_projection{};
    // The camera's place's rows: its space to the world's (the render's).
    std::array<Float4, 3> inv_view{};
    // The projection's last row, which gives a point's clip w.
    Float4 projection_w{};
    // Each direction's x and y in pixels (y down), turned by the frame with frame_dither.
    std::array<Float4, kMaxMeshBlendDirections> directions{};
};
static_assert(sizeof(MeshBlendUniforms) == 480);

[[nodiscard]] MeshBlendUniforms mesh_blend_uniforms(const Scene3D& scene, std::uint32_t width,
                                                    std::uint32_t height, float largest);

// The blend pass over RGBA pixels, rows top to bottom: world is the frame before it (a copy of the
// world), depth its reversed depth, one value a pixel, and slots the slots' texture, RGBA. Returns
// the pass's RGBA pixels, unrounded.
[[nodiscard]] std::vector<float> run_mesh_blend(const MeshBlendUniforms& uniforms,
                                                const MeshBlendRecords& records,
                                                std::span<const float> world,
                                                std::span<const float> depth,
                                                std::span<const float> slots);

// The 32-bit integer hash mesh_blend.hlsl shares, which keeps its dither and noise the same on
// every device.
[[nodiscard]] std::uint32_t mesh_blend_hash(std::uint32_t value);
// World-space value noise at point, 0 to 1, as mesh_blend.hlsl has it.
[[nodiscard]] float mesh_blend_noise(std::array<float, 3> point);

} // namespace slash::render::detail
