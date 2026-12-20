#include "character_look.hpp"
#include "params.hpp"
#include "portrait.hpp"
#include "sheet.hpp"
#include "staging.hpp"
#include "values.hpp"

#include "slash/command/generators.hpp"
#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/world/character.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
using namespace character;
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

constexpr int kTitleShare = 6;
constexpr int kTurnaroundShare = 46;
constexpr int kHeadsShare = 30;
constexpr int kNotesShare = 18;

constexpr float kBodyView = portrait::kBodyView;
constexpr float kFeetRise = 0.06F / kBodyView;

constexpr float kCutoutAspect = 0.6F;

constexpr std::string_view kSheetSuffix = ".sheet.png";
constexpr std::string_view kSpritesSuffix = ".png";
constexpr std::string_view kFramesSuffix = ".frames.json";
constexpr std::string_view kGlbSuffix = ".glb";
constexpr std::string_view kSceneSuffix = ".scene.json";
constexpr std::string_view kCutoutPrefabSuffix = "_2d.prefab.json";
constexpr std::string_view kSpritePrefabSuffix = "_sprites.prefab.json";
constexpr std::array<std::string_view, 4> kOutputs{"sheet", "sprites", "glb", "prefabs"};
constexpr std::size_t kMaxId = 64;
constexpr std::string_view kLongestChildSuffix = "_look_right";
constexpr std::size_t kMaxCharacterId = kMaxId - kLongestChildSuffix.size();
constexpr std::array<std::string_view, 6> kViews{"title",       "turnaround", "cutout",
                                                 "expressions", "palette",    "callouts"};

using Shapes = std::vector<std::pair<std::string, float>>;

struct Expression {
    std::string_view name;
    Shapes shapes;
};

std::vector<Expression> expressions() {
    return {
        {"neutral", {}},
        {"smile", {{"mouthSmileLeft", 1.0F}, {"mouthSmileRight", 1.0F}}},
        {"anger",
         {{"browDownLeft", 1.0F},
          {"browDownRight", 1.0F},
          {"noseSneerLeft", 0.6F},
          {"noseSneerRight", 0.6F},
          {"mouthFrownLeft", 0.5F},
          {"mouthFrownRight", 0.5F}}},
        {"surprise",
         {{"browInnerUp", 1.0F}, {"eyeWideLeft", 1.0F}, {"eyeWideRight", 1.0F}, {"jawOpen", 0.4F}}},
        {"blink", {{"eyeBlinkLeft", 1.0F}, {"eyeBlinkRight", 1.0F}}},
    };
}

constexpr Vec4 kClear{0.0F, 0.0F, 0.0F, 0.0F};
constexpr int kStampMargins = 4;
constexpr Vec4 kDarkInk{0.14F, 0.15F, 0.17F, 1.0F};
constexpr Vec4 kLightInk{0.9F, 0.9F, 0.92F, 1.0F};

struct Sheet {
    Session& session;
    sheet::Canvas canvas;
    std::string recipe_path;
    portrait::Files files;
    world::CharacterMeasures measures;
    world::HeadShape head;
    float body_aspect = 0.0F;
    Vec4 ink;
    const ImageRefineConfig* ai_images = nullptr;
    ImageRefineStats* ai_stats = nullptr;
    std::string ai_prompt;
    std::uint64_t* ai_seed = nullptr;
};

Result<render::Image> maybe_refine(Sheet& s, render::Image image, std::string_view label) {
    if (s.ai_images == nullptr || s.ai_stats == nullptr || s.ai_seed == nullptr) {
        return image;
    }
    const std::uint64_t seed = *s.ai_seed;
    *s.ai_seed += 16;
    return refine_rendered_image(s.session, image, *s.ai_images, s.ai_prompt, label, seed,
                                 *s.ai_stats);
}

int to_int(float value) {
    return static_cast<int>(std::lround(value));
}

Vec2 frame_for(sheet::Rect cell, float aspect) {
    const auto height = static_cast<float>(cell.height);
    const float width = std::max(static_cast<float>(cell.width), aspect * height);
    return {std::ceil(width), std::floor(height)};
}

std::string hex_of(Vec4 color) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out = "#";
    for (const float channel : {color.x, color.y, color.z}) {
        const int byte = std::clamp(to_int(channel * 255.0F), 0, 255);
        out += digits[static_cast<std::size_t>(byte / 16)];
        out += digits[static_cast<std::size_t>(byte % 16)];
    }
    return out;
}

std::string meters_text(double meters) {
    const int cents = to_int(static_cast<float>(meters * 100.0));
    const int fraction = cents % 100;
    return std::to_string(cents / 100) + "." + (fraction < 10 ? "0" : "") +
           std::to_string(fraction) + " m";
}

std::string percent_text(float share) {
    return std::to_string(to_int(share * 100.0F)) + "%";
}

std::string_view file_name_of(std::string_view path) {
    if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    return path;
}

std::string recipe_stem(std::string_view path) {
    std::string_view name = file_name_of(path);
    if (name.ends_with(world::kCharacterSuffix) && name.size() > world::kCharacterSuffix.size()) {
        name.remove_suffix(world::kCharacterSuffix.size());
    }
    return std::string(name);
}

