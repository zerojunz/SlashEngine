#include "prop_views.hpp"

#include "character_look.hpp"
#include "params.hpp"
#include "sheet.hpp"
#include "stage.hpp"
#include "staging.hpp"
#include "values.hpp"

#include "slash/canvas/bitmap.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/generators.hpp"
#include "slash/command/schema.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command::prop {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr double kViewPadding = 1.04;
constexpr double kMinSpan = 0.01;
constexpr int kMinSize = 8;
constexpr int kMaxSize = 2048;
constexpr int kFlatColors = 16;

struct CameraAngles {
    float yaw = 0.0F;
    float pitch = 0.0F;
};

CameraAngles angles_for(PropView view) {
    constexpr float kDeg = kPi / 180.0F;
    switch (view) {
    case PropView::Side:
        return {.yaw = 0.0F, .pitch = 0.0F};
    case PropView::Top:
        return {.yaw = 0.0F, .pitch = kPi * 0.5F};
    case PropView::ThreeQuarter:
        return {.yaw = 0.0F, .pitch = 35.0F * kDeg};
    case PropView::Isometric:
        return {.yaw = 45.0F * kDeg, .pitch = 30.0F * kDeg};
    }
    return {.yaw = 0.0F, .pitch = 0.0F};
}

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

double dot3(Vec3d a, Vec3d b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3d add3(Vec3d a, Vec3d b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3d sub3(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3d scale3(Vec3d v, double s) {
    return {v.x * s, v.y * s, v.z * s};
}

json::Value vec3_json(Vec3d v) {
    return json::Array{v.x, v.y, v.z};
}

json::Value color_json(Vec4 c) {
    return json::Array{static_cast<double>(c.x), static_cast<double>(c.y), static_cast<double>(c.z),
                       static_cast<double>(c.w)};
}

Vec3d looking_angles(Vec3d from, Vec3d to) {
    const Vec3d d = sub3(to, from);
    const double across = std::sqrt((d.x * d.x) + (d.z * d.z));
    return {static_cast<double>(slash::atan2(static_cast<float>(d.y), static_cast<float>(across))),
            static_cast<double>(slash::atan2(static_cast<float>(-d.x), static_cast<float>(-d.z))),
            0.0};
}

Result<void> create_entity(Session& stage, std::string_view id, json::Value components) {
    json::Value params;
    params["id"] = id;
    params["components"] = std::move(components);
    return called(stage.call("entity.create", params), "making the prop view stage");
}

canvas::Rgba darkest_color(const std::vector<canvas::Rgba>& palette) {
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

bool valid_bounds(const scene3d::Bounds& box) {
    const std::array<double, 6> values{
        static_cast<double>(box.min.x), static_cast<double>(box.min.y),
        static_cast<double>(box.min.z), static_cast<double>(box.max.x),
        static_cast<double>(box.max.y), static_cast<double>(box.max.z)};
    if (std::ranges::any_of(values, [](double v) { return !std::isfinite(v); })) {
        return false;
    }
    if (box.max.x < box.min.x || box.max.y < box.min.y || box.max.z < box.min.z) {
        return false;
    }
    const auto dx = static_cast<double>(box.max.x - box.min.x);
    const auto dy = static_cast<double>(box.max.y - box.min.y);
    const auto dz = static_cast<double>(box.max.z - box.min.z);
    return dx > 0.0 || dy > 0.0 || dz > 0.0;
}

Result<void> add_prop_lights(Session& stage, Vec3d center, Vec3d right, Vec3d up, Vec3d forward,
                             double scale, bool flat, Vec4 background) {
    if (flat) {
        const Vec3d key_from = add3(center, add3(scale3(forward, scale), scale3(up, 0.15 * scale)));
        if (auto made = create_entity(
                stage, "key",
                json::Object{{"SunLight3D", json::Object{{"light_energy", 0.9}}},
                             {"Transform3D", json::Object{{"rotation", vec3_json(looking_angles(
                                                                           key_from, center))}}}});
            !made) {
            return made;
        }
        return create_entity(
            stage, "environment",
            json::Object{
                {"Environment3D",
                 json::Object{{"background_mode", "color"},
                              {"background_color", color_json(background)},
                              {"ambient_light_source", "color"},
                              {"ambient_light_color", json::Array{0.55, 0.55, 0.55, 1.0}}}}});
    }
    const Vec3d key_from =
        add3(center, add3(add3(scale3(right, 0.6 * scale), scale3(up, 0.7 * scale)),
                          scale3(forward, 0.4 * scale)));
    const Vec3d fill_from =
        add3(center, add3(add3(scale3(right, -0.7 * scale), scale3(up, 0.1 * scale)),
                          scale3(forward, 0.5 * scale)));
    if (auto made = create_entity(
            stage, "key",
            json::Object{{"SunLight3D", json::Object{{"light_energy", 1.1}}},
                         {"Transform3D", json::Object{{"rotation", vec3_json(looking_angles(
                                                                       key_from, center))}}}});
        !made) {
        return made;
    }
    if (auto made = create_entity(
            stage, "fill",
            json::Object{{"SunLight3D", json::Object{{"light_energy", 0.35}}},
                         {"Transform3D", json::Object{{"rotation", vec3_json(looking_angles(
                                                                       fill_from, center))}}}});
        !made) {
        return made;
    }
    return create_entity(
        stage, "environment",
        json::Object{{"Environment3D",
                      json::Object{{"background_mode", "color"},
                                   {"background_color", color_json(background)},
                                   {"ambient_light_source", "color"},
                                   {"ambient_light_color", json::Array{0.35, 0.35, 0.38, 1.0}}}}});
}

}

std::string_view prop_view_name(PropView view) {
    switch (view) {
    case PropView::Side:
        return "side";
    case PropView::Top:
        return "top";
    case PropView::ThreeQuarter:
        return "three_quarter";
    case PropView::Isometric:
        return "isometric";
    }
    return "side";
}

std::optional<PropView> parse_prop_view(std::string_view name) {
    if (name == "side") {
        return PropView::Side;
    }
    if (name == "top") {
        return PropView::Top;
    }
    if (name == "three_quarter") {
        return PropView::ThreeQuarter;
    }
    if (name == "isometric") {
        return PropView::Isometric;
    }
    return std::nullopt;
}

json::Value two_d_schema() {
    json::Value views =
        property("array", "Which orthographic views to draw: side, top, three_quarter, isometric. "
                          "Default [\"side\"].");
    views["items"] = json::Object{
        {"type", "string"}, {"enum", json::Array{"side", "top", "three_quarter", "isometric"}}};
    views["minItems"] = 1;
    views["maxItems"] = 4;

    json::Value ppm =
        property("number", "Pixels per meter for the orthographic views. Default 64.");
    ppm["minimum"] = 4;
    ppm["maximum"] = 512;

    json::Value shading = property(
        "string", "lit (key and fill lights plus ambient, default) or flat (one directional light "
                  "plus ambient, quantized to 16 colors).");
    shading["enum"] = json::Array{"lit", "flat"};

    json::Value pixel_art = property(
        "object", "Pixel art post-processing: quantize each view to a palette and optionally "
                  "outline it. Left out, views are smooth.");
    pixel_art["additionalProperties"] = false;
    pixel_art["properties"]["colors"] =
        integer_property("Colors in the palette, the outline's included. Default 16.", 2, 64);
    pixel_art["properties"]["outline"] =
        property("boolean", "Outline each view in the palette's darkest color. Default true.");

    json::Value two_d = property(
        "object", "2D orthographic view settings for sprites (<name>.<view>.png) and prefab_2d "
                  "(<name>_2d.prefab.json, built from the first view).");
    two_d["additionalProperties"] = false;
    two_d["properties"]["views"] = std::move(views);
    two_d["properties"]["pixels_per_meter"] = std::move(ppm);
    two_d["properties"]["shading"] = std::move(shading);
    two_d["properties"]["pixel_art"] = std::move(pixel_art);
    return two_d;
}

Result<PropTwoDRequest> read_two_d_request(const json::Value* two_d, std::string& at) {
    PropTwoDRequest out;
    if (two_d == nullptr) {
        return out;
    }
    if (const json::Value* views = two_d->find("views"); views != nullptr) {
        out.views.clear();
        const json::Array& list = views->as_array();
        out.views.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string& name = list[i].as_string();
            const std::optional<PropView> parsed = parse_prop_view(name);
            if (!parsed) {
                at = "/two_d/views/" + std::to_string(i);
                return make_error(ErrorCode::InvalidArgument, "unknown prop view " + quoted(name));
            }
            if (std::ranges::find(out.views, *parsed) != out.views.end()) {
                at = "/two_d/views/" + std::to_string(i);
                return make_error(ErrorCode::InvalidArgument, quoted(name) + " is listed twice");
            }
            out.views.push_back(*parsed);
        }
    }
    if (const json::Value* ppm = two_d->find("pixels_per_meter"); ppm != nullptr) {
        out.pixels_per_meter = static_cast<float>(ppm->as_double());
    }
    if (const json::Value* shading = two_d->find("shading"); shading != nullptr) {
        out.flat = shading->as_string() == "flat";
    }
    if (const json::Value* art = two_d->find("pixel_art"); art != nullptr) {
        PropPixelArt settings;
        if (const json::Value* colors = art->find("colors"); colors != nullptr) {
            settings.colors = static_cast<int>(colors->as_int());
        }
        if (const json::Value* outline = art->find("outline"); outline != nullptr) {
            settings.outline = outline->as_bool();
        }
        out.pixel_art = settings;
    }
    return out;
}

Result<PropViewImage> draw_prop_view_placed(Session& host, const std::string& model_path,
                                            PropView view, float pixels_per_meter, bool flat,
                                            Vec4 background, const portrait::Files& extra_files) {
    if (!(pixels_per_meter > 0.0F) || !std::isfinite(pixels_per_meter)) {
        return make_error(ErrorCode::InvalidArgument,
                          "pixels_per_meter must be a positive finite number");
    }
    SessionOptions options = stage_options_seeing(host);
    for (const auto& [path, text] : extra_files) {
        options.files.insert_or_assign(path, text);
    }
    Session stage(host.components(), host.commands(), std::move(options));
    auto loaded = stage.assets().load<scene3d::Model>(model_path);
    if (!loaded) {
        return loaded.error();
    }
    const scene3d::Bounds box = scene3d::summarize(*loaded.value()).bounds;
    if (!valid_bounds(box)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(model_path) + " has degenerate bounds");
    }

    const CameraAngles angles = angles_for(view);
    const Vec2f yaw = cos_sin(angles.yaw);
    const Vec2f pitch = cos_sin(angles.pitch);
    const auto cy = static_cast<double>(yaw.x);
    const auto sy = static_cast<double>(yaw.y);
    const auto cp = static_cast<double>(pitch.x);
    const auto sp = static_cast<double>(pitch.y);
    const Vec3d right{cy, 0.0, -sy};
    const Vec3d up{-sp * sy, cp, -sp * cy};
    const Vec3d forward{cp * sy, sp, cp * cy};

    const auto min_x = static_cast<double>(box.min.x);
    const auto min_y = static_cast<double>(box.min.y);
    const auto min_z = static_cast<double>(box.min.z);
    const auto max_x = static_cast<double>(box.max.x);
    const auto max_y = static_cast<double>(box.max.y);
    const auto max_z = static_cast<double>(box.max.z);
    const std::array<Vec3d, 8> corners{Vec3d{min_x, min_y, min_z}, Vec3d{max_x, min_y, min_z},
                                       Vec3d{min_x, max_y, min_z}, Vec3d{max_x, max_y, min_z},
                                       Vec3d{min_x, min_y, max_z}, Vec3d{max_x, min_y, max_z},
                                       Vec3d{min_x, max_y, max_z}, Vec3d{max_x, max_y, max_z}};
    double u_min = dot3(corners[0], right);
    double u_max = u_min;
    double v_min = dot3(corners[0], up);
    double v_max = v_min;
    double d_min = dot3(corners[0], forward);
    double d_max = d_min;
    for (std::size_t i = 1; i < corners.size(); ++i) {
        const double u = dot3(corners[i], right);
        const double v = dot3(corners[i], up);
        const double d = dot3(corners[i], forward);
        u_min = std::min(u_min, u);
        u_max = std::max(u_max, u);
        v_min = std::min(v_min, v);
        v_max = std::max(v_max, v);
        d_min = std::min(d_min, d);
        d_max = std::max(d_max, d);
    }

    const auto ppm = static_cast<double>(pixels_per_meter);
    const double span_u = std::max(u_max - u_min, kMinSpan);
    const double span_v = std::max(v_max - v_min, kMinSpan);
    const double size_u = span_u * kViewPadding;
    const double size_v = span_v * kViewPadding;
    const int width = std::clamp(static_cast<int>(std::ceil(size_u * ppm)), kMinSize, kMaxSize);
    const int height = std::clamp(static_cast<int>(std::ceil(size_v * ppm)), kMinSize, kMaxSize);

    const Vec3d center =
        add3(add3(scale3(right, 0.5 * (u_min + u_max)), scale3(up, 0.5 * (v_min + v_max))),
             scale3(forward, 0.5 * (d_min + d_max)));
    const double depth = std::max(0.0, d_max - d_min);
    const double distance = std::max(10.0, (depth * 2.0) + 4.0);
    const Vec3d eye = add3(center, scale3(forward, distance));
    const double far_plane = std::max(100.0, distance * 4.0);
    const double light_scale = std::max(std::max(span_u, span_v), 1.0);

    if (background.w <= 0.0F) {
        canvas::Settings frame = canvas::settings(stage.world());
        frame.clear_color = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
        canvas::set_settings(stage.world(), frame);
    }
    if (auto made = create_entity(
            stage, "camera",
            json::Object{
                {"Camera3D", json::Object{{"current", true},
                                          {"projection", "orthogonal"},
                                          {"keep_aspect", "height"},
                                          {"size", static_cast<double>(height) / ppm},
                                          {"near", 0.05},
                                          {"far", far_plane}}},
                {"Transform3D",
                 json::Object{{"position", vec3_json(eye)},
                              {"rotation", json::Array{static_cast<double>(-angles.pitch),
                                                       static_cast<double>(angles.yaw), 0.0}}}}});
        !made) {
        return made.error();
    }
    if (auto lit =
            add_prop_lights(stage, center, right, up, forward, light_scale, flat, background);
        !lit) {
        return lit.error();
    }
    if (auto made = create_entity(stage, "subject",
                                  json::Object{{"Model3D", json::Object{{"mesh", model_path}}},
                                               {"Transform3D", json::Object{}}});
        !made) {
        return made.error();
    }

    canvas::CaptureOptions capture;
    capture.viewport = {static_cast<float>(width), static_cast<float>(height)};
    auto captured = canvas::capture(stage.world(), stage.assets(), capture);
    if (!captured) {
        return captured.error();
    }
    render::Image image = std::move(captured.value().image);
    if (flat) {
        const std::vector<canvas::Rgba> palette = canvas::palette_of(image, kFlatColors);
        if (!palette.empty()) {
            canvas::quantize(image, palette);
        }
    }

    const Vec3d ground{0.5 * (min_x + max_x), min_y, 0.5 * (min_z + max_z)};
    const Vec3d to_ground = sub3(ground, center);
    const double ground_x = (static_cast<double>(width) * 0.5) + (dot3(to_ground, right) * ppm);
    const double ground_y = (static_cast<double>(height) * 0.5) - (dot3(to_ground, up) * ppm);
    return PropViewImage{.image = std::move(image),
                         .ground_px = {static_cast<float>(ground_x), static_cast<float>(ground_y)}};
}

Result<render::Image> draw_prop_view(Session& host, const std::string& model_path, PropView view,
                                     float pixels_per_meter, bool flat, Vec4 background,
                                     const portrait::Files& extra_files) {
    auto drawn = draw_prop_view_placed(host, model_path, view, pixels_per_meter, flat, background,
                                       extra_files);
    if (!drawn) {
        return drawn.error();
    }
    return std::move(drawn.value().image);
}

void apply_prop_pixel_art(render::Image& image, const PropPixelArt& pixel_art) {
    const std::vector<canvas::Rgba> palette = canvas::palette_of(image, pixel_art.colors);
    if (palette.empty()) {
        return;
    }
    const canvas::Rgba ink = darkest_color(palette);
    canvas::quantize(image, palette);
    if (pixel_art.outline) {
        canvas::draw_outline(image, ink);
    }
}

Result<std::string> prop_prefab_2d(const Session& session, const std::string& texture_path,
                                   const PropViewImage& view_image, bool pixel_art,
                                   const std::string& file, const portrait::Files& extra_files) {
    const std::vector<std::vector<Vec2>> polygons = canvas::opaque_to_polygons(view_image.image);
    if (polygons.empty() || polygons.front().size() < 3) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(texture_path) + " has no opaque outline for a 2D collider");
    }

    world::World scratch(session.components());
    auto made = scratch.create("prop");
    if (!made) {
        return made.error();
    }
    auto& ecs = scratch.ecs();
    ecs.emplace<world::Transform2D>(made.value());

    world::Sprite2D sprite;
    sprite.texture = texture_path;
    sprite.centered = true;
    sprite.offset = {(static_cast<real_t>(view_image.image.width) * 0.5F) - view_image.ground_px.x,
                     (static_cast<real_t>(view_image.image.height) * 0.5F) -
                         view_image.ground_px.y};
    if (pixel_art) {
        sprite.filter = "nearest";
    }
    ecs.emplace<world::Sprite2D>(made.value(), std::move(sprite));
    ecs.emplace<world::StaticBody2D>(made.value());

    world::PolygonCollider2D collider;
    collider.polygon.reserve(polygons.front().size());
    for (const Vec2& p : polygons.front()) {
        collider.polygon.push_back(
            Vec2{p.x - view_image.ground_px.x, p.y - view_image.ground_px.y});
    }
    ecs.emplace<world::PolygonCollider2D>(made.value(), std::move(collider));

    const json::Value prefab = world::save_prefab(scratch, made.value());
    const world::FileReader base_reader = session.world().file_reader();
    const world::FileReader reader = [&extra_files, &base_reader](std::string_view path) {
        if (const auto found = extra_files.find(path); found != extra_files.end()) {
            return Result<std::string>(found->second);
        }
        return base_reader(path);
    };
    if (const auto errors = world::validate_prefab(session.components(), prefab, reader);
        !errors.empty()) {
        return make_error(ErrorCode::Unknown, file + " would not load: " + errors.front().path +
                                                  ": " + errors.front().message);
    }
    return json::write(prefab) + "\n";
}

