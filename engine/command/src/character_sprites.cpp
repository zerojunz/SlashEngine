#include "character_look.hpp"
#include "params.hpp"
#include "portrait.hpp"
#include "stage.hpp"

#include "slash/animation/animation.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/schema.hpp"
#include "slash/core/text.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// character.sheet's sprite sheets: a character's animations drawn frame by frame on private
// stages (portrait.hpp), the 2D cut-out posed by its cycles or an animation library, the 3D model
// through an orthographic camera from one to eight ways, each animation's frames cut from a
// larger frame at one scale and stood on one ground line, held to one palette for pixel art and
// packed into one atlas with a .frames.json naming its cells. Built with -ffp-contract=off, like
// the portraits, so the same recipe makes the same bytes everywhere.
namespace slash::command::character {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr Vec4 kClear{0.0F, 0.0F, 0.0F, 0.0F};
// The loops every cut-out plays (world::cutout_cycle).
constexpr std::array<std::string_view, 2> kCutoutClips{"idle", "walk"};
// pack_frames' largest atlas side.
constexpr int kMaxAtlasSide = 8192;
// By default the height fills this share of a cell, and the feet stand half the rest above its
// bottom edge.
constexpr float kFill = 0.9F;
// Pixels at or over half alpha are the figure's, as sprite_sheet.hpp counts them.
constexpr std::uint8_t kHalfAlpha = 128;

// A way a model sprite faces: the suffix its animations take and the turn about the character a
// camera orbiting it would take (View3D::turn: 0 sees the front, -pi/2 the right side, so the
// figure faces right). The stage keeps its camera and lights at turn 0 and turns the figure the
// other way instead, by -turn.
struct Facing {
    std::string_view suffix;
    float turn;
};
constexpr std::array<Facing, 8> kFacings{{{"_s", 0.0F},
                                          {"_e", -kPi / 2.0F},
                                          {"_n", kPi},
                                          {"_w", kPi / 2.0F},
                                          {"_se", -kPi / 4.0F},
                                          {"_ne", -3.0F * kPi / 4.0F},
                                          {"_nw", 3.0F * kPi / 4.0F},
                                          {"_sw", kPi / 4.0F}}};

// A string param's value, "" when it isn't given.
std::string text_at(const json::Value& params, std::string_view key) {
    const json::Value* given = params.find(key);
    return given != nullptr ? given->as_string() : std::string();
}

Result<void> invalid(std::string& at, std::string pointer, std::string message) {
    at = std::move(pointer);
    return make_error(ErrorCode::InvalidArgument, std::move(message));
}

Result<SpriteRequest> read_request(const json::Value& sprites, std::string& at) {
    SpriteRequest out;
    out.animations = names_in(sprites.find("animations"));
    if (sprites.find("animations") == nullptr) {
        out.animations = {"idle", "walk"};
    }
    for (std::size_t i = 0; i < out.animations.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (out.animations[j] == out.animations[i]) {
                auto failed = invalid(at, "/animations/" + std::to_string(i),
                                      quoted(out.animations[i]) + " is listed twice");
                return failed.error();
            }
        }
    }
    out.model = text_at(sprites, "from") == "model";
    out.library = text_at(sprites, "animation_library");
    for (const std::string_view key : {"view", "directions"}) {
        if (!out.model && sprites.find(key) != nullptr) {
            auto failed = invalid(at, "/" + std::string(key),
                                  std::string(key) + R"( is only for "from": "model"; a cut-out )" +
                                      "is drawn from the side, facing right");
            return failed.error();
        }
    }
    if (const std::string view = text_at(sprites, "view"); view == "top") {
        out.view = SpriteView::Top;
    } else if (view == "three_quarter") {
        out.view = SpriteView::ThreeQuarter;
    }
    if (const json::Value* given = sprites.find("directions"); given != nullptr) {
        out.directions = static_cast<int>(given->as_int());
    }
    if (const json::Value* given = sprites.find("frames"); given != nullptr) {
        out.frames = static_cast<int>(given->as_int());
    }
    if (const json::Value* given = sprites.find("fps"); given != nullptr) {
        out.fps = given->as_double();
    }
    if (const json::Value* given = sprites.find("cell"); given != nullptr) {
        out.cell = static_cast<int>(given->as_int());
    }
    if (const json::Value* given = sprites.find("pixels_per_meter"); given != nullptr) {
        out.pixels_per_meter = static_cast<float>(given->as_double());
    }
    if (const json::Value* art = sprites.find("pixel_art"); art != nullptr) {
        out.pixel_art = true;
        if (const json::Value* colors = art->find("colors"); colors != nullptr) {
            out.colors = static_cast<int>(colors->as_int());
        }
        if (const json::Value* outline = art->find("outline"); outline != nullptr) {
            out.outline = outline->as_bool();
        }
    }
    return out;
}

