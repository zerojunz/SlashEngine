#include "prop_views.hpp"

#include "stage.hpp"

#include "slash/canvas/bitmap.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/schema.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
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

Result<std::string> prop_prefab_2d(const Session& session, const std::string& slug_name,
                                   const std::string& texture_path, const PropViewImage& view_image,
                                   bool pixel_art, const std::string& file,
                                   const portrait::Files& extra_files) {
    const std::vector<std::vector<Vec2>> polygons = canvas::opaque_to_polygons(view_image.image);
    if (polygons.empty() || polygons.front().size() < 3) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(texture_path) + " has no opaque outline for a 2D collider");
    }

    world::World scratch(session.components());
    auto made = scratch.create(slug_name);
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

}
