#include "devices.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/debug_draw.hpp"
#include "slash/canvas/tilemap.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace json = slash::json;
namespace render = slash::render;
namespace ui = slash::ui;
namespace world = slash::world;
using slash::Vec2;
using slash::Vec2i;
using slash::test::drawing_devices;
using slash::test::hardware_devices;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

constexpr std::string_view kGround = R"({
  "format": 1,
  "tile_size": [8, 8],
  "terrain_sets": {"ground": {"terrains": ["grass", "water"]}},
  "sources": {
    "ground": {
      "texture": "ground.png",
      "tiles": {
        "0,0": {"name": "grass_nw", "terrain": "grass",
                "peering": {"n": "water", "nw": "water", "w": "water", "ne": "water", "sw": "water"}},
        "1,0": {"name": "grass_n", "terrain": "grass",
                "peering": {"n": "water", "ne": "water", "nw": "water"}},
        "2,0": {"name": "grass_ne", "terrain": "grass",
                "peering": {"n": "water", "ne": "water", "e": "water", "nw": "water", "se": "water"}},
        "3,0": {"name": "water", "terrain": "water"},
        "0,1": {"name": "grass_w", "terrain": "grass",
                "peering": {"w": "water", "nw": "water", "sw": "water"}},
        "1,1": {"name": "grass", "terrain": "grass"},
        "2,1": {"name": "grass_e", "terrain": "grass",
                "peering": {"e": "water", "ne": "water", "se": "water"}},
        "3,1": {"name": "grass_in_nw", "terrain": "grass", "peering": {"nw": "water"}},
        "0,2": {"name": "grass_sw", "terrain": "grass",
                "peering": {"s": "water", "sw": "water", "w": "water", "se": "water", "nw": "water"}},
        "1,2": {"name": "grass_s", "terrain": "grass",
                "peering": {"s": "water", "se": "water", "sw": "water"}},
        "2,2": {"name": "grass_se", "terrain": "grass",
                "peering": {"s": "water", "se": "water", "e": "water", "sw": "water", "ne": "water"}},
        "3,2": {"name": "grass_in_ne", "terrain": "grass", "peering": {"ne": "water"}},
        "0,3": {"name": "grass_in_sw", "terrain": "grass", "peering": {"sw": "water"}},
        "1,3": {"name": "grass_in_se", "terrain": "grass", "peering": {"se": "water"}},
        "2,3": {"name": "rock"}
      }
    }
  }
})";

canvas::TileSet ground() {
    auto set = canvas::parse_tileset(parse(kGround));
    REQUIRE(set.ok());
    return std::move(set).value();
}

std::string first_error(std::string_view text) {
    const auto errors = canvas::validate_tileset(parse(text));
    return errors.empty() ? "(valid)" : errors.front().path + ": " + errors.front().message;
}

std::vector<std::string> names(const canvas::Cells& cells, const canvas::TileSet& set, int x, int y,
                               int width, int height) {
    std::vector<std::string> rows;
    for (int row = y; row < y + height; ++row) {
        std::string line;
        for (int column = x; column < x + width; ++column) {
            const auto it = cells.find(Vec2i{column, row});
            line += (column == x ? "" : " ") +
                    (it == cells.end() ? std::string(".") : canvas::tile_text(set, it->second));
        }
        rows.push_back(line);
    }
    return rows;
}

std::vector<Vec2i> rect(int x, int y, int width, int height) {
    std::vector<Vec2i> out;
    for (int row = y; row < y + height; ++row) {
        for (int column = x; column < x + width; ++column) {
            out.push_back({column, row});
        }
    }
    return out;
}

world::TileLayer2D layer(std::map<std::string, std::string> legend, std::vector<std::string> rows,
                         Vec2i origin = {}) {
    world::TileLayer2D out;
    out.tile_set = "ground.tileset.json";
    out.origin = origin;
    out.legend = std::move(legend);
    out.rows = std::move(rows);
    return out;
}

std::string decode_error(const world::TileLayer2D& layer) {
    auto cells = canvas::decode_cells(layer, ground());
    return cells.ok() ? "(valid)" : cells.error().message;
}

}

TEST_CASE("tile set files are checked, with every mistake located") {
    CHECK(first_error(kGround) == "(valid)");
    CHECK(first_error(R"({"format": 1, "sources": {}})") ==
          "/sources: expected at least 1 properties, got 0");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0;0": {}}}}})") ==
          "/sources/a/tiles/0;0: tiles are keyed by \"column,row\" in the texture's grid, as "
          "\"2,0\"");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "../a.png"}}})")
              .starts_with("/sources/a/texture: expected a path inside the project"));
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "normal_texture": "/a_n.png"}}})")
              .starts_with("/sources/a/normal_texture: expected a path inside the project"));
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "specular_shininess": 2}}})")
              .starts_with("/sources/a/specular_shininess: "));
    CHECK(first_error(R"({"format": 1, "terrain_sets": {"t": {"terrains": ["grass"]}},
          "sources": {"a": {"texture": "a.png", "tiles": {"0,0": {"terrain": "gras"}}}}})") ==
          "/sources/a/tiles/0,0/terrain: no terrain set has a terrain named \"gras\"; did you "
          "mean \"grass\"?");
    CHECK(first_error(R"({"format": 1, "terrain_sets": {"t": {"terrains": ["grass"]},
          "u": {"terrains": ["grass"]}}, "sources": {"a": {"texture": "a.png"}}})") ==
          "/terrain_sets/u/terrains/0: \"grass\" is already a terrain, in the set \"t\"; "
          "terrain names are unique in the file");
    CHECK(first_error(R"({"format": 1, "terrain_sets": {"t": {"mode": "match_sides",
          "terrains": ["grass", "water"]}}, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"terrain": "grass", "peering": {"ne": "water"}}}}}})") ==
          "/sources/a/tiles/0,0/peering/ne: the terrain set \"t\" is match_sides, which connects "
          "square tiles by n, e, s and w only");
    CHECK(first_error(R"({"format": 1, "terrain_sets": {"t": {"terrains": ["grass"]},
          "u": {"terrains": ["lava"]}}, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"terrain": "grass", "peering": {"n": "lava"}}}}}})") ==
          "/sources/a/tiles/0,0/peering/n: \"lava\" is in the terrain set \"u\"; peering names "
          "terrains of the tile's own set, \"t\"");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"peering": {"n": null}}}}}})") ==
          "/sources/a/tiles/0,0/peering: only a tile with a \"terrain\" has \"peering\"");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"name": "x"}}}, "b": {"texture": "b.png",
          "tiles": {"1,0": {"name": "x"}}}}})") ==
          "/sources/b/tiles/1,0/name: another tile is named \"x\": a:0,0");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"name": "a:b"}}}}})") ==
          "/sources/a/tiles/0,0/name: a tile name has no ':', which \"source:column,row\" uses");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"terrain": "x", "peering": {"north": null}}}}}})")
              .find("did you mean \"n") == std::string::npos);

    const canvas::TileSet set = ground();
    CHECK(set.tile_size == Vec2i{8, 8});
    REQUIRE(set.terrain_sets.size() == 1);
    CHECK(set.terrain_sets[0].mode == canvas::TerrainMode::CornersAndSides);
    CHECK(set.terrain("water") == 1);
    CHECK(set.terrain("lava") == -1);
    const canvas::AtlasSource& source = set.sources.at("ground");
    CHECK(source.region_size == Vec2i{8, 8});
    const canvas::TileData& north = source.tiles.at({1, 0});
    CHECK(north.name == "grass_n");
    CHECK(north.peering ==
          std::array<int, 16>{1, -1, 1, -1, 0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 1, -1});
    CHECK(source.tiles.at({2, 3}).terrain == -1);
    CHECK(source.tiles.at({2, 3}).peering == canvas::TileData{}.peering);
    CHECK(set.names.size() == 15);

    auto sides = canvas::parse_tileset(parse(R"({"format": 1, "terrain_sets": {"t": {
        "mode": "match_sides", "terrains": ["a", "b"]}}, "sources": {"s": {"texture": "s.png",
        "region_size": [16, 24], "margins": [1, 2], "separation": [3, 4],
        "tiles": {"2,1": {"terrain": "a", "peering": {"e": "b", "w": null},
                          "probability": 0.5}}}}})"));
    REQUIRE(sides.ok());
    const canvas::AtlasSource& s = sides.value().sources.at("s");
    CHECK(s.tiles.at({2, 1}).peering ==
          std::array<int, 16>{0, -1, -1, -1, 1, -1, -1, -1, 0, -1, -1, -1, -1, -1, -1, -1});
    CHECK(s.tiles.at({2, 1}).probability == doctest::Approx(0.5));
    CHECK(canvas::tile_region(s, {2, 1}) == std::array<int, 4>{1 + (2 * 19), 2 + 28, 16, 24});
    CHECK(canvas::tile_text(sides.value(), {.source = "s", .atlas = {2, 1}}) == "s:2,1");

    auto lit = canvas::parse_tileset(parse(R"({"format": 1, "sources": {"s": {
        "texture": "s.png", "normal_texture": "s_n.png", "specular_texture": "s_s.png",
        "specular_color": [1, 0.5, 0.25, 1], "specular_shininess": 0.5}}})"));
    REQUIRE(lit.ok());
    const canvas::AtlasSource& shiny = lit.value().sources.at("s");
    CHECK(shiny.normal_texture == "s_n.png");
    CHECK(shiny.specular_texture == "s_s.png");
    CHECK(shiny.specular_color == slash::Vec4{1.0F, 0.5F, 0.25F, 1.0F});
    CHECK(shiny.specular_shininess == 0.5F);
    CHECK(s.normal_texture.empty());
    CHECK(s.specular_shininess == 1.0F);
}

TEST_CASE("tiles are found by name or by source and grid cell, with hints") {
    const canvas::TileSet set = ground();
    auto tile = canvas::find_tile(set, "grass_ne");
    REQUIRE(tile.ok());
    CHECK(tile.value() == canvas::TileRef{.source = "ground", .atlas = {2, 0}});
    tile = canvas::find_tile(set, "ground:2,3");
    REQUIRE(tile.ok());
    CHECK(canvas::tile_text(set, tile.value()) == "rock");
    CHECK(canvas::find_tile(set, "gras").error().message ==
          "the tile set has no tile named \"gras\"; did you mean \"grass\"?");
    CHECK(canvas::find_tile(set, "grond:1,1").error().message ==
          "the tile set has no source \"grond\"; did you mean \"ground\"?");
    CHECK(canvas::find_tile(set, "ground:9,9").error().message ==
          "the source \"ground\" has no tile at 9,9");
    CHECK(canvas::find_tile(set, "ground:1").error().message ==
          "\"ground:1\" is neither a tile name nor \"source:column,row\", as \"ground:2,0\"");
}

TEST_CASE("a layer's cells are rows of legend keys, and encode in canonical form") {
    const canvas::TileSet set = ground();
    auto cells = canvas::decode_cells(
        layer({{"g", "grass"}, {"w", "water"}, {"r", "ground:2,3"}}, {"gw", "", "..r"}, {-2, 5}),
        set);
    REQUIRE(cells.ok());
    REQUIRE(cells.value().size() == 3);
    CHECK(canvas::tile_text(set, cells.value().at({-2, 5})) == "grass");
    CHECK(canvas::tile_text(set, cells.value().at({-1, 5})) == "water");
    CHECK(canvas::tile_text(set, cells.value().at({0, 7})) == "rock");

    CHECK(decode_error(layer({{"g", "grass"}}, {"gx"})) ==
          "/rows/0: column 1: \"x\" is not in the legend");
    CHECK(decode_error(layer({{"gg", "grass"}}, {"gg", "ggg"})) ==
          "/rows/1: is 3 characters, not a whole number of 2-character keys");
    CHECK(decode_error(layer({{"g", "grass"}, {"ww", "water"}}, {})) ==
          "/legend/ww: keys are all the same length: \"ww\" is 2 characters, \"g\" 1");
    CHECK(decode_error(layer({{" ", "grass"}}, {})) ==
          "/legend/ : a key is one to three letters, digits or punctuation marks other than '.', "
          "'\"' and backslash");
    CHECK(decode_error(layer({{"g", "gras"}}, {"g"})) ==
          "/legend/g: the tile set has no tile named \"gras\"; did you mean \"grass\"?");
    CHECK(decode_error(layer({{"g", "grass"}}, {"g"}, {40000, 0})) ==
          "/origin: cells are from -32768 to 32767 in each direction");
    CHECK(decode_error(layer({{"g", "grass"}}, {"gg"}, {32767, 0})) ==
          "/rows/0: reaches past 32767, the last column or row cells can be in");
    const auto errors =
        canvas::validate_cells(layer({{"g", "gras"}, {"w", "water"}}, {"wx", "wq", "w."}), set);
    REQUIRE(errors.size() == 3);
    CHECK(errors[0].path == "/legend/g");
    CHECK(errors[1].path == "/rows/0");
    CHECK(errors[2].path == "/rows/1");

    world::TileLayer2D out = layer({{"W", "water"}, {"z", "grass"}}, {});
    canvas::Cells edit;
    for (const Vec2i cell : rect(3, -1, 3, 2)) {
        edit.emplace(cell, canvas::TileRef{.source = "ground", .atlas = {3, 0}});
    }
    edit.insert_or_assign(Vec2i{5, 0}, canvas::TileRef{.source = "ground", .atlas = {2, 3}});
    edit.emplace(Vec2i{4, 2}, canvas::TileRef{.source = "ground", .atlas = {1, 0}});
    edit.emplace(Vec2i{5, 2}, canvas::TileRef{.source = "ground", .atlas = {1, 0}});
    canvas::encode_cells(edit, set, out);
    CHECK(out.origin == Vec2i{3, -1});
    CHECK(out.legend ==
          std::map<std::string, std::string>{{"W", "water"}, {"g", "grass_n"}, {"r", "rock"}});
    CHECK(out.rows == std::vector<std::string>{"WWW", "WWr", "", ".gg"});
    auto again = canvas::decode_cells(out, set);
    REQUIRE(again.ok());
    CHECK(again.value() == edit);
    canvas::encode_cells({}, set, out);
    CHECK(out.rows.empty());
    CHECK(out.legend.empty());
    CHECK(out.origin == Vec2i{});

    std::string tiles;
    for (int i = 0; i < 100; ++i) {
        tiles += (i == 0 ? "" : ", ") + std::string("\"") + std::to_string(i) + ",0\": {}";
    }
    auto many = canvas::parse_tileset(parse(
        R"({"format": 1, "sources": {"s": {"texture": "s.png", "tiles": {)" + tiles + "}}}}"));
    REQUIRE(many.ok());
    canvas::Cells wide;
    for (int i = 0; i < 100; ++i) {
        wide.emplace(Vec2i{i, 0}, canvas::TileRef{.source = "s", .atlas = {i, 0}});
    }
    world::TileLayer2D big;
    canvas::encode_cells(wide, many.value(), big);
    CHECK(big.legend.size() == 100);
    CHECK(big.legend.at("aa") == "s:0,0");
    CHECK(big.legend.at("bi") == "s:99,0");
    CHECK(big.rows.at(0).size() == 200);
    auto back = canvas::decode_cells(big, many.value());
    REQUIRE(back.ok());
    CHECK(back.value() == wide);
}