// Fails at the first name `known` lacks, with the closest one.
Result<void> check_names(const std::vector<std::string>& names,
                         const std::vector<std::string_view>& known, std::string_view source,
                         std::string& at) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (std::ranges::find(known, names[i]) != known.end()) {
            continue;
        }
        std::string message = std::string(source) + " has no animation " + quoted(names[i]);
        if (const std::string_view hint = closest_match(names[i], known); !hint.empty()) {
            message += "; did you mean " + quoted(hint) + "?";
        } else {
            std::string list;
            for (const std::string_view name : known) {
                list += (list.empty() ? "" : ", ") + quoted(name);
            }
            message += list.empty() ? "; it has none" : "; it has " + list;
        }
        return invalid(at, "/animations/" + std::to_string(i), std::move(message));
    }
    return {};
}

// How far a view's camera looks down, in radians: level from the side, 30 degrees for three
// quarters, straight down from the top.
float pitch_of(SpriteView view) {
    switch (view) {
    case SpriteView::Top:
        return kPi / 2.0F;
    case SpriteView::ThreeQuarter:
        return kPi / 6.0F;
    case SpriteView::Side:
        break;
    }
    return 0.0F;
}

// The opaque pixels' extent in a frame; right < left when there are none.
struct Extent {
    int left = 0;
    int top = 0;
    int right = -1;
    int bottom = -1;

    [[nodiscard]] bool empty() const { return right < left; }
};

Extent extent_of(const render::Image& image) {
    Extent out{.left = static_cast<int>(image.width),
               .top = static_cast<int>(image.height),
               .right = -1,
               .bottom = -1};
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::size_t i = ((static_cast<std::size_t>(y) * image.width) + x) * 4;
            if (image.pixels[i + 3] >= kHalfAlpha) {
                out.left = std::min(out.left, static_cast<int>(x));
                out.right = std::max(out.right, static_cast<int>(x));
                out.top = std::min(out.top, static_cast<int>(y));
                out.bottom = std::max(out.bottom, static_cast<int>(y));
            }
        }
    }
    return out;
}

// The cell of `from` whose top left is at x, y: what lies outside `from` is clear.
render::Image crop(const render::Image& from, int x, int y, int cell) {
    render::Image out;
    out.width = static_cast<std::uint32_t>(cell);
    out.height = static_cast<std::uint32_t>(cell);
    out.pixels.assign(static_cast<std::size_t>(cell) * static_cast<std::size_t>(cell) * 4, 0);
    for (int row = 0; row < cell; ++row) {
        const int sy = y + row;
        if (sy < 0 || sy >= static_cast<int>(from.height)) {
            continue;
        }
        for (int column = 0; column < cell; ++column) {
            const int sx = x + column;
            if (sx < 0 || sx >= static_cast<int>(from.width)) {
                continue;
            }
            const std::size_t source =
                ((static_cast<std::size_t>(sy) * from.width) + static_cast<std::size_t>(sx)) * 4;
            const std::size_t target =
                ((static_cast<std::size_t>(row) * out.width) + static_cast<std::size_t>(column)) *
                4;
            std::copy_n(from.pixels.begin() + static_cast<std::ptrdiff_t>(source), 4,
                        out.pixels.begin() + static_cast<std::ptrdiff_t>(target));
        }
    }
    return out;
}

// Rounds down a half: where a cell of `cell` pixels starts so that it is centered on the span
// from `low` to `high` (inclusive).
int centered(int low, int high, int cell) {
    const int twice = low + high + 1 - cell;
    return twice >= 0 ? twice / 2 : -((-twice + 1) / 2);
}

// One animation's frames cut into cells, and whether any lost opaque pixels doing so.
struct Cut {
    std::vector<render::Image> cells;
    bool clipped = false;
};

