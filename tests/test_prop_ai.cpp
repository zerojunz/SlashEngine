#include "slash/ai/commands.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/generators.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/library/library.hpp"
#include "slash/platform/file.hpp"
#include "slash/procedural/paint.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <httplib.h>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4U;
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
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4U;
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

namespace {

constexpr std::string_view kTestCharacter = R"({
    "format": 1,
    "name": "Mira",
    "role": "npc",
    "body": {"height": 1.7, "build": 0.4, "skin": [0.82, 0.65, 0.5]},
    "hair": {"style": "short", "color": [0.22, 0.14, 0.08]},
    "clothing": [
        {"kind": "shirt", "color": [0.3, 0.45, 0.35]},
        {"kind": "pants", "color": [0.22, 0.24, 0.28]},
        {"kind": "boots", "color": [0.32, 0.22, 0.14], "material": "leather"}
    ]
})";

json::Value parse_json(std::string_view text) {
    auto doc = json::parse(text);
    REQUIRE_MESSAGE(doc.ok(), std::string(text));
    return std::move(doc).value();
}

render::Image rect_image(std::uint32_t width, std::uint32_t height, int left, int top, int right,
                         int bottom, std::uint8_t r = 180, std::uint8_t g = 100,
                         std::uint8_t b = 50, std::uint8_t a = 255) {
    render::Image image = solid_image(width, height, 0, 0, 0, 0);
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height)) {
                continue;
            }
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4U;
            image.pixels[offset + 0] = r;
            image.pixels[offset + 1] = g;
            image.pixels[offset + 2] = b;
            image.pixels[offset + 3] = a;
        }
    }
    return image;
}

render::Image shift_horizontal(const render::Image& source, int dx) {
    render::Image out = solid_image(source.width, source.height, 0, 0, 0, 0);
    for (std::uint32_t y = 0; y < source.height; ++y) {
        for (std::uint32_t x = 0; x < source.width; ++x) {
            const int sx = static_cast<int>(x) - dx;
            if (sx < 0 || sx >= static_cast<int>(source.width)) {
                continue;
            }
            const std::size_t src =
                (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(sx)) * 4U;
            const std::size_t dst = (static_cast<std::size_t>(y) * out.width + x) * 4U;
            std::copy_n(source.pixels.begin() + static_cast<std::ptrdiff_t>(src), 4,
                        out.pixels.begin() + static_cast<std::ptrdiff_t>(dst));
        }
    }
    return out;
}

render::Image read_png_file(const fs::path& path) {
    auto bytes = slash::platform::read_file(path.string());
    REQUIRE_MESSAGE(bytes.ok(), (bytes.ok() ? "" : bytes.error().message));
    auto image = render::decode_image(bytes.value());
    REQUIRE_MESSAGE(image.ok(), (image.ok() ? "" : image.error().message));
    return std::move(image).value();
}

void write_character_project(const TempWorkspace& ws) {
    std::error_code error;
    fs::create_directories(ws.project / "characters", error);
    REQUIRE_FALSE(error);
    REQUIRE(slash::platform::write_file((ws.project / "characters/mira.character.json").string(),
                                        kTestCharacter)
                .ok());
}

void make_crate_recipe(command::Session& session) {
    command::Reply reply = session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe"]
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
}

}

TEST_CASE("silhouette_overlap measures alpha masks with placement and empty edge cases") {
    const render::Image a = rect_image(10, 10, 2, 2, 6, 6);
    CHECK(slash::canvas::silhouette_overlap(a, a) == doctest::Approx(1.0F));

    const render::Image disjoint = rect_image(10, 10, 6, 6, 10, 10);
    CHECK(slash::canvas::silhouette_overlap(a, disjoint) == doctest::Approx(0.0F));

    const render::Image empty_a = solid_image(10, 10, 0, 0, 0, 0);
    const render::Image empty_b = solid_image(4, 6, 120, 120, 120, 127);
    CHECK(slash::canvas::silhouette_overlap(empty_a, empty_b) == doctest::Approx(1.0F));
    CHECK(slash::canvas::silhouette_overlap(a, empty_a) == doctest::Approx(0.0F));
    CHECK(slash::canvas::silhouette_overlap(empty_b, a) == doctest::Approx(0.0F));

    const render::Image partial = rect_image(10, 10, 4, 2, 8, 6);
    CHECK(slash::canvas::silhouette_overlap(a, partial) == doctest::Approx(8.0F / 24.0F));

    const render::Image bottom_4x4 = rect_image(4, 4, 0, 0, 4, 4);
    const render::Image bottom_placed_in_8x8 = rect_image(8, 8, 2, 4, 6, 8);
    CHECK(slash::canvas::silhouette_overlap(bottom_4x4, bottom_placed_in_8x8) ==
          doctest::Approx(1.0F));
}