std::string model_stem(std::string_view path) {
    std::string_view name = file_name_of(path);
    if (const std::size_t dot = name.find('.'); dot != std::string_view::npos && dot > 0) {
        name = name.substr(0, dot);
    }
    return std::string(name);
}

int stamp_height(Sheet& s, float size) {
    sheet::Canvas probe(1, 1, kClear);
    auto drawn = probe.text(s.session, "Ag", 0, 0, size, s.ink);
    return drawn ? drawn.value().height : to_int(std::ceil(size * 1.5F));
}

Result<render::Image> body_3d(Sheet& s, float turn, sheet::Rect cell) {
    const Vec2 viewport = frame_for(cell, s.body_aspect);
    return portrait::draw(
        s.session, s.files,
        [&](Session& stage) {
            return portrait::stage_3d(stage,
                                      {.recipe = s.recipe_path,
                                       .turn = turn,
                                       .framing = portrait::Framing::Body,
                                       .background = kClear},
                                      viewport);
        },
        viewport);
}

Result<render::Image> body_2d(Sheet& s, bool flip, sheet::Rect cell) {
    const Vec2 viewport = frame_for(cell, kCutoutAspect);
    const float top = std::max(s.measures.top, 0.1F);
    const float pixels_per_meter = viewport.y / (top * kBodyView);
    return portrait::draw(
        s.session, s.files,
        [&](Session& stage) {
            return portrait::stage_2d(stage, s.recipe_path, pixels_per_meter, flip, {}, kClear,
                                      viewport, {0.0F, top * 0.5F});
        },
        viewport);
}

Result<render::Image> head_3d(Sheet& s, const Shapes& shapes, int side) {
    const Vec2 viewport{static_cast<float>(side), static_cast<float>(side)};
    return portrait::draw(
        s.session, s.files,
        [&](Session& stage) {
            return portrait::stage_3d(stage,
                                      {.recipe = s.recipe_path,
                                       .turn = 0.0F,
                                       .framing = portrait::Framing::Head,
                                       .expressions = shapes,
                                       .background = kClear},
                                      viewport);
        },
        viewport);
}

Result<render::Image> head_2d(Sheet& s, const Shapes& shapes, int side) {
    const Vec2 viewport{static_cast<float>(side), static_cast<float>(side)};
    const float pixels_per_meter = (viewport.y * 0.7F) / (s.head.radii.y * 2.0F);
    return portrait::draw(
        s.session, s.files,
        [&](Session& stage) {
            return portrait::stage_2d(stage, s.recipe_path, pixels_per_meter, false, shapes, kClear,
                                      viewport, {s.head.center.z, s.head.center.y});
        },
        viewport);
}

Result<void> draw_title(Sheet& s, std::string_view name, const world::CharacterRecipe& recipe,
                        sheet::Rect row) {
    const float big = std::clamp(static_cast<float>(row.height) * 0.55F, 10.0F, 96.0F);
    const float small = std::max(big * 0.55F, 9.0F);
    auto title = s.canvas.text(s.session, name, row.x, row.y, big, s.ink);
    if (!title) {
        return title.error();
    }
    std::string details = recipe.role;
    if (!recipe.faction.empty()) {
        details += "  /  " + recipe.faction;
    }
    details += "  /  " + meters_text(recipe.body.height);
    if (recipe.seed) {
        details += "  /  seed " + std::to_string(*recipe.seed);
    }
    const int x = title.value().x + title.value().width + to_int(big * 0.4F);
    const int stamp = stamp_height(s, small);
    auto rest =
        s.canvas.text(s.session, details, x,
                      title.value().y + std::max(title.value().height - stamp, 0), small, s.ink);
    if (!rest) {
        return rest.error();
    }
    return {};
}

Result<void> draw_ruler(Sheet& s, sheet::Rect region, sheet::Rect figure) {
    const float top = std::max(s.measures.top, 0.1F);
    const float per_meter = static_cast<float>(figure.height) / (top * kBodyView);
    const int feet =
        figure.y + figure.height - to_int(kFeetRise * static_cast<float>(figure.height));
    const int line_x = region.x + region.width - 3;
    const int head_y = feet - to_int(top * per_meter);
    s.canvas.fill({line_x, head_y, 2, feet - head_y + 1}, s.ink);
    const float label_size = std::clamp(static_cast<float>(figure.height) / 30.0F, 9.0F, 22.0F);
    const bool labels = region.width >= 40;
    for (int half = 0; static_cast<float>(half) * 0.5F <= top; ++half) {
        const float meters = static_cast<float>(half) * 0.5F;
        const int y = feet - to_int(meters * per_meter);
        const bool whole = half % 2 == 0;
        const int length = whole ? 12 : 7;
        s.canvas.fill({line_x - length, y, length + 2, 1}, s.ink);
        if (labels && whole) {
            const std::string text = std::to_string(half / 2) + " m";
            auto drawn = s.canvas.text(s.session, text, region.x, y - to_int(label_size * 0.6F),
                                       label_size, s.ink);
            if (!drawn) {
                return drawn.error();
            }
        }
    }
    return {};
}