// Whether a frame's opaque pixels reach past the cell whose top left is at x, y, or to the edge
// of the larger frame it was drawn in (past which it was cut as it was drawn).
bool cut_off(const Extent& e, int x, int y, int cell, int side) {
    if (e.empty()) {
        return false;
    }
    return e.left < x || e.top < y || e.right >= x + cell || e.bottom >= y + cell || e.left <= 0 ||
           e.top <= 0 || e.right >= side - 1 || e.bottom >= side - 1;
}

// Cuts one animation's frames, drawn `drawn` pixels square, into cells at one scale and
// horizontal place (the middle of all its frames' extent). From the side or three quarters each
// frame's lowest opaque row stands on the ground line, `margin` pixels above the cell's bottom
// row, so the feet stay planted and the body bobs toward them; from the top all frames keep one
// place, the middle of their extent. A frame wider than the cell, or taller than the cell less
// the margin, is cut at the cell's edge, which `clipped` reports.
Cut cut_cells(const std::vector<render::Image>& drawn, int cell, int margin, bool grounded) {
    std::vector<Extent> extents;
    extents.reserve(drawn.size());
    Extent all{.left = 0, .top = 0, .right = -1, .bottom = -1};
    for (const render::Image& frame : drawn) {
        const Extent e = extent_of(frame);
        extents.push_back(e);
        if (e.empty()) {
            continue;
        }
        if (all.empty()) {
            all = e;
            continue;
        }
        all.left = std::min(all.left, e.left);
        all.right = std::max(all.right, e.right);
        all.top = std::min(all.top, e.top);
        all.bottom = std::max(all.bottom, e.bottom);
    }
    Cut out;
    out.cells.reserve(drawn.size());
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        const render::Image& frame = drawn[i];
        const auto side = static_cast<int>(frame.width);
        if (all.empty()) {
            out.cells.push_back(crop(frame, (side - cell) / 2, (side - cell) / 2, cell));
            continue;
        }
        const int x = centered(all.left, all.right, cell);
        int y = centered(all.top, all.bottom, cell);
        if (grounded) {
            const int lowest = extents[i].empty() ? all.bottom : extents[i].bottom;
            y = lowest - (cell - 1 - margin);
        }
        out.clipped = out.clipped || cut_off(extents[i], x, y, cell, side);
        out.cells.push_back(crop(frame, x, y, cell));
    }
    return out;
}

// How many pixels a grounded frame's lowest opaque row stands above its cell's bottom row: half
// of what the 90% fill leaves.
int ground_margin(int cell) {
    return static_cast<int>(std::lround((1.0F - kFill) * 0.5F * static_cast<float>(cell)));
}

// The height a character's sprites are scaled by, in meters: its rest cut-out's highest point,
// where a hat, hood, helmet or hair stands over the head, and never less than the head's top.
float figure_height(const world::CharacterRecipe& recipe) {
    const std::vector<world::CutoutBone> bones = world::character_cutout(recipe);
    // Each bone's place at rest: bones are unturned, and a parent comes before its children.
    std::vector<Vec2> places(bones.size());
    real_t top = world::character_measures(recipe).top;
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const world::CutoutBone& bone = bones[i];
        places[i] = bone.position;
        if (bone.parent >= 0 && static_cast<std::size_t>(bone.parent) < i) {
            places[i] = places[static_cast<std::size_t>(bone.parent)] + bone.position;
        }
        for (const world::CutoutShape& shape : bone.shapes) {
            for (const Vec2& point : shape.points) {
                top = std::max(top, places[i].y + point.y);
            }
        }
    }
    return std::max(static_cast<float>(top), 0.1F);
}

// The palette's darkest color, which pixel art outlines in so the count stays within it.
canvas::Rgba darkest(const std::vector<canvas::Rgba>& palette) {
    canvas::Rgba best = palette.front();
    int best_luma = -1;
    for (const canvas::Rgba& color : palette) {
        const int luma = (299 * color[0]) + (587 * color[1]) + (114 * color[2]);
        if (best_luma < 0 || luma < best_luma) {
            best_luma = luma;
            best = color;
        }
    }
    return best;
}

