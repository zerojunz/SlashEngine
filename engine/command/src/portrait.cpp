#include "portrait.hpp"

#include "stage.hpp"

#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <vector>

namespace slash::command::portrait {
namespace {

json::Value vec3(Vec3 v) {
    return json::Array{static_cast<double>(v.x), static_cast<double>(v.y),
                       static_cast<double>(v.z)};
}

json::Value color_of(Vec4 c) {
    return json::Array{static_cast<double>(c.x), static_cast<double>(c.y), static_cast<double>(c.z),
                       static_cast<double>(c.w)};
}

json::Value expressions_of(const std::vector<std::pair<std::string, float>>& expressions) {
    json::Value out = json::Object{};
    for (const auto& [shape, weight] : expressions) {
        out[shape] = static_cast<double>(weight);
    }
    return out;
}

// Euler angles (YXZ, radians) that turn a camera or light at from to look at to.
Vec3 looking(Vec3 from, Vec3 to) {
    const Vec3f d = to_float(to - from);
    const float across = std::sqrt((d.x * d.x) + (d.z * d.z));
    return {slash::atan2(d.y, across), slash::atan2(-d.x, -d.z), 0.0F};
}

Result<void> create(Session& stage, std::string_view id, json::Value components) {
    json::Value params;
    params["id"] = id;
    params["components"] = std::move(components);
    return called(stage.call("entity.create", params), "making the portrait's stage");
}

// The recipe's measures, read as the stage's assets read files, so a recipe the host staged (in
// SessionOptions::files) is found.
Result<world::CharacterMeasures> measures_of(Session& stage, const std::string& recipe) {
    const world::FileReader read = [&stage](std::string_view path) -> Result<std::string> {
        auto text = stage.assets().read(path, "character");
        if (!text) {
            return make_error(text.error().code,
                              "can't read " + quoted(path) + ": " + text.error().message);
        }
        return text;
    };
    auto text = read(recipe);
    if (!text) {
        return text.error();
    }
    auto doc = json::parse(text.value());
    if (!doc) {
        return doc.error();
    }
    auto parsed = world::parse_character(doc.value(), read);
    if (!parsed) {
        return parsed.error();
    }
    return world::character_measures(parsed.value());
}

// How far from the vertical axis the character's model reaches in any direction (zero when it
// can't be loaded), so that a body fits a frame whatever way it is turned.
float body_radius(Session& stage, const std::string& recipe) {
    auto loaded = stage.assets().load<scene3d::Model>(recipe);
    if (!loaded) {
        return 0.0F;
    }
    const scene3d::Bounds box = scene3d::bounds(*loaded.value());
    const float across_x = std::max(std::abs(box.min.x), std::abs(box.max.x));
    const float across_z = std::max(std::abs(box.min.z), std::abs(box.max.z));
    return std::sqrt((across_x * across_x) + (across_z * across_z));
}

// Where a stage's lights shine from and toward.
struct Lighting {
    Vec3 center;
    Vec3 key_from;
    Vec3 fill_from;
};

// A whole body's lights for a camera turned by `round` (the turn's cosine and sine): the key from
// the camera's side and above, the fill from the other side.
Lighting body_lighting(real_t height, Vec2f round) {
    const Vec3 c{0.0F, height * 0.5F, 0.0F};
    // Sun lights shine by their direction alone. A whole body takes its key light from further
    // round toward the camera's side than a head does (the turn's whole share, not 0.6 of it), so
    // a turned figure stays lit down its front.
    const real_t scale = height * 0.5F;
    return {.center = c,
            .key_from = {c.x + (round.y * scale) + (0.5F * scale), c.y + (0.7F * scale),
                         c.z + (round.x * scale) + (0.4F * scale)},
            .fill_from = {c.x - (0.7F * scale), c.y + (0.1F * scale), c.z + (0.5F * scale)}};
}

// The stage's key and fill lights and its environment, over the background's color.
Result<void> add_lights(Session& stage, const Lighting& lights, Vec4 background) {
    const Vec3 c = lights.center;
    if (auto made =
            create(stage, "key",
                   json::Object{{"SunLight3D", json::Object{{"light_energy", 1.1}}},
                                {"Transform3D",
                                 json::Object{{"rotation", vec3(looking(lights.key_from, c))}}}});
        !made) {
        return made;
    }
    if (auto made =
            create(stage, "fill",
                   json::Object{{"SunLight3D", json::Object{{"light_energy", 0.35}}},
                                {"Transform3D",
                                 json::Object{{"rotation", vec3(looking(lights.fill_from, c))}}}});
        !made) {
        return made;
    }
    return create(
        stage, "environment",
        json::Object{{"Environment3D",
                      json::Object{{"background_mode", "color"},
                                   {"background_color", color_of(background)},
                                   {"ambient_light_source", "color"},
                                   {"ambient_light_color", json::Array{0.35, 0.35, 0.38, 1.0}}}}});
}

// The margin a body's reach is fitted with, which perspective needs: what is nearer the camera
// looks bigger.
constexpr float kReachMargin = 1.08F;
// The tangent of half the 30 degree lens.
constexpr float kHalfLens = 0.2679F;

} // namespace

Result<void> stage_3d(Session& stage, const View3D& view, Vec2 viewport) {
    auto measures = measures_of(stage, view.recipe);
    if (!measures) {
        return measures.error();
    }
    const float turn = view.turn;
    const Vec2f round = cos_sin(turn);
    // A 30 degree lens. A head and neck fill about four fifths of the frame; a body its whole
    // height less 6% of it at each end.
    Vec3 c{};
    real_t reach = 0;
    Vec3 target{};
    Vec3 eye{};
    if (view.framing == Framing::Head) {
        const world::HeadShape head = world::character_head(measures.value());
        c = head.center;
        const Vec3 r = head.radii;
        reach = (r.y * 1.55F) / kHalfLens;
        target = {c.x, c.y - (r.y * 0.12F), c.z};
        eye = {c.x + (round.y * reach), c.y + (r.y * 0.1F), c.z + (round.x * reach)};
    } else {
        const real_t height = measures.value().top;
        c = {0.0F, height * 0.5F, 0.0F};
        reach = (height * 0.5F * kBodyView) / kHalfLens;
        // A frame narrower than the model's reach (a cape or a sword turned to the camera's
        // side) backs the camera off until the reach fits, with a margin.
        if (viewport.x > 0.0F && viewport.y > 0.0F) {
            const float aspect = viewport.x / viewport.y;
            reach = std::max<real_t>(reach, (body_radius(stage, view.recipe) * kReachMargin) /
                                                (kHalfLens * aspect));
        }
        target = c;
        eye = {c.x + (round.y * reach), c.y, c.z + (round.x * reach)};
    }
    Lighting lights{
        .center = c,
        .key_from = {c.x + (round.y * 0.6F) + 0.5F, c.y + 0.7F, c.z + (round.x * 0.6F) + 0.4F},
        .fill_from = {c.x - 0.7F, c.y + 0.1F, c.z + 0.5F}};
    if (view.framing == Framing::Body) {
        lights = body_lighting(measures.value().top, round);
    }
    if (auto made = create(
            stage, "camera",
            json::Object{{"Camera3D", json::Object{{"current", true}, {"fov", 30.0}}},
                         {"Transform3D", json::Object{{"position", vec3(eye)},
                                                      {"rotation", vec3(looking(eye, target))}}}});
        !made) {
        return made;
    }
    if (auto lit = add_lights(stage, lights, view.background); !lit) {
        return lit;
    }
    json::Value mesh = json::Object{{"mesh", view.recipe}};
    if (!view.expressions.empty()) {
        mesh["blend_shapes"] = expressions_of(view.expressions);
    }
    return create(stage, "subject",
                  json::Object{{"Model3D", std::move(mesh)}, {"Transform3D", json::Object{}}});
}

Result<void> stage_sprite_3d(Session& stage, const SpriteView3D& view, Vec2 viewport) {
    auto measures = measures_of(stage, view.recipe);
    if (!measures) {
        return measures.error();
    }
    if (!(view.pixels_per_meter > 0.0F) || !(viewport.y > 0.0F)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a sprite is drawn at more than 0 pixels a meter, in a frame of some "
                          "height");
    }
    const real_t height = measures.value().top;
    const Vec3 c{0.0F, height * 0.5F, 0.0F};
    const Vec2f round = cos_sin(view.turn);
    const Vec2f down = cos_sin(view.pitch);
    // An orthographic camera sees as much at any distance: this one stands well clear of the
    // figure and what it holds, looking at the middle of its height.
    constexpr real_t kDistance = 10.0F;
    const Vec3 eye{c.x + (down.x * round.y * kDistance), c.y + (down.y * kDistance),
                   c.z + (down.x * round.x * kDistance)};
    if (auto made = create(
            stage, "camera",
            json::Object{
                {"Camera3D",
                 json::Object{{"current", true},
                              {"projection", "orthogonal"},
                              {"keep_aspect", "height"},
                              {"size", static_cast<double>(viewport.y / view.pixels_per_meter)}}},
                {"Transform3D",
                 json::Object{{"position", vec3(eye)},
                              {"rotation", json::Array{static_cast<double>(-view.pitch),
                                                       static_cast<double>(view.turn), 0.0}}}}});
        !made) {
        return made;
    }
    if (auto lit = add_lights(stage, body_lighting(height, round), view.background); !lit) {
        return lit;
    }
    return create(stage, "subject",
                  json::Object{{"Model3D", json::Object{{"mesh", view.recipe}}},
                               {"Transform3D", json::Object{}}});
}

