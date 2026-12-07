// grains.place, grains.state, grains.check and grains.preview, over .grains.json recipes
// (slash/world/grains.hpp): put a body of grains in a scene, read what its grains are doing, and
// check recipes by dropping a block of them on a stage of their own.
#include "slash/world/grains.hpp"

#include "procedural.hpp"

#include "slash/canvas/canvas.hpp"
#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::command {

namespace {

constexpr double kTick = 1.0 / 60.0;

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value point_property(std::string_view description) {
    json::Value schema = property("array", description);
    schema["items"]["type"] = "number";
    schema["minItems"] = 2;
    schema["maxItems"] = 3;
    return schema;
}

Reply param_error(int error_code, std::string_view path, const std::string& message) {
    json::Value data;
    data["path"] = path;
    return Reply::failure(error_code, std::string(path) + ": " + message, std::move(data));
}

std::string quoted(std::string_view name) {
    return "\"" + std::string(name) + "\"";
}

Reply unknown_id(const world::World& world, std::string_view id, const std::string& path) {
    std::string message = "no entity has the id " + quoted(id);
    if (const std::string_view hint = closest_match(id, world.ids()); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return param_error(code::kInvalidParams, path, message);
}

double rounded(double v) {
    return std::round(v * 1000.0) / 1000.0;
}

json::Value vector_value(Vec3f v, bool flat) {
    json::Array out{rounded(v.x), rounded(v.y)};
    if (!flat) {
        out.emplace_back(rounded(v.z));
    }
    return out;
}

// The file's name without its folder and suffix: "debris/sand.grains.json" is "sand".
std::string stem_of(std::string_view path) {
    if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    if (path.ends_with(world::kGrainsSuffix)) {
        path.remove_suffix(world::kGrainsSuffix.size());
    }
    std::string out;
    for (const char c : path) {
        const bool word =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        out.push_back(word ? c : '_');
    }
    return out.empty() ? "grains" : out;
}

std::string free_id(const world::World& world, const std::string& name) {
    if (world.find(name) == entt::null) {
        return name;
    }
    for (int n = 2;; ++n) {
        std::string id = name + "_" + std::to_string(n);
        if (world.find(id) == entt::null) {
            return id;
        }
    }
}

Result<std::shared_ptr<const world::GrainsRecipe>>
recipe_at(Session& session, const std::string& path, const json::Value& overrides = {}) {
    if (!world::is_grains_path(path)) {
        return make_error(ErrorCode::InvalidArgument, quoted(path) + " is not a .grains.json file");
    }
    auto text = session.read_project_file(path);
    if (!text) {
        return text.error();
    }
    if (!text.value()) {
        return make_error(ErrorCode::NotFound, quoted(path) + " doesn't exist");
    }
    return world::load_grains(session.world(), path, overrides);
}

// Reads [x, y] or [x, y, z] at a param into out, or returns the reply to fail with.
std::optional<Reply> read_point(const json::Value* given, bool flat, const std::string& path,
                                Vec3& out) {
    if (given == nullptr) {
        return std::nullopt;
    }
    const json::Array& a = given->as_array();
    if (a.size() != (flat ? 2U : 3U)) {
        return param_error(code::kInvalidParams, path,
                           flat ? "2d grains take [x, y] pixels"
                                : "3d grains take [x, y, z] meters");
    }
    out = {static_cast<real_t>(a[0].as_double()), static_cast<real_t>(a[1].as_double()),
           flat ? 0.0F : static_cast<real_t>(a[2].as_double())};
    return std::nullopt;
}

// ---- grains.place ----

Reply grains_place(Session& session, const json::Value& params) {
    world::World& world = session.world();
    auto& ecs = world.ecs();
    const std::string& path = params.find("recipe")->as_string();
    json::Value overrides;
    if (const json::Value* given = params.find("overrides"); given != nullptr) {
        overrides = *given;
    }
    auto loaded = recipe_at(session, path, overrides);
    if (!loaded) {
        return param_error(code::kInvalidParams, "/recipe", loaded.error().message);
    }
    const world::GrainsRecipe& recipe = *loaded.value();
    const bool flat = recipe.flat;
    std::string shape = params.find("shape") != nullptr ? params.find("shape")->as_string() : "";
    const json::Value* model = params.find("model");
    const json::Value* polygon = params.find("polygon");
    if (shape.empty() && model != nullptr) {
        shape = "model";
    } else if (shape.empty() && polygon != nullptr) {
        shape = "polygon";
    } else if (shape.empty()) {
        shape = "box";
    }
    if (shape == "model" && (flat || model == nullptr)) {
        return param_error(code::kInvalidParams, "/shape",
                           flat ? "2d grains fill a polygon, not a model"
                                : "shape model needs the model to fill");
    }
    if (shape == "polygon" && (!flat || polygon == nullptr)) {
        return param_error(code::kInvalidParams, "/shape",
                           !flat ? "3d grains fill a model, not a polygon"
                                 : "shape polygon needs the polygon to fill");
    }
    Vec3 at;
    Vec3 fill;
    Vec3 bounds;
    Vec3 velocity;
    for (const auto& [name, out] :
         {std::pair<const char*, Vec3*>{"at", &at}, std::pair<const char*, Vec3*>{"fill", &fill},
          std::pair<const char*, Vec3*>{"bounds", &bounds},
          std::pair<const char*, Vec3*>{"velocity", &velocity}}) {
        if (auto failed = read_point(params.find(name), flat, std::string("/") + name, *out);
            failed) {
            return *failed;
        }
    }
    std::vector<Vec3f> outline;
    if (polygon != nullptr) {
        for (std::size_t i = 0; i < polygon->as_array().size(); ++i) {
            Vec3 point;
            if (auto failed = read_point(&polygon->as_array()[i], true,
                                         "/polygon/" + std::to_string(i), point);
                failed) {
                return *failed;
            }
            outline.push_back(to_float(point));
        }
        if (outline.size() < 3) {
            return param_error(code::kInvalidParams, "/polygon",
                               "an outline takes 3 points or more");
        }
    }
    // How many grains the fill makes, laid out as the system lays them.
    world::Grains preview;
    if (shape == "model") {
        auto volume = world::read_grains_model(world, model->as_string());
        if (!volume) {
            return param_error(code::kInvalidParams, "/model", volume.error().message);
        }
        world::fill_grains_volume(recipe, preview, *volume.value(), {}, 1);
    } else if (shape == "polygon") {
        world::fill_grains_volume(
            recipe, preview, world::GrainsVolume{.positions = outline, .uvs = {}, .indices = {}},
            {}, 1);
    } else {
        world::fill_grains(recipe, preview,
                           shape == "sphere" ? world::GrainsShape::Sphere : world::GrainsShape::Box,
                           to_float(fill), {}, 1);
    }
    std::string attach_to;
    if (const json::Value* given = params.find("attach_to"); given != nullptr) {
        attach_to = given->as_string();
        if (world.find(attach_to) == entt::null) {
            return unknown_id(world, attach_to, "/attach_to");
        }
    }
    entt::entity parent = entt::null;
    if (const json::Value* given = params.find("parent"); given != nullptr) {
        parent = world.find(given->as_string());
        if (parent == entt::null) {
            return unknown_id(world, given->as_string(), "/parent");
        }
        if (flat ? !ecs.all_of<world::Transform2D>(parent)
                 : !ecs.all_of<world::Transform3D>(parent)) {
            return param_error(code::kInvalidParams, "/parent",
                               quoted(given->as_string()) + " has no " +
                                   (flat ? "Transform2D" : "Transform3D"));
        }
    }
    std::string id;
    if (const json::Value* given = params.find("id"); given != nullptr) {
        id = given->as_string();
        if (world.find(id) != entt::null) {
            return param_error(code::kInvalidParams, "/id", quoted(id) + " is taken");
        }
    } else {
        id = free_id(world, stem_of(path));
    }
    auto made = world.create(id);
    if (!made) {
        return param_error(code::kInvalidParams, "/id", made.error().message);
    }
    const entt::entity entity = made.value();
    if (flat) {
        world::Transform2D place;
        place.position = {at.x, at.y};
        ecs.emplace<world::Transform2D>(entity, place);
        world::Grains2D body;
        body.recipe = path;
        body.overrides = overrides;
        body.shape = shape;
        body.fill_size = {fill.x, fill.y};
        body.fill_velocity = {velocity.x, velocity.y};
        body.bounds_size = {bounds.x, bounds.y};
        body.attach_to = attach_to;
        for (const Vec3f& p : outline) {
            body.polygon.push_back({p.x, p.y});
        }
        ecs.emplace<world::Grains2D>(entity, std::move(body));
        if (parent != entt::null) {
            ecs.get<world::Transform2D>(parent).children.push_back(entity);
        }
    } else {
        world::Transform3D place;
        place.position = at;
        ecs.emplace<world::Transform3D>(entity, place);
        world::Grains3D body;
        body.recipe = path;
        body.overrides = overrides;
        body.shape = shape;
        body.fill_size = fill;
        body.fill_velocity = velocity;
        body.bounds_size = bounds;
        body.attach_to = attach_to;
        body.model = model != nullptr ? model->as_string() : "";
        ecs.emplace<world::Grains3D>(entity, std::move(body));
        if (parent != entt::null) {
            ecs.get<world::Transform3D>(parent).children.push_back(entity);
        }
    }
    json::Value result;
    result["id"] = id;
    result["space"] = flat ? "2d" : "3d";
    result["shape"] = shape;
    result["grains"] = preview.size();
    result["links"] = preview.links.size();
    result["mass"] = rounded(static_cast<double>(preview.size()) * world::grain_mass(recipe));
    return Reply::success(std::move(result));
}

// ---- grains.state ----

json::Value grains_summary(const world::World& world, entt::entity entity, bool flat,
                           const std::string& recipe_path, std::size_t points) {
    json::Value out;
    out["recipe"] = recipe_path;
    const world::Grains* grains = world::grains_of(world, entity);
    const std::size_t n = grains != nullptr ? grains->size() : 0;
    out["grains"] = n;
    if (n == 0) {
        return out;
    }
    out["dormant"] = grains->count(world::GrainPhase::Dormant);
    out["attached"] = grains->count(world::GrainPhase::Attached);
    out["free"] = grains->count(world::GrainPhase::Free);
    const std::size_t intact = grains->intact_links();
    out["links"] = intact;
    out["torn"] = grains->links.size() - intact;
    out["wounded"] = static_cast<std::size_t>(std::ranges::count(grains->wounded, 1));
    Vec3f low = grains->position[0];
    Vec3f high = low;
    Vec3f middle;
    double speed_sum = 0.0;
    float fastest = 0.0F;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3f p = grains->position[i];
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        middle = middle + p;
        const Vec3f v = grains->velocity[i];
        const float speed = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
        speed_sum += speed;
        fastest = std::max(fastest, speed);
    }
    out["bounds"] = json::Array{vector_value(low, flat), vector_value(high, flat)};
    out["middle"] = vector_value(middle * (1.0F / static_cast<float>(n)), flat);
    out["speed"] = rounded(speed_sum / static_cast<double>(n));
    out["fastest"] = rounded(fastest);
    out["contacts"] = grains->contacts;
    out["work"] = grains->work;
    if (points > 0) {
        // Evenly through the grains, so the sample covers the whole body.
        json::Array sample;
        const std::size_t taken = std::min(points, n);
        for (std::size_t k = 0; k < taken; ++k) {
            sample.emplace_back(vector_value(grains->position[k * n / taken], flat));
        }
        out["points"] = std::move(sample);
    }
    return out;
}

Reply grains_state(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const auto& ecs = world.ecs();
    std::vector<std::string> wanted;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        for (std::size_t i = 0; i < ids->as_array().size(); ++i) {
            const std::string& id = ids->as_array()[i].as_string();
            const entt::entity found = world.find(id);
            if (found == entt::null) {
                return unknown_id(world, id, "/ids/" + std::to_string(i));
            }
            if (!ecs.any_of<world::Grains3D, world::Grains2D>(found)) {
                return param_error(code::kInvalidParams, "/ids/" + std::to_string(i),
                                   quoted(id) + " has no Grains3D or Grains2D");
            }
            wanted.push_back(id);
        }
    }
    const std::size_t points = params.find("points") != nullptr
                                   ? static_cast<std::size_t>(params.find("points")->as_int())
                                   : 0U;
    json::Value bodies = json::Object{};
    const auto included = [&](std::string_view id) {
        return wanted.empty() || std::ranges::find(wanted, id) != wanted.end();
    };
    for (const auto [entity, body] : ecs.view<const world::Grains3D>().each()) {
        const std::string id(world.id_of(entity));
        if (!id.empty() && included(id)) {
            bodies[id] = grains_summary(world, entity, false, body.recipe, points);
        }
    }
    for (const auto [entity, body] : ecs.view<const world::Grains2D>().each()) {
        const std::string id(world.id_of(entity));
        if (!id.empty() && included(id)) {
            bodies[id] = grains_summary(world, entity, true, body.recipe, points);
        }
    }
    json::Value result;
    result["grains"] = std::move(bodies);
    return Reply::success(std::move(result));
}

