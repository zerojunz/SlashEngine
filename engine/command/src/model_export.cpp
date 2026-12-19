#include "model_export.hpp"

#include "stage.hpp"
#include "staging.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"

#include <utility>

namespace slash::command {
namespace {

// What a model file can't hold of what the model's entity would draw: "hair" for a character
// recipe that names a groom, which a Hair3D grows strands for. A recipe's form ("::skeleton")
// draws no hair.
Result<std::vector<std::string>> left_out_of(Session& session, std::string_view path) {
    std::vector<std::string> left_out;
    const std::string_view file = asset::file_of(path);
    if (!world::is_character_path(file) || !asset::subresource_of(path).empty()) {
        return left_out;
    }
    const scene3d::ModelReader read = project_files(session);
    auto text = read(file);
    if (!text) {
        return text.error();
    }
    auto doc = json::parse(text.value());
    if (!doc) {
        return doc.error();
    }
    auto recipe = world::parse_character(doc.value(), read);
    if (!recipe) {
        return recipe.error();
    }
    if (!recipe.value().hair.groom.empty()) {
        left_out.emplace_back("hair");
    }
    return left_out;
}

} // namespace

scene3d::ModelReader project_files(Session& session) {
    return [&session](std::string_view file) -> Result<std::string> {
        auto bytes = session.read_project_file(file);
        if (!bytes) {
            return bytes.error();
        }
        if (!bytes.value()) {
            return make_error(ErrorCode::NotFound, quoted(file) + " doesn't exist");
        }
        return std::move(*bytes.value());
    };
}

Result<void> check_export_path(std::string_view path) {
    if (!scene3d::is_model_path(path)) {
        return make_error(
            ErrorCode::InvalidArgument,
            quoted(path) +
                " isn't a model: give a .gltf, .glb, .obj, .fbx, .blend, USD or Alembic file, "
                "a .model.json file, a character, creature or vehicle recipe, or a recipe's "
                "variant (\"crate.model.json::broken\")");
    }
    return {};
}

Result<void> check_export_out(Session& session, std::string_view path, const std::string& out) {
    if (!out.ends_with(".glb")) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(out) + " isn't a .glb file, which an export writes");
    }
    auto full = session.resolve_path(out);
    if (!full) {
        return full.error();
    }
    // The model's own file is not rewritten: write_glb's round trip renames loop clips and drops
    // what a Model doesn't keep.
    auto source = session.resolve_path(asset::file_of(path));
    if (source && source.value() == full.value()) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(out) + " is the model's own file: give another out");
    }
    return {};
}

Result<BuiltGlb> build_glb(Session& session, std::string_view path, const std::string& out) {
    if (auto checked = check_export_path(path); !checked) {
        return checked.error();
    }
    if (auto checked = check_export_out(session, path, out); !checked) {
        return checked.error();
    }
    auto loaded = session.assets().load<scene3d::Model>(std::string(path));
    if (!loaded) {
        return loaded.error();
    }
    const scene3d::ModelReader read = project_files(session);
    auto glb = scene3d::write_glb(*loaded.value(), out, read);
    if (!glb) {
        return glb.error();
    }
    // Described as the file holds it: the loop clips carry their "-loop" names, and animations
    // with nothing to move are not in it.
    auto written = scene3d::load_model(glb.value(), out, read);
    if (!written) {
        return written.error();
    }
    const scene3d::Model& model = written.value();

    ExportedGlb exported;
    exported.out = out;
    exported.bytes = static_cast<std::int64_t>(glb.value().size());
    exported.hash = sha256_hex(glb.value()).substr(0, 12);
    exported.triangles = static_cast<std::int64_t>(scene3d::summarize(model).triangles);
    exported.nodes = static_cast<std::int64_t>(model.nodes.size());
    exported.skins = static_cast<std::int64_t>(model.skins.size());
    for (const scene3d::ModelAnimation& animation : model.animations) {
        exported.animations.push_back(animation.name);
    }
    auto left_out = left_out_of(session, path);
    if (!left_out) {
        return left_out.error();
    }
    exported.left_out = std::move(left_out).value();
    return BuiltGlb{.info = std::move(exported), .bytes = std::move(glb).value()};
}

Result<ExportedGlb> export_glb(Session& session, std::string_view path, const std::string& out,
                               std::string& at) {
    at.clear();
    // Built on a stage that reads what the command, or the batch it is in, has staged, so a
    // recipe an earlier command wrote is the one exported, and nothing is loaded into the
    // session's assets. The stage runs Blender when the session may, as a .blend model needs.
    SessionOptions options = stage_options_seeing(session);
    if (session.allowed(Capability::Build)) {
        options.capabilities.push_back(Capability::Build);
    }
    Session stage(session.components(), session.commands(), std::move(options));
    // The model is loaded first, so one that doesn't load (or a file it names) is the path's
    // error; build_glb then finds it loaded.
    if (auto loaded = stage.assets().load<scene3d::Model>(std::string(path)); !loaded) {
        at = "/path";
        return loaded.error();
    }
    auto built = build_glb(stage, path, out);
    if (!built) {
        return built.error();
    }
    ExportedGlb exported = std::move(built.value().info);
    auto changed = stage_with_undo(session, out, std::move(built.value().bytes));
    if (!changed) {
        return changed.error();
    }
    exported.unchanged = !changed.value();
    return exported;
}

} // namespace slash::command