namespace {

constexpr std::string_view kRecipeSuffix = ".model.json";
constexpr std::string_view kSheetSuffix = ".sheet.png";
constexpr std::string_view kDefaultPropOut = "props";
constexpr std::array<std::string_view, 5> kSheetViews{"title", "turnaround", "variants", "two_d",
                                                      "palette"};
constexpr Vec4 kClear{0.0F, 0.0F, 0.0F, 0.0F};
constexpr Vec4 kDarkInk{0.14F, 0.15F, 0.17F, 1.0F};
constexpr Vec4 kLightInk{0.9F, 0.9F, 0.92F, 1.0F};

constexpr int kTitleBandShare = 7;
constexpr int kTurnaroundBandShare = 34;
constexpr int kVariantsBandShare = 24;
constexpr int kTwoDBandShare = 22;
constexpr int kPaletteBandShare = 13;

constexpr float kTurnaroundFovDeg = 30.0F;
constexpr float kDistanceMargin = 1.15F;

struct SheetRefine {
    const ImageRefineConfig* config = nullptr;
    ImageRefineStats* stats = nullptr;
    std::string fallback_prompt;
    std::uint64_t seed = 0;
};

Result<render::Image> maybe_refine_tile(Session& session, render::Image image,
                                        std::string_view label, SheetRefine* refine) {
    if (refine == nullptr || refine->config == nullptr || refine->stats == nullptr) {
        return image;
    }
    const std::uint64_t seed = refine->seed;
    refine->seed += 16;
    return refine_rendered_image(session, image, *refine->config, refine->fallback_prompt, label,
                                 seed, *refine->stats);
}

struct PaletteRule {
    std::vector<std::array<int, 3>> colors;
    int tolerance = 0;
};

struct PropPaletteEntry {
    Vec4 color;
    std::string hex;
    bool in_palette = true;
};

bool link_covers_path(std::string_view link, std::string_view path) {
    return path.starts_with(link) && (path.size() == link.size() || path[link.size()] == '/');
}

int round_int(float value) {
    return static_cast<int>(std::lround(value));
}

std::array<int, 3> color_bytes(Vec4 color) {
    return {std::clamp(round_int(color.x * 255.0F), 0, 255),
            std::clamp(round_int(color.y * 255.0F), 0, 255),
            std::clamp(round_int(color.z * 255.0F), 0, 255)};
}

std::string hex_rgb(Vec4 color) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    const std::array<int, 3> rgb = color_bytes(color);
    std::string out = "#";
    for (const int byte : rgb) {
        out += kDigits[static_cast<std::size_t>(byte / 16)];
        out += kDigits[static_cast<std::size_t>(byte % 16)];
    }
    return out;
}

