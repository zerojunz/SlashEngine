#pragma once

#include "slash/core/math.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr std::string_view kFluidDisc = "made:fluid/disc";
[[nodiscard]] render::Image fluid_disc_image();

void fluid_quads(const world::FluidRecipe& recipe, const world::FluidParticles& particles,
                 Vec3f right, Vec3f up, Vec3f shift, std::vector<render::Vertex3D>& vertices,
                 std::vector<std::uint32_t>& indices,
                 const std::function<bool(std::size_t)>& keep = {},
                 std::span<const float> light = {});

struct FluidEye {
    world::Affine3D eye;
    std::array<float, 16> projection{};
};

void fluid_surface(const world::FluidRecipe& recipe, const world::FluidParticles& particles,
                   const FluidEye& eye, Vec3f shift, std::vector<render::Vertex3D>& vertices,
                   std::vector<std::uint32_t>& indices);

struct FluidCorner2D {
    Vec2f position;
    Vec4 color;
};
void fluid_surface_2d(const world::FluidRecipe& recipe, const world::FluidParticles& particles,
                      std::vector<FluidCorner2D>& corners);

}