TEST_CASE("character.sheet refines sheet views and sprite frames with chaining") {
    HookHarness h("char_sheet_ai");
    write_character_project(h.workspace);

    command::Reply base_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet", "sprites"],
        "sprites": {"animations": ["idle"], "frames": 3, "cell": 48}
    })"));
    REQUIRE_MESSAGE(base_reply.ok, base_reply.message);
    CHECK(base_reply.value.find("ai") == nullptr);
    const std::string base_sheet_bytes =
        slash::platform::read_file((h.workspace.project / "characters/mira.sheet.png").string())
            .value();
    const std::string base_sprites_bytes =
        slash::platform::read_file((h.workspace.project / "characters/mira.png").string()).value();
    const render::Image base_atlas = read_png_file(h.workspace.project / "characters/mira.png");
    auto base_frames = slash::canvas::slice_sheet(base_atlas, 3, 1, false);
    REQUIRE(base_frames.ok());
    REQUIRE(base_frames.value().size() == 3);

    command::Reply parity_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet", "sprites"],
        "sprites": {"animations": ["idle"], "frames": 3, "cell": 48},
        "ai": {"images": false}
    })"));
    REQUIRE_MESSAGE(parity_reply.ok, parity_reply.message);
    CHECK(parity_reply.value.find("ai") == nullptr);
    CHECK(slash::platform::read_file((h.workspace.project / "characters/mira.sheet.png").string())
              .value() == base_sheet_bytes);
    CHECK(slash::platform::read_file((h.workspace.project / "characters/mira.png").string())
              .value() == base_sprites_bytes);

    std::vector<std::string> recorded_prompts;
    std::vector<std::string> recorded_parents;
    std::vector<std::string> recorded_ids;
    const command::Generators real = *command::generators();
    command::Generators spy = real;
    spy.refine_image = [&](command::Session& session, const render::Image& base,
                           const std::string& parent_id,
                           const command::ImageAsk& ask) -> slash::Result<command::GeneratedImage> {
        recorded_prompts.push_back(ask.prompt);
        recorded_parents.push_back(parent_id);
        auto made = real.refine_image(session, base, parent_id, ask);
        if (made) {
            recorded_ids.push_back(made.value().asset_id);
        }
        return made;
    };
    command::set_generators(spy);

    command::Reply ai_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet", "sprites"],
        "sprites": {"animations": ["idle"], "frames": 3, "cell": 48},
        "ai": {"images": {"generator": "test"}}
    })"));
    REQUIRE_MESSAGE(ai_reply.ok, ai_reply.message);
    const json::Value* ai = ai_reply.value.find("ai");
    REQUIRE(ai != nullptr);
    CHECK(ai->find("refined")->as_int() > 0);
    CHECK(ai->find("retried")->as_int() == 0);
    CHECK(ai->find("kept_render")->as_int() == 0);
    CHECK(ai_reply.value.find("warnings") == nullptr);

    const render::Image refined_atlas = read_png_file(h.workspace.project / "characters/mira.png");
    auto refined_frames = slash::canvas::slice_sheet(refined_atlas, 3, 1, false);
    REQUIRE(refined_frames.ok());
    REQUIRE(refined_frames.value().size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(slash::canvas::silhouette_overlap(refined_frames.value()[i],
                                                base_frames.value()[i]) >= 0.8F);
    }

    int frame1_index = -1;
    int frame2_index = -1;
    int frame0_index = -1;
    for (std::size_t i = 0; i < recorded_prompts.size(); ++i) {
        if (recorded_prompts[i].find("idle frame 0") != std::string::npos) {
            frame0_index = static_cast<int>(i);
        } else if (recorded_prompts[i].find("idle frame 1") != std::string::npos) {
            frame1_index = static_cast<int>(i);
        } else if (recorded_prompts[i].find("idle frame 2") != std::string::npos) {
            frame2_index = static_cast<int>(i);
        }
    }
    REQUIRE(frame0_index >= 0);
    REQUIRE(frame1_index > frame0_index);
    REQUIRE(frame2_index > frame1_index);
    CHECK(recorded_parents[static_cast<std::size_t>(frame1_index)] ==
          recorded_ids[static_cast<std::size_t>(frame0_index)]);
    CHECK(recorded_parents[static_cast<std::size_t>(frame2_index)] ==
          recorded_ids[static_cast<std::size_t>(frame1_index)]);
}

TEST_CASE("prop.generate and prop.sheet refine 2D views with image generator") {
    HookHarness h("prop_views_ai");
    command::Reply base_gen = h.session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "sprites", "prefab_2d"],
        "two_d": {"views": ["side", "top"], "pixels_per_meter": 32}
    })"));
    REQUIRE_MESSAGE(base_gen.ok, base_gen.message);
    CHECK(base_gen.value.find("ai") == nullptr);
    const std::string base_side_bytes =
        slash::platform::read_file((h.workspace.project / "props/crate.side.png").string()).value();

    command::Reply parity_gen = h.session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "sprites", "prefab_2d"],
        "two_d": {"views": ["side", "top"], "pixels_per_meter": 32},
        "ai": {"images": false}
    })"));
    REQUIRE_MESSAGE(parity_gen.ok, parity_gen.message);
    CHECK(slash::platform::read_file((h.workspace.project / "props/crate.side.png").string())
              .value() == base_side_bytes);

    command::Reply ai_gen = h.session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "sprites", "prefab_2d"],
        "two_d": {"views": ["side", "top"], "pixels_per_meter": 32},
        "ai": {"images": {"generator": "test"}}
    })"));
    REQUIRE_MESSAGE(ai_gen.ok, ai_gen.message);
    const json::Value* gen_ai = ai_gen.value.find("ai");
    REQUIRE(gen_ai != nullptr);
    CHECK(gen_ai->find("refined")->as_int() == 2);
    CHECK(gen_ai->find("retried")->as_int() == 0);
    CHECK(gen_ai->find("kept_render")->as_int() == 0);
    CHECK(slash::canvas::silhouette_overlap(
              read_png_file(h.workspace.project / "props/crate.side.png"),
              render::decode_image(base_side_bytes).value()) >= 0.8F);

    command::Reply base_sheet = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "size": [512, 384]
    })"));
    REQUIRE_MESSAGE(base_sheet.ok, base_sheet.message);
    CHECK(base_sheet.value.find("ai") == nullptr);
    const std::string base_sheet_bytes =
        slash::platform::read_file((h.workspace.project / "props/crate.sheet.png").string())
            .value();

    command::Reply ai_sheet = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "size": [512, 384],
        "ai": {"images": {"generator": "test"}}
    })"));
    REQUIRE_MESSAGE(ai_sheet.ok, ai_sheet.message);
    const json::Value* sheet_ai = ai_sheet.value.find("ai");
    REQUIRE(sheet_ai != nullptr);
    CHECK(sheet_ai->find("refined")->as_int() == 8);
    CHECK(sheet_ai->find("retried")->as_int() == 0);
    CHECK(sheet_ai->find("kept_render")->as_int() == 0);

    command::Reply parity_sheet = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "size": [512, 384]
    })"));
    REQUIRE_MESSAGE(parity_sheet.ok, parity_sheet.message);
    CHECK(slash::platform::read_file((h.workspace.project / "props/crate.sheet.png").string())
              .value() == base_sheet_bytes);
}

TEST_CASE("ai.images retries low overlap results and keeps original renders with warnings") {
    HookHarness h("min_overlap_retry");
    write_character_project(h.workspace);

    command::Reply base_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "export": ["sprites"],
        "sprites": {"animations": ["idle"], "frames": 3, "cell": 48}
    })"));
    REQUIRE_MESSAGE(base_reply.ok, base_reply.message);
    const std::string base_sprites_bytes =
        slash::platform::read_file((h.workspace.project / "characters/mira.png").string()).value();

    const command::Generators real = *command::generators();
    command::Generators shifting = real;
    shifting.refine_image =
        [&](command::Session&, const render::Image& base, const std::string&,
            const command::ImageAsk&) -> slash::Result<command::GeneratedImage> {
        return command::GeneratedImage{.image = shift_horizontal(base, 8), .asset_id = "shifted"};
    };
    command::set_generators(shifting);

    command::Reply ai_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "export": ["sprites"],
        "sprites": {"animations": ["idle"], "frames": 3, "cell": 48},
        "ai": {"images": {"generator": "test", "min_overlap": 0.999, "review": 2}}
    })"));
    REQUIRE_MESSAGE(ai_reply.ok, ai_reply.message);
    const json::Value* ai = ai_reply.value.find("ai");
    REQUIRE(ai != nullptr);
    CHECK(ai->find("refined")->as_int() == 0);
    CHECK(ai->find("retried")->as_int() == 6);
    CHECK(ai->find("kept_render")->as_int() == 3);
    const json::Value* warnings = ai_reply.value.find("warnings");
    REQUIRE(warnings != nullptr);
    REQUIRE(warnings->is_array());
    CHECK(warnings->as_array().size() == 3);
    CHECK(slash::platform::read_file((h.workspace.project / "characters/mira.png").string())
              .value() == base_sprites_bytes);
}