std::vector<PaletteRule> load_covering_palettes(Session& session, std::string_view recipe_path) {
    std::vector<PaletteRule> out;
    auto loaded = storyboard::load(
        [&session](std::string_view file) { return session.read_project_file(file); });
    if (!loaded) {
        return out;
    }
    for (const auto& [id, entry] : loaded.value().entries) {
        if (!std::string_view(id).starts_with("palette/")) {
            continue;
        }
        const json::Value* links = entry.find("links");
        if (links == nullptr || !links->is_array() ||
            std::ranges::none_of(links->as_array(), [&](const json::Value& link) {
                return link.is_string() && link_covers_path(link.as_string(), recipe_path);
            })) {
            continue;
        }
        PaletteRule rule;
        if (const json::Value* colors = entry.find("colors");
            colors != nullptr && colors->is_object()) {
            for (const auto& [name, color] : colors->as_object()) {
                if (const auto rgb = hex_color(color)) {
                    rule.colors.push_back(*rgb);
                }
            }
        }
        if (const json::Value* tolerance = entry.find("tolerance");
            tolerance != nullptr && tolerance->is_int()) {
            rule.tolerance = static_cast<int>(tolerance->as_int());
        }
        if (!rule.colors.empty()) {
            out.push_back(std::move(rule));
        }
    }
    return out;
}