// ---- grains.check and grains.preview ----

SessionOptions stage_options(const Session& host) {
    SessionOptions options = host.options();
    options.capture_logs = false;
    options.write_files = false;
    std::erase(options.capabilities, Capability::Build);
    std::erase(options.capabilities, Capability::Network);
    return options;
}

// Drops a block of a recipe's grains, sixteen radii a side and loose (whatever it starts as),
// into a box 48 radii wide and 64 high on a stage of its own. Returns the body's entity.
entt::entity build_stage(world::World& world, const std::string& path,
                         const world::GrainsRecipe& recipe, json::Value overrides) {
    auto& ecs = world.ecs();
    const float r = recipe.radius;
    overrides["attachment"]["start"] = "free";
    const entt::entity body = world.create("stage_grains").value();
    if (recipe.flat) {
        ecs.emplace<world::Transform2D>(body, world::Transform2D{});
        world::Grains2D grains;
        grains.recipe = path;
        grains.overrides = std::move(overrides);
        grains.fill_size = {16.0F * r, 16.0F * r};
        grains.bounds_size = {48.0F * r, 64.0F * r};
        ecs.emplace<world::Grains2D>(body, std::move(grains));
    } else {
        ecs.emplace<world::Transform3D>(body, world::Transform3D{});
        world::Grains3D grains;
        grains.recipe = path;
        grains.overrides = std::move(overrides);
        grains.fill_size = {16.0F * r, 16.0F * r, 16.0F * r};
        grains.bounds_size = {48.0F * r, 64.0F * r, 48.0F * r};
        ecs.emplace<world::Grains3D>(body, std::move(grains));
    }
    return body;
}

