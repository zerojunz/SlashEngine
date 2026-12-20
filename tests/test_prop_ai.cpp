#include "slash/canvas/sprite_sheet.hpp"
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

#include <algorithm>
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