bool color_allowed(const std::vector<PaletteRule>& rules, Vec4 color) {
    if (rules.empty()) {
        return true;
    }
    const std::array<int, 3> rgb = color_bytes(color);
    return std::ranges::any_of(rules, [&](const PaletteRule& rule) {
        return std::ranges::any_of(rule.colors, [&](const std::array<int, 3>& allowed) {
            return std::abs(allowed[0] - rgb[0]) <= rule.tolerance &&
                   std::abs(allowed[1] - rgb[1]) <= rule.tolerance &&
                   std::abs(allowed[2] - rgb[2]) <= rule.tolerance;
        });
    });
}

std::vector<PropPaletteEntry> collect_palette(const scene3d::Model& model,
                                              const std::vector<PaletteRule>& rules) {
    std::vector<PropPaletteEntry> out;
    std::set<std::string> seen;
    for (const scene3d::ModelMaterial& material : model.materials) {
        const Vec4 color = material.standard.albedo_color;
        std::string hex = hex_rgb(color);
        if (seen.insert(hex).second) {
            out.push_back(
                {.color = color, .hex = std::move(hex), .in_palette = color_allowed(rules, color)});
        }
    }
    return out;
}

std::string sheet_recipe_stem(std::string_view path) {
    if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    if (path.ends_with(kRecipeSuffix) && path.size() > kRecipeSuffix.size()) {
        path.remove_suffix(kRecipeSuffix.size());
    }
    return std::string(path);
}