TEST_CASE("painting terrain picks the tiles whose edges connect") {
    const canvas::TileSet set = ground();
    const int grass = set.terrain("grass");
    const int water = set.terrain("water");
    canvas::Cells cells;
    auto changed = canvas::paint_terrain(cells, set, rect(0, 0, 3, 3), grass);
    REQUIRE(changed.ok());
    CHECK(changed.value() == 9);
    CHECK(names(cells, set, 0, 0, 3, 3) == std::vector<std::string>{
                                               "grass_nw grass_n grass_ne",
                                               "grass_w grass grass_e",
                                               "grass_sw grass_s grass_se",
                                           });
    CHECK(canvas::paint_terrain(cells, set, rect(0, 0, 3, 3), grass).value() == 0);

    changed = canvas::paint_terrain(cells, set, rect(-1, -1, 5, 1), water);
    REQUIRE(changed.ok());
    CHECK(changed.value() == 5);
    CHECK(
        names(cells, set, -1, -1, 5, 2) ==
        std::vector<std::string>{"water water water water water", ". grass_nw grass_n grass_ne ."});

    canvas::Cells big;
    REQUIRE(canvas::paint_terrain(big, set, rect(0, 0, 4, 4), grass).ok());
    CHECK(names(big, set, 0, 0, 4, 4) == std::vector<std::string>{
                                             "grass_nw grass_n grass_n grass_ne",
                                             "grass_w grass grass grass_e",
                                             "grass_w grass grass grass_e",
                                             "grass_sw grass_s grass_s grass_se",
                                         });
    REQUIRE(canvas::paint_terrain(big, set, std::vector<Vec2i>{{0, 0}}, water).ok());
    CHECK(canvas::tile_text(set, big.at({0, 0})) == "water");
    CHECK(canvas::tile_text(set, big.at({1, 1})) == "grass_in_nw");
    big.emplace(Vec2i{5, 5}, canvas::TileRef{.source = "ground", .atlas = {2, 3}});
    changed = canvas::paint_terrain(big, set, rect(3, 0, 1, 4), -1);
    REQUIRE(changed.ok());
    CHECK_FALSE(big.contains({3, 1}));
    CHECK(canvas::tile_text(set, big.at({2, 1})) == "grass_e");
    CHECK(canvas::tile_text(set, big.at({2, 2})) == "grass_e");
    CHECK(canvas::tile_text(set, big.at({5, 5})) == "rock");

    CHECK(canvas::paint_terrain(cells, set, rect(0, 0, 1, 1), 7).error().message ==
          "the tile set has no terrain 7");
}

TEST_CASE("equally good tiles are picked by probability, the same way every time") {
    std::string text(kGround);
    const std::string anchor = R"("2,3": {"name": "rock"})";
    text.replace(text.find(anchor), anchor.size(),
                 R"("2,3": {"name": "flowers", "terrain": "grass", "probability": 0.5},
                    "3,3": {"name": "stones", "terrain": "grass", "probability": 0})");
    auto parsed = canvas::parse_tileset(parse(text));
    REQUIRE(parsed.ok());
    const canvas::TileSet& set = parsed.value();
    canvas::Cells cells;
    REQUIRE(canvas::paint_terrain(cells, set, rect(0, 0, 12, 12), set.terrain("grass")).ok());
    std::map<std::string, int> counts;
    for (const auto& [cell, tile] : cells) {
        ++counts[canvas::tile_text(set, tile)];
    }
    CHECK(counts["grass"] + counts["flowers"] == 100);
    CHECK(counts["grass"] > 50);
    CHECK(counts["flowers"] > 20);
    CHECK(counts["stones"] == 0);
    canvas::Cells again;
    REQUIRE(canvas::paint_terrain(again, set, rect(0, 0, 12, 12), set.terrain("grass")).ok());
    CHECK(again == cells);
}

namespace {

canvas::TileSet shaped(canvas::TileShape shape, canvas::TileLayout layout,
                       canvas::TileOffsetAxis axis, Vec2i size = {64, 32}) {
    canvas::TileSet set;
    set.shape = shape;
    set.layout = layout;
    set.offset_axis = axis;
    set.tile_size = size;
    return set;
}

std::string shape_name(const canvas::TileSet& set) {
    return std::string(canvas::kTileShapeNames.at(static_cast<std::size_t>(set.shape))) + " " +
           std::string(canvas::kTileLayoutNames.at(static_cast<std::size_t>(set.layout))) + " " +
           std::string(canvas::kTileOffsetAxisNames.at(static_cast<std::size_t>(set.offset_axis)));
}

canvas::Neighbor opposite(canvas::Neighbor direction) {
    return static_cast<canvas::Neighbor>((static_cast<std::size_t>(direction) + 8) % 16);
}

}

TEST_CASE("cells of every tile shape and layout sit where the tile set puts them") {
    using canvas::TileLayout;
    using canvas::TileOffsetAxis;
    using canvas::TileShape;
    const auto center = [](const canvas::TileSet& set, Vec2i cell) {
        return canvas::map_to_local(set, cell);
    };
    CHECK(center(canvas::TileSet{}, {2, -1}) == Vec2{40, -8});
    const auto iso = shaped(TileShape::Isometric, TileLayout::Stacked, TileOffsetAxis::Horizontal);
    CHECK(center(iso, {0, 0}) == Vec2{32, 16});
    CHECK(center(iso, {0, 1}) == Vec2{64, 32});
    CHECK(center(iso, {0, -1}) == Vec2{64, 0});
    const auto diamond =
        shaped(TileShape::Isometric, TileLayout::DiamondDown, TileOffsetAxis::Horizontal);
    CHECK(center(diamond, {1, 0}) == Vec2{64, 32});
    CHECK(center(diamond, {0, 1}) == Vec2{0, 32});
    CHECK(center(diamond, {1, 1}) == Vec2{32, 48});
    const auto hex =
        shaped(TileShape::Hexagon, TileLayout::Stacked, TileOffsetAxis::Horizontal, {32, 32});
    CHECK(center(hex, {0, 1}) == Vec2{32, 40});
    const auto columns =
        shaped(TileShape::Hexagon, TileLayout::StackedOffset, TileOffsetAxis::Vertical, {32, 32});
    CHECK(center(columns, {0, 0}) == Vec2{16, 32});
    CHECK(center(columns, {1, 0}) == Vec2{40, 16});
    const auto bricks = shaped(TileShape::HalfOffsetSquare, TileLayout::Stacked,
                               TileOffsetAxis::Horizontal, {32, 16});
    CHECK(center(bricks, {0, 1}) == Vec2{32, 24});
    CHECK(canvas::local_to_map(diamond, {2, 2}) == Vec2i{-1, 0});
    CHECK(canvas::local_to_map(diamond, {62, 2}) == Vec2i{0, -1});
    CHECK(canvas::local_to_map(diamond, {32, 2}) == Vec2i{0, 0});
    CHECK(canvas::local_to_map(iso, {1.0e30F, -1.0e30F}).x > 1000000);

    for (const TileShape shape : {TileShape::Square, TileShape::Isometric,
                                  TileShape::HalfOffsetSquare, TileShape::Hexagon}) {
        for (std::size_t layout = 0; layout < canvas::kTileLayoutNames.size(); ++layout) {
            for (const TileOffsetAxis axis :
                 {TileOffsetAxis::Horizontal, TileOffsetAxis::Vertical}) {
                const auto set = shaped(shape, static_cast<TileLayout>(layout), axis);
                CAPTURE(shape_name(set));
                int neighbors = 0;
                for (int y = -3; y <= 3; ++y) {
                    for (int x = -3; x <= 3; ++x) {
                        const Vec2i cell{x, y};
                        const Vec2 at = center(set, cell);
                        REQUIRE(canvas::local_to_map(set, at) == cell);
                        for (std::size_t d = 0; d < canvas::kNeighborNames.size(); ++d) {
                            const auto direction = static_cast<canvas::Neighbor>(d);
                            const auto next = canvas::neighbor_cell(set, cell, direction);
                            if (!next) {
                                continue;
                            }
                            CAPTURE(canvas::kNeighborNames.at(d));
                            ++neighbors;
                            CHECK(canvas::neighbor_cell(set, *next, opposite(direction)) == cell);
                            const Vec2 there = center(set, *next);
                            const Vec2 middle = (at + there) * 0.5F;
                            CHECK(canvas::local_to_map(set, middle + ((at - middle) * 0.1F)) ==
                                  cell);
                            CHECK(canvas::local_to_map(set, middle + ((there - middle) * 0.1F)) ==
                                  *next);
                        }
                    }
                }
                CHECK(neighbors ==
                      49 * (shape == TileShape::Square || shape == TileShape::Isometric ? 8 : 6));
            }
        }
    }
}

TEST_CASE("each tile shape has its own sides and corners, as terrain peering bits") {
    using canvas::Neighbor;
    using canvas::PeeringKind;
    using canvas::TileLayout;
    using canvas::TileOffsetAxis;
    using canvas::TileShape;
    const auto kinds = [](const canvas::TileSet& set) {
        std::string sides;
        std::string corners;
        for (std::size_t d = 0; d < canvas::kNeighborNames.size(); ++d) {
            const PeeringKind kind = canvas::peering_kind(set, static_cast<Neighbor>(d));
            std::string& out = kind == PeeringKind::Side ? sides : corners;
            if (kind != PeeringKind::None) {
                out += (out.empty() ? "" : " ") + std::string(canvas::kNeighborNames.at(d));
            }
        }
        return sides + " | " + corners;
    };
    const auto square = canvas::TileSet{};
    const auto iso = shaped(TileShape::Isometric, TileLayout::Stacked, TileOffsetAxis::Horizontal);
    const auto rows = shaped(TileShape::Hexagon, TileLayout::Stacked, TileOffsetAxis::Horizontal);
    const auto columns = shaped(TileShape::Hexagon, TileLayout::Stacked, TileOffsetAxis::Vertical);
    const auto bricks =
        shaped(TileShape::HalfOffsetSquare, TileLayout::Stacked, TileOffsetAxis::Horizontal);
    CHECK(kinds(square) == "n e s w | ne se sw nw");
    CHECK(kinds(iso) == "ne se sw nw | n e s w");
    CHECK(kinds(rows) == "ne e se sw w nw | n ene ese s wsw wnw");
    CHECK(kinds(columns) == "n ne se s sw nw | nne e sse ssw w nnw");
    CHECK(kinds(bricks) == kinds(rows));

    const auto bit = [](const canvas::TileSet& set, int godot) {
        const auto direction = canvas::godot_neighbor(set.shape, set.offset_axis, godot);
        return direction
                   ? std::string(canvas::kNeighborNames.at(static_cast<std::size_t>(*direction)))
                   : std::string("-");
    };
    const auto bits = [&](const canvas::TileSet& set) {
        std::string out;
        for (int godot = 0; godot < 16; ++godot) {
            out += (godot == 0 ? "" : " ") + bit(set, godot);
        }
        return out;
    };
    CHECK(bits(square) == "e - - se s - - sw w - - nw n - - ne");
    CHECK(bits(iso) == "- e se - - s sw - - w nw - - n ne -");
    CHECK(bits(rows) == "e - se ese - s sw wsw w - nw wnw - n ne ene");
    CHECK(bits(columns) == "- e se sse s - sw ssw - w nw nnw n - ne nne");
    CHECK(bit(square, 16) == "-");
    CHECK(bit(square, -1) == "-");

    CHECK(canvas::neighbor_cell(iso, {0, 1}, Neighbor::SE) == Vec2i{1, 2});
    CHECK(canvas::neighbor_cell(iso, {0, 1}, Neighbor::N) == Vec2i{0, -1});
    CHECK(canvas::neighbor_cell(iso, {0, 1}, Neighbor::E) == Vec2i{1, 1});
    const auto offset_columns =
        shaped(TileShape::Hexagon, TileLayout::StackedOffset, TileOffsetAxis::Vertical);
    CHECK(canvas::neighbor_cell(offset_columns, {1, 0}, Neighbor::SE) == Vec2i{2, 0});
    CHECK(canvas::neighbor_cell(offset_columns, {1, 0}, Neighbor::NE) == Vec2i{2, -1});
    const auto stairs =
        shaped(TileShape::Hexagon, TileLayout::StairsDown, TileOffsetAxis::Horizontal);
    CHECK(canvas::neighbor_cell(stairs, {0, 0}, Neighbor::E) == Vec2i{2, -1});
    CHECK(canvas::neighbor_cell(rows, {0, 0}, Neighbor::ENE) == std::nullopt);
    CHECK(canvas::neighbor_cell(square, {0, 0}, Neighbor::NNE) == std::nullopt);

    CHECK(first_error(R"({"format": 1, "tile_shape": "isometric",
          "terrain_sets": {"t": {"mode": "match_sides", "terrains": ["grass", "water"]}},
          "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"terrain": "grass", "peering": {"n": "water"}}}}}})") ==
          "/sources/a/tiles/0,0/peering/n: the terrain set \"t\" is match_sides, which connects "
          "isometric tiles by ne, se, sw and nw only");
    CHECK(first_error(R"({"format": 1, "tile_shape": "hexagon", "tile_offset_axis": "vertical",
          "terrain_sets": {"t": {"terrains": ["grass", "water"]}},
          "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"terrain": "grass", "peering": {"ene": "water"}}}}}})") ==
          "/sources/a/tiles/0,0/peering/ene: \"ene\" is no side or corner of a hexagon tile, "
          "which has n, nne, ne, e, se, sse, s, ssw, sw, w, nw and nnw");
    CHECK(first_error(R"({"format": 1, "tile_shape": "hexagonal",
          "sources": {"a": {"texture": "a.png"}}})")
              .find("/tile_shape") == 0);
    auto parsed = canvas::parse_tileset(parse(R"({"format": 1, "tile_shape": "half_offset_square",
        "tile_layout": "diamond_right", "tile_offset_axis": "vertical",
        "terrain_sets": {"t": {"terrains": ["grass", "water"]}},
        "sources": {"a": {"texture": "a.png",
        "tiles": {"0,0": {"terrain": "grass", "peering": {"nne": "water", "s": "water"}}}}}})"));
    REQUIRE(parsed.ok());
    CHECK(parsed.value().shape == TileShape::HalfOffsetSquare);
    CHECK(parsed.value().layout == TileLayout::DiamondRight);
    CHECK(parsed.value().offset_axis == TileOffsetAxis::Vertical);
    const auto& peering = parsed.value().sources.at("a").tiles.at({0, 0}).peering;
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::NNE)) == 1);
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::S)) == 1);
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::N)) == 0);
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::E)) == 0);
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::NE)) == 0);
    CHECK(peering.at(static_cast<std::size_t>(Neighbor::ENE)) == -1);
}