Result<void> draw_turnaround(Sheet& s, sheet::Rect row) {
    const int ruler = std::max(row.width * 7 / 100, 28);
    const sheet::Rect region{row.x, row.y, ruler, row.height};
    const int cell_width = (row.width - ruler) / 4;
    struct Turn {
        std::string_view name;
        float angle;
    };
    constexpr std::array<Turn, 4> turns{
        {{"front", 0.0F}, {"three-quarter", 0.6F}, {"side", kPi / 2.0F}, {"back", kPi}}};
    std::optional<sheet::Rect> first;
    for (std::size_t i = 0; i < turns.size(); ++i) {
        const sheet::Rect cell{row.x + ruler + (static_cast<int>(i) * cell_width), row.y,
                               cell_width, row.height};
        auto image = body_3d(s, turns[i].angle, cell);
        if (!image) {
            return image.error();
        }
        auto refined = maybe_refine(s, std::move(image).value(), turns[i].name);
        if (!refined) {
            return refined.error();
        }
        const sheet::Rect covered = s.canvas.blit(refined.value(), cell);
        if (!first) {
            first = covered;
        }
        const float size = std::clamp(static_cast<float>(row.height) / 40.0F, 9.0F, 18.0F);
        const int room = to_int(kFeetRise * static_cast<float>(covered.height));
        if (room >= stamp_height(s, size) - kStampMargins) {
            auto caption = s.canvas.text(s.session, turns[i].name, cell.x + 2,
                                         covered.y + covered.height - room, size, s.ink);
            if (!caption) {
                return caption.error();
            }
        }
    }
    if (first && first->height > 0) {
        return draw_ruler(s, region, *first);
    }
    return {};
}

Result<void> draw_cutout(Sheet& s, sheet::Rect row) {
    const int gap = std::max(row.width / 40, 2);
    const int cell_width = (row.width - gap) / 2;
    for (int i = 0; i < 2; ++i) {
        const sheet::Rect cell{row.x + (i * (cell_width + gap)), row.y, cell_width, row.height};
        auto image = body_2d(s, i == 1, cell);
        if (!image) {
            return image.error();
        }
        auto refined =
            maybe_refine(s, std::move(image).value(), i == 0 ? "cutout right" : "cutout left");
        if (!refined) {
            return refined.error();
        }
        s.canvas.blit(refined.value(), cell);
    }
    return {};
}

Result<void> draw_expressions(Sheet& s, sheet::Rect row) {
    const std::vector<Expression> faces = expressions();
    const int count = static_cast<int>(faces.size());
    const int gap = std::max(row.width / 100, 2);
    const int column_width = (row.width - (gap * (count - 1))) / count;
    const float label_size = std::clamp(static_cast<float>(row.height) / 12.0F, 9.0F, 26.0F);
    const int label_height = stamp_height(s, label_size);
    const int side_room = std::max((row.height - label_height) / 2, 1);
    const int side = std::max(std::min(column_width, side_room), 1);
    for (int i = 0; i < count; ++i) {
        const Expression& face = faces[static_cast<std::size_t>(i)];
        const int x = row.x + (i * (column_width + gap));
        auto label = s.canvas.text(s.session, face.name, x, row.y, label_size, s.ink);
        if (!label) {
            return label.error();
        }
        const sheet::Rect upper{x, row.y + label_height, column_width, side_room};
        const sheet::Rect lower{x, upper.y + side_room, column_width, side_room};
        auto three_d = head_3d(s, face.shapes, side);
        if (!three_d) {
            return three_d.error();
        }
        auto refined_3d =
            maybe_refine(s, std::move(three_d).value(), std::string(face.name) + " 3d");
        if (!refined_3d) {
            return refined_3d.error();
        }
        s.canvas.blit(refined_3d.value(), upper);
        auto two_d = head_2d(s, face.shapes, side);
        if (!two_d) {
            return two_d.error();
        }
        auto refined_2d = maybe_refine(s, std::move(two_d).value(), std::string(face.name) + " 2d");
        if (!refined_2d) {
            return refined_2d.error();
        }
        s.canvas.blit(refined_2d.value(), lower);
    }
    return {};
}

struct PaletteEntry {
    Vec4 color;
    float share = 0.0F;
    bool in_palette = true;
};

Result<void> draw_palette(Sheet& s, const std::vector<PaletteEntry>& palette, sheet::Rect row) {
    const float head_size = std::clamp(static_cast<float>(row.height) / 6.0F, 10.0F, 30.0F);
    auto head = s.canvas.text(s.session, "Palette", row.x, row.y, head_size, s.ink);
    if (!head) {
        return head.error();
    }
    const int below = head.value().height;
    std::vector<sheet::Swatch> swatches;
    swatches.reserve(palette.size());
    for (const PaletteEntry& entry : palette) {
        swatches.push_back({entry.color, entry.in_palette});
    }
    if (swatches.empty()) {
        return {};
    }
    constexpr int kGap = 8;
    const int count = static_cast<int>(swatches.size());
    const int cell = std::max(1, (row.width - (kGap * (count - 1))) / count);
    const float share_size = std::clamp(static_cast<float>(cell) / 6.0F, 9.0F, 18.0F);
    const int share_height = stamp_height(s, share_size);
    for (int i = 0; i < count; ++i) {
        auto share =
            s.canvas.text(s.session, percent_text(palette[static_cast<std::size_t>(i)].share),
                          row.x + (i * (cell + kGap)), row.y + below, share_size, s.ink);
        if (!share) {
            return share.error();
        }
    }
    const int used = below + share_height;
    sheet::swatches(s.canvas, s.session, swatches,
                    {row.x, row.y + used, row.width, std::max(row.height - used, 0)});
    return {};
}