// How high a body stands over the stage's floor, 32 radii below the middle (down the screen in
// 2D, so the floor is at +32 radii there).
double standing(const world::Grains& grains, const world::GrainsRecipe& recipe) {
    float top = recipe.flat ? 3.0e38F : -3.0e38F;
    for (const Vec3f& p : grains.position) {
        top = recipe.flat ? std::min(top, p.y) : std::max(top, p.y);
    }
    const float floor = (recipe.flat ? 32.0F : -32.0F) * recipe.radius;
    return std::abs(floor - top) + recipe.radius;
}

// Runs a recipe alone for seconds on its stage and says what came of it.
json::Value stage_run(Session& session, const std::string& path, const world::GrainsRecipe& recipe,
                      double seconds) {
    Session stage(session.components(), session.commands(), stage_options(session));
    world::World& world = stage.world();
    const entt::entity body = build_stage(world, path, recipe, {});
    const int ticks = static_cast<int>(std::ceil(seconds / kTick));
    std::size_t most_work = 0;
    std::size_t most_grains = 0;
    std::size_t links = 0;
    for (int t = 0; t < ticks; ++t) {
        world.step(kTick);
        const world::Grains* grains = world::grains_of(world, body);
        if (grains == nullptr) {
            continue;
        }
        if (t == 0) {
            links = grains->links.size();
        }
        most_work = std::max(most_work, grains->work);
        most_grains = std::max(most_grains, grains->size());
    }
    json::Value out = grains_summary(world, body, recipe.flat, path, 0);
    out.as_object().erase("recipe");
    out["seconds"] = rounded(seconds);
    out["most_grains"] = most_grains;
    out["most_work"] = most_work;
    if (const world::Grains* grains = world::grains_of(world, body);
        grains != nullptr && grains->size() > 0) {
        // How much of the block's height it kept: 1 stands as dropped, near 0 spreads flat.
        out["height"] = rounded(standing(*grains, recipe) / (16.0 * recipe.radius));
        out["held"] =
            links == 0
                ? 0.0
                : rounded(static_cast<double>(grains->intact_links()) / static_cast<double>(links));
        // Settled: slower than a grain's width a tenth of a second.
        const json::Value* fastest = out.find("fastest");
        out["settled"] = fastest != nullptr && fastest->as_double() < 20.0 * recipe.radius;
    }
    return out;
}