float body_aspect(const Session& host, const std::string& recipe, const Files& files) {
    SessionOptions options = stage_options_with_network(host);
    for (const auto& [path, text] : files) {
        options.files[path] = text;
    }
    Session session(host.components(), host.commands(), options);
    auto measures = measures_of(session, recipe);
    if (!measures || measures.value().top <= 0.0F) {
        return 0.0F;
    }
    // The body view shows kBodyView times the height, half of it either side of the middle.
    return (body_radius(session, recipe) * kReachMargin) /
           (measures.value().top * kBodyView * 0.5F);
}

Result<void> stage_2d(Session& stage, const std::string& recipe, float pixels_per_meter, bool flip,
                      const std::vector<std::pair<std::string, float>>& expressions,
                      Vec4 background, Vec2 viewport, Vec2 focus) {
    if (background.w > 0.0F) {
        render::Image white;
        white.width = 4;
        white.height = 4;
        white.pixels.assign(std::size_t{4} * 4 * 4, 255);
        auto texture =
            procedural::make_texture(stage.world(), "portrait_background", std::move(white));
        if (!texture) {
            return texture.error();
        }
        if (auto made = create(
                stage, "background",
                json::Object{
                    {"Sprite2D", json::Object{{"texture", texture.value()},
                                              {"centered", false},
                                              {"sort_order", -100},
                                              {"tint", color_of(background)}}},
                    {"Transform2D",
                     json::Object{{"scale", json::Array{static_cast<double>(viewport.x) / 4.0,
                                                        static_cast<double>(viewport.y) / 4.0}}}}});
            !made) {
            return made;
        }
    } else {
        // Nothing behind the cut-out: the frame is cleared to nothing.
        canvas::Settings frame = canvas::settings(stage.world());
        frame.clear_color = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
        canvas::set_settings(stage.world(), frame);
    }
    const real_t ppm = pixels_per_meter;
    const real_t across = flip ? focus.x * ppm : -focus.x * ppm;
    json::Value place;
    place["recipe"] = recipe;
    place["id"] = "subject";
    place["at"] = json::Array{static_cast<double>((viewport.x * 0.5F) + across),
                              static_cast<double>((viewport.y * 0.5F) + (focus.y * ppm))};
    place["pixels_per_meter"] = static_cast<double>(ppm);
    if (flip) {
        place["flip_h"] = true;
    }
    if (auto placed = called(stage.call("character.place", place), "placing the cut-out");
        !placed) {
        return placed;
    }
    if (!expressions.empty()) {
        json::Value set;
        set["id"] = "subject";
        set["components"]["Character2D"]["expressions"] = expressions_of(expressions);
        if (auto done = called(stage.call("component.set", set), "setting its expressions");
            !done) {
            return done;
        }
    }
    json::Value step;
    step["ticks"] = 1;
    return called(stage.call("step", step), "stepping the cut-out");
}