TEST_CASE("painting terrain connects isometric and hexagonal tiles by their own sides") {
    std::string text(kGround);
    text.replace(text.find("\"tile_size\""), 0,
                 R"("tile_shape": "isometric", "tile_layout": "diamond_down", )");
    const std::array<std::pair<std::string, std::string>, 8> kTurned{{{"\"n\"", "\"ne\""},
                                                                      {"\"ne\"", "\"e\""},
                                                                      {"\"e\"", "\"se\""},
                                                                      {"\"se\"", "\"s\""},
                                                                      {"\"s\"", "\"sw\""},
                                                                      {"\"sw\"", "\"w\""},
                                                                      {"\"w\"", "\"nw\""},
                                                                      {"\"nw\"", "\"n\""}}};
    std::string turned;
    for (std::size_t at = 0; at < text.size();) {
        bool replaced = false;
        for (const auto& [from, to] : kTurned) {
            if (text.compare(at, from.size(), from) == 0 &&
                text.compare(at + from.size(), 1, ":") == 0) {
                turned += to;
                at += from.size();
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            turned += text[at++];
        }
    }
    auto diamond = canvas::parse_tileset(parse(turned));
    REQUIRE(diamond.ok());
    const canvas::TileSet& iso = diamond.value();
    canvas::Cells cells;
    REQUIRE(canvas::paint_terrain(cells, iso, rect(0, 0, 3, 3), iso.terrain("grass")).ok());
    CHECK(names(cells, iso, 0, 0, 3, 3) == std::vector<std::string>{
                                               "grass_nw grass_n grass_ne",
                                               "grass_w grass grass_e",
                                               "grass_sw grass_s grass_se",
                                           });

    for (const canvas::TileOffsetAxis axis :
         {canvas::TileOffsetAxis::Horizontal, canvas::TileOffsetAxis::Vertical}) {
        for (std::size_t layout = 0; layout < canvas::kTileLayoutNames.size(); ++layout) {
            const canvas::TileSet shape =
                shaped(canvas::TileShape::Hexagon, static_cast<canvas::TileLayout>(layout), axis);
            CAPTURE(shape_name(shape));
            std::string tiles = R"("0,0": {"name": "grass", "terrain": "grass"},
                                   "1,0": {"name": "water", "terrain": "water"})";
            int column = 0;
            for (std::size_t d = 0; d < canvas::kNeighborNames.size(); ++d) {
                if (canvas::peering_kind(shape, static_cast<canvas::Neighbor>(d)) ==
                    canvas::PeeringKind::Side) {
                    const std::string name(canvas::kNeighborNames.at(d));
                    tiles += ", \"" + std::to_string(column++) + ",1\": {\"name\": \"grass_" +
                             name + "\", \"terrain\": \"grass\", \"peering\": {\"" + name +
                             "\": \"water\"}}";
                }
            }
            auto set = canvas::parse_tileset(parse(
                R"({"format": 1, "tile_shape": "hexagon", "tile_layout": ")" +
                std::string(canvas::kTileLayoutNames.at(layout)) + R"(", "tile_offset_axis": ")" +
                std::string(canvas::kTileOffsetAxisNames.at(static_cast<std::size_t>(axis))) +
                R"(", "terrain_sets": {"t": {"mode": "match_sides", "terrains": ["grass", "water"]}},
                "sources": {"a": {"texture": "a.png", "tiles": {)" +
                tiles + "}}}}"));
            REQUIRE(set.ok());
            canvas::Cells field;
            REQUIRE(canvas::paint_terrain(field, set.value(), rect(-3, -3, 7, 7),
                                          set.value().terrain("grass"))
                        .ok());
            auto changed = canvas::paint_terrain(field, set.value(), std::vector<Vec2i>{{0, 0}},
                                                 set.value().terrain("water"));
            REQUIRE(changed.ok());
            CHECK(changed.value() == 7);
            CHECK(canvas::tile_text(set.value(), field.at({0, 0})) == "water");
            for (std::size_t d = 0; d < canvas::kNeighborNames.size(); ++d) {
                const auto direction = static_cast<canvas::Neighbor>(d);
                if (const auto next = canvas::neighbor_cell(set.value(), {0, 0}, direction)) {
                    CAPTURE(canvas::kNeighborNames.at(d));
                    CHECK(canvas::tile_text(set.value(), field.at(*next)) ==
                          "grass_" + std::string(canvas::kNeighborNames.at(
                                         static_cast<std::size_t>(opposite(direction)))));
                }
            }
        }
    }
}

TEST_CASE("cells draw in order down the screen, so taller tiles overlap as they should") {
    canvas::Cells cells;
    for (const Vec2i cell : {Vec2i{2, 0}, Vec2i{0, 0}, Vec2i{1, 1}, Vec2i{0, 1}, Vec2i{1, 0}}) {
        cells.emplace(cell, canvas::TileRef{.source = "a", .atlas = {0, 0}});
    }
    const auto order = [&](const canvas::TileSet& set) {
        std::string out;
        for (const auto* entry : canvas::draw_order(set, cells)) {
            out += (out.empty() ? "" : " ") + std::to_string(entry->first.x) + "," +
                   std::to_string(entry->first.y);
        }
        return out;
    };
    CHECK(order(canvas::TileSet{}) == "0,0 1,0 2,0 0,1 1,1");
    CHECK(order(shaped(canvas::TileShape::Isometric, canvas::TileLayout::DiamondDown,
                       canvas::TileOffsetAxis::Horizontal)) == "0,0 0,1 1,0 1,1 2,0");
}

TEST_CASE("TileLayer2D saves its cells as text and checks them against its tile set") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);
    const world::ComponentType* type = components.find("TileLayer2D");
    REQUIRE(type != nullptr);
    const entt::entity entity = world.create("map").value();
    std::string path;
    REQUIRE(type->assign(world, entity,
                         parse(R"({"tile_set": "ground.tileset.json", "origin": [-3, 2],
                                   "legend": {"g": "grass"}, "rows": ["gg"]})"),
                         path)
                .ok());
    CHECK(json::write(type->save(world, entity), json::Style::Compact) ==
          R"({"legend":{"g":"grass"},"origin":[-3,2],"rows":["gg"],)"
          R"("tile_set":"ground.tileset.json"})");
    CHECK_FALSE(type->assign(world, entity, parse(R"({"origin": [1.5, 2]})"), path).ok());

    const auto reader = [](std::string_view file) -> slash::Result<std::string> {
        if (file == "ground.tileset.json") {
            return std::string(kGround);
        }
        return slash::make_error(slash::ErrorCode::NotFound, "no such file");
    };
    const json::Value scene = parse(R"({"format": 1, "entities": {
        "ok": {"components": {"TileLayer2D": {"tile_set": "ground.tileset.json",
               "legend": {"g": "grass"}, "rows": ["g.g"]}}},
        "typo": {"components": {"TileLayer2D": {"tile_set": "ground.tileset.json",
                 "legend": {"g": "gras"}, "rows": ["gx"]}}},
        "gone": {"components": {"TileLayer2D": {"tile_set": "gone.tileset.json"}}},
        "no_set": {"components": {"TileLayer2D": {"rows": ["g"]}}},
        "prefab": {"extends": "map.prefab.json",
                   "components": {"TileLayer2D": {"rows": ["zz"]}}}}})");
    const auto errors = canvas::check_tile_layers(scene, reader);
    REQUIRE(errors.size() == 4);
    CHECK(errors[0].path == "/entities/gone/components/TileLayer2D/tile_set");
    CHECK(errors[0].message.find("gone.tileset.json") != std::string::npos);
    CHECK(errors[1].path == "/entities/no_set/components/TileLayer2D/tile_set");
    CHECK(errors[1].message == "a layer with cells needs a tile set");
    CHECK(errors[2].path == "/entities/typo/components/TileLayer2D/legend/g");
    CHECK(errors[3].path == "/entities/typo/components/TileLayer2D/rows/0");
    CHECK(errors[3].message == "column 1: \"x\" is not in the legend");
}

namespace {

using Rgba = std::array<std::uint8_t, 4>;

std::string grid_png(const std::vector<std::vector<Rgba>>& rows, std::uint32_t size) {
    render::Image image;
    image.width = size * static_cast<std::uint32_t>(rows.front().size());
    image.height = size * static_cast<std::uint32_t>(rows.size());
    for (const std::vector<Rgba>& row : rows) {
        for (std::uint32_t y = 0; y < size; ++y) {
            for (const Rgba& color : row) {
                for (std::uint32_t x = 0; x < size; ++x) {
                    image.pixels.insert(image.pixels.end(), color.begin(), color.end());
                }
            }
        }
    }
    auto png = render::encode_png(image);
    REQUIRE(png.ok());
    return png.value();
}

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> edits;

    void write(const std::string& path, std::string text) {
        files[path] = std::move(text);
        ++edits[path];
    }

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = edits.find(path)->second,
                                        .size = it->second.size()};
            },
        };
    }
};

struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        files.write("tiles.png", grid_png({{{255, 0, 0, 255}, {0, 0, 255, 255}}}, 8));
        files.write("small.png", grid_png({{{0, 255, 0, 255}}}, 4));
        files.write("map.tileset.json", R"({"format": 1, "tile_size": [8, 8], "sources": {
            "main": {"texture": "tiles.png", "tiles": {"0,0": {"name": "red"},
                                                       "1,0": {"name": "blue"},
                                                       "2,0": {"name": "past_the_edge"}}},
            "small": {"texture": "small.png", "region_size": [4, 4],
                      "tiles": {"0,0": {"name": "green"}}}}})");
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            REQUIRE(components.find(name)->assign(world, entity, fields, path).ok());
        }
        return entity;
    }
};

struct Warnings {
    std::vector<std::string> lines;
    Warnings() {
        slash::log::set_sink([this](slash::log::Level level, std::string_view line) {
            if (level == slash::log::Level::Warn) {
                lines.emplace_back(line);
            }
        });
    }
    ~Warnings() { slash::log::reset_sink(); }
    Warnings(const Warnings&) = delete;
    Warnings& operator=(const Warnings&) = delete;
    Warnings(Warnings&&) = delete;
    Warnings& operator=(Warnings&&) = delete;
};

}

TEST_CASE("the canvas draws tile map layers, one draw per run of a texture") {
    Scene scene;
    const Warnings warnings;
    const auto device = render::create_null_device();
    canvas::CanvasRenderer renderer(*device, scene.assets);
    scene.create("map", R"({"TileLayer2D": {"tile_set": "map.tileset.json",
        "legend": {"r": "red", "b": "blue", "g": "green", "x": "past_the_edge"},
        "rows": ["rbg", "xrr"]}})");
    scene.create("hidden", R"({"TileLayer2D": {"tile_set": "map.tileset.json",
        "legend": {"r": "red"}, "rows": ["r"], "visible": false}})");
    scene.create("broken", R"({"TileLayer2D": {"tile_set": "map.tileset.json",
        "legend": {"r": "red"}, "rows": ["q"]}})");
    scene.create("no_set", R"({"TileLayer2D": {"tile_set": "gone.tileset.json",
        "legend": {"r": "red"}, "rows": ["r"]}})");

    REQUIRE(renderer.draw(scene.world, {}).ok());
    CHECK(renderer.tiles_drawn() == 5);
    CHECK(renderer.sprites_drawn() == 0);
    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Linear, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasOptions options;
    options.target = target.value();
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(renderer.tiles_drawn() == 5);
    CHECK(device->stats().draws == 2);
    CHECK(device->stats().triangles == 10);
    const auto logged = [&](std::string_view text) {
        return std::ranges::any_of(warnings.lines, [&](const std::string& line) {
            return line.find(text) != std::string::npos;
        });
    };
    CHECK(logged(R"("error":"the tile main:2,0 at [16, 0, 8, 8] goes outside the 16x8 )"));
    CHECK(logged(R"("id":"broken","error":"TileLayer2D/rows/0: column 0: \"q\" is not )"));
    CHECK(logged(R"("tile_set":"gone.tileset.json")"));

    auto& map = scene.world.ecs().get<world::TileLayer2D>(scene.world.find("map"));
    map.rows = {"rrr"};
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(renderer.tiles_drawn() == 3);
}

namespace {

Rgba pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = ((std::size_t{y} * image.width) + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

}

TEST_CASE("tiles draw centered on their cells, moved by the layer's transform, on a GPU") {
    for (const auto& device : hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.create("map", R"({"Transform2D": {"position": [8, 0]},
            "TileLayer2D": {"tile_set": "map.tileset.json", "texture_filter": "nearest",
                             "origin": [-1, 1], "legend": {"r": "red", "b": "blue", "g": "green"},
                             "rows": ["rb", ".g"]}})");
        scene.files.write("white.png", grid_png({{{255, 255, 255, 255}}}, 8));
        scene.create("marker", R"({"Transform2D": {"position": [12, 12]},
            "Sprite2D": {"texture": "white.png", "texture_filter": "nearest", "z_index": 1}})");
        auto target = device->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tiles_drawn() == 3);
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        CHECK(pixel(image.value(), 3, 9) == Rgba{255, 0, 0, 255});
        CHECK(pixel(image.value(), 9, 9) == Rgba{255, 255, 255, 255});
        CHECK(pixel(image.value(), 17, 9) == Rgba{0, 0, 0, 255});
        CHECK(pixel(image.value(), 12, 20) == Rgba{0, 255, 0, 255});
        CHECK(pixel(image.value(), 9, 20) == Rgba{0, 0, 0, 255});
        CHECK(pixel(image.value(), 12, 17) == Rgba{0, 0, 0, 255});
    }
}

namespace {

constexpr std::string_view kSolid = R"({
  "format": 1,
  "tile_size": [16, 16],
  "physics_layers": [{"collision_layer": 2, "collision_mask": 1, "friction": 0.5}],
  "sources": {
    "main": {"texture": "tiles.png", "region_size": [8, 8], "tiles": {
      "0,0": {"name": "block", "collision": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}],
              "alternatives": {"1": {"flip_h": true, "modulate": [0, 1, 1, 1],
                                     "collision": [{"points": [[-8, 8], [8, -8], [8, 8]]}]}}},
      "1,0": {"name": "ledge", "collision": [{"points": [[-8, -8], [8, -8], [8, -4], [-8, -4]],
                                              "one_way": true}]}}}}})";

canvas::TileSet solid() {
    auto set = canvas::parse_tileset(parse(kSolid));
    REQUIRE(set.ok());
    return std::move(set).value();
}

std::string points_text(const std::vector<Vec2>& points) {
    std::string out;
    for (const Vec2 point : points) {
        out += (out.empty() ? "" : " ") + std::to_string(static_cast<int>(point.x)) + "," +
               std::to_string(static_cast<int>(point.y));
    }
    return out;
}

}

TEST_CASE("tile sets give tiles collision polygons and alternatives, all checked") {
    CHECK(first_error(kSolid) == "(valid)");
    const auto set = solid();
    REQUIRE(set.physics_layers.size() == 1);
    CHECK(set.physics_layers[0].collision_layer == 2);
    CHECK(set.physics_layers[0].friction == doctest::Approx(0.5));
    CHECK(set.physics_layers[0].bounce == 0.0F);
    const canvas::TileData* block = set.find({.source = "main", .atlas = {0, 0}});
    REQUIRE(block != nullptr);
    REQUIRE(block->collision.size() == 1);
    CHECK(points_text(block->collision[0].points) == "-8,-8 8,-8 8,8 -8,8");
    REQUIRE(block->alternatives.contains(1));
    CHECK(block->alternatives.at(1).flip_h);
    CHECK(block->alternatives.at(1).collision.size() == 1);
    CHECK(set.find({.source = "main", .atlas = {1, 0}})->collision[0].one_way);

    const auto with = [](std::string_view from, std::string_view to) {
        std::string text(kSolid);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    CHECK(
        first_error(with(
            R"("physics_layers": [{"collision_layer": 2, "collision_mask": 1, "friction": 0.5}],)",
            "")) ==
        "/sources/main/tiles/0,0/collision/0/layer: the tile set has no physics layers; add one "
        "to physics_layers");
    CHECK(first_error(with(R"({"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]})",
                           R"({"layer": 1, "points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]})")) ==
          "/sources/main/tiles/0,0/collision/0/layer: the tile set has physics layers 0 to 0");
    CHECK(first_error(with("[[-8, -8], [8, -8], [8, 8], [-8, 8]]",
                           "[[-8, -8], [8, 8], [8, -8], [-8, 8]]")) ==
          "/sources/main/tiles/0,0/collision/0/points: the polygon has no area or crosses itself");
    CHECK(
        first_error(with(R"("alternatives": {"1":)", R"("alternatives": {"0":)")) ==
        R"(/sources/main/tiles/0,0/alternatives/0: alternatives are numbered from 1 to 4095, as "1")");
    CHECK(first_error(with(R"("flip_h": true)", R"("flip_x": true)"))
              .starts_with("/sources/main/tiles/0,0/alternatives/1"));
}

