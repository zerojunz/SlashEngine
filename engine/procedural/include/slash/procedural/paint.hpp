#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/procedural/texture_graph.hpp"
#include "slash/render/device.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::procedural {

inline constexpr std::string_view kPaintSuffix = ".paint.json";
inline constexpr std::string_view kBuiltinPaintPrefix = "builtin:paint/";

inline constexpr std::array<std::string_view, 7> kPaintChannels{
    "albedo", "roughness", "metallic", "ao", "height", "normal", "emission"};
inline constexpr std::array<std::string_view, 8> kPaintOutputs{
    "albedo", "orm", "normal", "roughness", "metallic", "ao", "height", "emission"};
inline constexpr std::array<std::string_view, 11> kPaintMaps{
    "ao",       "curvature", "thickness", "sky",    "height", "world_normal",
    "position", "noise",     "alpha",     "facing", "streaks"};

[[nodiscard]] bool is_paint_stack(const json::Value& doc);

[[nodiscard]] json::Value paint_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_paint(const json::Value& doc);

[[nodiscard]] std::vector<std::string_view> builtin_paint_names();
[[nodiscard]] std::optional<std::string_view> builtin_paint(std::string_view path);

[[nodiscard]] Result<json::Value> resolve_paint(const json::Value& doc, const GraphReader& reader,
                                                std::vector<std::string>* files = nullptr);

[[nodiscard]] std::vector<std::string> paint_needs(const json::Value& resolved);

struct PaintSurface {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool sprite = false;
    std::vector<std::uint8_t> covered;
    std::map<std::string, std::vector<float>, std::less<>> maps;
    std::vector<float> normal_map;
    std::vector<float> sprite_colors;
    std::vector<float> position;
    std::vector<float> normal;
    std::array<float, 3> min{};
    std::array<float, 3> max{};
    std::vector<std::int32_t> part;
    std::vector<std::int32_t> material;
    std::vector<std::string> part_names;
    std::vector<std::string> material_names;
    std::map<std::string, std::array<float, 3>, std::less<>> points;
};

[[nodiscard]] Result<PaintSurface> paint_sprite_surface(const render::Image& sprite,
                                                        const render::Image* normal_map,
                                                        float edge_width);

struct CompiledPaint {
    json::Value graph;
    CompiledGraph program;
    std::vector<std::string> outputs;
    std::vector<std::string> mask_layers;
    std::vector<std::string> files;
};

[[nodiscard]] Result<CompiledPaint>
compile_paint(const json::Value& resolved, const PaintSurface& surface, const GraphReader& reader,
              const json::Object& overrides = {}, jobs::Pool* pool = nullptr);

[[nodiscard]] int paint_variant_count(const json::Value& resolved);

[[nodiscard]] json::Value paint_variant(const json::Value& resolved, int n);

[[nodiscard]] json::Value measure_paint(const render::Image& image, const PaintSurface& surface);

}