json::Value recipe_check(Session& session, const std::string& path, double seconds, bool stage) {
    json::Value out;
    auto text = session.read_project_file(path);
    if (!text) {
        out["error"] = text.error().message;
        return out;
    }
    const std::optional<std::string>& body = text.value();
    if (!body) {
        out["error"] = quoted(path) + " doesn't exist";
        return out;
    }
    auto doc = json::parse(*body);
    if (!doc) {
        out["error"] = doc.error().message;
        return out;
    }
    json::Array errors;
    for (const json::ValidationError& error : world::validate_grains(doc.value())) {
        errors.emplace_back(error.path + ": " + error.message);
    }
    if (!errors.empty()) {
        out["errors"] = std::move(errors);
        return out;
    }
    auto loaded = world::load_grains(session.world(), path);
    if (!loaded) {
        out["error"] = loaded.error().message;
        return out;
    }
    const world::GrainsRecipe& recipe = *loaded.value();
    out["space"] = recipe.flat ? "2d" : "3d";
    out["glued"] = recipe.glue_reach > 0.0F;
    out["start"] = world::grain_phase_name(recipe.start);
    if (!stage) {
        return out;
    }
    json::Value run = stage_run(session, path, recipe, seconds);
    json::Array over;
    if (recipe.budget_grains > 0 &&
        static_cast<std::size_t>(run["most_grains"].as_int()) > recipe.budget_grains) {
        over.emplace_back("grains");
    }
    if (recipe.budget_work > 0 &&
        static_cast<std::size_t>(run["most_work"].as_int()) > recipe.budget_work) {
        over.emplace_back("work");
    }
    out["stage"] = std::move(run);
    if (!over.empty()) {
        out["over_budget"] = std::move(over);
    }
    return out;
}