TEST_CASE("cells name a tile's alternative and turns after the tile") {
    const auto set = solid();
    const auto ref = [&](std::string_view text) {
        auto found = canvas::find_tile(set, text);
        REQUIRE_MESSAGE(found.ok(), found.error().message);
        return std::move(found).value();
    };
    const auto error = [&](std::string_view text) {
        auto found = canvas::find_tile(set, text);
        return found.ok() ? std::string("(found)") : found.error().message;
    };
    const canvas::TileRef flipped = ref("block:hv");
    CHECK(flipped.atlas == Vec2i{0, 0});
    CHECK(flipped.alternative == 0);
    CHECK(flipped.flip_h);
    CHECK(flipped.flip_v);
    CHECK_FALSE(flipped.transpose);
    const canvas::TileRef turned = ref("main:0,0:1:t");
    CHECK(turned.alternative == 1);
    CHECK(turned.transpose);
    CHECK_FALSE(turned.flip_h);
    CHECK(ref("block:0") == ref("block"));
    CHECK(canvas::tile_text(set, turned) == "block:1:t");
    CHECK(canvas::tile_text(set, ref("ledge:hvt")) == "ledge:hvt");
    CHECK(canvas::tile_text(set, ref("ledge")) == "ledge");

    CHECK(
        error("block:vh") ==
        R"("block:vh": a cell's turns are h, v and t, each at most once and in that order, as "crate:hv")");
    CHECK(error("block:2") == R"(the tile "block" has no alternative 2; it has 1 to 1)");
    CHECK(error("ledge:1") == R"(the tile "ledge" has no alternative 1; it has none)");
    CHECK(error("blok:h") == R"(the tile set has no tile named "blok"; did you mean "block"?)");
    CHECK(error("main:9,9:h") == R"(the source "main" has no tile at 9,9)");

    world::TileLayer2D layer;
    layer.tile_set = "solid.tileset.json";
    canvas::Cells cells;
    cells[{0, 0}] = ref("block");
    cells[{1, 0}] = ref("block");
    cells[{2, 0}] = ref("block:h");
    cells[{3, 0}] = ref("block:1");
    canvas::encode_cells(cells, set, layer);
    CHECK(layer.legend ==
          std::map<std::string, std::string>{{"b", "block"}, {"B", "block:h"}, {"a", "block:1"}});
    CHECK(layer.rows == std::vector<std::string>{"bbBa"});
    auto decoded = canvas::decode_cells(layer, set);
    REQUIRE(decoded.ok());
    CHECK(decoded.value() == cells);
}

TEST_CASE("a tile's collision turns with its cell") {
    const auto set = solid();
    const auto polygon = [&](std::string_view text) {
        auto found = canvas::find_tile(set, text);
        REQUIRE(found.ok());
        const auto polygons = canvas::tile_collision(set, found.value());
        REQUIRE(polygons.size() == 1);
        return points_text(polygons[0].points);
    };
    CHECK(polygon("ledge") == "-8,-8 8,-8 8,-4 -8,-4");
    CHECK(polygon("ledge:v") == "-8,8 8,8 8,4 -8,4");
    CHECK(polygon("ledge:h") == "8,-8 -8,-8 -8,-4 8,-4");
    CHECK(polygon("ledge:t") == "-8,-8 -8,8 -4,8 -4,-8");
    CHECK(polygon("ledge:ht") == "8,-8 8,8 4,8 4,-8");
    CHECK(polygon("block:1") == "-8,8 8,-8 8,8");
    CHECK(polygon("block:1:h") == "8,8 -8,-8 -8,8");

    canvas::Cells cells;
    cells[{2, 1}] = canvas::find_tile(set, "block").value();
    cells[{3, 1}] = canvas::find_tile(set, "ledge").value();
    const auto shapes = canvas::tile_shapes(set, cells);
    REQUIRE(shapes.size() == 2);
    CHECK(shapes[0].cell == Vec2i{2, 1});
    CHECK(points_text(shapes[0].points) == "32,16 48,16 48,32 32,32");
    CHECK(shapes[0].collision_layer == 2);
    CHECK(shapes[0].collision_mask == 1);
    CHECK(shapes[0].friction == doctest::Approx(0.5));
    CHECK_FALSE(shapes[0].one_way);
    CHECK(shapes[1].one_way);
    CHECK(points_text(shapes[1].points) == "48,16 64,16 64,20 48,20");
}

TEST_CASE("turned and alternative tiles draw") {
    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("quarters.png", grid_png({{red, green}, {blue, white}}, 4));
        scene.files.write("quarters.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"q": {"texture": "quarters.png", "tiles": {"0,0": {"name": "q",
                "alternatives": {"1": {"flip_h": true, "modulate": [0, 1, 1, 1]}}}}}}})");
        scene.create("map", R"({"TileLayer2D": {"tile_set": "quarters.tileset.json",
            "texture_filter": "nearest",
            "legend": {"a": "q", "b": "q:h", "c": "q:v", "d": "q:t", "e": "q:ht", "f": "q:1",
                       "g": "q:1:h"},
            "rows": ["abcd", "efg"]}})");
        auto target = device->create_texture(
            {.width = 32, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tiles_drawn() == 7);
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        const auto quarters = [&](std::uint32_t column, std::uint32_t row) {
            const std::uint32_t x = column * 8;
            const std::uint32_t y = row * 8;
            return std::array<Rgba, 4>{
                pixel(image.value(), x + 2, y + 2), pixel(image.value(), x + 6, y + 2),
                pixel(image.value(), x + 2, y + 6), pixel(image.value(), x + 6, y + 6)};
        };
        using Quarters = std::array<Rgba, 4>;
        CHECK(quarters(0, 0) == Quarters{red, green, blue, white});
        CHECK(quarters(1, 0) == Quarters{green, red, white, blue});
        CHECK(quarters(2, 0) == Quarters{blue, white, red, green});
        CHECK(quarters(3, 0) == Quarters{red, blue, green, white});
        CHECK(quarters(0, 1) == Quarters{blue, red, white, green});
        const Rgba cyan{0, 255, 255, 255};
        CHECK(quarters(1, 1) == Quarters{green, black, cyan, blue});
        CHECK(quarters(2, 1) == Quarters{black, green, blue, cyan});
    }
}

TEST_CASE("a tile's texture origin moves its texture, and turns with the cell") {
    auto set = canvas::parse_tileset(parse(R"({"format": 1, "tile_size": [8, 4],
        "sources": {"a": {"texture": "a.png", "tiles": {"0,0": {"texture_origin": [2, -3],
            "alternatives": {"1": {"flip_h": true, "texture_origin": [0, 4]}}}}}}})"));
    REQUIRE(set.ok());
    const auto look = [&](std::string_view text) {
        const auto tile = canvas::find_tile(set.value(), text);
        REQUIRE(tile.ok());
        return canvas::tile_look(set.value(), tile.value());
    };
    const auto rect = [&](std::string_view text) {
        const canvas::TileLook found = look(text);
        return std::array<float, 4>{
            static_cast<float>(found.position.x), static_cast<float>(found.position.y),
            static_cast<float>(found.size.x), static_cast<float>(found.size.y)};
    };
    using Rect = std::array<float, 4>;
    CHECK(rect("a:0,0") == Rect{-6, 1, 8, 4});
    CHECK(rect("a:0,0:h") == Rect{-2, 1, 8, 4});
    CHECK(rect("a:0,0:v") == Rect{-6, -5, 8, 4});
    CHECK(rect("a:0,0:t") == Rect{1, -6, 4, 8});
    CHECK(rect("a:0,0:ht") == Rect{-5, -6, 4, 8});
    CHECK(rect("a:0,0:1") == Rect{-4, -6, 8, 4});
    CHECK(look("a:0,0:1").flip_h);
    CHECK(rect("a:0,0:1:t") == Rect{-6, -4, 4, 8});
    CHECK(look("a:0,0:1:t").transpose);
    CHECK_FALSE(look("a:0,0:1:t").flip_h);
    CHECK(look("a:0,0:1:t").flip_v);

    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("quarters.png", grid_png({{red, green}, {blue, white}}, 4));
        scene.files.write("tall.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"q": {"texture": "quarters.png", "tiles": {"0,0": {"name": "o",
                "texture_origin": [2, 3]}}}}})");
        scene.create("map", R"({"TileLayer2D": {"tile_set": "tall.tileset.json",
            "texture_filter": "nearest", "legend": {"o": "o", "h": "o:h"},
            "rows": ["....", ".o.h"]}})");
        auto target = device->create_texture(
            {.width = 32, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        CHECK(pixel(image.value(), 7, 6) == red);
        CHECK(pixel(image.value(), 13, 12) == white);
        CHECK(pixel(image.value(), 5, 6) == black);
        CHECK(pixel(image.value(), 7, 4) == black);
        CHECK(pixel(image.value(), 27, 6) == green);
        CHECK(pixel(image.value(), 31, 6) == red);
        CHECK(pixel(image.value(), 25, 6) == black);
    }
}

TEST_CASE("animated tiles and tiles larger than one cell") {
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"size_in_atlas": [2, 1]}, "1,0": {}}}}})") ==
          "/sources/a/tiles/1,0: it covers the texture's cell 1,0, as the tile \"0,0\" does; a "
          "tile, its size_in_atlas and its animation frames cover cells no other tile does");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,1": {}, "0,0": {"animation_frames": [1, 1], "animation_columns": 1}}}}})") ==
          "/sources/a/tiles/0,1: it covers the texture's cell 0,1, as the tile \"0,0\" does; a "
          "tile, its size_in_atlas and its animation frames cover cells no other tile does");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"animation_frames": [1, 1], "animation_separation": [1, 0]},
                    "1,0": {}}}}})") == "(valid)");
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"animation_speed": 0}}}}})")
              .starts_with("/sources/a/tiles/0,0/animation_speed: "));
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"animation_frames": [0.5, 0]}}}}})")
              .starts_with("/sources/a/tiles/0,0/animation_frames/1: "));
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"animation_mode": "loop"}}}}})")
              .starts_with("/sources/a/tiles/0,0/animation_mode: "));
    CHECK(first_error(R"({"format": 1, "sources": {"a": {"texture": "a.png",
          "tiles": {"0,0": {"size_in_atlas": [300, 300]}}}}})") ==
          "/sources/a/tiles/0,0/size_in_atlas: a tile and its animation frames cover at most "
          "65536 of the texture's cells");

    auto set = canvas::parse_tileset(parse(R"({"format": 1, "tile_size": [8, 4],
        "sources": {"a": {"texture": "a.png", "margins": [1, 2], "separation": [2, 1],
        "tiles": {"1,0": {"size_in_atlas": [2, 1], "animation_frames": [0.5, 0.25, 0.25],
                          "animation_columns": 2, "animation_separation": [1, 0],
                          "animation_mode": "random_start_times"},
                  "0,0": {}}}}})"));
    REQUIRE(set.ok());
    const canvas::AtlasSource& source = set.value().sources.at("a");
    const canvas::TileData& tile = source.tiles.at({1, 0});
    CHECK(tile.size_in_atlas == Vec2i{2, 1});
    CHECK(tile.animation_frames == std::vector<double>{0.5, 0.25, 0.25});
    CHECK(tile.animation_columns == 2);
    CHECK(tile.animation_separation == Vec2i{1, 0});
    CHECK(tile.animation_mode == canvas::TileAnimationMode::RandomStartTimes);
    CHECK(source.tiles.at({0, 0}).animation_frames == std::vector<double>{1.0});
    CHECK(canvas::tile_region(source, {1, 0}) == std::array<int, 4>{1 + 10, 2, 18, 4});
    CHECK(canvas::tile_region(source, {1, 0}, 1) == std::array<int, 4>{1 + 40, 2, 18, 4});
    CHECK(canvas::tile_region(source, {1, 0}, 2) == std::array<int, 4>{1 + 10, 2 + 5, 18, 4});
    CHECK(canvas::tile_region(source, {0, 0}) == std::array<int, 4>{1, 2, 8, 4});
    const canvas::TileLook look =
        canvas::tile_look(set.value(), canvas::TileRef{.source = "a", .atlas = {1, 0}});
    CHECK(look.size == slash::Vec2{18.0F, 4.0F});
    CHECK(look.position == slash::Vec2{-9.0F, -2.0F});

    CHECK(canvas::tile_frame(tile, 0.0) == 0);
    CHECK(canvas::tile_frame(tile, 0.49) == 0);
    CHECK(canvas::tile_frame(tile, 0.5) == 1);
    CHECK(canvas::tile_frame(tile, 0.8) == 2);
    CHECK(canvas::tile_frame(tile, 1.1) == 0);
    CHECK(canvas::tile_frame(tile, -0.1) == 2);
    CHECK(canvas::tile_frame(tile, 0.0, 0.5) == 1);
    canvas::TileData fast = tile;
    fast.animation_speed = 2.0;
    CHECK(canvas::tile_frame(fast, 0.3) == 1);
    CHECK(canvas::tile_frame(source.tiles.at({0, 0}), 123.0) == 0);
    const double start = canvas::tile_animation_offset("map", {3, 1});
    CHECK(start >= 0.0);
    CHECK(start < 1.0);
    CHECK(start == canvas::tile_animation_offset("map", {3, 1}));
    CHECK(start != canvas::tile_animation_offset("map", {1, 3}));
    CHECK(start != canvas::tile_animation_offset("other", {3, 1}));

    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("strip.png", grid_png({{red, green, blue, white}}, 4));
        scene.files.write("strip.tileset.json", R"({"format": 1, "tile_size": [4, 4],
            "sources": {"s": {"texture": "strip.png", "tiles": {
                "0,0": {"name": "flash", "animation_frames": [0.5, 0.5]},
                "2,0": {"name": "wide", "size_in_atlas": [2, 1]}}}}})");
        scene.files.write("random.tileset.json", R"({"format": 1, "tile_size": [4, 4],
            "sources": {"s": {"texture": "strip.png", "tiles": {
                "0,0": {"name": "flash", "animation_frames": [0.5, 0.5],
                        "animation_mode": "random_start_times"}}}}})");
        scene.create("map", R"({"TileLayer2D": {"tile_set": "strip.tileset.json",
            "texture_filter": "nearest", "legend": {"f": "flash", "w": "wide"},
            "rows": ["f.w"]}})");
        scene.create("random", R"({"Transform2D": {"position": [0, 4]},
            "TileLayer2D": {"tile_set": "random.tileset.json", "texture_filter": "nearest",
            "legend": {"f": "flash"}, "rows": ["f.f.f"]}})");
        auto target = device->create_texture(
            {.width = 20, .height = 8, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        const auto draw = [&](double time) {
            canvas::CanvasOptions options;
            options.target = target.value();
            options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
            options.time = time;
            REQUIRE(renderer.draw(scene.world, options).ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            return std::move(image.value());
        };
        const render::Image first = draw(0.0);
        CHECK(pixel(first, 1, 1) == red);
        CHECK(pixel(first, 5, 1) == black);
        CHECK(pixel(first, 7, 1) == blue);
        CHECK(pixel(first, 12, 1) == white);
        CHECK(pixel(first, 14, 1) == black);
        const render::Image later = draw(0.6);
        CHECK(pixel(later, 1, 1) == green);
        CHECK(pixel(later, 7, 1) == blue);
        const auto random_set = scene.assets.load<canvas::TileSet>("random.tileset.json");
        REQUIRE(random_set.ok());
        const canvas::TileData& flash = random_set.value()->sources.at("s").tiles.at({0, 0});
        std::set<int> shown;
        for (const int column : {0, 2, 4}) {
            CAPTURE(column);
            const int frame = canvas::tile_frame(
                flash, 0.0, canvas::tile_animation_offset("random", {column, 0}));
            shown.insert(frame);
            CHECK(pixel(first, static_cast<std::uint32_t>((column * 4) + 1), 5) ==
                  (frame == 0 ? red : green));
        }
        CHECK(shown.size() == 2);
    }
}

TEST_CASE("a tile set source's normal map turns light on its tiles, flipped with them") {
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("white.png", grid_png({{white}}, 8));
        scene.files.write("up.png", grid_png({{{128, 255, 128, 255}}}, 8));
        scene.files.write("down.png", grid_png({{{128, 0, 128, 255}}}, 8));
        scene.files.write("lit.tileset.json", R"({"format": 1, "tile_size": [8, 8], "sources": {
            "up": {"texture": "white.png", "normal_texture": "up.png",
                   "tiles": {"0,0": {"name": "up"}}},
            "down": {"texture": "white.png", "normal_texture": "down.png",
                     "tiles": {"0,0": {"name": "down"}}},
            "plain": {"texture": "white.png", "tiles": {"0,0": {"name": "plain"}}}}})");
        scene.create("map", R"({"TileLayer2D": {"tile_set": "lit.tileset.json",
            "texture_filter": "nearest",
            "legend": {"a": "up", "b": "up:v", "c": "down", "d": "plain"}, "rows": ["abcd"]}})");
        scene.create("night", R"({"AmbientTint2D": {"color": [0, 0, 0, 1]}})");
        scene.create("sun", R"({"SunLight2D": {}})");
        auto target = device->create_texture(
            {.width = 32, .height = 8, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tiles_drawn() == 4);
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        CHECK(pixel(image.value(), 4, 4) == white);
        CHECK(pixel(image.value(), 12, 4) == black);
        CHECK(pixel(image.value(), 20, 4) == black);
        CHECK(pixel(image.value(), 28, 4) == white);
    }
}