TEST_CASE("ai.images fails at /ai without library commands and writes nothing") {
    GeneratorsGuard guard;
    command::clear_generators();
    TempWorkspace ws("no_library");
    std::error_code error;
    fs::create_directories(ws.project / "characters", error);
    REQUIRE_FALSE(error);
    REQUIRE(slash::platform::write_file((ws.project / "characters/mira.character.json").string(),
                                        kTestCharacter)
                .ok());

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry registry;
    command::register_builtin_commands(registry);
    command::Session session(components, registry,
                             command::SessionOptions{
                                 .project_root = ws.project.string(),
                                 .write_files = true,
                             });

    make_crate_recipe(session);
    const auto expect_ai_error = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse_json(params));
        CHECK_FALSE(reply.ok);
        CHECK(reply.message.find("AI refinement needs the asset library's commands") !=
              std::string::npos);
        const json::Value* path = reply.data.find("path");
        REQUIRE(path != nullptr);
        CHECK(path->as_string() == "/ai");
    };

    expect_ai_error("character.sheet", R"({
        "recipe": "characters/mira.character.json",
        "export": ["sheet"],
        "ai": {"images": true}
    })");
    CHECK_FALSE(fs::exists(ws.project / "characters/mira.sheet.png"));

    expect_ai_error("prop.generate", R"({
        "name": "Box",
        "kind": "crate",
        "export": ["recipe", "sprites"],
        "ai": {"images": true}
    })");
    CHECK_FALSE(fs::exists(ws.project / "props/box.model.json"));

    expect_ai_error("prop.sheet", R"({
        "recipe": "props/crate.model.json",
        "ai": {"images": true}
    })");
    CHECK_FALSE(fs::exists(ws.project / "props/crate.sheet.png"));
}

TEST_CASE("ai.images dry run skips asset library writes and rejects unknown ai fields") {
    HookHarness h("dry_run_ai");
    make_crate_recipe(h.session);

    command::Reply bad = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "ai": {"unknown": true}
    })"));
    CHECK_FALSE(bad.ok);

    command::Reply dry = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "size": [512, 384],
        "dry_run": true,
        "ai": {"images": true}
    })"));
    REQUIRE_MESSAGE(dry.ok, dry.message);
    const json::Value* inner = dry.value.find("result");
    REQUIRE(inner != nullptr);
    const json::Value* ai = inner->find("ai");
    REQUIRE(ai != nullptr);
    CHECK(ai->find("refined")->as_int() == 0);
    CHECK(ai->find("retried")->as_int() == 0);
    CHECK(ai->find("kept_render")->as_int() == 0);

    const library::Library lib(h.workspace.lib_dir.string());
    auto all = lib.all();
    REQUIRE(all.ok());
    CHECK(all.value().empty());
}

namespace {

json::Value chat_reply(std::string text, std::int64_t input_tokens = 12,
                       std::int64_t output_tokens = 8) {
    json::Value message;
    message["role"] = "assistant";
    message["content"] = std::move(text);
    json::Value choice;
    choice["index"] = 0;
    choice["message"] = std::move(message);
    choice["finish_reason"] = "stop";
    json::Value usage;
    usage["prompt_tokens"] = input_tokens;
    usage["completion_tokens"] = output_tokens;
    json::Value reply;
    reply["model"] = "scripted-model";
    reply["choices"] = json::Array{std::move(choice)};
    reply["usage"] = std::move(usage);
    return reply;
}

class ScriptedModelServer {
public:
    explicit ScriptedModelServer(std::vector<json::Value> replies) : replies_(std::move(replies)) {
        server_.Post("/v1/chat/completions", [this](const httplib::Request& request,
                                                    httplib::Response& response) {
            json::Value reply;
            {
                const std::scoped_lock lock(mutex_);
                auto parsed = json::parse(request.body);
                if (parsed) {
                    bodies_.push_back(std::move(parsed).value());
                }
                const std::size_t index =
                    bodies_.empty() ? 0 : std::min(bodies_.size(), replies_.size()) - 1;
                reply = replies_[index];
            }
            response.set_content(json::write(reply, json::Style::Compact), "application/json");
        });
        port_ = server_.bind_to_any_port("127.0.0.1");
        thread_ = std::thread([this] { server_.listen_after_bind(); });
        server_.wait_until_ready();
    }

    ~ScriptedModelServer() {
        server_.stop();
        thread_.join();
    }

    ScriptedModelServer(const ScriptedModelServer&) = delete;
    ScriptedModelServer& operator=(const ScriptedModelServer&) = delete;
    ScriptedModelServer(ScriptedModelServer&&) = delete;
    ScriptedModelServer& operator=(ScriptedModelServer&&) = delete;

    [[nodiscard]] std::string url() const {
        return "http://127.0.0.1:" + std::to_string(port_) + "/v1";
    }

    [[nodiscard]] std::vector<json::Value> bodies() {
        const std::scoped_lock lock(mutex_);
        return bodies_;
    }

private:
    httplib::Server server_;
    std::vector<json::Value> replies_;
    std::mutex mutex_;
    std::vector<json::Value> bodies_;
    int port_ = 0;
    std::thread thread_;
};

struct AiHarness {
    GeneratorsGuard guard;
    TempWorkspace workspace;
    slash::world::ComponentRegistry components;
    command::Registry registry;
    command::Session session;

    AiHarness(std::string_view name, const std::string& server_url)
        : workspace(name), components([] {
              slash::world::ComponentRegistry reg;
              slash::world::register_builtin_components(reg);
              return reg;
          }()),
          registry([&] {
              command::clear_generators();
              command::Registry reg;
              command::register_builtin_commands(reg);
              slash::ai::register_commands(reg);
              library::register_commands(reg);
              return reg;
          }()),
          session(components, registry,
                  command::SessionOptions{
                      .project_root = workspace.project.string(),
                      .write_files = true,
                      .library_dir = workspace.lib_dir.string(),
                  }) {
        REQUIRE(slash::platform::write_file((workspace.project / "providers.json").string(),
                                            R"({"providers": {"local": {"type": "openai",
            "model": "scripted-model", "url": ")" +
                                                server_url + R"("}}})")
                    .ok());
    }
};

constexpr const char* kBadDraft = R"({
    "parts": [{"name": "body", "shape": "box", "sizee": [0.8, 0.6, 0.8], "position": [0, 0.3, 0]}]
})";

constexpr const char* kGoodDraft = R"({
    "parts": [{"name": "body", "shape": "box", "size": [0.8, 0.6, 0.8], "position": [0, 0.3, 0]}],
    "parameters": {},
    "materials": {},
    "points": []
})";

}