Reply grains_check(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const auto& ecs = world.ecs();
    const double seconds =
        params.find("seconds") != nullptr ? params.find("seconds")->as_double() : 2.0;
    const bool stage = params.find("stage") == nullptr || params.find("stage")->as_bool();
    std::vector<std::string> paths;
    if (const json::Value* given = params.find("recipe"); given != nullptr) {
        if (!world::is_grains_path(given->as_string())) {
            return param_error(code::kInvalidParams, "/recipe",
                               quoted(given->as_string()) + " is not a .grains.json file");
        }
        paths.push_back(given->as_string());
    }
    // The world's bodies and activators: what can't run or names nothing.
    json::Array problems;
    std::vector<std::pair<std::string, bool>> bodies;
    const auto problem = [&](std::string_view id, std::string message) {
        json::Value p;
        p["id"] = id;
        p["error"] = std::move(message);
        problems.emplace_back(std::move(p));
    };
    const auto check_body = [&](entt::entity entity, const auto& body, bool flat) {
        const std::string id(world.id_of(entity));
        bodies.emplace_back(id, flat);
        if (params.find("recipe") == nullptr &&
            std::ranges::find(paths, body.recipe) == paths.end() &&
            world::is_grains_path(body.recipe)) {
            paths.push_back(body.recipe);
        }
        auto loaded = world::load_grains(world, body.recipe, body.overrides);
        if (!loaded) {
            problem(id, loaded.error().message);
            return;
        }
        if (loaded.value()->flat != flat) {
            problem(id, quoted(body.recipe) + " is " + (flat ? "3d" : "2d") + " grains, which a " +
                            (flat ? "Grains2D" : "Grains3D") + " can't step");
            return;
        }
        if (!body.attach_to.empty() && world.find(body.attach_to) == entt::null) {
            problem(id, "attach_to names " + quoted(body.attach_to) + ", which is no entity");
        }
        if constexpr (std::is_same_v<std::decay_t<decltype(body)>, world::Grains3D>) {
            if (body.shape == "model") {
                if (auto volume = world::read_grains_model(world, body.model); !volume) {
                    problem(id, "model " + quoted(body.model) + ": " + volume.error().message);
                }
            }
        } else {
            if (body.shape == "polygon" && body.polygon.size() < 3) {
                problem(id, "shape polygon needs 3 points or more");
            }
        }
        if (const world::Grains* grains = world::grains_of(world, entity); grains != nullptr) {
            const world::GrainsRecipe& r = *loaded.value();
            if (r.budget_grains > 0 && grains->size() > r.budget_grains) {
                problem(id, "holds " + std::to_string(grains->size()) +
                                " grains, past its budget of " + std::to_string(r.budget_grains));
            }
            if (r.budget_work > 0 && grains->work > r.budget_work) {
                problem(id, "took " + std::to_string(grains->work) +
                                " neighbor visits last tick, past its budget of " +
                                std::to_string(r.budget_work));
            }
        }
    };
    for (const auto [entity, body] : ecs.view<const world::Grains3D>().each()) {
        check_body(entity, body, false);
    }
    for (const auto [entity, body] : ecs.view<const world::Grains2D>().each()) {
        check_body(entity, body, true);
    }
    const auto check_named = [&](entt::entity entity, const std::string& name, bool flat) {
        if (name.empty()) {
            return;
        }
        const auto found = std::ranges::find_if(
            bodies, [&](const std::pair<std::string, bool>& b) { return b.first == name; });
        if (found == bodies.end()) {
            std::vector<std::string> names;
            names.reserve(bodies.size());
            for (const auto& [n, f] : bodies) {
                names.push_back(n);
            }
            std::string message = "wakes " + quoted(name) + ", which is no body of grains";
            if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
                message += "; did you mean " + quoted(hint) + "?";
            }
            problem(world.id_of(entity), std::move(message));
        } else if (found->second != flat) {
            problem(world.id_of(entity), std::string("wakes ") + (found->second ? "2D" : "3D") +
                                             " grains from " + (flat ? "2D" : "3D"));
        }
    };
    for (const auto [entity, a] : ecs.view<const world::GrainsActivator3D>().each()) {
        check_named(entity, a.grains, false);
    }
    for (const auto [entity, a] : ecs.view<const world::GrainsActivator2D>().each()) {
        check_named(entity, a.grains, true);
    }
    json::Value recipes = json::Object{};
    for (const std::string& path : paths) {
        recipes[path] = recipe_check(session, path, seconds, stage);
    }
    json::Value result;
    result["recipes"] = std::move(recipes);
    if (!problems.empty()) {
        result["problems"] = std::move(problems);
    }
    return Reply::success(std::move(result));
}

