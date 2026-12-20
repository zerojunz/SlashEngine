#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/generators.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/library/library.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace command = slash::command;
namespace fs = std::filesystem;
namespace json = slash::json;
namespace library = slash::library;
namespace render = slash::render;
namespace scene3d = slash::scene3d;

struct GeneratorsGuard {
    std::optional<command::Generators> previous;

    GeneratorsGuard() {
        if (const command::Generators* current = command::generators(); current != nullptr) {
            previous = *current;
        }
    }

    ~GeneratorsGuard() {
        if (previous) {
            command::set_generators(*previous);
        } else {
            command::clear_generators();
        }
    }

    GeneratorsGuard(const GeneratorsGuard&) = delete;
    GeneratorsGuard& operator=(const GeneratorsGuard&) = delete;
    GeneratorsGuard(GeneratorsGuard&&) = delete;
    GeneratorsGuard& operator=(GeneratorsGuard&&) = delete;
};

struct TempWorkspace {
    fs::path root;
    fs::path project;
    fs::path lib_dir;

    explicit TempWorkspace(std::string_view name)
        : root(fs::temp_directory_path() / ("slash_prop_ai_" + std::string(name))),
          project(root / "project"), lib_dir(root / "library") {
        std::error_code error;
        fs::remove_all(root, error);
        fs::create_directories(project);
        fs::create_directories(lib_dir);
        REQUIRE(slash::platform::write_file((project / "project.json").string(),
                                            R"({"format": 1, "name": "Prop AI test"})")
                    .ok());
    }

    ~TempWorkspace() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    TempWorkspace(const TempWorkspace&) = delete;
    TempWorkspace& operator=(const TempWorkspace&) = delete;
    TempWorkspace(TempWorkspace&&) = delete;
    TempWorkspace& operator=(TempWorkspace&&) = delete;
};

struct HookHarness {
    GeneratorsGuard guard;
    TempWorkspace workspace;
    slash::world::ComponentRegistry components;
    command::Registry registry;
    command::Session session;

    explicit HookHarness(std::string_view name)
        : workspace(name), components([] {
              slash::world::ComponentRegistry reg;
              slash::world::register_builtin_components(reg);
              return reg;
          }()),
          registry([&] {
              command::clear_generators();
              command::Registry reg;
              command::register_builtin_commands(reg);
              library::register_commands(reg);
              return reg;
          }()),
          session(components, registry,
                  command::SessionOptions{
                      .project_root = workspace.project.string(),
                      .write_files = true,
                      .library_dir = workspace.lib_dir.string(),
                  }) {}
};

render::Image solid_image(std::uint32_t width, std::uint32_t height, std::uint8_t r, std::uint8_t g,
                          std::uint8_t b, std::uint8_t a = 255) {
    render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4U);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4U;
            image.pixels[offset + 0] = r;
            image.pixels[offset + 1] = g;
            image.pixels[offset + 2] = b;
            image.pixels[offset + 3] = a;
        }
    }
    return image;
}

render::Image two_tone_image(std::uint32_t width, std::uint32_t height) {
    render::Image image = solid_image(width, height, 0, 0, 0, 0);
    for (std::uint32_t y = height / 4; y < (height * 3) / 4; ++y) {
        for (std::uint32_t x = width / 4; x < (width * 3) / 4; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4U;
            image.pixels[offset + 0] = 180;
            image.pixels[offset + 1] = 120;
            image.pixels[offset + 2] = 60;
            image.pixels[offset + 3] = 255;
        }
    }
    return image;
}

std::size_t triangle_count(const scene3d::Model& model) {
    std::size_t total = 0;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            total += surface.indices.size() / 3;
        }
    }
    return total;
}

bool has_id_prefix(const json::Value& search_reply, std::string_view full_id) {
    const json::Value* assets = search_reply.find("assets");
    if (assets == nullptr || !assets->is_array()) {
        return false;
    }
    for (const json::Value& item : assets->as_array()) {
        const json::Value* id = item.find("id");
        if (id != nullptr && id->is_string() && full_id.starts_with(id->as_string())) {
            return true;
        }
    }
    return false;
}

}