Result<void> draw_lines(Sheet& s, std::string_view head, const std::vector<std::string>& lines,
                        sheet::Rect column, float size) {
    auto drawn = s.canvas.text(s.session, head, column.x, column.y, size * 1.25F, s.ink);
    if (!drawn) {
        return drawn.error();
    }
    int y = column.y + drawn.value().height;
    const int step = std::max(stamp_height(s, size), 1);
    const std::size_t room =
        static_cast<std::size_t>(std::max(column.y + column.height - y, 0) / step);
    std::size_t shown = lines.size();
    if (shown > room) {
        shown = room > 0 ? room - 1 : 0;
    }
    for (std::size_t i = 0; i < shown; ++i) {
        auto put = s.canvas.text(s.session, lines[i], column.x, y, size, s.ink);
        if (!put) {
            return put.error();
        }
        y += put.value().height;
    }
    if (shown < lines.size() && room > 0) {
        auto more = s.canvas.text(s.session, "+" + std::to_string(lines.size() - shown) + " more",
                                  column.x, y, size, s.ink);
        if (!more) {
            return more.error();
        }
    }
    return {};
}

float callout_size(Sheet& s, std::size_t lines, int height) {
    for (int size = 22; size > 9; --size) {
        const int need = stamp_height(s, static_cast<float>(size) * 1.25F) +
                         (static_cast<int>(lines) * stamp_height(s, static_cast<float>(size)));
        if (need <= height) {
            return static_cast<float>(size);
        }
    }
    return 9.0F;
}

Result<void> draw_callouts(Sheet& s, const world::CharacterRecipe& recipe, sheet::Rect row) {
    std::vector<std::string> outfit;
    for (std::size_t i = 0; i < recipe.clothing.size(); ++i) {
        const world::Garment& garment = recipe.clothing[i];
        std::string line = std::to_string(i + 1) + ". " + garment.kind + ", " + garment.material;
        if (garment.cloth) {
            line += ", simulated";
        }
        outfit.push_back(std::move(line));
    }
    std::vector<std::string> props;
    props.reserve(recipe.props.size());
    for (const world::CharacterProp& prop : recipe.props) {
        props.push_back(prop.point + ": " + model_stem(prop.model));
    }
    const float size = callout_size(s, std::max(outfit.size(), props.size()), row.height);
    const int half = props.empty() ? row.width : row.width / 2;
    if (auto done =
            draw_lines(s, "Outfit, inner to outer", outfit, {row.x, row.y, half, row.height}, size);
        !done) {
        return done;
    }
    if (props.empty()) {
        return {};
    }
    return draw_lines(s, "Props", props, {row.x + half, row.y, row.width - half, row.height}, size);
}

bool wants(const std::vector<std::string>& views, std::string_view name) {
    return std::ranges::find(views, name) != views.end();
}

json::Value file_entry(const std::string& path, const std::string& bytes) {
    json::Value entry;
    entry["path"] = path;
    entry["bytes"] = static_cast<std::int64_t>(bytes.size());
    entry["hash"] = sha256_hex(bytes).substr(0, 12);
    return entry;
}

