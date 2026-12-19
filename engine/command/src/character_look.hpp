#pragma once

// What character.generate, character.check and character.sheet read of a recipe: its outlines
// and main colors, and the storyboard's character_rules that cover it, the sheet's sprite sheets
// (character_sprites.cpp) and the .glb, scene and prefabs it exports (character_prefabs.cpp).
// Internal to the command module (tests include it too).

#include "model_export.hpp"
#include "portrait.hpp"

#include "slash/command/command.hpp"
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

// Outlines this far apart, and colors this far apart, tell two characters apart where no
// character_rules entry asks more.
constexpr float kDefaultSilhouette = 0.05F;
constexpr float kDefaultColor = 5.0F;

// What character.check and character.generate compare: a recipe's outlines, front and side,
// and its main colors (those covering a twentieth of its model's area or more, at most six,
// largest share first) with the share of the model each covers.
struct Look {
    std::string path;
    world::CharacterRecipe recipe;
    scene3d::Silhouette front;
    scene3d::Silhouette side;
    std::vector<std::pair<Vec4, float>> colors;
};

// A character_rules entry, read from the storyboard.
struct Rules {
    std::string id;
    // A copy: the storyboard it was read from is gone once the rules are loaded.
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

// Project files as a model reads them: a missing one is an error.
[[nodiscard]] scene3d::ModelReader project_reader(Session& session);

// Builds the recipe's model and reads its look.
[[nodiscard]] Result<Look> look_of(std::string path, world::CharacterRecipe recipe,
                                   const scene3d::ModelReader& read);

// Every character_rules entry of the project's storyboard.
[[nodiscard]] Result<std::vector<Rules>> load_rules(Session& session);

// The rules whose links cover the file at `path`.
[[nodiscard]] std::vector<const Rules*> rules_for(const std::vector<Rules>& all,
                                                  std::string_view path);

// Whether the rules' palette holds the color, within its tolerance (false when it has none).
[[nodiscard]] bool in_palette(const Rules& rules, Vec4 color);

// A name as a file stem: lowercase letters and digits, every other run of characters (each
// byte of a non-ASCII one) one underscore; "character" when nothing is left.
[[nodiscard]] std::string slug(std::string_view name);

// A recipe's main colors, largest share of its model's area first (what character.check
// compares): those covering a twentieth of it or more, at most six.
[[nodiscard]] Result<std::vector<std::pair<Vec4, float>>>
main_colors(const world::CharacterRecipe& recipe, const scene3d::ModelReader& read);

// A character whose sprite sheet character.sheet draws.
struct SpriteJob {
    std::string recipe_path;
    world::CharacterRecipe recipe;
    // The recipe and the files it names, as the session reads them (staged text included).
    portrait::Files files;
    // The atlas's project path, which the .frames.json names.
    std::string texture;
};

// A drawn sprite sheet: the atlas's PNG bytes, the .frames.json text and the reply's summary
// (animations, frames, cell, columns, rows, and clipped when a frame was cut at its cell's edge).
struct SpriteSheet {
    std::string png;
    std::string frames;
    json::Value summary;
};

// Which way a model's sprites are seen: level, pitched 30 degrees down, or from straight above.
enum class SpriteView : std::uint8_t { Side, ThreeQuarter, Top };

// A `sprites` param read and checked by read_sprites, its defaults filled in.
struct SpriteRequest {
    std::vector<std::string> animations;
    // Drawn from the 3D model, else from the 2D cut-out.
    bool model = false;
    // The .anim.json file whose animations are drawn ("" for the character's own) and its text.
    std::string library;
    std::string library_text;
    SpriteView view = SpriteView::Side;
    int directions = 1;
    int frames = 8;
    double fps = 8.0;
    int cell = 128;
    // The one given, or the height filling 90% of the cell.
    float pixels_per_meter = 0.0F;
    bool pixel_art = false;
    int colors = 32;
    bool outline = true;
};

// The pixels a meter that make a character's figure fill 90% of a sprite cell of `cell` pixels:
// its height with what it wears on its head (the rest cut-out's highest point), and never less
// than the top of its head.
[[nodiscard]] float default_pixels_per_meter(const world::CharacterRecipe& recipe, int cell);

// The Sprite2D offset that stands a request's frames on the entity's origin, as the cut-out's feet
// are: the ground line a grounded frame stands on, or the cell's middle from the top.
[[nodiscard]] Vec2 sprite_offset(const SpriteRequest& request);

// The schema of character.sheet's `sprites` param.
[[nodiscard]] json::Value sprites_property();

// Reads the `sprites` param and checks what it can without drawing: the names (against the
// cut-out's loops or the library's; a model's clips are checked as its stage loads it), the
// library and the atlas's size. On an error, `at` is the JSON Pointer of the bad value inside
// the param ("/animations/1").
[[nodiscard]] Result<SpriteRequest> read_sprites(Session& session, const SpriteJob& job,
                                                 const json::Value& sprites, std::string& at);

// Draws the sprite sheet a request asks for, on one stage. On an error about the param, `at` is
// the JSON Pointer of the bad value inside it; it is left empty for an error about the recipe or
// a file it names.
[[nodiscard]] Result<SpriteSheet> draw_sprites(Session& session, const SpriteJob& job,
                                               const SpriteRequest& request, std::string& at);

// ---- what character.sheet exports beside its sheets (character_prefabs.cpp) ----

// The recipe's .glb file at `out`, as model.export writes it, built on a stage of its own that
// reads the text the host's command, or its batch, has staged (stage_options_seeing) in place
// of the disk. Nothing is staged. On an error about the recipe, `at` is "/recipe"; otherwise it
// is empty.
[[nodiscard]] Result<BuiltGlb> character_glb(Session& host, const std::string& recipe_path,
                                             const std::string& out, std::string& at);

// The text of a scene file whose root, `id`, is the recipe placed in 3D at the origin as
// character.place places it, with its modifier children, so that other scenes instance it with
// "extends". Placed on a stage of its own that reads the host's staged text, as character_glb's.
[[nodiscard]] Result<std::string> character_scene(Session& host, const std::string& recipe_path,
                                                  const std::string& id);

// The text of a prefab file of `entity`, one entity of `scratch`, as save_prefab writes it, checked
// as it would load. A prefab that wouldn't load is the command's own error, so it names `file`,
// where the prefab is written.
[[nodiscard]] Result<std::string> prefab_text(const Session& session, const world::World& scratch,
                                              entt::entity entity, const std::string& file);

// The text of a prefab file of the recipe's 2D cut-out: a Transform2D and a Character2D at
// `pixels_per_meter`. `file` is where it is written, which an error names.
[[nodiscard]] Result<std::string> cutout_prefab(const Session& session,
                                                const std::string& recipe_path,
                                                float pixels_per_meter, const std::string& file);

// The text of a prefab file that plays a sprite sheet: a Transform2D, a Flipbook2D playing
// `animation` of the .frames.json file `frames`, and a Sprite2D whose offset stands the frames on
// the entity's origin (sprite_offset), filtered "nearest" for pixel art. `file` is where it is
// written, which an error names.
[[nodiscard]] Result<std::string> sprite_prefab(const Session& session, const std::string& frames,
                                                const std::string& animation,
                                                const SpriteRequest& request,
                                                const std::string& file);

} // namespace slash::command::character

namespace slash::command {

// Adds character.sheet (character_sheet.cpp), which register_character_commands calls.
void register_character_sheet_command(Registry& registry);

} // namespace slash::command