TEST_CASE("tile map layers are solid where their tiles have collision polygons") {
    Scene scene;
    slash::physics2d::install(scene.world);
    scene.files.write("solid.tileset.json", std::string(kSolid));
    const entt::entity ground = scene.create("ground", R"({"TileLayer2D": {
        "tile_set": "solid.tileset.json", "origin": [0, 2], "legend": {"b": "block"},
        "rows": ["bbbbb"]}})");
    scene.create("ledges", R"({"TileLayer2D": {"tile_set": "solid.tileset.json",
        "origin": [6, 1], "legend": {"l": "ledge"}, "rows": ["ll"]}})");
    scene.create("ball", R"({"Transform2D": {"position": [40, 0]}, "RigidBody2D": {},
        "Collider2D": {"shape": "circle", "radius": 4}})");
    scene.create("riser", R"({"Transform2D": {"position": [112, 40]},
        "RigidBody2D": {"gravity_scale": 0, "linear_velocity": [0, -300]},
        "Collider2D": {"shape": "circle", "radius": 4}})");
    scene.create("lander", R"({"Transform2D": {"position": [104, 0]}, "RigidBody2D": {},
        "Collider2D": {"shape": "circle", "radius": 4}})");
    const auto y_of = [&](std::string_view id) {
        return scene.world.ecs().get<world::Transform2D>(scene.world.find(id)).position.y;
    };
    for (int tick = 0; tick < 120; ++tick) {
        scene.world.step(1.0 / 60.0);
    }
    CHECK(y_of("ball") == doctest::Approx(28.0).epsilon(0.02));
    CHECK(y_of("lander") == doctest::Approx(12.0).epsilon(0.05));
    CHECK(y_of("riser") < 0.0F);

    auto hit = slash::physics2d::raycast(scene.world, {8, 0}, {8, 100});
    REQUIRE(hit.has_value());
    CHECK(scene.world.id_of(hit->entity) == "ground");
    CHECK(hit->point.y == doctest::Approx(32.0));
    REQUIRE(hit->cell.has_value());
    CHECK(*hit->cell == Vec2i{0, 2});

    CHECK(canvas::collision_shapes(scene.world).tiles == 7);
    CHECK(canvas::collision_shapes(scene.world).shapes == 3);

    auto& map = scene.world.ecs().get<world::TileLayer2D>(ground);
    scene.world.ecs().emplace<world::Transform2D>(ground).position = {0, 16};
    hit = slash::physics2d::raycast(scene.world, {8, 0}, {8, 100});
    REQUIRE(hit.has_value());
    CHECK(hit->point.y == doctest::Approx(48.0));
    map.rows = {"b...b"};
    hit = slash::physics2d::raycast(scene.world, {24, 0}, {24, 100});
    CHECK_FALSE(hit.has_value());
    CHECK(canvas::collision_shapes(scene.world).tiles == 4);

    map.rows = {"bbbbb"};
    map.collision_enabled = false;
    for (int tick = 0; tick < 30; ++tick) {
        scene.world.step(1.0 / 60.0);
    }
    CHECK(y_of("ball") > 60.0F);
    CHECK(canvas::collision_shapes(scene.world).tiles == 2);

    std::string edited(kSolid);
    edited.replace(edited.find(R"("one_way": true)"), 15, R"("one_way": false)");
    scene.files.write("solid.tileset.json", edited);
    CHECK(scene.assets.poll().size() == 1);
    auto shapes = slash::physics2d::tile_shapes(scene.world, scene.world.find("ledges"));
    REQUIRE(shapes != nullptr);
    CHECK_FALSE(shapes->front().one_way);
}

TEST_CASE("isometric cells draw and collide at their centers, down the screen") {
    const Rgba red{255, 0, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("wide.png",
                          grid_png({{red, red, red, red}, {blue, blue, blue, blue}}, 8));
        scene.files.write("diamonds.tileset.json", R"({"format": 1, "tile_shape": "isometric",
            "tile_layout": "diamond_down", "tile_size": [16, 8],
            "sources": {"w": {"texture": "wide.png", "region_size": [32, 8],
                              "tiles": {"0,0": {"name": "red"}, "0,1": {"name": "blue"}}}}})");
        scene.create("map", R"({"TileLayer2D": {"tile_set": "diamonds.tileset.json",
            "texture_filter": "nearest", "legend": {"r": "red", "b": "blue"},
            "rows": ["..b", ".r"]}})");
        auto target = device->create_texture(
            {.width = 48, .height = 24, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tiles_drawn() == 2);
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        CHECK(pixel(image.value(), 2, 12) == red);
        CHECK(pixel(image.value(), 16, 12) == blue);
        CHECK(pixel(image.value(), 36, 12) == blue);
        CHECK(pixel(image.value(), 16, 4) == black);
        CHECK(pixel(image.value(), 16, 20) == black);
    }

    auto set = canvas::parse_tileset(parse(R"({"format": 1, "tile_shape": "isometric",
        "tile_size": [16, 8], "physics_layers": [{}], "sources": {"a": {"texture": "a.png",
        "tiles": {"0,0": {"collision": [{"points": [[0, -4], [8, 0], [0, 4], [-8, 0]]}]}}}}})"));
    REQUIRE(set.ok());
    const canvas::Cells one{{Vec2i{0, 1}, canvas::TileRef{.source = "a", .atlas = {0, 0}}}};
    const auto shapes = canvas::tile_shapes(set.value(), one);
    REQUIRE(shapes.size() == 1);
    CHECK(points_text(shapes[0].points) == "16,4 24,8 16,12 8,8");
}

namespace {

constexpr std::string_view kData = R"({
    "format": 1,
    "occlusion_layers": [{}, {"light_mask": 2}],
    "custom_data_layers": [{"name": "damage", "type": "int"}, {"name": "kind", "type": "string"},
                           {"name": "push", "type": "vector2"}, {"name": "tint", "type": "color"},
                           {"name": "deadly", "type": "bool"}],
    "sources": {"main": {"texture": "main.png", "tiles": {
        "0,0": {"name": "wall", "custom_data": {"kind": "wall"},
                "occlusion": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]],
                               "cull_mode": "clockwise"},
                              {"layer": 1, "points": [[-8, 0], [8, 4]], "closed": false}],
                "alternatives": {"1": {"flip_h": true, "custom_data": {"damage": 3}}}},
        "1,0": {"name": "lava", "custom_data": {"damage": 5, "kind": "lava", "push": [1.5, 0],
                                                "deadly": true}}}}}
})";

}