Result<render::Image> draw(Session& host, const std::string& recipe_path,
                           std::optional<std::string> recipe_text,
                           const std::function<Result<void>(Session&)>& stage, Vec2 viewport) {
    Files files;
    if (recipe_text) {
        files[recipe_path] = std::move(*recipe_text);
    }
    return draw(host, files, stage, viewport);
}

Result<render::Image> draw(Session& host, const Files& files,
                           const std::function<Result<void>(Session&)>& stage, Vec2 viewport) {
    SessionOptions options = stage_options_with_network(host);
    for (const auto& [path, text] : files) {
        options.files[path] = text;
    }
    Session session(host.components(), host.commands(), options);
    if (auto built = stage(session); !built) {
        return built.error();
    }
    canvas::CaptureOptions capture;
    capture.viewport = viewport;
    auto captured = canvas::capture(session.world(), session.assets(), capture);
    if (!captured) {
        return captured.error();
    }
    return std::move(captured.value().image);
}

Result<void> draw_frames(Session& host, const Files& files, const FrameRun& run, Vec2 viewport) {
    SessionOptions options = stage_options_with_network(host);
    for (const auto& [path, text] : files) {
        options.files[path] = text;
    }
    Session session(host.components(), host.commands(), options);
    if (auto built = run.stage(session); !built) {
        return built;
    }
    canvas::CaptureOptions capture;
    capture.viewport = viewport;
    for (int g = 0; g < run.groups; ++g) {
        if (auto started = run.start_group(session, g); !started) {
            return started;
        }
        std::vector<render::Image> frames;
        frames.reserve(static_cast<std::size_t>(std::max(run.count, 0)));
        for (int i = 0; i < run.count; ++i) {
            if (auto posed = run.pose(session, i); !posed) {
                return posed;
            }
            auto captured = canvas::capture(session.world(), session.assets(), capture);
            if (!captured) {
                return captured.error();
            }
            frames.push_back(std::move(captured.value().image));
        }
        if (auto taken = run.take(g, frames); !taken) {
            return taken;
        }
    }
    return {};
}

} // namespace slash::command::portrait