TEST_CASE("generators hook registers with library commands and clears cleanly") {
    GeneratorsGuard guard;
    command::clear_generators();
    CHECK(command::generators() == nullptr);

    command::Registry registry;
    command::register_builtin_commands(registry);
    CHECK(command::generators() == nullptr);

    library::register_commands(registry);
    const command::Generators* hook = command::generators();
    REQUIRE(hook != nullptr);
    CHECK(static_cast<bool>(hook->refine_image));
    CHECK(static_cast<bool>(hook->draw_image));
    CHECK(static_cast<bool>(hook->add_image));
    CHECK(static_cast<bool>(hook->make_model));
    CHECK(static_cast<bool>(hook->keep_file));

    command::clear_generators();
    CHECK(command::generators() == nullptr);
}

TEST_CASE("generators hook adds and refines an image keeping its parent record") {
    HookHarness h("add_refine");
    const command::Generators* hook = command::generators();
    REQUIRE(hook != nullptr);

    const render::Image base = solid_image(16, 12, 120, 80, 40);
    auto added = hook->add_image(h.session, base, "wooden crate front view");
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? "" : added.error().message));
    CHECK(!added.value().empty());

    command::ImageAsk ask;
    ask.prompt = "darker weathered wood";
    ask.generator = "test";
    ask.seed = 42;
    auto refined = hook->refine_image(h.session, base, added.value(), ask);
    REQUIRE_MESSAGE(refined.ok(), (refined.ok() ? "" : refined.error().message));
    CHECK(refined.value().image.width == base.width);
    CHECK(refined.value().image.height == base.height);
    CHECK(!refined.value().asset_id.empty());

    const library::Library lib(h.workspace.lib_dir.string());
    auto record = lib.get(refined.value().asset_id);
    REQUIRE_MESSAGE(record.ok(), (record.ok() ? "" : record.error().message));
    CHECK(record.value().parent == added.value());
    CHECK(record.value().type == "image");
    CHECK(record.value().width == 16);
    CHECK(record.value().height == 12);
}

TEST_CASE("generators hook draws images without short-circuiting to candidates") {
    HookHarness h("draw_similar");
    const command::Generators* hook = command::generators();
    REQUIRE(hook != nullptr);

    command::ImageAsk ask;
    ask.prompt = "red lantern hanging prop";
    ask.generator = "test";
    ask.seed = 1;
    ask.width = 32;
    ask.height = 32;

    auto first = hook->draw_image(h.session, ask);
    REQUIRE_MESSAGE(first.ok(), (first.ok() ? "" : first.error().message));
    CHECK(first.value().image.width == 32);
    CHECK(first.value().image.height == 32);
    CHECK(!first.value().asset_id.empty());

    auto repeat = hook->draw_image(h.session, ask);
    REQUIRE_MESSAGE(repeat.ok(), (repeat.ok() ? "" : repeat.error().message));
    CHECK(repeat.value().image.width == 32);
    CHECK(repeat.value().image.height == 32);
    CHECK(!repeat.value().asset_id.empty());

    command::ImageAsk close = ask;
    close.prompt = "red lantern hanging prop";
    close.seed = 2;
    auto second = hook->draw_image(h.session, close);
    REQUIRE_MESSAGE(second.ok(), (second.ok() ? "" : second.error().message));
    CHECK(second.value().image.width == 32);
    CHECK(second.value().image.height == 32);
    CHECK(!second.value().asset_id.empty());
}