TEST_CASE("tile sets give tiles occluders and custom data, all checked") {
    CHECK(first_error(kData) == "(valid)");
    auto parsed = canvas::parse_tileset(parse(kData));
    REQUIRE(parsed.ok());
    const canvas::TileSet& set = parsed.value();
    REQUIRE(set.occlusion_layers.size() == 2);
    CHECK(set.occlusion_layers[0].light_mask == 1);
    CHECK(set.occlusion_layers[1].light_mask == 2);
    const canvas::TileRef wall{.source = "main", .atlas = {0, 0}};
    const canvas::TileData* walls = set.find(wall);
    REQUIRE(walls != nullptr);
    REQUIRE(walls->occlusion.size() == 2);
    CHECK(points_text(walls->occlusion[0].points) == "-8,-8 8,-8 8,8 -8,8");
    CHECK(walls->occlusion[0].layer == 0);
    CHECK(walls->occlusion[0].closed);
    CHECK(walls->occlusion[0].cull == canvas::TileCull::Clockwise);
    CHECK(walls->occlusion[1].layer == 1);
    CHECK_FALSE(walls->occlusion[1].closed);
    CHECK(walls->occlusion[1].cull == canvas::TileCull::Disabled);

    const canvas::TileRef lava{.source = "main", .atlas = {1, 0}};
    CHECK(set.custom_data_layer("kind") == 1);
    CHECK(set.custom_data_layer("speed") == -1);
    CHECK(set.custom_data(lava, "damage") == json::Value(5));
    CHECK(set.custom_data(lava, "push") == parse("[1.5, 0]"));
    CHECK(set.custom_data(lava, "deadly") == json::Value(true));
    CHECK(set.custom_data(wall, "kind") == json::Value("wall"));
    CHECK(set.custom_data(wall, "damage") == json::Value(0));
    CHECK(set.custom_data(wall, "push") == parse("[0, 0]"));
    CHECK(set.custom_data(wall, "tint") == parse("[0, 0, 0, 1]"));
    CHECK(set.custom_data(wall, "deadly") == json::Value(false));
    const canvas::TileRef flipped{.source = "main", .atlas = {0, 0}, .alternative = 1};
    CHECK(set.custom_data(flipped, "damage") == json::Value(3));
    CHECK(set.custom_data(flipped, "kind") == json::Value(""));
    CHECK_FALSE(set.custom_data(lava, "speed").has_value());
    CHECK_FALSE(
        set.custom_data({.source = "main", .atlas = {0, 0}, .alternative = 2}, "kind").has_value());
    CHECK_FALSE(set.custom_data({.source = "main", .atlas = {5, 5}}, "kind").has_value());

    const auto with = [](std::string_view from, std::string_view to) {
        std::string text(kData);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    CHECK(first_error(with(R"("occlusion_layers": [{}, {"light_mask": 2}],)", "")) ==
          "/sources/main/tiles/0,0/occlusion/0/layer: the tile set has no occlusion layers; add "
          "one to occlusion_layers");
    CHECK(first_error(with(R"("layer": 1,)", R"("layer": 2,)")) ==
          "/sources/main/tiles/0,0/occlusion/1/layer: the tile set has occlusion layers 0 to 1");
    CHECK(first_error(with(R"(, "closed": false)", "")) ==
          "/sources/main/tiles/0,0/occlusion/1/points: a closed occluder has at least three "
          "points; an open one, two");
    CHECK(first_error(with(R"("clockwise")", R"("both")"))
              .starts_with("/sources/main/tiles/0,0/occlusion/0/cull_mode"));
    CHECK(first_error(with(R"("light_mask": 2)", R"("light_mask": -1)"))
              .starts_with("/occlusion_layers/1/light_mask"));
    CHECK(first_error(with(R"("damage": 5)", R"("damag": 5)")) ==
          "/sources/main/tiles/1,0/custom_data/damag: the tile set has no custom data layer "
          "named \"damag\"; did you mean \"damage\"?");
    CHECK(first_error(with(R"("damage": 5)", R"("damage": 5.5)")) ==
          "/sources/main/tiles/1,0/custom_data/damage: the layer \"damage\" holds int values: a "
          "whole number");
    CHECK(first_error(with(R"("push": [1.5, 0])", R"("push": [1.5])")) ==
          "/sources/main/tiles/1,0/custom_data/push: the layer \"push\" holds vector2 values: "
          "[x, y] in numbers");
    CHECK(first_error(with(R"("deadly": true)", R"("deadly": 1)")) ==
          "/sources/main/tiles/1,0/custom_data/deadly: the layer \"deadly\" holds bool values: "
          "true or false");
    CHECK(first_error(with(R"("damage": 3)", R"("kind": 3)")) ==
          "/sources/main/tiles/0,0/alternatives/1/custom_data/kind: the layer \"kind\" holds "
          "string values: a string");
    CHECK(first_error(with(R"({"name": "deadly", "type": "bool"})",
                           R"({"name": "kind", "type": "bool"})")) ==
          "/custom_data_layers/4/name: another custom data layer is named \"kind\"");
    CHECK(first_error(with(R"("type": "color")", R"("type": "colour")"))
              .starts_with("/custom_data_layers/3/type"));
    std::string no_layers(kData);
    const std::size_t layers_at = no_layers.find("\"custom_data_layers\"");
    no_layers.erase(layers_at, no_layers.find("\"sources\"") - layers_at);
    CHECK(first_error(no_layers) == "/sources/main/tiles/0,0/custom_data/kind: the tile set has "
                                    "no custom data layers; add one to custom_data_layers");
}

TEST_CASE("a tile's occluders turn with its cell, and a mirrored one culls the other way") {
    auto parsed = canvas::parse_tileset(parse(R"({"format": 1, "occlusion_layers": [{}],
        "sources": {"a": {"texture": "a.png", "tiles": {"0,0": {
            "occlusion": [{"points": [[0, 0], [4, 0], [4, 2]], "cull_mode": "clockwise"}],
            "alternatives": {"1": {"flip_h": true}}}}}}})"));
    REQUIRE(parsed.ok());
    const canvas::TileSet& set = parsed.value();
    const auto turned = [&](canvas::TileRef tile) {
        const std::vector<canvas::TileOccluder> occluders = canvas::tile_occluders(set, tile);
        REQUIRE(occluders.size() == 1);
        return points_text(occluders[0].points) + " " +
               std::string(canvas::kTileCullNames.at(static_cast<std::size_t>(occluders[0].cull)));
    };
    const canvas::TileRef plain{.source = "a", .atlas = {0, 0}};
    CHECK(turned(plain) == "0,0 4,0 4,2 clockwise");
    canvas::TileRef tile = plain;
    tile.flip_h = true;
    CHECK(turned(tile) == "0,0 -4,0 -4,2 counter_clockwise");
    tile.flip_v = true;
    CHECK(turned(tile) == "0,0 -4,0 -4,-2 clockwise");
    tile = plain;
    tile.transpose = true;
    CHECK(turned(tile) == "0,0 0,4 2,4 counter_clockwise");
    CHECK(canvas::tile_occluders(set, {.source = "a", .atlas = {0, 0}, .alternative = 1}).empty());
    CHECK(canvas::tile_occluders(set, {.source = "a", .atlas = {3, 0}}).empty());
}

TEST_CASE("tiles' occluders cast shadows in their cells") {
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<std::unique_ptr<render::RenderDevice>> devices = drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.write("white.png", grid_png({{white, white, white}}, 8));
        scene.files.write("walls.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "occlusion_layers": [{}, {"light_mask": 2}],
            "sources": {"white": {"texture": "white.png", "tiles": {
                "0,0": {"name": "floor"},
                "1,0": {"name": "wall",
                        "occlusion": [{"points": [[-4, -4], [4, -4], [4, 4], [-4, 4]]}]},
                "2,0": {"name": "fence",
                        "occlusion": [{"layer": 1, "points": [[-4, 0], [4, 0]],
                                       "closed": false}]}}}}})");
        scene.create("floor", R"({"TileLayer2D": {"tile_set": "walls.tileset.json",
            "legend": {"f": "floor"}, "rows": ["ffff", "ffff", "ffff"]}})");
        const entt::entity walls =
            scene.create("walls", R"({"TileLayer2D": {"tile_set": "walls.tileset.json",
                "legend": {"w": "wall", "f": "fence"}, "rows": [".w.f"]}})");
        scene.create("night", R"({"AmbientTint2D": {"color": [0, 0, 0, 1]}})");
        const entt::entity sun = scene.create("sun", R"({"SunLight2D": {"shadow_enabled": true}})");
        auto target = device->create_texture(
            {.width = 32, .height = 24, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        const auto draw = [&] {
            REQUIRE(renderer.draw(scene.world, options).ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            return std::array{pixel(image.value(), 4, 12), pixel(image.value(), 12, 12),
                              pixel(image.value(), 12, 20), pixel(image.value(), 28, 12)};
        };
        CHECK(draw() == std::array{white, black, black, white});
        CHECK(renderer.shadows_drawn() > 0);
        scene.world.ecs().get<world::TileLayer2D>(walls).occlusion_enabled = false;
        CHECK(draw() == std::array{white, white, white, white});
        scene.world.ecs().get<world::TileLayer2D>(walls).occlusion_enabled = true;
        scene.world.ecs().get<world::SunLight2D>(sun).shadow_layers = 2;
        CHECK(draw() == std::array{white, white, white, black});
    }
}

TEST_CASE("tile sets give tiles navigation outlines, checked and turned with their cells") {
    constexpr std::string_view kNavigation = R"({"format": 1,
        "navigation_layers": [{}, {"layers": 6}],
        "sources": {"a": {"texture": "a.png", "tiles": {"0,0": {
            "navigation": [{"points": [[-8, -8], [8, -8], [8, 0]]},
                           {"layer": 1, "points": [[-8, 0], [8, 0], [8, 8], [-8, 8]]}],
            "alternatives": {"1": {"navigation": [{"points": [[0, 0], [4, 0], [4, 4]]}]},
                             "2": {"flip_v": true}}}}}}})";
    CHECK(first_error(kNavigation) == "(valid)");
    auto parsed = canvas::parse_tileset(parse(kNavigation));
    REQUIRE(parsed.ok());
    const canvas::TileSet& set = parsed.value();
    REQUIRE(set.navigation_layers.size() == 2);
    CHECK(set.navigation_layers[0].layers == 1);
    CHECK(set.navigation_layers[1].layers == 6);

    const auto turned = [&](canvas::TileRef tile) {
        std::string out;
        for (const canvas::TileNavigation& outline : canvas::tile_navigation(set, tile)) {
            out += (out.empty() ? "" : " | ") + std::to_string(outline.layer) + ": " +
                   points_text(outline.points);
        }
        return out;
    };
    const canvas::TileRef plain{.source = "a", .atlas = {0, 0}};
    CHECK(turned(plain) == "0: -8,-8 8,-8 8,0 | 1: -8,0 8,0 8,8 -8,8");
    canvas::TileRef tile = plain;
    tile.flip_h = true;
    CHECK(turned(tile) == "0: -8,0 -8,-8 8,-8 | 1: 8,8 -8,8 -8,0 8,0");
    tile.flip_v = true;
    CHECK(turned(tile) == "0: 8,8 -8,8 -8,0 | 1: 8,0 -8,0 -8,-8 8,-8");
    tile = plain;
    tile.transpose = true;
    CHECK(turned(tile) == "0: 0,8 -8,8 -8,-8 | 1: 8,-8 8,8 0,8 0,-8");
    CHECK(turned({.source = "a", .atlas = {0, 0}, .alternative = 1}) == "0: 0,0 4,0 4,4");
    CHECK(turned({.source = "a", .atlas = {0, 0}, .alternative = 2}).empty());

    const auto with = [&](std::string_view from, std::string_view to) {
        std::string text(kNavigation);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    CHECK(first_error(with(R"("navigation_layers": [{}, {"layers": 6}],)", "")) ==
          "/sources/a/tiles/0,0/navigation/0/layer: the tile set has no navigation layers; add "
          "one to navigation_layers");
    CHECK(first_error(with(R"("layer": 1,)", R"("layer": 2,)")) ==
          "/sources/a/tiles/0,0/navigation/1/layer: the tile set has navigation layers 0 to 1");
    CHECK(first_error(with("[[0, 0], [4, 0], [4, 4]]", "[[0, 0], [4, 4], [4, 0], [0, 4]]")) ==
          "/sources/a/tiles/0,0/alternatives/1/navigation/0/points: the outline has no area or "
          "crosses itself");
    CHECK(first_error(with("[[0, 0], [4, 0], [4, 4]]", "[[0, 0], [4, 0]]"))
              .starts_with("/sources/a/tiles/0,0/alternatives/1/navigation/0/points"));
    CHECK(first_error(with(R"("layers": 6)", R"("layers": -1)"))
              .starts_with("/navigation_layers/1/layers"));
}

namespace {

bool images_equal(const render::Image& a, const render::Image& b) {
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

render::Image render_scene(canvas::CanvasRenderer& renderer, world::World& world,
                           render::RenderDevice& device, render::TextureId target, float width,
                           float height, double time = 0.0,
                           canvas::FrameContents* contents = nullptr) {
    canvas::CanvasOptions options;
    options.target = target;
    options.width = width;
    options.height = height;
    options.pixel_width = static_cast<std::uint32_t>(width);
    options.pixel_height = static_cast<std::uint32_t>(height);
    options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
    options.time = time;
    options.contents = contents;
    REQUIRE(renderer.draw(world, options).ok());
    auto image = device.read_texture(target);
    REQUIRE(image.ok());
    return std::move(image.value());
}

std::vector<std::string> grid_rows(int width, int height, char fill) {
    return std::vector<std::string>(static_cast<std::size_t>(height),
                                    std::string(static_cast<std::size_t>(width), fill));
}

}

TEST_CASE("tilemap 128x128 panning camera culls offscreen chunks without rebuilding") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba yellow{255, 255, 0, 255};
    const Rgba magenta{255, 0, 255, 255};
    const Rgba cyan{0, 255, 255, 255};
    const std::string tile_json = R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "atlas.png", "tiles": {
            "0,0": {"name": "a"}, "1,0": {"name": "b"}, "2,0": {"name": "y"},
            "3,0": {"name": "m"}, "4,0": {"name": "c"}}}}})";
    scene.files.write("atlas.png", grid_png({{red, blue, yellow, magenta, cyan}}, 8));
    scene.files.write("chunk.tileset.json", tile_json);
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "chunk.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"a", "a"}, {"b", "b"}, {"y", "y"}, {"m", "m"}, {"c", "c"}};
    layer.rows = grid_rows(128, 128, 'a');
    for (int r = 0; r < 128; ++r) {
        for (int c = 0; c < 128; ++c) {
            if (((r / 16) + (c / 16)) % 2 == 1) {
                layer.rows[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = 'b';
            }
        }
    }
    layer.rows[16][16] = 'y';
    layer.rows[64][64] = 'm';
    layer.rows[112][112] = 'c';
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    const entt::entity camera = scene.create("cam", R"({"Transform2D": {"position": [512, 512]},
        "Camera2D": {"enabled": true}})");
    ui::set_viewport(scene.world, {128.0F, 128.0F});

    auto target = device->create_texture(
        {.width = 128, .height = 128, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);

    const render::Image culled_center =
        render_scene(renderer, scene.world, *device, target.value(), 128.0F, 128.0F);
    const auto center_stats = renderer.tile_map_stats();
    CHECK(center_stats.chunks_total == 64);
    CHECK(center_stats.chunks_rebuilt == 64);
    CHECK(center_stats.chunks_culled > 0);
    CHECK(center_stats.chunks_visible < 64);
    CHECK(center_stats.chunks_invalid == 0);
    CHECK(center_stats.chunks_total ==
          center_stats.chunks_visible + center_stats.chunks_culled + center_stats.chunks_invalid);
    CHECK(renderer.tiles_drawn() < 128U * 128U);
    const std::size_t center_triangles = device->stats().triangles;
    CHECK(center_triangles < 128U * 128U * 2U);
    CHECK(pixel(culled_center, 68, 68) == magenta);

    canvas::FrameContents ref_contents;
    const render::Image ref_center = render_scene(renderer, scene.world, *device, target.value(),
                                                  128.0F, 128.0F, 0.0, &ref_contents);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_culled == 0);
    CHECK(images_equal(culled_center, ref_center));

    scene.world.ecs().get<world::Transform2D>(camera).position = {128.0F, 128.0F};
    const render::Image culled_nw =
        render_scene(renderer, scene.world, *device, target.value(), 128.0F, 128.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_culled > 0);
    CHECK(renderer.tile_map_stats().chunks_visible < 64);
    CHECK(pixel(culled_nw, 68, 68) == yellow);
    CHECK_FALSE(images_equal(culled_center, culled_nw));
    const render::Image ref_nw = render_scene(renderer, scene.world, *device, target.value(),
                                              128.0F, 128.0F, 0.0, &ref_contents);
    CHECK(images_equal(culled_nw, ref_nw));

    scene.world.ecs().get<world::Transform2D>(camera).position = {896.0F, 896.0F};
    const render::Image culled_se =
        render_scene(renderer, scene.world, *device, target.value(), 128.0F, 128.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_culled > 0);
    CHECK(pixel(culled_se, 68, 68) == cyan);
    CHECK_FALSE(images_equal(culled_center, culled_se));
    CHECK_FALSE(images_equal(culled_nw, culled_se));
    const render::Image ref_se = render_scene(renderer, scene.world, *device, target.value(),
                                              128.0F, 128.0F, 0.0, &ref_contents);
    CHECK(images_equal(culled_se, ref_se));
}

TEST_CASE("single-tile raw in-place edit rebuilds only one chunk and handles rows, legend, "
          "reload, and negative origin") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const Warnings warnings;
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    const Rgba green{0, 255, 0, 255};
    scene.files.write("atlas.png", grid_png({{red, blue, green}}, 8));
    scene.files.write("edit.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "atlas.png", "tiles": {
            "0,0": {"name": "a"}, "1,0": {"name": "b"}, "2,0": {"name": "c"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "edit.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"a", "a"}, {"b", "b"}};
    layer.rows = grid_rows(64, 64, 'a');
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    ui::set_viewport(scene.world, {512.0F, 512.0F});

    auto target = device->create_texture(
        {.width = 512, .height = 512, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);

    render::Image img =
        render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_total == 16);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 16);
    CHECK(pixel(img, (35 * 8) + 4, (20 * 8) + 4) == red);

    scene.world.ecs().get<world::TileLayer2D>(map).rows[20][35] = 'b';
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 1);
    CHECK(pixel(img, (35 * 8) + 4, (20 * 8) + 4) == blue);

    scene.world.ecs().get<world::TileLayer2D>(map).rows[20][36] = 'b';
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 1);
    CHECK(pixel(img, (36 * 8) + 4, (20 * 8) + 4) == blue);

    scene.world.ecs().get<world::TileLayer2D>(map).rows[0][0] = 'b';
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 1);
    CHECK(pixel(img, 4, 4) == blue);

    scene.world.ecs().get<world::TileLayer2D>(map).rows.emplace_back(16, 'b');
    (void)render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_total == 17);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 1);

    scene.world.ecs().get<world::TileLayer2D>(map).rows.pop_back();
    (void)render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_total == 16);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);

    scene.world.ecs().get<world::TileLayer2D>(map).legend["b"] = "c";
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 16);
    CHECK(pixel(img, (35 * 8) + 4, (20 * 8) + 4) == green);

    scene.files.write("edit.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "atlas.png", "tiles": {
            "0,0": {"name": "a"}, "1,0": {"name": "c"}, "2,0": {"name": "b"}}}}})");
    scene.assets.poll();
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 16);
    CHECK(pixel(img, (35 * 8) + 4, (20 * 8) + 4) == blue);

    auto& broken = scene.world.ecs().get<world::TileLayer2D>(map);
    const std::string saved_row = broken.rows[1];
    broken.rows[1] = std::string(64, '?');
    (void)render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tiles_drawn() == 0);
    broken.rows[1] = saved_row;
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tiles_drawn() == 64U * 64U);
    CHECK(pixel(img, (35 * 8) + 4, (20 * 8) + 4) == blue);

    auto& neg = scene.world.ecs().get<world::TileLayer2D>(map);
    neg.origin = {-20, -20};
    neg.rows = grid_rows(24, 24, 'a');
    scene.world.ecs().get<world::Transform2D>(map).position = {200.0F, 200.0F};
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_total == 9);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 9);
    CHECK(pixel(img, 200 - 4, 200 - 4) == red);

    scene.world.ecs().get<world::TileLayer2D>(map).rows[19][19] = 'b';
    img = render_scene(renderer, scene.world, *device, target.value(), 512.0F, 512.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 1);
    CHECK(pixel(img, 200 - 4, 200 - 4) == blue);
}

TEST_CASE("oversized tiles and texture origins outside viewport cell grid are not prematurely "
          "culled") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    std::vector<std::vector<Rgba>> atlas(7, std::vector<Rgba>(7, red));
    atlas[6][6] = green;
    scene.files.write("big.png", grid_png(atlas, 8));
    scene.files.write("big.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"b": {"texture": "big.png", "tiles": {
            "0,0": {"name": "huge", "size_in_atlas": [6, 6]},
            "6,6": {"name": "shifted", "texture_origin": [0, -24]}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "big.tileset.json";
    layer.filter = "nearest";
    layer.origin = {-2, -2};
    layer.legend = {{"h", "huge"}, {"s", "shifted"}};
    layer.rows = {"....s", ".....", ".....", ".....", "h...."};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    const render::Image culled =
        render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
    CHECK(renderer.tile_map_stats().chunks_total == 2);
    CHECK(renderer.tile_map_stats().chunks_visible == 2);
    CHECK(renderer.tile_map_stats().chunks_culled == 0);
    canvas::FrameContents contents;
    const render::Image ref =
        render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0, &contents);
    CHECK(images_equal(culled, ref));
    CHECK(pixel(culled, 4, 24) == red);
    CHECK(pixel(culled, 20, 12) == green);
}

