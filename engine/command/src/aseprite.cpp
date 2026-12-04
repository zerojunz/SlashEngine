#include "slash/command/aseprite.hpp"

#include "slash/canvas/aseprite.hpp"
#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"

#include <string>
#include <utility>

namespace slash::command {
namespace {

Reply aseprite_info(Session& session, const json::Value& params) {
    const std::string& path = params.find("path")->as_string();
    if (!path.ends_with(canvas::kAsepriteSuffix) && !path.ends_with(canvas::kAseSuffix)) {
        return Reply::failure(make_error(ErrorCode::InvalidArgument,
                                         "expected a .aseprite or .ase file; got " + path));
    }
    auto full = session.resolve_path(path);
    if (!full) {
        return Reply::failure(full.error());
    }
    auto bytes = platform::read_file(full.value());
    if (!bytes) {
        return Reply::failure(bytes.error());
    }
    auto file = canvas::parse_aseprite(bytes.value());
    if (!file) {
        return Reply::failure(file.error());
    }
    json::Value out = canvas::aseprite_info(file.value());
    out["path"] = path;
    // What to name in Sprite2D's texture and Flipbook2D's sprite_frames.
    json::Array animations;
    animations.emplace_back("default");
    for (const canvas::AsepriteTag& tag : file.value().tags) {
        if (tag.name != "default") {
            animations.emplace_back(tag.name);
        }
    }
    out["animations"] = std::move(animations);
    json::Array textures;
    textures.emplace_back(path);
    for (const canvas::AsepriteLayer& layer : file.value().layers) {
        textures.emplace_back(path + "::" + layer.name);
    }
    for (const canvas::AsepriteSlice& slice : file.value().slices) {
        textures.emplace_back(path + "::slice/" + slice.name);
    }
    out["textures"] = std::move(textures);
    return Reply::success(std::move(out));
}

} // namespace

void register_aseprite_commands(Registry& registry) {
    using enum Capability;
    json::Value path;
    path["type"] = "string";
    path["description"] = "The .aseprite or .ase file, as a project path.";
    json::Value params;
    params["type"] = "object";
    params["additionalProperties"] = false;
    params["properties"]["path"] = std::move(path);
    params["required"] = json::Array{"path"};
    registry.add({
        .name = "aseprite.info",
        .description =
            "Says what an Aseprite file holds: its canvas size and color depth, its frames and "
            "their durations, the sheet's columns and rows, its layers (groups, hidden ones, "
            "parents, opacity), tags (frames, direction, repeat) and slices (rect, nine-patch "
            "center, pivot), anything read as something simpler, and the paths to name: "
            "textures (the file, a layer's after \"::\", a slice's after \"::slice/\") and the "
            "animations Flipbook2D plays from it.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = std::move(params),
        .handler = aseprite_info,
    });
}

} // namespace slash::command