TEST_CASE("prop.draft sends validation pointers back and retries until valid") {
    ScriptedModelServer server({chat_reply(kBadDraft, 10, 5), chat_reply(kGoodDraft, 20, 7)});
    AiHarness h("prop_draft_retry", server.url());
    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            (h.workspace.project / "storyboard/world.json").string(),
            R"({"format": 1, "entries": {"place/yard": {"name": "Yard", "summary": "Timber and iron."}}})")
            .ok());

    const command::Reply reply = h.session.call("prop.draft", parse_json(R"({
        "brief": "a sturdy wooden stool",
        "story": ["place/yard"]
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("attempts")->as_int() == 2);
    REQUIRE(reply.value.find("parts") != nullptr);
    CHECK(reply.value.find("parts")->is_array());
    CHECK(reply.value.find("parts")->as_array().size() == 1);
    REQUIRE(reply.value.find("parameters") != nullptr);
    REQUIRE(reply.value.find("materials") != nullptr);
    REQUIRE(reply.value.find("points") != nullptr);
    const json::Value* usage = reply.value.find("usage");
    REQUIRE(usage != nullptr);
    CHECK(usage->find("input_tokens")->as_int() == 30);
    CHECK(usage->find("output_tokens")->as_int() == 12);

    const std::vector<json::Value> bodies = server.bodies();
    REQUIRE(bodies.size() == 2);
    const std::string first_prompt =
        bodies[0].find("messages")->as_array()[1].find("content")->as_string();
    CHECK(first_prompt.find("a sturdy wooden stool") != std::string::npos);
    CHECK(first_prompt.find("Timber and iron.") != std::string::npos);
    const json::Array& second_messages = bodies[1].find("messages")->as_array();
    REQUIRE(second_messages.size() >= 4);
    const std::string feedback = second_messages[3].find("content")->as_string();
    CHECK(feedback.find("/parts/0/sizee") != std::string::npos);
}

TEST_CASE("prop.generate with ai.recipe writes drafted recipe, glb, prefab, and 2d outputs") {
    ScriptedModelServer server({chat_reply(kGoodDraft)});
    AiHarness h("prop_ai_recipe", server.url());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "Block",
        "brief": "a solid timber block",
        "ai": {"recipe": true}
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(fs::exists(h.workspace.project / "props/block.model.json"));
    CHECK(fs::exists(h.workspace.project / "props/block.glb"));
    CHECK(fs::exists(h.workspace.project / "props/block.prefab.json"));
    CHECK(fs::exists(h.workspace.project / "props/block_2d.prefab.json"));
    const json::Value* recipe_path = reply.value.find("recipe");
    REQUIRE(recipe_path != nullptr);
    CHECK(recipe_path->as_string() == "props/block.model.json");
}

TEST_CASE("prop.generate with four failing drafts fails and writes nothing") {
    ScriptedModelServer server({chat_reply(kBadDraft), chat_reply(kBadDraft), chat_reply(kBadDraft),
                                chat_reply(kBadDraft)});
    AiHarness h("prop_ai_recipe_fail", server.url());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "Broken",
        "brief": "a broken crate",
        "ai": {"recipe": {"attempts": 4}}
    })"));
    CHECK_FALSE(reply.ok);
    CHECK(server.bodies().size() == 4);
    CHECK_FALSE(fs::exists(h.workspace.project / "props/broken.model.json"));
    CHECK_FALSE(fs::exists(h.workspace.project / "props/broken.glb"));
    CHECK_FALSE(fs::exists(h.workspace.project / "props/broken.prefab.json"));
}

TEST_CASE("prop.generate with ai.paint writes a valid paint stack and painted glb") {
    const std::string valid_paint = R"({
        "size": 32,
        "maps": {"rays": 2},
        "layers": [
            {"name": "wood", "fill": {"albedo": [0.45, 0.28, 0.12], "roughness": 0.8}}
        ]
    })";
    ScriptedModelServer server({chat_reply(valid_paint)});
    AiHarness h("prop_ai_paint", server.url());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "PaintedCrate",
        "kind": "crate",
        "brief": "a weathered oak crate",
        "ai": {"paint": true}
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("painted")->as_bool());

    const fs::path paint_file = h.workspace.project / "props/paintedcrate.paint.json";
    REQUIRE(fs::exists(paint_file));
    const json::Value stack = parse_json(slash::platform::read_file(paint_file.string()).value());
    CHECK(slash::procedural::validate_paint(stack).empty());

    const fs::path glb_file = h.workspace.project / "props/paintedcrate.glb";
    REQUIRE(fs::exists(glb_file));
    const std::string glb_bytes = slash::platform::read_file(glb_file.string()).value();
    CHECK(!glb_bytes.empty());
    auto loaded = scene3d::load_model(glb_bytes, "props/paintedcrate.glb", {});
    REQUIRE_MESSAGE(loaded.ok(), (loaded.ok() ? "" : loaded.error().message));
    CHECK(!loaded.value().images.empty());
}

TEST_CASE("prop.sheet rejects ai.recipe and ai.paint") {
    HookHarness h("prop_sheet_rejects_recipe_paint");
    make_crate_recipe(h.session);

    const command::Reply recipe_reply = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "ai": {"recipe": true}
    })"));
    CHECK_FALSE(recipe_reply.ok);
    CHECK(recipe_reply.message.find("/ai/recipe") != std::string::npos);

    const command::Reply paint_reply = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "ai": {"paint": true}
    })"));
    CHECK_FALSE(paint_reply.ok);
    CHECK(paint_reply.message.find("/ai/paint") != std::string::npos);
}

