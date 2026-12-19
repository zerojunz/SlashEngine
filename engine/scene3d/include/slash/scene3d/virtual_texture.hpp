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

namespace slash::scene3d {

struct TerrainData;

struct VirtualTile {
    int level = 0;
    int x = 0;
    int z = 0;

    friend auto operator<=>(const VirtualTile&, const VirtualTile&) = default;
};

struct VirtualTextureLayout {
    Vec2 min;
    Vec2 size;
    int levels = 1;
    int tile_size = 128;

    [[nodiscard]] Vec2 extent(int level) const;
    [[nodiscard]] Vec2 corner(const VirtualTile& tile) const;
};

[[nodiscard]] Result<VirtualTextureLayout> virtual_texture_layout(const world::VirtualTexture3D& vt,
                                                                  Vec3 origin);

[[nodiscard]] std::optional<VirtualTile> virtual_tile_for(const VirtualTextureLayout& layout,
                                                          Vec2 lo, Vec2 hi, int level);
[[nodiscard]] int virtual_level_for(const VirtualTextureLayout& layout, float extent);

struct VirtualDecal {
    world::Affine3D place;
    world::Decal decal;
    std::shared_ptr<const render::Image> albedo;
    std::shared_ptr<const render::Image> normal;
    std::shared_ptr<const render::Image> orm;
};

struct VirtualGround {
    const TerrainData* data = nullptr;
    const world::Terrain3D* terrain = nullptr;
    world::Affine3D cells;
    std::array<std::shared_ptr<const render::Image>, 4> albedo_bump{};
    std::array<std::shared_ptr<const render::Image>, 4> normal_roughness{};
    std::vector<VirtualDecal> decals;
};

struct VirtualTileImages {
    render::Image albedo;
    render::Image normal;
};

[[nodiscard]] VirtualTileImages bake_virtual_tile(const VirtualTextureLayout& layout,
                                                  const VirtualTile& tile,
                                                  const VirtualGround& ground);

}