TEST_CASE("animated tiles advance only in visible chunks without rebuilding static chunks") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    const Rgba blue{0, 0, 255, 255};
    scene.files.write("anim.png", grid_png({{red, green, blue}}, 8));
    scene.files.write("anim.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"a": {"texture": "anim.png", "tiles": {
            "0,0": {"name": "blink", "animation_frames": [0.5, 0.5]},
            "2,0": {"name": "solid"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "anim.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"b", "blink"}, {"s", "solid"}};
    std::string row(40, '.');
    row[0] = 'b';
    row[20] = 's';
    row[35] = 'b';
    layer.rows = {row};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    const entt::entity cam = scene.create("cam", R"({"Transform2D": {"position": [160, 0]},
        "Camera2D": {"enabled": true}})");
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);

    render::Image img =
        render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0);
    CHECK(renderer.tile_map_stats().chunks_total == 3);
    CHECK(renderer.tile_map_stats().chunks_visible == 1);
    CHECK(renderer.tile_map_stats().chunks_culled == 2);
    CHECK(renderer.tile_map_stats().animated_tiles_updated == 0);
    CHECK(pixel(img, 20, 20) == blue);

    img = render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.6);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_culled == 2);
    CHECK(renderer.tile_map_stats().animated_tiles_updated == 0);
    CHECK(pixel(img, 20, 20) == blue);

    scene.world.ecs().get<world::Transform2D>(cam).position = {0.0F, 0.0F};
    img = render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.6);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_visible == 1);
    CHECK(renderer.tile_map_stats().chunks_culled == 2);
    CHECK(renderer.tile_map_stats().animated_tiles_updated == 1);
    CHECK(pixel(img, 20, 20) == green);

    scene.world.ecs().get<world::Transform2D>(cam).position = {static_cast<float>(35 * 8), 0.0F};
    img = render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.6);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_visible == 1);
    CHECK(renderer.tile_map_stats().chunks_culled == 2);
    CHECK(renderer.tile_map_stats().animated_tiles_updated == 1);
    CHECK(pixel(img, 20, 20) == green);

    img = render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 1.2);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().animated_tiles_updated == 1);
    CHECK(pixel(img, 20, 20) == red);
}

TEST_CASE("chunked draw order matches independent decode_cells and draw_order across all four "
          "tile shapes") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const std::array<std::string_view, 4> shapes = {"square", "isometric", "half_offset_square",
                                                    "hexagon"};
    struct EmittedQuad {
        std::string_view texture;
        std::array<render::Vertex2D, 6> vertices{};
    };
    for (const std::string_view shape : shapes) {
        CAPTURE(shape);
        Scene scene;
        const Rgba red{255, 0, 0, 255};
        const Rgba green{0, 255, 0, 255};
        const Rgba blue{0, 0, 255, 255};
        const Rgba yellow{255, 255, 0, 255};
        scene.files.write("s0.png", grid_png({{red, red}, {green, green}}, 8));
        scene.files.write("s1.png", grid_png({{blue, blue}, {yellow, yellow}}, 8));
        const std::string tileset =
            std::string(R"({"format": 1, "tile_size": [16, 12], "tile_shape": ")") +
            std::string(shape) +
            R"(", "sources": {
                "a": {"texture": "s0.png", "region_size": [8, 8],
                      "tiles": {"0,0": {"name": "tall_a", "size_in_atlas": [2, 2]}}},
                "b": {"texture": "s1.png", "region_size": [8, 8],
                      "tiles": {"0,0": {"name": "tall_b", "size_in_atlas": [2, 2]}}}}})";
        scene.files.write("shape.tileset.json", tileset);
        const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
        world::TileLayer2D layer;
        layer.tile_set = "shape.tileset.json";
        layer.filter = "nearest";
        layer.origin = {-9, -9};
        layer.legend = {{"a", "tall_a"}, {"b", "tall_b"}};
        layer.rows.reserve(40);
        for (int r = 0; r < 40; ++r) {
            if (r == 5 || r == 11) {
                layer.rows.emplace_back();
                continue;
            }
            std::string row;
            row.reserve(40);
            for (int c = 0; c < 40; ++c) {
                if ((r + c) % 4 == 1) {
                    row.push_back('.');
                } else {
                    row.push_back(((r + c) % 2 == 0) ? 'a' : 'b');
                }
            }
            layer.rows.push_back(std::move(row));
        }
        const world::TileLayer2D layer_copy = layer;
        scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
        const auto loaded_set = scene.assets.load<canvas::TileSet>("shape.tileset.json");
        REQUIRE(loaded_set.ok());
        const canvas::TileSet& set = *loaded_set.value();
        const auto decoded = canvas::decode_cells(layer_copy, set);
        REQUIRE(decoded.ok());
        const auto expected_order = canvas::draw_order(set, decoded.value());
        REQUIRE(!expected_order.empty());

        const Vec2 focus = canvas::map_to_local(set, Vec2i{0, 0});
        const entt::entity cam = scene.create("cam", R"({"Transform2D": {},
            "Camera2D": {"enabled": true}})");
        scene.world.ecs().get<world::Transform2D>(cam).position = focus;
        ui::set_viewport(scene.world, {64.0F, 64.0F});

        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        const render::Image culled =
            render_scene(renderer, scene.world, *device, target.value(), 64.0F, 64.0F);
        const auto culled_stats = renderer.tile_map_stats();
        CHECK(culled_stats.chunks_total == 9);
        CHECK(culled_stats.chunks_visible > 0);
        CHECK(culled_stats.chunks_culled > 0);
        CHECK(culled_stats.chunks_total == culled_stats.chunks_visible +
                                               culled_stats.chunks_culled +
                                               culled_stats.chunks_invalid);

        canvas::FrameContents contents;
        (void)render_scene(renderer, scene.world, *device, target.value(), 64.0F, 64.0F, 0.0,
                           &contents);

        std::vector<EmittedQuad> emitted;
        struct IndexedPiece {
            std::size_t order = 0;
            const canvas::FramePiece* piece = nullptr;
        };
        std::vector<IndexedPiece> pieces;
        for (const auto& item : contents.items) {
            if (item.kind == canvas::FrameItem::Kind::Tiles) {
                for (const auto& piece : item.pieces) {
                    pieces.push_back({.order = piece.order, .piece = &piece});
                }
            }
        }
        std::ranges::sort(
            pieces, [](const IndexedPiece& a, const IndexedPiece& b) { return a.order < b.order; });
        for (const auto& entry : pieces) {
            const auto& v = entry.piece->vertices;
            REQUIRE(v.size() % 6 == 0);
            for (std::size_t i = 0; i < v.size(); i += 6) {
                EmittedQuad q;
                q.texture = entry.piece->texture;
                for (std::size_t k = 0; k < 6; ++k) {
                    q.vertices[k] = v[i + k];
                }
                emitted.push_back(q);
            }
        }
        REQUIRE(emitted.size() == expected_order.size());

        const auto tex0_img = scene.assets.load<render::Image>("s0.png");
        const auto tex1_img = scene.assets.load<render::Image>("s1.png");
        REQUIRE(tex0_img.ok());
        REQUIRE(tex1_img.ok());
        auto tex0 = device->create_texture({.width = tex0_img.value()->width,
                                            .height = tex0_img.value()->height,
                                            .filter = render::Filter::Nearest},
                                           tex0_img.value()->pixels);
        auto tex1 = device->create_texture({.width = tex1_img.value()->width,
                                            .height = tex1_img.value()->height,
                                            .filter = render::Filter::Nearest},
                                           tex1_img.value()->pixels);
        REQUIRE(tex0.ok());
        REQUIRE(tex1.ok());

        auto ref_target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(ref_target.ok());
        render::Frame frame;
        frame.target = ref_target.value();
        frame.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        frame.view = render::pixel_projection(64.0F, 64.0F);
        REQUIRE(device->begin_frame(frame).ok());

        for (std::size_t i = 0; i < expected_order.size(); ++i) {
            const auto& [cell, tile] = *expected_order[i];
            const canvas::AtlasSource& src = set.sources.find(tile.source)->second;
            CHECK(emitted[i].texture == src.texture);
            const canvas::TileLook look = canvas::tile_look(set, tile);
            const Vec2 center = canvas::map_to_local(set, cell);
            const float x0 = center.x + look.position.x;
            const float y0 = center.y + look.position.y;
            const float x1 = x0 + look.size.x;
            const float y1 = y0 + look.size.y;
            const Vec2 s0 = contents.camera.canvas.apply({x0, y0});
            const Vec2 s1 = contents.camera.canvas.apply({x1, y1});
            CHECK(emitted[i].vertices[0].x == doctest::Approx(s0.x).epsilon(0.01));
            CHECK(emitted[i].vertices[0].y == doctest::Approx(s0.y).epsilon(0.01));
            CHECK(emitted[i].vertices[4].x == doctest::Approx(s1.x).epsilon(0.01));
            CHECK(emitted[i].vertices[4].y == doctest::Approx(s1.y).epsilon(0.01));

            const std::array<std::uint8_t, 4> rgba{255, 255, 255, 255};
            const auto [rx, ry, rw, rh] = canvas::tile_region(src, tile.atlas, 0);
            const auto w = static_cast<float>(tex0_img.value()->width);
            const auto h = static_cast<float>(tex0_img.value()->height);
            const float u0 = static_cast<float>(rx) / w;
            const float v0 = static_cast<float>(ry) / h;
            const float u1 = static_cast<float>(rx + rw) / w;
            const float v1 = static_cast<float>(ry + rh) / h;
            const render::Vertex2D tl{.x = slash::to_float(s0.x),
                                      .y = slash::to_float(s0.y),
                                      .u = u0,
                                      .v = v0,
                                      .rgba = rgba};
            const render::Vertex2D tr{.x = slash::to_float(s1.x),
                                      .y = slash::to_float(s0.y),
                                      .u = u1,
                                      .v = v0,
                                      .rgba = rgba};
            const render::Vertex2D bl{.x = slash::to_float(s0.x),
                                      .y = slash::to_float(s1.y),
                                      .u = u0,
                                      .v = v1,
                                      .rgba = rgba};
            const render::Vertex2D br{.x = slash::to_float(s1.x),
                                      .y = slash::to_float(s1.y),
                                      .u = u1,
                                      .v = v1,
                                      .rgba = rgba};
            const std::array<render::Vertex2D, 6> quad{tl, tr, bl, tr, br, bl};
            const render::TextureId tex = src.texture == "s0.png" ? tex0.value() : tex1.value();
            REQUIRE(device->draw(tex, quad, {}).ok());
        }
        REQUIRE(device->end_frame().ok());
        const auto independent_ref = device->read_texture(ref_target.value());
        REQUIRE(independent_ref.ok());
        CHECK(images_equal(culled, independent_ref.value()));
        device->destroy_texture(tex0.value());
        device->destroy_texture(tex1.value());
    }
}

TEST_CASE("tilemap culling bypasses parallax repeats, frame summaries, and handles rotated and "
          "negatively scaled transforms") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const Rgba red{255, 0, 0, 255};
    const Rgba blue{0, 0, 255, 255};

    {
        Scene scene;
        scene.files.write("p.png", grid_png({{red}}, 8));
        scene.files.write("p.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"m": {"texture": "p.png", "tiles": {"0,0": {"name": "r"}}}}})");
        const entt::entity parallax = scene.create("parallax", R"({"Transform2D": {},
            "Parallax2D": {"repeat_size": [64, 64], "repeat_times": 3}})");
        const entt::entity map = scene.create("map", R"({"Transform2D": {"position": [72, 72]}})");
        scene.world.ecs().get<world::Transform2D>(parallax).children.push_back(map);
        world::TileLayer2D layer;
        layer.tile_set = "p.tileset.json";
        layer.filter = "nearest";
        layer.legend = {{"r", "r"}};
        layer.rows = {"r"};
        scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
        ui::set_viewport(scene.world, {64.0F, 64.0F});

        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        const render::Image img =
            render_scene(renderer, scene.world, *device, target.value(), 64.0F, 64.0F);
        CHECK(renderer.tile_map_stats().chunks_culled == 0);
        CHECK(pixel(img, 8, 8) == red);
    }

    {
        Scene scene;
        scene.files.write("r.png", grid_png({{red, blue}}, 8));
        scene.files.write("r.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"m": {"texture": "r.png", "tiles": {
                "0,0": {"name": "a"}, "1,0": {"name": "b"}}}}})");
        const entt::entity map = scene.create("map", R"({"Transform2D": {
            "position": [64, 64], "scale": [-1.5, -1.0], "rotation": 0.35}})");
        world::TileLayer2D layer;
        layer.tile_set = "r.tileset.json";
        layer.filter = "nearest";
        layer.legend = {{"a", "a"}, {"b", "b"}};
        layer.rows = grid_rows(32, 32, 'a');
        for (int r = 0; r < 32; ++r) {
            for (int c = 0; c < 32; ++c) {
                if ((r + c) % 3 == 0) {
                    layer.rows[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = 'b';
                }
            }
        }
        scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
        scene.create("cam", R"({"Transform2D": {"rotation": 0.65},
            "Camera2D": {"enabled": true, "ignore_rotation": false}})");
        ui::set_viewport(scene.world, {128.0F, 128.0F});

        auto target = device->create_texture({.width = 128,
                                              .height = 128,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        const render::Image culled =
            render_scene(renderer, scene.world, *device, target.value(), 128.0F, 128.0F);
        const auto culled_stats = renderer.tile_map_stats();
        CHECK(culled_stats.chunks_total == 4);
        CHECK(culled_stats.chunks_total == culled_stats.chunks_visible +
                                               culled_stats.chunks_culled +
                                               culled_stats.chunks_invalid);
        CHECK(culled_stats.chunks_culled > 0);
        canvas::FrameContents contents;
        const render::Image ref = render_scene(renderer, scene.world, *device, target.value(),
                                               128.0F, 128.0F, 0.0, &contents);
        CHECK(renderer.tile_map_stats().chunks_culled == 0);
        std::size_t reported_tiles = 0;
        for (const auto& item : contents.items) {
            if (item.kind == canvas::FrameItem::Kind::Tiles) {
                reported_tiles += item.count;
            }
        }
        CHECK(reported_tiles == 32U * 32U);
        CHECK(images_equal(culled, ref));
    }
}

TEST_CASE("tilemap culling preserves tiles needed by reflections") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    scene.files.write("ref.png", grid_png({{red}}, 8));
    scene.files.write("ref.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "ref.png", "tiles": {"0,0": {"name": "r"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {"position": [0, -12]}})");
    world::TileLayer2D layer;
    layer.tile_set = "ref.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"r", "r"}};
    layer.rows = {"r"};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    scene.create("mirror", R"({"Transform2D": {"position": [0, 2]},
        "Reflection2D": {"size": [32, 24], "sort_order": 1, "opacity": 1.0, "fade": 0.0}})");
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    const render::Image culled =
        render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
    CHECK(renderer.tile_map_stats().chunks_culled == 0);
    CHECK(pixel(culled, 4, 12) == red);
    canvas::FrameContents contents;
    const render::Image ref =
        render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0, &contents);
    CHECK(images_equal(culled, ref));
}