TEST_CASE("character.draft retries when character.check rejects a palette color") {
    constexpr std::string_view kPaletteCharacter = R"({
        "format": 1,
        "name": "Mira",
        "role": "npc",
        "body": {"height": 1.7, "build": 0.4, "skin": [0.784, 0.596, 0.439]},
        "hair": {"style": "short", "color": [0.353, 0.227, 0.133]},
        "clothing": [
            {"kind": "coat", "color": [0.125, 0.251, 0.627], "material": "cloth", "length": 0.7},
            {"kind": "boots", "color": [0.063, 0.063, 0.063], "material": "leather"}
        ]
    })";
    const std::string bad_color_patch = R"({
        "clothing": [
            {"kind": "coat", "color": [0.1, 0.95, 0.1], "material": "cloth", "length": 0.7},
            {"kind": "boots", "color": [0.063, 0.063, 0.063], "material": "leather"}
        ]
    })";
    const std::string good_color_patch = R"({
        "clothing": [
            {"kind": "coat", "color": [0.627, 0.125, 0.125], "material": "silk", "length": 0.7},
            {"kind": "boots", "color": [0.063, 0.063, 0.063], "material": "leather"}
        ],
        "face": {"marks": [{"kind": "scar", "at": "cheek_left"}]}
    })";
    ScriptedModelServer server(
        {chat_reply(bad_color_patch, 14, 6), chat_reply(good_color_patch, 22, 9)});
    AiHarness h("char_draft_palette_retry", server.url());
    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/characters").ok());
    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            (h.workspace.project / "characters/mira.character.json").string(), kPaletteCharacter)
            .ok());
    REQUIRE(slash::platform::write_file((h.workspace.project / "storyboard/design.json").string(),
                                        R"({"format": 1, "entries": {
                    "character_rules/cast": {"name": "Cast", "palette": "palette/cast"}}})")
                .ok());
    REQUIRE(slash::platform::write_file((h.workspace.project / "storyboard/style.json").string(),
                                        R"({"format": 1, "entries": {
                    "palette/cast": {"name": "Cast", "colors": {
                        "tan": "#c89870", "brown": "#5a3a22", "red": "#a02020",
                        "blue": "#2040a0", "black": "#101010"}}}})")
                .ok());

    const command::Reply reply = h.session.call("character.draft", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "brief": "a red silk coat and a cheek scar",
        "story": ["palette/cast"]
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("recipe")->as_string() == "characters/mira.character.json");
    CHECK(reply.value.find("attempts")->as_int() == 2);
    REQUIRE(reply.value.find("patch") != nullptr);
    const json::Value* usage = reply.value.find("usage");
    REQUIRE(usage != nullptr);
    CHECK(usage->find("input_tokens")->as_int() == 36);
    CHECK(usage->find("output_tokens")->as_int() == 15);

    const std::vector<json::Value> bodies = server.bodies();
    REQUIRE(bodies.size() == 2);
    const std::string first_prompt =
        bodies[0].find("messages")->as_array()[1].find("content")->as_string();
    CHECK(first_prompt.find("a red silk coat and a cheek scar") != std::string::npos);
    CHECK(first_prompt.find("#a02020") != std::string::npos);
    const json::Array& second_messages = bodies[1].find("messages")->as_array();
    REQUIRE(second_messages.size() >= 4);
    const std::string feedback = second_messages[3].find("content")->as_string();
    CHECK(feedback.find("/clothing/0/color") != std::string::npos);
    CHECK(feedback.find("palette/cast") != std::string::npos);

    const json::Value updated =
        parse_json(slash::platform::read_file(
                       (h.workspace.project / "characters/mira.character.json").string())
                       .value());
    const json::Value& coat = updated.find("clothing")->as_array()[0];
    CHECK(coat.find("material")->as_string() == "silk");
    CHECK(coat.find("color")->as_array()[0].as_double() == doctest::Approx(0.627));
    REQUIRE(updated.find("face") != nullptr);
    REQUIRE(updated.find("face")->find("marks") != nullptr);
    CHECK(updated.find("face")->find("marks")->as_array().size() == 1);
}

TEST_CASE("character.draft forbids non-look fields and reports /height") {
    const std::string bad_height = R"({"height": 2.1})";
    ScriptedModelServer server({chat_reply(bad_height)});
    AiHarness h("char_draft_forbids_height", server.url());
    write_character_project(h.workspace);
    const std::string original =
        slash::platform::read_file(
            (h.workspace.project / "characters/mira.character.json").string())
            .value();

    const command::Reply reply = h.session.call("character.draft", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "brief": "make her taller",
        "attempts": 1
    })"));
    CHECK_FALSE(reply.ok);
    CHECK(reply.message.find("/height") != std::string::npos);
    CHECK(slash::platform::read_file(
              (h.workspace.project / "characters/mira.character.json").string())
              .value() == original);

    const std::string bad_nested = R"({
        "body": {"build": 0.9},
        "hair": {"style": "long"},
        "face": {"eye_size": 1.3, "brows": {"shape": "arched"}},
        "clothing": [
            {"kind": "shirt", "color": [0.3, 0.45, 0.35], "length": 0.2},
            {"kind": "pants", "color": [0.22, 0.24, 0.28]},
            {"kind": "boots", "color": [0.32, 0.22, 0.14], "material": "leather"}
        ]
    })";
    ScriptedModelServer nested_server({chat_reply(bad_nested)});
    AiHarness nested("char_draft_forbids_nested", nested_server.url());
    write_character_project(nested.workspace);
    const command::Reply nested_reply = nested.session.call("character.draft", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "brief": "change everything",
        "attempts": 1
    })"));
    CHECK_FALSE(nested_reply.ok);
    const std::string problems_text = json::write(nested_reply.data, json::Style::Compact);
    CHECK(problems_text.find("/body/build") != std::string::npos);
    CHECK(problems_text.find("/hair/style") != std::string::npos);
    CHECK(problems_text.find("/face/eye_size") != std::string::npos);
    CHECK(problems_text.find("/face/brows/shape") != std::string::npos);
    CHECK(problems_text.find("/clothing/0/length") != std::string::npos);
}

TEST_CASE("character.sheet with ai.look drafts colors before drawing sheet and swatches") {
    const std::string recolor_patch = R"({
        "hair": {"color": [0.85, 0.12, 0.12]},
        "clothing": [
            {"kind": "shirt", "color": [0.1, 0.2, 0.9]},
            {"kind": "pants", "color": [0.22, 0.24, 0.28]},
            {"kind": "boots", "color": [0.32, 0.22, 0.14], "material": "leather"}
        ]
    })";
    ScriptedModelServer server({chat_reply(recolor_patch)});
    AiHarness h("char_sheet_ai_look", server.url());
    write_character_project(h.workspace);

    const command::Reply missing_brief = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet"],
        "ai": {"look": true}
    })"));
    CHECK_FALSE(missing_brief.ok);
    const json::Value* missing_path = missing_brief.data.find("path");
    REQUIRE(missing_path != nullptr);
    CHECK(missing_path->as_string() == "/ai/look");

    const command::Reply base_sheet = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet"]
    })"));
    REQUIRE_MESSAGE(base_sheet.ok, base_sheet.message);
    const std::string base_png =
        slash::platform::read_file((h.workspace.project / "characters/mira.sheet.png").string())
            .value();
    const std::string base_palette =
        json::write(*base_sheet.value.find("palette"), json::Style::Compact);

    const command::Reply look_sheet = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [512, 384],
        "export": ["sheet"],
        "ai": {"look": {"brief": "red hair and a bright blue shirt"}}
    })"));
    REQUIRE_MESSAGE(look_sheet.ok, look_sheet.message);
    const std::string patched_png =
        slash::platform::read_file((h.workspace.project / "characters/mira.sheet.png").string())
            .value();
    const std::string patched_palette =
        json::write(*look_sheet.value.find("palette"), json::Style::Compact);
    CHECK(patched_png != base_png);
    CHECK(patched_palette != base_palette);

    const json::Value saved =
        parse_json(slash::platform::read_file(
                       (h.workspace.project / "characters/mira.character.json").string())
                       .value());
    CHECK(saved.find("hair")->find("color")->as_array()[0].as_double() == doctest::Approx(0.85));
    CHECK(saved.find("clothing")->as_array()[0].find("color")->as_array()[2].as_double() ==
          doctest::Approx(0.9));
}

