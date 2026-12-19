// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/legend.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::canvas {

inline constexpr std::string_view kTileSetSuffix = ".tileset.json";

enum class TerrainMode : std::uint8_t { CornersAndSides, Corners, Sides };

enum class TileShape : std::uint8_t { Square, Isometric, HalfOffsetSquare, Hexagon };
inline constexpr std::array<std::string_view, 4> kTileShapeNames = {
    "square", "isometric", "half_offset_square", "hexagon"};

enum class TileLayout : std::uint8_t {
    Stacked,
    StackedOffset,
    StairsRight,
    StairsDown,
    DiamondRight,
    DiamondDown
};
inline constexpr std::array<std::string_view, 6> kTileLayoutNames = {
    "stacked", "stacked_offset", "stairs_right", "stairs_down", "diamond_right", "diamond_down"};

enum class TileOffsetAxis : std::uint8_t { Horizontal, Vertical };
inline constexpr std::array<std::string_view, 2> kTileOffsetAxisNames = {"horizontal", "vertical"};

enum class Neighbor : std::uint8_t {
    N,
    NNE,
    NE,
    ENE,
    E,
    ESE,
    SE,
    SSE,
    S,
    SSW,
    SW,
    WSW,
    W,
    WNW,
    NW,
    NNW
};
inline constexpr std::array<std::string_view, 16> kNeighborNames = {
    "n", "nne", "ne", "ene", "e", "ese", "se", "sse",
    "s", "ssw", "sw", "wsw", "w", "wnw", "nw", "nnw"};

struct CellOrder {
    [[nodiscard]] bool operator()(Vec2i a, Vec2i b) const noexcept {
        return a.y != b.y ? a.y < b.y : a.x < b.x;
    }
};

struct TileRef {
    std::string source;
    Vec2i atlas;
    int alternative = 0;
    bool flip_h = false;
    bool flip_v = false;
    bool transpose = false;

    friend bool operator==(const TileRef&, const TileRef&) = default;
};

struct TilePolygon {
    int layer = 0;
    std::vector<Vec2> points;
    bool one_way = false;
    float one_way_margin = 1.0F;

    friend bool operator==(const TilePolygon&, const TilePolygon&) = default;
};

enum class TileCull : std::uint8_t { Disabled, Clockwise, CounterClockwise };
inline constexpr std::array<std::string_view, 3> kTileCullNames = {"disabled", "clockwise",
                                                                   "counter_clockwise"};

struct TileOccluder {
    int layer = 0;
    std::vector<Vec2> points;
    bool closed = true;
    TileCull cull = TileCull::Disabled;

    friend bool operator==(const TileOccluder&, const TileOccluder&) = default;
};

struct TileNavigation {
    int layer = 0;
    std::vector<Vec2> points;

    friend bool operator==(const TileNavigation&, const TileNavigation&) = default;
};

enum class CustomDataType : std::uint8_t { Bool, Int, Float, String, Vector2, Vector2i, Color };
inline constexpr std::array<std::string_view, 7> kCustomDataTypeNames = {
    "bool", "int", "float", "string", "vector2", "vector2i", "color"};

struct CustomDataLayer {
    std::string name;
    CustomDataType type = CustomDataType::Int;
};

[[nodiscard]] json::Value custom_data_default(CustomDataType type);

struct AlternativeTile {
    bool flip_h = false;
    bool flip_v = false;
    bool transpose = false;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2i texture_origin;
    std::vector<TilePolygon> collision;
    std::vector<TileOccluder> occlusion;
    std::vector<TileNavigation> navigation;
    std::map<int, json::Value> custom_data;
};

enum class TileAnimationMode : std::uint8_t { Default, RandomStartTimes };

