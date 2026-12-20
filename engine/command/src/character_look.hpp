#pragma once

#include "model_export.hpp"
#include "portrait.hpp"

#include "slash/command/command.hpp"
#include "slash/command/generators.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command::character {

constexpr float kDefaultSilhouette = 0.05F;
constexpr float kDefaultColor = 5.0F;

struct Look {
    std::string path;
    world::CharacterRecipe recipe;
    scene3d::Silhouette front;
    scene3d::Silhouette side;
    std::vector<std::pair<Vec4, float>> colors;
};

struct Rules {
    std::string id;
    json::Value entry;
    float silhouette = kDefaultSilhouette;
    float color = kDefaultColor;
    std::optional<double> min_height;
    std::optional<double> max_height;
    std::optional<std::int64_t> max_props;
    std::string palette_id;
    std::vector<std::array<int, 3>> palette;
    int tolerance = 0;
};

[[nodiscard]] scene3d::ModelReader project_reader(Session& session);

[[nodiscard]] Result<Look> look_of(std::string path, world::CharacterRecipe recipe,
                                   const scene3d::ModelReader& read);

[[nodiscard]] Result<std::vector<Rules>> load_rules(Session& session);

[[nodiscard]] std::vector<const Rules*> rules_for(const std::vector<Rules>& all,
                                                  std::string_view path);

[[nodiscard]] bool in_palette(const Rules& rules, Vec4 color);

[[nodiscard]] std::string slug(std::string_view name);

[[nodiscard]] Result<std::vector<std::pair<Vec4, float>>>
main_colors(const world::CharacterRecipe& recipe, const scene3d::ModelReader& read);

struct SpriteJob {
    std::string recipe_path;
    world::CharacterRecipe recipe;
    portrait::Files files;
    std::string texture;
};

struct SpriteSheet {
    std::string png;
    std::string frames;
    json::Value summary;
};

enum class SpriteView : std::uint8_t { Side, ThreeQuarter, Top };

struct SpriteRequest {
    std::vector<std::string> animations;
    bool model = false;
    std::string library;
    std::string library_text;
    SpriteView view = SpriteView::Side;
    int directions = 1;
    int frames = 8;
    double fps = 8.0;
    int cell = 128;
    float pixels_per_meter = 0.0F;
    bool pixel_art = false;
    int colors = 32;
    bool outline = true;
    const ImageRefineConfig* ai_images = nullptr;
    ImageRefineStats* ai_stats = nullptr;
    std::string ai_prompt{}; // NOLINT(readability-redundant-member-init)
    std::uint64_t ai_seed = 0;
};

[[nodiscard]] float default_pixels_per_meter(const world::CharacterRecipe& recipe, int cell);

[[nodiscard]] Vec2 sprite_offset(const SpriteRequest& request);

[[nodiscard]] json::Value sprites_property();

[[nodiscard]] Result<SpriteRequest> read_sprites(Session& session, const SpriteJob& job,
                                                 const json::Value& sprites, std::string& at);

[[nodiscard]] Result<SpriteSheet> draw_sprites(Session& session, const SpriteJob& job,
                                               const SpriteRequest& request, std::string& at);

[[nodiscard]] Result<BuiltGlb> character_glb(Session& host, const std::string& recipe_path,
                                             const std::string& out, std::string& at);

[[nodiscard]] Result<std::string> character_scene(Session& host, const std::string& recipe_path,
                                                  const std::string& id);

[[nodiscard]] Result<std::string> prefab_text(const Session& session, const world::World& scratch,
                                              entt::entity entity, const std::string& file);

[[nodiscard]] Result<std::string> cutout_prefab(const Session& session,
                                                const std::string& recipe_path,
                                                float pixels_per_meter, const std::string& file);

[[nodiscard]] Result<std::string> sprite_prefab(const Session& session, const std::string& frames,
                                                const std::string& animation,
                                                const SpriteRequest& request,
                                                const std::string& file);

}

namespace slash::command {

void register_character_sheet_command(Registry& registry);

}