TEST_CASE("prop.generate and prop.sheet rejects ai.look at /ai/look") {
    HookHarness h("prop_rejects_ai_look");
    make_crate_recipe(h.session);

    const command::Reply gen_reply = h.session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "export": ["recipe"],
        "ai": {"look": true}
    })"));
    CHECK_FALSE(gen_reply.ok);
    CHECK(gen_reply.message.find("/ai/look") != std::string::npos);

    const command::Reply sheet_reply = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "ai": {"look": true}
    })"));
    CHECK_FALSE(sheet_reply.ok);
    CHECK(sheet_reply.message.find("/ai/look") != std::string::npos);
}

TEST_CASE("prop.generate with brief-only ai.model writes glb, recipe, prefab, and 2d views") {
    HookHarness h("prop_ai_model_brief");
    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            (h.workspace.project / "storyboard/style.json").string(),
            R"({"format": 1, "entries": {"budget/props": {"name": "Props", "links": ["props"], "triangles": 1300}}})")
            .ok());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "Relic",
        "brief": "a stone obelisk",
        "ai": {"model": {"generator": "test", "review": 0}}
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);

    const fs::path glb_file = h.workspace.project / "props/relic.glb";
    const fs::path recipe_file = h.workspace.project / "props/relic.model.json";
    const fs::path prefab_file = h.workspace.project / "props/relic.prefab.json";
    const fs::path side_file = h.workspace.project / "props/relic.side.png";
    const fs::path prefab_2d_file = h.workspace.project / "props/relic_2d.prefab.json";
    REQUIRE(fs::exists(glb_file));
    REQUIRE(fs::exists(recipe_file));
    REQUIRE(fs::exists(prefab_file));
    REQUIRE(fs::exists(side_file));
    REQUIRE(fs::exists(prefab_2d_file));

    const std::string glb_bytes = slash::platform::read_file(glb_file.string()).value();
    auto loaded_glb = scene3d::load_model(glb_bytes, "props/relic.glb", {});
    REQUIRE_MESSAGE(loaded_glb.ok(), (loaded_glb.ok() ? "" : loaded_glb.error().message));
    const std::size_t glb_triangles = scene3d::summarize(loaded_glb.value()).triangles;
    CHECK(glb_triangles > 0);
    CHECK(glb_triangles <= 1300);
    const scene3d::ModelSummary summary = scene3d::summarize(loaded_glb.value());
    CHECK(summary.pivot.y == doctest::Approx(0.0F).epsilon(0.02));
    CHECK(!summary.collision.empty());

    const std::string recipe_text = slash::platform::read_file(recipe_file.string()).value();
    const json::Value recipe_doc = parse_json(recipe_text);
    CHECK(recipe_doc.find("format")->as_int() == 1);
    REQUIRE(recipe_doc.find("parts") != nullptr);
    REQUIRE(recipe_doc.find("parts")->as_array().size() == 1);
    CHECK(recipe_doc.find("parts")->as_array()[0].find("name")->as_string() == "mesh");
    CHECK(recipe_doc.find("parts")->as_array()[0].find("model")->as_string() == "props/relic.glb");
    REQUIRE(recipe_doc.find("points") != nullptr);
    CHECK(recipe_doc.find("points")->as_array().size() == 2);
    REQUIRE(recipe_doc.find("checks") != nullptr);
    REQUIRE(recipe_doc.find("checks")->find("size") != nullptr);

    const auto reader = [&](std::string_view path) -> slash::Result<std::string> {
        return slash::platform::read_file((h.workspace.project / path).string());
    };
    const auto part_loader = [&](std::string_view path) -> slash::Result<scene3d::Model> {
        auto bytes = reader(path);
        if (!bytes) {
            return bytes.error();
        }
        return scene3d::load_model(bytes.value(), path, reader);
    };
    auto built = scene3d::build_model_recipe(recipe_doc, part_loader, reader);
    REQUIRE_MESSAGE(built.ok(), (built.ok() ? "" : built.error().message));
    CHECK(scene3d::summarize(built.value()).triangles == glb_triangles);

    const std::string prefab_text = slash::platform::read_file(prefab_file.string()).value();
    CHECK(prefab_text.find("props/relic.glb") != std::string::npos);

    const render::Image side = read_png_file(side_file);
    CHECK(side.width > 0);
    CHECK(side.height > 0);
    CHECK(reply.value.find("recipe")->as_string() == "props/relic.model.json");
    const json::Value* ai = reply.value.find("ai");
    REQUIRE(ai != nullptr);
    const json::Value* model_asset = ai->find("model_asset");
    REQUIRE(model_asset != nullptr);
    CHECK(!model_asset->as_string().empty());
}

TEST_CASE("prop.generate crate with ai.model keeps crate recipe and uses cleaned glb") {
    HookHarness h("prop_ai_model_crate");
    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            (h.workspace.project / "storyboard/style.json").string(),
            R"({"format": 1, "entries": {"budget/props": {"name": "Props", "links": ["props/aicrate.glb"], "triangles": 500}}})")
            .ok());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "AiCrate",
        "kind": "crate",
        "brief": "a heavy crate",
        "ai": {"model": {"generator": "test", "review": 0}}
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);

    const fs::path glb_file = h.workspace.project / "props/aicrate.glb";
    const fs::path recipe_file = h.workspace.project / "props/aicrate.model.json";
    const fs::path prefab_file = h.workspace.project / "props/aicrate.prefab.json";
    const fs::path side_file = h.workspace.project / "props/aicrate.side.png";
    REQUIRE(fs::exists(glb_file));
    REQUIRE(fs::exists(recipe_file));
    REQUIRE(fs::exists(prefab_file));
    REQUIRE(fs::exists(side_file));

    const json::Value recipe_doc =
        parse_json(slash::platform::read_file(recipe_file.string()).value());
    REQUIRE(recipe_doc.find("prop") != nullptr);
    CHECK(recipe_doc.find("prop")->find("kind")->as_string() == "crate");
    REQUIRE(recipe_doc.find("parts") != nullptr);
    CHECK(recipe_doc.find("parts")->as_array().size() > 1);
    CHECK(recipe_doc.find("parts")->as_array()[0].find("model") == nullptr);

    const std::string glb_bytes = slash::platform::read_file(glb_file.string()).value();
    auto loaded_glb = scene3d::load_model(glb_bytes, "props/aicrate.glb", {});
    REQUIRE_MESSAGE(loaded_glb.ok(), (loaded_glb.ok() ? "" : loaded_glb.error().message));
    const scene3d::ModelSummary summary = scene3d::summarize(loaded_glb.value());
    CHECK(summary.triangles > 0);
    CHECK(summary.triangles <= 500);
    CHECK(summary.pivot.y == doctest::Approx(0.0F).epsilon(0.02));
    CHECK(!summary.collision.empty());

    const std::string prefab_text = slash::platform::read_file(prefab_file.string()).value();
    CHECK(prefab_text.find("props/aicrate.glb") != std::string::npos);

    const render::Image side = read_png_file(side_file);
    CHECK(side.width > 0);
    CHECK(side.height > 0);
}