Reply draw_sheet(Session& session, const json::Value& params, const std::vector<std::string>& views,
                 const std::string& path, const world::CharacterRecipe& recipe,
                 const portrait::Files& files, const scene3d::ModelReader& read,
                 const std::string& name, const std::string& file,
                 const ImageRefineConfig* ai_images, ImageRefineStats* ai_stats,
                 std::uint64_t* ai_seed, std::string* out_bytes) {
    int width = 2048;
    int height = 1536;
    if (const json::Value* given = params.find("size"); given != nullptr) {
        width = static_cast<int>(given->as_array()[0].as_int());
        height = static_cast<int>(given->as_array()[1].as_int());
    }
    Vec4 background{0.95F, 0.94F, 0.91F, 1.0F};
    if (const json::Value* given = params.find("background"); given != nullptr) {
        const json::Array& c = given->as_array();
        background = {static_cast<float>(c[0].as_double()), static_cast<float>(c[1].as_double()),
                      static_cast<float>(c[2].as_double()),
                      c.size() > 3 ? static_cast<float>(c[3].as_double()) : 1.0F};
    }

    auto look = look_of(path, recipe, read);
    if (!look) {
        return param_error(look.error(), "/recipe");
    }
    auto rules = load_rules(session);
    if (!rules) {
        return Reply::failure(rules.error());
    }
    const std::vector<const Rules*> covering = rules_for(rules.value(), path);
    std::vector<PaletteEntry> palette;
    for (const auto& [color, share] : look.value().colors) {
        const bool allowed = std::ranges::all_of(covering, [&](const Rules* rule) {
            return rule->palette.empty() || in_palette(*rule, color);
        });
        palette.push_back({color, share, allowed});
    }

    const float luma = (background.x * 0.299F) + (background.y * 0.587F) + (background.z * 0.114F);
    Sheet s{.session = session,
            .canvas = sheet::Canvas(width, height, background),
            .recipe_path = path,
            .files = files,
            .measures = world::character_measures(recipe),
            .head = {},
            .body_aspect = portrait::body_aspect(session, path, files),
            .ink = luma > 0.5F ? kDarkInk : kLightInk,
            .ai_images = ai_images,
            .ai_stats = ai_stats,
            .ai_prompt = name,
            .ai_seed = ai_seed};
    s.head = world::character_head(s.measures);

    struct Band {
        int share;
        bool title = false;
        bool turnaround = false;
        bool heads = false;
        bool notes = false;
    };
    std::vector<Band> bands;
    if (wants(views, "title")) {
        bands.push_back({kTitleShare, true});
    }
    if (wants(views, "turnaround")) {
        bands.push_back({kTurnaroundShare, false, true});
    }
    if (wants(views, "cutout") || wants(views, "expressions")) {
        bands.push_back({kHeadsShare, false, false, true});
    }
    if (wants(views, "palette") || wants(views, "callouts")) {
        bands.push_back({kNotesShare, false, false, false, true});
    }
    int total = 0;
    for (const Band& band : bands) {
        total += band.share;
    }
    const int across = std::max(width / 64, 4);
    const int down = std::max(height / 96, 3);
    const int above_turnaround = std::max(height / 48, 4);
    int y = 0;
    for (std::size_t i = 0; i < bands.size(); ++i) {
        const int band_height =
            i + 1 == bands.size() ? height - y : (height * bands[i].share) / total;
        const int top = down + (bands[i].turnaround ? above_turnaround : 0);
        const sheet::Rect row{across, y + top, std::max(width - (2 * across), 0),
                              std::max(band_height - top - down, 0)};
        y += band_height;
        if (row.width <= 0 || row.height <= 0) {
            continue;
        }
        Result<void> drawn;
        if (bands[i].title) {
            drawn = draw_title(s, name, recipe, row);
        } else if (bands[i].turnaround) {
            drawn = draw_turnaround(s, row);
        } else if (bands[i].heads) {
            const bool both = wants(views, "cutout") && wants(views, "expressions");
            const int cutout_width = both ? row.width * 36 / 100 : row.width;
            const int gap = both ? across : 0;
            if (wants(views, "cutout")) {
                drawn = draw_cutout(s, {row.x, row.y, cutout_width - gap, row.height});
            }
            if (drawn && wants(views, "expressions")) {
                const int from = both ? cutout_width : 0;
                drawn = draw_expressions(s, {row.x + from, row.y, row.width - from, row.height});
            }
        } else if (bands[i].notes) {
            const bool both = wants(views, "palette") && wants(views, "callouts");
            const int palette_width = both ? row.width * 58 / 100 : row.width;
            const int gap = both ? across : 0;
            if (wants(views, "palette")) {
                drawn = draw_palette(s, palette, {row.x, row.y, palette_width - gap, row.height});
            }
            if (drawn && wants(views, "callouts")) {
                const int from = both ? palette_width : 0;
                drawn =
                    draw_callouts(s, recipe, {row.x + from, row.y, row.width - from, row.height});
            }
        }
        if (!drawn) {
            if (drawn.error().code == ErrorCode::NotFound) {
                return param_error(drawn.error(), "/recipe");
            }
            return Reply::failure(drawn.error());
        }
    }

    auto png = render::encode_png(s.canvas.image());
    if (!png) {
        return Reply::failure(png.error());
    }
    json::Value written = file_entry(file, png.value());
    if (out_bytes != nullptr) {
        *out_bytes = png.value();
    }
    if (auto staged = stage_with_undo(session, file, std::move(png).value()); !staged) {
        return Reply::failure(staged.error());
    }

    json::Value result;
    result["sheet"] = file;
    result["width"] = width;
    result["height"] = height;
    json::Array rows;
    for (const std::string_view view : kViews) {
        if (wants(views, view)) {
            rows.emplace_back(std::string(view));
        }
    }
    result["rows"] = std::move(rows);
    json::Array colors;
    for (const PaletteEntry& entry : palette) {
        json::Value item;
        item["hex"] = hex_of(entry.color);
        item["share"] = rounded(entry.share);
        item["in_palette"] = entry.in_palette;
        colors.push_back(std::move(item));
    }
    result["palette"] = std::move(colors);
    result["files"] = json::Array{std::move(written)};
    return Reply::success(std::move(result));
}

struct AiLookAsk {
    std::string brief{}; // NOLINT(readability-redundant-member-init)
    std::string role{};  // NOLINT(readability-redundant-member-init)
    std::optional<std::int64_t> attempts;
};

