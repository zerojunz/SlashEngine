#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// Runtime virtual textures (VirtualTexture3D): the ground of an area drawn from above into tiles
// of a quad tree, one tile at level 0 and four times as many at each level after, which terrains
// draw from in place of blending their layers each pixel. Tiles are baked on the CPU, so every
// device draws the same texels.
namespace slash::scene3d {

struct TerrainData;

// A tile: its level, and its column (x) and row (z) there from the area's least corner.
struct VirtualTile {
    int level = 0;
    int x = 0;
    int z = 0;

    friend auto operator<=>(const VirtualTile&, const VirtualTile&) = default;
};

// Where a virtual texture's tiles are in the world.
struct VirtualTextureLayout {
    Vec2 min;            // the area's least x and z
    Vec2 size;           // its meters along x and z
    int levels = 1;      // level levels - 1 is the finest
    int tile_size = 128; // texels across a tile

    // A tile's meters along x and z at a level.
    [[nodiscard]] Vec2 extent(int level) const;
    // A tile's least x and z.
    [[nodiscard]] Vec2 corner(const VirtualTile& tile) const;
};

// A VirtualTexture3D's layout around its global origin, or why it has none: a resolution that
// isn't a power of two from 256 to 65536, a tile_size other than 64, 128 or 256, or a size that
// isn't above 0.
[[nodiscard]] Result<VirtualTextureLayout> virtual_texture_layout(const world::VirtualTexture3D& vt,
                                                                  Vec3 origin);

// The finest tile, at level at most, that holds the whole of the box from lo to hi along x and z;
// nullopt when the area doesn't.
[[nodiscard]] std::optional<VirtualTile> virtual_tile_for(const VirtualTextureLayout& layout,
                                                          Vec2 lo, Vec2 hi, int level);
// The finest level whose tiles are at least extent meters across both ways, so a box that big
// gets texels about extent / tile_size apart.
[[nodiscard]] int virtual_level_for(const VirtualTextureLayout& layout, float extent);

// A decal drawn into the tiles: where it is in the world and its textures.
struct VirtualDecal {
    world::Affine3D place;
    world::Decal decal;
    std::shared_ptr<const render::Image> albedo;
    std::shared_ptr<const render::Image> normal;
    std::shared_ptr<const render::Image> orm;
};

// What tiles are drawn from: a terrain, placed by cells (its cell space in the world, as
// terrain_transform gives it, never turned about y), its layers' images (null for none), and the
// decals drawn over it in order.
struct VirtualGround {
    const TerrainData* data = nullptr;
    const world::Terrain3D* terrain = nullptr;
    world::Affine3D cells;
    std::array<std::shared_ptr<const render::Image>, 4> albedo_bump{};
    std::array<std::shared_ptr<const render::Image>, 4> normal_roughness{};
    std::vector<VirtualDecal> decals;
};

// A tile's texels, tile_size square, rows from its least z: albedo is the ground's color, sRGB,
// with its roughness in alpha; normal is its ground normal packed as a terrain layer's
// normal_roughness is (OpenGL style, its green along -z), alpha 1.
struct VirtualTileImages {
    render::Image albedo;
    render::Image normal;
};

// Draws a tile from above: at each texel the terrain's layers blended as its shader blends them
// (by the splat map, depth-blended by their bumps, tinted by the color map), then each decal whose
// box holds the ground there mixed in as decals draw. Past the terrain's edges, its edges stretch
// on; with no terrain, the ground is white.
[[nodiscard]] VirtualTileImages bake_virtual_tile(const VirtualTextureLayout& layout,
                                                  const VirtualTile& tile,
                                                  const VirtualGround& ground);

} // namespace slash::scene3d