TEST_CASE("ai.model rejects missing library, missing brief, dry run writes, and sheet commands") {
    GeneratorsGuard guard;
    command::clear_generators();
    TempWorkspace ws("ai_model_no_library");
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry registry;
    command::register_builtin_commands(registry);
    command::Session no_lib(components, registry,
                            command::SessionOptions{
                                .project_root = ws.project.string(),
                                .write_files = true,
                            });

    const command::Reply missing_lib = no_lib.call("prop.generate", parse_json(R"({
        "name": "Relic",
        "brief": "a stone obelisk",
        "ai": {"model": true}
    })"));
    CHECK_FALSE(missing_lib.ok);
    CHECK(missing_lib.message.find("AI refinement needs the asset library's commands") !=
          std::string::npos);
    const json::Value* missing_lib_path = missing_lib.data.find("path");
    REQUIRE(missing_lib_path != nullptr);
    CHECK(missing_lib_path->as_string() == "/ai");
    CHECK_FALSE(fs::exists(ws.project / "props/relic.model.json"));
    CHECK_FALSE(fs::exists(ws.project / "props/relic.glb"));

    HookHarness h("ai_model_rejects");
    make_crate_recipe(h.session);

    const command::Reply missing_brief = h.session.call("prop.generate", parse_json(R"({
        "name": "Empty",
        "ai": {"model": true}
    })"));
    CHECK_FALSE(missing_brief.ok);
    const json::Value* missing_brief_path = missing_brief.data.find("path");
    REQUIRE(missing_brief_path != nullptr);
    CHECK(missing_brief_path->as_string() == "/ai/model");

    const command::Reply prop_sheet_reply = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "ai": {"model": true}
    })"));
    CHECK_FALSE(prop_sheet_reply.ok);
    CHECK(prop_sheet_reply.message.find("/ai/model") != std::string::npos);

    write_character_project(h.workspace);
    const command::Reply char_sheet_reply = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "ai": {"model": true}
    })"));
    CHECK_FALSE(char_sheet_reply.ok);
    CHECK(char_sheet_reply.message.find("/ai/model") != std::string::npos);

    const command::Reply dry = h.session.call("prop.generate", parse_json(R"({
        "name": "DryRelic",
        "brief": "a stone obelisk",
        "dry_run": true,
        "ai": {"model": {"generator": "test", "review": 0}}
    })"));
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK_FALSE(fs::exists(h.workspace.project / "props/dryrelic.glb"));
    CHECK_FALSE(fs::exists(h.workspace.project / "props/dryrelic.model.json"));
    const library::Library lib(h.workspace.lib_dir.string());
    auto all = lib.all();
    REQUIRE(all.ok());
    CHECK(all.value().empty());

    REQUIRE(slash::platform::create_directories(h.workspace.project.string() + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            (h.workspace.project / "storyboard/style.json").string(),
            R"({"format": 1, "entries": {"budget/tight": {"name": "Tight", "links": ["props/tight.glb"], "triangles": 200}}})")
            .ok());
    const command::Reply over_budget = h.session.call("prop.generate", parse_json(R"({
        "name": "Tight",
        "brief": "a stone obelisk",
        "ai": {"model": {"generator": "test", "review": 0}}
    })"));
    CHECK_FALSE(over_budget.ok);
    CHECK(over_budget.message.find("budget/tight") != std::string::npos);
    const json::Value* budget_path = over_budget.data.find("path");
    REQUIRE(budget_path != nullptr);
    CHECK(budget_path->as_string() == "/ai/model/triangles");

    const command::Reply paint_conflict = h.session.call("prop.generate", parse_json(R"({
        "name": "PaintModel",
        "kind": "crate",
        "brief": "a crate",
        "ai": {"model": true, "paint": true}
    })"));
    CHECK_FALSE(paint_conflict.ok);
    CHECK(paint_conflict.data.find("path")->as_string() == "/ai/paint");

    const command::Reply variant_conflict = h.session.call("prop.generate", parse_json(R"({
        "name": "VariantModel",
        "kind": "crate",
        "brief": "a crate",
        "variants": ["broken"],
        "ai": {"model": true}
    })"));
    CHECK_FALSE(variant_conflict.ok);
    CHECK(variant_conflict.data.find("path")->as_string() == "/variants");

    const command::Reply save_kind_conflict = h.session.call("prop.generate", parse_json(R"({
        "name": "SavedRelic",
        "brief": "a stone obelisk",
        "save_kind": "relic",
        "ai": {"model": true}
    })"));
    CHECK_FALSE(save_kind_conflict.ok);
    CHECK(save_kind_conflict.data.find("path")->as_string() == "/save_kind");
}

TEST_CASE("prop.generate with library: true keeps supported files and skips sidecars") {
    HookHarness h("prop_library_true");

    const command::Reply plain = h.session.call("prop.generate", parse_json(R"({
        "name": "PlainCrate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "glb"]
    })"));
    REQUIRE_MESSAGE(plain.ok, plain.message);
    for (const json::Value& entry : plain.value.find("files")->as_array()) {
        CHECK(entry.find("asset") == nullptr);
    }
    const library::Library lib(h.workspace.lib_dir.string());
    auto before = lib.all();
    REQUIRE(before.ok());
    CHECK(before.value().empty());

    const command::Reply reply = h.session.call("prop.generate", parse_json(R"({
        "name": "Crate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "glb", "prefab", "sprites", "prefab_2d"],
        "two_d": {"views": ["side"], "pixels_per_meter": 32},
        "library": true
    })"));
    REQUIRE_MESSAGE(reply.ok, reply.message);

    const json::Value* files = reply.value.find("files");
    REQUIRE(files != nullptr);
    REQUIRE(files->is_array());
    std::string glb_asset_id;
    int kept_supported = 0;
    int skipped_sidecars = 0;
    for (const json::Value& entry : files->as_array()) {
        const std::string path = entry.find("path")->as_string();
        const json::Value* asset = entry.find("asset");
        const bool supported = path.ends_with(".model.json") || path.ends_with(".glb") ||
                               path.ends_with(".png") || path.ends_with(".standard_material.json");
        if (supported) {
            REQUIRE_MESSAGE(asset != nullptr, path);
            REQUIRE(asset->is_string());
            CHECK(!asset->as_string().empty());
            ++kept_supported;
            if (path.ends_with(".glb")) {
                glb_asset_id = asset->as_string();
            }
        } else {
            CHECK_MESSAGE(asset == nullptr, path);
            ++skipped_sidecars;
        }
    }
    CHECK(kept_supported >= 4);
    CHECK(skipped_sidecars == 2);
    REQUIRE(!glb_asset_id.empty());

    command::Reply search = h.session.call("asset.search", parse_json(R"({"text": "crate"})"));
    REQUIRE_MESSAGE(search.ok, search.message);
    CHECK(has_id_prefix(search.value, glb_asset_id));
}