std::optional<AiLookAsk> parse_ai_look(const json::Value& params) {
    const json::Value* ai = params.find("ai");
    if (ai == nullptr) {
        return std::nullopt;
    }
    const json::Value* look = ai->find("look");
    if (look == nullptr) {
        return std::nullopt;
    }
    if (look->is_bool()) {
        return look->as_bool() ? std::optional<AiLookAsk>{AiLookAsk{}} : std::nullopt;
    }
    AiLookAsk ask;
    if (const json::Value* brief = look->find("brief"); brief != nullptr && brief->is_string()) {
        ask.brief = brief->as_string();
    }
    if (const json::Value* role = look->find("role"); role != nullptr && role->is_string()) {
        ask.role = role->as_string();
    }
    if (const json::Value* attempts = look->find("attempts");
        attempts != nullptr && attempts->is_int()) {
        ask.attempts = attempts->as_int();
    }
    return ask;
}

std::string_view character_file_role(std::string_view path) {
    if (path.ends_with(kSheetSuffix)) {
        return "sheet";
    }
    if (path.ends_with(kSpritesSuffix) || path.ends_with(kFramesSuffix)) {
        return "sprites";
    }
    if (path.ends_with(kGlbSuffix)) {
        return "model";
    }
    if (path.ends_with(kSceneSuffix) || path.ends_with(kCutoutPrefabSuffix) ||
        path.ends_with(kSpritePrefabSuffix)) {
        return "prefab";
    }
    return "file";
}