std::string sheet_recipe_folder(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    if (slash == std::string_view::npos || slash == 0) {
        return std::string(kDefaultPropOut);
    }
    return std::string(path.substr(0, slash));
}

int measure_stamp_height(Session& session, float size, Vec4 ink) {
    sheet::Canvas probe(1, 1, kClear);
    auto drawn = probe.text(session, "Ag", 0, 0, size, ink);
    return drawn ? drawn.value().height : round_int(std::ceil(size * 1.5F));
}

bool view_requested(const std::vector<std::string>& views, std::string_view name) {
    return std::ranges::find(views, name) != views.end();
}

json::Value sheet_file_entry(const std::string& path, const std::string& bytes) {
    json::Value entry;
    entry["path"] = path;
    entry["bytes"] = static_cast<std::int64_t>(bytes.size());
    entry["hash"] = sha256_hex(bytes).substr(0, 12);
    return entry;
}

Result<render::Image> draw_prop_perspective(Session& host, const std::string& model_path,
                                            float yaw_deg, float pitch_deg, int width, int height) {
    const int safe_w = std::clamp(width, kMinSize, kMaxSize);
    const int safe_h = std::clamp(height, kMinSize, kMaxSize);
    SessionOptions options = stage_options_seeing(host);
    Session stage(host.components(), host.commands(), std::move(options));
    auto loaded = stage.assets().load<scene3d::Model>(model_path);
    if (!loaded) {
        return loaded.error();
    }
    const scene3d::Bounds box = scene3d::summarize(*loaded.value()).bounds;
    if (!valid_bounds(box)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(model_path) + " has degenerate bounds");
    }

    const auto min_x = static_cast<double>(box.min.x);
    const auto min_y = static_cast<double>(box.min.y);
    const auto min_z = static_cast<double>(box.min.z);
    const auto max_x = static_cast<double>(box.max.x);
    const auto max_y = static_cast<double>(box.max.y);
    const auto max_z = static_cast<double>(box.max.z);
    const Vec3d center{0.5 * (min_x + max_x), 0.5 * (min_y + max_y), 0.5 * (min_z + max_z)};
    const double hx = 0.5 * (max_x - min_x);
    const double hy = 0.5 * (max_y - min_y);
    const double hz = 0.5 * (max_z - min_z);
    const double radius = std::max(std::sqrt((hx * hx) + (hy * hy) + (hz * hz)), 0.05);

    constexpr float kDeg = kPi / 180.0F;
    const float yaw_rad = yaw_deg * kDeg;
    const float pitch_rad = pitch_deg * kDeg;
    const Vec2f yaw_cs = cos_sin(yaw_rad);
    const Vec2f pitch_cs = cos_sin(pitch_rad);
    const auto cy = static_cast<double>(yaw_cs.x);
    const auto sy = static_cast<double>(yaw_cs.y);
    const auto cp = static_cast<double>(pitch_cs.x);
    const auto sp = static_cast<double>(pitch_cs.y);
    const Vec3d right{cy, 0.0, -sy};
    const Vec3d up{-sp * sy, cp, -sp * cy};
    const Vec3d forward{cp * sy, sp, cp * cy};

    const float aspect = static_cast<float>(safe_w) / static_cast<float>(safe_h);
    const float sin_half_fov = cos_sin(kTurnaroundFovDeg * 0.5F * kDeg).y;
    const double fit_sin = static_cast<double>(sin_half_fov * std::min(1.0F, aspect));
    const double distance = (radius / fit_sin) * static_cast<double>(kDistanceMargin);
    const Vec3d eye = add3(center, scale3(forward, distance));
    const double near_plane = std::max(0.01, distance - (radius * 2.0));
    const double far_plane = std::max(100.0, distance + (radius * 4.0));
    const double light_scale = std::max(radius * 2.0, 1.0);

    canvas::Settings frame = canvas::settings(stage.world());
    frame.clear_color = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
    canvas::set_settings(stage.world(), frame);

    if (auto made = create_entity(
            stage, "camera",
            json::Object{
                {"Camera3D", json::Object{{"current", true},
                                          {"projection", "perspective"},
                                          {"fov", static_cast<double>(kTurnaroundFovDeg)},
                                          {"near", near_plane},
                                          {"far", far_plane}}},
                {"Transform3D",
                 json::Object{{"position", vec3_json(eye)},
                              {"rotation", json::Array{static_cast<double>(-pitch_rad),
                                                       static_cast<double>(yaw_rad), 0.0}}}}});
        !made) {
        return made.error();
    }
    if (auto lit = add_prop_lights(stage, center, right, up, forward, light_scale, false, kClear);
        !lit) {
        return lit.error();
    }
    if (auto made = create_entity(stage, "subject",
                                  json::Object{{"Model3D", json::Object{{"mesh", model_path}}},
                                               {"Transform3D", json::Object{}}});
        !made) {
        return made.error();
    }

    canvas::CaptureOptions capture;
    capture.viewport = {static_cast<float>(safe_w), static_cast<float>(safe_h)};
    auto captured = canvas::capture(stage.world(), stage.assets(), capture);
    if (!captured) {
        return captured.error();
    }
    return std::move(captured.value().image);
}

Result<void> draw_tile_label(sheet::Canvas& canvas, Session& session, std::string_view label,
                             sheet::Rect tile, float size, Vec4 ink) {
    const int label_h = measure_stamp_height(session, size, ink);
    auto drawn = canvas.text(session, label, tile.x + 2,
                             tile.y + std::max(tile.height - label_h, 0), size, ink);
    if (!drawn) {
        return drawn.error();
    }
    return {};
}