// A camera on a recipe's stage: the box from in front and a little above in 3D, lit by a sun;
// in 2D, the box in the middle of the view.
void grains_camera(world::World& world, const world::GrainsRecipe& recipe, Vec2 view) {
    auto& ecs = world.ecs();
    const float r = recipe.radius;
    const entt::entity camera = world.create("stage_camera").value();
    if (recipe.flat) {
        world::Transform2D place;
        place.position = {0.0F, 16.0F * r};
        ecs.emplace<world::Transform2D>(camera, place);
        world::Camera2D lens;
        // The stage's 64 radii across fill most of the view.
        const float zoom = std::max(static_cast<float>(view.y) / (64.0F * r), 0.01F);
        lens.zoom = {zoom, zoom};
        lens.limit_enabled = false;
        ecs.emplace<world::Camera2D>(camera, lens);
        return;
    }
    world::Transform3D place;
    place.position = {0.0F, -8.0F * r, 64.0F * r};
    place.rotation = {-0.35F, 0.0F, 0.0F};
    ecs.emplace<world::Transform3D>(camera, place);
    world::Camera3D lens;
    lens.current = true;
    ecs.emplace<world::Camera3D>(camera, lens);
    const entt::entity sun = world.create("stage_sun").value();
    world::Transform3D sun_place;
    sun_place.rotation = {-0.9F, 0.5F, 0.0F};
    ecs.emplace<world::Transform3D>(sun, sun_place);
    ecs.emplace<world::SunLight3D>(sun);
}