struct TileData {
    std::string name;
    int terrain = -1;
    std::array<int, 16> peering{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    double probability = 1.0;
    Vec2i texture_origin;
    std::vector<TilePolygon> collision;
    std::vector<TileOccluder> occlusion;
    std::vector<TileNavigation> navigation;
    std::map<int, json::Value> custom_data;
    std::map<int, AlternativeTile> alternatives;
    Vec2i size_in_atlas{1, 1};
    std::vector<double> animation_frames{1.0};
    int animation_columns = 0;
    Vec2i animation_separation;
    double animation_speed = 1.0;
    TileAnimationMode animation_mode = TileAnimationMode::Default;
};

struct PhysicsLayer {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
};

struct OcclusionLayer {
    std::uint32_t light_mask = 1;
    bool sdf_collision = false;
};

struct NavigationLayer {
    std::uint32_t layers = 1;
};

struct AtlasSource {
    std::string texture;
    Vec2i region_size;
    Vec2i margins;
    Vec2i separation;
    std::map<Vec2i, TileData, CellOrder> tiles;
    std::string normal_texture;
    std::string specular_texture;
    Vec4 specular_color{1.0F, 1.0F, 1.0F, 1.0F};
    float specular_shininess = 1.0F;
};

struct Terrain {
    std::string name;
    int set = 0;
};

struct TerrainSet {
    std::string name;
    TerrainMode mode = TerrainMode::CornersAndSides;
};

struct TileSet {
    Vec2i tile_size{16, 16};
    TileShape shape = TileShape::Square;
    TileLayout layout = TileLayout::Stacked;
    TileOffsetAxis offset_axis = TileOffsetAxis::Horizontal;
    std::vector<PhysicsLayer> physics_layers;
    std::vector<OcclusionLayer> occlusion_layers;
    std::vector<NavigationLayer> navigation_layers;
    std::vector<CustomDataLayer> custom_data_layers;
    std::map<std::string, AtlasSource, std::less<>> sources;
    std::vector<TerrainSet> terrain_sets;
    std::vector<Terrain> terrains;
    std::map<std::string, TileRef, std::less<>> names;

    [[nodiscard]] const TileData* find(const TileRef& tile) const;
    [[nodiscard]] const AlternativeTile* alternative(const TileRef& tile) const;
    [[nodiscard]] int terrain(std::string_view name) const;
    [[nodiscard]] int custom_data_layer(std::string_view name) const;
    [[nodiscard]] std::optional<json::Value> custom_data(const TileRef& tile,
                                                         std::string_view layer) const;
};

[[nodiscard]] std::string_view terrain_mode_name(TerrainMode mode);

enum class PeeringKind : std::uint8_t { None, Side, Corner };
[[nodiscard]] PeeringKind peering_kind(const TileSet& set, Neighbor direction);

[[nodiscard]] std::optional<Vec2i> neighbor_cell(const TileSet& set, Vec2i cell,
                                                 Neighbor direction);

[[nodiscard]] std::optional<Neighbor> godot_neighbor(TileShape shape, TileOffsetAxis axis, int bit);

[[nodiscard]] Vec2 map_to_local(const TileSet& set, Vec2i cell);

[[nodiscard]] Vec2i local_to_map(const TileSet& set, Vec2 point);

[[nodiscard]] json::Value tileset_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_tileset(const json::Value& doc);

[[nodiscard]] Result<TileSet> parse_tileset(const json::Value& doc);

[[nodiscard]] Result<TileRef> find_tile(const TileSet& set, std::string_view text);

[[nodiscard]] std::string tile_text(const TileSet& set, const TileRef& tile);

struct TileLook {
    bool flip_h = false;
    bool flip_v = false;
    bool transpose = false;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2 position;
    Vec2 size;
};
[[nodiscard]] TileLook tile_look(const TileSet& set, const TileRef& tile);

[[nodiscard]] std::vector<TilePolygon> tile_collision(const TileSet& set, const TileRef& tile);

[[nodiscard]] std::vector<TileOccluder> tile_occluders(const TileSet& set, const TileRef& tile);

[[nodiscard]] std::vector<TileNavigation> tile_navigation(const TileSet& set, const TileRef& tile);

[[nodiscard]] std::array<int, 4> tile_region(const AtlasSource& source, Vec2i atlas, int frame = 0);

[[nodiscard]] int tile_frame(const TileData& tile, double time, double offset = 0.0);

[[nodiscard]] double tile_animation_offset(std::string_view layer, Vec2i cell);

using Cells = std::map<Vec2i, TileRef, CellOrder>;

[[nodiscard]] std::vector<const Cells::value_type*> draw_order(const TileSet& set,
                                                               const Cells& cells);

inline constexpr int kMinCell = -32768;
inline constexpr int kMaxCell = 32767;

[[nodiscard]] Result<Cells> decode_cells(const world::TileLayer2D& layer, const TileSet& set);

[[nodiscard]] std::vector<json::ValidationError> validate_cells(const world::TileLayer2D& layer,
                                                                const TileSet& set);

inline constexpr std::string_view kKeyCharacters = world::kLegendKeyCharacters;

void encode_cells(const Cells& cells, const TileSet& set, world::TileLayer2D& layer);

[[nodiscard]] Result<std::size_t> paint_terrain(Cells& cells, const TileSet& set,
                                                std::span<const Vec2i> painted, int terrain);

[[nodiscard]] std::vector<physics2d::TileShape> tile_shapes(const TileSet& set, const Cells& cells);

[[nodiscard]] std::vector<json::ValidationError> check_tile_layers(const json::Value& as_written,
                                                                   const world::FileReader& reader);

}
