// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/command/command.hpp"
#include "slash/procedural/noise.hpp"
#include "slash/procedural/texture_graph.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {
struct Model;
}

namespace slash::command {

void register_procedural_commands(Registry& registry);

void register_texture_tools(Registry& registry);

void register_mesh_map_commands(Registry& registry);

[[nodiscard]] Reply bake_model_maps(Session& session, const json::Value& params, bool write,
                                    std::map<std::string, render::Image, std::less<>>* images,
                                    const scene3d::Model* model = nullptr);

void register_paint_commands(Registry& registry);

bool check_paint_file(Session& session, const std::string& file, json::Array& errors);

[[nodiscard]] std::optional<render::Image> paint_albedo(Session& session, const std::string& file);

[[nodiscard]] procedural::GraphReader graph_reader(Session& session);

[[nodiscard]] Result<render::Image> draw_text_stamp(Session& session, const json::Value& settings,
                                                    std::uint32_t width, std::uint32_t height);

[[nodiscard]] json::Value channel_stats(const render::Image& image);

[[nodiscard]] json::Value wrap_differences(const render::Image& image);

void register_scatter_commands(Registry& registry);

void register_pcg_commands(Registry& registry);

void register_hair_commands(Registry& registry);
void register_damage_commands(Registry& registry);

void register_vfx_commands(Registry& registry);

void register_fluid_commands(Registry& registry);

void register_grains_commands(Registry& registry);

void register_water_commands(Registry& registry);

struct NoiseSource {
    procedural::NoiseSettings settings;
    bool normalize = true;
    bool invert = false;
};

[[nodiscard]] json::Value noise_source_property(std::string_view description);

[[nodiscard]] std::optional<Reply> read_noise_source(Session& session, const json::Value& value,
                                                     const std::string& at, NoiseSource& out);

[[nodiscard]] std::vector<float> sample_noise_source(const NoiseSource& source, int x, int y,
                                                     int width, int height);

}