// The length, in seconds, of a library's animation as the stage plays it: its own, or that of
// the model animation it comes from.
Result<double> library_length(Session& stage, const std::string& library, const std::string& name) {
    auto loaded = stage.assets().load<animation::AnimationLibrary>(library);
    if (!loaded) {
        return loaded.error();
    }
    const auto found = loaded.value()->animations.find(name);
    if (found == loaded.value()->animations.end()) {
        return make_error(ErrorCode::NotFound, library + " has no animation " + quoted(name));
    }
    animation::Animation clip = found->second;
    if (!clip.own_length && !clip.from.model.empty()) {
        auto model = stage.assets().load<scene3d::Model>(clip.from.model);
        if (!model) {
            return model.error();
        }
        if (auto resolved = animation::resolve_clip(clip, *model.value()); !resolved) {
            return resolved.error();
        }
    }
    return clip.length;
}

// A run of frames: an animation seen one way, under its name in the atlas.
struct Group {
    std::string name;
    std::string clip;
    float turn = 0.0F;
};

// The runs a request draws, in the atlas's order: each animation, and within it each facing.
std::vector<Group> groups_of(const SpriteRequest& request) {
    std::vector<Group> groups;
    for (const std::string& clip : request.animations) {
        if (!request.model || request.directions == 1) {
            groups.push_back({.name = clip, .clip = clip, .turn = kFacings[1].turn});
            continue;
        }
        for (int d = 0; d < request.directions; ++d) {
            const Facing& facing = kFacings.at(static_cast<std::size_t>(d));
            groups.push_back(
                {.name = clip + std::string(facing.suffix), .clip = clip, .turn = facing.turn});
        }
    }
    return groups;
}

// Frames are laid out `frames` to a row, fewer where a row would pass the atlas's largest side.
int columns_of(const SpriteRequest& request) {
    return std::min(request.frames, kMaxAtlasSide / request.cell);
}

json::Value number_value(double value) {
    if (value == std::floor(value) && std::abs(value) < 1.0e9) {
        return static_cast<std::int64_t>(value);
    }
    return value;
}

} // namespace

float default_pixels_per_meter(const world::CharacterRecipe& recipe, int cell) {
    return (kFill * static_cast<float>(cell)) / figure_height(recipe);
}

Vec2 sprite_offset(const SpriteRequest& request) {
    if (request.view == SpriteView::Top) {
        return {0.0F, 0.0F};
    }
    // A centered sprite's cell starts half its size above the origin, and its ground line, the
    // bottom edge of the lowest opaque row, is ground_margin pixels above its bottom edge.
    const float half = static_cast<float>(request.cell) * 0.5F;
    return {0.0F, -(half - static_cast<float>(ground_margin(request.cell)))};
}

json::Value sprites_property() {
    json::Value animations = property(
        "array", "Animations to draw, in order. Default [\"idle\", \"walk\"]: the loops every "
                 "character plays; a model also has its hand poses and jaw_open, and a library "
                 "its own.");
    animations["items"] = text_property("An animation's name.");
    animations["minItems"] = 1;
    animations["maxItems"] = 16;
    json::Value from = property("string", "What to draw: cutout (the 2D cut-out, facing right; "
                                          "the default) or model (the 3D model).");
    from["enum"] = json::Array{"cutout", "model"};
    json::Value view = property("string", "From model only: side (level; the default), "
                                          "three_quarter (pitched 30 degrees down) or top.");
    view["enum"] = json::Array{"side", "three_quarter", "top"};
    json::Value directions =
        property("integer", "From model only: 1 (facing right; the default), 4 (names take _s, "
                            "_e, _n, _w; _s faces the viewer) or 8 (then _se, _ne, _nw, _sw).");
    directions["enum"] = json::Array{1, 4, 8};
    json::Value fps = property("number", "Frames per second the .frames.json plays. Default 8.");
    fps["exclusiveMinimum"] = 0;
    fps["maximum"] = 120;
    json::Value pixels_per_meter =
        property("number", "Pixels a meter. Default: the height fills 90% of the cell.");
    pixels_per_meter["exclusiveMinimum"] = 0;
    pixels_per_meter["maximum"] = 10000;
    json::Value pixel_art = property("object", "Pixel art: every frame held to one palette and "
                                               "outlined. Left out, frames are smooth.");
    pixel_art["additionalProperties"] = false;
    pixel_art["properties"]["colors"] =
        integer_property("Colors in the palette, the outline's included. Default 32.", 2, 64);
    pixel_art["properties"]["outline"] =
        property("boolean", "Outline each frame in the palette's darkest color. Default true.");
    json::Value sprites = property(
        "object", "A sprite sheet to draw too: <out>/<slug(name)>.png and .frames.json, one "
                  "animation per name, every frame of one standing on one ground line.");
    sprites["additionalProperties"] = false;
    json::Value& fields = sprites["properties"];
    fields["animations"] = std::move(animations);
    fields["from"] = std::move(from);
    fields["animation_library"] = text_property(
        "A .anim.json file whose animations to draw: from cutout, its tracks target the "
        "cut-out's bones by name (upper_leg_front); from model, it plays on the model.");
    fields["view"] = std::move(view);
    fields["directions"] = std::move(directions);
    fields["frames"] = integer_property("Frames per animation. Default 8.", 2, 32);
    fields["fps"] = std::move(fps);
    fields["cell"] =
        integer_property("A frame's width and height in pixels. Default 128.", 32, 512);
    fields["pixels_per_meter"] = std::move(pixels_per_meter);
    fields["pixel_art"] = std::move(pixel_art);
    return sprites;
}