Result<void> draw_prop_title_row(sheet::Canvas& canvas, Session& session, std::string_view name,
                                 const json::Value& doc, const scene3d::ModelSummary& summary,
                                 sheet::Rect row, Vec4 ink) {
    const float big = std::clamp(static_cast<float>(row.height) * 0.55F, 10.0F, 96.0F);
    const float small = std::max(big * 0.55F, 9.0F);
    auto title = canvas.text(session, name, row.x, row.y, big, ink);
    if (!title) {
        return title.error();
    }
    std::string details;
    if (const json::Value* prop = doc.find("prop"); prop != nullptr && prop->is_object()) {
        if (const json::Value* kind = prop->find("kind"); kind != nullptr && kind->is_string()) {
            details += kind->as_string();
        }
        if (const json::Value* seed = prop->find("seed"); seed != nullptr && seed->is_int()) {
            details += (details.empty() ? "" : "  /  ") + std::string("seed ") +
                       std::to_string(seed->as_int());
        }
    }
    const scene3d::Bounds& box = summary.bounds;
    const auto dx = static_cast<double>(box.max.x - box.min.x);
    const auto dy = static_cast<double>(box.max.y - box.min.y);
    const auto dz = static_cast<double>(box.max.z - box.min.z);
    details += (details.empty() ? "" : "  /  ") + number_text(dx) + " x " + number_text(dy) +
               " x " + number_text(dz) + " m";
    details += "  /  " + std::to_string(summary.triangles) + " tris";

    const int x = title.value().x + title.value().width + round_int(big * 0.4F);
    const int stamp = measure_stamp_height(session, small, ink);
    auto rest =
        canvas.text(session, details, x,
                    title.value().y + std::max(title.value().height - stamp, 0), small, ink);
    if (!rest) {
        return rest.error();
    }
    return {};
}

Result<void> draw_prop_turnaround_row(sheet::Canvas& canvas, Session& session,
                                      const std::string& recipe_path, sheet::Rect row, Vec4 ink,
                                      SheetRefine* refine) {
    struct Angle {
        std::string_view label;
        float yaw;
        float pitch;
    };
    constexpr std::array<Angle, 4> kAngles{{{"front", 0.0F, 0.0F},
                                            {"3/4", 35.0F, 15.0F},
                                            {"side", 90.0F, 0.0F},
                                            {"back", 180.0F, 0.0F}}};
    const int gap = std::max(row.width / 80, 4);
    const int tile_w = std::max((row.width - (gap * 3)) / 4, 1);
    const float label_size = std::clamp(static_cast<float>(row.height) / 22.0F, 9.0F, 20.0F);
    const int label_h = measure_stamp_height(session, label_size, ink);
    const int img_h = std::max(row.height - label_h - 4, kMinSize);
    for (std::size_t i = 0; i < kAngles.size(); ++i) {
        const sheet::Rect tile{row.x + (static_cast<int>(i) * (tile_w + gap)), row.y, tile_w,
                               row.height};
        auto image = draw_prop_perspective(session, recipe_path, kAngles[i].yaw, kAngles[i].pitch,
                                           tile_w, img_h);
        if (!image) {
            return image.error();
        }
        auto refined =
            maybe_refine_tile(session, std::move(image).value(), kAngles[i].label, refine);
        if (!refined) {
            return refined.error();
        }
        canvas.blit(refined.value(),
                    {tile.x, tile.y, tile_w, std::max(row.height - label_h - 2, 1)});
        if (auto labeled =
                draw_tile_label(canvas, session, kAngles[i].label, tile, label_size, ink);
            !labeled) {
            return labeled;
        }
    }
    return {};
}

Result<void> draw_prop_variants_row(sheet::Canvas& canvas, Session& session,
                                    const std::string& recipe_path,
                                    const std::vector<std::string>& forms, sheet::Rect row,
                                    Vec4 ink, SheetRefine* refine) {
    const int count = static_cast<int>(forms.size());
    if (count == 0) {
        return {};
    }
    const int gap = std::max(row.width / 80, 4);
    const int tile_w = std::max((row.width - (gap * (count - 1))) / count, 1);
    const float label_size = std::clamp(static_cast<float>(row.height) / 18.0F, 9.0F, 20.0F);
    const int label_h = measure_stamp_height(session, label_size, ink);
    const int img_h = std::max(row.height - label_h - 4, kMinSize);
    for (int i = 0; i < count; ++i) {
        const std::string& form = forms[static_cast<std::size_t>(i)];
        const sheet::Rect tile{row.x + (i * (tile_w + gap)), row.y, tile_w, row.height};
        std::string form_path = recipe_path;
        form_path += "::";
        form_path += form;
        auto image = draw_prop_perspective(session, form_path, 35.0F, 15.0F, tile_w, img_h);
        if (!image) {
            return image.error();
        }
        auto refined = maybe_refine_tile(session, std::move(image).value(), form, refine);
        if (!refined) {
            return refined.error();
        }
        canvas.blit(refined.value(),
                    {tile.x, tile.y, tile_w, std::max(row.height - label_h - 2, 1)});
        if (auto labeled = draw_tile_label(canvas, session, form, tile, label_size, ink);
            !labeled) {
            return labeled;
        }
    }
    return {};
}

Result<void> draw_prop_two_d_row(sheet::Canvas& canvas, Session& session,
                                 const std::string& recipe_path, const scene3d::Bounds& bounds,
                                 sheet::Rect row, Vec4 ink, SheetRefine* refine) {
    struct Entry {
        PropView view;
        std::string_view label;
    };
    constexpr std::array<Entry, 4> kViews{{{PropView::Side, "side"},
                                           {PropView::Top, "top"},
                                           {PropView::ThreeQuarter, "3/4"},
                                           {PropView::Isometric, "isometric"}}};
    const int gap = std::max(row.width / 80, 4);
    const int tile_w = std::max((row.width - (gap * 3)) / 4, 1);
    const float label_size = std::clamp(static_cast<float>(row.height) / 18.0F, 9.0F, 20.0F);
    const int label_h = measure_stamp_height(session, label_size, ink);
    const int img_h = std::max(row.height - label_h - 4, 1);
    const double max_dim = std::max({static_cast<double>(bounds.max.x - bounds.min.x),
                                     static_cast<double>(bounds.max.y - bounds.min.y),
                                     static_cast<double>(bounds.max.z - bounds.min.z), 0.05});
    const auto fit_ppm =
        static_cast<float>(static_cast<double>(std::min(tile_w, img_h)) / (max_dim * 1.15));
    const float ppm = std::clamp(fit_ppm, 32.0F, 256.0F);

    for (std::size_t i = 0; i < kViews.size(); ++i) {
        const sheet::Rect tile{row.x + (static_cast<int>(i) * (tile_w + gap)), row.y, tile_w,
                               row.height};
        auto image = draw_prop_view(session, recipe_path, kViews[i].view, ppm, false, kClear);
        if (!image) {
            return image.error();
        }
        auto refined =
            maybe_refine_tile(session, std::move(image).value(), kViews[i].label, refine);
        if (!refined) {
            return refined.error();
        }
        canvas.blit(refined.value(),
                    {tile.x, tile.y, tile_w, std::max(row.height - label_h - 2, 1)});
        if (auto labeled = draw_tile_label(canvas, session, kViews[i].label, tile, label_size, ink);
            !labeled) {
            return labeled;
        }
    }
    return {};
}

