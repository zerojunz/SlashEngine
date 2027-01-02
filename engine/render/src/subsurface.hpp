// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;

[[nodiscard]] bool uses_subsurface(const Scene3D& scene);

[[nodiscard]] bool draws_subsurface(const Material3D& material);

[[nodiscard]] std::uint32_t subsurface_samples(SubsurfaceQuality quality);

[[nodiscard]] double burley_profile(double r, double d);

[[nodiscard]] double burley_cdf(double r, double d);

[[nodiscard]] std::array<float, 16> burley_radii(int samples);

struct SubsurfaceUniforms {
    std::array<std::uint32_t, 4> size{};
    Float4 params{};
    Float4 projection{};
};
static_assert(sizeof(SubsurfaceUniforms) == 48);

[[nodiscard]] SubsurfaceUniforms subsurface_uniforms(const Scene3D& scene, std::uint32_t width,
                                                     std::uint32_t height, bool down);

[[nodiscard]] std::vector<float> run_subsurface_pass(const SubsurfaceUniforms& uniforms,
                                                     std::span<const float> source,
                                                     std::span<const float> depth,
                                                     std::span<const float> diffuse);

[[nodiscard]] std::vector<float> run_subsurface(const Scene3D& scene, std::uint32_t width,
                                                std::uint32_t height,
                                                std::span<const float> diffuse,
                                                std::span<const float> depth);

}