TEST_CASE("generators hook builds models with review disabled and enabled") {
    HookHarness h("make_model");
    const command::Generators* hook = command::generators();
    REQUIRE(hook != nullptr);

    const render::Image concept_image = two_tone_image(32, 32);
    auto added = hook->add_image(h.session, concept_image, "wooden crate concept");
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? "" : added.error().message));

    const auto none = [](std::string_view) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "embedded only");
    };

    command::ModelAsk unreviewed;
    unreviewed.prompt = "sturdy wooden crate";
    unreviewed.generator = "test";
    unreviewed.review = 0;

    auto model0 = hook->make_model(h.session, added.value(), unreviewed);
    REQUIRE_MESSAGE(model0.ok(), (model0.ok() ? "" : model0.error().message));
    CHECK(!model0.value().glb.empty());
    CHECK(!model0.value().asset_id.empty());
    auto loaded0 = scene3d::load_model(model0.value().glb, "crate.glb", none);
    REQUIRE_MESSAGE(loaded0.ok(), (loaded0.ok() ? "" : loaded0.error().message));
    CHECK(triangle_count(loaded0.value()) > 0);

    command::ModelAsk reviewed = unreviewed;
    reviewed.review = 1;
    auto model1 = hook->make_model(h.session, added.value(), reviewed);
    REQUIRE_MESSAGE(model1.ok(), (model1.ok() ? "" : model1.error().message));
    CHECK(!model1.value().glb.empty());
    CHECK(!model1.value().asset_id.empty());
    CHECK(!model1.value().reviews.is_null());
    auto loaded1 = scene3d::load_model(model1.value().glb, "crate.glb", none);
    REQUIRE_MESSAGE(loaded1.ok(), (loaded1.ok() ? "" : loaded1.error().message));
    CHECK(triangle_count(loaded1.value()) > 0);
}

TEST_CASE("generators hook keeps supported files and skips unsupported sidecars") {
    HookHarness h("keep_file");
    const command::Generators* hook = command::generators();
    REQUIRE(hook != nullptr);

    const std::string recipe_bytes = R"({
        "format": 1,
        "parts": [
            {
                "name": "body",
                "shape": "box",
                "size": [1, 1, 1]
            }
        ]
    })";
    const std::vector<std::string> recipe_tags{"crate", "recipe"};
    auto kept_recipe = hook->keep_file(h.session, "props/crate.model.json", recipe_bytes,
                                       "wooden storage crate recipe", recipe_tags);
    REQUIRE_MESSAGE(kept_recipe.ok(), (kept_recipe.ok() ? "" : kept_recipe.error().message));
    CHECK(!kept_recipe.value().empty());

    const render::Image preview = solid_image(8, 8, 90, 140, 200);
    auto png = render::encode_png(preview);
    REQUIRE(png.ok());
    const std::vector<std::string> png_tags{"crate", "sheet"};
    auto kept_png = hook->keep_file(h.session, "props/crate.sheet.png", png.value(),
                                    "wooden storage crate sheet", png_tags);
    REQUIRE_MESSAGE(kept_png.ok(), (kept_png.ok() ? "" : kept_png.error().message));
    CHECK(!kept_png.value().empty());

    const std::vector<std::string> sidecar_tags{"crate", "prefab"};
    auto skipped = hook->keep_file(h.session, "props/crate.prefab.json", R"({"nodes": []})",
                                   "wooden storage crate prefab", sidecar_tags);
    REQUIRE_MESSAGE(skipped.ok(), (skipped.ok() ? "" : skipped.error().message));
    CHECK(skipped.value().empty());

    json::Value recipe_query;
    recipe_query["text"] = "crate";
    recipe_query["tags"] = json::Array{"recipe"};
    command::Reply found_recipe = h.session.call("asset.search", recipe_query);
    REQUIRE_MESSAGE(found_recipe.ok, found_recipe.message);
    CHECK(has_id_prefix(found_recipe.value, kept_recipe.value()));

    json::Value png_query;
    png_query["text"] = "crate";
    png_query["tags"] = json::Array{"sheet"};
    command::Reply found_png = h.session.call("asset.search", png_query);
    REQUIRE_MESSAGE(found_png.ok, found_png.message);
    CHECK(has_id_prefix(found_png.value, kept_png.value()));

    const library::Library lib(h.workspace.lib_dir.string());
    auto all = lib.all();
    REQUIRE(all.ok());
    CHECK(all.value().size() == 2);
}