Reply character_sheet(Session& session, const json::Value& params) {
    const std::string& path = params.find("recipe")->as_string();
    if (!world::is_character_path(path)) {
        return param_error(code::kInvalidParams, "/recipe",
                           quoted(path) + " isn't a .character.json file");
    }
    const json::Value* library_param = params.find("library");
    const bool keep_in_library = library_param != nullptr && library_param->as_bool();
    if (keep_in_library) {
        const Generators* hook = generators();
        if (hook == nullptr || !hook->keep_file) {
            return param_error(code::kInvalidParams, "/library",
                               "keeping generated files needs the asset library's commands");
        }
    }
    const bool track_library = keep_in_library && !session.dry_running();
    auto ai_images = parse_ai_images(params);
    if (!ai_images) {
        return param_error(ai_images.error(), "/ai");
    }
    const std::optional<AiLookAsk> ai_look = parse_ai_look(params);
    if (ai_look) {
        std::string brief = ai_look->brief;
        if (brief.empty()) {
            if (const json::Value* given = params.find("brief");
                given != nullptr && given->is_string()) {
                brief = given->as_string();
            }
        }
        if (brief.empty()) {
            return param_error(code::kInvalidParams, "/ai/look",
                               "ai.look needs a brief (set ai.look.brief or brief)");
        }
        json::Value draft_params;
        draft_params["recipe"] = path;
        draft_params["brief"] = std::move(brief);
        if (!ai_look->role.empty()) {
            draft_params["role"] = ai_look->role;
        }
        if (ai_look->attempts) {
            draft_params["attempts"] = *ai_look->attempts;
        }
        Reply drafted = session.call("character.draft", draft_params);
        if (!drafted.ok) {
            return drafted;
        }
    }
    ImageRefineStats ai_stats;
    portrait::Files files;
    const scene3d::ModelReader project = project_reader(session);
    const scene3d::ModelReader read = [&](std::string_view file) -> Result<std::string> {
        auto text = project(file);
        if (text) {
            files[std::string(file)] = text.value();
        }
        return text;
    };
    auto text = read(path);
    if (!text) {
        return param_error(code::kNotFound, "/recipe", text.error().message);
    }
    if (const auto problems = scene3d::check_character_model(text.value(), read);
        !problems.empty()) {
        return param_error(code::kInvalidParams, "/recipe",
                           quoted(path) + problems.front().path + ": " + problems.front().message);
    }
    auto doc = json::parse(text.value());
    if (!doc) {
        return param_error(doc.error(), "/recipe");
    }
    auto parsed = world::parse_character(doc.value(), read);
    if (!parsed) {
        return param_error(parsed.error(), "/recipe");
    }
    const world::CharacterRecipe& recipe = parsed.value();

    const std::size_t last_slash = path.rfind('/');
    std::string folder = last_slash == std::string::npos ? "" : path.substr(0, last_slash);
    std::string name = recipe_stem(path);
    if (const json::Value* given = params.find("name"); given != nullptr) {
        name = given->as_string();
    }
    if (const json::Value* given = params.find("out"); given != nullptr) {
        folder = given->as_string();
    }
    while (folder.ends_with('/')) {
        folder.pop_back();
    }
    const std::string stem = (folder.empty() || folder == "." ? "" : folder + "/") + slug(name);
    const std::string file = stem + std::string(kSheetSuffix);
    if (auto full = session.resolve_path(file); !full) {
        return param_error(full.error(), "/out");
    }

    std::vector<std::string> views = names_in(params.find("views"));
    if (params.find("views") == nullptr) {
        views.assign(kViews.begin(), kViews.end());
    }
    for (std::size_t i = 0; i < views.size(); ++i) {
        if (std::ranges::find(kViews, views[i]) != kViews.end()) {
            continue;
        }
        std::string list;
        for (const std::string_view view : kViews) {
            list += (list.empty() ? "" : ", ") + quoted(view);
        }
        std::string message = "expected one of " + list + ", got " + quoted(views[i]);
        if (const std::string_view hint = closest_match(views[i], kViews); !hint.empty()) {
            message += "; did you mean " + quoted(hint) + "?";
        }
        return param_error(code::kInvalidParams, "/views/" + std::to_string(i), message);
    }
    std::vector<std::string> outputs = names_in(params.find("export"));
    if (params.find("export") == nullptr) {
        outputs.assign(kOutputs.begin(), kOutputs.end());
    }
    const json::Value* sprites = params.find("sprites");
    const bool make_sheet = wants(outputs, "sheet");
    const bool make_sprites = sprites != nullptr || wants(outputs, "sprites");
    const bool make_glb = wants(outputs, "glb");
    const bool make_prefabs = wants(outputs, "prefabs");
    const std::string glb_file = stem + std::string(kGlbSuffix);
    if (make_glb) {
        if (auto out = check_export_out(session, path, glb_file); !out) {
            return param_error(out.error(), "/out");
        }
    }
    const auto sprites_error = [](const Error& error, const std::string& at) {
        if (!at.empty()) {
            return param_error(error, "/sprites" + at);
        }
        if (error.code == ErrorCode::NotFound) {
            return param_error(error, "/recipe");
        }
        return Reply::failure(error);
    };
    SpriteJob job{.recipe_path = path,
                  .recipe = recipe,
                  .files = files,
                  .texture = stem + std::string(kSpritesSuffix)};
    SpriteRequest request;
    if (make_sprites) {
        const json::Value defaults = json::Object{};
        std::string at;
        auto read_back = read_sprites(session, job, sprites != nullptr ? *sprites : defaults, at);
        if (!read_back) {
            return sprites_error(read_back.error(), at);
        }
        request = std::move(read_back).value();
    }

    json::Value result = json::Object{};
    json::Array written;
    std::vector<std::pair<std::string, std::string>> kept_inputs;
    std::uint64_t ai_seed = recipe.seed ? static_cast<std::uint64_t>(*recipe.seed) : 0U;
    const auto stage_and_list = [&](const std::string& target, std::string bytes) -> Result<void> {
        json::Value entry = file_entry(target, bytes);
        if (track_library) {
            kept_inputs.emplace_back(target, bytes);
        }
        if (auto staged = stage_with_undo(session, target, std::move(bytes)); !staged) {
            return staged.error();
        }
        written.push_back(std::move(entry));
        return {};
    };
    if (make_sheet) {
        std::string sheet_bytes;
        Reply drawn = draw_sheet(session, params, views, path, recipe, files, read, name, file,
                                 ai_images.value() ? &*ai_images.value() : nullptr, &ai_stats,
                                 &ai_seed, track_library ? &sheet_bytes : nullptr);
        if (!drawn.ok) {
            return drawn;
        }
        if (track_library) {
            kept_inputs.emplace_back(file, std::move(sheet_bytes));
        }
        for (const json::Value& entry : drawn.value["files"].as_array()) {
            written.push_back(entry);
        }
        result = std::move(drawn.value);
    }
    std::string first_animation;
    if (make_sprites) {
        job.files = files;
        if (ai_images.value()) {
            request.ai_images = &*ai_images.value();
            request.ai_stats = &ai_stats;
            request.ai_prompt = name;
            request.ai_seed = ai_seed;
        }
        std::string at;
        auto drawn = draw_sprites(session, job, request, at);
        if (!drawn) {
            return sprites_error(drawn.error(), at);
        }
        SpriteSheet& sheet = drawn.value();
        if (auto staged = stage_and_list(job.texture, std::move(sheet.png)); !staged) {
            return Reply::failure(staged.error());
        }
        if (auto staged =
                stage_and_list(stem + std::string(kFramesSuffix), std::move(sheet.frames));
            !staged) {
            return Reply::failure(staged.error());
        }
        first_animation = sheet.summary["animations"].as_array().front().as_string();
        result["sprites"] = std::move(sheet.summary);
    }
    if (make_glb) {
        std::string at;
        auto built = character_glb(session, path, glb_file, at);
        if (!built) {
            return at.empty() ? Reply::failure(built.error()) : param_error(built.error(), at);
        }
        const ExportedGlb& info = built.value().info;
        json::Value glb;
        glb["triangles"] = info.triangles;
        glb["animations"] = json::Array(info.animations.begin(), info.animations.end());
        if (!info.left_out.empty()) {
            glb["left_out"] = json::Array(info.left_out.begin(), info.left_out.end());
        }
        if (auto staged = stage_and_list(glb_file, std::move(built.value().bytes)); !staged) {
            return Reply::failure(staged.error());
        }
        result["glb"] = std::move(glb);
    }
    if (make_prefabs) {
        std::string id = slug(name);
        if (id.size() > kMaxCharacterId) {
            id.resize(kMaxCharacterId);
            while (id.ends_with('_')) {
                id.pop_back();
            }
        }
        auto scene = character_scene(session, path, id);
        if (!scene) {
            return Reply::failure(scene.error());
        }
        if (auto staged =
                stage_and_list(stem + std::string(kSceneSuffix), std::move(scene).value());
            !staged) {
            return Reply::failure(staged.error());
        }
        const float pixels_per_meter = make_sprites
                                           ? request.pixels_per_meter
                                           : default_pixels_per_meter(recipe, request.cell);
        const std::string cutout_file = stem + std::string(kCutoutPrefabSuffix);
        auto cutout = cutout_prefab(session, path, pixels_per_meter, cutout_file);
        if (!cutout) {
            return Reply::failure(cutout.error());
        }
        if (auto staged = stage_and_list(cutout_file, std::move(cutout).value()); !staged) {
            return Reply::failure(staged.error());
        }
        if (make_sprites) {
            const std::string sprite_file = stem + std::string(kSpritePrefabSuffix);
            auto sprite = sprite_prefab(session, stem + std::string(kFramesSuffix), first_animation,
                                        request, sprite_file);
            if (!sprite) {
                return Reply::failure(sprite.error());
            }
            if (auto staged = stage_and_list(sprite_file, std::move(sprite).value()); !staged) {
                return Reply::failure(staged.error());
            }
        }
    }
    if (track_library) {
        std::string description = name;
        if (const json::Value* brief = params.find("brief");
            brief != nullptr && brief->is_string() && !brief->as_string().empty()) {
            description = brief->as_string();
        }
        for (std::size_t i = 0; i < kept_inputs.size(); ++i) {
            const std::array<std::string, 2> tags{
                "character", std::string(character_file_role(kept_inputs[i].first))};
            auto kept = generators()->keep_file(session, kept_inputs[i].first,
                                                kept_inputs[i].second, description, tags);
            if (!kept) {
                return Reply::failure(kept.error());
            }
            if (!kept.value().empty()) {
                written[i]["asset"] = std::move(kept).value();
            }
        }
    }
    result["files"] = std::move(written);
    if (ai_images.value()) {
        result["ai"] = ai_stats.to_json();
        if (!ai_stats.warnings.empty()) {
            json::Array warnings;
            for (const std::string& warning : ai_stats.warnings) {
                warnings.emplace_back(warning);
            }
            result["warnings"] = std::move(warnings);
        }
    }
    return Reply::success(std::move(result));
}

}

