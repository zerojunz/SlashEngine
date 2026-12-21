#include "blocks.hpp"

#include "slash/ai/commands.hpp"
#include "slash/canvas/bitmap.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace render = slash::render;
namespace fs = std::filesystem;

namespace {

render::Image blank(std::uint32_t width, std::uint32_t height) {
    render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.assign(static_cast<std::size_t>(width) * height * 4, 0);
    return image;
}

void fill(render::Image& image, int left, int top, int width, int height, canvas::Rgba color) {
    for (int y = top; y < top + height; ++y) {
        for (int x = left; x < left + width; ++x) {
            const std::size_t at =
                (static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4;
            for (std::size_t c = 0; c < 4; ++c) {
                image.pixels[at + c] = color[c];
            }
        }
    }
}

canvas::Rgba pixel(const render::Image& image, int x, int y) {
    const std::size_t at =
        (static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

constexpr canvas::Rgba kInk{20, 20, 30, 255};
constexpr canvas::Rgba kRed{200, 40, 40, 255};

render::Image figure(int x, int width = 12, int height = 10) {
    render::Image image =
        blank(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
    fill(image, x, 2, 6, 8, kInk);
    fill(image, x + 1, 3, 4, 6, kRed);
    return image;
}

render::Image box(int left, int top, int width, int height, canvas::Rgba inner = kRed) {
    render::Image image = blank(48, 40);
    fill(image, left, top, width, height, kInk);
    fill(image, left + 1, top + 1, width - 2, height - 2, inner);
    return image;
}

json::Value parse(std::string_view text) {
    auto value = json::parse(text);
    REQUIRE_MESSAGE(value.ok(), std::string(text));
    return std::move(value).value();
}

struct Engine {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Engine(const fs::path& root) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        slash::ai::register_commands(commands);
        slash::library::register_commands(commands);
        session = std::make_unique<command::Session>(
            components, commands,
            command::SessionOptions{.project_root = (root / "project").string(),
                                    .capture_logs = false,
                                    .library_dir = (root / "library").string()});
    }

    json::Value call(std::string_view name, std::string_view params) const {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return reply.value;
    }

    command::Reply fail(std::string_view name, std::string_view params) const {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_FALSE(reply.ok);
        return reply;
    }
};

fs::path fresh(std::string_view name) {
    const fs::path root = fs::absolute(name);
    fs::remove_all(root);
    fs::create_directories(root / "project");
    fs::create_directories(root / "library");
    REQUIRE(slash::platform::write_file((root / "project" / "project.json").string(),
                                        R"({"format": 1, "name": "Sprite test"})")
                .ok());
    return root;
}

void save_png(const fs::path& path, const render::Image& image) {
    fs::create_directories(path.parent_path());
    auto png = render::encode_png(image);
    REQUIRE(png.ok());
    REQUIRE(slash::platform::write_file(path.string(), png.value()).ok());
}

}

TEST_CASE("slice_sheet cuts cells and pack_frames lays them out on their bottoms") {
    render::Image sheet = blank(24, 10);
    fill(sheet, 2, 2, 4, 8, kRed);
    fill(sheet, 14, 4, 4, 6, kRed);
    auto cells = canvas::slice_sheet(sheet, 2, 1, true);
    REQUIRE(cells.ok());
    REQUIRE(cells.value().size() == 2);
    CHECK(cells.value()[1].width == 12);
    CHECK(pixel(cells.value()[1], 2, 4) == kRed);
    CHECK_FALSE(canvas::slice_sheet(sheet, 5, 1, true).ok());

    auto three = canvas::slice_sheet(blank(36, 10), 3, 1, false);
    REQUIRE(three.ok());
    CHECK(three.value().size() == 3);
    CHECK_FALSE(canvas::slice_sheet(blank(36, 10), 3, 1, true).ok());

    render::Image small = blank(4, 4);
    fill(small, 0, 0, 4, 4, kInk);
    auto packed = canvas::pack_frames({figure(3), small, figure(3)}, 0);
    REQUIRE(packed.ok());
    CHECK(packed.value().columns == 2);
    CHECK(packed.value().rows == 2);
    CHECK(packed.value().cell_width == 12);
    CHECK(packed.value().cell_height == 10);
    CHECK(packed.value().atlas.width == 24);
    CHECK(pixel(packed.value().atlas, 12 + 4, 6) == kInk);
    CHECK(pixel(packed.value().atlas, 12 + 4, 5)[3] == 0);
}

TEST_CASE("palette and outline hold a frame to its reference") {
    const render::Image reference = figure(3);
    const std::vector<canvas::Rgba> palette = canvas::palette_of(reference, 32);
    REQUIRE(palette.size() == 2);
    CHECK(palette[0] == kInk);
    const std::optional<canvas::Rgba> outline = canvas::outline_of(reference);
    REQUIRE(outline.has_value());
    CHECK(*outline == kInk);
    CHECK(canvas::hex_color(*outline) == "#14141e");

    render::Image frame = blank(12, 10);
    fill(frame, 4, 2, 6, 8, canvas::Rgba{190, 60, 50, 200});
    fill(frame, 3, 2, 1, 8, canvas::Rgba{190, 60, 50, 60});
    canvas::quantize(frame, palette);
    canvas::draw_outline(frame, *outline);
    CHECK(pixel(frame, 3, 5)[3] == 0);
    CHECK(pixel(frame, 4, 5) == kInk);
    CHECK(pixel(frame, 6, 5) == kRed);

    render::Image plain = blank(4, 4);
    fill(plain, 0, 0, 2, 4, kRed);
    fill(plain, 2, 0, 2, 4, kInk);
    CHECK_FALSE(canvas::outline_of(plain).has_value());
}

TEST_CASE("check_frames flags jumps, new figures, size changes, drift and empty frames") {
    const canvas::SheetCheck steady = canvas::check_frames({figure(3), figure(4), figure(3)}, true);
    CHECK(steady.issues.empty());
    CHECK(steady.colors == 2);
    CHECK(steady.min_iou > 0.6);
    CHECK(steady.max_jump == doctest::Approx(1.0));

    const canvas::SheetCheck bad =
        canvas::check_frames({box(4, 10, 30, 30), box(12, 10, 30, 30), box(12, 22, 30, 18),
                              box(12, 22, 30, 18, canvas::Rgba{40, 200, 40, 255}), blank(48, 40)},
                             false);
    std::vector<std::string> kinds;
    for (const canvas::FrameIssue& issue : bad.issues) {
        kinds.push_back(std::to_string(issue.frame) + " " + issue.kind);
    }
    CHECK(kinds == std::vector<std::string>{"1 jump", "2 size", "3 palette", "4 empty"});
    CHECK(bad.max_size_change == doctest::Approx(0.4));

    const canvas::SheetCheck apart =
        canvas::check_frames({box(0, 10, 20, 30), box(28, 10, 20, 30)}, false);
    json::Value out = canvas::to_json(apart);
    CHECK(out["consistent"] == false);
    CHECK(out["min_iou"] == 0.0);
    CHECK(out["issues"].as_array()[0]["message"] ==
          "frame 1 after frame 0: the shapes overlap by 0%; a new pose or a new figure");
    CHECK(out["issues"].as_array()[1]["kind"] == "jump");
}

TEST_CASE("sprite.sheet slices and lists frames into an atlas and a .frames.json") {
    const fs::path root = fresh("sprite_sheet_slice");
    render::Image sheet = blank(36, 10);
    for (int i = 0; i < 3; ++i) {
        fill(sheet, i * 12 + 3 + i % 2, 2, 6, 8, kInk);
    }
    save_png(root / "project" / "art" / "walk_sheet.png", sheet);
    save_png(root / "project" / "art" / "jump0.png", figure(3));
    save_png(root / "project" / "art" / "jump1.png", figure(3, 12, 12));
    const Engine engine(root);

    json::Value made =
        engine.call("sprite.sheet", R"({"path": "sprites/hero.png", "animation": "walk", "fps": 10,
                            "sheet": {"path": "art/walk_sheet.png", "cell_width": 12,
                                      "cell_height": 10}})");
    CHECK(made["frames_file"] == "sprites/hero.frames.json");
    CHECK(made["frames"] == 3);
    CHECK(made["columns"] == 2);
    CHECK(made["rows"] == 2);
    CHECK(made["check"]["consistent"] == true);
    CHECK(fs::exists(root / "project" / "sprites" / "hero.png"));

    made = engine.call("sprite.sheet",
                       R"({"path": "sprites/hero_jump.png", "animation": "jump", "loop": false,
                           "frames_file": "sprites/hero.frames.json",
                           "frames": ["art/jump0.png", "art/jump1.png"]})");
    CHECK(made["cell"] == parse("[12, 12]"));
    auto text =
        slash::platform::read_file((root / "project" / "sprites" / "hero.frames.json").string());
    REQUIRE(text.ok());
    CHECK(parse(text.value()) == parse(R"({
        "animations": {
          "jump": {"fps": 8, "hframes": 2, "loop": false, "texture": "sprites/hero_jump.png",
                   "vframes": 1},
          "walk": {"fps": 10, "frames": [0, 1, 2], "hframes": 2, "texture": "sprites/hero.png",
                   "vframes": 2}
        },
        "format": 1
    })"));

    json::Value checked = engine.call("sprite.check", R"({"path": "sprites/hero.frames.json"})");
    CHECK(checked["animations"]["walk"]["frames"] == 3);
    CHECK(checked["animations"]["walk"]["issues"].as_array().empty());
    CHECK(checked["animations"]["jump"]["cell"] == parse("[12, 12]"));
    engine.fail("sprite.check", R"({"path": "sprites/hero.frames.json", "animation": "run"})");
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a"})");
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a",
                                     "sheet": {"path": "art/walk_sheet.png", "columns": 5,
                                               "rows": 1}})");
}