Reply grains_preview(Session& session, const json::Value& params) {
    const std::string& path = params.find("recipe")->as_string();
    const json::Value overrides =
        params.find("overrides") != nullptr ? *params.find("overrides") : json::Value{};
    auto loaded = recipe_at(session, path, overrides);
    if (!loaded) {
        return param_error(code::kInvalidParams, "/recipe", loaded.error().message);
    }
    const world::GrainsRecipe& recipe = *loaded.value();
    std::vector<double> times;
    if (const json::Value* given = params.find("times"); given != nullptr) {
        for (const json::Value& t : given->as_array()) {
            times.push_back(t.as_double());
        }
    } else {
        times = {0.5, 1.5};
    }
    std::ranges::sort(times);
    times.erase(std::ranges::unique(times).begin(), times.end());
    if (times.empty() || times.back() > 60.0) {
        return param_error(code::kInvalidParams, "/times", "give times from 0 to 60 seconds");
    }
    const json::Value* capture = params.find("capture");
    std::string out;
    std::string full;
    double capture_at = 0.0;
    Vec2 size{320.0F, 240.0F};
    if (capture != nullptr) {
        out = capture->find("out") != nullptr ? capture->find("out")->as_string()
                                              : "previews/" + stem_of(path) + ".png";
        if (!out.ends_with(".png")) {
            return param_error(code::kInvalidParams, "/capture/out",
                               quoted(out) + " must end in .png");
        }
        auto resolved = session.resolve_path(out);
        if (!resolved) {
            return param_error(code::kInvalidParams, "/capture/out", resolved.error().message);
        }
        full = resolved.value();
        capture_at = capture->find("at")->as_double();
        if (const json::Value* given = capture->find("size"); given != nullptr) {
            size = {static_cast<real_t>(given->as_array()[0].as_double()),
                    static_cast<real_t>(given->as_array()[1].as_double())};
        }
    }
    Session stage(session.components(), session.commands(), stage_options(session));
    world::World& world = stage.world();
    const entt::entity body =
        build_stage(world, path, recipe, overrides.is_null() ? json::Value{} : overrides);
    grains_camera(world, recipe, size);
    json::Array samples;
    std::size_t next = 0;
    bool captured = capture == nullptr;
    json::Value result;
    const int last = static_cast<int>(std::ceil(std::max(times.back(), capture_at) / kTick));
    for (int tick = 0; tick <= last; ++tick) {
        world.step(kTick);
        const double t = static_cast<double>(tick + 1) * kTick;
        while (next < times.size() && times[next] <= t + 1e-9) {
            json::Value sample = grains_summary(world, body, recipe.flat, path, 0);
            sample.as_object().erase("recipe");
            sample["t"] = rounded(times[next]);
            samples.emplace_back(std::move(sample));
            ++next;
        }
        if (!captured && capture_at <= t + 1e-9) {
            canvas::CaptureOptions options;
            options.viewport = size;
            auto image = canvas::capture(world, stage.assets(), options);
            if (!image) {
                return Reply::failure(image.error());
            }
            const render::Image& picture = image.value().image;
            // How much of the frame the grains cover: pixels that differ from the clear color.
            std::size_t changed = 0;
            const std::size_t pixels = picture.pixels.size() / 4;
            for (std::size_t i = 0; i < pixels; ++i) {
                const std::size_t at = i * 4;
                if (picture.pixels[at] != picture.pixels[0] ||
                    picture.pixels[at + 1] != picture.pixels[1] ||
                    picture.pixels[at + 2] != picture.pixels[2]) {
                    ++changed;
                }
            }
            auto png = render::encode_png(picture);
            if (!png) {
                return Reply::failure(png.error());
            }
            if (auto written = session.write_file(full, png.value()); !written) {
                return Reply::failure(written.error());
            }
            json::Value shot;
            shot["path"] = out;
            shot["size"] = json::Array{static_cast<std::int64_t>(picture.width),
                                       static_cast<std::int64_t>(picture.height)};
            shot["covered"] =
                pixels == 0 ? 0.0
                            : rounded(static_cast<double>(changed) / static_cast<double>(pixels));
            result["capture"] = std::move(shot);
            captured = true;
        }
        if (next >= times.size() && captured) {
            break;
        }
    }
    result["recipe"] = path;
    result["samples"] = std::move(samples);
    return Reply::success(std::move(result));
}

} // namespace