Result<SpriteRequest> read_sprites(Session& session, const SpriteJob& job,
                                   const json::Value& sprites, std::string& at) {
    at.clear();
    auto read = read_request(sprites, at);
    if (!read) {
        return read.error();
    }
    SpriteRequest request = std::move(read).value();
    // The library's animations are checked here, so a misspelt one fails before any drawing.
    if (!request.library.empty()) {
        if (!request.library.ends_with(animation::kAnimationSuffix)) {
            auto failed = invalid(at, "/animation_library",
                                  quoted(request.library) + " isn't a .anim.json file");
            return failed.error();
        }
        auto text = project_reader(session)(request.library);
        if (!text) {
            at = "/animation_library";
            return text.error();
        }
        auto doc = json::parse(text.value());
        if (!doc) {
            at = "/animation_library";
            return doc.error();
        }
        auto library = animation::parse_animation_library(doc.value());
        if (!library) {
            at = "/animation_library";
            return make_error(library.error().code,
                              request.library + ": " + library.error().message);
        }
        std::vector<std::string_view> known;
        for (const auto& [name, clip] : library.value().animations) {
            known.emplace_back(name);
        }
        if (auto checked = check_names(request.animations, known, request.library, at); !checked) {
            return checked.error();
        }
        request.library_text = std::move(text).value();
    } else if (!request.model) {
        const std::vector<std::string_view> known(kCutoutClips.begin(), kCutoutClips.end());
        if (auto checked = check_names(request.animations, known, "the cut-out", at); !checked) {
            return checked.error();
        }
    }
    if (!(request.pixels_per_meter > 0.0F)) {
        request.pixels_per_meter = default_pixels_per_meter(job.recipe, request.cell);
    }
    // A sheet too tall to pack fails here, before anything is drawn.
    const int columns = columns_of(request);
    const auto cells_count = static_cast<std::int64_t>(groups_of(request).size()) * request.frames;
    const std::int64_t rows = (cells_count + columns - 1) / columns;
    if (rows * request.cell > kMaxAtlasSide) {
        auto failed =
            invalid(at, "/cell",
                    "the atlas would be " + std::to_string(rows * request.cell) +
                        " pixels tall, over " + std::to_string(kMaxAtlasSide) +
                        "; draw fewer animations, directions or frames, or smaller cells");
        return failed.error();
    }
    return request;
}