Result<void> draw_prop_palette_row(sheet::Canvas& canvas, Session& session,
                                   const std::vector<PropPaletteEntry>& palette, sheet::Rect row,
                                   Vec4 ink) {
    const float head_size = std::clamp(static_cast<float>(row.height) / 6.0F, 10.0F, 28.0F);
    auto head = canvas.text(session, "Palette", row.x, row.y, head_size, ink);
    if (!head) {
        return head.error();
    }
    if (palette.empty()) {
        return {};
    }
    std::vector<sheet::Swatch> swatches;
    swatches.reserve(palette.size());
    for (const PropPaletteEntry& entry : palette) {
        swatches.push_back({.color = entry.color, .in_palette = entry.in_palette});
    }
    const int used = head.value().height + 4;
    sheet::swatches(canvas, session, swatches,
                    {row.x, row.y + used, row.width, std::max(row.height - used, 0)});
    return {};
}

}

json::Value prop_sheet_params_schema() {
    json::Value views =
        property("array", "Rows to draw: title, turnaround, variants, two_d, palette. Default all, "
                          "in that order; variants is omitted when the recipe has none.");
    views["items"] =
        json::Object{{"type", "string"},
                     {"enum", json::Array{"title", "turnaround", "variants", "two_d", "palette"}}};
    views["minItems"] = 1;
    views["maxItems"] = 5;

    json::Value size = property("array", "[width, height] in pixels. Default [2048, 1536].");
    size["items"] = json::Object{{"type", "integer"}, {"minimum", 256}, {"maximum", 4096}};
    size["minItems"] = 2;
    size["maxItems"] = 2;

    json::Value background =
        property("array", "[r, g, b] or [r, g, b, a], 0 to 1. Default [0.95, 0.94, 0.91, 1].");
    background["items"] = json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
    background["minItems"] = 3;
    background["maxItems"] = 4;

    return params_schema(
        {{"recipe", text_property("A .model.json prop recipe file.")},
         {"name", text_property("Shown in the title and slugged for the output filename. Default "
                                "the recipe's file stem.")},
         {"out", text_property("The folder to write to. Default the recipe's folder, or props "
                               "when at project root.")},
         {"views", std::move(views)},
         {"size", std::move(size)},
         {"background", std::move(background)},
         {"ai", ai_schema(AiSchema::ImagesOnly)},
         {"library", json::Object{{"type", "boolean"},
                                  {"description",
                                   "Also keep supported generated files (.png, .glb, .model.json, "
                                   ".standard_material.json) in the asset library."}}}},
        {"recipe"});
}

