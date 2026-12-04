#include "slash/command/hlod.hpp"

#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/hlod.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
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

Reply unknown_entity(const world::World& world, std::string_view id, std::string_view path) {
    std::string message = "no entity has the id " + quoted(id);
    if (const std::string_view hint = closest_match(id, world.ids()); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return param_error(code::kNotFound, path, message);
}

// Whether an entity draws a model file the stand-in can merge.
bool draws_model(const entt::registry& ecs, entt::entity entity) {
    const auto* model = ecs.try_get<const world::Model3D>(entity);
    return model != nullptr && !model->mesh.empty() && scene3d::is_model_path(model->mesh);
}

// The stand-in's file beside the scene, named after it and the stand-in.
std::string default_file(const Session& session, std::string_view id) {
    std::string_view scene = session.scene_path();
    if (scene.ends_with(".scene.json")) {
        scene.remove_suffix(std::string_view(".scene.json").size());
        return std::string(scene) + "." + std::string(id) + ".glb";
    }
    return std::string(id) + ".glb";
}

Reply hlod_build(Session& session, const json::Value& params) {
    world::World& world = session.world();
    entt::registry& ecs = world.ecs();
    const json::Value* ids = params.find("ids");
    const json::Value* root = params.find("root");
    if ((ids == nullptr) == (root == nullptr)) {
        return param_error(code::kInvalidParams, "", "give the models as ids or as a root");
    }

    // The entities to merge.
    std::vector<entt::entity> sources;
    std::string root_id;
    if (root != nullptr) {
        root_id = root->as_string();
        const entt::entity top = world.find(root_id);
        if (top == entt::null) {
            return unknown_entity(world, root_id, "/root");
        }
        // The root and everything under it, in tree order.
        const world::Tree3D tree(world);
        for (const entt::entity entity : tree.order()) {
            entt::entity above = entity;
            while (above != entt::null && above != top) {
                above = tree.parent(above);
            }
            if (above == top && draws_model(ecs, entity)) {
                sources.push_back(entity);
            }
        }
        if (sources.empty()) {
            return param_error(code::kInvalidParams, "/root",
                               quoted(root_id) + " has no Model3D drawing a model file under it");
        }
    } else {
        const json::Array& listed = ids->as_array();
        for (std::size_t i = 0; i < listed.size(); ++i) {
            const std::string pointer = "/ids/" + std::to_string(i);
            const std::string& id = listed[i].as_string();
            const entt::entity entity = world.find(id);
            if (entity == entt::null) {
                return unknown_entity(world, id, pointer);
            }
            if (!draws_model(ecs, entity)) {
                return param_error(code::kInvalidParams, pointer,
                                   quoted(id) + " has no Model3D drawing a model file");
            }
            if (std::ranges::find(sources, entity) == sources.end()) {
                sources.push_back(entity);
            }
        }
    }

    const json::Value* id_param = params.find("id");
    std::string id = root_id.empty() ? std::string("hlod") : root_id + "_hlod";
    if (id_param != nullptr) {
        id = id_param->as_string();
    }
    entt::entity hlod_entity = world.find(id);
    if (hlod_entity != entt::null && std::ranges::find(sources, hlod_entity) != sources.end()) {
        return param_error(code::kInvalidParams, "/id",
                           quoted(id) + " is one of the models it would stand in for");
    }
    const json::Value* file_param = params.find("file");
    const std::string file =
        file_param != nullptr ? file_param->as_string() : default_file(session, id);
    if (!file.ends_with(".glb")) {
        return param_error(code::kInvalidParams, file_param != nullptr ? "/file" : "/id",
                           quoted(file) + " isn't a .glb file, which a stand-in is written as");
    }
    if (auto full = session.resolve_path(file); !full) {
        return param_error(code::kInvalidParams, "/file", full.error().message);
    }
    const json::Value* detail_param = params.find("detail");
    const auto detail =
        static_cast<float>(detail_param != nullptr ? detail_param->as_double() : 0.25);

    // Each source's model, where its entity is in the world.
    const world::Tree3D tree(world);
    std::vector<scene3d::HlodSource> merged;
    json::Array source_ids;
    for (const entt::entity entity : sources) {
        const std::string& mesh = ecs.get<const world::Model3D>(entity).mesh;
        auto loaded = session.assets().load<scene3d::Model>(mesh);
        if (!loaded) {
            return Reply::failure(code::kInvalidArgument,
                                  quoted(world.id_of(entity)) +
                                      "'s model: " + loaded.error().message);
        }
        merged.push_back({.model = loaded.value().share(), .place = tree.global(entity)});
        source_ids.emplace_back(std::string(world.id_of(entity)));
    }
    auto built = scene3d::build_hlod(merged, detail);
    if (!built) {
        return Reply::failure(built.error());
    }
    scene3d::Hlod& hlod = built.value();
    // Where the stand-in takes over: by default four times the group's radius, in whole meters,
    // so it is small on screen by then.
    const Vec3 size = hlod.bounds.max - hlod.bounds.min;
    const double radius =
        0.5 * std::sqrt((size.x * size.x) + (size.y * size.y) + (size.z * size.z));
    const json::Value* distance_param = params.find("distance");
    const auto distance =
        static_cast<float>(distance_param != nullptr ? distance_param->as_double()
                                                     : std::max(1.0, std::ceil(4.0 * radius)));

    const auto read = [&session](std::string_view path) -> Result<std::string> {
        auto bytes = session.read_project_file(path);
        if (!bytes) {
            return bytes.error();
        }
        if (!bytes.value()) {
            return make_error(ErrorCode::NotFound, quoted(path) + " doesn't exist");
        }
        return std::move(*bytes.value());
    };
    auto glb = scene3d::write_glb(hlod.model, file, read);
    if (!glb) {
        return Reply::failure(glb.error());
    }
    auto before = session.read_project_file(file);
    if (!before) {
        return Reply::failure(before.error());
    }

    // The stand-in, placed in the world at the group's middle and drawn from distance on.
    if (hlod_entity == entt::null) {
        auto made = world.create(id);
        if (!made) {
            return param_error(code::kInvalidParams, "/id", made.error().message);
        }
        hlod_entity = made.value();
    }
    auto& transform = ecs.get_or_emplace<world::Transform3D>(hlod_entity);
    transform.position = hlod.center;
    transform.rotation = {};
    transform.scale = {1.0F, 1.0F, 1.0F};
    transform.top_level = tree.parent(hlod_entity) != entt::null;
    ecs.get_or_emplace<world::Model3D>(hlod_entity).mesh = file;
    auto& range = ecs.get_or_emplace<world::VisibilityRange3D>(hlod_entity);
    range.begin = distance;
    range.parent = entt::null;
    // The sources, each drawn only while the stand-in isn't.
    for (const entt::entity entity : sources) {
        ecs.get_or_emplace<world::VisibilityRange3D>(entity).parent = hlod_entity;
    }

    json::Value result;
    result["id"] = id;
    result["file"] = file;
    result["sources"] = std::move(source_ids);
    result["source_triangles"] = hlod.source_triangles;
    result["triangles"] = hlod.triangles;
    result["materials"] = hlod.model.meshes.front().surfaces.size();
    result["distance"] = distance;
    if (before.value() != glb.value()) {
        if (auto staged = session.stage_file(file, glb.value()); !staged) {
            return Reply::failure(staged.error());
        }
        session.add_undo_file(file, std::move(before).value(), std::move(glb).value());
    }
    return Reply::success(std::move(result));
}

} // namespace