TEST_CASE("prop.generate dry_run with library: true keeps nothing") {
    HookHarness h("prop_library_dry_run");

    const library::Library lib(h.workspace.lib_dir.string());
    auto before = lib.all();
    REQUIRE(before.ok());
    const std::size_t count_before = before.value().size();

    const command::Reply dry = h.session.call("prop.generate", parse_json(R"({
        "name": "DryCrate",
        "kind": "crate",
        "seed": 1,
        "export": ["recipe", "glb", "prefab"],
        "dry_run": true,
        "library": true
    })"));
    REQUIRE_MESSAGE(dry.ok, dry.message);
    const json::Value* inner = dry.value.find("result");
    REQUIRE(inner != nullptr);
    const json::Value* files = inner->find("files");
    REQUIRE(files != nullptr);
    REQUIRE(files->is_array());
    CHECK(!files->as_array().empty());
    for (const json::Value& entry : files->as_array()) {
        CHECK(entry.find("asset") == nullptr);
    }

    auto after = lib.all();
    REQUIRE(after.ok());
    CHECK(after.value().size() == count_before);
    CHECK_FALSE(fs::exists(h.workspace.project / "props/drycrate.model.json"));
}

TEST_CASE("prop.sheet and character.sheet with library: true keep generated pngs") {
    HookHarness h("sheets_library_true");
    make_crate_recipe(h.session);

    const command::Reply prop_sheet = h.session.call("prop.sheet", parse_json(R"({
        "recipe": "props/crate.model.json",
        "size": [256, 256],
        "views": ["palette"],
        "library": true
    })"));
    REQUIRE_MESSAGE(prop_sheet.ok, prop_sheet.message);
    const json::Value* prop_files = prop_sheet.value.find("files");
    REQUIRE(prop_files != nullptr);
    REQUIRE(prop_files->as_array().size() == 1);
    const json::Value* prop_asset = prop_files->as_array()[0].find("asset");
    REQUIRE(prop_asset != nullptr);
    REQUIRE(prop_asset->is_string());
    CHECK(!prop_asset->as_string().empty());

    command::Reply find_crate = h.session.call("asset.search", parse_json(R"({"text": "crate"})"));
    REQUIRE_MESSAGE(find_crate.ok, find_crate.message);
    CHECK(has_id_prefix(find_crate.value, prop_asset->as_string()));

    write_character_project(h.workspace);
    const command::Reply char_sheet = h.session.call("character.sheet", parse_json(R"({
        "recipe": "characters/mira.character.json",
        "size": [256, 256],
        "views": ["palette"],
        "export": ["sheet", "sprites"],
        "sprites": {"animations": ["idle"], "frames": 2, "cell": 32},
        "library": true
    })"));
    REQUIRE_MESSAGE(char_sheet.ok, char_sheet.message);
    const json::Value* char_files = char_sheet.value.find("files");
    REQUIRE(char_files != nullptr);
    REQUIRE(char_files->as_array().size() == 3);
    std::string sheet_asset_id;
    std::string sprites_asset_id;
    for (const json::Value& entry : char_files->as_array()) {
        const std::string path = entry.find("path")->as_string();
        const json::Value* asset = entry.find("asset");
        if (path.ends_with(".sheet.png")) {
            REQUIRE(asset != nullptr);
            sheet_asset_id = asset->as_string();
            CHECK(!sheet_asset_id.empty());
        } else if (path.ends_with(".png")) {
            REQUIRE(asset != nullptr);
            sprites_asset_id = asset->as_string();
            CHECK(!sprites_asset_id.empty());
        } else {
            CHECK(path.ends_with(".frames.json"));
            CHECK(asset == nullptr);
        }
    }
    REQUIRE(!sheet_asset_id.empty());
    REQUIRE(!sprites_asset_id.empty());

    command::Reply find_mira = h.session.call("asset.search", parse_json(R"({"text": "mira"})"));
    REQUIRE_MESSAGE(find_mira.ok, find_mira.message);
    CHECK(has_id_prefix(find_mira.value, sheet_asset_id));
    CHECK(has_id_prefix(find_mira.value, sprites_asset_id));
}

TEST_CASE("library: true fails at /library without library commands and stages nothing") {
    GeneratorsGuard guard;
    command::clear_generators();
    TempWorkspace ws("library_unregistered");
    std::error_code error;
    fs::create_directories(ws.project / "characters", error);
    REQUIRE_FALSE(error);
    REQUIRE(slash::platform::write_file((ws.project / "characters/mira.character.json").string(),
                                        kTestCharacter)
                .ok());

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry registry;
    command::register_builtin_commands(registry);
    command::Session session(components, registry,
                             command::SessionOptions{
                                 .project_root = ws.project.string(),
                                 .write_files = true,
                             });

    make_crate_recipe(session);
    const auto expect_library_error = [&](std::string_view name, std::string_view params) {
        const command::Reply reply = session.call(name, parse_json(params));
        CHECK_FALSE(reply.ok);
        CHECK(reply.message.find("keeping generated files needs the asset library's commands") !=
              std::string::npos);
        const json::Value* path = reply.data.find("path");
        REQUIRE(path != nullptr);
        CHECK(path->as_string() == "/library");
    };

    expect_library_error("prop.generate", R"({
        "name": "Box",
        "kind": "crate",
        "export": ["recipe"],
        "library": true
    })");
    CHECK_FALSE(fs::exists(ws.project / "props/box.model.json"));

    expect_library_error("prop.sheet", R"({
        "recipe": "props/crate.model.json",
        "size": [256, 256],
        "views": ["palette"],
        "library": true
    })");
    CHECK_FALSE(fs::exists(ws.project / "props/crate.sheet.png"));

    expect_library_error("character.sheet", R"({
        "recipe": "characters/mira.character.json",
        "size": [256, 256],
        "views": ["palette"],
        "export": ["sheet"],
        "library": true
    })");
    CHECK_FALSE(fs::exists(ws.project / "characters/mira.sheet.png"));
}