Reply prop_sheet(Session& session, const json::Value& params) {
    const std::string& recipe_path = params.find("recipe")->as_string();
    if (!recipe_path.ends_with(kRecipeSuffix)) {
        return param_error(code::kInvalidParams, "/recipe",
                           quoted(recipe_path) + " isn't a .model.json file");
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
    ImageRefineStats ai_stats;

    auto recipe_text = session.read_project_file(recipe_path);
    if (!recipe_text) {
        return param_error(recipe_text.error(), "/recipe");
    }
    const std::optional<std::string>& maybe_text = recipe_text.value();
    if (!maybe_text) {
        return param_error(code::kNotFound, "/recipe", quoted(recipe_path) + " doesn't exist");
    }
    const std::string& recipe_source = *maybe_text;
    auto doc = json::parse(recipe_source);
    if (!doc) {
        return param_error(doc.error(), "/recipe");
    }

    const scene3d::ModelReader reader = character::project_reader(session);
    if (const auto problems = scene3d::check_model(recipe_source, recipe_path, reader);
        !problems.empty()) {
        return param_error(code::kInvalidParams, "/recipe",
                           quoted(recipe_path) + problems.front().path + ": " +
                               problems.front().message);
    }

    SessionOptions probe_options = stage_options_seeing(session);
    Session probe_stage(session.components(), session.commands(), std::move(probe_options));
    auto loaded = probe_stage.assets().load<scene3d::Model>(recipe_path);
    if (!loaded) {
        return param_error(loaded.error(), "/recipe");
    }
    const scene3d::ModelSummary summary = scene3d::summarize(*loaded.value());
    if (!valid_bounds(summary.bounds)) {
        return param_error(code::kInvalidParams, "/recipe",
                           quoted(recipe_path) + " has degenerate bounds");
    }

    std::string name = sheet_recipe_stem(recipe_path);
    if (const json::Value* given = params.find("name"); given != nullptr) {
        name = given->as_string();
    }
    const bool has_alnum = std::ranges::any_of(name, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
    });
    if (!has_alnum) {
        return param_error(code::kInvalidParams, "/name",
                           "a prop's name needs at least one letter or digit");
    }
    const std::string file_slug = character::slug(name);

    std::string folder = sheet_recipe_folder(recipe_path);
    if (const json::Value* given = params.find("out"); given != nullptr) {
        folder = given->as_string();
    }
    while (folder.ends_with('/')) {
        folder.pop_back();
    }
    const std::string file = (folder.empty() || folder == "." ? "" : folder + "/") + file_slug +
                             std::string(kSheetSuffix);
    if (auto full = session.resolve_path(file); !full) {
        return param_error(full.error(), "/out");
    }

    std::vector<std::string> requested = names_in(params.find("views"));
    if (params.find("views") == nullptr) {
        requested.assign(kSheetViews.begin(), kSheetViews.end());
    }
    for (std::size_t i = 0; i < requested.size(); ++i) {
        if (std::ranges::find(requested.begin(), requested.begin() + static_cast<std::ptrdiff_t>(i),
                              requested[i]) != requested.begin() + static_cast<std::ptrdiff_t>(i)) {
            return param_error(code::kInvalidParams, "/views/" + std::to_string(i),
                               quoted(requested[i]) + " is listed twice");
        }
    }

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

    const std::vector<std::string> forms = scene3d::recipe_forms(doc.value(), "variants");
    const std::vector<PaletteRule> rules = load_covering_palettes(session, recipe_path);
    const std::vector<PropPaletteEntry> palette = collect_palette(*loaded.value(), rules);

    struct Band {
        std::string_view name;
        int share;
    };
    std::vector<Band> bands;
    if (view_requested(requested, "title")) {
        bands.push_back({"title", kTitleBandShare});
    }
    if (view_requested(requested, "turnaround")) {
        bands.push_back({"turnaround", kTurnaroundBandShare});
    }
    if (view_requested(requested, "variants") && !forms.empty()) {
        bands.push_back({"variants", kVariantsBandShare});
    }
    if (view_requested(requested, "two_d")) {
        bands.push_back({"two_d", kTwoDBandShare});
    }
    if (view_requested(requested, "palette")) {
        bands.push_back({"palette", kPaletteBandShare});
    }

    const float luma = (background.x * 0.299F) + (background.y * 0.587F) + (background.z * 0.114F);
    const Vec4 ink = luma > 0.5F ? kDarkInk : kLightInk;
    sheet::Canvas canvas(width, height, background);

    SheetRefine refine;
    if (ai_images.value()) {
        refine.config = &*ai_images.value();
        refine.stats = &ai_stats;
        refine.fallback_prompt = name;
        if (const json::Value* prop = doc.value().find("prop");
            prop != nullptr && prop->is_object()) {
            if (const json::Value* brief = prop->find("brief");
                brief != nullptr && brief->is_string() && !brief->as_string().empty()) {
                refine.fallback_prompt = brief->as_string();
            }
            if (const json::Value* seed = prop->find("seed"); seed != nullptr && seed->is_int()) {
                refine.seed = static_cast<std::uint64_t>(seed->as_int());
            }
        }
    }
    SheetRefine* active_refine = ai_images.value() ? &refine : nullptr;

    int total = 0;
    for (const Band& band : bands) {
        total += band.share;
    }
    const int across = std::max(width / 64, 4);
    const int down = std::max(height / 96, 3);
    int y = 0;
    for (std::size_t i = 0; i < bands.size(); ++i) {
        const int band_height =
            i + 1 == bands.size() ? height - y : (height * bands[i].share) / total;
        const sheet::Rect row{across, y + down, std::max(width - (2 * across), 0),
                              std::max(band_height - (2 * down), 0)};
        y += band_height;
        if (row.width <= 0 || row.height <= 0) {
            continue;
        }
        Result<void> drawn;
        if (bands[i].name == "title") {
            drawn = draw_prop_title_row(canvas, session, name, doc.value(), summary, row, ink);
        } else if (bands[i].name == "turnaround") {
            drawn = draw_prop_turnaround_row(canvas, session, recipe_path, row, ink, active_refine);
        } else if (bands[i].name == "variants") {
            drawn = draw_prop_variants_row(canvas, session, recipe_path, forms, row, ink,
                                           active_refine);
        } else if (bands[i].name == "two_d") {
            drawn = draw_prop_two_d_row(canvas, session, recipe_path, summary.bounds, row, ink,
                                        active_refine);
        } else if (bands[i].name == "palette") {
            drawn = draw_prop_palette_row(canvas, session, palette, row, ink);
        }
        if (!drawn) {
            if (drawn.error().code == ErrorCode::NotFound) {
                return param_error(drawn.error(), "/recipe");
            }
            return Reply::failure(drawn.error());
        }
    }

    auto png = render::encode_png(canvas.image());
    if (!png) {
        return Reply::failure(png.error());
    }
    std::string png_bytes;
    if (track_library) {
        png_bytes = png.value();
    }
    json::Value written = sheet_file_entry(file, png.value());
    if (auto staged = stage_with_undo(session, file, std::move(png).value()); !staged) {
        return Reply::failure(staged.error());
    }
    if (track_library) {
        std::string description = name;
        std::string primary = "prop";
        if (const json::Value* prop = doc.value().find("prop");
            prop != nullptr && prop->is_object()) {
            if (const json::Value* brief = prop->find("brief");
                brief != nullptr && brief->is_string() && !brief->as_string().empty()) {
                description = brief->as_string();
            }
            if (const json::Value* kind = prop->find("kind");
                kind != nullptr && kind->is_string() && !kind->as_string().empty()) {
                primary = kind->as_string();
            }
        }
        const std::array<std::string, 2> tags{primary, "sheet"};
        auto kept = generators()->keep_file(session, file, png_bytes, description, tags);
        if (!kept) {
            return Reply::failure(kept.error());
        }
        if (!kept.value().empty()) {
            written["asset"] = std::move(kept).value();
        }
    }

    json::Array rows;
    for (const Band& band : bands) {
        rows.emplace_back(std::string(band.name));
    }
    json::Array colors;
    for (const PropPaletteEntry& entry : palette) {
        json::Value item;
        item["hex"] = entry.hex;
        item["in_palette"] = entry.in_palette;
        colors.push_back(std::move(item));
    }

    json::Value result;
    result["sheet"] = file;
    result["width"] = width;
    result["height"] = height;
    result["rows"] = std::move(rows);
    result["palette"] = std::move(colors);
    result["files"] = json::Array{std::move(written)};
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
