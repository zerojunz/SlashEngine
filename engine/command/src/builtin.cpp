#include "slash/command/builtin.hpp"

#include "playtest.hpp"
#include "procedural.hpp"
#include "project_map.hpp"
#include "selection.hpp"
#include "skeleton2d.hpp"

#include "slash/animation/animation.hpp"
#include "slash/animation/motion_matching.hpp"
#include "slash/animation/tree.hpp"
#include "slash/asset/assets.hpp"
#include "slash/audio/analysis.hpp"
#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/gpu_particles.hpp"
#include "slash/canvas/light.hpp"
#include "slash/canvas/material.hpp"
#include "slash/canvas/particles.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/tilemap.hpp"
#include "slash/command/aseprite.hpp"
#include "slash/command/character.hpp"
#include "slash/command/code.hpp"
#include "slash/command/crash.hpp"
#include "slash/command/creature.hpp"
#include "slash/command/face.hpp"
#include "slash/command/hlod.hpp"
#include "slash/command/l10n.hpp"
#include "slash/command/lighting.hpp"
#include "slash/command/lightmap.hpp"
#include "slash/command/model_cleanup.hpp"
#include "slash/command/navigation.hpp"
#include "slash/command/net.hpp"
#include "slash/command/npc.hpp"
#include "slash/command/perf.hpp"
#include "slash/command/physics_debug.hpp"
#include "slash/command/place.hpp"
#include "slash/command/ragdoll.hpp"
#include "slash/command/replay.hpp"
#include "slash/command/save.hpp"
#include "slash/command/services.hpp"
#include "slash/command/session.hpp"
#include "slash/command/style.hpp"
#include "slash/command/subtitles.hpp"
#include "slash/command/terrain.hpp"
#include "slash/command/test.hpp"
#include "slash/command/vehicle.hpp"
#include "slash/command/work.hpp"
#include "slash/command/xr.hpp"
#include "slash/core/assert.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/core/version.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/input/input.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/npc/abilities.hpp"
#include "slash/npc/npc.hpp"
#include "slash/npc/story.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/platform/file.hpp"
#include "slash/plugin/plugins.hpp"
#include "slash/procedural/pcg.hpp"
#include "slash/procedural/scatter.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/render/image.hpp"
#include "slash/render/light.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/csg.hpp"
#include "slash/scene3d/geometry.hpp"
#include "slash/scene3d/gridmap.hpp"
#include "slash/scene3d/ik.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/particles.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/spline_mesh.hpp"
#include "slash/scene3d/streaming.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/soundtrack/score.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/accessibility.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/camera2d.hpp"
#include "slash/world/character.hpp"
#include "slash/world/cloth2d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/creature.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/foliage.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/path.hpp"
#include "slash/world/physics_material.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/vehicle.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/water.hpp"
#include "slash/world/wind.hpp"
#include "slash/world/world.hpp"
#include "slash/xr/xr.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

using detail::Condition;
using detail::Selection;
using world::ComponentType;

// run.until gives up after this many ticks unless told otherwise: ten seconds at 60 ticks a second.
constexpr std::int64_t kDefaultUntilTicks = 600;
constexpr std::int64_t kDefaultLogLines = 50;
constexpr double kDefaultTickSeconds = 1.0 / 60.0;
constexpr std::string_view kDefaultSnapshot = "default";
constexpr std::int64_t kDefaultEventLimit = 100;
// Light masks have 20 bits, and z indexes run from -4096 to 4096.
constexpr std::int64_t kMaxLightMask = (std::int64_t{1} << 20) - 1;
constexpr std::int64_t kMinZIndex = -4096;
constexpr std::int64_t kMaxZIndex = 4096;

// ---- Params schemas ----

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value any_property(std::string_view description) {
    json::Value schema;
    schema["description"] = description;
    return schema;
}

// An entity ID: up to 64 characters, or 255 for one an instanced scene brings ("hero/sprite").
json::Value id_property(std::string_view description) {
    json::Value schema = property("string", description);
    schema["minLength"] = 1;
    schema["maxLength"] = 255;
    return schema;
}

json::Value names_property(std::string_view description) {
    json::Value schema = property("array", description);
    schema["items"]["type"] = "string";
    return schema;
}

json::Value integer_property(std::string_view description, std::int64_t minimum,
                             std::int64_t maximum, std::int64_t fallback) {
    json::Value schema = property("integer", description);
    schema["minimum"] = minimum;
    schema["maximum"] = maximum;
    schema["default"] = fallback;
    return schema;
}

json::Value components_property(std::string_view description) {
    json::Value schema = property("object", description);
    schema["additionalProperties"]["type"] = "object";
    return schema;
}

json::Value params_schema(json::Object properties = {}, json::Array required = {}) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    if (!properties.empty()) {
        schema["properties"] = std::move(properties);
    }
    if (!required.empty()) {
        schema["required"] = std::move(required);
    }
    return schema;
}

// ---- Params access ----

bool flag(const json::Value& params, std::string_view key) {
    const json::Value* value = params.find(key);
    return value != nullptr && value->is_bool() && value->as_bool();
}

std::int64_t integer(const json::Value& params, std::string_view key, std::int64_t fallback) {
    const json::Value* value = params.find(key);
    return value != nullptr && value->is_number() ? static_cast<std::int64_t>(value->as_double())
                                                  : fallback;
}

std::string text(const json::Value& params, std::string_view key) {
    const json::Value* value = params.find(key);
    return value != nullptr && value->is_string() ? value->as_string() : std::string();
}

// ---- Errors ----

std::string quoted(std::string_view name) {
    return "\"" + std::string(name) + "\"";
}

template <typename Range>
void add_hint(std::string& message, std::string_view name, const Range& candidates) {
    if (const std::string_view hint = closest_match(name, candidates); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
}

// An error about one value in the params, located by its JSON Pointer.
Reply param_error(int error_code, std::string_view path, const std::string& message) {
    json::Value data;
    data["path"] = path;
    return Reply::failure(error_code, std::string(path) + ": " + message, std::move(data));
}

Reply param_error(const Error& error, std::string_view path) {
    return param_error(Reply::failure(error).code, path, error.message);
}

Reply unknown_entity(const world::World& world, std::string_view id, std::string_view path) {
    std::string message = "no entity has the id " + quoted(id);
    add_hint(message, id, world.ids());
    return param_error(code::kNotFound, path, message);
}

Reply unknown_component(const world::ComponentRegistry& components, std::string_view name,
                        std::string_view path) {
    std::vector<std::string_view> names;
    for (const auto& type : components.types()) {
        names.emplace_back(type->name());
    }
    std::string message = "unknown component " + quoted(name);
    add_hint(message, name, names);
    return param_error(code::kNotFound, path, message);
}

std::string item_path(std::string_view base, std::size_t index) {
    return std::string(base) + "/" + std::to_string(index);
}

std::string member_path(std::string_view base, std::string_view key) {
    return std::string(base) + "/" + json::pointer_escape(key);
}

// ---- Components ----

// A standalone JSON Schema for one component's fields.
json::Value component_schema(const ComponentType& type) {
    world::SchemaBuilder builder;
    json::Value schema = type.schema(builder);
    schema["$defs"] = builder.definitions();
    return schema;
}

// Validates fields against the component's schema, then assigns them, adding the component if
// the entity lacks it. path is the JSON Pointer of fields inside the params.
std::optional<Reply> apply_component(world::World& world, entt::entity entity,
                                     const ComponentType& type, const json::Value& fields,
                                     const std::string& path) {
    std::vector<json::ValidationError> errors = json::validate(fields, component_schema(type));
    if (!errors.empty()) {
        for (json::ValidationError& error : errors) {
            error.path = path + error.path;
        }
        return Reply::invalid_params(errors);
    }
    std::string field_path = path;
    if (auto status = type.assign(world, entity, fields, field_path); !status) {
        return param_error(status.error(), field_path);
    }
    return std::nullopt;
}

// Looks up the component names in a params array; reports the first unknown one.
std::optional<Reply> lookup_components(const world::ComponentRegistry& components,
                                       const json::Value* names, std::string_view path,
                                       std::vector<const ComponentType*>& out) {
    if (names == nullptr) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < names->size(); ++i) {
        const std::string& name = names->as_array()[i].as_string();
        const ComponentType* type = components.find(name);
        if (type == nullptr) {
            return unknown_component(components, name, item_path(path, i));
        }
        out.push_back(type);
    }
    return std::nullopt;
}

// The entity's components as {"Type": {fields}}: only the listed types if any are given, every
// registered type otherwise.
json::Value components_json(const world::World& world, entt::entity entity,
                            const std::vector<const ComponentType*>& only, bool omit_defaults) {
    json::Value out = json::Object{};
    const auto add = [&](const ComponentType& type) {
        if (type.has(world, entity)) {
            out[type.name()] = omit_defaults ? type.save(world, entity) : type.get(world, entity);
        }
    };
    if (only.empty()) {
        for (const auto& type : world.components().types()) {
            add(*type);
        }
    } else {
        for (const ComponentType* type : only) {
            add(*type);
        }
    }
    return out;
}

// ---- Scene files ----

// Checks that a params path names a scene file inside the project and returns the full path.
Result<std::string> scene_file(const Session& session, std::string_view path) {
    if (!path.ends_with(world::kSceneSuffix) || path.size() == world::kSceneSuffix.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          R"(scene files end in ".scene.json", e.g. "scenes/main.scene.json")");
    }
    return session.resolve_path(path);
}

json::Value errors_json(const std::vector<json::ValidationError>& errors) {
    json::Array items;
    items.reserve(errors.size());
    for (const json::ValidationError& error : errors) {
        json::Value item;
        item["path"] = error.path;
        item["message"] = error.message;
        items.push_back(std::move(item));
    }
    return items;
}

// ---- Describe ----

Reply engine_describe(Session& session, const json::Value& params) {
    const bool full = flag(params, "full");
    json::Value result;
    result["engine"]["name"] = "SlashEngine";
    result["engine"]["version"] = version();

    json::Array granted;
    for (const Capability capability : session.options().capabilities) {
        granted.emplace_back(to_string(capability));
    }
    result["capabilities"] = std::move(granted);

    // Names only by default: MCP clients already have the descriptions as tool definitions.
    json::Array commands;
    for (const Command& command : session.commands().commands()) {
        if (!full) {
            commands.emplace_back(command.name);
            continue;
        }
        json::Value item;
        item["name"] = command.name;
        item["description"] = command.description;
        json::Array needs;
        for (const Capability capability : command.capabilities) {
            needs.emplace_back(to_string(capability));
        }
        item["capabilities"] = std::move(needs);
        item["params"] = command.params;
        commands.push_back(std::move(item));
    }
    result["commands"] = std::move(commands);

    json::Array components;
    for (const auto& type : session.components().types()) {
        json::Value item;
        item["name"] = type->name();
        if (!type->doc().empty()) {
            item["doc"] = type->doc();
        }
        item["defaults"] = type->defaults();
        if (full) {
            item["schema"] = component_schema(*type);
        }
        components.push_back(std::move(item));
    }
    result["components"] = std::move(components);

    // In the order they run.
    json::Array systems;
    for (const world::SystemInfo& system : session.world().systems()) {
        if (!full) {
            systems.emplace_back(system.name);
            continue;
        }
        json::Value item;
        item["name"] = system.name;
        if (!system.doc.empty()) {
            item["doc"] = system.doc;
        }
        item["priority"] = system.priority;
        // Threaded systems with the same stage run at the same time.
        if (system.threaded) {
            item["threaded"] = true;
            item["stage"] = static_cast<std::int64_t>(system.stage);
            if (!system.reads.empty()) {
                item["reads"] = json::Array(system.reads.begin(), system.reads.end());
            }
            if (!system.writes.empty()) {
                item["writes"] = json::Array(system.writes.begin(), system.writes.end());
            }
        }
        systems.push_back(std::move(item));
    }
    result["systems"] = std::move(systems);
    // The game's own code, when it has some loaded or failing.
    if (const gameplay::Host* code = session.options().gameplay; code != nullptr) {
        json::Value status = code->status();
        if (code->loaded() || status.find("error") != nullptr) {
            result["gameplay"] = std::move(status);
        }
    }
    // The plugins the project loaded, with what each added.
    if (const plugin::Plugins* plugins = session.options().plugins;
        plugins != nullptr && plugins->size() > 0) {
        result["plugins"] = plugins->status();
    }

    result["scene"]["path"] = session.scene_path();
    result["scene"]["entities"] = session.world().size();
    result["scene"]["tick"] = session.world().tick();
    // Only hosts that tick the world on their own clock can play.
    if (session.commands().find("play") != nullptr) {
        result["scene"]["playing"] = session.playing();
    }
    return Reply::success(std::move(result));
}

Reply schema_get(Session& session, const json::Value& params) {
    const std::string kind = text(params, "kind");
    const std::string name = text(params, "name");
    if (kind == "scene") {
        return Reply::success(world::scene_schema(session.components()));
    }
    if (kind == "prefab") {
        return Reply::success(world::prefab_schema(session.components()));
    }
    if (kind == "storyboard") {
        return Reply::success(storyboard::file_schema());
    }
    if (kind == "frames") {
        return Reply::success(canvas::sprite_frames_schema());
    }
    if (kind == "material") {
        return Reply::success(canvas::material_schema());
    }
    if (kind == "particles") {
        return Reply::success(canvas::process_material_schema());
    }
    if (kind == "animation") {
        return Reply::success(animation::animation_schema());
    }
    if (kind == "animtree") {
        return Reply::success(animation::tree_schema());
    }
    if (kind == "tileset") {
        return Reply::success(canvas::tileset_schema());
    }
    if (kind == "font") {
        return Reply::success(text::font_schema());
    }
    if (kind == "theme") {
        return Reply::success(ui::theme_schema());
    }
    if (kind == "audio") {
        return Reply::success(audio::stream_file_schema());
    }
    if (kind == "bus_layout") {
        return Reply::success(audio::bus_layout_schema());
    }
    if (kind == "navmesh") {
        return Reply::success(navigation::mesh_schema());
    }
    if (kind == "navmesh2d") {
        return Reply::success(navigation::polygon_schema());
    }
    if (kind == "npc") {
        return Reply::success(npc::brain_schema());
    }
    if (kind == "quest") {
        return Reply::success(npc::quest_schema());
    }
    if (kind == "dialogue") {
        return Reply::success(npc::dialogue_schema());
    }
    if (kind == "abilities") {
        return Reply::success(npc::abilities_schema());
    }
    if (kind == "blocks") {
        return Reply::success(scene3d::mesh_library_schema());
    }
    if (kind == "lightmap") {
        return Reply::success(scene3d::lightmap_schema());
    }
    if (kind == "voxel_light") {
        return Reply::success(scene3d::voxel_gi_schema());
    }
    if (kind == "standard_material") {
        return Reply::success(scene3d::standard_material_schema());
    }
    if (kind == "model") {
        return Reply::success(scene3d::model_recipe_schema());
    }
    if (kind == "replay") {
        return Reply::success(replay_schema());
    }
    if (kind == "test") {
        return Reply::success(test_schema());
    }
    if (kind == "score") {
        return Reply::success(soundtrack::score_schema());
    }
    if (kind == "texture") {
        return Reply::success(procedural::texture_schema());
    }
    if (kind == "scatter") {
        return Reply::success(procedural::scatter_schema());
    }
    if (kind == "pcg") {
        return Reply::success(procedural::pcg_schema());
    }
    if (kind == "physics_material") {
        return Reply::success(world::physics_material_schema());
    }
    if (kind == "ragdoll") {
        return Reply::success(world::ragdoll_schema());
    }
    if (kind == "foliage") {
        return Reply::success(world::foliage_schema());
    }
    if (kind == "groom") {
        return Reply::success(world::groom_schema());
    }
    if (kind == "damage") {
        return Reply::success(world::damage_schema());
    }
    if (kind == "vfx") {
        return Reply::success(world::vfx_schema());
    }
    if (kind == "pipeline") {
        return Reply::success(scene3d::pipeline_schema());
    }
    if (kind == "fluid") {
        return Reply::success(world::fluid_schema());
    }
    if (kind == "grains") {
        return Reply::success(world::grains_schema());
    }
    if (kind == "water") {
        return Reply::success(world::water_schema());
    }
    if (kind == "character") {
        return Reply::success(world::character_schema());
    }
    if (kind == "face") {
        return Reply::success(world::face_schema());
    }
    if (kind == "creature") {
        return Reply::success(world::creature_schema());
    }
    if (kind == "vehicle") {
        return Reply::success(world::vehicle_schema());
    }
    if (name.empty()) {
        return param_error(code::kInvalidParams, "/name",
                           "name is required when kind is " + quoted(kind));
    }
    if (kind == "component") {
        const ComponentType* type = session.components().find(name);
        if (type == nullptr) {
            return unknown_component(session.components(), name, "/name");
        }
        json::Value schema = component_schema(*type);
        schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
        schema["title"] = name;
        return Reply::success(std::move(schema));
    }
    const Command* command = session.commands().find(name);
    if (command == nullptr) {
        std::vector<std::string_view> names;
        for (const Command& candidate : session.commands().commands()) {
            names.emplace_back(candidate.name);
        }
        std::string message = "unknown command " + quoted(name);
        add_hint(message, name, names);
        return param_error(code::kNotFound, "/name", message);
    }
    return Reply::success(command->params);
}

// ---- Scenes ----

Reply scene_get(Session& session, const json::Value& /*params*/) {
    json::Value result;
    result["path"] = session.scene_path();
    result["scene"] = world::save_scene(session.world());
    return Reply::success(std::move(result));
}

Reply scene_new(Session& session, const json::Value& params) {
    const std::string path = text(params, "path");
    if (!path.empty()) {
        if (auto file = scene_file(session, path); !file) {
            return param_error(file.error(), "/path");
        }
    }
    session.world().clear();
    session.set_scene_path(path);
    json::Value result;
    result["path"] = path;
    return Reply::success(std::move(result));
}

Reply scene_open(Session& session, const json::Value& params) {
    const std::string path = text(params, "path");
    auto file = scene_file(session, path);
    if (!file) {
        return param_error(file.error(), "/path");
    }
    auto contents = platform::read_file(file.value());
    if (!contents) {
        return param_error(contents.error(), "/path");
    }
    auto scene = json::parse(contents.value());
    if (!scene) {
        return param_error(code::kInvalidArgument, "/path",
                           path + " is not valid JSON: " + scene.error().message);
    }
    const auto errors =
        world::validate_scene(session.components(), scene.value(), session.world().file_reader());
    if (!errors.empty()) {
        std::string message =
            path + " is not a valid scene: " +
            (errors.front().path.empty() ? std::string("(root)") : errors.front().path) + ": " +
            errors.front().message;
        if (errors.size() > 1) {
            message += " (and " + std::to_string(errors.size() - 1) + " more errors)";
        }
        json::Value data;
        data["file"] = path;
        data["file_errors"] = errors_json(errors);
        return Reply::failure(code::kInvalidArgument, std::move(message), std::move(data));
    }
    session.world().clear();
    auto loaded = world::load_scene(session.world(), scene.value());
    if (!loaded) {
        return Reply::failure(loaded.error());
    }
    session.set_scene_path(path);
    json::Value result;
    result["path"] = path;
    result["entities"] = loaded.value();
    return Reply::success(std::move(result));
}

Reply scene_save(Session& session, const json::Value& params) {
    std::string path = text(params, "path");
    if (path.empty()) {
        path = session.scene_path();
    }
    if (path.empty()) {
        return param_error(code::kInvalidArgument, "/path",
                           "the scene has no file yet; pass a path such as "
                           "\"scenes/main.scene.json\"");
    }
    auto file = scene_file(session, path);
    if (!file) {
        return param_error(file.error(), "/path");
    }
    if (const json::Value* root = params.find("root"); root != nullptr) {
        const std::string& id = root->as_string();
        if (id.empty()) {
            session.world().set_scene_root({});
        } else if (session.world().find(id) == entt::null) {
            return unknown_entity(session.world(), id, "/root");
        } else if (id.find('/') != std::string::npos) {
            return param_error(code::kInvalidArgument, "/root",
                               quoted(id) + " comes from an instanced scene; the root is an "
                                            "entity of the scene's own");
        } else {
            session.world().set_scene_root(id);
        }
    }
    const std::string contents = json::write(world::save_scene(session.world())) + "\n";
    if (!session.dry_running()) {
        if (auto written = session.write_file(file.value(), contents); !written) {
            return Reply::failure(written.error());
        }
    }
    session.set_scene_path(path);
    json::Value result;
    result["path"] = path;
    result["entities"] = session.world().size();
    if (!session.world().scene_root().empty()) {
        result["root"] = session.world().scene_root();
    }
    return Reply::success(std::move(result));
}

// ---- Entities ----

Reply entity_create(Session& session, const json::Value& params) {
    world::World& world = session.world();
    entt::entity entity = entt::null;
    if (const json::Value* id = params.find("id"); id != nullptr) {
        auto created = world.create(id->as_string());
        if (!created) {
            return param_error(created.error(), "/id");
        }
        entity = created.value();
    } else {
        entity = world.create();
    }
    if (const std::string extends = text(params, "extends"); !extends.empty()) {
        if (auto made = world::instantiate_prefab(world, entity, extends); !made) {
            return param_error(made.error(), "/extends");
        }
    }
    if (const json::Value* components = params.find("components"); components != nullptr) {
        for (const auto& [name, fields] : components->as_object()) {
            const std::string path = member_path("/components", name);
            const ComponentType* type = world.components().find(name);
            if (type == nullptr) {
                return unknown_component(world.components(), name, path);
            }
            if (auto failed = apply_component(world, entity, *type, fields, path)) {
                return std::move(*failed);
            }
        }
    }
    json::Value result;
    result["id"] = world.id_of(entity);
    return Reply::success(std::move(result));
}

json::Value rounded(const json::Value& value);

Reply entity_destroy(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    auto& ecs = world.ecs();
    // An entity's children go with it: the entities in its Transform2D, Widget and ScreenLayer
    // children go too, and theirs, and those its instanced scene brought.
    std::vector<entt::entity> doomed{entity};
    std::unordered_set<entt::entity> seen{entity};
    const std::vector<std::string_view> ids = world.ids();
    for (std::size_t i = 0; i < doomed.size(); ++i) {
        const auto add = [&](const std::vector<entt::entity>& children) {
            for (const entt::entity child : children) {
                if (world.valid(child) && seen.insert(child).second) {
                    doomed.push_back(child);
                }
            }
        };
        if (const auto* transform = ecs.try_get<world::Transform2D>(doomed[i]);
            transform != nullptr) {
            add(transform->children);
        }
        if (const auto* control = ecs.try_get<world::Widget>(doomed[i]); control != nullptr) {
            add(control->children);
        }
        if (const auto* layer = ecs.try_get<world::ScreenLayer>(doomed[i]); layer != nullptr) {
            add(layer->children);
        }
        if (const std::string_view own = world.id_of(doomed[i]); !own.empty()) {
            const std::string prefix = std::string(own) + "/";
            for (auto it = std::ranges::lower_bound(ids, std::string_view(prefix));
                 it != ids.end() && it->starts_with(prefix); ++it) {
                if (const entt::entity part = world.find(*it); seen.insert(part).second) {
                    doomed.push_back(part);
                }
            }
        }
    }
    // They leave the lists of the parents that stay.
    const auto gone = [&](entt::entity child) { return seen.contains(child); };
    for (const auto [other, transform] : ecs.view<world::Transform2D>().each()) {
        if (!seen.contains(other) && std::ranges::any_of(transform.children, gone)) {
            std::erase_if(transform.children, gone);
        }
    }
    for (const auto [other, control] : ecs.view<world::Widget>().each()) {
        if (!seen.contains(other) && std::ranges::any_of(control.children, gone)) {
            std::erase_if(control.children, gone);
        }
    }
    for (const auto [other, layer] : ecs.view<world::ScreenLayer>().each()) {
        if (!seen.contains(other) && std::ranges::any_of(layer.children, gone)) {
            std::erase_if(layer.children, gone);
        }
    }
    json::Value result;
    result["destroyed"] = id;
    if (doomed.size() > 1) {
        json::Array descendants;
        for (std::size_t i = 1; i < doomed.size(); ++i) {
            descendants.emplace_back(std::string(world.id_of(doomed[i])));
        }
        result["descendants"] = std::move(descendants);
    }
    for (const entt::entity each : doomed) {
        world.destroy(each);
    }
    return Reply::success(std::move(result));
}

Reply entity_get(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    std::vector<const ComponentType*> only;
    if (auto failed =
            lookup_components(world.components(), params.find("components"), "/components", only)) {
        return std::move(*failed);
    }
    json::Value result;
    result["id"] = id;
    if (const world::PrefabLink* link = world.prefab_of(entity); link != nullptr) {
        result["extends"] = link->path;
    }
    result["components"] = components_json(world, entity, only, flag(params, "omit_defaults"));
    // An entity inside another's space: its parent and where it is in the world.
    if (const world::Tree2D tree(world); tree.parent(entity) != entt::null) {
        const world::Transform2D placed = tree.global(entity);
        json::Value global;
        global["position"] = rounded(json::Array{placed.position.x, placed.position.y});
        global["rotation"] = rounded(placed.rotation);
        global["scale"] = rounded(json::Array{placed.scale.x, placed.scale.y});
        if (placed.skew != 0.0F) {
            global["skew"] = rounded(placed.skew);
        }
        result["parent"] = std::string(world.id_of(tree.parent(entity)));
        result["global"] = std::move(global);
    }
    return Reply::success(std::move(result));
}

// ---- Prefabs ----

Reply prefab_save(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    const entt::entity entity = session.world().find(id);
    if (entity == entt::null) {
        return unknown_entity(session.world(), id, "/id");
    }
    if (id.find('/') != std::string::npos) {
        return param_error(code::kInvalidArgument, "/id",
                           quoted(id) + " comes from an instanced scene; a prefab file holds an "
                                        "entity of the scene's own");
    }
    if (const world::PrefabLink* link = session.world().prefab_of(entity);
        link != nullptr && link->path.ends_with(world::kSceneSuffix)) {
        return param_error(code::kInvalidArgument, "/id",
                           quoted(id) + " is an instance of " + quoted(link->path) +
                               ", which brings other entities; a prefab file holds one");
    }
    const std::string path = text(params, "path");
    if (!path.ends_with(world::kPrefabSuffix) || path.size() == world::kPrefabSuffix.size()) {
        return param_error(
            code::kInvalidArgument, "/path",
            R"(prefab files end in ".prefab.json", e.g. "prefabs/enemy.prefab.json")");
    }
    auto file = session.resolve_path(path);
    if (!file) {
        return param_error(file.error(), "/path");
    }
    const json::Value prefab = world::save_prefab(session.world(), entity);
    const std::string contents = json::write(prefab) + "\n";
    // Load it as it would be read back, which catches a prefab that would extend itself.
    const world::FileReader& files = session.world().file_reader();
    const world::FileReader read_back = [&](std::string_view name) -> Result<std::string> {
        return name == path ? Result<std::string>(contents) : files(name);
    };
    if (const auto errors = world::validate_prefab(session.components(), prefab, read_back);
        !errors.empty()) {
        return param_error(code::kInvalidArgument, "/path",
                           path + " would not load: " + errors.front().message);
    }
    world::World scratch(session.components());
    scratch.set_file_reader(read_back);
    auto base = world::resolve_prefab(scratch, path);
    SLASH_ASSERT(base.ok(), "a validated prefab failed to resolve");
    if (!session.dry_running()) {
        if (auto written = session.write_file(file.value(), contents); !written) {
            return Reply::failure(written.error());
        }
    }
    // The rest of this command, such as a batch making instances, sees the new prefab.
    session.world().forget_prefabs();
    session.world().cache_prefab(path, std::move(base).value());
    json::Value result;
    result["path"] = path;
    if (const json::Value* extends = prefab.find("extends"); extends != nullptr) {
        result["extends"] = *extends;
    }
    json::Array names;
    for (const auto& type : session.components().types()) {
        if (type->has(session.world(), entity)) {
            names.emplace_back(type->name());
        }
    }
    result["components"] = std::move(names);
    return Reply::success(std::move(result));
}

// ---- Assets ----

Reply asset_list(Session& session, const json::Value& params) {
    const std::string type = text(params, "type");
    // A prefab's references are the entities that extend it.
    std::map<std::string, std::size_t, std::less<>> instances;
    for (const auto [entity, link] : session.world().ecs().view<const world::PrefabLink>().each()) {
        ++instances[link.path];
    }
    json::Array assets;
    for (const asset::Assets::Info& info : session.assets().list()) {
        if (!type.empty() && info.type != type) {
            continue;
        }
        json::Value item;
        item["path"] = info.path;
        item["type"] = info.type;
        item["version"] = info.version;
        std::size_t refs = info.refs;
        if (info.type == world::kPrefabType) {
            const auto it = instances.find(info.path);
            refs = it != instances.end() ? it->second : 0;
        }
        item["refs"] = refs;
        if (info.bytes > 0) {
            item["bytes"] = static_cast<std::int64_t>(info.bytes);
        }
        assets.push_back(std::move(item));
    }
    json::Value result;
    result["assets"] = std::move(assets);
    return Reply::success(std::move(result));
}

// ---- Materials ----

template <std::size_t N>
std::array<float, N> floats(const json::Value& array) {
    std::array<float, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out.at(i) = static_cast<float>(array.as_array()[i].as_double());
    }
    return out;
}

Reply material_eval(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    std::string path = text(params, "path");
    if (id.empty() == path.empty()) {
        return param_error(code::kInvalidParams, "",
                           "give id (an entity with a Sprite2D) or path (a .material.json file)");
    }
    std::string texture;
    std::map<std::string, json::Value> overrides;
    canvas::PixelInputs inputs;
    render::Filter filter = render::Filter::Linear;
    if (!id.empty()) {
        const world::World& world = session.world();
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            return unknown_entity(world, id, "/id");
        }
        const auto* sprite = world.ecs().try_get<world::Sprite2D>(entity);
        if (sprite == nullptr) {
            return param_error(code::kInvalidParams, "/id", quoted(id) + " has no Sprite2D");
        }
        path = sprite->material;
        texture = sprite->texture;
        overrides = sprite->material_params;
        inputs.color = {sprite->tint.x, sprite->tint.y, sprite->tint.z, sprite->tint.w};
        if (sprite->filter == "nearest") {
            filter = render::Filter::Nearest;
        }
    }
    if (const json::Value* value = params.find("texture"); value != nullptr) {
        texture = value->as_string();
    }
    if (const json::Value* value = params.find("params"); value != nullptr) {
        for (const auto& [name, param] : value->as_object()) {
            overrides.insert_or_assign(name, param);
        }
    }
    if (const json::Value* value = params.find("color"); value != nullptr) {
        inputs.color = floats<4>(*value);
    }
    if (const json::Value* value = params.find("frag_coord"); value != nullptr) {
        inputs.frag_coord = floats<2>(*value);
    }
    const json::Value* time = params.find("time");

    const canvas::CanvasMaterial plain; // no graph: the texture times the color
    asset::Handle<canvas::CanvasMaterial> loaded;
    if (!path.empty()) {
        auto handle = session.assets().load<canvas::CanvasMaterial>(path);
        if (!handle) {
            return param_error(handle.error(), id.empty() ? "/path" : "/id");
        }
        loaded = std::move(handle).value();
    }
    std::string failed;
    auto instance = canvas::instantiate(loaded ? *loaded : plain, overrides,
                                        time != nullptr ? time->as_double() : 0.0, &failed);
    if (!instance) {
        // A param given here, or one of the entity's material_params.
        const json::Value* given = params.find("params");
        if (given != nullptr && given->find(failed) != nullptr) {
            return param_error(instance.error(), "/params/" + json::pointer_escape(failed));
        }
        return param_error(make_error(instance.error().code, "material_params/" + failed + ": " +
                                                                 instance.error().message),
                           "/id");
    }
    if (loaded && !instance.value().compiled) {
        auto compiled = canvas::compile_material_shader(
            *loaded, [&](std::string_view file) -> Result<std::string> {
                if (file.ends_with(procedural::kTextureSuffix)) {
                    return session.assets().read(file, "texture_graph");
                }
                auto source = session.assets().load<std::string>(file);
                if (!source) {
                    return source.error();
                }
                return *source.value();
            });
        if (!compiled) {
            return param_error(compiled.error(), id.empty() ? "/path" : "/id");
        }
        instance.value().compiled = std::move(compiled).value();
    }
    std::vector<std::array<float, 2>> uvs;
    for (const json::Value& uv : params.find("uv")->as_array()) {
        uvs.push_back(floats<2>(uv));
    }
    std::vector<asset::Handle<render::Image>> images;
    auto colors = canvas::evaluate(
        instance.value(), texture, filter, inputs, uvs,
        [&](const std::string& image_path) -> Result<const render::Image*> {
            auto image = session.assets().load<render::Image>(image_path);
            if (!image) {
                return make_error(image.error().code, image_path + ": " + image.error().message);
            }
            images.push_back(std::move(image).value());
            return images.back().get();
        });
    if (!colors) {
        return Reply::failure(colors.error());
    }
    json::Array out;
    for (const std::array<float, 4>& color : colors.value()) {
        json::Array channels;
        for (const float channel : color) {
            // Three decimals are finer than 8-bit color.
            channels.emplace_back(std::round(static_cast<double>(channel) * 1000.0) / 1000.0);
        }
        out.emplace_back(std::move(channels));
    }
    json::Value result;
    result["colors"] = std::move(out);
    return Reply::success(std::move(result));
}

// ---- Animations ----

// A number as JSON, with no ".0" on whole ones.
json::Value short_number(double value) {
    constexpr double kWhole = 1.0e15;
    if (value == std::floor(value) && std::abs(value) < kWhole) {
        return static_cast<std::int64_t>(value);
    }
    return value;
}

// Numbers rounded to four decimals, finer than a pixel or a degree, so replies stay short.
json::Value rounded(const json::Value& value) {
    constexpr double kScale = 10000.0;
    if (value.is_number() && !value.is_int()) {
        return short_number(std::round(value.as_double() * kScale) / kScale);
    }
    if (value.is_array()) {
        json::Array out;
        out.reserve(value.size());
        for (const json::Value& item : value.as_array()) {
            out.push_back(rounded(item));
        }
        return out;
    }
    if (value.is_object()) {
        json::Value out = json::Object{};
        for (const auto& [name, item] : value.as_object()) {
            out[name] = rounded(item);
        }
        return out;
    }
    return value;
}

Reply animation_eval(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    std::string path = text(params, "path");
    std::string name = text(params, "animation");
    if (id.empty() == path.empty()) {
        return param_error(code::kInvalidParams, "",
                           "give id (an entity with an Animator) or path (a .anim.json "
                           "file)");
    }
    if (!id.empty()) {
        const world::World& world = session.world();
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            return unknown_entity(world, id, "/id");
        }
        const auto* player = world.ecs().try_get<world::Animator>(entity);
        if (player == nullptr || player->library.empty()) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id) + (player == nullptr ? " has no Animator"
                                                               : "'s Animator has no library"));
        }
        path = player->library;
        if (name.empty()) {
            name = player->animation;
        }
    }
    auto library = session.assets().load<animation::AnimationLibrary>(path);
    if (!library) {
        return param_error(library.error(), id.empty() ? "/path" : "/id");
    }
    const auto& animations = library.value()->animations;
    const auto found = animations.find(name);
    if (found == animations.end()) {
        std::vector<std::string_view> names;
        names.reserve(animations.size());
        for (const auto& [each, animation] : animations) {
            names.emplace_back(each);
        }
        if (name.empty()) {
            std::string message = "name one of " + path + "'s animations:";
            for (const std::string_view each : names) {
                message += (each == names.front() ? " " : ", ") + quoted(each);
            }
            return param_error(code::kInvalidParams, "/animation", message);
        }
        std::string message = path + " has no animation " + quoted(name);
        add_hint(message, name, names);
        return param_error(code::kNotFound, "/animation", message);
    }
    const animation::Animation& animation = found->second;

    std::vector<double> times;
    const json::Array& given_times = params.find("times")->as_array();
    for (std::size_t i = 0; i < given_times.size(); ++i) {
        const double time = given_times[i].as_double();
        if (time > animation.length) {
            return param_error(
                code::kInvalidParams, "/times/" + std::to_string(i),
                json::write(short_number(time), json::Style::Compact) +
                    " is past the animation's length, " +
                    json::write(short_number(animation.length), json::Style::Compact));
        }
        times.push_back(time);
    }
    // A track's name in the result: its path, after its target's name and ':' if it has one, as in
    // "Entity:property".
    const auto track_name = [](const animation::Track& track) {
        return track.target.empty() ? track.path : track.target + ":" + track.path;
    };
    std::vector<std::string> paths; // and node tracks' nodes
    for (const animation::Track& track : animation.tracks) {
        if (!track.path.empty()) {
            paths.push_back(track_name(track));
        } else if (!track.node.empty() && std::ranges::find(paths, track.node) == paths.end()) {
            paths.push_back(track.node);
        }
    }
    std::set<std::string, std::less<>> wanted;
    if (const json::Value* only = params.find("tracks"); only != nullptr) {
        const json::Array& items = only->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string& track = items[i].as_string();
            if (std::ranges::find(paths, track) == paths.end()) {
                std::string message = name + " has no value or node track " + quoted(track);
                add_hint(message, track, paths);
                return param_error(code::kNotFound, "/tracks/" + std::to_string(i), message);
            }
            wanted.insert(track);
        }
    }

    json::Value tracks = json::Object{};
    json::Value nodes = json::Object{};
    for (const animation::Track& track : animation.tracks) {
        if (!track.node.empty() && (wanted.empty() || wanted.contains(track.node))) {
            json::Array values;
            values.reserve(times.size());
            for (const double time : times) {
                values.push_back(rounded(animation::sample_node(animation, track, time)));
            }
            nodes[track.node][std::string(animation::node_property_name(track.property))] =
                std::move(values);
            continue;
        }
        if (track.path.empty() || (!wanted.empty() && !wanted.contains(track_name(track)))) {
            continue;
        }
        auto target = animation::resolve_target(track.path, session.components());
        if (!target) {
            return Reply::failure(code::kInvalidArgument, path + ": " + track.path + ": " +
                                                              target.error().message +
                                                              "; fix the file, then retry");
        }
        const bool discrete =
            track.update == animation::UpdateMode::Discrete ||
            (track.update == animation::UpdateMode::Auto && target.value().discrete);
        json::Array values;
        values.reserve(times.size());
        for (const double time : times) {
            values.push_back(rounded(animation::sample(animation, track, time, discrete)));
        }
        tracks[track_name(track)] = std::move(values);
    }
    json::Value result;
    result["length"] = short_number(animation.length);
    result["loop"] = animation::loop_mode_name(animation.loop);
    result["tracks"] = std::move(tracks);
    if (!nodes.as_object().empty()) {
        result["nodes"] = std::move(nodes);
    }
    return Reply::success(std::move(result));
}

Reply animation_seek(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    world::World& world = session.world();
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* player = world.ecs().try_get<world::Animator>(entity);
    if (player == nullptr || player->library.empty()) {
        return param_error(
            code::kInvalidParams, "/id",
            quoted(id) + (player == nullptr ? " has no Animator" : "'s Animator has no library"));
    }
    const std::string marker = text(params, "marker");
    const json::Value* time_param = params.find("time");
    if ((time_param == nullptr) == marker.empty()) {
        return param_error(code::kInvalidParams, "", "give time (seconds) or marker");
    }
    std::string name = text(params, "animation");
    if (name.empty()) {
        name = player->animation;
    }
    const std::string path = player->library;
    double time = time_param != nullptr ? time_param->as_double() : 0.0;
    double length = 0.0;
    if (path.ends_with(animation::kAnimationSuffix)) {
        // Checked here, so each error points at the param that is wrong.
        auto library = session.assets().load<animation::AnimationLibrary>(path);
        if (!library) {
            return param_error(library.error(), "/id");
        }
        const auto& animations = library.value()->animations;
        const auto found = animations.find(name);
        if (found == animations.end()) {
            std::vector<std::string_view> names;
            names.reserve(animations.size());
            for (const auto& [each, animation] : animations) {
                names.emplace_back(each);
            }
            std::string message = path + " has no animation " + quoted(name);
            add_hint(message, name, names);
            return param_error(code::kNotFound, "/animation", message);
        }
        const animation::Animation& animation = found->second;
        if (!marker.empty()) {
            const auto at = animation.markers.find(marker);
            if (at == animation.markers.end()) {
                std::vector<std::string_view> names;
                names.reserve(animation.markers.size());
                for (const auto& [each, seconds] : animation.markers) {
                    names.emplace_back(each);
                }
                std::string message = name + " has no marker " + quoted(marker);
                if (names.empty()) {
                    message += "; it has none";
                }
                add_hint(message, marker, names);
                return param_error(code::kNotFound, "/marker", message);
            }
            time = at->second;
        }
        length = animation.length;
        if (time > length) {
            return param_error(code::kInvalidParams, "/time",
                               json::write(short_number(time), json::Style::Compact) +
                                   " is past the animation's length, " +
                                   json::write(short_number(length), json::Style::Compact));
        }
    } else if (!marker.empty()) {
        return param_error(code::kInvalidParams, "/marker",
                           "markers are in .anim.json files; " + path + " is a model");
    }
    if (auto sought = animation::seek(world, session.assets(), entity, time, name); !sought) {
        return param_error(sought.error(), "/id");
    }
    json::Value result;
    result["animation"] = name;
    result["time"] = short_number(time);
    return Reply::success(std::move(result));
}

// An entity's AnimationGraph and the tree its tree_root loads.
struct TreeTarget {
    entt::entity entity = entt::null;
    asset::Handle<animation::AnimationTreeResource> tree;
};

std::optional<Reply> find_tree(Session& session, const std::string& id, TreeTarget& out) {
    const world::World& world = session.world();
    out.entity = world.find(id);
    if (out.entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* tree = world.ecs().try_get<world::AnimationGraph>(out.entity);
    if (tree == nullptr || tree->root.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + (tree == nullptr ? " has no AnimationGraph"
                                                         : "'s AnimationGraph has no root"));
    }
    auto loaded = session.assets().load<animation::AnimationTreeResource>(tree->root);
    if (!loaded) {
        return param_error(code::kInvalidArgument, "/id",
                           tree->root + ": " + loaded.error().message);
    }
    out.tree = std::move(loaded).value();
    return std::nullopt;
}

Reply animation_tree(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    const std::string path = text(params, "path");
    if (id.empty() == path.empty()) {
        return param_error(code::kInvalidParams, "",
                           "give id (an entity with an AnimationGraph) or path (a .animtree.json "
                           "file)");
    }
    TreeTarget target;
    const world::AnimationGraph* component = nullptr;
    if (!id.empty()) {
        if (auto failed = find_tree(session, id, target)) {
            return std::move(*failed);
        }
        component = &session.world().ecs().get<world::AnimationGraph>(target.entity);
    } else {
        auto loaded = session.assets().load<animation::AnimationTreeResource>(path);
        if (!loaded) {
            return param_error(loaded.error(), "/path");
        }
        target.tree = std::move(loaded).value();
    }
    json::Value inputs = json::Object{};
    json::Value state = json::Object{};
    for (const animation::TreeParameter& parameter : animation::tree_parameters(*target.tree)) {
        const json::Object* values = nullptr;
        if (component != nullptr) {
            values = parameter.input ? &component->parameters : &component->state;
        }
        const json::Value* value = &parameter.default_value;
        if (values != nullptr) {
            if (const auto set = values->find(parameter.key); set != values->end()) {
                value = &set->second;
            }
        }
        if (!parameter.input) {
            // Each node's timings are left out: playing has the animations' times.
            if (component != nullptr && !parameter.name.starts_with("current_")) {
                state[parameter.key] = rounded(*value);
            }
            continue;
        }
        json::Value each;
        if (component != nullptr) {
            each["value"] = rounded(*value);
        }
        each["default"] = rounded(parameter.default_value);
        each["doc"] = parameter.doc;
        inputs[parameter.key] = std::move(each);
    }
    json::Value result;
    result["parameters"] = std::move(inputs);
    if (component != nullptr) {
        result["state"] = std::move(state);
        json::Array playing;
        for (const world::TreeAnimation& each : component->playing) {
            json::Value item;
            item["animation"] = each.animation;
            item["time"] = rounded(each.time);
            item["weight"] = rounded(static_cast<double>(each.weight));
            playing.push_back(std::move(item));
        }
        result["playing"] = std::move(playing);
        if (!component->invalid.empty()) {
            result["invalid"] = component->invalid;
        }
    }
    return Reply::success(std::move(result));
}

Reply animation_set_parameters(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    TreeTarget target;
    if (auto failed = find_tree(session, id, target)) {
        return std::move(*failed);
    }
    const std::vector<animation::TreeParameter> parameters =
        animation::tree_parameters(*target.tree);
    std::vector<std::string_view> keys;
    for (const animation::TreeParameter& parameter : parameters) {
        if (parameter.input) {
            keys.emplace_back(parameter.key);
        }
    }
    // Checked first, so a bad value changes nothing.
    const json::Object& given = params.find("parameters")->as_object();
    for (const auto& [key, value] : given) {
        const std::string at = member_path("/parameters", key);
        const auto found = std::ranges::find(parameters, key, &animation::TreeParameter::key);
        if (found == parameters.end()) {
            std::string message = "the tree has no parameter " + quoted(key);
            add_hint(message, key, keys);
            return param_error(code::kNotFound, at, message);
        }
        if (!found->input) {
            return param_error(code::kInvalidParams, at,
                               quoted(key) + " is set by the tree as it plays, not by callers");
        }
        if (value.is_null()) {
            continue;
        }
        if (const std::string error = animation::check_parameter(*target.tree, *found, value);
            !error.empty()) {
            return param_error(code::kInvalidParams, at, error);
        }
    }
    auto& tree = session.world().ecs().get<world::AnimationGraph>(target.entity);
    json::Value changed = json::Object{};
    for (const auto& [key, value] : given) {
        const auto set = tree.parameters.find(key);
        if (value.is_null()) {
            if (set != tree.parameters.end()) {
                tree.parameters.erase(set);
                changed[key] = nullptr;
            }
        } else if (set == tree.parameters.end() || !(set->second == value)) {
            tree.parameters[key] = value;
            changed[key] = value;
        }
    }
    json::Value result;
    result["id"] = id;
    result["changed"] = std::move(changed);
    return Reply::success(std::move(result));
}

// ---- Tile maps ----

// The most cells one tilemap command takes.
constexpr std::int64_t kMaxTileCells = 65536;

// An entity's TileLayer2D, the tile set it draws from and its cells.
struct LayerTarget {
    entt::entity entity = entt::null;
    asset::Handle<canvas::TileSet> set;
    canvas::Cells cells;
};

std::optional<Reply> find_layer(Session& session, const std::string& id, LayerTarget& out) {
    world::World& world = session.world();
    out.entity = world.find(id);
    if (out.entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* layer = world.ecs().try_get<world::TileLayer2D>(out.entity);
    if (layer == nullptr || layer->tile_set.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + (layer == nullptr ? " has no TileLayer2D"
                                                          : "'s TileLayer2D has no tile_set"));
    }
    auto set = session.assets().load<canvas::TileSet>(layer->tile_set);
    if (!set) {
        return param_error(set.error(), "/id");
    }
    auto cells = canvas::decode_cells(*layer, *set.value());
    if (!cells) {
        return param_error(code::kInvalidArgument, "/id",
                           quoted(id) + "'s TileLayer2D" + cells.error().message);
    }
    out.set = std::move(set).value();
    out.cells = std::move(cells).value();
    return std::nullopt;
}

// The cells a tilemap command names, as "cells" or "rect".
std::optional<Reply> target_cells(const json::Value& params, std::vector<Vec2i>& out) {
    const json::Value* cells = params.find("cells");
    const json::Value* rect = params.find("rect");
    if ((cells == nullptr) == (rect == nullptr)) {
        return param_error(code::kInvalidParams, "",
                           "give cells, a list of [column, row], or rect, [column, row, width, "
                           "height]");
    }
    if (cells != nullptr) {
        for (const json::Value& cell : cells->as_array()) {
            out.push_back({static_cast<int>(cell.as_array()[0].as_int()),
                           static_cast<int>(cell.as_array()[1].as_int())});
        }
        return std::nullopt;
    }
    const json::Array& box = rect->as_array();
    const std::int64_t x = box[0].as_int();
    const std::int64_t y = box[1].as_int();
    const std::int64_t width = box[2].as_int();
    const std::int64_t height = box[3].as_int();
    if (width * height > kMaxTileCells) {
        return param_error(code::kInvalidParams, "/rect",
                           "covers " + std::to_string(width * height) + " cells; the most is " +
                               std::to_string(kMaxTileCells));
    }
    if (x + width - 1 > canvas::kMaxCell || y + height - 1 > canvas::kMaxCell) {
        return param_error(code::kInvalidParams, "/rect",
                           "reaches past 32767, the last column or row cells can be in");
    }
    for (std::int64_t row = y; row < y + height; ++row) {
        for (std::int64_t column = x; column < x + width; ++column) {
            out.push_back({static_cast<int>(column), static_cast<int>(row)});
        }
    }
    return std::nullopt;
}

// Writes cells back into the entity's layer after a change.
void store_cells(Session& session, const LayerTarget& target) {
    auto& layer = session.world().ecs().get<world::TileLayer2D>(target.entity);
    canvas::encode_cells(target.cells, *target.set, layer);
}

json::Value changed_json(const std::string& id, std::size_t changed) {
    json::Value result;
    result["id"] = id;
    result["changed"] = changed;
    return result;
}

Reply tilemap_set(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    LayerTarget target;
    if (auto failed = find_layer(session, id, target)) {
        return std::move(*failed);
    }
    std::vector<Vec2i> cells;
    if (auto failed = target_cells(params, cells)) {
        return std::move(*failed);
    }
    const json::Value& tile = *params.find("tile");
    std::optional<canvas::TileRef> ref;
    if (!tile.is_null()) {
        auto found = canvas::find_tile(*target.set, tile.as_string());
        if (!found) {
            return param_error(found.error(), "/tile");
        }
        ref = std::move(found).value();
    }
    std::size_t changed = 0;
    for (const Vec2i cell : cells) {
        if (!ref) {
            changed += target.cells.erase(cell);
            continue;
        }
        const auto it = target.cells.find(cell);
        if (it == target.cells.end() || !(it->second == *ref)) {
            target.cells.insert_or_assign(cell, *ref);
            ++changed;
        }
    }
    if (changed > 0) {
        store_cells(session, target);
    }
    return Reply::success(changed_json(id, changed));
}

Reply tilemap_paint(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    LayerTarget target;
    if (auto failed = find_layer(session, id, target)) {
        return std::move(*failed);
    }
    std::vector<Vec2i> cells;
    if (auto failed = target_cells(params, cells)) {
        return std::move(*failed);
    }
    const canvas::TileSet& set = *target.set;
    const json::Value& name = *params.find("terrain");
    int terrain = -1;
    if (!name.is_null()) {
        terrain = set.terrain(name.as_string());
        if (terrain < 0) {
            if (set.terrains.empty()) {
                return param_error(code::kNotFound, "/terrain",
                                   "the tile set has no terrains; its terrain_sets name them");
            }
            std::vector<std::string_view> names;
            names.reserve(set.terrains.size());
            for (const canvas::Terrain& each : set.terrains) {
                names.emplace_back(each.name);
            }
            std::string message = "the tile set has no terrain " + quoted(name.as_string());
            add_hint(message, name.as_string(), names);
            return param_error(code::kNotFound, "/terrain", message);
        }
    }
    auto changed = canvas::paint_terrain(target.cells, set, cells, terrain);
    if (!changed) {
        return param_error(changed.error(), "/terrain");
    }
    if (changed.value() > 0) {
        store_cells(session, target);
    }
    return Reply::success(changed_json(id, changed.value()));
}

// The terrain a band of tilemap.generate paints, by name, or the reply to fail with.
std::optional<Reply> band_terrain(const canvas::TileSet& set, const json::Value& name,
                                  const std::string& at, int& out) {
    out = -1;
    if (name.is_null()) {
        return std::nullopt;
    }
    out = set.terrain(name.as_string());
    if (out >= 0) {
        return std::nullopt;
    }
    if (set.terrains.empty()) {
        return param_error(code::kNotFound, at,
                           "the tile set has no terrains; its terrain_sets name them");
    }
    std::vector<std::string_view> names;
    names.reserve(set.terrains.size());
    for (const canvas::Terrain& each : set.terrains) {
        names.emplace_back(each.name);
    }
    std::string message = "the tile set has no terrain " + quoted(name.as_string());
    add_hint(message, name.as_string(), names);
    return param_error(code::kNotFound, at, message);
}

// Fills a rect of a TileLayer2D by noise: each cell takes the first band whose "below" its
// noise value, 0 to 1, is under, and each band's terrain is painted on its cells in turn, as
// tilemap.paint paints, or its tile set.
Reply tilemap_generate(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    LayerTarget target;
    if (auto failed = find_layer(session, id, target)) {
        return std::move(*failed);
    }
    std::vector<Vec2i> cells;
    if (auto failed = target_cells(params, cells)) {
        return std::move(*failed);
    }
    NoiseSource source;
    if (auto failed = read_noise_source(session, *params.find("noise"), "/noise", source)) {
        return std::move(*failed);
    }
    const canvas::TileSet& set = *target.set;
    struct Band {
        float below = std::numeric_limits<float>::infinity();
        bool is_terrain = false;
        int terrain = -1;
        std::optional<canvas::TileRef> tile;
        std::vector<Vec2i> cells;
    };
    std::vector<Band> bands;
    const json::Array& given = params.find("bands")->as_array();
    for (std::size_t i = 0; i < given.size(); ++i) {
        const json::Value& item = given[i];
        const std::string at = "/bands/" + std::to_string(i);
        Band band;
        const json::Value* terrain = item.find("terrain");
        const json::Value* tile = item.find("tile");
        if ((terrain == nullptr) == (tile == nullptr)) {
            return param_error(code::kInvalidParams, at,
                               "give terrain, a terrain to paint, or tile, a tile to set");
        }
        if (const json::Value* below = item.find("below"); below != nullptr) {
            band.below = static_cast<float>(below->as_double());
            if (!bands.empty() && band.below <= bands.back().below) {
                return param_error(code::kInvalidParams, at + "/below",
                                   "bands go from low to high: this is not above the band "
                                   "before's");
            }
        } else if (i + 1 < given.size()) {
            return param_error(code::kInvalidParams, at,
                               "only the last band may leave out below, taking the rest");
        }
        if (terrain != nullptr) {
            band.is_terrain = true;
            if (auto failed = band_terrain(set, *terrain, at + "/terrain", band.terrain)) {
                return std::move(*failed);
            }
        } else if (!tile->is_null()) {
            auto found = canvas::find_tile(set, tile->as_string());
            if (!found) {
                return param_error(found.error(), at + "/tile");
            }
            band.tile = std::move(found).value();
        }
        bands.push_back(std::move(band));
    }
    const json::Array& rect = params.find("rect")->as_array();
    const int x = static_cast<int>(rect[0].as_int());
    const int y = static_cast<int>(rect[1].as_int());
    const int width = static_cast<int>(rect[2].as_int());
    const int height = static_cast<int>(rect[3].as_int());
    const std::vector<float> values = sample_noise_source(source, x, y, width, height);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        for (Band& band : bands) {
            if (values[i] < band.below) {
                band.cells.push_back(cells[i]);
                break;
            }
        }
    }
    std::size_t changed = 0;
    json::Array counts;
    for (const Band& band : bands) {
        counts.emplace_back(band.cells.size());
        if (band.cells.empty()) {
            continue;
        }
        if (band.is_terrain) {
            auto painted = canvas::paint_terrain(target.cells, set, band.cells, band.terrain);
            if (!painted) {
                return param_error(painted.error(), "/bands");
            }
            changed += painted.value();
            continue;
        }
        for (const Vec2i cell : band.cells) {
            if (!band.tile) {
                changed += target.cells.erase(cell);
                continue;
            }
            const auto it = target.cells.find(cell);
            if (it == target.cells.end() || !(it->second == *band.tile)) {
                target.cells.insert_or_assign(cell, *band.tile);
                ++changed;
            }
        }
    }
    if (changed > 0) {
        store_cells(session, target);
    }
    json::Value result = changed_json(id, changed);
    result["bands"] = std::move(counts);
    return Reply::success(std::move(result));
}

Reply tilemap_get(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    LayerTarget target;
    if (auto failed = find_layer(session, id, target)) {
        return std::move(*failed);
    }
    const auto& layer = session.world().ecs().get<world::TileLayer2D>(target.entity);
    json::Value result;
    const json::Value* rect = params.find("rect");
    if (const json::Value* asked = params.find("cells"); asked != nullptr) {
        if (rect != nullptr) {
            return param_error(code::kInvalidParams, "/rect",
                               "give cells, for their tiles and custom data, or rect, for rows");
        }
        // Each cell's tile and its value in every custom data layer.
        const canvas::TileSet& set = *target.set;
        json::Array out;
        for (const json::Value& cell : asked->as_array()) {
            const Vec2i at{static_cast<int>(cell.as_array()[0].as_int()),
                           static_cast<int>(cell.as_array()[1].as_int())};
            json::Value item;
            item["cell"] = json::Array{at.x, at.y};
            const auto it = target.cells.find(at);
            if (it == target.cells.end()) {
                item["tile"] = nullptr;
                out.push_back(std::move(item));
                continue;
            }
            item["tile"] = canvas::tile_text(set, it->second);
            if (!set.custom_data_layers.empty()) {
                json::Value data = json::Object{};
                for (const canvas::CustomDataLayer& data_layer : set.custom_data_layers) {
                    data[data_layer.name] =
                        set.custom_data(it->second, data_layer.name).value_or(nullptr);
                }
                item["data"] = std::move(data);
            }
            out.push_back(std::move(item));
        }
        result["cells"] = std::move(out);
        return Reply::success(std::move(result));
    }
    if (rect == nullptr) {
        result["origin"] = json::Array{layer.origin.x, layer.origin.y};
        result["legend"] = json::Object{};
        for (const auto& [key, tile] : layer.legend) {
            result["legend"][key] = tile;
        }
        json::Array rows;
        for (const std::string& row : layer.rows) {
            rows.emplace_back(row);
        }
        result["rows"] = std::move(rows);
        return Reply::success(std::move(result));
    }
    std::vector<Vec2i> cells;
    if (auto failed = target_cells(params, cells)) {
        return std::move(*failed);
    }
    // The layer's own keys, the first for each tile.
    const canvas::TileSet& set = *target.set;
    std::map<std::string, std::string, std::less<>> key_of;
    std::size_t length = 1;
    for (const auto& [key, tile] : layer.legend) {
        length = key.size();
        if (auto found = canvas::find_tile(set, tile); found) {
            key_of.try_emplace(canvas::tile_text(set, found.value()), key);
        }
    }
    const json::Array& box = rect->as_array();
    const auto x = static_cast<int>(box[0].as_int());
    const auto y = static_cast<int>(box[1].as_int());
    const auto width = static_cast<int>(box[2].as_int());
    const auto height = static_cast<int>(box[3].as_int());
    json::Value legend = json::Object{};
    json::Array rows;
    for (int row = y; row < y + height; ++row) {
        std::string line;
        for (int column = x; column < x + width; ++column) {
            const auto it = target.cells.find(Vec2i{column, row});
            if (it == target.cells.end()) {
                line.append(length, '.');
                continue;
            }
            const std::string text = canvas::tile_text(set, it->second);
            const std::string& key = key_of.at(text);
            legend[key] = text;
            line += key;
        }
        line.erase(line.find_last_not_of('.') + 1);
        rows.emplace_back(std::move(line));
    }
    result["origin"] = json::Array{x, y};
    result["legend"] = std::move(legend);
    result["rows"] = std::move(rows);
    return Reply::success(std::move(result));
}

// Cells to the points at their centers, or points to the cells they are in, through the layer's
// transform.
Reply tilemap_convert(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    LayerTarget target;
    if (auto failed = find_layer(session, id, target)) {
        return std::move(*failed);
    }
    const json::Value* cells = params.find("cells");
    const json::Value* points = params.find("points");
    if (cells == nullptr && points == nullptr) {
        return param_error(code::kInvalidParams, "",
                           "give cells, a list of [column, row], or points, a list of [x, y]");
    }
    const world::Affine2D transform = world::Tree2D(session.world()).global_affine(target.entity);
    json::Value result;
    if (cells != nullptr) {
        json::Array centers;
        for (const json::Value& cell : cells->as_array()) {
            const Vec2i at{static_cast<int>(cell.as_array()[0].as_int()),
                           static_cast<int>(cell.as_array()[1].as_int())};
            const Vec2 point = transform.apply(canvas::map_to_local(*target.set, at));
            centers.push_back(rounded(json::Array{point.x, point.y}));
        }
        result["points"] = std::move(centers);
    }
    if (points != nullptr) {
        const world::Affine2D to_layer = transform.inverse();
        json::Array found;
        for (const json::Value& point : points->as_array()) {
            const auto at = floats<2>(point);
            const Vec2i cell = canvas::local_to_map(*target.set, to_layer.apply({at[0], at[1]}));
            found.emplace_back(json::Array{cell.x, cell.y});
        }
        result["cells"] = std::move(found);
    }
    return Reply::success(std::move(result));
}

// ---- Physics ----

json::Value point_value(Vec2 point) {
    return rounded(json::Array{point.x, point.y});
}

json::Value point_value(Vec3 point) {
    return rounded(json::Array{point.x, point.y, point.z});
}

Vec3 vec3_of(const json::Value& value) {
    const auto xyz = floats<3>(value);
    return {xyz[0], xyz[1], xyz[2]};
}

Vec2 vec2_of(const json::Value& value) {
    const auto xy = floats<2>(value);
    return {xy[0], xy[1]};
}

json::Value id_array(const world::World& world, const std::vector<entt::entity>& entities) {
    json::Array ids;
    for (const entt::entity entity : entities) {
        ids.emplace_back(world.id_of(entity));
    }
    return ids;
}

// The filter a physics query's params describe, or the error for an unknown excluded ID.
template <typename Filter>
std::optional<Reply> query_filter(const world::World& world, const json::Value& params,
                                  Filter& filter) {
    if (const json::Value* mask = params.find("collision_mask"); mask != nullptr) {
        filter.collision_mask = static_cast<std::uint32_t>(mask->as_int());
    }
    if (const json::Value* bodies = params.find("collide_with_bodies"); bodies != nullptr) {
        filter.collide_with_bodies = bodies->as_bool();
    }
    if (const json::Value* areas = params.find("collide_with_areas"); areas != nullptr) {
        filter.collide_with_areas = areas->as_bool();
    }
    if (const json::Value* exclude = params.find("exclude"); exclude != nullptr) {
        for (std::size_t i = 0; i < exclude->size(); ++i) {
            const std::string& id = exclude->as_array()[i].as_string();
            const entt::entity entity = world.find(id);
            if (entity == entt::null) {
                return unknown_entity(world, id, item_path("/exclude", i));
            }
            filter.exclude.push_back(entity);
        }
    }
    return std::nullopt;
}

// physics.raycast with [x, y, z] points, in 3D physics.
Reply physics_raycast_3d(Session& session, const json::Value& params) {
    world::World& world = session.world();
    physics3d::QueryFilter filter;
    if (auto failed = query_filter(world, params, filter)) {
        return std::move(*failed);
    }
    const auto hit = physics3d::raycast(world, vec3_of(*params.find("from")),
                                        vec3_of(*params.find("to")), filter);
    json::Value result;
    if (!hit) {
        result["hit"] = nullptr;
        return Reply::success(std::move(result));
    }
    json::Value& found = result["hit"];
    found["id"] = world.id_of(hit->entity);
    found["point"] = point_value(hit->point);
    found["normal"] = point_value(hit->normal);
    found["fraction"] = rounded(hit->fraction);
    if (!hit->surface.empty()) {
        found["surface"] = hit->surface;
    }
    // A Foliage3D's instance hit, as its group and index.
    if (hit->cell && world.ecs().all_of<world::Foliage3D>(hit->entity)) {
        found["instance"] = json::Array{hit->cell->x, hit->cell->y};
    } else if (hit->cell) {
        // A BlockMap3D's cell hit and the item in it.
        found["cell"] = json::Array{hit->cell->x, hit->cell->y, hit->cell->z};
        const auto* map = world.ecs().try_get<const world::BlockMap3D>(hit->entity);
        auto cells = map != nullptr ? scene3d::decode_grid_cells(*map)
                                    : make_error(ErrorCode::NotFound, "no BlockMap3D");
        if (cells && cells.value().contains(*hit->cell)) {
            found["item"] = cells.value().at(*hit->cell).item;
        }
    }
    return Reply::success(std::move(result));
}

Reply physics_raycast(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::size_t dimensions = params.find("from")->size();
    if (params.find("to")->size() != dimensions) {
        return param_error(code::kInvalidParams, "/to",
                           "from and to need the same number of coordinates");
    }
    if (dimensions == 3) {
        return physics_raycast_3d(session, params);
    }
    physics2d::QueryFilter filter;
    if (auto failed = query_filter(world, params, filter)) {
        return std::move(*failed);
    }
    const auto from = floats<2>(*params.find("from"));
    const auto to = floats<2>(*params.find("to"));
    const auto hit = physics2d::raycast(world, {from[0], from[1]}, {to[0], to[1]}, filter);
    json::Value result;
    if (!hit) {
        result["hit"] = nullptr;
        return Reply::success(std::move(result));
    }
    json::Value& found = result["hit"];
    found["id"] = world.id_of(hit->entity);
    found["point"] = point_value(hit->point);
    found["normal"] = point_value(hit->normal);
    found["fraction"] = rounded(hit->fraction);
    if (!hit->surface.empty()) {
        found["surface"] = hit->surface;
    }
    // A Foliage2D's instance hit, as its group and index, or a TileLayer2D's cell.
    if (hit->cell && world.ecs().all_of<world::Foliage2D>(hit->entity) &&
        !world.ecs().all_of<world::TileLayer2D>(hit->entity)) {
        found["instance"] = json::Array{hit->cell->x, hit->cell->y};
    } else if (hit->cell) {
        found["cell"] = json::Array{hit->cell->x, hit->cell->y};
    }
    return Reply::success(std::move(result));
}

constexpr std::array<std::string_view, 7> kShapes3D{
    "box", "sphere", "capsule", "cylinder", "convex_polygon", "concave_polygon", "world_boundary"};

// Whether physics.overlap's params ask about 3D physics: a point or position of three
// coordinates, a rotation of three angles or a shape only 3D physics has.
bool overlap_in_3d(const json::Value& params) {
    if (const json::Value* point = params.find("point"); point != nullptr) {
        return point->size() == 3;
    }
    if (const json::Value* position = params.find("position"); position != nullptr) {
        return position->size() == 3;
    }
    if (const json::Value* rotation = params.find("rotation"); rotation != nullptr) {
        return rotation->is_array();
    }
    const json::Value* shape = params.find("shape")->find("shape");
    const std::string name = shape != nullptr && shape->is_string() ? shape->as_string() : "";
    return name != "capsule" && std::ranges::find(kShapes3D, name) != kShapes3D.end();
}

// physics.overlap in 3D physics.
Reply physics_overlap_3d(Session& session, const json::Value& params) {
    world::World& world = session.world();
    physics3d::QueryFilter filter;
    if (auto failed = query_filter(world, params, filter)) {
        return std::move(*failed);
    }
    const auto max_results = static_cast<std::size_t>(integer(params, "max_results", 32));
    json::Value result;
    if (const json::Value* point = params.find("point"); point != nullptr) {
        result["ids"] =
            id_array(world, physics3d::overlap_point(world, vec3_of(*point), filter, max_results));
        return Reply::success(std::move(result));
    }
    world::Collider3D shape;
    std::string path = "/shape";
    if (auto read = world::from_json(world, *params.find("shape"), shape, path); !read) {
        return param_error(code::kInvalidParams, path, read.error().message);
    }
    if (std::ranges::find(kShapes3D, shape.shape) == kShapes3D.end()) {
        std::string message = "unknown shape " + quoted(shape.shape);
        add_hint(message, shape.shape, kShapes3D);
        return param_error(code::kInvalidParams, "/shape/shape", message);
    }
    Vec3 position;
    if (const json::Value* at = params.find("position"); at != nullptr) {
        if (at->size() != 3) {
            return param_error(code::kInvalidParams, "/position", "3D shapes need [x, y, z]");
        }
        position = vec3_of(*at);
    }
    Vec3 rotation;
    if (const json::Value* turn = params.find("rotation"); turn != nullptr) {
        if (!turn->is_array() || turn->size() != 3) {
            return param_error(code::kInvalidParams, "/rotation",
                               "3D shapes turn by [x, y, z] radians");
        }
        rotation = vec3_of(*turn);
    }
    result["ids"] = id_array(
        world, physics3d::overlap_shape(world, shape, position, rotation, filter, max_results));
    return Reply::success(std::move(result));
}

Reply physics_overlap(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const json::Value* point = params.find("point");
    const json::Value* shape_fields = params.find("shape");
    if ((point == nullptr) == (shape_fields == nullptr)) {
        return param_error(code::kInvalidParams, "",
                           "give point, or shape (a Collider2D or Collider3D) with "
                           "position and rotation");
    }
    if (overlap_in_3d(params)) {
        return physics_overlap_3d(session, params);
    }
    physics2d::QueryFilter filter;
    if (auto failed = query_filter(world, params, filter)) {
        return std::move(*failed);
    }
    const auto max_results = static_cast<std::size_t>(integer(params, "max_results", 32));
    json::Value result;
    if (point != nullptr) {
        if (point->size() != 2) {
            return param_error(code::kInvalidParams, "/point", "give [x, y] or [x, y, z]");
        }
        const auto at = floats<2>(*point);
        result["ids"] =
            id_array(world, physics2d::overlap_point(world, {at[0], at[1]}, filter, max_results));
        return Reply::success(std::move(result));
    }
    world::Collider2D shape;
    std::string path = "/shape";
    if (auto read = world::from_json(world, *shape_fields, shape, path); !read) {
        return param_error(code::kInvalidParams, path, read.error().message);
    }
    constexpr std::array<std::string_view, 5> kShapes{"rectangle", "circle", "capsule", "segment",
                                                      "polygon"};
    if (std::ranges::find(kShapes, shape.shape) == kShapes.end()) {
        std::string message = "unknown shape " + quoted(shape.shape);
        add_hint(message, shape.shape, kShapes);
        return param_error(code::kInvalidParams, "/shape/shape", message);
    }
    std::array<float, 2> position{};
    if (const json::Value* at = params.find("position"); at != nullptr) {
        position = floats<2>(*at);
    }
    const json::Value* rotation = params.find("rotation");
    if (rotation != nullptr && !rotation->is_number()) {
        return param_error(code::kInvalidParams, "/rotation", "2D shapes turn by one angle");
    }
    result["ids"] =
        id_array(world, physics2d::overlap_shape(
                            world, shape, {position[0], position[1]},
                            rotation != nullptr ? static_cast<float>(rotation->as_double()) : 0.0F,
                            filter, max_results));
    return Reply::success(std::move(result));
}

Reply physics_contacts(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    json::Value result;
    if (physics3d::has_body(world, entity)) {
        const physics3d::Contacts contacts = physics3d::contacts(world, entity);
        result["bodies"] = id_array(world, contacts.bodies);
        result["areas"] = id_array(world, contacts.areas);
        return Reply::success(std::move(result));
    }
    const physics2d::Contacts contacts = physics2d::contacts(world, entity);
    result["bodies"] = id_array(world, contacts.bodies);
    result["areas"] = id_array(world, contacts.areas);
    return Reply::success(std::move(result));
}

// physics.soft_body: where a soft body's mesh is.
Reply streaming_state(Session& session, const json::Value& /*params*/) {
    const world::World& world = session.world();
    json::Array cells;
    for (const scene3d::StreamedCell& cell : scene3d::streamed_cells(world)) {
        json::Value entry;
        entry["id"] = std::string(world.id_of(cell.entity));
        entry["scene"] = world.ecs().get<const world::StreamedScene3D>(cell.entity).scene;
        entry["loaded"] = cell.loaded;
        entry["distance"] = cell.distance ? rounded(json::Value(*cell.distance)) : json::Value();
        cells.push_back(std::move(entry));
    }
    std::size_t sources = 0;
    for (const auto [entity, source] : world.ecs().view<const world::StreamingSource3D>().each()) {
        sources += source.enabled ? 1 : 0;
    }
    json::Value result;
    result["cells"] = std::move(cells);
    result["sources"] = static_cast<std::int64_t>(sources);
    return Reply::success(std::move(result));
}

// wind.sample: the wind WindSource3Ds (or, at [x, y] points, WindSource2Ds) blow, as soft bodies,
// particles and WIND feel it.
Reply wind_sample(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const json::Array& points = params.find("points")->as_array();
    const bool flat = points.front().as_array().size() == 2;
    for (std::size_t i = 0; i < points.size(); ++i) {
        if ((points[i].as_array().size() == 2) != flat) {
            return param_error(code::kInvalidParams, item_path("/points", i),
                               "expected " + std::string(flat ? "[x, y]" : "[x, y, z]") +
                                   " as the first point is; ask about 2D and 3D apart");
        }
    }
    const json::Value* given = params.find("time");
    const double time = given != nullptr ? given->as_double() : world::wind_time(world);
    json::Array wind;
    std::size_t sources = 0;
    if (flat) {
        const world::Tree2D tree(world);
        const world::WindField2D field(world, tree);
        for (const json::Value& point : points) {
            wind.push_back(point_value(field.at(vec2_of(point), time)));
        }
        for (const auto [entity, source] : world.ecs().view<const world::WindSource2D>().each()) {
            sources += source.enabled ? 1 : 0;
        }
    } else {
        const world::Tree3D tree(world);
        const world::WindField field(world, tree);
        for (const json::Value& point : points) {
            wind.push_back(point_value(field.at(vec3_of(point), time)));
        }
        for (const auto [entity, source] : world.ecs().view<const world::WindSource3D>().each()) {
            sources += source.enabled ? 1 : 0;
        }
    }
    json::Value result;
    result["time"] = rounded(json::Value(time));
    result["wind"] = std::move(wind);
    result["sources"] = static_cast<std::int64_t>(sources);
    return Reply::success(std::move(result));
}

// physics.soft_body's reply for points in 2D or 3D.
template <typename Point>
Reply soft_body_reply(std::string_view id, const std::vector<Point>& points, bool sleeping,
                      const json::Value& params) {
    json::Value result;
    result["points"] = static_cast<std::int64_t>(points.size());
    result["sleeping"] = sleeping;
    if (points.empty()) {
        result["bounds"] = nullptr;
    } else {
        Point low = points.front();
        Point high = low;
        for (const Point p : points) {
            low.x = std::min(low.x, p.x);
            low.y = std::min(low.y, p.y);
            high.x = std::max(high.x, p.x);
            high.y = std::max(high.y, p.y);
            if constexpr (std::is_same_v<Point, Vec3>) {
                low.z = std::min(low.z, p.z);
                high.z = std::max(high.z, p.z);
            }
        }
        if constexpr (std::is_same_v<Point, Vec3>) {
            result["bounds"] = rounded(
                json::Array{low.x, low.y, low.z, high.x - low.x, high.y - low.y, high.z - low.z});
        } else {
            result["bounds"] = rounded(json::Array{low.x, low.y, high.x - low.x, high.y - low.y});
        }
    }
    if (const json::Value* asked = params.find("at"); asked != nullptr) {
        json::Object at;
        const json::Array& indices = asked->as_array();
        for (std::size_t i = 0; i < indices.size(); ++i) {
            const std::int64_t index = indices[i].as_int();
            if (index < 0 || static_cast<std::size_t>(index) >= points.size()) {
                return param_error(code::kInvalidParams, item_path("/at", i),
                                   "point " + std::to_string(index) +
                                       " is out of bounds: " + quoted(id) + " has " +
                                       std::to_string(points.size()) + " points");
            }
            at[std::to_string(index)] = point_value(points[static_cast<std::size_t>(index)]);
        }
        result["at"] = std::move(at);
    }
    return Reply::success(std::move(result));
}

Reply physics_soft_body(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    if (world.ecs().all_of<world::Cloth2D>(entity)) {
        // A sheet physics hasn't stepped yet hangs where its transform puts it.
        const world::ClothPoints2D* stepped = world::cloth_points_2d(world, entity);
        const std::vector<Vec2> points =
            stepped != nullptr ? stepped->current
                               : world::cloth_rest_2d(world.ecs().get<world::Cloth2D>(entity),
                                                      world::Tree2D(world).global_affine(entity));
        return soft_body_reply(id, points, false, params);
    }
    const std::optional<physics3d::SoftBodyPoints> found =
        physics3d::soft_body_points(world, entity);
    if (!found) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " has no soft body: it needs a SoftBody3D and a "
                                        "Model3D drawing a primitive mesh, a Cloth3D on "
                                        "a model or a Cloth2D");
    }
    return soft_body_reply(id, found->points, found->sleeping, params);
}

Reply physics_break(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const float push = params.find("push") != nullptr
                           ? static_cast<float>(params.find("push")->as_double())
                           : 0.0F;
    const json::Value* at = params.find("from");
    Result<std::vector<entt::entity>> broken = std::vector<entt::entity>{};
    if (world.ecs().all_of<world::Destructible2D>(entity)) {
        std::optional<Vec2> from;
        if (at != nullptr) {
            if (at->as_array().size() != 2) {
                return param_error(code::kInvalidParams, "/from",
                                   "a Destructible2D's pieces fly from [x, y] in pixels");
            }
            from = Vec2{static_cast<real_t>(at->as_array()[0].as_double()),
                        static_cast<real_t>(at->as_array()[1].as_double())};
        }
        broken = physics2d::break_body_2d(world, entity, push, from);
    } else {
        std::optional<Vec3> from;
        if (at != nullptr) {
            if (at->as_array().size() != 3) {
                return param_error(code::kInvalidParams, "/from",
                                   "a Destructible3D's pieces fly from [x, y, z] in meters");
            }
            from = vec3_of(*at);
        }
        broken = physics3d::break_body(world, entity, push, from);
    }
    if (!broken) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " " + broken.error().message);
    }
    json::Array pieces;
    for (const entt::entity piece : broken.value()) {
        pieces.emplace_back(std::string(world.id_of(piece)));
    }
    json::Value result;
    result["pieces"] = std::move(pieces);
    return Reply::success(std::move(result));
}

Reply physics_gravity(Session& session, const json::Value& params) {
    world::World& world = session.world();
    json::Object bodies;
    const json::Array& ids = params.find("ids")->as_array();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const std::string& id = ids[i].as_string();
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            return unknown_entity(world, id, item_path("/ids", i));
        }
        if (physics3d::has_body(world, entity)) {
            const std::optional<physics3d::Gravity> found = physics3d::gravity(world, entity);
            if (!found) {
                return param_error(code::kInvalidParams, item_path("/ids", i),
                                   quoted(id) + " is no physics body");
            }
            json::Value body;
            body["gravity"] = point_value(found->gravity);
            body["linear_damp"] = rounded(found->linear_damp);
            body["angular_damp"] = rounded(found->angular_damp);
            if (!found->areas.empty()) {
                body["areas"] = id_array(world, found->areas);
            }
            bodies[id] = std::move(body);
            continue;
        }
        const std::optional<physics2d::Gravity> found = physics2d::gravity(world, entity);
        if (!found) {
            return param_error(code::kInvalidParams, item_path("/ids", i),
                               quoted(id) + " is no physics body");
        }
        json::Value body;
        body["gravity"] = point_value(found->gravity);
        body["linear_damp"] = rounded(found->linear_damp);
        body["angular_damp"] = rounded(found->angular_damp);
        if (!found->areas.empty()) {
            body["areas"] = id_array(world, found->areas);
        }
        bodies[id] = std::move(body);
    }
    json::Value result;
    result["bodies"] = std::move(bodies);
    return Reply::success(std::move(result));
}

// ---- Particles ----

// A particle as particles.eval reports it.
struct EvalParticle {
    Vec2 position; // in the world
    float rotation = 0.0F;
    float scale = 1.0F;
    Vec4 color;
    float age = 0.0F;        // seconds
    std::vector<Vec2> trail; // its trail's live copies, newest first, in the world
};

// The [x, y, w, h] around points, or null for none.
json::Value bounds_value(std::span<const Vec2> points) {
    if (points.empty()) {
        return nullptr;
    }
    Vec2 low = points.front();
    Vec2 high = low;
    for (const Vec2 point : points) {
        low = {std::min(low.x, point.x), std::min(low.y, point.y)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y)};
    }
    return rounded(json::Array{low.x, low.y, high.x - low.x, high.y - low.y});
}

// A GpuEmitter3D's particles as particles.eval lists them: CUSTOM's age is a share of the
// system's lifetime.
std::vector<scene3d::Particle3D> eval_particles(std::span<const render::Particle3D> from,
                                                float lifetime) {
    std::vector<scene3d::Particle3D> out;
    out.reserve(from.size());
    for (const render::Particle3D& p : from) {
        scene3d::Particle3D particle;
        particle.transform = {.x = {p.x.x, p.x.y, p.x.z},
                              .y = {p.y.x, p.y.y, p.y.z},
                              .z = {p.z.x, p.z.y, p.z.z},
                              .origin = {p.origin.x, p.origin.y, p.origin.z}};
        particle.velocity = p.velocity;
        particle.angle = p.custom.x;
        particle.color = p.color;
        particle.age = p.custom.y * lifetime;
        particle.lifetime = p.custom.w * lifetime;
        particle.frame = p.custom.z;
        out.push_back(particle);
    }
    return out;
}

// The simulation stages a GpuEmitter3D's steps run, from a ParticleSimulation3D beside it.
render::ParticleStages3D gpu_stages_of(const world::World& world, entt::entity entity) {
    const auto* simulation = world.ecs().try_get<world::ParticleSimulation3D>(entity);
    return simulation != nullptr ? scene3d::gpu_stages(*simulation) : render::ParticleStages3D{};
}

// particles.eval for a Emitter3D or GpuEmitter3D: its live particles in the world, in
// meters.
Reply particles_eval_3d(Session& session, entt::entity entity, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const world::Affine3D transform = world::Tree3D(world).global(entity);
    const json::Value* time = params.find("time");
    const json::Value* seconds = params.find("tick_seconds");
    const double tick_seconds = seconds != nullptr ? seconds->as_double() : kDefaultTickSeconds;
    std::vector<scene3d::Particle3D> particles;
    bool local_coords = false;
    if (const auto* emitter = world.ecs().try_get<world::Emitter3D>(entity)) {
        local_coords = emitter->local_space;
        particles = time != nullptr ? scene3d::simulate(*emitter, transform,
                                                        scene3d::particle_seed(id, emitter->seed),
                                                        time->as_double(), tick_seconds)
                                    : scene3d::particles_3d(world, entity);
    } else {
        const auto& gpu = world.ecs().get<world::GpuEmitter3D>(entity);
        local_coords = gpu.local_space;
        render::ParticleProcess3D process;
        if (!gpu.particle_rules.empty()) {
            auto loaded = session.assets().load<canvas::ProcessMaterial>(gpu.particle_rules);
            if (!loaded) {
                return param_error(code::kInvalidArgument, "/id",
                                   quoted(id) + "'s particle_rules: " + loaded.error().message);
            }
            process = loaded.value()->space;
        }
        const float lifetime = std::max(gpu.lifetime, 0.001F);
        particles = eval_particles(
            time != nullptr ? scene3d::simulate_gpu(gpu, transform, process, id, time->as_double(),
                                                    tick_seconds, gpu_stages_of(world, entity))
                            : scene3d::gpu_particles_3d(world, entity, process),
            lifetime);
    }
    if (local_coords) {
        for (scene3d::Particle3D& particle : particles) {
            particle.transform = transform * particle.transform;
            particle.velocity = transform.basis(particle.velocity);
        }
    }
    json::Value result;
    result["alive"] = static_cast<std::int64_t>(particles.size());
    if (particles.empty()) {
        result["bounds"] = nullptr;
    } else {
        Vec3 low = particles.front().transform.origin;
        Vec3 high = low;
        for (const scene3d::Particle3D& particle : particles) {
            const Vec3 p = particle.transform.origin;
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        result["bounds"] = rounded(
            json::Array{low.x, low.y, low.z, high.x - low.x, high.y - low.y, high.z - low.z});
    }
    if (flag(params, "list")) {
        const auto max_results = static_cast<std::size_t>(integer(params, "max_results", 32));
        const auto length = [](Vec3 v) {
            return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
        };
        json::Array items;
        for (std::size_t i = 0; i < particles.size() && i < max_results; ++i) {
            const scene3d::Particle3D& particle = particles[i];
            json::Value item;
            item["position"] = point_value(particle.transform.origin);
            item["velocity"] = point_value(particle.velocity);
            item["angle"] = rounded(particle.angle);
            item["scale"] =
                point_value(Vec3{length(particle.transform.x), length(particle.transform.y),
                                 length(particle.transform.z)});
            item["color"] = rounded(json::Array{particle.color.x, particle.color.y,
                                                particle.color.z, particle.color.w});
            item["age"] = rounded(particle.age);
            items.push_back(std::move(item));
        }
        result["particles"] = std::move(items);
    }
    return Reply::success(std::move(result));
}

Reply particles_eval(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* emitter = world.ecs().try_get<world::Emitter2D>(entity);
    const auto* gpu = world.ecs().try_get<world::GpuEmitter2D>(entity);
    if (emitter == nullptr && gpu == nullptr) {
        if (world.ecs().any_of<world::Emitter3D, world::GpuEmitter3D>(entity)) {
            return particles_eval_3d(session, entity, params);
        }
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " has no Emitter2D, GpuEmitter2D, Emitter3D or "
                                        "GpuEmitter3D");
    }
    // Where it is after its parents.
    const world::Transform2D transform = world::Tree2D(world).global(entity);
    const json::Value* time = params.find("time");
    const json::Value* seconds = params.find("tick_seconds");
    const double tick_seconds = seconds != nullptr ? seconds->as_double() : kDefaultTickSeconds;
    std::vector<EvalParticle> live;
    std::vector<Vec2> trail_points; // every point a trail draws through
    std::size_t trail_count = 0;
    if (emitter != nullptr) {
        const std::vector<canvas::Particle> particles =
            time != nullptr
                ? canvas::simulate(*emitter, transform, canvas::particle_seed(id, emitter->seed),
                                   time->as_double(), tick_seconds)
                : canvas::particles(world, entity);
        for (const canvas::Particle& particle : particles) {
            live.push_back(
                {.position = canvas::world_position(*emitter, transform, particle.position),
                 .rotation = particle.rotation + (emitter->local_space ? transform.rotation : 0.0F),
                 .scale = particle.scale,
                 .color = particle.color,
                 .age = particle.age,
                 .trail = {}});
        }
    } else {
        std::vector<render::Particle> particles;
        std::vector<canvas::ParticleTrail> trails;
        std::vector<canvas::ParticleTrail>* want = gpu->trail_enabled ? &trails : nullptr;
        if (time != nullptr) {
            render::ParticleProcess process;
            if (!gpu->particle_rules.empty()) {
                auto loaded = session.assets().load<canvas::ProcessMaterial>(gpu->particle_rules);
                if (!loaded) {
                    return Reply::failure(code::kInvalidArgument, loaded.error().message);
                }
                process = loaded.value()->flat;
            }
            particles = canvas::simulate(*gpu, process, transform, id, time->as_double(),
                                         tick_seconds, want);
        } else {
            auto ran = canvas::gpu_particles(world, entity, session.assets(), want);
            if (!ran) {
                return Reply::failure(code::kInvalidArgument, ran.error().message);
            }
            particles = std::move(ran).value();
        }
        const world::Affine2D placed =
            gpu->local_space ? world::affine(transform) : world::Affine2D{};
        for (const render::Particle& particle : particles) {
            live.push_back(
                {.position = placed.apply(particle.origin),
                 .rotation = particle.custom.x + (gpu->local_space ? transform.rotation : 0.0F),
                 .scale = std::sqrt((particle.basis.x * particle.basis.x) +
                                    (particle.basis.y * particle.basis.y)),
                 .color = particle.color,
                 .age = particle.custom.y * gpu->lifetime,
                 .trail = {}});
        }
        // Trails come in the same order, those of live particles among them.
        std::size_t next = 0;
        for (const canvas::ParticleTrail& trail : trails) {
            std::vector<Vec2> points;
            points.reserve(trail.copies.size());
            for (const render::Particle& copy : trail.copies) {
                points.push_back(placed.apply(copy.origin));
            }
            if (trail.particle.active()) {
                trail_points.push_back(placed.apply(trail.particle.origin));
                if (next < live.size()) {
                    live[next++].trail = points;
                }
            }
            trail_points.insert(trail_points.end(), points.begin(), points.end());
        }
        trail_count = trails.size();
    }
    json::Value result;
    result["alive"] = static_cast<std::int64_t>(live.size());
    std::vector<Vec2> positions;
    positions.reserve(live.size());
    for (const EvalParticle& particle : live) {
        positions.push_back(particle.position);
    }
    result["bounds"] = bounds_value(positions);
    if (gpu != nullptr && gpu->trail_enabled) {
        result["trails"] = static_cast<std::int64_t>(trail_count);
        result["trail_bounds"] = bounds_value(trail_points);
    }
    if (flag(params, "list")) {
        const auto max_results = static_cast<std::size_t>(integer(params, "max_results", 32));
        json::Array items;
        for (std::size_t i = 0; i < live.size() && i < max_results; ++i) {
            const EvalParticle& particle = live[i];
            json::Value item;
            item["position"] = point_value(particle.position);
            item["rotation"] = rounded(particle.rotation);
            item["scale"] = rounded(particle.scale);
            item["color"] = rounded(json::Array{particle.color.x, particle.color.y,
                                                particle.color.z, particle.color.w});
            item["age"] = rounded(particle.age);
            if (gpu != nullptr && gpu->trail_enabled) {
                // How far its trail reaches back through its copies, and where it ends.
                float length = 0.0F;
                Vec2 from = particle.position;
                for (const Vec2 point : particle.trail) {
                    const Vec2 step = point - from;
                    length += std::sqrt((step.x * step.x) + (step.y * step.y));
                    from = point;
                }
                json::Value trail;
                trail["copies"] = static_cast<std::int64_t>(particle.trail.size());
                trail["length"] = rounded(length);
                trail["end"] = point_value(from);
                item["trail"] = std::move(trail);
            }
            items.push_back(std::move(item));
        }
        result["particles"] = std::move(items);
    }
    return Reply::success(std::move(result));
}

// ---- UI and text ----

// The lines of laid-out text, without trailing spaces, those cut ending with the ellipsis.
json::Array line_texts(const text::TextLayout& layout, std::string_view source, std::size_t first,
                       std::size_t last, const std::vector<std::size_t>& trimmed = {},
                       std::string_view ellipsis = {}) {
    json::Array lines;
    for (std::size_t l = first; l < last && l < layout.lines.size(); ++l) {
        const text::Line& line = layout.lines[l];
        std::string_view shown = source.substr(line.start, line.end - line.start);
        while (!shown.empty() && (shown.back() == ' ' || shown.back() == '\t')) {
            shown.remove_suffix(1);
        }
        std::string item(shown);
        if (std::ranges::find(trimmed, l) != trimmed.end()) {
            item += ellipsis;
        }
        lines.emplace_back(std::move(item));
    }
    return lines;
}

// Which of lines [first, last) go right to left: true when all do, a bool per line when some
// do, null when none do.
json::Value rtl_lines(const text::TextLayout& layout, std::size_t first, std::size_t last) {
    last = std::min(last, layout.lines.size());
    json::Array lines;
    std::size_t count = 0;
    for (std::size_t l = first; l < last; ++l) {
        lines.emplace_back(layout.lines[l].rtl);
        if (layout.lines[l].rtl) {
            ++count;
        }
    }
    if (count == 0) {
        return {};
    }
    return count == lines.size() ? json::Value(true) : json::Value(std::move(lines));
}

// A TextField as ui.layout reports it: whether it is being edited, its caret and selection in
// characters, what an input method is composing, whether it shows its placeholder, and the
// characters drawn (of the text with the composition at the caret) when they aren't all of them.
json::Value line_edit_json(const world::World& world, entt::entity entity,
                           const ui::LineEditView& view) {
    const auto& edit = world.ecs().get<world::TextField>(entity);
    const auto length = static_cast<std::uint32_t>(to_utf32(edit.text).size());
    json::Value out;
    if (ui::is_editing(world, entity)) {
        out["editing"] = true;
    }
    out["caret_column"] = std::clamp(edit.caret_column, 0, static_cast<int>(length));
    if (const auto selection = ui::selection(world, entity); selection) {
        out["selection"] = json::Array{selection->first, selection->second};
    }
    const std::string ime = ui::ime_text(world, entity);
    if (!ime.empty()) {
        out["ime"] = ime;
    }
    const auto shown = length + static_cast<std::uint32_t>(to_utf32(ime).size());
    if (shown == 0) {
        out["placeholder"] = !edit.placeholder_text.empty();
    } else if (view.visible_start != 0 || view.visible_end != shown) {
        out["visible"] = json::Array{static_cast<std::int64_t>(view.visible_start),
                                     static_cast<std::int64_t>(view.visible_end)};
    }
    if (!view.error.empty()) {
        out["font_error"] = view.error;
    }
    return out;
}

// A rect of a control's on screen: the bounds of its corners, turned and scaled as it draws, as
// [x, y, w, h].
json::Value screen_rect(const ui::Transform& transform, Vec2 position, Vec2 size) {
    const std::array<Vec2, 4> corners{
        transform.apply(position),
        transform.apply(position + Vec2{size.x, 0.0F}),
        transform.apply(position + Vec2{0.0F, size.y}),
        transform.apply(position + size),
    };
    Vec2 low = corners[0];
    Vec2 high = corners[0];
    for (const Vec2 corner : corners) {
        low = {std::min(low.x, corner.x), std::min(low.y, corner.y)};
        high = {std::max(high.x, corner.x), std::max(high.y, corner.y)};
    }
    return rounded(json::Array{low.x, low.y, high.x - low.x, high.y - low.y});
}

// A TextArea as ui.layout reports it: its caret and selection as [line, column], what an input
// method is composing, whether it shows its placeholder, the first and last lines in view when
// they aren't all of them, its rows when wrapping makes more of them than lines, the scroll
// bars shown, where search_text shows and its gutters.
json::Value text_edit_json(const world::World& world, const ui::Placed& placed,
                           const ui::TextEditView& view) {
    const auto& edit = world.ecs().get<world::TextArea>(placed.entity);
    json::Value out;
    out["caret"] = json::Array{view.caret_line, view.caret_column};
    if (view.selection) {
        const std::array<int, 4>& range = *view.selection;
        out["selection"] =
            json::Array{json::Array{range[0], range[1]}, json::Array{range[2], range[3]}};
    }
    if (!view.ime.empty()) {
        out["ime"] = view.ime;
    }
    if (view.placeholder) {
        out["placeholder"] = true;
    }
    const auto lines = static_cast<int>(std::ranges::count(edit.text, '\n')) + 1;
    if (view.first_visible_line != 0 || view.last_visible_line != lines - 1) {
        out["visible_lines"] = json::Array{view.first_visible_line, view.last_visible_line};
    }
    if (view.total_rows != lines) {
        out["rows"] = view.total_rows;
    }
    // Each scroll bar shown, with its grabber's rect on screen, where a drag takes it.
    const auto bar_json = [&placed](const ui::ScrollBarView& bar) {
        const auto offset = bar.begin + bar.decrement + static_cast<float>(bar.grabber_offset);
        const auto length = static_cast<float>(bar.grabber_size);
        const Vec2 at = bar.position + (bar.vertical ? Vec2{0.0F, offset} : Vec2{offset, 0.0F});
        const Vec2 size = bar.vertical ? Vec2{bar.size.x, length} : Vec2{length, bar.size.y};
        return json::Value(json::Object{{"grabber", screen_rect(placed.transform, at, size)}});
    };
    if (view.v_bar.visible) {
        out["v_scroll_bar"] = bar_json(view.v_bar);
    }
    if (view.h_bar.visible) {
        out["h_scroll_bar"] = bar_json(view.h_bar);
    }
    if (!view.search_results.empty()) {
        json::Array found;
        for (const auto& [line, column] : view.search_results) {
            found.emplace_back(json::Array{line, column});
        }
        out["search_results"] = std::move(found);
    }
    // Each gutter drawn, its column's rect on screen, from the first row's top: rows are
    // line_height high from there.
    json::Array gutters;
    for (const ui::TextEditGutterView& gutter : view.gutters) {
        if (gutter.draw && gutter.width > 0) {
            gutters.emplace_back(json::Object{
                {"name", gutter.name},
                {"rect", screen_rect(placed.transform, {gutter.x, view.rows_top},
                                     {static_cast<float>(gutter.width), view.rows_height})}});
        }
    }
    if (!gutters.empty()) {
        out["gutters"] = std::move(gutters);
        out["line_height"] = view.line_height;
    }
    if (!view.error.empty()) {
        out["font_error"] = view.error;
    }
    return out;
}

Reply ui_layout(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    text::Fonts* fonts = ui::fonts(world);
    SLASH_ASSERT(fonts != nullptr, "sessions install ui");
    Vec2 viewport = ui::settings(world).viewport;
    if (const json::Value* size = params.find("viewport"); size != nullptr) {
        viewport = {static_cast<float>(size->as_array()[0].as_double()),
                    static_cast<float>(size->as_array()[1].as_double())};
    }
    std::set<entt::entity> wanted;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        const json::Array& list = ids->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string& id = list[i].as_string();
            const std::string path = "/ids/" + std::to_string(i);
            const entt::entity entity = world.find(id);
            if (entity == entt::null) {
                return unknown_entity(world, id, path);
            }
            if (!ui::is_control(world, entity) && !world.ecs().all_of<world::PopupList>(entity)) {
                return param_error(code::kInvalidParams, path,
                                   quoted(id) + " isn't a control: it has no Widget or UI "
                                                "component");
            }
            wanted.insert(entity);
        }
    }
    const ui::Layout layout = ui::layout(world, *fonts, viewport);
    const entt::entity focused = ui::focus_owner(world);
    const entt::entity hovered = ui::hovered(world);
    json::Array controls;
    for (const ui::Placed& placed : layout.controls) {
        const std::string_view id = world.id_of(placed.entity);
        if (id.empty() || (!wanted.empty() && !wanted.contains(placed.entity))) {
            continue;
        }
        // The rect's bounds on screen, turned and scaled as it draws.
        const std::array<Vec2, 4> corners{
            placed.transform.apply({0.0F, 0.0F}),
            placed.transform.apply({placed.size.x, 0.0F}),
            placed.transform.apply({0.0F, placed.size.y}),
            placed.transform.apply({placed.size.x, placed.size.y}),
        };
        Vec2 low = corners[0];
        Vec2 high = corners[0];
        for (const Vec2 corner : corners) {
            low = {std::min(low.x, corner.x), std::min(low.y, corner.y)};
            high = {std::max(high.x, corner.x), std::max(high.y, corner.y)};
        }
        json::Value item;
        item["id"] = id;
        item["rect"] = rounded(json::Array{low.x, low.y, high.x - low.x, high.y - low.y});
        if (!placed.visible) {
            item["visible"] = false;
        }
        if (placed.canvas < layout.canvases.size() &&
            layout.canvases[placed.canvas].layer != entt::null) {
            item["layer"] = world.id_of(layout.canvases[placed.canvas].layer);
        }
        if (const auto button = layout.buttons.find(placed.entity);
            button != layout.buttons.end()) {
            item["draw_mode"] = ui::draw_mode_name(button->second.mode);
        }
        if (placed.clip) {
            // The part a clip leaves: none, or less than the whole rect.
            const Vec4& clip = *placed.clip;
            const Vec2 from{std::max<real_t>(low.x, clip.x), std::max<real_t>(low.y, clip.y)};
            const Vec2 to{std::min<real_t>(high.x, clip.z), std::min<real_t>(high.y, clip.w)};
            if (to.x <= from.x || to.y <= from.y) {
                item["clipped"] = true;
            } else if (from.x > low.x || from.y > low.y || to.x < high.x || to.y < high.y) {
                item["shown_rect"] =
                    rounded(json::Array{from.x, from.y, to.x - from.x, to.y - from.y});
            }
        }
        if (const auto slider = layout.sliders.find(placed.entity);
            slider != layout.sliders.end()) {
            item["value"] = rounded(json::Value(slider->second.value));
            item["ratio"] = rounded(json::Value(slider->second.ratio));
        }
        if (const auto bar = layout.scroll_bars.find(placed.entity);
            bar != layout.scroll_bars.end()) {
            item["value"] = rounded(json::Value(bar->second.value));
            item["ratio"] = rounded(json::Value(bar->second.ratio));
        }
        if (const auto scroll = layout.scrolls.find(placed.entity);
            scroll != layout.scrolls.end()) {
            const ui::ScrollView& view = scroll->second;
            item["scroll"] = rounded(json::Array{view.scroll.x, view.scroll.y});
            item["scroll_max"] = rounded(json::Array{view.scroll_max.x, view.scroll_max.y});
            json::Array bars;
            if (view.h.visible) {
                bars.emplace_back("horizontal");
            }
            if (view.v.visible) {
                bars.emplace_back("vertical");
            }
            if (!bars.empty()) {
                item["scroll_bars"] = std::move(bars);
            }
        }
        if (placed.entity == focused) {
            item["focused"] = true;
        }
        if (placed.entity == hovered) {
            item["hovered"] = true;
        }
        if (const auto edit = layout.line_edits.find(placed.entity);
            edit != layout.line_edits.end()) {
            item["line_edit"] = line_edit_json(world, placed.entity, edit->second);
        }
        if (const auto edit = layout.text_edits.find(placed.entity);
            edit != layout.text_edits.end()) {
            item["text_edit"] = text_edit_json(world, placed, edit->second);
        }
        if (const ui::LabelText* label = layout.label(placed.entity); label != nullptr) {
            const std::size_t last = std::min(label->last, label->gutters_from);
            item["lines"] = line_texts(label->text, label->source, label->first, last,
                                       label->trimmed, label->ellipsis);
            if (json::Value rtl = rtl_lines(label->text, label->first, last); !rtl.is_null()) {
                item["rtl"] = std::move(rtl);
            }
            if (label->overflow) {
                item["overflow"] = true;
            }
            if (label->text.missing > 0) {
                item["missing_glyphs"] = static_cast<std::int64_t>(label->text.missing);
            }
            if (label->text.system > 0) {
                item["system_glyphs"] = static_cast<std::int64_t>(label->text.system);
            }
            if (!label->error.empty()) {
                item["font_error"] = label->error;
            }
        } else if (const auto percent = layout.percentages.find(placed.entity);
                   percent != layout.percentages.end()) {
            // A ProgressBar's percentage.
            item["lines"] = json::Array{percent->second.source};
        }
        controls.push_back(std::move(item));
    }
    json::Value result;
    result["viewport"] = point_value(viewport);
    result["controls"] = std::move(controls);
    // The popup menus open, over the controls: each item's row in the viewport, scrolled.
    json::Array popups;
    for (const ui::PopupView& view : layout.popups) {
        if (!wanted.empty() && !wanted.contains(view.owner)) {
            continue;
        }
        json::Value popup;
        popup["id"] = world.id_of(view.owner);
        popup["rect"] =
            rounded(json::Array{view.position.x, view.position.y, view.size.x, view.size.y});
        json::Array items;
        for (const ui::PopupItemView& entry : view.items) {
            json::Value item;
            item["text"] = entry.text;
            const float top = view.position.y + view.list_position.y + entry.y - view.scroll;
            item["rect"] = rounded(json::Array{view.position.x + view.list_position.x, top,
                                               view.list_size.x, entry.height});
            if (!entry.selectable) {
                item["selectable"] = false;
            }
            items.push_back(std::move(item));
        }
        popup["items"] = std::move(items);
        if (view.focused >= 0) {
            popup["focused_item"] = view.focused;
        }
        if (view.scroll_max > 0.0F) {
            popup["scroll"] = rounded(json::Value(view.scroll));
            popup["scroll_max"] = rounded(json::Value(view.scroll_max));
        }
        popups.push_back(std::move(popup));
    }
    if (!popups.empty()) {
        result["popups"] = std::move(popups);
    }
    // The tooltip shown, over everything, and the drag going on.
    if (const std::optional<ui::TooltipView>& tip = layout.tooltip;
        tip && (wanted.empty() || wanted.contains(tip->owner))) {
        json::Value tooltip;
        tooltip["id"] = world.id_of(tip->owner);
        tooltip["text"] = tip->text;
        tooltip["rect"] =
            rounded(json::Array{tip->position.x, tip->position.y, tip->size.x, tip->size.y});
        result["tooltip"] = std::move(tooltip);
    }
    if (const std::optional<ui::DragView>& going = layout.drag; going) {
        json::Value drag;
        drag["from"] =
            going->from != entt::null ? json::Value(world.id_of(going->from)) : json::Value();
        drag["data"] = going->data;
        drag["position"] = point_value(going->position);
        if (going->over != entt::null) {
            drag["over"] = world.id_of(going->over);
        }
        if (going->preview != entt::null) {
            drag["preview"] = world.id_of(going->preview);
        } else if (going->text) {
            drag["preview_text"] = going->text->source;
        }
        result["drag"] = std::move(drag);
    }
    // Children that can't be laid out, theme overrides with names their type doesn't have and
    // fonts that don't load, for the controls asked about.
    json::Array problems;
    for (const ui::Problem& problem : ui::check(world, *fonts)) {
        if (!wanted.empty() && !wanted.contains(world.find(problem.id))) {
            continue;
        }
        json::Value item;
        item["id"] = problem.id;
        item["path"] = problem.path;
        item["message"] = problem.message;
        problems.push_back(std::move(item));
    }
    if (!problems.empty()) {
        result["problems"] = std::move(problems);
    }
    return Reply::success(std::move(result));
}

Reply ui_theme(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    text::Fonts* fonts = ui::fonts(world);
    SLASH_ASSERT(fonts != nullptr, "sessions install ui");
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    if (!ui::is_control(world, entity)) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " isn't a control: it has no Widget or UI component");
    }
    const std::vector<ui::ThemeItem> items = ui::theme_items(world, *fonts, entity);
    // What it has, as "kind" and "kind/name", for the filter and its suggestions.
    std::vector<std::string> names;
    for (const ui::ThemeItem& item : items) {
        if (std::ranges::find(names, item.kind) == names.end()) {
            names.push_back(item.kind);
        }
        names.push_back(item.kind + "/" + item.name);
    }
    std::set<std::string, std::less<>> wanted;
    if (const json::Value* filter = params.find("items"); filter != nullptr) {
        const json::Array& list = filter->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string& name = list[i].as_string();
            if (std::ranges::find(names, name) == names.end()) {
                std::string message = quoted(id) + " uses no theme item " + quoted(name);
                add_hint(message, name, names);
                return param_error(code::kInvalidParams, "/items/" + std::to_string(i), message);
            }
            wanted.insert(name);
        }
    }
    json::Array out;
    for (const ui::ThemeItem& item : items) {
        const std::string name = item.kind + "/" + item.name;
        if (!wanted.empty() && !wanted.contains(item.kind) && !wanted.contains(name)) {
            continue;
        }
        json::Value entry;
        entry["item"] = name;
        entry["value"] = item.value;
        entry["from"] = item.from;
        out.push_back(std::move(entry));
    }
    json::Value result;
    result["items"] = std::move(out);
    return Reply::success(std::move(result));
}

Reply text_measure(Session& session, const json::Value& params) {
    text::Fonts* fonts = ui::fonts(session.world());
    SLASH_ASSERT(fonts != nullptr, "sessions install ui");
    const std::string source = text(params, "text");
    const json::Value* width = params.find("width");
    const text::Autowrap autowrap =
        text::parse_autowrap(text(params, "autowrap_mode")).value_or(text::Autowrap::Off);
    if (autowrap != text::Autowrap::Off && width == nullptr) {
        return param_error(code::kInvalidParams, "/width",
                           "autowrap_mode needs a width to wrap to");
    }
    const std::string language = text(params, "language");
    if (!language.empty() && !text::is_language_code(language)) {
        return param_error(code::kInvalidParams, "/language",
                           quoted(language) +
                               R"( isn't a BCP 47 language tag, such as "ar" or "zh-Hant")");
    }
    auto measured = fonts->layout(
        source,
        {.font = text(params, "font"),
         .font_size = static_cast<int>(integer(params, "font_size", text::kDefaultFontSize)),
         .autowrap = autowrap,
         .width = width != nullptr ? static_cast<float>(width->as_double()) : 0.0F,
         .direction =
             text::parse_direction(text(params, "direction")).value_or(text::Direction::Auto),
         .language = language});
    if (!measured) {
        return param_error(code::kInvalidParams, "/font", measured.error().message);
    }
    const text::TextLayout& layout = measured.value();
    const float line_height = layout.metrics.height();
    json::Value result;
    result["size"] =
        rounded(json::Array{layout.width, line_height * static_cast<float>(layout.lines.size())});
    result["line_height"] = rounded(line_height);
    result["ascent"] = rounded(layout.metrics.ascent);
    result["lines"] = line_texts(layout, source, 0, layout.lines.size());
    if (json::Value rtl = rtl_lines(layout, 0, layout.lines.size()); !rtl.is_null()) {
        result["rtl"] = std::move(rtl);
    }
    if (layout.missing > 0) {
        result["missing_glyphs"] = static_cast<std::int64_t>(layout.missing);
    }
    if (layout.system > 0) {
        result["system_glyphs"] = static_cast<std::int64_t>(layout.system);
    }
    return Reply::success(std::move(result));
}

// A model in a few numbers and names: its size, where its origin is in it, its triangles, and
// each part's and attachment point's place.
json::Value brief_model(const scene3d::ModelSummary& summary) {
    const auto xyz = [](Vec3 v) { return rounded(json::Array{v.x, v.y, v.z}); };
    const auto size_of = [&](const scene3d::Bounds& box) { return xyz(box.max - box.min); };
    const auto center_of = [&](const scene3d::Bounds& box) {
        return xyz((box.min + box.max) * 0.5F);
    };
    const auto names = [](const std::vector<std::string>& list) {
        json::Array out;
        for (const std::string& name : list) {
            out.emplace_back(name);
        }
        return out;
    };
    json::Value out;
    out["size"] = size_of(summary.bounds);
    out["pivot"] = xyz(summary.pivot);
    out["triangles"] = summary.triangles;
    out["materials"] = names(summary.materials);
    out["parts"] = json::Array{};
    for (const scene3d::ModelSummary::Part& part : summary.parts) {
        json::Value item;
        item["name"] = part.name;
        item["center"] = center_of(part.bounds);
        item["size"] = size_of(part.bounds);
        item["materials"] = names(part.materials);
        item["triangles"] = part.triangles;
        out["parts"].push_back(std::move(item));
    }
    for (const scene3d::ModelSummary::Point& point : summary.points) {
        json::Value item;
        item["name"] = point.name;
        if (!point.part.empty()) {
            item["part"] = point.part;
        }
        item["position"] = xyz(point.position);
        if (point.rotation != Vec3{}) {
            item["rotation"] = xyz(point.rotation);
        }
        out["points"].push_back(std::move(item));
    }
    if (!summary.animations.empty()) {
        out["animations"] = names(summary.animations);
    }
    if (!summary.blend_shapes.empty()) {
        out["blend_shapes"] = names(summary.blend_shapes);
    }
    for (const scene3d::ModelSummary::Collision& shape : summary.collision) {
        json::Value item;
        item["name"] = shape.name;
        item["shape"] = shape.convex ? "convex" : "trimesh";
        item["points"] = shape.points;
        item["triangles"] = shape.triangles;
        out["collision"].push_back(std::move(item));
    }
    return out;
}

// How a SplineMesh3D bends its model along its path: where on the curve, in how many copies, and
// the bounds it takes in the path's space.
Reply spline_mesh_get(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    const world::World& world = session.world();
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* spline = world.ecs().try_get<const world::SplineMesh3D>(entity);
    if (spline == nullptr) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " has no SplineMesh3D");
    }
    if (spline->mesh.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + "'s SplineMesh3D has no mesh: set mesh to a model file");
    }
    const entt::entity path = scene3d::spline_mesh_path(world, entity);
    const std::shared_ptr<const world::Curve3D> curve =
        path != entt::null ? world::curve_3d(world, path) : nullptr;
    if (curve == nullptr) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + "'s SplineMesh3D has no path: set path to an entity with "
                                        "a Spline3D, or put it on one or under one");
    }
    auto loaded = session.assets().load<scene3d::Model>(spline->mesh);
    if (!loaded) {
        return param_error(loaded.error(), "/id");
    }
    auto bent = scene3d::bend_mesh(loaded.value().share(), spline->mesh, *curve, *spline, entity);
    if (!bent) {
        return param_error(code::kInvalidParams, "/id", bent.error().message);
    }
    const scene3d::BentMesh& mesh = bent.value();
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    for (const scene3d::MeshSurface& surface : mesh.surfaces) {
        vertices += surface.vertices.size();
        triangles += surface.indices.size() / 3;
    }
    json::Value out;
    out["path"] = std::string(world.id_of(path));
    out["curve_length"] = curve->length();
    out["copies"] = mesh.copies;
    out["start"] = mesh.start;
    out["end"] = mesh.end;
    out["copy_length"] = (mesh.end - mesh.start) / static_cast<float>(mesh.copies);
    out["model_length"] = mesh.model_length;
    out["vertices"] = vertices;
    out["triangles"] = triangles;
    out["bounds"] = json::Object{
        {"min", json::Array{mesh.min.x, mesh.min.y, mesh.min.z}},
        {"max", json::Array{mesh.max.x, mesh.max.y, mesh.max.z}},
    };
    return Reply::success(rounded(out));
}

// A MotionMatcher3D's database and what its search finds now, or for another velocity or facing.
Reply motion_matching_get(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    const world::World& world = session.world();
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* matcher = world.ecs().try_get<const world::MotionMatcher3D>(entity);
    if (matcher == nullptr) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " has no MotionMatcher3D");
    }
    if (matcher->library.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + "'s MotionMatcher3D has no library: set library to a "
                                        "model file with animations");
    }
    auto loaded = session.assets().load<scene3d::Model>(matcher->library);
    if (!loaded) {
        return param_error(loaded.error(), "/id");
    }
    const std::shared_ptr<const scene3d::Model> model = loaded.value().share();
    auto built = animation::build_motion_database(*model, animation::motion_settings(*matcher));
    if (!built) {
        return param_error(code::kInvalidParams, "/id",
                           matcher->library + ": " + built.error().message);
    }
    const animation::MotionDatabase& database = built.value();
    const json::Value* asked_velocity = params.find("velocity");
    const json::Value* asked_facing = params.find("facing");
    const Vec3 velocity = asked_velocity != nullptr ? vec3_of(*asked_velocity) : matcher->velocity;
    const Vec3 facing = asked_facing != nullptr ? vec3_of(*asked_facing) : matcher->facing;
    const auto count = static_cast<std::size_t>(integer(params, "count", 5));

    json::Value out;
    if (flag(params, "database")) {
        json::Array animations;
        for (std::size_t i = 0; i < database.animations.size(); ++i) {
            const scene3d::ModelAnimation& clip = model->animations[database.model_animations[i]];
            const auto frames = std::ranges::count_if(
                database.frames, [i](const auto& frame) { return frame.animation == i; });
            animations.emplace_back(json::Object{{"name", clip.name},
                                                 {"length", clip.length},
                                                 {"loop", clip.loop},
                                                 {"frames", static_cast<std::int64_t>(frames)}});
        }
        out["animations"] = std::move(animations);
    }
    out["frames"] = database.frames.size();
    out["dimensions"] = database.dimensions;
    std::optional<animation::MotionPoint> playing;
    const auto found = std::ranges::find(database.animations, matcher->animation);
    if (found != database.animations.end()) {
        playing = animation::MotionPoint{
            .animation = static_cast<std::uint32_t>(found - database.animations.begin()),
            .time = matcher->time};
        out["playing"] = json::Object{
            {"animation", matcher->animation}, {"time", matcher->time}, {"cost", matcher->cost}};
        if (!matcher->previous.empty()) {
            out["playing"]["previous"] = matcher->previous;
            out["playing"]["blend"] = matcher->blend;
        }
    } else {
        out["playing"] = nullptr;
    }
    out["velocity"] = point_value(velocity);
    out["facing"] = point_value(facing);
    const auto query = animation::motion_query(database, *model, playing, velocity, facing);
    json::Array matches;
    for (const animation::MotionMatch& match :
         animation::motion_search(database, query, count, playing.has_value())) {
        const animation::MotionFrame& frame = database.frames[match.frame];
        matches.emplace_back(json::Object{{"animation", database.animations[frame.animation]},
                                          {"time", frame.time},
                                          {"cost", match.cost},
                                          {"pose_cost", match.pose_cost}});
    }
    out["matches"] = std::move(matches);
    if (!matcher->invalid.empty()) {
        out["invalid"] = matcher->invalid;
    }
    return Reply::success(rounded(out));
}

// A glTF model's meshes, materials, images and parts, as a Model3D draws them.
Reply model_inspect(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    std::string path = text(params, "path");
    if (id.empty() == path.empty()) {
        return param_error(code::kInvalidParams, "",
                           "give id (an entity whose Model3D draws a model) or path (a "
                           ".gltf, .glb, .obj, .fbx, .blend or .model.json file)");
    }
    const world::World& world = session.world();
    if (!id.empty()) {
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            return unknown_entity(world, id, "/id");
        }
        const auto* instance = world.ecs().try_get<world::Model3D>(entity);
        if (instance == nullptr || instance->mesh.empty()) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id) + (instance == nullptr ? " has no Model3D"
                                                                 : "'s Model3D draws no model"));
        }
        path = instance->mesh;
    } else if (!scene3d::is_model_path(path) && !asset::is_made_path(path)) {
        return param_error(code::kInvalidParams, "/path",
                           quoted(path) +
                               " isn't a model: give a .gltf, .glb, .obj, .fbx, "
                               ".blend, USD, Alembic or .model.json file, or a made mesh");
    }
    auto loaded = session.assets().load<scene3d::Model>(path);
    if (!loaded) {
        return param_error(loaded.error(), id.empty() ? "/path" : "/id");
    }
    const scene3d::Model& model = *loaded.value();
    if (flag(params, "brief")) {
        return Reply::success(brief_model(scene3d::summarize(model)));
    }
    json::Value result;
    result["meshes"] = json::Array{};
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        std::size_t vertices = 0;
        std::size_t triangles = 0;
        json::Array materials;
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            vertices += surface.vertices.size();
            triangles += surface.indices.size() / 3;
            materials.emplace_back(surface.material);
        }
        json::Value out;
        out["name"] = mesh.name;
        out["materials"] = std::move(materials);
        out["vertices"] = vertices;
        out["triangles"] = triangles;
        // The triangles at each coarser LOD, a surface with fewer LODs counted at its coarsest.
        std::size_t lod_count = 0;
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            lod_count = std::max(lod_count, surface.lods.size());
        }
        for (std::size_t lod = 0; lod < lod_count; ++lod) {
            std::size_t lod_triangles = 0;
            for (const scene3d::ModelSurface& surface : mesh.surfaces) {
                lod_triangles +=
                    (surface.lods.empty()
                         ? surface.indices.size()
                         : surface.lods[std::min(lod, surface.lods.size() - 1)].indices.size()) /
                    3;
            }
            out["lods"].push_back(lod_triangles);
        }
        // Its blend shapes, by name with their weights, for a mesh that has them.
        for (std::size_t k = 0; k < mesh.blend_shapes.size(); ++k) {
            out["blend_shapes"][mesh.blend_shapes[k]] =
                rounded(json::Value(k < mesh.blend_weights.size() ? mesh.blend_weights[k] : 0.0F));
        }
        result["meshes"].push_back(std::move(out));
    }
    // Each material's Surface3D fields that differ from the defaults, and the images
    // its textures sample.
    const json::Value defaults = world::to_json(world, world::Surface3D{});
    result["materials"] = json::Array{};
    for (const scene3d::ModelMaterial& material : model.materials) {
        json::Value standard = world::to_json(world, material.standard);
        json::Object changed;
        for (auto& [field, value] : standard.as_object()) {
            if (value != *defaults.find(field)) {
                changed.emplace(field, std::move(value));
            }
        }
        json::Value out;
        out["name"] = material.name;
        out["standard"] = rounded(json::Value(std::move(changed)));
        const auto texture = [&](std::string_view name, int image) {
            if (image >= 0) {
                out["textures"][name] = image;
            }
        };
        texture("albedo", material.albedo_image);
        texture("metallic", material.metallic_image);
        texture("roughness", material.roughness_image);
        texture("normal", material.normal_image);
        texture("emission", material.emission_image);
        result["materials"].push_back(std::move(out));
    }
    result["images"] = json::Array{};
    for (const scene3d::ModelImage& image : model.images) {
        json::Value out;
        if (image.path.empty()) {
            out["size"] = json::Array{image.image.width, image.image.height};
        } else {
            out["path"] = image.path;
        }
        result["images"].push_back(std::move(out));
    }
    result["parts"] = json::Array{};
    for (const scene3d::ModelPart& part : model.parts) {
        json::Value out;
        out["node"] = part.node;
        out["mesh"] = part.mesh;
        if (part.skin >= 0) {
            out["skin"] = part.skin;
        }
        result["parts"].push_back(std::move(out));
    }
    // Skins and animations only for a model that has them; skeleton.get lists the bones.
    for (const scene3d::ModelSkin& skin : model.skins) {
        json::Value out;
        out["name"] = skin.name;
        out["joints"] = skin.joints.size();
        result["skins"].push_back(std::move(out));
    }
    for (const scene3d::ModelAnimation& animation : model.animations) {
        json::Value out;
        out["name"] = animation.name;
        out["length"] = rounded(json::Value(animation.length));
        if (animation.loop) {
            out["loop"] = true;
        }
        out["tracks"] = animation.tracks.size() + animation.blend_tracks.size();
        result["animations"].push_back(std::move(out));
    }
    // Collision only for a model that has it.
    for (const scene3d::ModelCollision& shape : model.collision) {
        json::Value out;
        out["name"] = shape.node;
        out["shape"] = shape.convex ? "convex" : "trimesh";
        out["points"] = shape.points.size();
        out["triangles"] = shape.indices.size() / 3;
        result["collision"].push_back(std::move(out));
    }
    const scene3d::Bounds box = scene3d::bounds(model);
    result["bounds"]["min"] = rounded(json::Array{box.min.x, box.min.y, box.min.z});
    result["bounds"]["max"] = rounded(json::Array{box.max.x, box.max.y, box.max.z});
    return Reply::success(std::move(result));
}

// The bones of the model an entity's Model3D draws, posed as it draws them: by the
// animation its Animator plays from a model, then its Skeleton3D.
Reply skeleton_get(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    if (world.ecs().all_of<world::Skeleton2D>(entity)) {
        return detail::skeleton_get_2d(session, entity, params);
    }
    const auto* instance = world.ecs().try_get<world::Model3D>(entity);
    if (instance == nullptr || instance->mesh.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + (instance == nullptr ? " has no Model3D or Skeleton2D"
                                                             : "'s Model3D draws no model"));
    }
    auto loaded = session.assets().load<scene3d::Model>(instance->mesh);
    if (!loaded) {
        return param_error(loaded.error(), "/id");
    }
    const scene3d::Model& model = *loaded.value();
    if (model.nodes.empty()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(instance->mesh) + " has no nodes to pose, as OBJ models haven't");
    }
    std::vector<std::string> names;
    names.reserve(model.nodes.size());
    for (const scene3d::ModelNode& node : model.nodes) {
        names.push_back(node.name);
    }
    std::vector<std::size_t> wanted;
    if (const json::Value* bones = params.find("bones"); bones != nullptr) {
        const json::Array& list = bones->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const int node = scene3d::find_node(model, list[i].as_string());
            if (node < 0) {
                std::string message =
                    quoted(instance->mesh) + " has no bone " + quoted(list[i].as_string());
                add_hint(message, list[i].as_string(), names);
                return param_error(code::kInvalidParams, "/bones/" + std::to_string(i), message);
            }
            wanted.push_back(static_cast<std::size_t>(node));
        }
    }
    const std::vector<scene3d::ClipSample> clips = scene3d::clips(world, entity);
    json::Value result;
    result["model"] = instance->mesh;
    result["clips"] = json::Array{};
    for (const scene3d::ClipSample& clip : clips) {
        json::Value out;
        out["animation"] = clip.animation;
        if (clip.model != instance->mesh) {
            out["model"] = clip.model;
        }
        out["time"] = rounded(json::Value(clip.time));
        // An AnimationGraph blends several.
        if (clip.weight != 1.0F) {
            out["weight"] = rounded(json::Value(static_cast<double>(clip.weight)));
        }
        result["clips"].push_back(std::move(out));
    }
    result["bones"] = json::Array{};
    if (wanted.empty()) {
        // The tree, parents first.
        for (const scene3d::ModelNode& node : model.nodes) {
            json::Value out;
            out["name"] = node.name;
            if (node.parent >= 0) {
                out["parent"] = model.nodes[static_cast<std::size_t>(node.parent)].name;
            }
            result["bones"].push_back(std::move(out));
        }
        return Reply::success(std::move(result));
    }
    const scene3d::ModelLoader load =
        [&session](const std::string& path) -> Result<std::shared_ptr<const scene3d::Model>> {
        auto found = session.assets().load<scene3d::Model>(path);
        if (!found) {
            return found.error();
        }
        return found.value().share();
    };
    const auto* skeleton = world.ecs().try_get<world::Skeleton3D>(entity);
    std::vector<scene3d::NodePose> pose = scene3d::pose_of(model, clips, skeleton, load);
    const world::Tree3D tree(world);
    const world::Affine3D place = tree.global(entity);
    // After the IK modifiers, as drawn.
    scene3d::apply_modifiers(
        world, entity, model, place, [&tree](entt::entity e) { return tree.global(e); }, pose);
    const std::vector<world::Affine3D> globals = scene3d::node_globals(model, pose);
    for (const std::size_t node : wanted) {
        const scene3d::NodePose& local = pose[node];
        json::Value out;
        out["name"] = model.nodes[node].name;
        if (model.nodes[node].parent >= 0) {
            out["parent"] = model.nodes[static_cast<std::size_t>(model.nodes[node].parent)].name;
        }
        out["position"] = point_value(local.position);
        out["rotation"] = point_value(world::euler(world::rotation_basis(local.rotation)));
        out["scale"] = point_value(local.scale);
        out["world_position"] = point_value((place * globals[node]).origin);
        result["bones"].push_back(std::move(out));
    }
    return Reply::success(std::move(result));
}

// What a solid root shape makes: its size, its surfaces by material and what couldn't be made.
Reply solid_get(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    if (!scene3d::csg_shape_of(world, entity)) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " has no CSG shape");
    }
    const world::Tree3D tree(world);
    entt::entity root = entity;
    while (!scene3d::is_csg_root(world, tree, root)) {
        root = tree.parent(root);
    }
    if (root != entity) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " is part of the CSG shape " + quoted(world.id_of(root)) +
                               ", which makes the mesh: ask for " + quoted(world.id_of(root)));
    }
    const std::shared_ptr<const scene3d::CsgMesh> mesh = scene3d::csg_mesh(world, tree, root);
    json::Value result;
    std::size_t vertices = 0;
    for (const scene3d::MeshSurface& surface : mesh->surfaces) {
        vertices += surface.vertices.size();
    }
    result["triangles"] = mesh->triangles;
    result["vertices"] = vertices;
    result["aabb"]["min"] = rounded(json::Array{mesh->min.x, mesh->min.y, mesh->min.z});
    result["aabb"]["max"] = rounded(json::Array{mesh->max.x, mesh->max.y, mesh->max.z});
    // The volume its faces enclose, from the triangles use_collision would collide with.
    double volume = 0.0;
    const std::vector<Vec3>& faces = *mesh->collision;
    for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
        const Vec3 a = faces[i];
        const Vec3 b = faces[i + 1];
        const Vec3 c = faces[i + 2];
        volume -= ((static_cast<double>(a.x) *
                    ((static_cast<double>(b.y) * c.z) - (static_cast<double>(b.z) * c.y))) +
                   (static_cast<double>(a.y) *
                    ((static_cast<double>(b.z) * c.x) - (static_cast<double>(b.x) * c.z))) +
                   (static_cast<double>(a.z) *
                    ((static_cast<double>(b.x) * c.y) - (static_cast<double>(b.y) * c.x)))) /
                  6.0;
    }
    result["volume"] = rounded(json::Value(volume));
    // Each surface's material: the Surface3D fields that differ from the defaults, a SolidMesh3D
    // model's material, or none for the default material.
    const json::Value defaults = world::to_json(world, world::Surface3D{});
    result["surfaces"] = json::Array{};
    for (const scene3d::MeshSurface& surface : mesh->surfaces) {
        json::Value out;
        out["triangles"] = surface.indices.size() / 3;
        const scene3d::SurfaceMaterial& material = surface.material;
        if (material.standard) {
            json::Value standard = world::to_json(world, *material.standard);
            json::Object changed;
            for (auto& [field, value] : standard.as_object()) {
                if (value != *defaults.find(field)) {
                    changed.emplace(field, std::move(value));
                }
            }
            out["material"] = rounded(json::Value(std::move(changed)));
        } else if (material.model != nullptr) {
            out["model"] = material.model_path;
            out["model_material"] = material.model_material;
        }
        result["surfaces"].push_back(std::move(out));
    }
    if (!mesh->problems.empty()) {
        json::Array problems;
        for (const scene3d::Problem& problem : mesh->problems) {
            json::Value item;
            item["id"] = world.id_of(problem.entity);
            item["path"] = problem.path;
            item["message"] = problem.message;
            problems.push_back(std::move(item));
        }
        result["problems"] = std::move(problems);
    }
    return Reply::success(std::move(result));
}

// A Spline2D's or Spline3D's curve, baked: its length, the points at offsets along it with the way
// it goes there, and the point of it nearest to another.
Reply path_get(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const bool cubic = flag(params, "cubic");
    const bool global = flag(params, "global");
    const json::Value* closest_to = params.find("closest_to");
    // Offsets along the curve, then ratios of its length.
    const auto offsets = [&](float length) {
        std::vector<float> out;
        if (const json::Value* given = params.find("offsets"); given != nullptr) {
            for (const json::Value& offset : given->as_array()) {
                out.push_back(static_cast<float>(offset.as_double()));
            }
        }
        if (const json::Value* given = params.find("ratios"); given != nullptr) {
            for (const json::Value& ratio : given->as_array()) {
                out.push_back(static_cast<float>(ratio.as_double()) * length);
            }
        }
        return out;
    };
    json::Value result;
    if (const auto* path = world.ecs().try_get<const world::Spline2D>(entity); path != nullptr) {
        const std::shared_ptr<const world::Curve2D> curve = world::curve_2d(world, entity);
        const world::Affine2D place =
            global ? world::Tree2D(world).global_affine(entity) : world::Affine2D{};
        result["points"] = path->points.size();
        result["baked_points"] = curve->points().size();
        result["length"] = rounded(curve->length());
        json::Array samples;
        for (const float offset : offsets(curve->length())) {
            const world::Affine2D at = place * curve->sample_with_rotation(offset, cubic);
            json::Value sample;
            sample["offset"] = rounded(std::clamp(offset, 0.0F, curve->length()));
            sample["position"] = point_value(at.origin);
            sample["rotation"] = rounded(slash::atan2(at.x.y, at.x.x));
            samples.push_back(std::move(sample));
        }
        if (!samples.empty()) {
            result["samples"] = std::move(samples);
        }
        if (closest_to != nullptr) {
            if (closest_to->size() != 2) {
                return param_error(code::kInvalidParams, "/closest_to",
                                   "a Spline2D's points are [x, y]");
            }
            const auto xy = floats<2>(*closest_to);
            const Vec2 to = place.inverse().apply({xy[0], xy[1]});
            result["closest"]["offset"] = rounded(curve->closest_offset(to));
            result["closest"]["position"] = point_value(place.apply(curve->closest_point(to)));
        }
        return Reply::success(std::move(result));
    }
    const auto* path = world.ecs().try_get<const world::Spline3D>(entity);
    if (path == nullptr) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " has no Spline2D or Spline3D");
    }
    const std::shared_ptr<const world::Curve3D> curve = world::curve_3d(world, entity);
    const world::Affine3D place = global ? world::Tree3D(world).global(entity) : world::Affine3D{};
    result["points"] = path->points.size();
    result["baked_points"] = curve->points().size();
    result["length"] = rounded(curve->length());
    json::Array samples;
    for (const float offset : offsets(curve->length())) {
        const world::Affine3D at = place * curve->sample_with_rotation(offset, cubic, true);
        json::Value sample;
        sample["offset"] = rounded(std::clamp(offset, 0.0F, curve->length()));
        sample["position"] = point_value(at.origin);
        sample["rotation"] = point_value(world::euler(world::orthonormalized(at)));
        sample["up"] = point_value(place.basis(curve->sample_up_vector(offset, true)));
        sample["tilt"] = rounded(curve->sample_tilt(offset));
        samples.push_back(std::move(sample));
    }
    if (!samples.empty()) {
        result["samples"] = std::move(samples);
    }
    if (closest_to != nullptr) {
        if (closest_to->size() != 3) {
            return param_error(code::kInvalidParams, "/closest_to",
                               "a Spline3D's points are [x, y, z]");
        }
        const Vec3 to = place.inverse().apply(vec3_of(*closest_to));
        result["closest"]["offset"] = rounded(curve->closest_offset(to));
        result["closest"]["position"] = point_value(place.apply(curve->closest_point(to)));
    }
    return Reply::success(std::move(result));
}

// ---- Grid maps ----

// The most cells one gridmap command takes.
constexpr std::int64_t kMaxGridCells = 65536;

// An entity's BlockMap3D, its mesh library (if it names one) and its cells.
struct GridTarget {
    entt::entity entity = entt::null;
    asset::Handle<scene3d::MeshLibrary> library;
    scene3d::GridCells cells;
};

std::optional<Reply> find_gridmap(Session& session, const std::string& id, GridTarget& out) {
    world::World& world = session.world();
    out.entity = world.find(id);
    if (out.entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* map = world.ecs().try_get<world::BlockMap3D>(out.entity);
    if (map == nullptr) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " has no BlockMap3D");
    }
    if (!map->blocks.empty()) {
        auto library = session.assets().load<scene3d::MeshLibrary>(map->blocks);
        if (!library) {
            return param_error(library.error(), "/id");
        }
        out.library = std::move(library).value();
    }
    auto cells = scene3d::decode_grid_cells(*map);
    if (!cells) {
        return param_error(code::kInvalidArgument, "/id",
                           quoted(id) + "'s BlockMap3D" + cells.error().message);
    }
    out.cells = std::move(cells).value();
    return std::nullopt;
}

Vec3i grid_cell(const json::Value& value) {
    const json::Array& xyz = value.as_array();
    return {static_cast<int>(xyz[0].as_int()), static_cast<int>(xyz[1].as_int()),
            static_cast<int>(xyz[2].as_int())};
}

// The cells a gridmap command names, as "cells" or "box".
std::optional<Reply> target_grid_cells(const json::Value& params, std::vector<Vec3i>& out) {
    const json::Value* cells = params.find("cells");
    const json::Value* box = params.find("box");
    if ((cells == nullptr) == (box == nullptr)) {
        return param_error(code::kInvalidParams, "",
                           "give cells, a list of [x, y, z], or box, [x, y, z, width, height, "
                           "depth]");
    }
    if (cells != nullptr) {
        for (const json::Value& cell : cells->as_array()) {
            out.push_back(grid_cell(cell));
        }
        return std::nullopt;
    }
    std::array<std::int64_t, 6> extent{};
    for (std::size_t i = 0; i < extent.size(); ++i) {
        extent[i] = box->as_array()[i].as_int();
    }
    const auto [x, y, z, width, height, depth] = extent;
    if (width * height * depth > kMaxGridCells) {
        return param_error(code::kInvalidParams, "/box",
                           "covers " + std::to_string(width * height * depth) +
                               " cells; the most is " + std::to_string(kMaxGridCells));
    }
    if (x + width - 1 > scene3d::kMaxGridCell || y + height - 1 > scene3d::kMaxGridCell ||
        z + depth - 1 > scene3d::kMaxGridCell) {
        return param_error(code::kInvalidParams, "/box",
                           "reaches past 32767, the last cell along each axis");
    }
    for (std::int64_t floor = y; floor < y + height; ++floor) {
        for (std::int64_t row = z; row < z + depth; ++row) {
            for (std::int64_t column = x; column < x + width; ++column) {
                out.push_back(
                    {static_cast<int>(column), static_cast<int>(floor), static_cast<int>(row)});
            }
        }
    }
    return std::nullopt;
}

// Sets cells to one item, or erases them.
Reply blockmap_set(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    GridTarget target;
    if (auto failed = find_gridmap(session, id, target)) {
        return std::move(*failed);
    }
    std::vector<Vec3i> cells;
    if (auto failed = target_grid_cells(params, cells)) {
        return std::move(*failed);
    }
    std::optional<scene3d::GridItem> placed;
    if (const json::Value& item = *params.find("item"); !item.is_null()) {
        const std::string& name = item.as_string();
        if (!target.library) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id) + "'s BlockMap3D has no blocks file to place items from");
        }
        const auto& items = target.library->items;
        if (!items.contains(name)) {
            std::vector<std::string_view> names;
            names.reserve(items.size());
            for (const auto& [each, unused] : items) {
                names.emplace_back(each);
            }
            std::string message = "the mesh library has no item " + quoted(name);
            add_hint(message, name, names);
            return param_error(code::kNotFound, "/item", message);
        }
        placed = scene3d::GridItem{.item = name, .orientation = 0};
        if (const json::Value* orientation = params.find("orientation"); orientation != nullptr) {
            placed->orientation = static_cast<int>(orientation->as_int());
        }
    }
    std::size_t changed = 0;
    for (const Vec3i cell : cells) {
        if (!placed) {
            changed += target.cells.erase(cell);
            continue;
        }
        const auto it = target.cells.find(cell);
        if (it == target.cells.end() || !(it->second == *placed)) {
            target.cells.insert_or_assign(cell, *placed);
            ++changed;
        }
    }
    if (changed > 0) {
        auto& map = session.world().ecs().get<world::BlockMap3D>(target.entity);
        scene3d::encode_grid_cells(target.cells, map);
    }
    return Reply::success(changed_json(id, changed));
}

// A BlockMap3D's cells as its legend and floors, with its library's items and the problems making
// them; or given cells' items and centers; or the cells points are in.
Reply blockmap_get(Session& session, const json::Value& params) {
    const std::string id = text(params, "id");
    GridTarget target;
    if (auto failed = find_gridmap(session, id, target)) {
        return std::move(*failed);
    }
    const world::World& world = session.world();
    const auto& map = world.ecs().get<world::BlockMap3D>(target.entity);
    const world::Affine3D place =
        flag(params, "global") ? world::Tree3D(world).global(target.entity) : world::Affine3D{};
    const auto held = [&](Vec3i cell, json::Value& out) {
        out["cell"] = json::Array{cell.x, cell.y, cell.z};
        const auto it = target.cells.find(cell);
        if (it == target.cells.end()) {
            out["item"] = nullptr;
            return;
        }
        out["item"] = it->second.item;
        if (it->second.orientation != 0) {
            out["orientation"] = it->second.orientation;
        }
    };
    json::Value result;
    const json::Value* cells = params.find("cells");
    const json::Value* points = params.find("points");
    if (cells != nullptr) {
        json::Array out;
        for (const json::Value& cell : cells->as_array()) {
            const Vec3i at = grid_cell(cell);
            json::Value each;
            held(at, each);
            each["center"] = point_value(place.apply(scene3d::map_to_local(map, at)));
            out.push_back(std::move(each));
        }
        result["cells"] = std::move(out);
    }
    if (points != nullptr) {
        const world::Affine3D to_map = place.inverse();
        json::Array out;
        for (const json::Value& point : points->as_array()) {
            json::Value each;
            held(scene3d::local_to_map(map, to_map.apply(vec3_of(point))), each);
            out.push_back(std::move(each));
        }
        result["points"] = std::move(out);
    }
    if (cells != nullptr || points != nullptr) {
        return Reply::success(std::move(result));
    }
    result["cells"] = target.cells.size();
    result["legend"] = json::Object{};
    for (const auto& [key, item] : map.legend) {
        result["legend"][key] = item;
    }
    json::Array floors;
    for (const world::GridFloor& floor : map.floors) {
        json::Value out;
        out["y"] = floor.y;
        out["origin"] = json::Array{floor.origin.x, floor.origin.y};
        json::Array rows;
        for (const std::string& row : floor.rows) {
            rows.emplace_back(row);
        }
        out["rows"] = std::move(rows);
        floors.push_back(std::move(out));
    }
    result["floors"] = std::move(floors);
    if (target.library) {
        json::Array items;
        for (const auto& [name, unused] : target.library->items) {
            items.emplace_back(name);
        }
        result["items"] = std::move(items);
    }
    const std::shared_ptr<const scene3d::GridMesh> mesh = scene3d::grid_mesh(world, target.entity);
    if (!mesh->problems.empty()) {
        json::Array problems;
        for (const scene3d::Problem& problem : mesh->problems) {
            json::Value item;
            item["path"] = problem.path;
            item["message"] = problem.message;
            problems.push_back(std::move(item));
        }
        result["problems"] = std::move(problems);
    }
    return Reply::success(std::move(result));
}

Reply ui_press(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    bool button = false;
    bool disabled = false;
    const auto take = [&](const auto* each) {
        if (each != nullptr) {
            button = true;
            disabled = disabled || each->disabled;
        }
    };
    take(world.ecs().try_get<world::Button>(entity));
    take(world.ecs().try_get<world::CheckBox>(entity));
    take(world.ecs().try_get<world::ToggleSwitch>(entity));
    take(world.ecs().try_get<world::Dropdown>(entity));
    take(world.ecs().try_get<world::MenuButton>(entity));
    take(world.ecs().try_get<world::ImageButton>(entity));
    if (!button) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " isn't a button: it has no Button, CheckBox, "
                                        "ToggleSwitch, Dropdown, MenuButton or "
                                        "ImageButton");
    }
    if (disabled) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " is disabled, so it can't be pressed");
    }
    ui::press(world, entity);
    json::Value result;
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

Reply ui_focus(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const json::Value* id = params.find("id");
    if (id->is_null()) {
        ui::release_focus(world);
    } else {
        const entt::entity entity = world.find(id->as_string());
        if (entity == entt::null) {
            return unknown_entity(world, id->as_string(), "/id");
        }
        if (!ui::is_control(world, entity)) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id->as_string()) +
                                   " isn't a control: it has no Widget or UI component");
        }
        if (!ui::grab_focus(world, entity)) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id->as_string()) +
                                   " can't take focus: it is hidden, or its focus_mode is "
                                   "\"none\" (the default for controls that aren't buttons or "
                                   "LineEdits)");
        }
    }
    json::Value result;
    const entt::entity owner = ui::focus_owner(world);
    result["focused"] = owner != entt::null ? json::Value(world.id_of(owner)) : json::Value();
    return Reply::success(std::move(result));
}

// IDs of entities, for related controls; those without one are left out.
json::Array ids_of(const world::World& world, const std::vector<entt::entity>& entities) {
    json::Array out;
    for (const entt::entity entity : entities) {
        if (const std::string_view id = world.id_of(entity); !id.empty()) {
            out.emplace_back(id);
        }
    }
    return out;
}

// An accessibility tree element as JSON, with its children, leaving out what is as by default.
json::Value access_element(const world::World& world, const ui::AccessTree& tree,
                           std::size_t index) {
    const ui::AccessElement& element = tree.elements[index];
    json::Value out;
    if (const std::string_view id = world.id_of(element.entity); !id.empty()) {
        out["id"] = id;
    }
    if (element.item >= 0) {
        out["item"] = element.item;
    }
    out["role"] = element.role;
    const auto put = [&out](std::string_view key, const std::string& value) {
        if (!value.empty()) {
            out[std::string(key)] = value;
        }
    };
    put("name", element.name);
    put("description", element.description);
    put("value", element.value);
    put("placeholder", element.placeholder);
    put("tooltip", element.tooltip);
    put("popup", element.popup_type);
    if (element.live != "off") {
        out["live"] = element.live;
    }
    if (element.checked) {
        out["checked"] = *element.checked;
    }
    if (element.range) {
        const auto& range = *element.range;
        out["range"] = rounded(json::Array{range[0], range[1], range[2], range[3]});
    }
    if (element.color) {
        out["color"] = rounded(
            json::Array{element.color->x, element.color->y, element.color->z, element.color->w});
    }
    if (element.selection) {
        out["selection"] = json::Array{(*element.selection)[0], (*element.selection)[1]};
    }
    out["rect"] =
        rounded(json::Array{element.rect.x, element.rect.y, element.rect.z, element.rect.w});
    if (element.selected) {
        out["selected"] = true;
    }
    if (tree.focus == index) {
        out["focused"] = true;
    }
    if (!element.flags.empty()) {
        json::Array flags;
        for (const std::string_view flag : element.flags) {
            flags.emplace_back(flag);
        }
        out["flags"] = std::move(flags);
    }
    if (!element.actions.empty()) {
        json::Array actions;
        for (const std::string_view action : element.actions) {
            actions.emplace_back(action);
        }
        out["actions"] = std::move(actions);
    }
    const auto related = [&](std::string_view key, const std::vector<entt::entity>& entities) {
        if (json::Array ids = ids_of(world, entities); !ids.empty()) {
            out[std::string(key)] = std::move(ids);
        }
    };
    related("controls", element.controls);
    related("described_by", element.described_by);
    related("labeled_by", element.labeled_by);
    related("flow_to", element.flow_to);
    related("radio_group", element.radio_group);
    if (!element.children.empty()) {
        json::Array children;
        for (const std::size_t child : element.children) {
            children.push_back(access_element(world, tree, child));
        }
        out["children"] = std::move(children);
    }
    return out;
}

Reply ui_accessibility(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    text::Fonts* fonts = ui::fonts(world);
    SLASH_ASSERT(fonts != nullptr, "sessions install ui");
    Vec2 viewport = ui::settings(world).viewport;
    if (const json::Value* size = params.find("viewport"); size != nullptr) {
        viewport = {static_cast<float>(size->as_array()[0].as_double()),
                    static_cast<float>(size->as_array()[1].as_double())};
    }
    std::vector<entt::entity> wanted;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        const json::Array& list = ids->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string& id = list[i].as_string();
            const entt::entity entity = world.find(id);
            if (entity == entt::null) {
                return unknown_entity(world, id, "/ids/" + std::to_string(i));
            }
            wanted.push_back(entity);
        }
    }
    const json::Value* hidden = params.find("hidden");
    const ui::Layout layout = ui::layout(world, *fonts, viewport);
    const ui::AccessTree tree =
        ui::accessibility_tree(world, layout, hidden != nullptr && hidden->as_bool());
    json::Array elements;
    if (wanted.empty()) {
        for (const std::size_t root : tree.roots) {
            elements.push_back(access_element(world, tree, root));
        }
    } else {
        for (const entt::entity entity : wanted) {
            for (std::size_t i = 0; i < tree.elements.size(); ++i) {
                if (tree.elements[i].entity == entity && tree.elements[i].item < 0 &&
                    !tree.elements[i].menu) {
                    elements.push_back(access_element(world, tree, i));
                    break;
                }
            }
        }
    }
    // Problems of the controls returned.
    std::set<std::string, std::less<>> shown;
    const auto collect = [&](const auto& self, const json::Value& element) -> void {
        if (const json::Value* id = element.find("id"); id != nullptr) {
            shown.insert(id->as_string());
        }
        if (const json::Value* children = element.find("children"); children != nullptr) {
            for (const json::Value& child : children->as_array()) {
                self(self, child);
            }
        }
    };
    for (const json::Value& element : elements) {
        collect(collect, element);
    }
    json::Value result;
    result["tree"] = std::move(elements);
    result["enabled"] = ui::accessibility_enabled(world);
    json::Array problems;
    for (const ui::Problem& problem : ui::accessibility_problems(world, tree)) {
        if (!shown.contains(problem.id)) {
            continue;
        }
        json::Value item;
        item["id"] = problem.id;
        item["path"] = problem.path;
        item["message"] = problem.message;
        problems.push_back(std::move(item));
    }
    if (!problems.empty()) {
        result["problems"] = std::move(problems);
    }
    return Reply::success(std::move(result));
}

Reply ui_accessibility_action(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const json::Value* item = params.find("item");
    const json::Value* value = params.find("value");
    const Result<void> done = ui::accessibility_action(
        world, entity, text(params, "action"), value != nullptr ? *value : json::Value(),
        item != nullptr ? static_cast<int>(item->as_double()) : -1);
    if (!done) {
        return param_error(code::kInvalidParams, item != nullptr ? "/item" : "/action",
                           quoted(id) + ": " + done.error().message);
    }
    json::Value result;
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

// The entity an "id" param names, if it has a popup menu: a PopupList, Dropdown or
// MenuButton.
Result<entt::entity> popup_owner(const world::World& world, const std::string& id) {
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        std::string message = "no entity has the id " + quoted(id);
        add_hint(message, id, world.ids());
        return make_error(ErrorCode::NotFound, std::move(message));
    }
    if (!world.ecs().any_of<world::PopupList, world::Dropdown, world::MenuButton>(entity)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(id) + " has no popup menu: it has no PopupList, Dropdown "
                                       "or MenuButton");
    }
    return entity;
}

Reply ui_popup(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const auto owner = popup_owner(world, id);
    if (!owner) {
        return param_error(owner.error(), "/id");
    }
    const json::Value* open = params.find("open");
    if (open == nullptr || open->as_bool()) {
        if (!ui::open_popup(world, owner.value())) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id) + " is hidden, so its popup can't open");
        }
    } else {
        ui::close_popup(world, owner.value());
    }
    json::Array ids;
    for (const entt::entity each : ui::open_popups(world)) {
        ids.emplace_back(world.id_of(each));
    }
    json::Value result;
    result["open"] = std::move(ids);
    return Reply::success(std::move(result));
}

Reply ui_select(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const auto owner = popup_owner(world, id);
    if (!owner) {
        return param_error(owner.error(), "/id");
    }
    const entt::entity entity = owner.value();
    const std::vector<world::PopupMenuItem> items = ui::popup_items(world, entity);
    const json::Value* by_index = params.find("index");
    const json::Value* by_id = params.find("item_id");
    const json::Value* by_text = params.find("text");
    if (static_cast<int>(by_index != nullptr) + static_cast<int>(by_id != nullptr) +
            static_cast<int>(by_text != nullptr) !=
        1) {
        return param_error(code::kInvalidParams, "", "give one of index, item_id or text");
    }
    std::string path;
    std::size_t index = items.size();
    if (by_index != nullptr) {
        path = "/index";
        index = static_cast<std::size_t>(by_index->as_double());
        if (index >= items.size()) {
            return param_error(code::kInvalidParams, path,
                               quoted(id) + " has " + std::to_string(items.size()) + " items");
        }
    } else if (by_id != nullptr) {
        path = "/item_id";
        const auto wanted = static_cast<int>(by_id->as_double());
        for (std::size_t i = 0; i < items.size() && index == items.size(); ++i) {
            if (ui::item_id(items[i], i) == wanted) {
                index = i;
            }
        }
        if (index == items.size()) {
            return param_error(code::kNotFound, path,
                               "no item of " + quoted(id) + " has the id " +
                                   std::to_string(wanted));
        }
    } else {
        path = "/text";
        const std::string& wanted = by_text->as_string();
        std::vector<std::string_view> texts;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].separator) {
                continue;
            }
            texts.emplace_back(items[i].text);
            if (index == items.size() && items[i].text == wanted) {
                index = i;
            }
        }
        if (index == items.size()) {
            std::string message = "no item of " + quoted(id) + " reads " + quoted(wanted);
            add_hint(message, wanted, texts);
            return param_error(code::kNotFound, path, message);
        }
    }
    const world::PopupMenuItem& item = items[index];
    const std::string which = "item " + std::to_string(index) + " of " + quoted(id);
    if (item.separator) {
        return param_error(code::kInvalidParams, path, which + " is a separator");
    }
    if (item.disabled) {
        return param_error(code::kInvalidParams, path, which + " is disabled");
    }
    if (!ui::select_item(world, entity, static_cast<int>(index))) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " is disabled, so nothing can be picked from it");
    }
    json::Value result;
    result["index"] = static_cast<std::int64_t>(index);
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

// The control an "id" param names, as a param error if it names none.
Result<entt::entity> control_named(const world::World& world, const std::string& id) {
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        std::string message = "no entity has the id " + quoted(id);
        add_hint(message, id, world.ids());
        return make_error(ErrorCode::NotFound, std::move(message));
    }
    if (!ui::is_control(world, entity)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(id) + " isn't a control: it has no Widget or UI component");
    }
    return entity;
}

Reply ui_drag(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const auto from = control_named(world, text(params, "from"));
    if (!from) {
        return param_error(from.error(), "/from");
    }
    const auto to = control_named(world, text(params, "to"));
    if (!to) {
        return param_error(to.error(), "/to");
    }
    ui::drag_and_drop(world, from.value(), to.value());
    json::Value result;
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

Reply ui_tooltip(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const json::Value* show = params.find("show");
    if (show == nullptr || show->as_bool()) {
        const auto control = control_named(world, text(params, "id"));
        if (!control) {
            return param_error(control.error(), "/id");
        }
        ui::show_tooltip(world, control.value());
    } else {
        ui::cancel_tooltip(world);
    }
    json::Value result;
    const ui::Tooltip shown = ui::tooltip(world);
    if (shown.owner == entt::null) {
        result["tooltip"] = json::Value();
    } else {
        result["tooltip"] =
            json::Object{{"id", std::string(world.id_of(shown.owner))}, {"text", shown.text}};
    }
    return Reply::success(std::move(result));
}

// ui.search: TextEdit::search, or every place the text occurs.
Reply ui_search(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    const auto* edit = world.ecs().try_get<world::TextArea>(entity);
    if (edit == nullptr) {
        return param_error(code::kInvalidParams, "/id", quoted(id) + " has no TextArea");
    }
    const json::Value* given_key = params.find("text");
    const std::string key = given_key != nullptr ? given_key->as_string() : edit->search_text;
    if (key.empty()) {
        return param_error(code::kInvalidParams, "/text",
                           given_key != nullptr
                               ? std::string("the text to find is empty")
                               : quoted(id) + " has no search_text; give the text to find");
    }
    std::vector<std::string> flags = edit->search_flags;
    if (const json::Value* given = params.find("flags"); given != nullptr) {
        flags.clear();
        for (const json::Value& flag : given->as_array()) {
            flags.push_back(flag.as_string());
        }
    }
    const ui::SearchOptions options{
        .match_case = std::ranges::find(flags, "match_case") != flags.end(),
        .whole_words = std::ranges::find(flags, "whole_words") != flags.end(),
        .backwards = std::ranges::find(flags, "backwards") != flags.end(),
    };
    json::Value result;
    if (params.find("all") != nullptr && params.find("all")->as_bool()) {
        const auto found = ui::text_edit_search_all(edit->text, key, options);
        const auto max_results = static_cast<std::size_t>(integer(params, "max_results", 100));
        json::Array matches;
        for (std::size_t i = 0; i < found.size() && i < max_results; ++i) {
            matches.emplace_back(json::Array{found[i][0], found[i][1]});
        }
        result["matches"] = std::move(matches);
        result["count"] = static_cast<std::int64_t>(found.size());
        return Reply::success(std::move(result));
    }
    // From the caret unless told where, kept in the text as the caret is.
    const std::vector<std::u32string> lines = [&] {
        std::vector<std::u32string> split{{}};
        for (const char32_t c : to_utf32(edit->text)) {
            if (c == U'\n') {
                split.emplace_back();
            } else if (c != U'\r') {
                split.back().push_back(c);
            }
        }
        return split;
    }();
    int line = std::clamp(edit->caret_line, 0, static_cast<int>(lines.size()) - 1);
    int column = std::clamp(edit->caret_column, 0,
                            static_cast<int>(lines[static_cast<std::size_t>(line)].size()));
    if (const json::Value* from = params.find("from"); from != nullptr) {
        line = static_cast<int>(from->as_array()[0].as_double());
        column = static_cast<int>(from->as_array()[1].as_double());
        if (line >= static_cast<int>(lines.size())) {
            return param_error(code::kInvalidParams, "/from/0",
                               quoted(id) + " has " + std::to_string(lines.size()) + " lines");
        }
        if (column > static_cast<int>(lines[static_cast<std::size_t>(line)].size())) {
            return param_error(code::kInvalidParams, "/from/1",
                               "line " + std::to_string(line) + " has " +
                                   std::to_string(lines[static_cast<std::size_t>(line)].size()) +
                                   " characters");
        }
    }
    const auto found = ui::text_edit_search(edit->text, key, options, line, column);
    result["found"] = found ? json::Value(json::Array{(*found)[0], (*found)[1]}) : json::Value();
    return Reply::success(std::move(result));
}

Reply ui_clipboard(Session& session, const json::Value& params) {
    world::World& world = session.world();
    if (const json::Value* text = params.find("text"); text != nullptr) {
        ui::set_clipboard(world, text->as_string());
    }
    json::Value result;
    result["text"] = ui::clipboard(world);
    return Reply::success(std::move(result));
}

// ---- Input ----

const input::Map& input_map(const Session& session) {
    const input::Map* map = input::map(session.world());
    SLASH_ASSERT(map != nullptr, "sessions install input");
    return *map;
}

// An error for an action the map doesn't have, with the closest name.
json::ValidationError unknown_action(const input::Map& map, std::string_view name,
                                     std::string path) {
    std::string message = "no action " + quoted(name);
    add_hint(message, name, map.names());
    return {std::move(path), std::move(message)};
}

Reply input_inject(Session& session, const json::Value& params) {
    const input::Map& map = input_map(session);
    const json::Array& items = params.find("events")->as_array();
    std::vector<json::ValidationError> errors;
    std::vector<input::Event> events;
    events.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string path = item_path("/events", i);
        auto found = input::validate_event(items[i], input::Use::Event, path);
        if (!found.empty()) {
            errors.insert(errors.end(), found.begin(), found.end());
            continue;
        }
        auto parsed = input::parse_events(items[i]);
        if (!parsed) {
            errors.push_back({path, parsed.error().message});
            continue;
        }
        for (input::Event& event : parsed.value()) {
            if (event.type == input::EventType::Action && !map.has_action(event.action)) {
                errors.push_back(unknown_action(map, event.action, path + "/action"));
                continue;
            }
            events.push_back(std::move(event));
        }
    }
    if (!errors.empty()) {
        return Reply::invalid_params(errors);
    }
    world::World& world = session.world();
    for (input::Event& event : events) {
        input::push(world, std::move(event));
    }
    json::Value result;
    result["queued"] = input::queued(world);
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

Reply input_state(Session& session, const json::Value& params) {
    const input::Map& map = input_map(session);
    std::vector<std::string> actions;
    if (const json::Value* names = params.find("actions"); names != nullptr) {
        std::vector<json::ValidationError> errors;
        const json::Array& items = names->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!map.has_action(items[i].as_string())) {
                errors.push_back(
                    unknown_action(map, items[i].as_string(), item_path("/actions", i)));
            }
            actions.push_back(items[i].as_string());
        }
        if (!errors.empty()) {
            return Reply::invalid_params(errors);
        }
    }
    return Reply::success(input::state_json(session.world(), actions));
}

Reply input_actions(Session& session, const json::Value& params) {
    const input::Map& map = input_map(session);
    json::Value actions = json::Object{};
    if (const json::Value* names = params.find("names"); names != nullptr) {
        std::vector<json::ValidationError> errors;
        const json::Array& items = names->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const input::Action* action = map.find(items[i].as_string());
            if (action == nullptr) {
                errors.push_back(unknown_action(map, items[i].as_string(), item_path("/names", i)));
                continue;
            }
            actions[items[i].as_string()] = input::action_json(*action);
        }
        if (!errors.empty()) {
            return Reply::invalid_params(errors);
        }
    } else {
        for (const auto& [name, action] : map.actions()) {
            if (!input::is_text_action(name)) {
                actions[name] = input::action_json(action);
            }
        }
    }
    // The binding a prompt shows for each action, for the input the player last used or one named.
    if (const json::Value* prompt = params.find("prompt"); prompt != nullptr) {
        const std::string& wanted = prompt->as_string();
        const std::optional<input::GamepadType> type = input::parse_gamepad_type(wanted);
        if (wanted != "last" && wanted != "keyboard" && !type) {
            return Reply::invalid_params(
                {{"/prompt", "no input \"" + wanted +
                                 "\"; expected last, keyboard or a gamepad kind (" +
                                 "standard, xbox_one, ps5, switch_pro, ...)"}});
        }
        for (auto& [name, entry] : actions.as_object()) {
            std::optional<input::Prompt> found;
            if (wanted == "last") {
                found = input::action_prompt(session.world(), name);
            } else {
                found = input::action_prompt(
                    map, name, type ? input::InputKind::Gamepad : input::InputKind::Keyboard,
                    type.value_or(input::GamepadType::Standard));
            }
            json::Value shown;
            if (found) {
                shown["label"] = found->label.label;
                shown["glyph"] = found->label.glyph;
            }
            entry["prompt"] = std::move(shown);
        }
    }
    json::Value result;
    result["actions"] = std::move(actions);
    return Reply::success(std::move(result));
}

// ---- Audio ----

constexpr double kMaxCaptureSeconds = 10.0;
constexpr std::int64_t kDefaultCaptureSlices = 10;

audio::Server& audio_server(Session& session) {
    audio::Server* server = audio::server(session.world());
    SLASH_ASSERT(server != nullptr, "sessions install audio");
    return *server;
}

// Decibels to a tenth, which is finer than an ear can tell and the same on every machine.
json::Value decibels(double db) {
    return short_number(std::round(db * 10.0) / 10.0);
}

// A level in dB, or null for silence: a floor of -200 dB, give or take the tiny offset added to a
// peak.
json::Value level(float db) {
    constexpr float kSilent = -199.0F;
    return db > kSilent ? decibels(db) : json::Value(nullptr);
}

json::Value bus_json(const world::World& world, audio::Server& server, int index) {
    const audio::BusSettings& bus = server.layout().buses[static_cast<std::size_t>(index)];
    json::Value item;
    item["name"] = bus.name;
    item["volume_db"] = decibels(bus.volume_db);
    // The loudest of its speakers.
    float peak_db = -200.0F;
    for (int channel = 0; channel < server.channel_count(); ++channel) {
        const audio::Frame peak = server.bus_peak_db(index, channel);
        peak_db = std::max({peak_db, peak.left, peak.right});
    }
    item["peak_db"] = level(peak_db);
    if (bus.solo) {
        item["solo"] = true;
    }
    if (bus.mute) {
        item["mute"] = true;
    }
    if (bus.bypass_effects) {
        item["bypass_effects"] = true;
    }
    if (index > 0 && bus.send != "Master") {
        item["send"] = bus.send;
    }
    if (!bus.effects.empty()) {
        json::Array effects;
        for (std::size_t i = 0; i < bus.effects.size(); ++i) {
            const audio::EffectSlot& slot = bus.effects[i];
            json::Value effect;
            effect["type"] = slot.type;
            if (!slot.enabled) {
                effect["enabled"] = false;
            }
            const int slot_index = static_cast<int>(i);
            if (const audio::CaptureInstance* capture =
                    audio::capture_effect(server, index, slot_index)) {
                effect["frames_available"] = capture->frames_available();
                if (capture->discarded_frames() > 0) {
                    effect["discarded_frames"] = capture->discarded_frames();
                }
            }
            if (const audio::RecordInstance* record =
                    audio::record_effect(server, index, slot_index)) {
                // As it will be at the next tick, when audio.record's asks apply.
                const audio::RecordingAsks asks = audio::recording_asks(world, index, slot_index);
                if (asks.active.value_or(record->is_recording_active())) {
                    effect["recording"] = true;
                }
                if (!asks.restarts && !record->frames().empty()) {
                    effect["seconds"] =
                        rounded(static_cast<double>(record->frames().size()) / server.mix_rate());
                }
            }
            effects.push_back(std::move(effect));
        }
        item["effects"] = std::move(effects);
    }
    return item;
}

// The index of a bus, or an error naming the closest one.
Result<int> find_bus(const audio::Server& server, std::string_view name) {
    const int index = server.bus_index(name);
    if (index >= 0) {
        return index;
    }
    std::vector<std::string_view> names;
    for (const audio::BusSettings& bus : server.layout().buses) {
        names.emplace_back(bus.name);
    }
    std::string message = "no bus is named " + quoted(name);
    add_hint(message, name, names);
    return make_error(ErrorCode::NotFound, std::move(message));
}

// A player's gains on the speakers past the front pair, in surround: {"center", "lfe", "rear",
// "side"}, those the speaker mode has; null in stereo.
json::Value speakers_json(const audio::Volumes& volume, int channels) {
    if (channels < 2) {
        return {};
    }
    json::Value out;
    out["center"] = rounded(volume[1].left);
    out["lfe"] = rounded(volume[1].right);
    if (channels >= 3) {
        out["rear"] = rounded(json::Array{volume[2].left, volume[2].right});
    }
    if (channels >= 4) {
        out["side"] = rounded(json::Array{volume[3].left, volume[3].right});
    }
    return out;
}

Reply audio_state(Session& session, const json::Value& params) {
    audio::Server& server = audio_server(session);
    json::Value result;
    result["mix_rate"] = server.mix_rate();
    const int channels = server.channel_count();
    if (channels > 1) {
        result["speaker_mode"] = audio::speaker_mode_name(server.speaker_mode());
    }
    json::Array buses;
    for (std::size_t i = 0; i < server.layout().buses.size(); ++i) {
        buses.push_back(bus_json(session.world(), server, static_cast<int>(i)));
    }
    result["buses"] = std::move(buses);
    std::set<std::string, std::less<>> wanted;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        for (const json::Value& id : ids->as_array()) {
            wanted.insert(id.as_string());
        }
    }
    json::Array players;
    for (const audio::PlayerInfo& info : audio::players(session.world())) {
        if (!wanted.empty() && !wanted.contains(info.id)) {
            continue;
        }
        json::Value item;
        item["id"] = info.id;
        item["kind"] = info.kind;
        item["stream"] = info.stream;
        item["bus"] = info.bus;
        item["voices"] = info.voices;
        if (info.voices > 0) {
            item["position"] = rounded(info.position);
        }
        if (info.length > 0.0) {
            item["length"] = rounded(info.length);
        }
        if (info.paused) {
            item["paused"] = true;
        }
        if (!info.clip.empty()) {
            item["clip"] = info.clip;
        }
        if (info.generator.has_value()) {
            item["generator"]["frames_available"] = info.generator->frames_available;
            item["generator"]["skips"] = info.generator->skips;
        }
        if (info.polyphonic.has_value()) {
            item["polyphonic"]["playing"] = info.polyphonic->playing;
            item["polyphonic"]["polyphony"] = info.polyphonic->polyphony;
        }
        if (info.track_streams > 0) {
            item["track_streams"] = info.track_streams;
        }
        item["volume"] = rounded(json::Array{info.volume[0].left, info.volume[0].right});
        if (json::Value speakers = speakers_json(info.volume, channels); !speakers.is_null()) {
            item["speakers"] = std::move(speakers);
        }
        if (!info.sends.empty()) {
            json::Array sends;
            for (const audio::BusVolume& send : info.sends) {
                json::Value entry;
                entry["bus"] = send.bus;
                entry["volume"] = rounded(json::Array{send.volume[0].left, send.volume[0].right});
                if (json::Value speakers = speakers_json(send.volume, channels);
                    !speakers.is_null()) {
                    entry["speakers"] = std::move(speakers);
                }
                sends.push_back(std::move(entry));
            }
            item["sends"] = std::move(sends);
        }
        if (info.kind == "SoundPlayer3D") {
            item["pitch_scale"] = rounded(info.pitch_scale);
            item["filter_db"] = level(info.filter_db);
            if (info.occlusion > 0.0F) {
                item["occlusion"] = rounded(info.occlusion);
            }
        }
        if (!info.error.empty()) {
            item["error"] = info.error;
        }
        players.push_back(std::move(item));
    }
    result["players"] = std::move(players);
    if (const audio::InputInfo input = audio::input_info(session.world()); input.enabled) {
        json::Value& item = result["input"];
        item["active"] = input.active;
        item["source"] = input.source;
        item["peak_db"] = level(input.peak_db);
        if (!input.error.empty()) {
            item["error"] = input.error;
        }
    }
    return Reply::success(std::move(result));
}

Reply audio_capture(Session& session, const json::Value& params) {
    const std::string bus = params.find("bus") != nullptr ? text(params, "bus") : "Master";
    const json::Value* seconds = params.find("seconds");
    const std::string path = text(params, "path");
    if (!path.empty()) {
        if (!session.allowed(Capability::Filesystem)) {
            json::Value data;
            data["capability"] = "filesystem";
            data["path"] = "/path";
            return Reply::failure(code::kPermissionDenied,
                                  "/path: writing a file needs the \"filesystem\" capability, "
                                  "which this session does not grant",
                                  std::move(data));
        }
        if (!path.ends_with(".wav") || path.size() == 4) {
            return param_error(code::kInvalidArgument, "/path",
                               R"(captures are .wav files, e.g. "build/capture.wav")");
        }
    }
    auto captured = audio::capture(
        session.world(), bus, seconds != nullptr ? seconds->as_double() : 1.0,
        static_cast<int>(integer(params, "slices", kDefaultCaptureSlices)), !path.empty());
    if (!captured) {
        return param_error(captured.error(), "/bus");
    }
    const audio::Capture& capture = captured.value();
    json::Value result;
    result["seconds"] = rounded(capture.seconds);
    result["peak_db"] = level(capture.peak_db);
    result["rms_db"] = level(capture.rms_db);
    json::Array slices;
    for (const float peak : capture.slice_peaks_db) {
        slices.push_back(level(peak));
    }
    result["slices"] = std::move(slices);
    if (!capture.speaker_rms_db.empty()) {
        // Each speaker's RMS level, to check where surround sound comes from.
        constexpr std::array<std::string_view, 8> kSpeakers{
            "front_left", "front_right", "center",    "lfe",
            "rear_left",  "rear_right",  "side_left", "side_right"};
        json::Value& speakers = result["speakers"];
        for (std::size_t i = 0; i < capture.speaker_rms_db.size() && i < kSpeakers.size(); ++i) {
            speakers[std::string(kSpeakers.at(i))] = level(capture.speaker_rms_db[i]);
        }
    }
    if (!path.empty()) {
        auto file = session.resolve_path(path);
        if (!file) {
            return param_error(file.error(), "/path");
        }
        if (!session.dry_running()) {
            const std::string wav = audio::encode_wav(
                capture.frames, audio_server(session).mix_rate(), 16, capture.channels);
            if (auto written = session.write_file(file.value(), wav); !written) {
                return Reply::failure(written.error());
            }
        }
        result["path"] = path;
    }
    return Reply::success(std::move(result));
}

json::Value optional_decibels(const std::optional<double>& db) {
    return db ? decibels(*db) : json::Value(nullptr);
}

json::Value hundredths(double value) {
    return short_number(std::round(value * 100.0) / 100.0);
}

json::Value thousandths(double value) {
    return short_number(std::round(value * 1000.0) / 1000.0);
}

json::Value analysis_json(const audio::Analysis& analysis) {
    json::Value out;
    out["seconds"] = thousandths(analysis.seconds);
    out["lufs"] = optional_decibels(analysis.lufs);
    out["loudness_range"] = optional_decibels(analysis.loudness_range);
    out["max_short_term_lufs"] = optional_decibels(analysis.max_short_term_lufs);
    out["true_peak_db"] = optional_decibels(analysis.true_peak_db);
    out["peak_db"] = optional_decibels(analysis.peak_db);
    out["rms_db"] = optional_decibels(analysis.rms_db);
    json::Array problems;
    out["clips"] = analysis.clips;
    if (analysis.clips > 0) {
        out["first_clip"] = thousandths(analysis.first_clip);
        problems.emplace_back("clips " + std::to_string(analysis.clips) +
                              (analysis.clips == 1 ? " time" : " times") + ", first at " +
                              json::write(thousandths(analysis.first_clip)) + " s");
    }
    constexpr double kMostTruePeak = -1.0; // EBU R 128's ceiling
    if (analysis.true_peak_db && *analysis.true_peak_db > kMostTruePeak) {
        problems.emplace_back("true peak " + json::write(decibels(*analysis.true_peak_db)) +
                              " dBTP is above -1, so it may clip once encoded or resampled");
    }
    json::Value silence;
    silence["start"] = thousandths(analysis.silence_start);
    silence["end"] = thousandths(analysis.silence_end);
    if (!analysis.gaps.empty()) {
        json::Array gaps;
        for (const auto& [from, to] : analysis.gaps) {
            gaps.emplace_back(json::Array{thousandths(from), thousandths(to)});
        }
        silence["gaps"] = std::move(gaps);
    }
    out["silence"] = std::move(silence);
    if (analysis.bpm) {
        const double bpm = *analysis.bpm;
        out["bpm"] = short_number(std::round(bpm * 10.0) / 10.0);
        out["beat_offset"] = thousandths(analysis.beat_offset);
        out["beats"] = hundredths(analysis.seconds * bpm / 60.0);
        out["tempo_confidence"] = hundredths(analysis.tempo_confidence);
    } else {
        out["bpm"] = nullptr;
    }
    if (analysis.key) {
        out["key"] = *analysis.key;
        out["key_confidence"] = hundredths(analysis.key_confidence);
    } else {
        out["key"] = nullptr;
    }
    json::Array bands;
    for (const std::optional<double>& band : analysis.bands_db) {
        bands.push_back(optional_decibels(band));
    }
    out["bands_db"] = std::move(bands);
    if (analysis.loop) {
        const audio::Analysis::Loop& loop = *analysis.loop;
        json::Value item;
        item["seconds"] = thousandths(loop.seconds);
        if (analysis.bpm) {
            item["beats"] = hundredths(loop.seconds * *analysis.bpm / 60.0);
        }
        item["step_db"] = optional_decibels(loop.step_db);
        item["level_change_db"] = decibels(loop.level_change_db);
        item["clicks"] = loop.clicks;
        if (loop.clicks) {
            problems.emplace_back("the loop clicks where its end joins its start");
        }
        out["loop"] = std::move(item);
    }
    if (!analysis.peak_db) {
        problems.emplace_back("silent");
    }
    if (!problems.empty()) {
        out["problems"] = std::move(problems);
    }
    return out;
}

// The tempos audio.analyze looks between, from its "tempo" param.
Result<audio::TempoRange> tempo_range(const json::Value& params) {
    audio::TempoRange tempo;
    if (const json::Value* range = params.find("tempo"); range != nullptr) {
        const auto read = [range](std::string_view key, double& value) {
            if (const json::Value* given = range->find(key); given != nullptr) {
                value = given->as_double();
            }
        };
        read("min", tempo.slowest_bpm);
        read("max", tempo.fastest_bpm);
        read("likely", tempo.likely_bpm);
        if (tempo.fastest_bpm <= tempo.slowest_bpm) {
            return make_error(ErrorCode::InvalidArgument,
                              "/tempo/max: must be faster than \"min\"");
        }
    }
    return tempo;
}

// audio.analyze of a sound graph: played on its own for its length, or seconds, with parameters.
Reply analyze_graph(Session& session, const json::Value& params, const std::string& path,
                    const audio::SoundGraph& graph) {
    if (params.find("loop") != nullptr) {
        return param_error(code::kInvalidArgument, "/loop", "a sound graph has no loop to join");
    }
    auto loaded = audio::load_stream(session.assets(), path);
    if (!loaded) {
        return param_error(loaded.error(), "/path");
    }
    double seconds = graph.length > 0.0 ? graph.length : 1.0;
    if (const json::Value* asked = params.find("seconds"); asked != nullptr) {
        seconds = asked->as_double();
    }
    std::map<std::string, json::Value> parameters;
    if (const json::Value* given = params.find("parameters"); given != nullptr) {
        for (const auto& [name, value] : given->as_object()) {
            if (std::ranges::find(graph.inputs, name) == graph.inputs.end()) {
                std::string message = quoted(path) + " has no input " + quoted(name);
                if (const std::string_view close = closest_match(name, graph.inputs);
                    !close.empty()) {
                    message += "; did you mean " + quoted(std::string(close)) + "?";
                }
                return param_error(code::kInvalidArgument, "/parameters/" + name, message);
            }
            parameters[name] = value;
        }
    }
    auto tempo = tempo_range(params);
    if (!tempo) {
        return param_error(code::kInvalidArgument, "/tempo/max", "must be faster than \"min\"");
    }
    const int mix_rate = audio_server(session).mix_rate();
    const std::vector<audio::Frame> frames =
        audio::render_stream(*loaded.value().stream, mix_rate, seconds, parameters);
    return Reply::success(
        analysis_json(audio::analyze(frames, mix_rate, std::nullopt, tempo.value())));
}

Reply audio_analyze(Session& session, const json::Value& params) {
    const json::Value* path_value = params.find("path");
    const json::Value* bus_value = params.find("bus");
    const json::Value* loop_value = params.find("loop");
    if ((path_value == nullptr) == (bus_value == nullptr)) {
        return param_error(code::kInvalidParams, "",
                           R"(name a sound or .audio.json file in "path", or a bus in "bus")");
    }
    std::vector<audio::Frame> frames;
    int mix_rate = 0;
    std::optional<audio::LoopPoints> loop;
    if (path_value != nullptr) {
        const std::string path = path_value->as_string();
        std::string sound_path = path;
        std::optional<asset::Handle<audio::StreamFile>> settings;
        if (!audio::is_sound_path(path)) {
            if (!path.ends_with(audio::kStreamSuffix)) {
                return param_error(code::kInvalidArgument, "/path",
                                   "expected a sound file (.wav, .ogg or .mp3) or a .audio.json "
                                   "file");
            }
            auto file = session.assets().load<audio::StreamFile>(path);
            if (!file) {
                return param_error(file.error(), "/path");
            }
            if (file.value()->kind == audio::StreamFile::Kind::Graph) {
                return analyze_graph(session, params, path, *file.value()->graph);
            }
            if (file.value()->source.empty()) {
                return param_error(code::kInvalidArgument, "/path",
                                   quoted(path) +
                                       " is not a sound with a \"source\"; play it and measure "
                                       "its bus with \"bus\"");
            }
            sound_path = file.value()->source;
            settings = std::move(file).value();
        }
        auto sound = session.assets().load<audio::Sound>(sound_path);
        if (!sound) {
            return param_error(sound.error(), "/path");
        }
        auto decoded = audio::decode_frames(*sound.value());
        if (!decoded) {
            return param_error(code::kInvalidArgument, "/path",
                               quoted(sound_path) + ": " + decoded.error().message);
        }
        frames = std::move(decoded).value();
        mix_rate = sound.value()->mix_rate;
        const bool looped = loop_value != nullptr ? loop_value->as_bool() : settings.has_value();
        if (looped) {
            loop = audio::loop_points(*sound.value(), settings ? settings->get() : nullptr);
            if (!loop && loop_value != nullptr) {
                loop = audio::LoopPoints{.start = 0, .end = sound.value()->frames};
            }
        }
    } else {
        if (loop_value != nullptr) {
            return param_error(code::kInvalidArgument, "/loop", "only a file loops");
        }
        const json::Value* seconds = params.find("seconds");
        auto captured =
            audio::capture(session.world(), bus_value->as_string(),
                           seconds != nullptr ? seconds->as_double() : kMaxCaptureSeconds, 0, true);
        if (!captured) {
            return param_error(captured.error(), "/bus");
        }
        // Surround is measured folded to stereo.
        frames = captured.value().channels > 1
                     ? audio::downmix_stereo(captured.value().frames, captured.value().channels)
                     : std::move(captured).value().frames;
        mix_rate = audio_server(session).mix_rate();
    }
    auto tempo = tempo_range(params);
    if (!tempo) {
        return param_error(code::kInvalidArgument, "/tempo/max", "must be faster than \"min\"");
    }
    return Reply::success(analysis_json(audio::analyze(frames, mix_rate, loop, tempo.value())));
}

// The index of the effect of a type on a bus: the "effect" asked for, or the first such.
Result<int> find_effect(const audio::Server& server, int bus, const json::Value& params,
                        std::string_view type) {
    const audio::BusSettings& settings = server.layout().buses[static_cast<std::size_t>(bus)];
    const auto count = static_cast<std::int64_t>(settings.effects.size());
    if (const json::Value* effect = params.find("effect"); effect != nullptr) {
        const std::int64_t index = effect->as_int();
        if (index >= count) {
            return make_error(ErrorCode::InvalidArgument,
                              "/effect: " + quoted(settings.name) + " has " +
                                  std::to_string(count) + (count == 1 ? " effect" : " effects"));
        }
        const std::string& found = settings.effects[static_cast<std::size_t>(index)].type;
        if (found != type) {
            return make_error(ErrorCode::InvalidArgument,
                              "/effect: effect " + std::to_string(index) + " of " +
                                  quoted(settings.name) + " is " + quoted(found) + ", not " +
                                  quoted(type));
        }
        return static_cast<int>(index);
    }
    for (std::int64_t i = 0; i < count; ++i) {
        if (settings.effects[static_cast<std::size_t>(i)].type == type) {
            return static_cast<int>(i);
        }
    }
    return make_error(ErrorCode::InvalidArgument,
                      "/bus: " + quoted(settings.name) + " has no " + quoted(type) + " effect");
}

// A failure for find_bus or find_effect, at the pointer its message starts with.
Reply effect_error(const Error& error) {
    const std::string_view message = error.message;
    const std::size_t colon = message.find(": ");
    if (message.starts_with('/') && colon != std::string_view::npos) {
        return param_error(code::kInvalidArgument, message.substr(0, colon),
                           std::string(message.substr(colon + 2)));
    }
    return param_error(error, "/bus");
}

Reply audio_spectrum(Session& session, const json::Value& params) {
    audio::Server& server = audio_server(session);
    const std::string bus_name = params.find("bus") != nullptr ? text(params, "bus") : "Master";
    auto bus = find_bus(server, bus_name);
    if (!bus) {
        return param_error(bus.error(), "/bus");
    }
    auto effect = find_effect(server, bus.value(), params, "spectrum_analyzer");
    if (!effect) {
        return effect_error(effect.error());
    }
    const audio::SpectrumAnalyzerInstance* analyzer =
        audio::spectrum_analyzer(server, bus.value(), effect.value());
    if (analyzer == nullptr) {
        return param_error(code::kInvalidArgument, "/effect", "that spectrum analyzer can't run");
    }
    const auto mode = text(params, "mode") == "average"
                          ? audio::SpectrumAnalyzerInstance::MagnitudeMode::Average
                          : audio::SpectrumAnalyzerInstance::MagnitudeMode::Max;
    std::vector<std::array<double, 2>> ranges;
    const json::Value* asked = params.find("ranges");
    if (asked != nullptr) {
        for (const json::Value& range : asked->as_array()) {
            ranges.push_back({range.as_array()[0].as_double(), range.as_array()[1].as_double()});
        }
    } else {
        ranges.assign(audio::kOctaveBands.begin(), audio::kOctaveBands.end());
    }
    json::Value result;
    if (asked == nullptr) {
        json::Array bands;
        for (const auto& [from, to] : ranges) {
            bands.emplace_back(json::Array{short_number(from), short_number(to)});
        }
        result["ranges"] = std::move(bands);
    }
    // Below 16-bit sound's floor, only the FFT's rounding is left.
    constexpr float kQuietest = -100.0F;
    json::Array levels;
    for (const auto& [from, to] : ranges) {
        const audio::Frame magnitude = analyzer->magnitude_for_frequency_range(
            static_cast<float>(from), static_cast<float>(to), mode);
        const float loudest = std::max(magnitude.left, magnitude.right);
        const float db = loudest > 0.0F ? audio::linear_to_db(loudest) : kQuietest;
        levels.push_back(db > kQuietest ? decibels(db) : json::Value(nullptr));
    }
    result["db"] = std::move(levels);
    return Reply::success(std::move(result));
}

Reply audio_record(Session& session, const json::Value& params) {
    audio::Server& server = audio_server(session);
    const std::string path = text(params, "path");
    if (!path.empty()) {
        if (!session.allowed(Capability::Filesystem)) {
            json::Value data;
            data["capability"] = "filesystem";
            data["path"] = "/path";
            return Reply::failure(code::kPermissionDenied,
                                  "/path: writing a file needs the \"filesystem\" capability, "
                                  "which this session does not grant",
                                  std::move(data));
        }
        if (!path.ends_with(".wav") || path.size() == 4) {
            return param_error(code::kInvalidArgument, "/path",
                               R"(recordings are .wav files, e.g. "build/take.wav")");
        }
    }
    const std::string bus_name = params.find("bus") != nullptr ? text(params, "bus") : "Master";
    auto bus = find_bus(server, bus_name);
    if (!bus) {
        return param_error(bus.error(), "/bus");
    }
    auto effect = find_effect(server, bus.value(), params, "record");
    if (!effect) {
        return effect_error(effect.error());
    }
    audio::RecordInstance* record = audio::record_effect(server, bus.value(), effect.value());
    if (record == nullptr) {
        return param_error(code::kInvalidArgument, "/effect", "that record effect can't run");
    }
    const json::Value* recording = params.find("recording");
    const bool starting = recording != nullptr && recording->as_bool();
    // Starts and stops wait for the next tick, as audio.play does; a start waiting will drop what
    // was recorded.
    const audio::RecordingAsks asks =
        audio::recording_asks(session.world(), bus.value(), effect.value());
    const std::span<const audio::Frame> recorded =
        asks.restarts ? std::span<const audio::Frame>{} : record->frames();
    if (!path.empty()) {
        if (starting) {
            return param_error(code::kInvalidArgument, "/path",
                               "a recording just starting has nothing to write yet");
        }
        if (recorded.empty()) {
            return param_error(code::kInvalidArgument, "/path", "nothing has been recorded");
        }
    }
    json::Value result;
    if (!path.empty()) {
        auto file = session.resolve_path(path);
        if (!file) {
            return param_error(file.error(), "/path");
        }
        if (!session.dry_running()) {
            const int bits = record->format() == audio::RecordInstance::Format::Bits8 ? 8 : 16;
            if (auto written = session.write_file(
                    file.value(), audio::encode_wav(recorded, server.mix_rate(), bits));
                !written) {
                return Reply::failure(written.error());
            }
        }
        result["path"] = path;
    }
    if (recording != nullptr) {
        audio::set_recording(session.world(), bus.value(), effect.value(), starting);
    }
    result["recording"] =
        recording != nullptr ? starting : asks.active.value_or(record->is_recording_active());
    // A new recording starts empty.
    const std::size_t frames = starting ? 0 : recorded.size();
    result["seconds"] = rounded(static_cast<double>(frames) / server.mix_rate());
    return Reply::success(std::move(result));
}

// The entity a player command names, or why it can't play.
Result<entt::entity> audio_player(const world::World& world, std::string_view id) {
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return make_error(ErrorCode::NotFound, "");
    }
    if (!world.ecs().any_of<world::SoundPlayer, world::SoundPlayer2D, world::SoundPlayer3D>(
            entity)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(id) + " has no SoundPlayer, SoundPlayer2D or SoundPlayer3D");
    }
    return entity;
}

Reply audio_play_or_stop(Session& session, const json::Value& params, bool play) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    auto entity = audio_player(world, id);
    if (!entity) {
        return entity.error().code == ErrorCode::NotFound
                   ? unknown_entity(world, id, "/id")
                   : param_error(code::kInvalidParams, "/id", entity.error().message);
    }
    const json::Value* stream = params.find("stream");
    if (stream == nullptr) {
        for (const char* key : {"volume_db", "pitch_scale"}) {
            if (params.find(key) != nullptr) {
                return param_error(code::kInvalidParams, "/" + std::string(key),
                                   "only a stream played on a polyphonic player (\"stream\") "
                                   "takes this");
            }
        }
    }
    const json::Value* from = params.find("from");
    const double from_seconds = from != nullptr ? from->as_double() : 0.0;
    if (stream != nullptr) {
        // The stream is checked first, so what play_stream finds wrong is the player.
        const auto loaded = audio::load_stream(session.assets(), stream->as_string());
        if (!loaded) {
            return param_error(loaded.error(), "/stream");
        }
        if (!loaded.value().files.empty() &&
            loaded.value().files.front()->kind == audio::StreamFile::Kind::Microphone) {
            return param_error(code::kInvalidArgument, "/stream",
                               quoted(stream->as_string()) +
                                   " is a microphone, which plays only as a player's own stream");
        }
        const json::Value* volume = params.find("volume_db");
        const json::Value* pitch = params.find("pitch_scale");
        if (auto played = audio::play_stream(
                world, entity.value(), stream->as_string(), from_seconds,
                volume != nullptr ? static_cast<float>(volume->as_double()) : 0.0F,
                pitch != nullptr ? static_cast<float>(pitch->as_double()) : 1.0F);
            !played) {
            return param_error(code::kInvalidParams, "/id",
                               quoted(id) + ": " + played.error().message);
        }
    } else if (play) {
        audio::play(world, entity.value(), from_seconds);
    } else {
        audio::stop(world, entity.value());
    }
    json::Value result;
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

Reply audio_input(Session& session, const json::Value& params) {
    world::World& world = session.world();
    if (!audio::settings(world).enable_input) {
        return Reply::failure(code::kInvalidArgument,
                              "microphone input is off; turn on audio.input_enabled in "
                              "project.json");
    }
    if (auto set = audio::set_input_stream(world, text(params, "stream")); !set) {
        return param_error(set.error(), "/stream");
    }
    json::Value result;
    result["tick"] = world.tick();
    return Reply::success(std::move(result));
}

Reply audio_set_bus(Session& session, const json::Value& params) {
    audio::Server& server = audio_server(session);
    auto found = find_bus(server, text(params, "bus"));
    if (!found) {
        return param_error(found.error(), "/bus");
    }
    const int bus = found.value();
    const json::Value* effect = params.find("effect");
    const json::Value* enabled = params.find("enabled");
    if (effect != nullptr) {
        const auto count = static_cast<std::int64_t>(
            server.layout().buses[static_cast<std::size_t>(bus)].effects.size());
        if (effect->as_int() >= count) {
            return param_error(code::kInvalidArgument, "/effect",
                               quoted(text(params, "bus")) + " has " + std::to_string(count) +
                                   (count == 1 ? " effect" : " effects"));
        }
        if (enabled == nullptr) {
            return param_error(code::kInvalidParams, "/enabled",
                               R"(missing required property; "effect" needs "enabled")");
        }
    } else if (enabled != nullptr) {
        return param_error(code::kInvalidParams, "/effect",
                           R"(missing required property; "enabled" needs "effect")");
    }
    if (const json::Value* volume = params.find("volume_db"); volume != nullptr) {
        server.set_bus_volume_db(bus, static_cast<float>(volume->as_double()));
    }
    if (const json::Value* mute = params.find("mute"); mute != nullptr) {
        server.set_bus_mute(bus, mute->as_bool());
    }
    if (const json::Value* solo = params.find("solo"); solo != nullptr) {
        server.set_bus_solo(bus, solo->as_bool());
    }
    if (const json::Value* bypass = params.find("bypass_effects"); bypass != nullptr) {
        server.set_bus_bypass_effects(bus, bypass->as_bool());
    }
    if (effect != nullptr) {
        server.set_bus_effect_enabled(bus, static_cast<int>(effect->as_int()), enabled->as_bool());
    }
    return Reply::success(bus_json(session.world(), server, bus));
}

// ---- Lights ----

// Three decimals are finer than 8-bit color.
json::Value color_value(double channel) {
    constexpr double kScale = 1000.0;
    return short_number(std::round(channel * kScale) / kScale);
}

Reply light_sample(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    const std::string id = text(params, "id");
    const json::Value* points = params.find("points");
    if (id.empty() == (points == nullptr)) {
        return param_error(code::kInvalidParams, "",
                           "give points, or id (an entity whose place, light mask and z index "
                           "are used)");
    }
    render::ShadeItem item;
    std::vector<std::array<float, 2>> positions;
    const world::Tree2D tree(world);
    const world::Canvases canvases = world::canvases(world, tree, ui::settings(world).viewport);
    // The canvas sampled: the world's for points, an entity's own.
    std::size_t sampled = canvases.world_canvas();
    if (points != nullptr) {
        for (const json::Value& point : points->as_array()) {
            positions.push_back(floats<2>(point));
        }
    } else {
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            return unknown_entity(world, id, "/id");
        }
        const auto& ecs = world.ecs();
        if (!ecs.all_of<world::Transform2D>(entity)) {
            return param_error(code::kInvalidParams, "/id", quoted(id) + " has no Transform2D");
        }
        // Where it is, and its z_index, after its parents.
        sampled = canvases.of(entity);
        const Vec2 at = tree.global(entity).position;
        positions.push_back({static_cast<float>(at.x), static_cast<float>(at.y)});
        const canvas::Inherited from_parents = canvas::inherited(world, tree, entity);
        if (const auto* sprite = ecs.try_get<world::Sprite2D>(entity); sprite != nullptr) {
            item.light_mask = static_cast<std::uint32_t>(sprite->light_layers);
            item.z_index =
                canvas::z_index(sprite->sort_order, sprite->sort_order_relative, from_parents);
        } else if (const auto* layer = ecs.try_get<world::TileLayer2D>(entity); layer != nullptr) {
            item.light_mask = static_cast<std::uint32_t>(layer->light_layers);
            item.z_index =
                canvas::z_index(layer->sort_order, layer->sort_order_relative, from_parents);
        }
    }
    if (const json::Value* mask = params.find("light_mask"); mask != nullptr) {
        item.light_mask = static_cast<std::uint32_t>(mask->as_int());
    }
    if (const json::Value* z_index = params.find("z_index"); z_index != nullptr) {
        item.z_index = static_cast<std::int32_t>(z_index->as_int());
    }

    std::vector<asset::Handle<render::Image>> images;
    const canvas::LightImage load = [&](const std::string& path) -> Result<const render::Image*> {
        auto image = session.assets().load<render::Image>(path);
        if (!image) {
            return image.error();
        }
        images.push_back(std::move(image).value());
        return images.back().get();
    };
    const auto name_of = [&](entt::entity entity) {
        const std::string_view name = world.id_of(entity);
        return name.empty() ? "entity " + std::to_string(entt::to_entity(entity))
                            : std::string(name);
    };
    std::vector<asset::Handle<canvas::TileSet>> sets;
    const canvas::TileSetOf load_set =
        [&](const std::string& path) -> Result<const canvas::TileSet*> {
        auto set = session.assets().load<canvas::TileSet>(path);
        if (!set) {
            return set.error();
        }
        sets.push_back(std::move(set).value());
        return sets.back().get();
    };
    std::vector<canvas::LightProblem> problems;
    // Lights roll their textures by the time the frame at this tick shows, as frame.capture.
    const double time =
        canvas::material_time(world.tick(), canvas::settings(world).tick_seconds, 1.0);
    canvas::SceneLighting scene =
        canvas::collect_lighting(world, load, {}, problems, nullptr, &canvases, load_set, time);
    const canvas::CanvasLighting& lit = scene.canvases.at(sampled);
    item.layer = lit.layer;
    if (lit.to_lights) {
        // An entity in a ScreenLayer: where its canvas puts it among the lights.
        const auto& m = *lit.to_lights;
        for (std::array<float, 2>& position : positions) {
            position = {(m[0] * position[0]) + (m[1] * position[1]) + m[2],
                        (m[3] * position[0]) + (m[4] * position[1]) + m[5]};
        }
    }
    render::Image atlas;
    if (std::ranges::any_of(scene.lights, [](const canvas::SceneLight& light) {
            return light.light.kind == render::LightKind::Point;
        })) {
        auto packed = canvas::pack_light_atlas(scene.lights, load);
        if (!packed) {
            return Reply::failure(packed.error());
        }
        atlas = std::move(packed).value();
    }
    std::vector<render::Light> lights;
    lights.reserve(scene.lights.size());
    for (const canvas::SceneLight& light : scene.lights) {
        lights.push_back(light.light);
    }
    const render::AtlasSampler sample_atlas = [&](float u, float v) {
        return render::sample_image(atlas, render::Filter::Linear, false, u, v);
    };
    const render::ShadowTexel shadow_texel = [&](std::uint32_t column, std::uint32_t row) {
        std::array<std::uint8_t, 4> texel{};
        const std::size_t at = ((std::size_t{row} * render::kShadowMapWidth) + column) * 4;
        std::copy_n(scene.shadow_pixels.data() + at, 4, texel.data());
        return texel;
    };
    if (!lit.lit) {
        item.mode = render::LightMode::Unshaded;
    }

    json::Array out;
    for (const std::array<float, 2>& position : positions) {
        std::vector<render::LightHit> hits;
        render::ShadePixel pixel;
        pixel.position = position;
        const std::array<float, 4> color =
            render::shade(lights, lit.ambient, item, pixel, sample_atlas, shadow_texel, &hits);
        json::Value point;
        point["color"] =
            json::Array{color_value(color[0]), color_value(color[1]), color_value(color[2])};
        json::Array reached;
        for (const render::LightHit& hit : hits) {
            const render::Light& light = lights.at(hit.light);
            json::Array light_color;
            bool dark = true;
            for (std::size_t i = 0; i < 3; ++i) {
                light_color.push_back(color_value(static_cast<double>(hit.color.at(i)) *
                                                  static_cast<double>(hit.color[3])));
                dark = dark && light_color.back().as_double() == 0.0;
            }
            // A light whose texture is clear here only touches the point.
            if (dark && !(hit.shadow > 0.0F)) {
                continue;
            }
            json::Value each;
            each["id"] = name_of(scene.lights.at(hit.light).entity);
            each["color"] = std::move(light_color);
            if (light.shadow_row >= 0) {
                each["shadow"] = color_value(hit.shadow);
            }
            reached.push_back(std::move(each));
        }
        point["lights"] = std::move(reached);
        out.push_back(std::move(point));
    }
    json::Value result;
    result["lit"] = lit.lit;
    if (sampled != canvases.world_canvas()) {
        result["layer"] = name_of(canvases.all()[sampled].layer);
    }
    result["ambient"] = json::Array{color_value(lit.ambient[0]), color_value(lit.ambient[1]),
                                    color_value(lit.ambient[2])};
    result["points"] = std::move(out);
    if (!problems.empty()) {
        json::Array warnings;
        for (const canvas::LightProblem& problem : problems) {
            json::Value warning;
            warning["id"] = name_of(problem.entity);
            warning["message"] = problem.message;
            warnings.push_back(std::move(warning));
        }
        result["warnings"] = std::move(warnings);
    }
    return Reply::success(std::move(result));
}

// ---- Frames ----

constexpr double kMinCaptureScale = 0.05;
constexpr double kMaxCaptureScale = 4.0;

// Part of an image: x, y, width and height in its pixels, inside it.
render::Image crop(const render::Image& image, std::uint32_t x, std::uint32_t y,
                   std::uint32_t width, std::uint32_t height) {
    render::Image out{.width = width, .height = height, .pixels = {}};
    out.pixels.reserve(std::size_t{width} * height * 4);
    for (std::uint32_t row = y; row < y + height; ++row) {
        const auto begin = image.pixels.begin() +
                           static_cast<std::ptrdiff_t>(((std::size_t{row} * image.width) + x) * 4);
        out.pixels.insert(out.pixels.end(), begin,
                          begin + static_cast<std::ptrdiff_t>(std::size_t{width} * 4));
    }
    return out;
}

Reply frame_capture(Session& session, const json::Value& params) {
    const std::string path = text(params, "path");
    if (!path.empty()) {
        if (!session.allowed(Capability::Filesystem)) {
            json::Value data;
            data["capability"] = "filesystem";
            data["path"] = "/path";
            return Reply::failure(code::kPermissionDenied,
                                  "/path: writing a file needs the \"filesystem\" capability, "
                                  "which this session does not grant",
                                  std::move(data));
        }
        if (!path.ends_with(".png") || path.size() == 4) {
            return param_error(code::kInvalidArgument, "/path",
                               R"(captures are .png files, e.g. "build/frame.png")");
        }
    }
    const json::Value* scale_param = params.find("scale");
    const double scale = scale_param != nullptr ? scale_param->as_double() : 1.0;
    const json::Value* time = params.find("time");
    world::World& world = session.world();
    Vec2 viewport = ui::settings(world).viewport;
    // A headset's view, as an XRCamera3D draws it: the view's place and field of view, the
    // current camera's near and far, at the view's render target size.
    std::optional<scene3d::CameraView> view3d;
    if (const json::Value* given = params.find("xr_view"); given != nullptr) {
        const std::vector<xr::View> views = xr::views(world);
        const std::int64_t index = given->as_int();
        if (views.empty()) {
            return param_error(code::kInvalidArgument, "/xr_view",
                               "no XR interface is initialized; start one with xr.set's "
                               "\"initialize\"");
        }
        if (index < 0 || std::cmp_greater_equal(index, views.size())) {
            return param_error(code::kInvalidArgument, "/xr_view",
                               "the headset has " + std::to_string(views.size()) + " views");
        }
        const xr::View& view = views[static_cast<std::size_t>(index)];
        view3d = scene3d::eye_view(world, view.transform, view.fov.left, view.fov.right,
                                   view.fov.down, view.fov.up);
        if (const Vec2i target = xr::primary_interface(world)->render_target_size();
            target.x > 0 && target.y > 0) {
            viewport = {static_cast<float>(target.x), static_cast<float>(target.y)};
        }
    }
    const std::string size_text = std::to_string(static_cast<int>(viewport.x)) + "x" +
                                  std::to_string(static_cast<int>(viewport.y));

    // Points and the region are window pixels, checked before drawing.
    std::vector<std::array<float, 2>> points;
    if (const json::Value* given = params.find("points"); given != nullptr) {
        for (std::size_t i = 0; i < given->as_array().size(); ++i) {
            const auto point = floats<2>(given->as_array()[i]);
            if (!(point[0] >= 0.0F) || !(point[1] >= 0.0F) || point[0] >= viewport.x ||
                point[1] >= viewport.y) {
                return param_error(code::kInvalidArgument, "/points/" + std::to_string(i),
                                   "outside the " + size_text + " window");
            }
            points.push_back(point);
        }
    }
    std::optional<std::array<float, 4>> region;
    if (const json::Value* given = params.find("region"); given != nullptr) {
        const auto rect = floats<4>(*given);
        if (!(rect[0] >= 0.0F) || !(rect[1] >= 0.0F) || !(rect[2] > 0.0F) || !(rect[3] > 0.0F) ||
            rect[0] + rect[2] > viewport.x || rect[1] + rect[3] > viewport.y) {
            return param_error(code::kInvalidArgument, "/region",
                               "[x, y, width, height] inside the " + size_text + " window");
        }
        region = rect;
    }

    const json::Value* collisions = params.find("collisions");
    const json::Value* frames = params.find("frames");
    std::optional<render::PathTrace3D> path_trace;
    if (const json::Value* given = params.find("path_trace"); given != nullptr) {
        path_trace = render::PathTrace3D{};
        if (const json::Value* samples = given->find("samples"); samples != nullptr) {
            path_trace->samples = static_cast<std::uint32_t>(samples->as_int());
        }
        if (const json::Value* bounces = given->find("bounces"); bounces != nullptr) {
            path_trace->bounces = static_cast<std::uint32_t>(bounces->as_int());
        }
    }
    auto captured = canvas::capture(
        world, session.assets(),
        {.scale = static_cast<float>(scale),
         .time = time != nullptr ? time->as_double() : -1.0,
         .collisions = collisions != nullptr && collisions->as_bool(),
         .frames = frames != nullptr ? static_cast<std::uint32_t>(frames->as_int()) : 1U,
         .path_trace = path_trace,
         .viewport = view3d ? std::optional<Vec2>(viewport) : std::nullopt,
         .view3d = view3d});
    if (!captured) {
        return param_error(captured.error(), scale_param != nullptr ? "/scale" : "");
    }
    const canvas::Capture& capture = captured.value();
    const render::Image& full = capture.image;
    // A window pixel's place in the image, kept inside it.
    const auto pixel = [&](float at, std::uint32_t size) {
        const auto scaled = static_cast<std::int64_t>(std::floor(static_cast<double>(at) * scale));
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(scaled, 0, size - 1));
    };

    json::Value result;
    render::Image image = full;
    if (region) {
        const std::uint32_t x = pixel((*region)[0], full.width);
        const std::uint32_t y = pixel((*region)[1], full.height);
        const auto right = static_cast<std::uint32_t>(
            std::clamp<double>(std::ceil(static_cast<double>((*region)[0] + (*region)[2]) * scale),
                               x + 1.0, full.width));
        const auto bottom = static_cast<std::uint32_t>(
            std::clamp<double>(std::ceil(static_cast<double>((*region)[1] + (*region)[3]) * scale),
                               y + 1.0, full.height));
        image = crop(full, x, y, right - x, bottom - y);
    }
    result["width"] = image.width;
    result["height"] = image.height;
    json::Value drawn = json::Object{};
    for (const auto& [name, count] :
         {std::pair{"sprites", capture.sprites}, std::pair{"tiles", capture.tiles},
          std::pair{"particles", capture.particles}, std::pair{"lights", capture.lights},
          std::pair{"controls", capture.controls}, std::pair{"shapes", capture.shapes},
          std::pair{"meshes", capture.meshes}, std::pair{"lods", capture.lods},
          std::pair{"clusters", capture.clusters}, std::pair{"culled", capture.culled},
          std::pair{"occluded", capture.occluded}, std::pair{"out_of_range", capture.out_of_range},
          std::pair{"virtual_tiles", capture.virtual_tiles}, std::pair{"pages", capture.pages},
          std::pair{"pending_pages", capture.pending_pages},
          std::pair{"distortions", capture.distortions}}) {
        if (count > 0) {
            drawn[name] = count;
        }
    }
    result["drawn"] = std::move(drawn);
    if (path_trace) {
        result["path_samples"] = capture.path_samples;
    }
    // The world drawn smaller or larger and scaled, by project.json's rendering.scaling.
    if (!capture.scaled.upscaler.empty()) {
        result["upscaler"] = capture.scaled.upscaler;
        result["render_size"] =
            json::Array{capture.scaled.size.render_width, capture.scaled.size.render_height};
    }
    if (!points.empty()) {
        json::Array colors;
        for (const auto& point : points) {
            const std::size_t at = ((std::size_t{pixel(point[1], full.height)} * full.width) +
                                    pixel(point[0], full.width)) *
                                   4;
            json::Array color;
            for (std::size_t channel = 0; channel < 4; ++channel) {
                color.push_back(color_value(full.pixels[at + channel] / 255.0));
            }
            colors.emplace_back(std::move(color));
        }
        result["colors"] = std::move(colors);
    }
    const bool want_image = params.find("image") != nullptr && params.find("image")->as_bool();
    if (!path.empty() || want_image) {
        auto png = render::encode_png(image);
        if (!png) {
            return Reply::failure(png.error());
        }
        if (!path.empty()) {
            auto file = session.resolve_path(path);
            if (!file) {
                return param_error(file.error(), "/path");
            }
            if (!session.dry_running()) {
                if (auto written = session.write_file(file.value(), png.value()); !written) {
                    return Reply::failure(written.error());
                }
            }
            result["path"] = path;
        }
        if (want_image) {
            result["png"] = base64_encode(png.value());
        }
    }
    return Reply::success(std::move(result));
}

// ---- Canvases ----

// Points turned from the screen into a canvas's pixels or back: the world's through the current
// camera, or the canvas an entity draws in.
Reply canvas_convert(Session& session, const json::Value& params) {
    const world::World& world = session.world();
    entt::entity in = entt::null;
    if (const std::string id = text(params, "id"); !id.empty()) {
        in = world.find(id);
        if (in == entt::null) {
            return unknown_entity(world, id, "/id");
        }
    }
    const world::Tree2D tree(world);
    const world::Canvases canvases = world::canvases(world, tree, ui::settings(world).viewport);
    const world::Affine2D to_screen = world::screen_transform(world, canvases, in);
    const world::Affine2D transform =
        text(params, "to") == "world" ? to_screen.inverse() : to_screen;
    json::Array points;
    for (const json::Value& point : params.find("points")->as_array()) {
        const auto at = floats<2>(point);
        points.push_back(point_value(transform.apply({at[0], at[1]})));
    }
    json::Value result;
    result["points"] = std::move(points);
    if (const entt::entity layer = canvases.all()[canvases.of(in)].layer; layer != entt::null) {
        result["layer"] = std::string(world.id_of(layer));
    }
    return Reply::success(std::move(result));
}

// ---- Frame summaries ----

constexpr std::int64_t kDefaultSummaryLimit = 100;
// A map is at most this many cells across and down.
constexpr std::int64_t kMaxMapCells = 160;

// Window pixels to a tenth, fine enough to place things and short in replies.
json::Value tenths(float value) {
    constexpr double kScale = 10.0;
    return short_number(std::round(static_cast<double>(value) * kScale) / kScale);
}

// Legend keys for a frame summary's map: letters, digits and punctuation, never "." (nothing
// shows) or characters JSON strings escape.
constexpr std::string_view kMapKeys =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#$%&*+-=@^~!?:;,<>/|()[]{}_'`";

// A key for each name, in order: the start of the name where that is free, then the same in the
// other case, else the first free key. Keys are one character while there are enough of them,
// then two.
std::vector<std::string> map_keys(const std::vector<std::string>& names) {
    const std::size_t length = names.size() <= kMapKeys.size() ? 1 : 2;
    std::set<std::string, std::less<>> taken;
    std::vector<std::string> keys;
    const auto valid = [](std::string_view key) {
        return std::ranges::all_of(
            key, [](char c) { return kMapKeys.find(c) != std::string_view::npos; });
    };
    for (const std::string& name : names) {
        std::string key;
        if (name.size() >= length) {
            const std::string start = name.substr(0, length);
            std::string other = start;
            for (char& c : other) {
                const auto byte = static_cast<unsigned char>(c);
                c = static_cast<char>(std::islower(byte) != 0 ? std::toupper(byte)
                                                              : std::tolower(byte));
            }
            for (const std::string& candidate : {start, other}) {
                if (key.empty() && valid(candidate) && !taken.contains(candidate)) {
                    key = candidate;
                }
            }
        }
        for (std::size_t n = 0; key.empty(); ++n) {
            std::string candidate;
            std::size_t rest = n;
            for (std::size_t i = 0; i < length; ++i) {
                candidate.insert(candidate.begin(), kMapKeys[rest % kMapKeys.size()]);
                rest /= kMapKeys.size();
            }
            if (!taken.contains(candidate)) {
                key = candidate;
            }
        }
        taken.insert(key);
        keys.push_back(std::move(key));
    }
    return keys;
}

// What a control shows as text: its lines as laid out, those cut short ending with the
// ellipsis, as far as visible_characters lets them show.
std::string shown_text(const ui::LabelText& label) {
    std::string out;
    const std::size_t last = std::min(label.last, label.gutters_from);
    for (std::size_t l = label.first; l < last && l < label.text.lines.size(); ++l) {
        const text::Line& line = label.text.lines[l];
        const std::size_t start = line.start;
        const std::size_t end =
            std::min<std::size_t>(line.end, std::max(label.visible_bytes, start));
        std::string_view shown = std::string_view(label.source).substr(start, end - start);
        while (!shown.empty() &&
               (shown.back() == ' ' || shown.back() == '\t' || shown.back() == '\n')) {
            shown.remove_suffix(1);
        }
        if (!out.empty() || l > label.first) {
            out += '\n';
        }
        out += shown;
        if (end == line.end && std::ranges::find(label.trimmed, l) != label.trimmed.end()) {
            out += label.ellipsis;
        }
    }
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return out;
}

Reply frame_summary(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const Vec2 viewport = ui::settings(world).viewport;
    const std::string size_text = std::to_string(static_cast<int>(viewport.x)) + "x" +
                                  std::to_string(static_cast<int>(viewport.y));
    canvas::SummaryOptions options;
    if (const json::Value* given = params.find("region"); given != nullptr) {
        const auto rect = floats<4>(*given);
        if (!(rect[0] >= 0.0F) || !(rect[1] >= 0.0F) || !(rect[2] > 0.0F) || !(rect[3] > 0.0F) ||
            rect[0] + rect[2] > viewport.x || rect[1] + rect[3] > viewport.y) {
            return param_error(code::kInvalidArgument, "/region",
                               "[x, y, width, height] inside the " + size_text + " window");
        }
        options.region = rect;
    }
    if (const json::Value* map = params.find("map"); map != nullptr) {
        options.columns = static_cast<int>(map->as_array()[0].as_int());
        options.rows = static_cast<int>(map->as_array()[1].as_int());
    }
    if (const json::Value* contrast = params.find("contrast"); contrast != nullptr) {
        options.contrast = contrast->as_bool();
    }
    std::set<entt::entity> wanted;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        const json::Array& list = ids->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const entt::entity entity = world.find(list[i].as_string());
            if (entity == entt::null) {
                return unknown_entity(world, list[i].as_string(), "/ids/" + std::to_string(i));
            }
            wanted.insert(entity);
        }
    }
    const auto limit = static_cast<std::size_t>(integer(params, "limit", kDefaultSummaryLimit));

    auto summarized = canvas::summarize(world, session.assets(), options);
    if (!summarized) {
        return Reply::failure(summarized.error());
    }
    const canvas::FrameSummary& summary = summarized.value();
    const std::vector<canvas::FrameItem>& items = summary.contents.items;
    const ui::Layout& layout = summary.contents.layout;
    const auto name_of = [&](entt::entity entity) {
        const std::string_view id = world.id_of(entity);
        return id.empty() ? "entity " + std::to_string(entt::to_entity(entity)) : std::string(id);
    };
    const auto kind_of = [&](const canvas::FrameItem& item) -> std::string_view {
        switch (item.kind) {
        case canvas::FrameItem::Kind::Sprite:
            return "Sprite2D";
        case canvas::FrameItem::Kind::Tiles:
            return "TileLayer2D";
        case canvas::FrameItem::Kind::Particles:
            return "Emitter2D";
        case canvas::FrameItem::Kind::GpuParticles:
            return "GpuEmitter2D";
        case canvas::FrameItem::Kind::Popup:
            return "PopupList";
        case canvas::FrameItem::Kind::Tooltip:
            return "Tooltip";
        case canvas::FrameItem::Kind::Reflection:
            return "Reflection2D";
        case canvas::FrameItem::Kind::Polygon:
            return "Polygon2D";
        case canvas::FrameItem::Kind::Widget:
            break;
        }
        return ui::control_class(world, item.entity);
    };
    const auto included = [&](entt::entity entity) {
        return wanted.empty() || wanted.contains(entity);
    };
    bool truncated = false;

    json::Value result;
    result["viewport"] = point_value(viewport);
    // The camera, and the part of the world the window shows through it: the bounds of its
    // corners in the world.
    if (const world::CameraView& view = summary.contents.camera; view.camera != entt::null) {
        const world::Affine2D to_world = view.canvas.inverse();
        Vec2 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        Vec2 high{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
        for (const Vec2 corner :
             {Vec2{0.0F, 0.0F}, Vec2{viewport.x, 0.0F}, Vec2{0.0F, viewport.y}, viewport}) {
            const Vec2 at = to_world.apply(corner);
            low = {std::min(low.x, at.x), std::min(low.y, at.y)};
            high = {std::max(high.x, at.x), std::max(high.y, at.y)};
        }
        json::Value camera;
        camera["id"] = name_of(view.camera);
        camera["rect"] = json::Array{tenths(low.x), tenths(low.y), tenths(high.x - low.x),
                                     tenths(high.y - low.y)};
        result["camera"] = std::move(camera);
    }
    const entt::entity focused = ui::focus_owner(world);
    json::Array drawn;
    json::Array hard_to_see;
    for (const canvas::Shown& shown : summary.shown) {
        const canvas::FrameItem& item = items[shown.item];
        if (!included(item.entity)) {
            continue;
        }
        if (drawn.size() >= limit) {
            truncated = true;
            break;
        }
        json::Value each;
        each["id"] = name_of(item.entity);
        each["kind"] = kind_of(item);
        each["rect"] = json::Array{tenths(shown.rect[0]), tenths(shown.rect[1]),
                                   tenths(shown.rect[2]), tenths(shown.rect[3])};
        const double fraction = std::round(static_cast<double>(shown.shown) * 100.0) / 100.0;
        if (fraction < 1.0) {
            each["shown"] = short_number(std::max(fraction, 0.01));
        }
        if (const std::vector<world::Canvas>& canvases = summary.contents.canvases;
            item.canvas < canvases.size() && canvases[item.canvas].layer != entt::null) {
            each["layer"] = name_of(canvases[item.canvas].layer);
        }
        if (shown.contrast > 0.0F) {
            each["contrast"] =
                short_number(std::round(static_cast<double>(shown.contrast) * 10.0) / 10.0);
            if (shown.contrast < canvas::kHardToSee) {
                hard_to_see.emplace_back(name_of(item.entity));
            }
        }
        const auto& ecs = world.ecs();
        switch (item.kind) {
        case canvas::FrameItem::Kind::Sprite:
            if (const auto* animated = ecs.try_get<world::Flipbook2D>(item.entity);
                animated != nullptr) {
                each["animation"] = animated->animation;
                each["frame"] = animated->frame;
            } else if (const auto* sprite = ecs.try_get<world::Sprite2D>(item.entity);
                       sprite != nullptr && sprite->columns * sprite->rows > 1) {
                each["frame"] = sprite->frame;
            }
            break;
        case canvas::FrameItem::Kind::Tiles:
            each["tiles"] = static_cast<std::int64_t>(item.count);
            break;
        case canvas::FrameItem::Kind::Particles:
        case canvas::FrameItem::Kind::GpuParticles:
            each["particles"] = static_cast<std::int64_t>(item.count);
            break;
        case canvas::FrameItem::Kind::Widget: {
            if (const ui::LabelText* label = layout.label(item.entity); label != nullptr) {
                if (std::string text = shown_text(*label); !text.empty()) {
                    each["text"] = std::move(text);
                }
            } else if (const auto percent = layout.percentages.find(item.entity);
                       percent != layout.percentages.end()) {
                each["text"] = percent->second.source;
            }
            if (const auto button = layout.buttons.find(item.entity);
                button != layout.buttons.end() && button->second.mode != ui::DrawMode::Normal) {
                each["draw_mode"] = ui::draw_mode_name(button->second.mode);
            }
            if (const auto slider = layout.sliders.find(item.entity);
                slider != layout.sliders.end()) {
                each["value"] = rounded(json::Value(slider->second.value));
            }
            if (const auto bar = layout.scroll_bars.find(item.entity);
                bar != layout.scroll_bars.end()) {
                each["value"] = rounded(json::Value(bar->second.value));
            }
            if (const auto scroll = layout.scrolls.find(item.entity);
                scroll != layout.scrolls.end()) {
                each["scroll"] =
                    rounded(json::Array{scroll->second.scroll.x, scroll->second.scroll.y});
            }
            if (item.entity == focused) {
                each["focused"] = true;
            }
            break;
        }
        case canvas::FrameItem::Kind::Popup: {
            const auto popup = std::ranges::find(layout.popups, item.entity, &ui::PopupView::owner);
            if (popup == layout.popups.end()) {
                break;
            }
            json::Array texts;
            for (const ui::PopupItemView& entry : popup->items) {
                texts.emplace_back(entry.text);
            }
            each["items"] = std::move(texts);
            if (popup->focused >= 0) {
                each["focused_item"] = popup->focused;
            }
            if (popup->scroll > 0.0F) {
                each["scroll"] = rounded(json::Value(popup->scroll));
            }
            break;
        }
        case canvas::FrameItem::Kind::Tooltip:
            if (layout.tooltip) {
                each["text"] = layout.tooltip->text;
            }
            break;
        case canvas::FrameItem::Kind::Reflection:
        case canvas::FrameItem::Kind::Polygon:
            break;
        }
        drawn.push_back(std::move(each));
    }
    result["drawn"] = std::move(drawn);
    if (!hard_to_see.empty()) {
        result["hard_to_see"] = std::move(hard_to_see);
    }
    for (const auto& [name, list] :
         {std::pair{"covered", &summary.covered}, std::pair{"offscreen", &summary.offscreen},
          std::pair{"clear", &summary.clear}, std::pair{"clipped", &summary.clipped}}) {
        json::Array ids;
        for (const std::size_t index : *list) {
            if (!included(items[index].entity)) {
                continue;
            }
            if (ids.size() >= limit) {
                truncated = true;
                break;
            }
            ids.emplace_back(name_of(items[index].entity));
        }
        if (!ids.empty()) {
            result[name] = std::move(ids);
        }
    }

    // What can't draw as written: the world's sprites, layers and particles, then controls.
    json::Array problems;
    const auto add_problem = [&](entt::entity entity, std::string id, std::string path,
                                 std::string message) {
        if (!included(entity)) {
            return;
        }
        json::Value each;
        each["id"] = std::move(id);
        each["path"] = std::move(path);
        each["message"] = std::move(message);
        problems.push_back(std::move(each));
    };
    for (const canvas::FrameProblem& problem : summary.contents.problems) {
        add_problem(problem.entity, name_of(problem.entity), problem.path, problem.message);
    }
    text::Fonts* fonts = ui::fonts(world);
    SLASH_ASSERT(fonts != nullptr, "sessions install ui");
    for (const ui::Problem& problem : ui::check(world, *fonts)) {
        add_problem(world.find(problem.id), problem.id, problem.path, problem.message);
    }
    if (!problems.empty()) {
        result["problems"] = std::move(problems);
    }

    if (!summary.map.empty()) {
        // Keys for what shows on the map, in the order it first shows, reading across.
        std::vector<std::ptrdiff_t> order;
        for (const std::vector<std::ptrdiff_t>& row : summary.map) {
            for (const std::ptrdiff_t cell : row) {
                if (cell >= 0 && std::ranges::find(order, cell) == order.end()) {
                    order.push_back(cell);
                }
            }
        }
        std::vector<std::string> names;
        names.reserve(order.size());
        for (const std::ptrdiff_t cell : order) {
            names.push_back(
                name_of(items[summary.shown[static_cast<std::size_t>(cell)].item].entity));
        }
        const std::vector<std::string> keys = map_keys(names);
        std::map<std::ptrdiff_t, std::string_view> key_of;
        json::Value legend = json::Object{};
        for (std::size_t i = 0; i < order.size(); ++i) {
            key_of.emplace(order[i], keys[i]);
            legend[keys[i]] = names[i];
        }
        const std::size_t length = keys.empty() ? 1 : keys.front().size();
        json::Array rows;
        for (const std::vector<std::ptrdiff_t>& row : summary.map) {
            std::string line;
            for (const std::ptrdiff_t cell : row) {
                line += cell < 0 ? std::string(length, '.') : std::string(key_of.at(cell));
            }
            rows.emplace_back(std::move(line));
        }
        json::Value map;
        map["legend"] = std::move(legend);
        map["rows"] = std::move(rows);
        result["map"] = std::move(map);
    }
    if (truncated) {
        result["truncated"] = true;
    }
    return Reply::success(std::move(result));
}

// ---- Storyboard ----

// The storyboard's entries, or a failure listing every problem in its files.
std::optional<Reply> load_storyboard(Session& session, json::Object& entries) {
    auto loaded = storyboard::load(
        [&session](std::string_view path) { return session.read_project_file(path); });
    if (!loaded) {
        return Reply::failure(loaded.error());
    }
    const std::vector<storyboard::FileError>& errors = loaded.value().errors;
    if (!errors.empty()) {
        json::Array items;
        for (const storyboard::FileError& error : errors) {
            json::Value item;
            item["file"] = error.file;
            item["path"] = error.path;
            item["message"] = error.message;
            items.push_back(std::move(item));
        }
        json::Value data;
        data["errors"] = std::move(items);
        const storyboard::FileError& first = errors.front();
        std::string message =
            first.file + (first.path.empty() ? "" : " at " + first.path) + ": " + first.message;
        if (errors.size() > 1) {
            message += " (and " + std::to_string(errors.size() - 1) + " more errors)";
        }
        return Reply::failure(code::kInvalidArgument,
                              message + "; fix the storyboard file, then retry", std::move(data));
    }
    entries = std::move(loaded.value().entries);
    return std::nullopt;
}

// How many lines the journal has: a later brief can ask what changed since.
Result<std::size_t> journal_seq(Session& session) {
    auto journal = session.read_project_file(storyboard::kJournalPath);
    if (!journal) {
        return journal.error();
    }
    return storyboard::journal_length(journal.value().value_or(std::string()));
}

Reply storyboard_query(Session& session, const json::Value& params) {
    json::Object entries;
    if (auto failed = load_storyboard(session, entries)) {
        return std::move(*failed);
    }
    storyboard::Query query;
    std::vector<json::ValidationError> unknown;
    if (const json::Value* ids = params.find("ids"); ids != nullptr) {
        for (std::size_t i = 0; i < ids->size(); ++i) {
            const std::string& id = ids->as_array()[i].as_string();
            if (!entries.contains(id)) {
                std::string message = storyboard::id_error(id);
                unknown.push_back({"/ids/" + std::to_string(i),
                                   message.empty() ? storyboard::unknown_entry(entries, id)
                                                   : std::move(message)});
            }
            query.ids.push_back(id);
        }
    }
    if (!unknown.empty()) {
        Reply reply = Reply::invalid_params(unknown);
        reply.code = code::kNotFound;
        return reply;
    }
    query.kind = text(params, "kind");
    query.text = text(params, "text");
    query.linked = text(params, "linked");
    query.full = flag(params, "full");
    auto seq = journal_seq(session);
    if (!seq) {
        return Reply::failure(seq.error());
    }
    json::Value result;
    result["entries"] = storyboard::query(entries, query);
    result["seq"] = seq.value();
    return Reply::success(std::move(result));
}

json::Array file_errors(const std::vector<storyboard::FileError>& errors) {
    json::Array items;
    for (const storyboard::FileError& error : errors) {
        json::Value item;
        item["file"] = error.file;
        item["path"] = error.path;
        item["message"] = error.message;
        items.push_back(std::move(item));
    }
    return items;
}

// What a storyboard budget limits in a model: its triangles, the images it holds and its texel
// density, with the textures it names read from the project.
storyboard::ModelFacts model_facts(Session& session, const scene3d::Model& model) {
    storyboard::ModelFacts facts;
    facts.triangles = scene3d::summarize(model).triangles;
    for (const scene3d::ModelImage& image : model.images) {
        if (image.path.empty()) {
            facts.images.push_back({.width = image.image.width, .height = image.image.height});
        }
    }
    const auto read = [&session](std::string_view name) -> Result<std::string> {
        auto bytes = session.read_project_file(std::string(name));
        if (!bytes) {
            return bytes.error();
        }
        if (!bytes.value()) {
            return make_error(ErrorCode::NotFound, "\"" + std::string(name) + "\" doesn't exist");
        }
        return std::move(*bytes.value());
    };
    if (auto geometry = scene3d::check_geometry(model, read); geometry) {
        facts.texel_density = geometry.value().texel_density;
    }
    return facts;
}

Reply storyboard_check(Session& session, const json::Value& /*params*/) {
    auto loaded = storyboard::load(
        [&session](std::string_view path) { return session.read_project_file(path); });
    if (!loaded) {
        return Reply::failure(loaded.error());
    }
    const json::Object& entries = loaded.value().entries;
    std::vector<storyboard::FileError> errors = std::move(loaded.value().errors);
    storyboard::CheckResult checked = storyboard::check(entries, [&](std::string_view path) {
        auto file = session.resolve_path(path);
        return file && platform::exists(file.value());
    });
    errors.insert(errors.end(), checked.errors.begin(), checked.errors.end());

    // StoryRef IDs in every scene and prefab in the project, except exports in build/, and in the
    // open scene as it is now rather than as last saved.
    const std::string& open = session.scene_path();
    auto files = platform::list_files(session.options().project_root,
                                      [](std::string_view folder) { return folder != "build/"; });
    if (!files) {
        return Reply::failure(files.error());
    }
    std::vector<std::string> textures;
    std::vector<std::string> models;
    std::vector<std::string> scenes;
    for (const std::string& path : files.value()) {
        if (render::is_image_path(path)) {
            textures.push_back(path);
        }
        if (scene3d::is_model_path(path)) {
            models.push_back(path);
        }
        if (path.ends_with(world::kSceneSuffix)) {
            scenes.push_back(path);
        }
        if (path == open ||
            (!path.ends_with(world::kSceneSuffix) && !path.ends_with(world::kPrefabSuffix))) {
            continue;
        }
        auto text = session.read_project_file(path);
        const std::optional<std::string> contents = text ? text.value() : std::nullopt;
        if (!contents) {
            continue;
        }
        // A file that does not parse is scene validate's to report.
        if (auto document = json::parse(*contents); document) {
            storyboard::check_story_refs(entries, path, document.value(), errors);
        }
    }
    storyboard::check_story_refs(entries, open.empty() ? "(open scene)" : open,
                                 session.save().scene, errors);
    // Textures against the palettes and budgets that cover them.
    storyboard::check_textures(
        entries, textures,
        [&session](std::string_view path) -> std::optional<storyboard::Texture> {
            auto bytes = session.read_project_file(path);
            if (!bytes || !bytes.value()) {
                return std::nullopt;
            }
            auto image = render::decode_image(*bytes.value());
            if (!image) {
                return std::nullopt;
            }
            return storyboard::Texture{.width = image.value().width,
                                       .height = image.value().height,
                                       .pixels = std::move(image.value().pixels)};
        },
        errors);
    // Models against the budgets that cover them; a .blend file that may not be imported here is
    // left alone.
    storyboard::check_models(
        entries, models,
        [&session](std::string_view path) -> std::optional<storyboard::ModelFacts> {
            auto model = session.assets().load<scene3d::Model>(path);
            if (!model) {
                return std::nullopt;
            }
            return model_facts(session, *model.value());
        },
        errors);
    // Scenes and story beats the cue sheet gives no music.
    if (!open.empty() && std::ranges::find(scenes, open) == scenes.end()) {
        scenes.push_back(open);
    }
    storyboard::check_music(entries, scenes, checked.warnings);

    json::Value result;
    result["valid"] = errors.empty();
    if (!errors.empty()) {
        result["errors"] = file_errors(errors);
    }
    if (!checked.warnings.empty()) {
        result["warnings"] = file_errors(checked.warnings);
    }
    return Reply::success(std::move(result));
}

Reply storyboard_brief(Session& session, const json::Value& params) {
    json::Object entries;
    if (auto failed = load_storyboard(session, entries)) {
        return std::move(*failed);
    }
    std::vector<std::string> ids;
    std::vector<std::string> paths;
    std::vector<json::ValidationError> errors;
    const auto each = [&](std::string_view key, const auto& visit) {
        if (const json::Value* list = params.find(key); list != nullptr) {
            for (std::size_t i = 0; i < list->size(); ++i) {
                visit(list->as_array()[i].as_string(),
                      "/" + std::string(key) + "/" + std::to_string(i));
            }
        }
    };
    each("ids", [&](const std::string& id, const std::string& path) {
        if (!entries.contains(id)) {
            const std::string message = storyboard::id_error(id);
            errors.push_back(
                {path, message.empty() ? storyboard::unknown_entry(entries, id) : message});
        }
        ids.push_back(id);
    });
    const auto project_path = [&](const std::string& file, const std::string& path) {
        if (!is_project_path(file)) {
            errors.push_back({path, "paths are relative to the project folder, separated by "
                                    "'/', with no \".\" or \"..\" parts; got " +
                                        quoted(file)});
            return false;
        }
        paths.push_back(file);
        return true;
    };
    each("files", project_path);
    // A scene brings the entries its entities stand for and the prefabs they extend.
    each("scenes", [&](const std::string& file, const std::string& path) {
        if (!project_path(file, path)) {
            return;
        }
        json::Value document;
        if (file == session.scene_path()) {
            document = session.save().scene;
        } else {
            auto text = session.read_project_file(file);
            if (!text || !text.value()) {
                errors.push_back({path, "no scene at " + quoted(file)});
                return;
            }
            auto parsed = json::parse(*text.value());
            if (!parsed) {
                errors.push_back({path, quoted(file) + " is not valid: " + parsed.error().message});
                return;
            }
            document = std::move(parsed).value();
        }
        for (const storyboard::StoryRefId& ref : storyboard::story_refs(document)) {
            ids.push_back(ref.id);
        }
        if (const json::Value* scene_entities = document.find("entities");
            scene_entities != nullptr && scene_entities->is_object()) {
            for (const auto& [id, entity] : scene_entities->as_object()) {
                if (const json::Value* base = entity.find("extends");
                    base != nullptr && base->is_string()) {
                    paths.push_back(base->as_string());
                }
            }
        }
    });
    const world::World& world = session.world();
    const world::PrefabLinks links = world.prefab_links();
    const ComponentType* story = world.components().find("StoryRef");
    each("entities", [&](const std::string& id, const std::string& path) {
        const entt::entity entity = world.find(id);
        if (entity == entt::null) {
            std::string message = "no entity has the id " + quoted(id);
            add_hint(message, id, world.ids());
            errors.push_back({path, std::move(message)});
            return;
        }
        if (story != nullptr && story->has(world, entity)) {
            const json::Value fields = story->get(world, entity);
            for (const json::Value& ref : fields.find("ids")->as_array()) {
                ids.push_back(ref.as_string());
            }
        }
        if (const auto link = links.find(id); link != links.end()) {
            paths.push_back(link->second.path);
        }
    });
    if (!errors.empty()) {
        Reply reply = Reply::invalid_params(errors);
        reply.code = code::kNotFound;
        return reply;
    }

    auto journal = session.read_project_file(storyboard::kJournalPath);
    if (!journal) {
        return Reply::failure(journal.error());
    }
    const std::string journal_text = journal.value().value_or(std::string());
    storyboard::Brief found = storyboard::brief(entries, ids, paths);
    json::Value result;
    result["entries"] = std::move(found.entries);
    result["related"] = std::move(found.related);
    if (const json::Value* since = params.find("since"); since != nullptr) {
        result["changed"] =
            storyboard::changes_since(journal_text, static_cast<std::size_t>(since->as_int()));
    }
    result["seq"] = storyboard::journal_length(journal_text);
    return Reply::success(std::move(result));
}

Reply storyboard_edit(Session& session, const json::Value& params) {
    json::Object entries;
    if (auto failed = load_storyboard(session, entries)) {
        return std::move(*failed);
    }
    storyboard::EditResult edited = storyboard::apply_edits(entries, *params.find("edits"));
    if (!edited.errors.empty()) {
        Reply reply = Reply::invalid_params(edited.errors);
        if (!edited.current.is_null()) {
            reply.code = code::kConflict;
            reply.data["current"] = std::move(edited.current);
        }
        return reply;
    }

    // Rewrite each file an edit touched, and record the new versions in the journal.
    std::set<std::string_view> files;
    json::Object changes;
    for (const auto& [id, unused] : edited.previous) {
        files.insert(storyboard::kind_of(id)->file);
        const auto it = entries.find(id);
        changes[id] =
            it != entries.end() ? json::Value(storyboard::version(it->second)) : json::Value();
    }
    for (const std::string_view file : files) {
        json::Object in_file;
        for (const auto& [id, entry] : entries) {
            if (storyboard::kind_of(id)->file == file) {
                in_file.emplace(id, entry);
            }
        }
        if (auto staged =
                session.stage_file(storyboard::file_path(file), storyboard::format_file(in_file));
            !staged) {
            return Reply::failure(staged.error());
        }
    }
    const std::string why = text(params, "why");
    std::string by = text(params, "by");
    if (by.empty()) {
        by = session.client().empty() ? "unknown" : session.client();
    }
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    if (auto logged = session.stage_append(storyboard::kJournalPath,
                                           storyboard::journal_line(by, why, changes, now) + "\n");
        !logged) {
        return Reply::failure(logged.error());
    }

    // Undo puts the entries back as they were, and redo makes this edit again; both are
    // refused if an entry changed in between. Whoever undoes or redoes is the journal's "by".
    json::Value undo;
    undo["edits"] = storyboard::reverse_edits(entries, edited.previous);
    undo["why"] = why.empty() ? std::string("undo") : "undo: " + why;
    json::Value redo = params;
    redo.as_object().erase("by");
    redo["why"] = why.empty() ? std::string("redo") : "redo: " + why;
    session.add_undo_call("storyboard.edit", std::move(undo), std::move(redo));

    auto seq = journal_seq(session);
    if (!seq) {
        return Reply::failure(seq.error());
    }
    json::Value result;
    result["changes"] = std::move(changes);
    result["seq"] = seq.value();
    return Reply::success(std::move(result));
}

// ---- Components ----

Reply component_set(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    json::Value changed = json::Object{};
    json::Array added;
    for (const auto& [name, fields] : params.find("components")->as_object()) {
        const std::string path = member_path("/components", name);
        const ComponentType* type = world.components().find(name);
        if (type == nullptr) {
            return unknown_component(world.components(), name, path);
        }
        const bool had = type->has(world, entity);
        const json::Value before = had ? type->get(world, entity) : type->defaults();
        if (auto failed = apply_component(world, entity, *type, fields, path)) {
            return std::move(*failed);
        }
        if (!had) {
            added.emplace_back(name);
        }
        const json::Value after = type->get(world, entity);
        json::Value differences = json::Object{};
        for (const auto& [field, value] : after.as_object()) {
            const json::Value* old = before.find(field);
            if (old == nullptr || !(*old == value)) {
                differences[field] = value;
            }
        }
        if (differences.size() > 0) {
            changed[name] = std::move(differences);
        }
    }
    json::Value result;
    result["id"] = id;
    result["changed"] = std::move(changed);
    if (!added.empty()) {
        result["added"] = std::move(added);
    }
    return Reply::success(std::move(result));
}

Reply component_remove(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const std::string id = text(params, "id");
    const entt::entity entity = world.find(id);
    if (entity == entt::null) {
        return unknown_entity(world, id, "/id");
    }
    std::vector<const ComponentType*> types;
    if (auto failed = lookup_components(world.components(), params.find("components"),
                                        "/components", types)) {
        return std::move(*failed);
    }
    json::Array removed;
    for (const ComponentType* type : types) {
        if (type->has(world, entity)) {
            type->remove(world, entity);
            removed.emplace_back(type->name());
        }
    }
    json::Value result;
    result["id"] = id;
    result["removed"] = std::move(removed);
    return Reply::success(std::move(result));
}

// ---- Queries ----

std::vector<std::string> split_field(std::string_view field) {
    std::vector<std::string> segments;
    std::size_t start = 0;
    while (start <= field.size()) {
        const std::size_t end = std::min(field.find('.', start), field.size());
        segments.emplace_back(field.substr(start, end - start));
        start = end + 1;
    }
    return segments;
}

// Steps into an array element ("0", "1", ... or "x", "y", "z", "w") or a nested field.
const json::Value* step_into(const json::Value& value, const std::string& segment) {
    if (value.is_object()) {
        return value.find(segment);
    }
    if (!value.is_array() || segment.empty()) {
        return nullptr;
    }
    constexpr std::array<std::string_view, 4> kAxes{"x", "y", "z", "w"};
    auto index = static_cast<std::size_t>(
        std::ranges::distance(kAxes.begin(), std::ranges::find(kAxes, segment)));
    if (index == kAxes.size()) {
        const char* end = segment.data() + segment.size();
        const auto [last, error] = std::from_chars(segment.data(), end, index);
        if (error != std::errc() || last != end) {
            return nullptr;
        }
    }
    return index < value.size() ? &value.as_array()[index] : nullptr;
}

bool compare(const json::Value& actual, const std::string& op, const json::Value& expected) {
    if (op == "==") {
        return actual == expected;
    }
    if (op == "!=") {
        return !(actual == expected);
    }
    int order = 0;
    if (actual.is_number() && expected.is_number()) {
        const double a = actual.as_double();
        const double b = expected.as_double();
        order = static_cast<int>(a > b) - static_cast<int>(a < b);
    } else if (actual.is_string() && expected.is_string()) {
        const int c = actual.as_string().compare(expected.as_string());
        order = static_cast<int>(c > 0) - static_cast<int>(c < 0);
    } else {
        return false;
    }
    if (op == "<") {
        return order < 0;
    }
    if (op == "<=") {
        return order <= 0;
    }
    if (op == ">") {
        return order > 0;
    }
    return order >= 0;
}

bool matches(const world::World& world, entt::entity entity, const Condition& condition) {
    if (!condition.type->has(world, entity)) {
        return false;
    }
    const json::Value fields = condition.type->get(world, entity);
    const json::Value* value = &fields;
    for (const std::string& segment : condition.segments) {
        value = step_into(*value, segment);
        if (value == nullptr) {
            return false;
        }
    }
    return compare(*value, condition.op, condition.value);
}

} // namespace

namespace detail {

std::optional<Reply> parse_selection(const world::ComponentRegistry& components,
                                     const json::Value& params, Selection& out) {
    if (auto failed = lookup_components(components, params.find("with"), "/with", out.with)) {
        return failed;
    }
    if (auto failed =
            lookup_components(components, params.find("without"), "/without", out.without)) {
        return failed;
    }
    if (const json::Value* where = params.find("where"); where != nullptr) {
        for (std::size_t i = 0; i < where->size(); ++i) {
            const json::Value& item = where->as_array()[i];
            const std::string base = item_path("/where", i);
            Condition condition;
            const std::string name = text(item, "component");
            condition.type = components.find(name);
            if (condition.type == nullptr) {
                return unknown_component(components, name, base + "/component");
            }
            condition.segments = split_field(text(item, "field"));
            const std::string& field = condition.segments.front();
            const auto names = condition.type->fields();
            if (std::ranges::find(names, field) == names.end()) {
                std::string message = name + " has no field " + quoted(field);
                add_hint(message, field, names);
                return param_error(code::kInvalidParams, base + "/field", message);
            }
            condition.op = item.find("op") != nullptr ? text(item, "op") : "==";
            condition.value = *item.find("value");
            if (condition.op != "==" && condition.op != "!=" && !condition.value.is_number() &&
                !condition.value.is_string()) {
                return param_error(code::kInvalidParams, base + "/value",
                                   "\"" + condition.op + "\" compares numbers or strings");
            }
            out.conditions.push_back(std::move(condition));
        }
    }
    // include: true returns every component, a list returns those, absent returns only IDs.
    const json::Value* include = params.find("include");
    if (include != nullptr && include->is_array()) {
        if (auto failed = lookup_components(components, include, "/include", out.included)) {
            return failed;
        }
        out.with_components = true;
    } else if (include != nullptr && include->is_bool()) {
        out.with_components = include->as_bool();
    }
    out.omit_defaults = flag(params, "omit_defaults");
    out.limit = static_cast<std::size_t>(integer(params, "limit", kDefaultQueryLimit));
    return std::nullopt;
}

bool selects(const world::World& world, entt::entity entity, const Selection& selection) {
    return std::ranges::all_of(selection.with,
                               [&](const auto* type) { return type->has(world, entity); }) &&
           std::ranges::none_of(selection.without,
                                [&](const auto* type) { return type->has(world, entity); }) &&
           std::ranges::all_of(selection.conditions,
                               [&](const Condition& c) { return matches(world, entity, c); });
}

bool any_selected(const world::World& world, const Selection& selection) {
    const auto ids = world.ids();
    return std::ranges::any_of(
        ids, [&](std::string_view id) { return selects(world, world.find(id), selection); });
}

json::Value select(const world::World& world, const Selection& selection) {
    std::size_t count = 0;
    json::Array entities;
    for (const std::string_view id : world.ids()) {
        const entt::entity entity = world.find(id);
        if (!selects(world, entity, selection)) {
            continue;
        }
        ++count;
        if (entities.size() >= selection.limit) {
            continue;
        }
        if (!selection.with_components) {
            entities.emplace_back(id);
            continue;
        }
        json::Value item;
        item["id"] = id;
        item["components"] =
            components_json(world, entity, selection.included, selection.omit_defaults);
        entities.push_back(std::move(item));
    }
    json::Value result;
    result["count"] = count;
    result["truncated"] = count > entities.size();
    result["entities"] = std::move(entities);
    return result;
}

} // namespace detail

namespace {

using detail::parse_selection;
using detail::select;

Reply world_query(Session& session, const json::Value& params) {
    Selection selection;
    if (auto failed = parse_selection(session.world().components(), params, selection)) {
        return std::move(*failed);
    }
    return Reply::success(select(session.world(), selection));
}

// ---- Simulation and history ----

// The clips music started while a command steps the world, from the players' clip_changed
// events: which clip played from which tick, and how each switch came.
class MusicTimeline {
public:
    static constexpr std::size_t kMaxEntries = 100;

    explicit MusicTimeline(const world::World& world) : first_(world.tick()) {}

    // After each tick, whose events() are the tick's before.
    void after_tick(const world::World& world) { add(world.events()); }

    // After the last tick: its events, then the timeline into result if music changed.
    void finish(const world::World& world, json::Value& result) {
        add(world.event_queues().next);
        if (entries_.empty()) {
            return;
        }
        result["music"] = std::move(entries_);
        if (truncated_) {
            result["music_truncated"] = true;
        }
    }

private:
    void add(std::span<const world::Event> events) {
        for (const world::Event& event : events) {
            if (event.kind != audio::kClipChanged || event.tick < first_) {
                continue;
            }
            if (entries_.size() >= kMaxEntries) {
                truncated_ = true;
                continue;
            }
            json::Value entry;
            entry["tick"] = event.tick;
            entry["id"] = event.id;
            for (const auto& [key, value] : event.data.as_object()) {
                if (key != "component") {
                    entry[key] = value;
                }
            }
            entries_.push_back(std::move(entry));
        }
    }

    std::uint64_t first_;
    json::Array entries_;
    bool truncated_ = false;
};

Reply step(Session& session, const json::Value& params) {
    const std::int64_t ticks = integer(params, "ticks", 1);
    const json::Value* seconds = params.find("tick_seconds");
    const double tick_seconds = seconds != nullptr ? seconds->as_double() : kDefaultTickSeconds;
    MusicTimeline music(session.world());
    for (std::int64_t i = 0; i < ticks; ++i) {
        session.world().step(tick_seconds);
        music.after_tick(session.world());
    }
    json::Value result;
    result["ticks"] = ticks;
    result["tick"] = session.world().tick();
    music.finish(session.world(), result);
    return Reply::success(std::move(result));
}

// Steps until any entity matches the selection (or, with "until": "none", until none does), or
// the tick limit passes. The condition is checked before each tick, so one that already holds
// runs no ticks.
Reply run_until(Session& session, const json::Value& params) {
    if (params.find("with") == nullptr && params.find("without") == nullptr &&
        params.find("where") == nullptr) {
        return param_error(code::kInvalidParams, "",
                           "give with, without or where: the entities to wait for");
    }
    Selection selection;
    if (auto failed = parse_selection(session.world().components(), params, selection)) {
        return std::move(*failed);
    }
    const bool until_none = text(params, "until") == "none";
    const std::int64_t max_ticks = integer(params, "ticks", kDefaultUntilTicks);
    const json::Value* seconds = params.find("tick_seconds");
    const double tick_seconds = seconds != nullptr ? seconds->as_double() : kDefaultTickSeconds;
    world::World& world = session.world();
    const auto holds = [&] { return detail::any_selected(world, selection) != until_none; };
    MusicTimeline music(world);
    std::int64_t ticks = 0;
    bool matched = holds();
    while (!matched && ticks < max_ticks) {
        world.step(tick_seconds);
        music.after_tick(world);
        ++ticks;
        matched = holds();
    }
    json::Value result = select(world, selection);
    result["matched"] = matched;
    result["ticks"] = ticks;
    result["tick"] = world.tick();
    music.finish(world, result);
    return Reply::success(std::move(result));
}

Reply run_state(Session& session, bool playing) {
    session.set_playing(playing);
    json::Value result;
    result["playing"] = playing;
    result["tick"] = session.world().tick();
    return Reply::success(std::move(result));
}

Reply history_get(Session& session, const json::Value& /*params*/) {
    json::Array undo;
    for (std::string& label : session.undo_labels()) {
        undo.emplace_back(std::move(label));
    }
    json::Array redo;
    for (std::string& label : session.redo_labels()) {
        redo.emplace_back(std::move(label));
    }
    json::Value result;
    result["undo"] = std::move(undo);
    result["redo"] = std::move(redo);
    return Reply::success(std::move(result));
}

Reply batch(Session& session, const json::Value& params) {
    const json::Array& commands = params.find("commands")->as_array();
    json::Array results;
    results.reserve(commands.size());
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const json::Value& item = commands[i];
        const std::string name = text(item, "command");
        const std::string base = item_path("/commands", i);
        const Command* command = session.commands().find(name);
        if (command != nullptr &&
            (command->effect == Effect::History || command->effect == Effect::Compound)) {
            return param_error(code::kInvalidParams, base + "/command",
                               quoted(name) + " cannot run inside a batch");
        }
        const json::Value* inner = item.find("params");
        Reply reply = session.call(name, inner != nullptr ? *inner : json::Value());
        if (!reply.ok) {
            // Point paths in the details at the batch's own params.
            json::Value data = reply.data.is_object() ? std::move(reply.data) : json::Object{};
            if (json::Value* path = data.find("path"); path != nullptr && path->is_string()) {
                *path = base + "/params" + path->as_string();
            }
            if (json::Value* errors = data.find("errors");
                errors != nullptr && errors->is_array()) {
                for (json::Value& error : errors->as_array()) {
                    if (json::Value* path = error.find("path");
                        path != nullptr && path->is_string()) {
                        *path = base + "/params" + path->as_string();
                    }
                }
            }
            data["index"] = i;
            data["command"] = name;
            // The batch command exists, so an unknown inner command is a params error.
            const int error_code =
                reply.code == code::kMethodNotFound ? code::kInvalidParams : reply.code;
            std::string message = base;
            message += " (" + name + ") failed, so nothing was changed. ";
            message += reply.message;
            return Reply::failure(error_code, std::move(message), std::move(data));
        }
        results.push_back(std::move(reply.value));
    }
    json::Value result;
    result["results"] = std::move(results);
    return Reply::success(std::move(result));
}

// ---- Snapshots ----

std::string snapshot_name(const json::Value& params, std::string_view key) {
    const std::string name = text(params, key);
    return name.empty() ? std::string(kDefaultSnapshot) : name;
}

// The snapshot named by params[key], or an error naming the closest snapshot.
const Session::SavedWorld* find_snapshot(const Session& session, const json::Value& params,
                                         std::string_view key, Reply& error) {
    const std::string name = snapshot_name(params, key);
    if (const Session::SavedWorld* snapshot = session.find_snapshot(name); snapshot != nullptr) {
        return snapshot;
    }
    const std::vector<std::string_view> names = session.snapshot_names();
    std::string message = "no snapshot is named " + quoted(name);
    if (names.empty()) {
        message += "; take one with world.snapshot first";
    } else {
        add_hint(message, name, names);
    }
    error = param_error(code::kNotFound, "/" + std::string(key), message);
    return nullptr;
}

Reply world_snapshot(Session& session, const json::Value& params) {
    std::string name = snapshot_name(params, "name");
    if (auto taken = session.take_snapshot(name); !taken) {
        return param_error(taken.error(), "/name");
    }
    json::Value result;
    result["name"] = std::move(name);
    result["entities"] = session.world().size();
    return Reply::success(std::move(result));
}

Reply world_diff(Session& session, const json::Value& params) {
    Reply error;
    const Session::SavedWorld* from = find_snapshot(session, params, "from", error);
    if (from == nullptr) {
        return error;
    }
    Session::SavedWorld now;
    const Session::SavedWorld* to = &now;
    if (params.find("to") == nullptr) {
        now = session.save();
    } else if (to = find_snapshot(session, params, "to", error); to == nullptr) {
        return error;
    }
    return Reply::success(
        world::diff_scenes(session.components(), from->scene, to->scene, from->links, to->links));
}

Reply world_restore(Session& session, const json::Value& params) {
    Reply error;
    const Session::SavedWorld* snapshot = find_snapshot(session, params, "name", error);
    if (snapshot == nullptr) {
        return error;
    }
    session.restore(*snapshot);
    json::Value result;
    result["restored"] = snapshot_name(params, "name");
    result["entities"] = session.world().size();
    return Reply::success(std::move(result));
}

// ---- Events ----

std::vector<std::string> strings(const json::Value& params, std::string_view key) {
    std::vector<std::string> out;
    if (const json::Value* list = params.find(key); list != nullptr) {
        for (const json::Value& item : list->as_array()) {
            out.push_back(item.as_string());
        }
    }
    return out;
}

Reply unknown_subscription(const Session& session, std::string_view name) {
    const std::vector<std::string_view> names = session.subscription_names();
    std::string message = "no subscription is named " + quoted(name);
    if (names.empty()) {
        message += "; start one with events.subscribe";
    } else {
        add_hint(message, name, names);
    }
    return param_error(code::kNotFound, "/subscription", message);
}

Reply events_subscribe(Session& session, const json::Value& params) {
    std::vector<std::string> kinds = strings(params, "kinds");
    // The engine's own kinds are checked, so a misspelled one doesn't silently match nothing.
    constexpr std::array<std::string_view, 3> kEngineKinds{world::kEntityCreated,
                                                           world::kEntityDestroyed, "command"};
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const std::string& kind = kinds[i];
        if (kind.starts_with("entity.") &&
            std::ranges::find(kEngineKinds, kind) == kEngineKinds.end()) {
            std::string message = "unknown event kind " + quoted(kind);
            add_hint(message, kind, kEngineKinds);
            return param_error(code::kInvalidParams, item_path("/kinds", i), message);
        }
    }
    auto name = session.subscribe(std::move(kinds), strings(params, "ids"));
    if (!name) {
        return Reply::failure(name.error());
    }
    json::Value result;
    result["subscription"] = std::move(name).value();
    return Reply::success(std::move(result));
}

Reply events_read(Session& session, const json::Value& params) {
    const std::string name = text(params, "subscription");
    auto batch = session.read_events(
        name, static_cast<std::size_t>(integer(params, "limit", kDefaultEventLimit)));
    if (!batch) {
        return unknown_subscription(session, name);
    }
    json::Value result;
    result["events"] = std::move(batch->events);
    result["dropped"] = batch->dropped;
    result["more"] = batch->more;
    return Reply::success(std::move(result));
}

Reply events_unsubscribe(Session& session, const json::Value& params) {
    const std::string name = text(params, "subscription");
    if (!session.unsubscribe(name)) {
        return unknown_subscription(session, name);
    }
    json::Value result;
    result["unsubscribed"] = name;
    return Reply::success(std::move(result));
}

// ---- Logs ----

int level_rank(std::string_view level) {
    constexpr std::array<std::string_view, 4> kLevels{"debug", "info", "warn", "error"};
    const auto index = std::ranges::distance(kLevels.begin(), std::ranges::find(kLevels, level));
    return index == std::ssize(kLevels) ? 0 : static_cast<int>(index);
}

Reply log_tail(Session& session, const json::Value& params) {
    const auto wanted = static_cast<std::size_t>(integer(params, "lines", kDefaultLogLines));
    const int minimum = level_rank(text(params, "level"));
    json::Array lines;
    // Filter from the newest line back, so the count applies after filtering.
    const std::vector<std::string> recent = session.recent_logs(SIZE_MAX);
    for (auto it = recent.rbegin(); it != recent.rend() && lines.size() < wanted; ++it) {
        auto parsed = json::parse(*it);
        if (!parsed || !parsed.value().is_object()) {
            if (minimum == 0) {
                lines.emplace_back(*it);
            }
            continue;
        }
        if (level_rank(text(parsed.value(), "level")) >= minimum) {
            lines.push_back(std::move(parsed).value());
        }
    }
    std::ranges::reverse(lines);
    json::Value result;
    result["lines"] = std::move(lines);
    return Reply::success(std::move(result));
}

// ---- Registration ----

json::Value where_schema() {
    json::Value op = property("string", "Comparison; \"==\" if left out. Ordering operators "
                                        "compare numbers or strings.");
    op["enum"] = json::Array{"==", "!=", "<", "<=", ">", ">="};
    json::Value item = params_schema(
        {
            {"component", property("string", "Component type, e.g. \"Transform2D\".")},
            {"field", property("string", "Field name. Add \".x\", \".y\", \".z\", \".w\" or "
                                         "\".<index>\" for one element of a vector, e.g. "
                                         "\"position.y\".")},
            {"op", std::move(op)},
            {"value", any_property("Value to compare against.")},
        },
        {"component", "field", "value"});
    json::Value schema = property("array", "Field conditions; an entity must meet all of them.");
    schema["items"] = std::move(item);
    return schema;
}

json::Value include_schema() {
    json::Value names;
    names["type"] = "array";
    names["items"]["type"] = "string";
    json::Value boolean;
    boolean["type"] = "boolean";
    json::Value schema;
    schema["description"] = "Components to return with each entity: true for all, or a list "
                            "of names. Left out, only IDs are returned, which is cheapest.";
    schema["anyOf"] = json::Array{std::move(boolean), std::move(names)};
    return schema;
}

} // namespace

json::Object detail::selection_properties() {
    return {
        {"with", names_property("Only entities with all of these components.")},
        {"without", names_property("Only entities with none of these components.")},
        {"where", where_schema()},
        {"include", include_schema()},
        {"omit_defaults", property("boolean", "Leave out fields equal to their defaults.")},
        {"limit", integer_property("Most entities to return; count still covers all.", 1, 10000,
                                   kDefaultQueryLimit)},
    };
}

namespace {

json::Value batch_schema() {
    json::Value item = params_schema(
        {
            {"command", property("string", "Command name, e.g. \"entity.create\".")},
            {"params", property("object", "The command's params.")},
        },
        {"command"});
    json::Value commands = property("array", "Commands to run in order.");
    commands["items"] = std::move(item);
    commands["minItems"] = 1;
    commands["maxItems"] = 1000;
    return params_schema({{"commands", std::move(commands)}}, {"commands"});
}

} // namespace

void register_builtin_commands(Registry& registry) {
    using enum Capability;

    json::Value full = property("boolean", "Also return each command's description, capabilities "
                                           "and params schema, and each component's field "
                                           "schema with docs and ranges.");
    registry.add({
        .name = "engine.describe",
        .description = "Lists the components with their default field values, the command "
                       "names, the granted capabilities and the open scene. Call this first.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"full", std::move(full)}}),
        .handler = engine_describe,
    });

    json::Value kind = property("string", "\"scene\", \"prefab\", \"frames\" (.frames.json), "
                                          "\"material\" (.material.json), \"animation\" "
                                          "(.anim.json), \"animtree\" (.animtree.json), "
                                          "\"particles\" "
                                          "(.particles.json), \"tileset\" "
                                          "(.tileset.json), \"font\" "
                                          "(.font.json), \"theme\" (.theme.json), \"audio\" "
                                          "(.audio.json), \"bus_layout\" (.bus_layout.json), "
                                          "\"navmesh\" (.navmesh.json), \"navmesh2d\" "
                                          "(.navmesh2d.json), \"blocks\" (.blocks.json), "
                                          "\"lightmap\" (.lightmap.json), \"voxel_light\" "
                                          "(.voxellight.json), \"model\" (.model.json), "
                                          "\"standard_material\" (.standard_material.json), "
                                          "\"texture\" (.texture.json), "
                                          "\"replay\" (.replay.json), \"score\" (.score.json) "
                                          "or \"storyboard\" for those files, \"component\" for "
                                          "one component's fields, \"command\" for a command's "
                                          "params.");
    kind["enum"] = json::Array{"scene",      "prefab",    "frames",    "material",
                               "animation",  "animtree",  "particles", "tileset",
                               "font",       "theme",     "audio",     "bus_layout",
                               "navmesh",    "navmesh2d", "npc",       "quest",
                               "dialogue",   "blocks",    "lightmap",  "voxel_light",
                               "model",      "replay",    "test",      "score",
                               "storyboard", "component", "command",   "standard_material",
                               "texture",    "scatter",   "pcg",       "physics_material",
                               "ragdoll",    "foliage",   "groom",     "damage",
                               "character",  "face",      "creature",  "vehicle",
                               "vfx",        "fluid",     "grains",    "water",
                               "pipeline",   "abilities"};
    registry.add({
        .name = "schema.get",
        .description =
            "Returns a JSON Schema: for scene, prefab, .frames.json, .material.json, "
            ".anim.json, .animtree.json, .particles.json, .tileset.json, .font.json, "
            ".theme.json, .audio.json, "
            ".bus_layout.json, .navmesh.json, .navmesh2d.json, .npc.json, .blocks.json, "
            ".lightmap.json, "
            ".voxellight.json, .model.json, .standard_material.json, .texture.json, .scatter.json, "
            ".pcg.json, .physics_material.json, .ragdoll.json, .foliage.json, .groom.json, "
            ".damage.json, "
            ".character.json, .face.json, .creature.json, .vehicle.json, .vfx.json, .fluid.json, "
            ".grains.json, .water.json, .pipeline.json, .abilities.json, "
            ".replay.json, "
            ".test.json, "
            ".score.json or storyboard "
            "files, one component or one command.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"kind", std::move(kind)},
                {"name", property("string", "Component or command name, e.g. \"Transform2D\" "
                                            "or \"entity.create\".")},
            },
            {"kind"}),
        .handler = schema_get,
    });

    registry.add({
        .name = "scene.get",
        .description = "Returns the whole open scene in scene-file form, with default fields "
                       "left out. Prefer world.query or entity.get for parts of it.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = scene_get,
    });

    registry.add({
        .name = "scene.new",
        .description = "Replaces the open scene with an empty one and clears undo history.",
        .capabilities = {Edit},
        .effect = Effect::Replace,
        .params = params_schema({{"path", property("string", "Where scene.save will write it, "
                                                             "relative to the project folder, "
                                                             "e.g. \"scenes/level2.scene.json\"."
                                                             " Nothing is written yet.")}}),
        .handler = scene_new,
    });

    registry.add({
        .name = "scene.open",
        .description = "Loads a .scene.json file in place of the open scene and clears undo "
                       "history. An invalid file changes nothing and every error is listed.",
        .capabilities = {Edit, Filesystem},
        .effect = Effect::Replace,
        .params = params_schema({{"path", property("string", "Scene file relative to the project "
                                                             "folder, e.g. "
                                                             "\"scenes/main.scene.json\".")}},
                                {"path"}),
        .handler = scene_open,
    });

    registry.add({
        .name = "scene.save",
        .description = "Writes the open scene to a .scene.json file in canonical form, creating "
                       "folders as needed.",
        .capabilities = {Read, Filesystem},
        .effect = Effect::Read,
        .params = params_schema(
            {{"path", property("string", "File relative to the project folder. Defaults to "
                                         "the scene's current file.")},
             {"root", property("string", "The entity an instance of this scene becomes "
                                         "when another scene's entity extends it, kept "
                                         "for later saves; \"\" for none.")}}),
        .handler = scene_save,
    });

    json::Value entity_id =
        id_property("Stable ID: 1 to 64 letters, digits, '_' or '-'. Generated if left out.");
    entity_id["maxLength"] = 64;
    registry.add({
        .name = "entity.create",
        .description = "Creates an entity, optionally from a prefab or scene and with components. "
                       "Returns its ID.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({
            {"id", entity_id},
            {"extends", property("string", "A .prefab.json file to start from, e.g. "
                                           "\"prefabs/enemy.prefab.json\", or a .scene.json file "
                                           "with a root, whose other entities come too as "
                                           "\"<id>/<their id>\".")},
            {"components",
             components_property("Components keyed by type name, e.g. {\"Transform2D\": "
                                 "{\"position\": [64, 32]}}. Fields left out keep their "
                                 "defaults, or the prefab's.")},
        }),
        .handler = entity_create,
    });

    registry.add({
        .name = "entity.destroy",
        .description = "Destroys an entity and its components, and the entities in its "
                       "Transform2D, Widget or ScreenLayer children or its instanced scene, "
                       "listed as descendants.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", id_property("Entity ID.")}}, {"id"}),
        .handler = entity_destroy,
    });

    json::Value omit_defaults = property("boolean", "Leave out fields equal to their defaults.");
    registry.add({
        .name = "entity.get",
        .description = "Returns an entity's components; for one in another's Transform2D "
                       "children, its parent and global transform too.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("Entity ID.")},
                {"components", names_property("Only these components. All if left out.")},
                {"omit_defaults", omit_defaults},
            },
            {"id"}),
        .handler = entity_get,
    });

    registry.add({
        .name = "prefab.save",
        .description = "Writes an entity to a .prefab.json file that entities can extend, "
                       "creating folders as needed.",
        .capabilities = {Read, Filesystem},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("Entity ID.")},
                {"path", property("string", "File relative to the project folder, e.g. "
                                            "\"prefabs/enemy.prefab.json\".")},
            },
            {"id", "path"}),
        .handler = prefab_save,
    });

    registry.add({
        .name = "asset.list",
        .description = "Lists loaded assets and the prefab files entities extend, with each one's "
                       "type, version (one more per reload), refs (handles, or instances) and "
                       "bytes held in memory.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"type", property("string", "Only assets of this type, e.g. "
                                                             "\"prefab\" or \"json\".")}}),
        .handler = asset_list,
    });

    json::Value uv_pair = property("array", "[u, v]");
    uv_pair["items"]["type"] = "number";
    uv_pair["minItems"] = 2;
    uv_pair["maxItems"] = 2;
    json::Value uvs = property("array", "Texture coordinates, from [0, 0] at the texture's top "
                                        "left to [1, 1].");
    uvs["items"] = uv_pair;
    uvs["minItems"] = 1;
    uvs["maxItems"] = 64;
    json::Value eval_color = property("array", "The vertex color, [r, g, b, a]. Default: the "
                                               "entity's tint, or white.");
    eval_color["items"]["type"] = "number";
    eval_color["minItems"] = 4;
    eval_color["maxItems"] = 4;
    json::Value frag_coord = property("array", "What fragcoord reads, in pixels. Default: [0, 0].");
    frag_coord["items"]["type"] = "number";
    frag_coord["minItems"] = 2;
    frag_coord["maxItems"] = 2;
    json::Value eval_time = property("number", "What time reads, in seconds. Default: 0.");
    eval_time["minimum"] = 0;
    registry.add({
        .name = "material.eval",
        .description = "Returns the colors a material draws at texture coordinates, before "
                       "blending, computed as the GPU does: a check without a screenshot.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity with a Sprite2D: its material, texture, params and "
                                   "tint. Or give path.")},
                {"path", property("string", "A .material.json file. Or give id.")},
                {"uv", std::move(uvs)},
                {"texture",
                 property("string", "The sprite's texture path. Default: the entity's, or "
                                    "none (white).")},
                {"params", property("object", "Param values, over the entity's material_params.")},
                {"color", std::move(eval_color)},
                {"frag_coord", std::move(frag_coord)},
                {"time", std::move(eval_time)},
            },
            {"uv"}),
        .handler = material_eval,
    });

    json::Value times = property("array", "Seconds into the animation, each from 0 to its length.");
    times["items"]["type"] = "number";
    times["items"]["minimum"] = 0;
    times["minItems"] = 1;
    times["maxItems"] = 100;
    json::Value only_tracks = property("array", "Value tracks to return, by path, or "
                                                "\"target:path\" for a track with a target, "
                                                "and node tracks, by node. Default: all.");
    only_tracks["items"]["type"] = "string";
    only_tracks["minItems"] = 1;
    registry.add({
        .name = "animation.eval",
        .description = "Returns the values an animation's tracks set at times, as Animator "
                       "sets them, and its node tracks' under nodes: a check without playing it.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity with an Animator: its library and, by "
                                   "default, its animation. Or give path.")},
                {"path", property("string", "A .anim.json file. Or give id.")},
                {"animation", property("string", "The animation's name.")},
                {"times", std::move(times)},
                {"tracks", std::move(only_tracks)},
            },
            {"times"}),
        .handler = animation_eval,
    });
    json::Value seek_time = property("number", "Seconds into the animation.");
    seek_time["minimum"] = 0;
    registry.add({
        .name = "animation.seek",
        .description =
            "Moves an Animator to a time or marker and sets what its tracks set there at once, "
            "players its animation tracks start included; events wait for playback.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"id", id_property("An entity with an Animator.")},
                {"time", std::move(seek_time)},
                {"marker", property("string", "A marker of the animation, instead of time.")},
                {"animation", property("string", "Switch to this animation first.")},
            },
            {"id"}),
        .handler = animation_seek,
    });
    registry.add({
        .name = "animation.tree",
        .description = "Returns an AnimationGraph's parameters (value, default and doc), with id "
                       "also the state its nodes keep and the animations it plays.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"id", id_property("An entity with an AnimationGraph. Or give path.")},
            {"path", property("string", "A .animtree.json file. Or give id.")},
        }),
        .handler = animation_tree,
    });
    json::Value tree_values = property("object", "Values by parameter, as \"speed/blend_amount\" "
                                                 "or \"shot/request\"; null resets one to its "
                                                 "default.");
    tree_values["minProperties"] = 1;
    json::Value motion_velocity =
        property("array", "[x, y, z] meters a second to search for, in the entity's space, in "
                          "place of its velocity.");
    motion_velocity["items"]["type"] = "number";
    motion_velocity["minItems"] = 3;
    motion_velocity["maxItems"] = 3;
    json::Value motion_facing =
        property("array", "[x, y, z]: the way to face, in place of its facing.");
    motion_facing["items"]["type"] = "number";
    motion_facing["minItems"] = 3;
    motion_facing["maxItems"] = 3;
    json::Value motion_count = property("integer", "How many matches. Default 5.");
    motion_count["minimum"] = 1;
    motion_count["maximum"] = 64;
    registry.add({
        .name = "motion_matching.get",
        .description = "Returns the size of a MotionMatcher3D's database, what it plays and the "
                       "frames its search finds nearest, each with its cost and the pose's part "
                       "of it; give velocity or facing to search for another path.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity with a MotionMatcher3D.")},
                {"velocity", std::move(motion_velocity)},
                {"facing", std::move(motion_facing)},
                {"count", std::move(motion_count)},
                {"database", property("boolean", "Also list the database's animations, each "
                                                 "with its length, loop and frames. Default "
                                                 "false.")},
            },
            {"id"}),
        .handler = motion_matching_get,
    });
    registry.add({
        .name = "animation.set_parameters",
        .description = "Sets parameters of an entity's AnimationGraph, checking each against its "
                       "node. Returns those that changed.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", id_property("An entity with an AnimationGraph.")},
                                 {"parameters", std::move(tree_values)}},
                                {"id", "parameters"}),
        .handler = animation_set_parameters,
    });

    // A cell is [column, row]; a rect is [column, row, width, height].
    json::Value coordinate;
    coordinate["type"] = "integer";
    coordinate["minimum"] = canvas::kMinCell;
    coordinate["maximum"] = canvas::kMaxCell;
    json::Value extent;
    extent["type"] = "integer";
    extent["minimum"] = 1;
    extent["maximum"] = kMaxTileCells;
    json::Value cell = property("array", "[column, row]");
    cell["items"] = coordinate;
    cell["minItems"] = 2;
    cell["maxItems"] = 2;
    json::Value tile_cells = property("array", "Cells as [column, row]. Or give rect.");
    tile_cells["items"] = std::move(cell);
    tile_cells["minItems"] = 1;
    tile_cells["maxItems"] = 4096;
    json::Value tile_rect =
        property("array", "[column, row, width, height]: every cell in it. Or give cells.");
    tile_rect["prefixItems"] = json::Array{coordinate, coordinate, extent, extent};
    tile_rect["minItems"] = 4;
    tile_rect["maxItems"] = 4;
    json::Value tile = any_property("A tile by name or as \"source:column,row\", then "
                                    "\":<alternative>\" and \":<turns>\" (h, v, t) if any, as "
                                    "\"crate:1:hv\"; null erases.");
    tile["type"] = json::Array{"string", "null"};
    json::Value terrain = any_property("A terrain name; null erases.");
    terrain["type"] = json::Array{"string", "null"};
    json::Value band_terrain_schema = terrain;
    json::Value band_tile_schema = tile;
    const json::Value layer_id = id_property("An entity with a TileLayer2D.");
    registry.add({
        .name = "tilemap.set",
        .description = "Sets cells of an entity's TileLayer2D to one tile, or erases them. "
                       "Returns how many changed.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", layer_id},
                                 {"cells", tile_cells},
                                 {"rect", tile_rect},
                                 {"tile", std::move(tile)}},
                                {"id", "tile"}),
        .handler = tilemap_set,
    });
    registry.add({
        .name = "tilemap.paint",
        .description = "Paints a terrain on cells of a TileLayer2D, picking tiles for them and "
                       "their neighbors so edges connect. Returns how many cells changed.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", layer_id},
                                 {"cells", tile_cells},
                                 {"rect", tile_rect},
                                 {"terrain", std::move(terrain)}},
                                {"id", "terrain"}),
        .handler = tilemap_paint,
    });
    json::Value below = property("number", "Cells whose noise is under this, 0 to 1, and over "
                                           "the band before's. The last band may leave it out "
                                           "to take the rest.");
    below["minimum"] = 0.0;
    below["maximum"] = 1.0;
    json::Value band;
    band["type"] = "object";
    band["additionalProperties"] = false;
    band["properties"]["below"] = std::move(below);
    band["properties"]["terrain"] = std::move(band_terrain_schema);
    band["properties"]["tile"] = std::move(band_tile_schema);
    json::Value bands = property("array", "Bands from low noise to high, each a terrain to "
                                          "paint or a tile to set.");
    bands["items"] = std::move(band);
    bands["minItems"] = 1;
    bands["maxItems"] = 16;
    json::Value generate_rect = tile_rect;
    generate_rect["description"] = "[column, row, width, height]: the cells to fill.";
    registry.add({
        .name = "tilemap.generate",
        .description = "Fills cells of a TileLayer2D from noise, as terrains painted by "
                       "thresholds: each cell takes the band its noise falls in, sampled a cell "
                       "apart. Returns how many cells changed and each band's count.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"id", layer_id},
             {"rect", std::move(generate_rect)},
             {"noise", noise_source_property("A noise texture's .texture.json file, "
                                             "normalized and inverted as it says, or "
                                             "FastNoiseLite settings, normalized over the "
                                             "rect.")},
             {"bands", std::move(bands)}},
            {"id", "rect", "noise", "bands"}),
        .handler = tilemap_generate,
    });
    tile_rect["description"] = "[column, row, width, height]: only these cells. Default: all.";
    json::Value data_cells = tile_cells;
    data_cells["description"] =
        "Cells as [column, row]: returns each one's tile and custom data instead of rows.";
    data_cells["maxItems"] = 1024;
    registry.add({
        .name = "tilemap.get",
        .description = "Returns a TileLayer2D's cells as rows of legend keys from an origin, "
                       "with \".\" for an empty cell, or given cells' tiles and custom data.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"id", layer_id}, {"rect", std::move(tile_rect)}, {"cells", std::move(data_cells)}},
            {"id"}),
        .handler = tilemap_get,
    });
    json::Value convert_cells = tile_cells;
    convert_cells["description"] = "Cells as [column, row]: returns the points at their centers.";
    convert_cells["maxItems"] = 1024;
    json::Value layer_point = property("array", "[x, y]");
    layer_point["items"]["type"] = "number";
    layer_point["minItems"] = 2;
    layer_point["maxItems"] = 2;
    json::Value layer_points =
        property("array", "Points as [x, y]: returns the cells they are in.");
    layer_points["items"] = std::move(layer_point);
    layer_points["minItems"] = 1;
    layer_points["maxItems"] = 1024;
    registry.add({
        .name = "tilemap.convert",
        .description = "Turns a TileLayer2D's cells into the points at their centers, or points "
                       "into the cells they are in, through the layer's transform. Points are in "
                       "the canvas it draws in.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"id", layer_id},
                                 {"cells", std::move(convert_cells)},
                                 {"points", std::move(layer_points)}},
                                {"id"}),
        .handler = tilemap_convert,
    });

    json::Value sample_point = property("array", "[x, y]");
    sample_point["items"]["type"] = "number";
    sample_point["minItems"] = 2;
    sample_point["maxItems"] = 2;
    json::Value sample_points = property("array", "Points as [x, y]. Or give id.");
    sample_points["items"] = std::move(sample_point);
    sample_points["minItems"] = 1;
    sample_points["maxItems"] = 256;
    registry.add({
        .name = "light.sample",
        .description = "Returns how lit points are, as the GPU shades a white pixel there: the "
                       "color and each light reaching it, with its shadow. A check without a "
                       "screenshot.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"points", std::move(sample_points)},
            {"id", id_property("An entity with a Transform2D: sample at its position in its "
                               "canvas, with its Sprite2D or TileLayer2D's light mask and z "
                               "index. Or give points.")},
            {"light_mask", integer_property("The draw's light mask: lights whose "
                                            "range_item_cull_mask shares a bit reach it.",
                                            0, kMaxLightMask, 1)},
            {"z_index", integer_property("The draw's z index, for the lights' z ranges.",
                                         kMinZIndex, kMaxZIndex, 0)},
        }),
        .handler = light_sample,
    });

    json::Value capture_point = property("array", "[x, y]");
    capture_point["items"]["type"] = "number";
    capture_point["minItems"] = 2;
    capture_point["maxItems"] = 2;
    json::Value capture_points =
        property("array", "Window pixels as [x, y] to return the colors of.");
    capture_points["items"] = std::move(capture_point);
    capture_points["minItems"] = 1;
    capture_points["maxItems"] = 256;
    json::Value capture_region =
        property("array", "Only this part of the window: [x, y, width, height] in pixels.");
    capture_region["items"]["type"] = "number";
    capture_region["minItems"] = 4;
    capture_region["maxItems"] = 4;
    json::Value capture_scale =
        property("number", "Image pixels per window pixel, e.g. 0.5 for half size. Default: 1.");
    capture_scale["minimum"] = kMinCaptureScale;
    capture_scale["maximum"] = kMaxCaptureScale;
    json::Value capture_time =
        property("number", "Seconds of game time materials and animated tiles read. Default: the "
                           "tick's.");
    capture_time["minimum"] = 0;
    json::Value capture_frames =
        property("integer", "Draw the frame this many times and return the last, for temporal "
                            "antialiasing, which builds up over frames. Default 1.");
    capture_frames["minimum"] = 1;
    capture_frames["maximum"] = 120;
    json::Value capture_paths = params_schema({
        {"samples", integer_property("Paths per pixel.", 1, render::kMaxPathSamples, 16)},
        {"bounces", integer_property("0 is direct light only.", 0, render::kMaxPathBounces, 4)},
    });
    capture_paths["description"] =
        "Path trace the 3D world as a reference still; repeat captures add samples.";
    registry.add({
        .name = "frame.capture",
        .description = "Draws the frame the window shows now, on the CPU, the same on every "
                       "machine. Returns its size and what it drew; \"image\" returns it as a "
                       "PNG to look at, \"path\" saves one (needs the filesystem capability) and "
                       "\"points\" returns the colors of pixels.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"collisions", property("boolean", "Draw collision shapes over the world.")},
            {"frames", std::move(capture_frames)},
            {"image", property("boolean", "Return the PNG, base64, as \"png\".")},
            {"path_trace", std::move(capture_paths)},
            {"path", property("string", "A .png file to write.")},
            {"points", std::move(capture_points)},
            {"region", std::move(capture_region)},
            {"scale", std::move(capture_scale)},
            {"time", std::move(capture_time)},
            {"xr_view",
             property("integer", "Draw what this view of the XR headset sees (0 the left eye, "
                                 "1 the right), at its render target size.")},
        }),
        .handler = frame_capture,
    });

    json::Value summary_region =
        property("array", "Only this part of the window: [x, y, width, height] in pixels.");
    summary_region["items"]["type"] = "number";
    summary_region["minItems"] = 4;
    summary_region["maxItems"] = 4;
    json::Value summary_map = property(
        "array", "Add a text picture of the frame (or region), [columns, rows]: each cell is the "
                 "legend key of what shows at its center, \".\" for nothing.");
    summary_map["items"]["type"] = "integer";
    summary_map["items"]["minimum"] = 1;
    summary_map["items"]["maximum"] = kMaxMapCells;
    summary_map["minItems"] = 2;
    summary_map["maxItems"] = 2;
    registry.add({
        .name = "frame.summary",
        .description = "Says what the window shows now, as data instead of an image: each sprite, "
                       "tile map layer, particle emitter, control and open popup menu that "
                       "shows, in drawing order, with its rect in window pixels, its text, and "
                       "how much of it shows "
                       "when not all; what is covered, offscreen, transparent or clipped away; "
                       "what can't draw; and the camera with the world rect it shows. contrast "
                       "adds how much each stands out from what is around it.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"contrast",
             property("boolean", "Add each one's contrast with what is around its edge, 1 to "
                                 "21, and list those under 1.5 as hard_to_see. Draws the frame, "
                                 "so costs more.")},
            {"ids", names_property("Only these entities. Default: all.")},
            {"limit", integer_property("At most this many entries in each list. Default: 100.", 1,
                                       1000, kDefaultSummaryLimit)},
            {"map", std::move(summary_map)},
            {"region", std::move(summary_region)},
        }),
        .handler = frame_summary,
    });

    json::Value convert_point = property("array", "[x, y]");
    convert_point["items"]["type"] = "number";
    convert_point["minItems"] = 2;
    convert_point["maxItems"] = 2;
    json::Value convert_points = property("array", "Points as [x, y].");
    convert_points["items"] = std::move(convert_point);
    convert_points["minItems"] = 1;
    convert_points["maxItems"] = 256;
    json::Value convert_to = property("string", "\"world\": from window pixels into the canvas; "
                                                "\"screen\": from the canvas into window pixels.");
    convert_to["enum"] = json::Array{"world", "screen"};
    registry.add({
        .name = "canvas.convert",
        .description =
            "Turns window pixels into the world through the current camera, or back. With id, uses "
            "the canvas that entity draws in (its ScreenLayer's, if any, named as layer).",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"points", std::move(convert_points)},
                                 {"to", std::move(convert_to)},
                                 {"id", id_property("Use the canvas this entity draws in.")}},
                                {"points", "to"}),
        .handler = canvas_convert,
    });

    json::Value physics_point = property("array", "[x, y], or [x, y, z] in 3D");
    physics_point["items"]["type"] = "number";
    physics_point["minItems"] = 2;
    physics_point["maxItems"] = 3;
    const auto with_filter = [&](json::Object properties) {
        properties["collision_mask"] =
            integer_property("Layers to look in, as bits; default all.", 0, 0xFFFFFFFF, 0xFFFFFFFF);
        properties["exclude"] = names_property("Entity IDs to leave out.");
        json::Value bodies = property("boolean", "Find bodies. Default true.");
        properties["collide_with_bodies"] = std::move(bodies);
        json::Value areas = property("boolean", "Find areas. Default false.");
        properties["collide_with_areas"] = std::move(areas);
        return properties;
    };
    json::Value ray_from = physics_point;
    ray_from["description"] = "Where the ray starts, [x, y], or [x, y, z] in 3D.";
    json::Value ray_to = physics_point;
    ray_to["description"] = "Where it ends.";
    registry.add({
        .name = "physics.raycast",
        .description = "Returns the first body (or area) a ray from from to to hits: its id, the "
                       "point, the surface normal, how far along and, for a tile map layer or "
                       "BlockMap3D, the cell (and a BlockMap3D's item). hit is null if none.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params =
            params_schema(with_filter({{"from", std::move(ray_from)}, {"to", std::move(ray_to)}}),
                          {"from", "to"}),
        .handler = physics_raycast,
    });
    json::Value overlap_point = physics_point;
    overlap_point["description"] =
        "Find shapes containing this point, [x, y] or [x, y, z]. Or give shape.";
    json::Value overlap_position = physics_point;
    overlap_position["description"] = "Where the shape goes, [x, y] or [x, y, z].";
    json::Value overlap_rotation =
        property("number", "The shape's rotation: radians, or [x, y, z] radians in 3D.");
    overlap_rotation["type"] = json::Array{"number", "array"};
    overlap_rotation["items"]["type"] = "number";
    overlap_rotation["minItems"] = 3;
    overlap_rotation["maxItems"] = 3;
    registry.add({
        .name = "physics.overlap",
        .description = "Returns the IDs of bodies (or areas) whose shapes contain a point or "
                       "overlap a shape placed somewhere, sorted.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(with_filter({
            {"point", std::move(overlap_point)},
            {"shape", property("object", "Collider2D or Collider3D fields, e.g. "
                                         "{\"shape\": \"circle\", \"radius\": 8}. Or give "
                                         "point.")},
            {"position", std::move(overlap_position)},
            {"rotation", std::move(overlap_rotation)},
            {"max_results", integer_property("At most this many IDs.", 1, 256, 32)},
        })),
        .handler = physics_overlap,
    });
    registry.add({
        .name = "physics.contacts",
        .description = "Returns what touches an entity after the last step: bodies touching it "
                       "(for a character, what its last move hit and its floor) and the areas "
                       "it is in; for an area, what is in it.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"id", id_property("A body or area.")}}, {"id"}),
        .handler = physics_contacts,
    });
    json::Value soft_at = property("array", "Mesh vertex indices whose places to return.");
    soft_at["items"]["type"] = "integer";
    soft_at["items"]["minimum"] = 0;
    soft_at["maxItems"] = 256;
    registry.add({
        .name = "physics.soft_body",
        .description = "Returns a SoftBody3D's, Cloth3D's or Cloth2D's points after the last "
                       "step: how many, whether it sleeps, their bounds [x, y, z, w, h, d] (2D: "
                       "[x, y, w, h]) and, with at, the places of the points asked for.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"id", id_property("A soft body.")}, {"at", std::move(soft_at)}},
                                {"id"}),
        .handler = physics_soft_body,
    });
    registry.add({
        .name = "streaming.state",
        .description = "Lists the StreamedScene3Ds: each one's scene, whether it is loaded and the "
                       "meters from the nearest StreamingSource3D to its box (null with none), "
                       "and how many sources are enabled.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = streaming_state,
    });
    json::Value wind_points =
        property("array", "Places in the world, each [x, y, z], or [x, y] in a 2D world.");
    wind_points["items"]["type"] = "array";
    wind_points["items"]["items"]["type"] = "number";
    wind_points["items"]["minItems"] = 2;
    wind_points["items"]["maxItems"] = 3;
    wind_points["minItems"] = 1;
    wind_points["maxItems"] = 256;
    json::Value wind_time = property("number", "Seconds on the wind clock. Default: now.");
    wind_time["minimum"] = 0;
    registry.add({
        .name = "wind.sample",
        .description = "Returns the wind WindSource3Ds blow at [x, y, z] points (meters per "
                       "second), or WindSource2Ds at [x, y] points (pixels per second), gusts "
                       "and turbulence included, and how many sources are enabled.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"points", std::move(wind_points)}, {"time", std::move(wind_time)}}, {"points"}),
        .handler = wind_sample,
    });
    json::Value break_push = property("number", "Meters per second each piece flies away from "
                                                "from, on top of the body's own velocity.");
    break_push["minimum"] = 0;
    break_push["maximum"] = 1000;
    json::Value break_from = property("array", "[x, y, z] (2D: [x, y]) in the world the pieces "
                                               "fly away from. Default: the body's center.");
    break_from["items"]["type"] = "number";
    break_from["minItems"] = 2;
    break_from["maxItems"] = 3;
    registry.add({
        .name = "physics.break",
        .description = "Breaks a Destructible3D or Destructible2D now: a rigid body per piece "
                       "takes its place. Returns the pieces' IDs.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", id_property("A Destructible3D or Destructible2D.")},
                                 {"push", std::move(break_push)},
                                 {"from", std::move(break_from)}},
                                {"id"}),
        .handler = physics_break,
    });
    json::Value gravity_ids = names_property("Bodies to ask about.");
    gravity_ids["minItems"] = 1;
    gravity_ids["maxItems"] = 256;
    registry.add({
        .name = "physics.gravity",
        .description = "Returns each body's gravity after the last step ([x, y] in pixels per "
                       "second squared, or [x, y, z] in meters for a 3D body), its damping per "
                       "second and the areas that changed them (space overrides), highest "
                       "priority first.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"ids", std::move(gravity_ids)}}, {"ids"}),
        .handler = physics_gravity,
    });

    json::Value particles_time = property("number", "Run its settings from a fresh start for this "
                                                    "many seconds instead, apart from the world.");
    particles_time["minimum"] = 0;
    particles_time["maximum"] = 3600;
    json::Value particles_tick = property("number", "Seconds per tick for time. Default 1/60.");
    particles_tick["exclusiveMinimum"] = 0;
    particles_tick["maximum"] = 1;
    registry.add({
        .name = "particles.eval",
        .description = "Returns a Emitter2D's, GpuEmitter2D's, Emitter3D's or "
                       "GpuEmitter3D's live "
                       "particles: how many, their bounds [x, y, w, h] in the world ([x, y, z, w, "
                       "h, d] in 3D; and their trails') and, with list, each one. A check without "
                       "a screenshot.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity with a Emitter2D, GpuEmitter2D, "
                                   "Emitter3D or GpuEmitter3D.")},
                {"time", std::move(particles_time)},
                {"tick_seconds", std::move(particles_tick)},
                {"list", property("boolean", "Also return each particle. Default false.")},
                {"max_results", integer_property("Particles to list at most.", 1, 256, 32)},
            },
            {"id"}),
        .handler = particles_eval,
    });

    json::Value viewport = property("array", "[width, height] to lay out in. Default: the "
                                             "project's window size.");
    viewport["items"]["type"] = "number";
    viewport["items"]["exclusiveMinimum"] = 0;
    viewport["minItems"] = 2;
    viewport["maxItems"] = 2;
    registry.add({
        .name = "ui.layout",
        .description = "Returns where controls are on screen, in drawing order: each one's rect "
                       "[x, y, w, h], the lines labels, buttons, progress bars and text fields "
                       "show (rtl when they go right to left) and whether text overflows, each "
                       "button's draw_mode, each slider's and scroll bar's value and ratio, each "
                       "ScrollBox's scroll, scroll_max and scroll_bars, the part a clip "
                       "shows (shown_rect, or clipped), each TextField's and TextArea's caret "
                       "and selection, the control with focus and the one hovered, the popup "
                       "menus open with each item's rect, the tooltip shown, the drag going "
                       "on, and mistakes such as misspelled theme overrides. A check without a "
                       "screenshot.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"ids", names_property("Only these controls. Default: all.")},
            {"viewport", std::move(viewport)},
        }),
        .handler = ui_layout,
    });
    registry.add({
        .name = "ui.theme",
        .description = "Returns the theme items a control uses (colors, constants, fonts, font "
                       "sizes, styles) as \"kind/name\", each with its value and where it "
                       "comes from: \"override\", a .theme.json path or \"default\".",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", property("string", "The control.")},
                {"items", names_property("Only these: kinds such as \"styles\" or items such "
                                         "as \"constants/separation\". Default: all.")},
            },
            {"id"}),
        .handler = ui_theme,
    });
    registry.add({
        .name = "ui.press",
        .description = "Presses a button (Button, CheckBox, ToggleSwitch, Dropdown, "
                       "MenuButton or ImageButton) at the next tick, as a click would: it "
                       "emits pressed, and toggles first if it is a toggle button; an "
                       "Dropdown or MenuButton opens or closes its list. Returns the tick.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"id", property("string", "The button.")}}, {"id"}),
        .handler = ui_press,
    });
    registry.add({
        .name = "ui.popup",
        .description = "Opens a popup menu (a PopupList at its position, or an Dropdown's "
                       "or MenuButton's list below it), closing any other, or closes it. "
                       "Returns the popups open.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", property("string", "The PopupList, Dropdown or MenuButton.")},
                {"open", property("boolean", "False closes it. Default true.")},
            },
            {"id"}),
        .handler = ui_popup,
    });
    json::Value select_index = property("integer", "The item's index.");
    select_index["minimum"] = 0;
    registry.add({
        .name = "ui.select",
        .description = "Picks an item of a PopupList, Dropdown or MenuButton at the next "
                       "tick, as a click on it would, open or not: an Dropdown selects it "
                       "(item_selected), the others emit id_pressed and index_pressed, and the "
                       "popup closes. Give index, item_id or text. Returns the index and tick.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", property("string", "The PopupList, Dropdown or MenuButton.")},
                {"index", std::move(select_index)},
                {"item_id", property("integer", "The item's id (its index if it has none).")},
                {"text", property("string", "The first item with this text.")},
            },
            {"id"}),
        .handler = ui_select,
    });
    json::Value focus_id = property("string", "The control, or null to take focus away.");
    focus_id["type"] = json::Array{"string", "null"};
    registry.add({
        .name = "ui.focus",
        .description = "Gives a control focus, so ui_accept presses it and ui_up, ui_down, "
                       "ui_left, ui_right and Tab move on from it; null takes focus away. "
                       "Returns the control with focus.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"id", std::move(focus_id)}}, {"id"}),
        .handler = ui_focus,
    });
    registry.add({
        .name = "ui.drag",
        .description = "Drags one control onto another at the next tick, as the mouse would "
                       "from the middle of from to the middle of to: from (or a parent) gives "
                       "its DragAndDrop drag_data or a text field's selection, and to (or a "
                       "parent) takes it if a can_drop pattern matches. The tick emits "
                       "drag_begin, drop_data and drag_end. Returns the tick.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"from", property("string", "The control dragged.")},
                {"to", property("string", "The control it is dropped on.")},
            },
            {"from", "to"}),
        .handler = ui_drag,
    });
    registry.add({
        .name = "ui.tooltip",
        .description = "Shows a control's tooltip_text (or its parent's) now, below its middle, "
                       "or hides the tooltip shown with show false. Returns the tooltip shown; "
                       "ui.layout gives its rect.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({
            {"id", property("string", "The control. Needed unless show is false.")},
            {"show", property("boolean", "False hides the tooltip. Default true.")},
        }),
        .handler = ui_tooltip,
    });
    json::Value access_viewport = property("array", "[width, height] to lay out in. Default: "
                                                    "the project's window size.");
    access_viewport["items"]["type"] = "number";
    access_viewport["items"]["exclusiveMinimum"] = 0;
    access_viewport["minItems"] = 2;
    access_viewport["maxItems"] = 2;
    registry.add({
        .name = "ui.accessibility",
        .description = "Returns what a screen reader gets: the controls' tree, each with its role, "
                       "name, value, description, tooltip, checked, range [value, min, max, step], "
                       "rect, flags, focused, actions (besides focus, blur, show_tooltip, "
                       "hide_tooltip and scroll_into_view) and related controls; open menus with "
                       "their items. Also problems such as a focusable control with no name.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"ids", names_property("Only these controls, with what is under them. Default: "
                                   "all.")},
            {"viewport", std::move(access_viewport)},
            {"hidden", property("boolean", "Include hidden controls. Default false.")},
        }),
        .handler = ui_accessibility,
    });
    json::Value access_action = property("string", "The action.");
    access_action["enum"] = json::Array{"click",        "focus",
                                        "blur",         "show_tooltip",
                                        "hide_tooltip", "scroll_into_view",
                                        "increment",    "decrement",
                                        "set_value",    "scroll_up",
                                        "scroll_down",  "scroll_left",
                                        "scroll_right", "set_scroll_offset"};
    json::Value access_item = property("integer", "A menu item's index, for click.");
    access_item["minimum"] = 0;
    json::Value access_value;
    access_value["description"] = "set_value's number or text, set_scroll_offset's [x, y], or "
                                  "\"item\" to scroll an eighth of a page.";
    registry.add({
        .name = "ui.accessibility_action",
        .description =
            "Does what a screen reader asks of a control: click presses a button (or picks an open "
            "menu's item) at the next tick, increment and decrement step a Range, set_value sets a "
            "Range or text field, scroll_* scroll a ScrollBox by a page. Returns the tick.",
        .capabilities = {Run},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"id", property("string", "The control, or the open menu's owner.")},
                {"action", std::move(access_action)},
                {"item", std::move(access_item)},
                {"value", std::move(access_value)},
            },
            {"id", "action"}),
        .handler = ui_accessibility_action,
    });
    json::Value search_flags = property("array", "How it matches. Default: the TextArea's "
                                                 "search_flags.");
    search_flags["items"]["enum"] = json::Array{"match_case", "whole_words", "backwards"};
    json::Value search_from =
        property("array", "[line, column] to search from (columns in characters). Default: the "
                          "caret.");
    search_from["items"]["type"] = "integer";
    search_from["items"]["minimum"] = 0;
    search_from["minItems"] = 2;
    search_from["maxItems"] = 2;
    registry.add({
        .name = "ui.search",
        .description = "Finds text in a TextArea, as its search(): the next place it occurs from "
                       "a position, going round past the end (or, backwards, the start), as "
                       "found [line, column], or null. With all, every place in order (matches) "
                       "and how many (count).",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", property("string", "The TextArea.")},
                {"text", property("string", "What to find. Default: its search_text.")},
                {"flags", std::move(search_flags)},
                {"from", std::move(search_from)},
                {"all", property("boolean", "Every place it occurs. Default false.")},
                {"max_results",
                 integer_property("With all, at most this many matches.", 1, 10000, 100)},
            },
            {"id"}),
        .handler = ui_search,
    });
    json::Value clipboard_text = property("string", "Text to put on the clipboard first.");
    clipboard_text["maxLength"] = 65536;
    registry.add({
        .name = "ui.clipboard",
        .description = "Returns the clipboard LineEdits cut, copy and paste with; text sets it "
                       "first. A game running in a window shares the system's.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"text", std::move(clipboard_text)}}),
        .handler = ui_clipboard,
    });
    json::Value measure_text = property("string", R"(The text; lines break at "\n".)");
    measure_text["maxLength"] = 65536;
    json::Value measure_width = property("number", "The width to wrap to, with autowrap_mode.");
    measure_width["exclusiveMinimum"] = 0;
    json::Value measure_wrap =
        property("string", "Where lines wrap, as Label's autowrap_mode. Default off.");
    measure_wrap["enum"] = json::Array{"off", "arbitrary", "word", "word_smart"};
    json::Value measure_direction =
        property("string", "The base direction; auto takes the first letter's. Default auto.");
    measure_direction["enum"] = json::Array{"auto", "ltr", "rtl"};
    registry.add({
        .name = "text.measure",
        .description = "Returns text's size in a font: [width, height], the line height and "
                       "each line, wrapped to a width if asked; rtl when lines go right to "
                       "left, and how many glyphs the font lacks (missing_glyphs) or came from "
                       "fonts installed on the machine (system_glyphs). Height has no line "
                       "spacing; a Label adds line_spacing (3) between lines.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"text", std::move(measure_text)},
                {"font", property("string", "A .ttf, .otf or .font.json file. Default: the "
                                            "built-in font.")},
                {"font_size",
                 integer_property("Pixels.", 1, text::kMaxFontSize, text::kDefaultFontSize)},
                {"autowrap_mode", std::move(measure_wrap)},
                {"width", std::move(measure_width)},
                {"direction", std::move(measure_direction)},
                {"language", property("string", "BCP 47, such as \"ar\" or \"ja\"; picks "
                                                "fallback fonts and glyphs.")},
            },
            {"text"}),
        .handler = text_measure,
    });

    registry.add({
        .name = "model.inspect",
        .description = "Returns a model's meshes, materials, images, parts and bounds, as a "
                       "Model3D draws them; brief gives only its size, pivot, triangles, "
                       "parts and attachment points.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"id", id_property("An entity whose Model3D draws a model. Or give path.")},
            {"path",
             property("string",
                      "A .gltf, .glb, .obj, .fbx, .blend or .model.json file. Or give id.")},
            {"brief", property("boolean", "Only size, pivot (the origin's place in the bounds, "
                                          "0 to 1 per axis), triangles, materials, parts' "
                                          "centers and sizes, attachment points and animations.")},
        }),
        .handler = model_inspect,
    });
    registry.add({
        .name = "spline_mesh.get",
        .description = "Returns how a SplineMesh3D bends its model along its path: the curve's "
                       "length, the stretch it covers, its copies and each one's length, its "
                       "vertices and triangles and its bounds in the path's space.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"id", id_property("An entity with a SplineMesh3D.")}}, {"id"}),
        .handler = spline_mesh_get,
    });
    registry.add({
        .name = "skeleton.get",
        .description = "Returns the bones of an entity's model (each with its parent) and the "
                       "animations posing them. Bones named get their pose as drawn: position, "
                       "rotation (radians, as Skeleton3D's) and scale in the parent, and "
                       "world_position. A Skeleton2D's: its Bone2Ds (each with its parent) and "
                       "the polygons it bends; bones named get rest, pose and tip in its space.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity whose Model3D draws a model, or a Skeleton2D.")},
                {"bones", names_property("Bones to pose (2D: their IDs). Default: the tree, "
                                         "without poses.")},
            },
            {"id"}),
        .handler = skeleton_get,
    });
    json::Value path_offsets =
        property("array", "Distances along the curve to sample, kept on it.");
    path_offsets["items"]["type"] = "number";
    path_offsets["maxItems"] = 1024;
    json::Value path_ratios = property("array", "Fractions of its length to sample, 0 to 1.");
    path_ratios["items"]["type"] = "number";
    path_ratios["maxItems"] = 1024;
    json::Value path_point = property("array", "Return the curve's nearest point to this, [x, y] "
                                               "or [x, y, z], and its offset.");
    path_point["items"]["type"] = "number";
    path_point["minItems"] = 2;
    path_point["maxItems"] = 3;
    registry.add({
        .name = "path.get",
        .description = "Returns a Spline2D's or Spline3D's curve as baked: length, then for each "
                       "offset or ratio asked for the position and rotation there (3D: euler, "
                       "up vector and tilt), and the nearest point to closest_to. In the "
                       "path's space, or the world's with global.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", id_property("An entity with a Spline2D or Spline3D.")},
                {"offsets", std::move(path_offsets)},
                {"ratios", std::move(path_ratios)},
                {"closest_to", std::move(path_point)},
                {"cubic", property("boolean", "Cubic interpolation between baked points, as "
                                              "PathFollow's cubic_interp. Default false.")},
                {"global", property("boolean", "Positions and rotations in the world's space. "
                                               "Default false.")},
            },
            {"id"}),
        .handler = path_get,
    });
    registry.add({
        .name = "solid.get",
        .description = "Returns the mesh a CSG root makes from the shapes under it: triangles, "
                       "vertices, aabb and volume in its space, surfaces by material, and "
                       "shapes that couldn't be made.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"id", id_property("A CSG root: a CSG shape whose parent "
                                                    "isn't one.")}},
                                {"id"}),
        .handler = solid_get,
    });

    // A grid cell is [x, y, z]; a box is [x, y, z, width, height, depth].
    json::Value grid_coordinate;
    grid_coordinate["type"] = "integer";
    grid_coordinate["minimum"] = scene3d::kMinGridCell;
    grid_coordinate["maximum"] = scene3d::kMaxGridCell;
    json::Value grid_extent;
    grid_extent["type"] = "integer";
    grid_extent["minimum"] = 1;
    grid_extent["maximum"] = kMaxGridCells;
    json::Value grid_cell = property("array", "[x, y, z]");
    grid_cell["items"] = grid_coordinate;
    grid_cell["minItems"] = 3;
    grid_cell["maxItems"] = 3;
    json::Value grid_cells = property("array", "Cells as [x, y, z]. Or give box.");
    grid_cells["items"] = grid_cell;
    grid_cells["minItems"] = 1;
    grid_cells["maxItems"] = 4096;
    json::Value grid_box =
        property("array", "[x, y, z, width, height, depth]: every cell in it. Or give cells.");
    grid_box["prefixItems"] = json::Array{grid_coordinate, grid_coordinate, grid_coordinate,
                                          grid_extent,     grid_extent,     grid_extent};
    grid_box["minItems"] = 6;
    grid_box["maxItems"] = 6;
    json::Value grid_item = any_property("An item of the BlockMap3D's mesh library; null erases.");
    grid_item["type"] = json::Array{"string", "null"};
    json::Value orientation =
        property("integer", "One of the 24 orientations: 0 none; 16, 10 and 22 turn the item 90, "
                            "180 and 270 degrees about y. Default 0.");
    orientation["minimum"] = 0;
    orientation["maximum"] = scene3d::kOrientations - 1;
    const json::Value gridmap_id = id_property("An entity with a BlockMap3D.");
    registry.add({
        .name = "blockmap.set",
        .description = "Sets cells of an entity's BlockMap3D to one item of its mesh library, "
                       "turned by orientation, or erases them. Returns how many changed.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"id", gridmap_id},
                                 {"cells", grid_cells},
                                 {"box", std::move(grid_box)},
                                 {"item", std::move(grid_item)},
                                 {"orientation", std::move(orientation)}},
                                {"id", "item"}),
        .handler = blockmap_set,
    });
    grid_cells["description"] = "Cells as [x, y, z]: returns each one's item and center.";
    grid_cells["maxItems"] = 1024;
    json::Value grid_point = property("array", "[x, y, z]");
    grid_point["items"]["type"] = "number";
    grid_point["minItems"] = 3;
    grid_point["maxItems"] = 3;
    json::Value grid_points =
        property("array", "Points as [x, y, z]: returns the cells they are in and their items.");
    grid_points["items"] = std::move(grid_point);
    grid_points["minItems"] = 1;
    grid_points["maxItems"] = 1024;
    registry.add({
        .name = "blockmap.get",
        .description = "Returns a BlockMap3D's cells as floors of rows of legend keys, its "
                       "library's items and problems; or given cells' items and centers; or the "
                       "cells points are in.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"id", gridmap_id},
                {"cells", std::move(grid_cells)},
                {"points", std::move(grid_points)},
                {"global", property("boolean", "Centers and points in the world's space, not "
                                               "the BlockMap3D's. Default false.")},
            },
            {"id"}),
        .handler = blockmap_get,
    });

    json::Value inject_events = property("array", "Events in order. Mouse and finger positions "
                                                  "are window pixels from the top left.");
    inject_events["minItems"] = 1;
    inject_events["maxItems"] = 256;
    inject_events["items"] = input::event_schema(input::Use::Event);
    registry.add({
        .name = "input.inject",
        .description = "Queues input events (keys, typed text, IME composition, mouse, touches, "
                       "gamepads or actions by name) for the next tick, as if a player sent "
                       "them. A press and release before one step is a tap. Returns how many are "
                       "queued and the tick they apply at.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"events", std::move(inject_events)}}, {"events"}),
        .handler = input_inject,
    });
    registry.add({
        .name = "input.state",
        .description = "Returns what the game sees: actions pressed or just pressed or released "
                       "at the last tick (strength if partial), keys and mouse buttons held, the "
                       "mouse position, fingers down, gamepads (buttons and axes held, name and "
                       "kind, motion sensors, rumble with its seconds left), the input last used "
                       "unless the keyboard, and events queued.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"actions", names_property("Only these actions, pressed or not. Default: the ones "
                                        "pressed or just released, except text editing "
                                        "actions.")}}),
        .handler = input_state,
    });
    registry.add({
        .name = "input.actions",
        .description = "Returns input actions with their deadzone and the events bound to each: "
                       "the built-in ui_* actions and project.json's \"input\". Text editing "
                       "actions (ui_text_*, ui_cut, ui_copy and so on) only when named. With "
                       "prompt, the button label and glyph to show for each.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"names", names_property("Only these actions. Default: all.")},
             {"prompt",
              property("string", "Adds each action's prompt, {label, glyph} or null: for the "
                                 "input the player last used (\"last\"), the keyboard and "
                                 "mouse (\"keyboard\"), or a kind of gamepad (\"ps5\", "
                                 "\"xbox_one\", \"switch_pro\", \"standard\", ...).")}}),
        .handler = input_actions,
    });

    registry.add({
        .name = "audio.state",
        .description = "Returns the buses (volume, peak dB over the last mix step, null if silent, "
                       "flags, send, effects), the speaker mode if not stereo, and each player "
                       "with an ID: stream, bus, voices, position and length in seconds, volume "
                       "after 2D or 3D distance and panning (speakers: center, lfe, rear, side in "
                       "surround), a 3D player's pitch, filter and sends, and a generator's free "
                       "frames and skips or a polyphonic player's streams playing. With "
                       "audio.input_enabled, the microphone input: active, source and last tick's "
                       "peak dB.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"ids", names_property("Only these players. Default: all.")}}),
        .handler = audio_state,
    });
    json::Value capture_seconds = property("number", "How far back, in seconds. Default: 1.");
    capture_seconds["minimum"] = 0;
    capture_seconds["maximum"] = kMaxCaptureSeconds;
    registry.add({
        .name = "audio.capture",
        .description = "Measures what a bus played over the last seconds (up to 10): peak and RMS "
                       "dB, the peak of each slice of that time and, in surround, each speaker's "
                       "RMS dB; null if silent. Hear it with \"path\", a .wav file to write "
                       "(needs the filesystem capability).",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params =
            params_schema({{"bus", id_property("The bus. Default: \"Master\".")},
                           {"seconds", std::move(capture_seconds)},
                           {"slices", integer_property("Equal slices to report the peak of.", 0,
                                                       100, kDefaultCaptureSlices)},
                           {"path", property("string", "A .wav file to write the sound to.")}}),
        .handler = audio_capture,
    });
    json::Value analyze_seconds =
        property("number", "With bus: how far back, in seconds. Default: 10, all that is kept. "
                           "With a sound graph: how long it plays. Default: its length, or 1.");
    analyze_seconds["minimum"] = 0;
    analyze_seconds["maximum"] = kMaxCaptureSeconds;
    json::Value analyze_tempo = property(
        "object", "The tempos to look between and the one to lean toward when a beat could be "
                  "counted at half or twice the speed. Default: 50 to 240, likely 120.");
    for (const auto& [key, fallback, doc] :
         {std::tuple{"min", 50.0, "Slowest bpm."}, std::tuple{"max", 240.0, "Fastest bpm."},
          std::tuple{"likely", 120.0, "The bpm to lean toward."}}) {
        json::Value bpm = property("number", doc);
        bpm["minimum"] = 10;
        bpm["maximum"] = 1000;
        bpm["default"] = fallback;
        analyze_tempo["properties"][key] = std::move(bpm);
    }
    analyze_tempo["additionalProperties"] = false;
    registry.add({
        .name = "audio.analyze",
        .description =
            "Measures a sound so you can judge it without listening: loudness (LUFS, range, "
            "loudest 3 s), true and sample peak, RMS, clipping, silence and gaps, tempo (bpm, "
            "first beat, length in beats), key, each octave band's share of the energy (31.5 Hz "
            "to 16 kHz, in dB) and, for a looping file, how cleanly the loop joins. Takes a sound, "
            "a .audio.json sound (\"path\", looping as its settings say), a sound graph (played "
            "on its own with parameters) or what a bus played.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"path", property("string", "A sound file (.wav, .ogg, .mp3), or a .audio.json file "
                                         "with a \"source\" or a \"graph\".")},
             {"parameters", property("object", "A sound graph's inputs, by name, as a player's "
                                               "parameters set them.")},
             {"bus", id_property("Measure what this bus played instead, as audio.capture.")},
             {"seconds", std::move(analyze_seconds)},
             {"tempo", std::move(analyze_tempo)},
             {"loop", property("boolean", "Measure the loop's join: true for a sound file to "
                                          "loop end to start. Default: as a .audio.json file "
                                          "loops.")}}),
        .handler = audio_analyze,
    });
    json::Value play_from = property("number", "Seconds into the stream. Default: 0.");
    play_from["minimum"] = 0;
    json::Value play_volume = property("number", "With stream: its volume in dB. Default: 0.");
    play_volume["minimum"] = -80;
    play_volume["maximum"] = 24;
    json::Value play_pitch = property("number", "With stream: its pitch scale. Default: 1.");
    play_pitch["minimum"] = 0.01;
    play_pitch["maximum"] = 16;
    registry.add({
        .name = "audio.play",
        .description = "Plays an SoundPlayer, SoundPlayer2D or SoundPlayer3D at the next tick: it "
                       "restarts, or adds a voice up to max_polyphony. With stream, plays that "
                       "sound or .audio.json file on a polyphonic player instead, starting the "
                       "player if needed. Returns the tick it plays at.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {{"id", id_property("The player's entity.")},
             {"from", std::move(play_from)},
             {"stream", property("string", "A sound or .audio.json file to play on the player, "
                                           "whose stream is polyphonic.")},
             {"volume_db", std::move(play_volume)},
             {"pitch_scale", std::move(play_pitch)}},
            {"id"}),
        .handler =
            [](Session& session, const json::Value& params) {
                return audio_play_or_stop(session, params, true);
            },
    });
    registry.add({
        .name = "audio.stop",
        .description = "Stops an SoundPlayer, SoundPlayer2D or SoundPlayer3D at the next tick. "
                       "Returns the tick it stops at.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"id", id_property("The player's entity.")}}, {"id"}),
        .handler =
            [](Session& session, const json::Value& params) {
                return audio_play_or_stop(session, params, false);
            },
    });
    registry.add({
        .name = "audio.input",
        .description = "Plays a sound or .audio.json file into the microphone input from the next "
                       "tick, in place of the microphone, so AudioStreamMicrophone players hear "
                       "it; \"\" goes back to the microphone. Needs audio.input_enabled. Returns "
                       "the tick.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({{"stream", property("string", "The sound or .audio.json file, "
                                                               "or \"\" for the microphone.")}},
                                {"stream"}),
        .handler = audio_input,
    });
    json::Value bus_volume = property("number", "Gain in dB.");
    bus_volume["minimum"] = -80;
    bus_volume["maximum"] = 24;
    registry.add({
        .name = "audio.set_bus",
        .description = "Changes a bus while the game runs: volume, mute, solo, bypass_effects, or "
                       "one effect's enabled. The bus layout file is unchanged. Returns the bus.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {{"bus", id_property("The bus, e.g. \"Master\".")},
             {"volume_db", std::move(bus_volume)},
             {"mute", property("boolean", "Silences it.")},
             {"solo", property("boolean", "Plays only solo buses and what they send to.")},
             {"bypass_effects", property("boolean", "Skips its effects.")},
             {"effect", integer_property("An effect's index on the bus, with enabled.", 0, 15, 0)},
             {"enabled", property("boolean", "Turns that effect on or off.")}},
            {"bus"}),
        .handler = audio_set_bus,
    });
    json::Value spectrum_ranges = property("array", "Frequency ranges as [from_hz, to_hz]. "
                                                    "Default: ten octave bands from 22 Hz, "
                                                    "returned as ranges.");
    spectrum_ranges["items"]["type"] = "array";
    spectrum_ranges["items"]["items"]["type"] = "number";
    spectrum_ranges["items"]["items"]["minimum"] = 0;
    spectrum_ranges["items"]["minItems"] = 2;
    spectrum_ranges["items"]["maxItems"] = 2;
    spectrum_ranges["minItems"] = 1;
    spectrum_ranges["maxItems"] = 64;
    json::Value spectrum_mode = property("string", "\"max\" (default): each range's strongest "
                                                   "frequency; \"average\": their mean.");
    spectrum_mode["enum"] = json::Array{"max", "average"};
    registry.add({
        .name = "audio.spectrum",
        .description = "Measures frequencies a bus's spectrum_analyzer effect heard in its newest "
                       "window: dB per range (the louder channel), null below -100 dB.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"bus", id_property("The bus. Default: \"Master\".")},
             {"effect", integer_property("The effect's index. Default: the bus's first "
                                         "spectrum_analyzer.",
                                         0, 15, 0)},
             {"ranges", std::move(spectrum_ranges)},
             {"mode", std::move(spectrum_mode)}}),
        .handler = audio_spectrum,
    });
    registry.add({
        .name = "audio.record",
        .description = "Starts or stops a bus's record effect at the next tick; starting drops the "
                       "last recording. \"path\" writes the recording as a .wav file (needs the "
                       "filesystem capability). Returns recording and seconds recorded.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(
            {{"bus", id_property("The bus. Default: \"Master\".")},
             {"effect",
              integer_property("The effect's index. Default: the bus's first record.", 0, 15, 0)},
             {"recording", property("boolean", "true starts a new recording, false stops. "
                                               "Default: unchanged.")},
             {"path", property("string", "A .wav file to write the recording to.")}}),
        .handler = audio_record,
    });

    json::Value set_components =
        components_property("Fields to set, keyed by component type, e.g. {\"Transform2D\": "
                            "{\"rotation\": 1.57}}. Fields left out are unchanged; missing "
                            "components are added.");
    set_components["minProperties"] = 1;
    json::Array kind_names;
    for (const storyboard::Kind& each : storyboard::kinds()) {
        kind_names.emplace_back(each.name);
    }
    json::Value story_kind = property("string", "Only entries of this kind.");
    story_kind["enum"] = std::move(kind_names);
    registry.add({
        .name = "storyboard.query",
        .description = "Finds storyboard entries: the game's style, world, story, design, names, "
                       "decisions and open work. Returns IDs, versions, names and summaries; "
                       "full: true returns every field.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"ids", names_property("Only these entries, e.g. [\"character/mira\"].")},
            {"kind", std::move(story_kind)},
            {"text", property("string", "Only entries with this text in a field, ignoring "
                                        "case.")},
            {"linked", property("string", "Only entries whose links name this project path, "
                                          "or whose refs name this entry ID.")},
            {"full", property("boolean", "Return every field, not only name and summary.")},
        }),
        .handler = storyboard_query,
    });

    registry.add({
        .name = "storyboard.brief",
        .description = "Call before a task: the storyboard facts it needs. Give the scenes, "
                       "entities, files or entry IDs it touches; returns linked entries, global "
                       "rules, open tasks and decisions about them, and with since, what changed.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"scenes", names_property("Scene files, e.g. [\"scenes/main.scene.json\"]; their "
                                      "entities' StoryRef entries count too.")},
            {"entities", names_property("Entity IDs in the open scene.")},
            {"files", names_property("Other project files: assets, prefabs, source.")},
            {"ids", names_property("Storyboard entry IDs.")},
            {"since", integer_property("Also list entries changed after this journal seq "
                                       "(from an earlier result).",
                                       0, std::numeric_limits<std::int32_t>::max(), 0)},
        }),
        .handler = storyboard_brief,
    });

    registry.add({
        .name = "storyboard.check",
        .description = "Call after a task: checks storyboard files, references, glossary words "
                       "to avoid, StoryRef IDs in scenes and prefabs, and textures against "
                       "palettes and budgets; missing link targets, and scenes and beats with "
                       "no cue once there are cues, are warnings.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = storyboard_check,
    });

    json::Value story_version;
    story_version["description"] = "The version storyboard.query returned, or null to create "
                                   "the entry. A stale version is refused.";
    story_version["type"] = json::Array{"string", "null"};
    json::Value story_edit = params_schema(
        {
            {"id", property("string", "Entry ID: a kind and a lowercase name, e.g. "
                                      "\"character/mira\".")},
            {"version", std::move(story_version)},
            {"set", property("object", "Fields to set; null removes a field.")},
            {"remove", property("boolean", "Remove the entry.")},
        },
        {"id", "version"});
    json::Value story_edits = property("array", "Edits, applied together or not at all.");
    story_edits["items"] = std::move(story_edit);
    story_edits["minItems"] = 1;
    story_edits["maxItems"] = 1000;
    registry.add({
        .name = "storyboard.edit",
        .description = "Creates, changes or removes storyboard entries in one undoable step, and "
                       "records it in the journal. Each edit names the version it read.",
        .capabilities = {Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"edits", std::move(story_edits)},
                {"why", property("string", "Why, for the journal.")},
                {"by", property("string", "Who, for the journal; defaults to the MCP client's "
                                          "name.")},
            },
            {"edits"}),
        .handler = storyboard_edit,
    });

    registry.add({
        .name = "component.set",
        .description = "Sets component fields on an entity, adding components it lacks. "
                       "Returns only the fields whose values changed.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"id", id_property("Entity ID.")},
                {"components", std::move(set_components)},
            },
            {"id", "components"}),
        .handler = component_set,
    });

    json::Value remove_names = names_property("Component types to remove.");
    remove_names["minItems"] = 1;
    registry.add({
        .name = "component.remove",
        .description = "Removes components from an entity. Returns the ones it had.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"id", id_property("Entity ID.")},
                {"components", std::move(remove_names)},
            },
            {"id", "components"}),
        .handler = component_remove,
    });

    registry.add({
        .name = "world.query",
        .description = "Finds entities by the components they have and their field values, "
                       "e.g. every Transform2D with position.y > 100. Returns IDs unless "
                       "include asks for components, plus the total count.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(detail::selection_properties()),
        .handler = world_query,
    });

    json::Value tick_seconds = property("number", "Seconds per tick.");
    tick_seconds["exclusiveMinimum"] = 0;
    tick_seconds["maximum"] = 1;
    tick_seconds["default"] = kDefaultTickSeconds;
    registry.add({
        .name = "step",
        .description = "Advances the simulation by running every system once per tick, and "
                       "lists the music clips that started. Undo reverts the entities to how "
                       "they were before.",
        .capabilities = {Run},
        .effect = Effect::Edit,
        .params = params_schema({
            {"ticks", integer_property("Ticks to run.", 1, 100000, 1)},
            {"tick_seconds", std::move(tick_seconds)},
        }),
        .handler = step,
    });

    json::Value until_seconds = property("number", "Seconds per tick.");
    until_seconds["exclusiveMinimum"] = 0;
    until_seconds["maximum"] = 1;
    until_seconds["default"] = kDefaultTickSeconds;
    json::Value until = property("string", "Stop when any entity matches, or when none does.");
    until["enum"] = json::Array{"any", "none"};
    until["default"] = "any";
    json::Object until_params = detail::selection_properties();
    until_params.emplace("until", std::move(until));
    until_params.emplace("ticks",
                         integer_property("Most ticks to run.", 1, 100000, kDefaultUntilTicks));
    until_params.emplace("tick_seconds", std::move(until_seconds));
    registry.add({
        .name = "run.until",
        .description = "Steps the simulation until an entity matches with/without/where (e.g. "
                       "the player's position.y > 600), or none does, or ticks run out. Returns "
                       "whether it matched, the tick, the matching entities and the music clips "
                       "that started.",
        .capabilities = {Run},
        .effect = Effect::Edit,
        .params = params_schema(std::move(until_params)),
        .handler = run_until,
    });

    registry.add({
        .name = "undo",
        .description = "Reverts the last change to the scene.",
        .capabilities = {Edit},
        .effect = Effect::History,
        .params = params_schema(),
        .handler = [](Session& session, const json::Value& /*params*/) { return session.undo(); },
    });

    registry.add({
        .name = "redo",
        .description = "Reapplies the last change that undo reverted.",
        .capabilities = {Edit},
        .effect = Effect::History,
        .params = params_schema(),
        .handler = [](Session& session, const json::Value& /*params*/) { return session.redo(); },
    });

    registry.add({
        .name = "history.get",
        .description = "Lists the changes undo and redo would revert or reapply, by command "
                       "name. The last undo entry and the first redo entry are next.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = history_get,
    });

    registry.add({
        .name = "world.snapshot",
        .description = "Saves a copy of every entity under a name, to compare against with "
                       "world.diff or go back to with world.restore. A name in use is replaced.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"name", id_property("Snapshot name; \"default\" if left out.")}}),
        .handler = world_snapshot,
    });

    registry.add({
        .name = "world.diff",
        .description = "Lists the entities added, removed or changed since a snapshot, by ID, with "
                       "the new values of changed fields. A removed component is null.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"from", id_property("Snapshot to compare from; \"default\" if left out.")},
            {"to", id_property("Snapshot to compare to. The world as it is now if left out.")},
        }),
        .handler = world_diff,
    });

    registry.add({
        .name = "world.restore",
        .description = "Puts every entity back as it was in a snapshot. Undo reverts it.",
        .capabilities = {Edit},
        .effect = Effect::Edit,
        .params = params_schema({{"name", id_property("Snapshot name; \"default\" if left out.")}}),
        .handler = world_restore,
    });

    registry.add({
        .name = "batch",
        .description = "Runs several commands in one call. If any fails, none of their changes "
                       "to the scene are kept and the error names the failing command. One "
                       "undo reverts the whole batch.",
        .capabilities = {},
        .effect = Effect::Compound,
        .params = batch_schema(),
        .handler = batch,
    });

    registry.add({
        .name = "events.subscribe",
        .description = "Starts queueing world events for events.read: entities created or "
                       "destroyed, each change to the world with what changed, and events the "
                       "game emits.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"kinds", names_property("Only these kinds: \"entity.created\", "
                                     "\"entity.destroyed\", \"command\" (a change to the "
                                     "world) or the game's own. All if left out.")},
            {"ids", names_property("Only events about these entity IDs.")},
        }),
        .handler = events_subscribe,
    });

    registry.add({
        .name = "events.read",
        .description = "Returns and removes a subscription's queued events, oldest first.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"subscription", property("string", "Name from events.subscribe.")},
                {"limit", integer_property("Most events to return.", 1, 1000, kDefaultEventLimit)},
            },
            {"subscription"}),
        .handler = events_read,
    });

    registry.add({
        .name = "events.unsubscribe",
        .description = "Stops a subscription and drops its queued events.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params =
            params_schema({{"subscription", property("string", "Name from events.subscribe.")}},
                          {"subscription"}),
        .handler = events_unsubscribe,
    });

    json::Value level = property("string", "Only lines at this level or above.");
    level["enum"] = json::Array{"debug", "info", "warn", "error"};
    registry.add({
        .name = "log.tail",
        .description = "Returns the most recent engine log lines as JSON objects, oldest first.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({
            {"lines", integer_property("How many lines.", 1, 1000, kDefaultLogLines)},
            {"level", std::move(level)},
        }),
        .handler = log_tail,
    });

    register_perf_commands(registry);
    register_replay_commands(registry);
    register_test_commands(registry);
    register_playtest_commands(registry);
    register_project_map(registry);
    register_navigation_commands(registry);
    register_code_commands(registry);
    register_npc_commands(registry);
    register_ragdoll_commands(registry);
    detail::register_skeleton2d_commands(registry);
    register_character_commands(registry);
    register_face_commands(registry);
    register_creature_commands(registry);
    register_vehicle_commands(registry);
    register_physics_debug_commands(registry);
    register_lighting_commands(registry);
    register_style_commands(registry);
    register_place_commands(registry);
    register_terrain_commands(registry);
    register_procedural_commands(registry);
    register_texture_tools(registry);
    register_mesh_map_commands(registry);
    register_paint_commands(registry);
    register_scatter_commands(registry);
    register_pcg_commands(registry);
    register_hair_commands(registry);
    register_damage_commands(registry);
    register_vfx_commands(registry);
    register_fluid_commands(registry);
    register_grains_commands(registry);
    register_water_commands(registry);
    register_lightmap_commands(registry);
    register_model_cleanup_commands(registry);
    register_services_commands(registry);
    register_save_commands(registry);
    register_crash_commands(registry);
    register_aseprite_commands(registry);
    register_hlod_commands(registry);
    register_subtitle_commands(registry);
    register_l10n_commands(registry);
    register_net_commands(registry);
    register_xr_commands(registry);
    register_face_capture_commands(registry);
    work::register_work_commands(registry);
}

void register_run_commands(Registry& registry) {
    using enum Capability;
    registry.add({
        .name = "play",
        .description = "Starts the game ticking in real time, running every system each tick.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = [](Session& session,
                      const json::Value& /*params*/) { return run_state(session, true); },
    });
    registry.add({
        .name = "pause",
        .description = "Stops the game ticking, so the world holds still while you inspect or "
                       "edit it. step still advances it.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema(),
        .handler = [](Session& session,
                      const json::Value& /*params*/) { return run_state(session, false); },
    });
}

Reply open_or_new_scene(Session& session, std::string_view path) {
    json::Value params;
    params["path"] = path;
    const auto file = session.resolve_path(path);
    const bool found = file && platform::exists(file.value());
    return session.call(found ? "scene.open" : "scene.new", params);
}

} // namespace slash::command