void register_character_sheet_command(Registry& registry) {
    using enum Capability;
    json::Value view = property("string", "A row of the sheet.");
    json::Value views = property(
        "array", "Rows to draw: title, turnaround, cutout, expressions, palette, callouts. "
                 "Default all, in that order; the others share a row left out's space.");
    views["items"] = std::move(view);
    views["minItems"] = 1;
    json::Value size = property("array", "[width, height] in pixels. Default [2048, 1536].");
    size["items"] = json::Object{{"type", "integer"}, {"minimum", 256}, {"maximum", 4096}};
    size["minItems"] = 2;
    size["maxItems"] = 2;
    json::Value background = property("array", "[r, g, b] or [r, g, b, a], 0 to 1. Default "
                                               "[0.95, 0.94, 0.91, 1].");
    background["items"] = json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
    background["minItems"] = 3;
    background["maxItems"] = 4;
    json::Value outputs = property(
        "array", "What to write: sheet (.sheet.png), sprites (.png, .frames.json), glb (the 3D "
                 "model, about 10 MB), prefabs (.scene.json of the 3D character, _2d.prefab.json "
                 "of its cut-out and, with sprites, _sprites.prefab.json). Default all; list "
                 "fewer to write less. A sprites param adds sprites.");
    outputs["items"] = json::Object{{"type", "string"},
                                    {"enum", json::Array{"sheet", "sprites", "glb", "prefabs"}}};
    outputs["minItems"] = 1;
    registry.add({
        .name = "character.sheet",
        .description = "Draws a .character.json recipe's model sheet into one PNG: title, 3D "
                       "turnaround beside a height ruler, 2D cut-out facing both ways, five "
                       "expressions in 3D and 2D, palette swatches (marked when a character_rules "
                       "palette lacks the color) and callouts for outfit layers and props; then a "
                       "sprite atlas and its .frames.json, the model as a .glb, a scene to "
                       "instance in 3D and prefabs of the cut-out and the sprites, standing on "
                       "their origin at one size. Same recipe, same bytes. Returns the files, "
                       "the sheet's rows and palette.",
        .capabilities = {Read, Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"recipe", text_property("A .character.json file.")},
             {"name", text_property("Shown in the title and used as the file's name. Default the "
                                    "recipe's file name.")},
             {"out", text_property("The folder to write to. Default the recipe's.")},
             {"views", std::move(views)},
             {"size", std::move(size)},
             {"background", std::move(background)},
             {"export", std::move(outputs)},
             {"brief", property("string", "Look brief used when ai.look is true and "
                                          "ai.look.brief is omitted.")},
             {"sprites", sprites_property()},
             {"ai", ai_schema(AiSchema::CharacterSheet)},
             {"library",
              json::Object{{"type", "boolean"},
                           {"description",
                            "Also keep supported generated files (.png, .glb, .model.json, "
                            ".standard_material.json) in the asset library."}}}},
            {"recipe"}),
        .handler = character_sheet,
    });
}

}