TEST_CASE("sprite.sheet slices a compressed BC7 KTX2 sheet") {
    const fs::path root = fresh("sprite_sheet_ktx2");
    render::Image sheet{.width = 8, .height = 8, .pixels = {}};
    sheet.block_format = render::TextureFormat::Bc7;
    sheet.blocks = slash::test::quadrant_blocks(
        render::TextureFormat::Bc7,
        {{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}}});
    auto ktx2 = render::encode_ktx2(sheet);
    REQUIRE(ktx2.ok());
    const fs::path file = root / "project" / "art" / "sheet.ktx2";
    REQUIRE(slash::platform::create_directories(file.parent_path().string()).ok());
    REQUIRE(slash::platform::write_file(file.string(), ktx2.value()).ok());
    const Engine engine(root);
    json::Value made =
        engine.call("sprite.sheet", R"({"path": "sprites/ktx2.png", "animation": "quad",
                            "sheet": {"path": "art/sheet.ktx2", "columns": 2, "rows": 2}})");
    CHECK(made["frames"] == 4);
    CHECK(made["cell"] == parse("[4, 4]"));
    json::Value checked = engine.call("sprite.check", R"({"path": "sprites/ktx2.frames.json"})");
    CHECK(checked["animations"]["quad"]["frames"] == 4);
}

