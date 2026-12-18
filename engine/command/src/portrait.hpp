#pragma once

#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Drawing a character on a private stage: face.portrait's stage and the character sheet's cells.
// A stage is a session of its own, made from its host's, so drawing writes nothing to the host.
namespace slash::command::portrait {

// How many times its height a body view shows: 6% of the height is left above the figure and
// below it.
inline constexpr float kBodyView = 1.12F;

// Project files by path, as SessionOptions::files holds them.
using Files = std::map<std::string, std::string, std::less<>>;

// What a 3D view frames: the head, as dialogue portraits do, or the whole body.
enum class Framing : std::uint8_t { Head, Body };

struct View3D {
    // The .character.json file to draw, as the stage's session reads it.
    std::string recipe;
    // Radians about the character's up axis: 0 front, 0.6 three quarters, pi/2 the side, pi the
    // back. Turned toward the character's left (+x), as the 2D profile shows it.
    float turn = 0.0F;
    Framing framing = Framing::Head;
    // ARKit expression shapes by name, 0 to 1.
    std::vector<std::pair<std::string, float>>
        expressions{}; // NOLINT(readability-redundant-member-init)
    // The background color: an alpha of 0 leaves it clear, 1 fills it. Alphas between are not
    // drawn alike in 3D and 2D, so give 0 or 1.
    Vec4 background{0.22F, 0.23F, 0.26F, 1.0F};
};

// Makes the stage's camera (a 30 degree lens), its two lights, its environment and the
// character: Head frames the head and neck, Body the whole height with a margin of 6% above and
// below.
[[nodiscard]] Result<void> stage_3d(Session& stage, const View3D& view, Vec2 viewport);

// What a sprite's 3D stage shows: the recipe's whole body through an orthographic camera, so a
// meter is the same number of pixels at any depth and in every frame.
struct SpriteView3D {
    // The .character.json file to draw, as the stage's session reads it.
    std::string recipe;
    // Radians about the character's up axis, as View3D's: 0 the front, pi/2 its left side.
    float turn = 0.0F;
    // Radians the camera looks down: 0 level, pi/2 straight down.
    float pitch = 0.0F;
    float pixels_per_meter = 100.0F;
    // As View3D's: give an alpha of 0 or 1.
    Vec4 background{0.0F, 0.0F, 0.0F, 0.0F};
};

// Makes the stage for model sprites: an orthographic camera aimed at the middle of the height,
// stage_3d's lights and environment for a body turned as far, and the character as "subject",
// standing at the origin.
[[nodiscard]] Result<void> stage_sprite_3d(Session& stage, const SpriteView3D& view, Vec2 viewport);

// The narrowest frame (width over height) in which stage_3d's Body framing shows the model, a
// cape or a sword turned to the side included, without backing the camera off, so the figure
// stays as large as its height allows. In a narrower frame it backs off to fit the width. Zero
// when the recipe can't be read. It measures in a private stage made from `host` (with `files`
// read in place of what is on disk), so nothing is loaded into the host's assets.
[[nodiscard]] float body_aspect(const Session& host, const std::string& recipe,
                                const Files& files = {});

// Makes the 2D stage: the recipe's side-on cut-out at `pixels_per_meter`, facing left when
// `flip`, with `focus` (meters forward and up from its feet) at the middle of a viewport of the
// given size, over a sprite of the background's color (none, and a clear frame, when its alpha
// is 0; give 0 or 1). Steps the stage once, which the cut-out's parts take their places in.
[[nodiscard]] Result<void> stage_2d(Session& stage, const std::string& recipe,
                                    float pixels_per_meter, bool flip,
                                    const std::vector<std::pair<std::string, float>>& expressions,
                                    Vec4 background, Vec2 viewport, Vec2 focus);

// Makes a stage from `host` (with `recipe_text` as the file at `recipe_path` when given), has
// `stage` fill it and draws it on the software device at the viewport's size.
[[nodiscard]] Result<render::Image> draw(Session& host, const std::string& recipe_path,
                                         std::optional<std::string> recipe_text,
                                         const std::function<Result<void>(Session&)>& stage,
                                         Vec2 viewport);

// The same with every file of `files` read in place of what is on disk, for a recipe and the
// files it names that the host has staged but not written.
[[nodiscard]] Result<render::Image> draw(Session& host, const Files& files,
                                         const std::function<Result<void>(Session&)>& stage,
                                         Vec2 viewport);

// What draw_frames draws on one stage: `groups` runs of `count` frames, such as a sprite sheet's
// animations seen each way.
struct FrameRun {
    // Fills the stage, once.
    std::function<Result<void>(Session&)> stage;
    // Readies the stage for a group's frames, given its number from 0: which way the subject
    // faces and what it plays.
    std::function<Result<void>(Session&, int)> start_group;
    // Poses a frame of the group started last, given its number from 0.
    std::function<Result<void>(Session&, int)> pose;
    // Takes a group's frames, given its number, once they are drawn.
    std::function<Result<void>(int, const std::vector<render::Image>&)> take;
    int groups = 1;
    int count = 0;
};

// Many frames of one stage: makes it as draw does (with `files` read in place of what is on disk)
// and has `run.stage` fill it once, then for each group has `start_group` ready it, `pose` pose
// each of its frames before drawing it, and `take` its frames. The stage, and the models it
// loads, are made once however many groups and frames there are.
[[nodiscard]] Result<void> draw_frames(Session& host, const Files& files, const FrameRun& run,
                                       Vec2 viewport);

} // namespace slash::command::portrait
