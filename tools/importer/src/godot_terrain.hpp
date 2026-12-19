#pragma once

#include "slash/core/result.hpp"
#include "slash/importer/godot_text.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer::godot {

enum class TerrainMap : std::uint8_t {
    Height,
    Normal,
    Splat,
    Color,
    Detail,
    GlobalAlbedo,
    SplatIndex,
    SplatWeight,
};
inline constexpr std::size_t kTerrainMapTypes = 8;

struct TerrainMetadata {
    std::array<std::vector<int>, kTerrainMapTypes> maps;
};

[[nodiscard]] Result<TerrainMetadata> parse_terrain_metadata(std::string_view text);

[[nodiscard]] std::string terrain_map_file(TerrainMap type, int id);

struct TerrainHeights {
    int resolution = 0;
    std::vector<float> heights;
};

[[nodiscard]] Result<TerrainHeights> terrain_heights_of_image(const Value& data);

[[nodiscard]] Result<TerrainHeights> terrain_heights_of_rgb8(int width, int height,
                                                             const std::vector<std::uint8_t>& rgba);

}