Result<SpriteSheet> draw_sprites(Session& session, const SpriteJob& job,
                                 const SpriteRequest& request, std::string& at) {
    at.clear();
    portrait::Files files = job.files;
    if (!request.library.empty()) {
        files[request.library] = request.library_text;
    }
    const float height = std::max(world::character_measures(job.recipe).top, 0.1F);
    const float ppm = request.pixels_per_meter;
    // Each frame is drawn twice the cell across with the figure's middle at its middle, then cut.
    const int drawn = 2 * request.cell;
    const Vec2 viewport{static_cast<float>(drawn), static_cast<float>(drawn)};
    const int margin = ground_margin(request.cell);
    const std::vector<Group> groups = groups_of(request);
    const int columns = columns_of(request);

    // The cut-out's bones at rest, in pixels, which its cycles' poses move from.
    std::map<std::string, Vec2, std::less<>> rest;
    for (const world::CutoutBone& bone : world::character_cutout(job.recipe)) {
        rest[bone.name] = {bone.position.x * ppm, -bone.position.y * ppm};
    }
    const bool cycles = !request.model && request.library.empty();
    // Each animation's length in seconds, as the stage plays it.
    std::map<std::string, double, std::less<>> lengths;
    // The cut-out's bones as the stage placed them, which each animation starts from.
    std::vector<std::pair<entt::entity, world::Transform2D>> placed;
    std::size_t current = 0;
    std::vector<render::Image> cells;
    json::Array clipped;

    // One stage for the whole sheet: the model, or the cut-out, is made once.
    const auto setup = [&](Session& stage) -> Result<void> {
        if (request.model) {
            // The camera and lights stay where they are for turn 0; each facing turns the figure.
            if (auto made = portrait::stage_sprite_3d(stage,
                                                      {.recipe = job.recipe_path,
                                                       .turn = 0.0F,
                                                       .pitch = pitch_of(request.view),
                                                       .pixels_per_meter = ppm,
                                                       .background = kClear},
                                                      viewport);
                !made) {
                return made;
            }
        } else if (auto made = portrait::stage_2d(stage, job.recipe_path, ppm, false, {}, kClear,
                                                  viewport, {0.0F, height * 0.5F});
                   !made) {
            return made;
        }
        world::World& world = stage.world();
        if (!request.model) {
            for (const auto& [bone, place] : rest) {
                const entt::entity entity = world.find("subject_" + bone);
                if (entity != entt::null && world.ecs().all_of<world::Transform2D>(entity)) {
                    placed.emplace_back(entity, world.ecs().get<world::Transform2D>(entity));
                }
            }
        }
        if (cycles) {
            for (const std::string& clip : request.animations) {
                lengths[clip] = world::cycle_length(clip);
            }
            return {};
        }
        if (request.library.empty()) {
            // The model's own clips: the stage loads the model to draw it, and every name is
            // checked against it before anything is drawn.
            auto model = stage.assets().load<scene3d::Model>(job.recipe_path);
            if (!model) {
                return model.error();
            }
            std::vector<std::string_view> known;
            for (const scene3d::ModelAnimation& clip : model.value()->animations) {
                known.emplace_back(clip.name);
                lengths[clip.name] = clip.length;
            }
            if (auto checked = check_names(request.animations, known, "the model", at); !checked) {
                return checked;
            }
        } else {
            for (const std::string& clip : request.animations) {
                auto measured = library_length(stage, request.library, clip);
                if (!measured) {
                    // What the library's animation can't be played from (a model it comes from
                    // that doesn't load) is the library's to fix.
                    at = "/animation_library";
                    return measured.error();
                }
                lengths[clip] = measured.value();
            }
        }
        json::Value player;
        player["library"] = request.library.empty() ? job.recipe_path : request.library;
        player["animation"] = request.animations.front();
        player["playing"] = false;
        if (!request.model) {
            // A library's tracks name the cut-out's bones, each the <id>_<bone> entity the
            // cut-out keeps.
            json::Value targets = json::Object{};
            for (const auto& [bone, place] : rest) {
                targets[bone] = "subject_" + bone;
            }
            player["targets"] = std::move(targets);
        }
        json::Value set;
        set["id"] = "subject";
        set["components"]["Animator"] = std::move(player);
        return called(stage.call("component.set", set), "giving the subject its animation");
    };
    // Each animation and facing: the model turned to face its way, the cut-out's bones back at
    // rest, so no animation starts where the one before left them.
    const auto start = [&](Session& stage, int g) -> Result<void> {
        current = static_cast<std::size_t>(g);
        world::World& world = stage.world();
        if (request.model) {
            const entt::entity subject = world.find("subject");
            if (subject == entt::null || !world.ecs().all_of<world::Transform3D>(subject)) {
                return make_error(ErrorCode::Unknown, "the sprites' stage has no subject to turn");
            }
            world.ecs().get<world::Transform3D>(subject).rotation = {0.0F, -groups[current].turn,
                                                                     0.0F};
            return {};
        }
        for (const auto& [entity, transform] : placed) {
            world.ecs().get<world::Transform2D>(entity) = transform;
        }
        return {};
    };
    const auto pose = [&](Session& stage, int i) -> Result<void> {
        const Group& group = groups[current];
        const auto length = lengths.find(group.clip);
        const double time =
            (static_cast<double>(i) * (length != lengths.end() ? length->second : 0.0)) /
            request.frames;
        world::World& world = stage.world();
        if (!cycles) {
            // Switches the Animator to the group's animation, then sets its time.
            return animation::seek(world, stage.assets(), world.find("subject"), time, group.clip);
        }
        // The cut-out's own loops: each bone moved from its rest, as cutout_cycle says, and
        // drawn without stepping, so nothing else moves on.
        for (const world::CutoutPose& part :
             world::cutout_cycle(job.recipe, group.clip, static_cast<float>(time))) {
            const entt::entity entity = world.find("subject_" + part.bone);
            const auto at_rest = rest.find(part.bone);
            if (entity == entt::null || at_rest == rest.end() ||
                !world.ecs().all_of<world::Transform2D>(entity)) {
                continue;
            }
            auto& transform = world.ecs().get<world::Transform2D>(entity);
            transform.position = at_rest->second + Vec2{part.offset.x * ppm, -part.offset.y * ppm};
            transform.rotation = -part.rotation;
        }
        return {};
    };
    const auto take = [&](int g, const std::vector<render::Image>& frames) -> Result<void> {
        Cut cut = cut_cells(frames, request.cell, margin, request.view != SpriteView::Top);
        if (cut.clipped) {
            clipped.emplace_back(groups[static_cast<std::size_t>(g)].name);
        }
        std::ranges::move(cut.cells, std::back_inserter(cells));
        return {};
    };
    if (auto run = portrait::draw_frames(session, files,
                                         {.stage = setup,
                                          .start_group = start,
                                          .pose = pose,
                                          .take = take,
                                          .groups = static_cast<int>(groups.size()),
                                          .count = request.frames},
                                         viewport);
        !run) {
        return run.error();
    }

    auto packed = canvas::pack_frames(cells, columns);
    if (!packed) {
        return packed.error();
    }
    canvas::PackedSheet atlas = std::move(packed).value();
    if (request.pixel_art) {
        // One palette across every frame, so no color drifts between them.
        const std::vector<canvas::Rgba> palette = canvas::palette_of(atlas.atlas, request.colors);
        if (!palette.empty()) {
            const canvas::Rgba ink = darkest(palette);
            for (render::Image& cell : cells) {
                canvas::quantize(cell, palette);
                if (request.outline) {
                    canvas::draw_outline(cell, ink);
                }
            }
            auto repacked = canvas::pack_frames(cells, columns);
            if (!repacked) {
                return repacked.error();
            }
            atlas = std::move(repacked).value();
        }
    }
    auto png = render::encode_png(atlas.atlas);
    if (!png) {
        return png.error();
    }

    json::Value doc;
    doc["format"] = 1;
    json::Array names;
    for (std::size_t g = 0; g < groups.size(); ++g) {
        json::Value entry;
        entry["texture"] = job.texture;
        entry["hframes"] = atlas.columns;
        entry["vframes"] = atlas.rows;
        json::Array numbers;
        for (int i = 0; i < request.frames; ++i) {
            numbers.emplace_back((static_cast<std::int64_t>(g) * request.frames) + i);
        }
        entry["frames"] = std::move(numbers);
        entry["fps"] = number_value(request.fps);
        entry["loop"] = true;
        doc["animations"][groups[g].name] = std::move(entry);
        names.emplace_back(groups[g].name);
    }
    if (auto checked = canvas::parse_sprite_frames(doc); !checked) {
        return checked.error();
    }

    SpriteSheet out;
    out.png = std::move(png).value();
    out.frames = json::write(doc) + "\n";
    out.summary["animations"] = std::move(names);
    out.summary["frames"] = request.frames;
    out.summary["cell"] = request.cell;
    out.summary["columns"] = atlas.columns;
    out.summary["rows"] = atlas.rows;
    if (!clipped.empty()) {
        out.summary["clipped"] = std::move(clipped);
    }
    return out;
}

} // namespace slash::command::character