TEST_CASE("sprite.sheet generates frames from a reference with the asset library") {
    const fs::path root = fresh("sprite_sheet_generate");
    const Engine engine(root);
    const std::string reference =
        engine
            .call("asset.generate",
                  R"({"prompt": "slime", "generator": "test", "width": 16})")["id"]
            .as_string();
    json::Value made = engine.call(
        "sprite.sheet", R"({"path": "sprites/slime.png", "animation": "wobble",
                            "generate": {"reference": ")" +
                            reference + R"(", "prompts": ["squash", "mirror", "squash"]}})");
    CHECK(made["frames"] == 3);
    REQUIRE(made["generated"].as_array().size() == 3);
    CHECK(made["generated"].as_array()[0] != made["generated"].as_array()[1]);
    CHECK(made["check"]["colors"].as_int() <= made["palette"].as_int());
    json::Value parent = engine.call(
        "asset.info", R"({"id": ")" + made["generated"].as_array()[1].as_string() + R"("})");
    CHECK(parent["parent"] == made["generated"].as_array()[0]);
    CHECK(fs::exists(root / "project" / "sprites" / "slime.frames.json"));
}

TEST_CASE("sprite.sheet refuses a sheet that gives only half of each pair of cell sizes") {
    const fs::path root = fresh("sprite_sheet_half_pairs");
    save_png(root / "project" / "art" / "walk_sheet.png", blank(36, 10));
    const Engine engine(root);
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a",
                                     "sheet": {"path": "art/walk_sheet.png", "cell_width": 12,
                                               "rows": 2}})");
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a",
                                     "sheet": {"path": "art/walk_sheet.png", "columns": 3,
                                               "cell_height": 10}})");
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a",
                                     "sheet": {"path": "art/walk_sheet.png", "cell_width": 12}})");
    engine.fail("sprite.sheet", R"({"path": "sprites/x.png", "animation": "a",
                                     "sheet": {"path": "art/walk_sheet.png", "columns": 3}})");
}