void register_hlod_commands(Registry& registry) {
    using enum Capability;
    json::Value ids = property("array", "The entities whose Model3D models it merges.");
    ids["items"] = property("string", "An entity id.");
    ids["minItems"] = 1;
    json::Value root = property("string", "An entity: it merges the Model3D models of it and "
                                          "every entity under it. Give ids or root.");
    root["minLength"] = 1;
    json::Value id = property("string", "The stand-in's entity, made if it doesn't exist. "
                                        "Default: root + \"_hlod\", else \"hlod\".");
    id["minLength"] = 1;
    json::Value file = property("string", "The .glb file to write, project path. Default: beside "
                                          "the scene, named after it and the stand-in.");
    file["minLength"] = 1;
    json::Value distance =
        property("number", "The camera's distance from the stand-in at which it takes over. "
                           "Default: four times the group's radius, in whole meters.");
    distance["exclusiveMinimum"] = 0;
    json::Value detail =
        property("number", "The share of each surface's triangles the stand-in keeps at most, "
                           "picking its LODs: 1 keeps them all, 0 the coarsest. Default 0.25.");
    detail["minimum"] = 0;
    detail["maximum"] = 1;
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = json::Object{{"ids", std::move(ids)},
                                        {"root", std::move(root)},
                                        {"id", std::move(id)},
                                        {"file", std::move(file)},
                                        {"distance", std::move(distance)},
                                        {"detail", std::move(detail)}};
    registry.add({
        .name = "hlod.build",
        .description =
            "Merges a group's models into one coarse stand-in (a hierarchical LOD): each surface "
            "at a coarser LOD, placed as it is in the world, one surface per material, written as "
            "a .glb. Makes or updates the stand-in's entity (Model3D, VisibilityRange3D begin at "
            "distance) and sets each model's VisibilityRange3D parent to it, so far away one "
            "draw replaces many. Returns the triangle counts, materials and distance.",
        .capabilities = {Edit, Filesystem},
        .effect = Effect::Edit,
        .params = std::move(schema),
        .handler = hlod_build,
    });
}

} // namespace slash::command