void register_grains_commands(Registry& registry) {
    {
        json::Value schema;
        schema["type"] = "object";
        schema["additionalProperties"] = false;
        schema["required"] = json::Array{"recipe"};
        json::Value& p = schema["properties"];
        p["recipe"] = property("string", "A .grains.json file.");
        p["id"] = property("string", "The new entity's ID; default the file's name.");
        p["at"] = point_property("Where: [x, y, z] meters, or [x, y] pixels for 2d grains.");
        p["shape"] = property("string", "What it fills: box (default), sphere (a disc in 2D), "
                                        "model (3D; with model) or polygon (2D; with polygon).");
        p["shape"]["enum"] = json::Array{"box", "sphere", "model", "polygon"};
        p["fill"] = point_property("The box's size (a sphere is its x across).");
        p["model"] = property("string", "3D: a model whose volume it fills, in its own space; "
                                        "each grain keeps the model's texture coordinates.");
        p["polygon"] = property("array", "2D: the outline it fills, [[x, y], ...] pixels from "
                                         "where it is.");
        p["polygon"]["items"]["type"] = "array";
        p["bounds"] = point_property("The size of a box it stays in; default none.");
        p["velocity"] = point_property("The grains' starting velocity.");
        p["attach_to"] = property("string", "The entity dormant and attached grains hold to (a "
                                            "bone's or a body's); default its own.");
        p["parent"] = property("string", "An entity to place it under, moving with it.");
        p["overrides"] = property("object", "Fields over the recipe's, as a JSON Merge Patch.");
        registry.add({
            .name = "grains.place",
            .description = "Places a .grains.json body of grains (sand, mud, snow, rubble, "
                           "flesh) as a new Grains3D or Grains2D filling a box, sphere, model or "
                           "polygon; returns how many grains and glue links it makes.",
            .capabilities = {Capability::Edit},
            .effect = Effect::Edit,
            .params = std::move(schema),
            .handler = grains_place,
        });
    }
    {
        json::Value schema;
        schema["type"] = "object";
        schema["additionalProperties"] = false;
        json::Value& p = schema["properties"];
        p["ids"] = property("array", "Bodies to report; default all.");
        p["ids"]["items"]["type"] = "string";
        p["points"] = property("integer", "Also return this many grains' places.");
        p["points"]["minimum"] = 0;
        p["points"]["maximum"] = 256;
        registry.add({
            .name = "grains.state",
            .description = "Each body of grains: how many are dormant, attached and free, glue "
                           "links intact and torn, wounded grains, bounds, middle, speeds, "
                           "contacts and work.",
            .capabilities = {Capability::Read},
            .effect = Effect::Read,
            .params = std::move(schema),
            .handler = grains_state,
        });
    }
    {
        json::Value schema;
        schema["type"] = "object";
        schema["additionalProperties"] = false;
        json::Value& p = schema["properties"];
        p["recipe"] = property("string", "A .grains.json file; default every recipe the world's "
                                         "bodies name.");
        p["stage"] = property("boolean", "Drop a loose block of each recipe on a stage of its "
                                         "own. Default true.");
        p["seconds"] = property("number", "How long the stage runs. Default 2.");
        p["seconds"]["minimum"] = 0.1;
        p["seconds"]["maximum"] = 30;
        registry.add({
            .name = "grains.check",
            .description = "Checks .grains.json recipes (errors; on a stage: the height a "
                           "dropped block keeps, the glue that holds, settling, work against the "
                           "budget) and the world's bodies and activators. "
                           "$ slash-cli schema grains.",
            .capabilities = {Capability::Read},
            .effect = Effect::Read,
            .params = std::move(schema),
            .handler = grains_check,
        });
    }
    {
        json::Value schema;
        schema["type"] = "object";
        schema["additionalProperties"] = false;
        schema["required"] = json::Array{"recipe"};
        json::Value& p = schema["properties"];
        p["recipe"] = property("string", "A .grains.json file.");
        p["overrides"] = property("object", "A merge patch over the recipe, to try a change.");
        p["times"] = property("array", "Seconds into the stage to sample; default 0.5 and 1.5.");
        p["times"]["items"]["type"] = "number";
        p["times"]["items"]["minimum"] = 0;
        json::Value& c = p["capture"];
        c = property("object", "Also draw it into a PNG at a time.");
        c["additionalProperties"] = false;
        c["required"] = json::Array{"at"};
        c["properties"]["at"] = property("number", "Seconds into the stage.");
        c["properties"]["at"]["minimum"] = 0;
        c["properties"]["out"] =
            property("string", "The PNG to write; default previews/<file>.png.");
        c["properties"]["size"] = point_property("[width, height] pixels; default [320, 240].");
        registry.add({
            .name = "grains.preview",
            .description = "Drops a loose block of a .grains.json recipe on its stage and returns "
                           "what it does at times; optionally draws a PNG, saying how much of the "
                           "frame the grains cover.",
            .capabilities = {Capability::Read, Capability::Filesystem},
            .effect = Effect::Read,
            .params = std::move(schema),
            .handler = grains_preview,
        });
    }
}

} // namespace slash::command