namespace {

double signed_area(const std::vector<slash::Vec2>& polygon) {
    double sum = 0.0;
    const std::size_t n = polygon.size();
    for (std::size_t i = 0; i < n; ++i) {
        const slash::Vec2& a = polygon[i];
        const slash::Vec2& b = polygon[(i + 1) % n];
        sum += static_cast<double>(a.x) * static_cast<double>(b.y) -
               static_cast<double>(b.x) * static_cast<double>(a.y);
    }
    return 0.5 * sum;
}

bool same_cyclic(const std::vector<slash::Vec2>& actual, const std::vector<slash::Vec2>& expected) {
    if (actual.size() != expected.size()) {
        return false;
    }
    const std::size_t n = actual.size();
    for (std::size_t shift = 0; shift < n; ++shift) {
        bool match = true;
        for (std::size_t i = 0; i < n; ++i) {
            const slash::Vec2& a = actual[(i + shift) % n];
            const slash::Vec2& e = expected[i];
            if (std::abs(static_cast<double>(a.x) - static_cast<double>(e.x)) > 1e-4 ||
                std::abs(static_cast<double>(a.y) - static_cast<double>(e.y)) > 1e-4) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

}

TEST_CASE("opaque_to_polygons traces square, L shape, blobs, empty, disc and edge cases") {
    {
        render::Image image = blank(20, 20);
        fill(image, 5, 5, 10, 10, kRed);
        const auto polygons = canvas::opaque_to_polygons(image);
        REQUIRE(polygons.size() == 1);
        CHECK(polygons[0].size() == 4);
        CHECK(same_cyclic(polygons[0], {{5, 5}, {5, 15}, {15, 15}, {15, 5}}));
        CHECK(signed_area(polygons[0]) == doctest::Approx(-100.0));
    }

    {
        render::Image image = blank(20, 20);
        fill(image, 4, 4, 12, 12, kRed);
        fill(image, 10, 4, 6, 6, canvas::Rgba{0, 0, 0, 0});
        const auto polygons = canvas::opaque_to_polygons(image);
        REQUIRE(polygons.size() == 1);
        CHECK(polygons[0].size() == 6);
        CHECK(signed_area(polygons[0]) == doctest::Approx(-108.0));
    }

    {
        render::Image image = blank(30, 20);
        fill(image, 2, 2, 4, 4, kRed);
        fill(image, 12, 4, 10, 10, kRed);
        const auto polygons = canvas::opaque_to_polygons(image);
        REQUIRE(polygons.size() == 2);
        CHECK(signed_area(polygons[0]) == doctest::Approx(-100.0));
        CHECK(signed_area(polygons[1]) == doctest::Approx(-16.0));
    }

    {
        CHECK(canvas::opaque_to_polygons(blank(16, 16)).empty());
        const render::Image zero;
        CHECK(canvas::opaque_to_polygons(zero).empty());
    }

    {
        constexpr int kSize = 80;
        constexpr double kRadius = 30.0;
        constexpr double kCenter = 40.0;
        render::Image image = blank(kSize, kSize);
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const double dx = static_cast<double>(x) + 0.5 - kCenter;
                const double dy = static_cast<double>(y) + 0.5 - kCenter;
                if (dx * dx + dy * dy <= kRadius * kRadius) {
                    fill(image, x, y, 1, 1, kRed);
                }
            }
        }
        const auto polygons = canvas::opaque_to_polygons(image, 2.0F);
        REQUIRE(polygons.size() == 1);
        const double area = signed_area(polygons[0]);
        CHECK(area < 0.0);
        const double expected = std::numbers::pi * kRadius * kRadius;
        CHECK(std::abs(-area - expected) <= 0.05 * expected);
        for (const slash::Vec2& p : polygons[0]) {
            CHECK(p.x >= 0.0F);
            CHECK(p.x <= static_cast<slash::real_t>(kSize));
            CHECK(p.y >= 0.0F);
            CHECK(p.y <= static_cast<slash::real_t>(kSize));
        }
    }

    {
        render::Image single = blank(10, 10);
        fill(single, 3, 4, 1, 1, kRed);
        const auto polygons = canvas::opaque_to_polygons(single);
        REQUIRE(polygons.size() == 1);
        CHECK(polygons[0].size() == 4);
        CHECK(same_cyclic(polygons[0], {{3, 4}, {3, 5}, {4, 5}, {4, 4}}));
        CHECK(signed_area(polygons[0]) == doctest::Approx(-1.0));
    }

    {
        render::Image border = blank(20, 20);
        fill(border, 0, 0, 10, 10, kRed);
        const auto polygons = canvas::opaque_to_polygons(border);
        REQUIRE(polygons.size() == 1);
        CHECK(polygons[0].size() == 4);
        CHECK(same_cyclic(polygons[0], {{0, 0}, {0, 10}, {10, 10}, {10, 0}}));
        CHECK(signed_area(polygons[0]) == doctest::Approx(-100.0));
    }
}