TEST_CASE("tilemap culling ignores collapsed reflections") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    for (const std::string_view mirror_json : {
             R"({"Transform2D": {"position": [0, 2], "scale": [0, 1]},
                 "Reflection2D": {"size": [32, 24], "sort_order": 1, "opacity": 1.0, "fade": 0.0}})",
             R"({"Transform2D": {"position": [0, 2], "rotation": -0.5, "scale": [0, 1]},
                 "Reflection2D": {"size": [32, 24], "sort_order": 1, "opacity": 1.0, "fade": 0.0}})",
         }) {
        CAPTURE(mirror_json);
        Scene scene;
        const Rgba red{255, 0, 0, 255};
        const Rgba black{0, 0, 0, 255};
        scene.files.write("ref.png", grid_png({{red}}, 8));
        scene.files.write("ref.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"m": {"texture": "ref.png", "tiles": {"0,0": {"name": "r"}}}}})");
        const entt::entity map = scene.create("map", R"({"Transform2D": {"position": [0, -12]}})");
        world::TileLayer2D layer;
        layer.tile_set = "ref.tileset.json";
        layer.filter = "nearest";
        layer.legend = {{"r", "r"}};
        layer.rows = {"r"};
        scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
        scene.create("mirror", mirror_json);
        ui::set_viewport(scene.world, {32.0F, 32.0F});

        auto target = device->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        const render::Image culled =
            render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
        CHECK(renderer.tile_map_stats().chunks_culled == 1);
        CHECK(renderer.tile_map_stats().chunks_visible == 0);
        for (std::uint32_t y = 0; y < culled.height; ++y) {
            for (std::uint32_t x = 0; x < culled.width; ++x) {
                CHECK(pixel(culled, x, y) == black);
            }
        }
        canvas::FrameContents contents;
        const render::Image ref = render_scene(renderer, scene.world, *device, target.value(),
                                               32.0F, 32.0F, 0.0, &contents);
        CHECK(images_equal(culled, ref));
        const bool has_reflection = std::ranges::any_of(contents.items, [](const auto& item) {
            return item.kind == canvas::FrameItem::Kind::Reflection;
        });
        CHECK_FALSE(has_reflection);
        device->destroy_texture(target.value());
    }
}

TEST_CASE("tilemap culling matches submission viewport extent for partial and zero logical "
          "sizes") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    scene.files.write("ext.png", grid_png({{red}}, 8));
    scene.files.write("ext.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "ext.png", "tiles": {"0,0": {"name": "r"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {"position": [16, 0]}})");
    world::TileLayer2D layer;
    layer.tile_set = "ext.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"r", "r"}};
    layer.rows = {"r"};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);

    {
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 8.0F;
        options.height = 0.0F;
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tile_map_stats().chunks_culled == 0);
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        CHECK(pixel(img.value(), 20, 4) == red);
    }

    {
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 0.0F;
        options.height = 0.0F;
        options.pixel_width = 8;
        options.pixel_height = 32;
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.tile_map_stats().chunks_culled == 0);
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        CHECK(pixel(img.value(), 20, 4) == red);
    }

    {
        const auto null_device = render::create_null_device();
        canvas::CanvasRenderer null_renderer(*null_device, scene.assets);
        canvas::CanvasOptions options;
        options.width = 0.0F;
        options.height = 0.0F;
        REQUIRE(null_renderer.draw(scene.world, options).ok());
        CHECK(null_renderer.tile_map_stats().chunks_culled == 0);
        CHECK(null_renderer.tile_map_stats().chunks_visible == 1);
    }

    {
        Scene scaled_scene;
        scaled_scene.files.write("ext.png", grid_png({{red}}, 8));
        scaled_scene.files.write("ext.tileset.json", R"({"format": 1, "tile_size": [8, 8],
            "sources": {"m": {"texture": "ext.png", "tiles": {"0,0": {"name": "r"}}}}})");
        const entt::entity scaled_map =
            scaled_scene.create("map", R"({"Transform2D": {"position": [40, 0]}})");
        world::TileLayer2D scaled_layer;
        scaled_layer.tile_set = "ext.tileset.json";
        scaled_layer.filter = "nearest";
        scaled_layer.legend = {{"r", "r"}};
        scaled_layer.rows = {"r"};
        scaled_scene.world.ecs().emplace<world::TileLayer2D>(scaled_map, std::move(scaled_layer));

        canvas::Settings settings;
        settings.scaling.mode = "bilinear";
        settings.scaling.scale = 0.5F;
        canvas::set_settings(scaled_scene.world, settings);

        canvas::CanvasRenderer scaled_renderer(*device, scaled_scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 0.0F;
        options.height = 0.0F;
        options.pixel_width = 64;
        options.pixel_height = 32;
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(scaled_renderer.draw(scaled_scene.world, options).ok());
        CHECK(scaled_renderer.tile_map_stats().chunks_culled == 0);
        const auto culled = device->read_texture(target.value());
        REQUIRE(culled.ok());
        CHECK(pixel(culled.value(), 22, 4) == red);

        canvas::FrameContents contents;
        options.contents = &contents;
        REQUIRE(scaled_renderer.draw(scaled_scene.world, options).ok());
        const auto ref = device->read_texture(target.value());
        REQUIRE(ref.ok());
        CHECK(images_equal(culled.value(), ref.value()));
    }
}

TEST_CASE("tilemap culling does not reject edge pixels from staged float rounding at high zoom") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    scene.files.write("zoom.png", grid_png({{red}}, 8));
    scene.files.write("zoom.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"m": {"texture": "zoom.png", "tiles": {"0,0": {"name": "r"}}}}})");
    const entt::entity map =
        scene.create("map", R"({"Transform2D": {"position": [-314544, 0], "scale": [1.2, 1.0]}})");
    world::TileLayer2D layer;
    layer.tile_set = "zoom.tileset.json";
    layer.filter = "nearest";
    layer.origin = {32765, 0};
    layer.legend = {{"r", "r"}};
    layer.rows = {"r"};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions options;
    options.target = target.value();
    options.width = 32.0F;
    options.height = 32.0F;
    options.pixel_width = 32;
    options.pixel_height = 32;
    options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
    options.view2d =
        world::Affine2D{.x = {128.0F, 0.0F}, .y = {0.0F, 128.0F}, .origin = {31.0F, 0.0F}};
    REQUIRE(renderer.draw(scene.world, options).ok());
    const auto img = device->read_texture(target.value());
    REQUIRE(img.ok());
    CHECK(pixel(img.value(), 31, 4) == red);

    canvas::FrameContents contents;
    options.contents = &contents;
    REQUIRE(renderer.draw(scene.world, options).ok());
    const auto ref = device->read_texture(target.value());
    REQUIRE(ref.ok());
    CHECK(images_equal(img.value(), ref.value()));
}

TEST_CASE("lit tilemap diagnostics preserve global draw order and resolve culled source maps") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const Warnings warnings;
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    scene.files.write("lit_src.png", grid_png({{red}}, 8));
    scene.files.write("lit_diag.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"s": {
            "texture": "lit_src.png",
            "normal_texture": "missing_n.png",
            "specular_texture": "missing_s.png",
            "tiles": {
                "0,0": {"name": "ok"},
                "1,0": {"name": "bad1"},
                "2,0": {"name": "bad2"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "lit_diag.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"o", "ok"}, {"1", "bad1"}, {"2", "bad2"}};
    std::string row0(18, '.');
    row0[16] = 'o';
    row0[17] = '1';
    layer.rows = {row0, "2"};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    scene.create("night", R"({"AmbientTint2D": {"color": [0, 0, 0, 1]}})");
    scene.create("sun", R"({"SunLight2D": {}})");
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);

    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
    const auto stats = renderer.tile_map_stats();
    CHECK(stats.chunks_total == 2);
    CHECK(stats.chunks_visible == 0);
    CHECK(stats.chunks_culled == 1);
    CHECK(stats.chunks_invalid == 1);
    CHECK(stats.chunks_total == stats.chunks_visible + stats.chunks_culled + stats.chunks_invalid);

    const auto find_warn_order = [&](std::string_view needle) -> std::size_t {
        for (std::size_t i = 0; i < warnings.lines.size(); ++i) {
            if (warnings.lines[i].find(needle) != std::string::npos) {
                return i;
            }
        }
        return SIZE_MAX;
    };
    const std::size_t wn = find_warn_order("missing_n.png");
    const std::size_t ws = find_warn_order("missing_s.png");
    const std::size_t w1 = find_warn_order("s:1,0");
    const std::size_t w2 = find_warn_order("s:2,0");
    REQUIRE(wn != SIZE_MAX);
    REQUIRE(ws != SIZE_MAX);
    REQUIRE(w1 != SIZE_MAX);
    REQUIRE(w2 != SIZE_MAX);
    CHECK(wn < ws);
    CHECK(ws < w1);
    CHECK(w1 < w2);

    const std::size_t warn_count = warnings.lines.size();
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
    CHECK(renderer.tile_map_stats().chunks_rebuilt == 0);
    CHECK(renderer.tile_map_stats().chunks_total == 2);
    CHECK(renderer.tile_map_stats().chunks_visible == 0);
    CHECK(renderer.tile_map_stats().chunks_culled == 1);
    CHECK(renderer.tile_map_stats().chunks_invalid == 1);
    CHECK(warnings.lines.size() == warn_count);

    canvas::FrameContents contents;
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0,
                       &contents);
    REQUIRE(contents.problems.size() == 4);
    CHECK(contents.problems[0].message.find("missing_n.png") != std::string::npos);
    CHECK(contents.problems[1].message.find("missing_s.png") != std::string::npos);
    CHECK(contents.problems[2].message.find("s:1,0") != std::string::npos);
    CHECK(contents.problems[3].message.find("s:2,0") != std::string::npos);

    scene.files.write("missing_n.png", grid_png({{{128, 128, 255, 255}}}, 8));
    scene.files.write("missing_s.png", grid_png({{{255, 255, 255, 255}}}, 8));
    scene.assets.poll();
    canvas::FrameContents repaired;
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0,
                       &repaired);
    REQUIRE(repaired.problems.size() == 2);
    CHECK(repaired.problems[0].message.find("s:1,0") != std::string::npos);
    CHECK(repaired.problems[1].message.find("s:2,0") != std::string::npos);
}

TEST_CASE("empty-to-named entity id transition invalidates random animation offsets") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    Scene scene;
    const std::vector<Rgba> palette{
        {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}};
    scene.files.write("rand.png", grid_png({palette}, 8));
    scene.files.write("rand.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {"a": {"texture": "rand.png", "tiles": {
            "0,0": {"name": "blink", "animation_mode": "random_start_times",
                    "animation_frames": [0.25, 0.25, 0.25, 0.25]}}}}})");
    const auto loaded_set = scene.assets.load<canvas::TileSet>("rand.tileset.json");
    REQUIRE(loaded_set.ok());
    const canvas::TileData* data =
        loaded_set.value()->find(canvas::TileRef{.source = "a", .atlas = {0, 0}});
    REQUIRE(data != nullptr);

    const entt::entity map = scene.world.ecs().create();
    scene.world.ecs().emplace<world::Transform2D>(map);
    world::TileLayer2D layer;
    layer.tile_set = "rand.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"b", "blink"}};
    layer.rows = grid_rows(10, 10, 'b');
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    ui::set_viewport(scene.world, {80.0F, 80.0F});

    auto target = device->create_texture(
        {.width = 80, .height = 80, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    REQUIRE(scene.world.id_of(map).empty());
    (void)render_scene(renderer, scene.world, *device, target.value(), 80.0F, 80.0F, 0.0);

    scene.world.ecs().emplace<world::EntityId>(map, world::EntityId{"renamed"});
    const render::Image renamed_img =
        render_scene(renderer, scene.world, *device, target.value(), 80.0F, 80.0F, 0.0);
    for (int y = 0; y < 10; ++y) {
        for (int x = 0; x < 10; ++x) {
            const int frame =
                canvas::tile_frame(*data, 0.0, canvas::tile_animation_offset("renamed", {x, y}));
            CHECK(pixel(renamed_img, static_cast<std::uint32_t>((x * 8) + 4),
                        static_cast<std::uint32_t>((y * 8) + 4)) ==
                  palette[static_cast<std::size_t>(frame)]);
        }
    }
}

TEST_CASE("out-of-bounds atlas and missing source diagnostics persist for culled chunks and "
          "update on texture reload") {
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const Warnings warnings;
    Scene scene;
    const Rgba red{255, 0, 0, 255};
    const Rgba green{0, 255, 0, 255};
    scene.files.write("small.png", grid_png({{red}}, 8));
    scene.files.write("diag.tileset.json", R"({"format": 1, "tile_size": [8, 8],
        "sources": {
            "s": {"texture": "small.png", "tiles": {
                "0,0": {"name": "ok"}, "1,0": {"name": "oob"}}},
            "m": {"texture": "missing.png", "tiles": {"0,0": {"name": "gone"}}}}})");
    const entt::entity map = scene.create("map", R"({"Transform2D": {}})");
    world::TileLayer2D layer;
    layer.tile_set = "diag.tileset.json";
    layer.filter = "nearest";
    layer.legend = {{"o", "ok"}, {"x", "oob"}, {"g", "gone"}};
    std::string row(60, '.');
    row[0] = 'o';
    row[50] = 'x';
    row[51] = 'g';
    row[52] = 'o';
    layer.rows = {row};
    scene.world.ecs().emplace<world::TileLayer2D>(map, std::move(layer));
    scene.create("cam",
                 R"({"Transform2D": {"position": [16, 16]}, "Camera2D": {"enabled": true}})");
    ui::set_viewport(scene.world, {32.0F, 32.0F});

    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F);
    CHECK(renderer.tile_map_stats().chunks_culled >= 1);
    const auto logged = [&](std::string_view text) {
        return std::ranges::any_of(warnings.lines, [&](const std::string& line) {
            return line.find(text) != std::string::npos;
        });
    };
    CHECK(logged("goes outside the 8x8 texture small.png"));
    CHECK(logged("missing.png"));

    scene.files.write("small.png", grid_png({{red, green}}, 8));
    scene.assets.poll();
    canvas::FrameContents after_fix;
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0,
                       &after_fix);
    CHECK(renderer.tile_map_stats().chunks_rebuilt >= 1);
    const bool has_oob_after_fix = std::ranges::any_of(after_fix.problems, [](const auto& p) {
        return p.message.find("goes outside") != std::string::npos;
    });
    CHECK_FALSE(has_oob_after_fix);

    scene.files.write("small.png", grid_png({{red}}, 8));
    scene.assets.poll();
    canvas::FrameContents after_break;
    (void)render_scene(renderer, scene.world, *device, target.value(), 32.0F, 32.0F, 0.0,
                       &after_break);
    CHECK(renderer.tile_map_stats().chunks_rebuilt >= 1);
    const bool has_oob_after_break = std::ranges::any_of(after_break.problems, [](const auto& p) {
        return p.message.find("goes outside") != std::string::npos;
    });
    CHECK(has_oob_after_break);
}
