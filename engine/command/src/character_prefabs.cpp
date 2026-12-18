#include "character_look.hpp"
#include "model_export.hpp"
#include "portrait.hpp"
#include "stage.hpp"

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <string>
#include <utility>

// What character.sheet exports beside its sheets: the recipe's .glb, a scene of the character
// placed in 3D for other scenes to instance, and prefabs of its 2D cut-out and of its sprites.
// The .glb and the scene are made on stages of their own that read the files the command saw
// (staged text included), so a recipe written earlier in a batch is the one exported, and
// nothing is loaded into the host's assets. Built with -ffp-contract=off, like the sheet.
namespace slash::command::character {
namespace {

// A stage made from `host` that reads `files` in place of what is on disk and writes nothing.
SessionOptions stage_reading(const Session& host, const portrait::Files& files) {
    SessionOptions options = stage_options(host);
    for (const auto& [path, text] : files) {
        options.files[path] = text;
    }
    return options;
}

// One entity of a scratch world as a prefab file's text, checked as it would load. A prefab that
// wouldn't load is the command's own error, so it names the file.
Result<std::string> prefab_text(const Session& session, const world::World& scratch,
                                entt::entity entity, const std::string& file) {
    const json::Value prefab = world::save_prefab(scratch, entity);
    if (const auto errors =
            world::validate_prefab(session.components(), prefab, session.world().file_reader());
        !errors.empty()) {
        return make_error(ErrorCode::Unknown, file + " would not load: " + errors.front().path +
                                                  ": " + errors.front().message);
    }
    return json::write(prefab) + "\n";
}

} // namespace

Result<BuiltGlb> character_glb(Session& host, const portrait::Files& files,
                               const std::string& recipe_path, const std::string& out,
                               std::string& at) {
    at.clear();
    Session stage(host.components(), host.commands(), stage_reading(host, files));
    // The model is built first, so a recipe (or a file it names) that doesn't build is the
    // recipe's error; build_glb then finds it loaded.
    if (auto loaded = stage.assets().load<scene3d::Model>(recipe_path); !loaded) {
        at = "/recipe";
        return loaded.error();
    }
    return build_glb(stage, recipe_path, out);
}

Result<std::string> character_scene(Session& host, const portrait::Files& files,
                                    const std::string& recipe_path, const std::string& id) {
    Session stage(host.components(), host.commands(), stage_reading(host, files));
    json::Value place;
    place["recipe"] = recipe_path;
    place["id"] = id;
    place["at"] = json::Array{0.0, 0.0, 0.0};
    if (auto placed = called(stage.call("character.place", place), "placing the character");
        !placed) {
        return placed.error();
    }
    stage.world().set_scene_root(id);
    const json::Value scene = world::save_scene(stage.world());
    if (const auto errors =
            world::validate_scene(host.components(), scene, stage.world().file_reader());
        !errors.empty()) {
        return make_error(ErrorCode::Unknown,
                          "the character's scene would not load: " + errors.front().path + ": " +
                              errors.front().message);
    }
    return json::write(scene) + "\n";
}

Result<std::string> cutout_prefab(const Session& session, const std::string& recipe_path,
                                  float pixels_per_meter, const std::string& file) {
    world::World scratch(session.components());
    auto made = scratch.create("cutout");
    if (!made) {
        return made.error();
    }
    auto& ecs = scratch.ecs();
    ecs.emplace<world::Transform2D>(made.value());
    world::Character2D character;
    character.recipe = recipe_path;
    character.pixels_per_meter = pixels_per_meter;
    ecs.emplace<world::Character2D>(made.value(), std::move(character));
    return prefab_text(session, scratch, made.value(), file);
}

Result<std::string> sprite_prefab(const Session& session, const std::string& frames,
                                  const std::string& animation, const SpriteRequest& request,
                                  const std::string& file) {
    world::World scratch(session.components());
    auto made = scratch.create("sprite");
    if (!made) {
        return made.error();
    }
    auto& ecs = scratch.ecs();
    ecs.emplace<world::Transform2D>(made.value());
    world::Flipbook2D player;
    player.sprite_frames = frames;
    player.animation = animation;
    ecs.emplace<world::Flipbook2D>(made.value(), std::move(player));
    // The flipbook sets the texture and frame each tick; the offset and filter stay.
    world::Sprite2D sprite;
    sprite.offset = sprite_offset(request);
    if (request.pixel_art) {
        sprite.filter = "nearest";
    }
    ecs.emplace<world::Sprite2D>(made.value(), std::move(sprite));
    return prefab_text(session, scratch, made.value(), file);
}

} // namespace slash::command::character
