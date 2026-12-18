// The portrait module: the stage face.portrait draws on, and what the character sheet adds to it
// (whole bodies, the back, a clear background).
#include "../engine/command/src/portrait.hpp"
#include "../engine/command/src/sheet.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace command = slash::command;
namespace json = slash::json;
namespace portrait = slash::command::portrait;
namespace sheet = slash::command::sheet;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), text);
    return std::move(parsed).value();
}

// A knight in armor with a cape and a sword, and a farmer in a dress.
constexpr std::string_view kKnight = R"({"format": 1, "name": "Knight", "role": "player",
    "body": {"height": 1.9, "build": 0.8, "shoulders": 1.2, "skin": [0.62, 0.44, 0.31]},
    "hair": {"style": "short", "color": [0.06, 0.05, 0.05]},
    "face": {"beard": "short"},
    "clothing": [{"kind": "shirt", "color": [0.4, 0.1, 0.1]},
                 {"kind": "pants", "color": [0.2, 0.2, 0.25]},
                 {"kind": "boots", "color": [0.3, 0.3, 0.32], "material": "metal"},
                 {"kind": "armor", "color": [0.7, 0.7, 0.72], "material": "metal"},
                 {"kind": "cape", "color": [0.5, 0.05, 0.05], "cloth": true}],
    "props": [{"model": "sword.model.json", "point": "right_hand", "rotation": [1.5708, 0, 0]}]})";
constexpr std::string_view kFarmer = R"({"format": 1, "name": "Farmer",
    "body": {"height": 1.6, "build": 0.3, "hips": 1.1, "skin": [0.93, 0.76, 0.62]},
    "hair": {"style": "ponytail", "color": [0.85, 0.72, 0.45], "length": 0.7},
    "clothing": [{"kind": "dress", "color": [0.25, 0.5, 0.3], "length": 0.8, "loose": 0.4},
                 {"kind": "shoes", "color": [0.35, 0.22, 0.12], "material": "leather"},
                 {"kind": "hat", "color": [0.85, 0.75, 0.4], "length": 0.2}]})";
constexpr std::string_view kSword = R"({"format": 1,
    "materials": {"steel": {"albedo_color": [0.8, 0.8, 0.85, 1], "metallic": 1}},
    "parts": [{"name": "blade", "shape": "box", "size": [0.04, 0.9, 0.01],
               "position": [0, 0.45, 0], "material": "steel"}]})";

struct Project {
    std::string root;
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    Project(std::string name, const std::map<std::string, std::string_view>& files)
        : root(std::move(name)) {
        std::filesystem::remove_all(root);
        for (const auto& [file, text] : files) {
            const std::string path = root + "/" + file;
            REQUIRE(slash::platform::create_directories(
                        std::filesystem::path(path).parent_path().string())
                        .ok());
            REQUIRE(slash::platform::write_file(path, text).ok());
        }
        REQUIRE(slash::platform::write_file(root + "/main.scene.json",
                                            R"({"format": 1, "entities": {
              "camera": {"components": {"Transform3D": {"position": [0, 1, 4]},
                                        "Camera3D": {"current": true}}}}})")
                    .ok());
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
        ok("scene.open", R"({"path": "main.scene.json"})");
    }
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;
    Project(Project&&) = delete;
    Project& operator=(Project&&) = delete;
    ~Project() {
        session.reset();
        std::filesystem::remove_all(root);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    command::Reply call(std::string_view name, std::string_view params) {
        return session->call(name, parse(params));
    }
};

const std::map<std::string, std::string_view> kFiles{{"characters/knight.character.json", kKnight},
                                                     {"characters/farmer.character.json", kFarmer},
                                                     {"sword.model.json", kSword}};

// The first and last rows holding a pixel with alpha of 128 or more.
std::pair<int, int> opaque_rows(const slash::render::Image& image) {
    int top = -1;
    int bottom = -1;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            if (image.pixels[(((static_cast<std::size_t>(y) * image.width) + x) * 4) + 3] >= 128) {
                if (top < 0) {
                    top = static_cast<int>(y);
                }
                bottom = static_cast<int>(y);
                break;
            }
        }
    }
    return {top, bottom};
}

std::uint8_t alpha_at(const slash::render::Image& image, std::uint32_t x, std::uint32_t y) {
    return image.pixels[(((static_cast<std::size_t>(y) * image.width) + x) * 4) + 3];
}

constexpr const char* kFarmerPath = "characters/farmer.character.json";
constexpr slash::Vec2 kTall{256.0F, 512.0F};

slash::Result<slash::render::Image> draw_body(Project& project, float turn,
                                              slash::Vec4 background) {
    return portrait::draw(
        *project.session, kFarmerPath, {},
        [&](command::Session& stage) {
            return portrait::stage_3d(stage,
                                      {.recipe = kFarmerPath,
                                       .turn = turn,
                                       .framing = portrait::Framing::Body,
                                       .background = background},
                                      kTall);
        },
        kTall);
}

} // namespace

TEST_CASE("character sheet: a body view frames the whole character") {
    Project project("sheet_body_project", kFiles);
    auto image = draw_body(project, 0.0F, {0.0F, 0.0F, 0.0F, 0.0F});
    REQUIRE_MESSAGE(image.ok(), image.error().message);
    REQUIRE(image.value().width == 256);
    REQUIRE(image.value().height == 512);
    // Opaque rows span most of the height and stop short of both edges.
    const auto [top, bottom] = opaque_rows(image.value());
    CHECK(top > 0);
    CHECK(bottom < 511);
    CHECK(bottom - top > 400);
}

TEST_CASE("character sheet: a clear background stays clear") {
    Project project("sheet_clear_project", kFiles);
    auto image = draw_body(project, 0.0F, {0.0F, 0.0F, 0.0F, 0.0F});
    REQUIRE_MESSAGE(image.ok(), image.error().message);
    CHECK(alpha_at(image.value(), 0, 0) == 0);
    CHECK(alpha_at(image.value(), 255, 0) == 0);
    CHECK(alpha_at(image.value(), 0, 511) == 0);
    CHECK(alpha_at(image.value(), 255, 511) == 0);
    CHECK(alpha_at(image.value(), 128, 256) == 255);
    // A background with alpha still fills the frame.
    auto filled = draw_body(project, 0.0F, {0.2F, 0.3F, 0.4F, 1.0F});
    REQUIRE_MESSAGE(filled.ok(), filled.error().message);
    CHECK(alpha_at(filled.value(), 0, 0) == 255);
}

TEST_CASE("character sheet: a back view differs from the front") {
    Project project("sheet_back_project", kFiles);
    auto front = draw_body(project, 0.0F, {0.0F, 0.0F, 0.0F, 0.0F});
    auto back = draw_body(project, std::numbers::pi_v<float>, {0.0F, 0.0F, 0.0F, 0.0F});
    REQUIRE(front.ok());
    REQUIRE(back.ok());
    CHECK(front.value().pixels != back.value().pixels);
    // It is the same character, so it stands as tall in the frame.
    const auto [front_top, front_bottom] = opaque_rows(front.value());
    const auto [back_top, back_bottom] = opaque_rows(back.value());
    CHECK(std::abs(front_top - back_top) < 20);
    CHECK(std::abs(front_bottom - back_bottom) < 20);
}

TEST_CASE("character sheet: a 2D view keeps a clear background clear") {
    Project project("sheet_cutout_project", kFiles);
    const slash::Vec2 viewport{256.0F, 256.0F};
    auto image = portrait::draw(
        *project.session, kFarmerPath, {},
        [&](command::Session& stage) {
            return portrait::stage_2d(stage, kFarmerPath, 120.0F, true, {},
                                      {0.0F, 0.0F, 0.0F, 0.0F}, viewport, {0.0F, 0.8F});
        },
        viewport);
    REQUIRE_MESSAGE(image.ok(), image.error().message);
    CHECK(alpha_at(image.value(), 0, 0) == 0);
    // The body, 0.8 m up from the feet, is at the middle of the frame.
    CHECK(alpha_at(image.value(), 128, 128) == 255);
    auto filled = portrait::draw(
        *project.session, kFarmerPath, {},
        [&](command::Session& stage) {
            return portrait::stage_2d(stage, kFarmerPath, 120.0F, true, {},
                                      {0.2F, 0.3F, 0.4F, 1.0F}, viewport, {0.0F, 0.8F});
        },
        viewport);
    REQUIRE_MESSAGE(filled.ok(), filled.error().message);
    CHECK(alpha_at(filled.value(), 0, 0) == 255);
}

namespace {

std::uint8_t channel_at(const slash::render::Image& image, int x, int y, int channel) {
    return image
        .pixels[(((static_cast<std::size_t>(y) * image.width) + static_cast<std::size_t>(x)) * 4) +
                static_cast<std::size_t>(channel)];
}

slash::render::Image flat_image(std::uint32_t width, std::uint32_t height, std::uint8_t red,
                                std::uint8_t green, std::uint8_t blue, std::uint8_t alpha) {
    slash::render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        image.pixels[i] = red;
        image.pixels[i + 1] = green;
        image.pixels[i + 2] = blue;
        image.pixels[i + 3] = alpha;
    }
    return image;
}

} // namespace

TEST_CASE("character sheet: a blit fits an image into its rect") {
    sheet::Canvas canvas(100, 100, {1.0F, 1.0F, 1.0F, 1.0F});
    // A 10x20 image fitted into 100x100 is 50x100 and centered starts at x = 25.
    const sheet::Rect covered = canvas.blit(flat_image(10, 20, 255, 0, 0, 255), {0, 0, 100, 100});
    CHECK(covered.x == 25);
    CHECK(covered.y == 0);
    CHECK(covered.width == 50);
    CHECK(covered.height == 100);
    const slash::render::Image& out = canvas.image();
    // Inside the covered rect is the image, the rest the background.
    CHECK(channel_at(out, 25, 0, 0) >= 254);
    CHECK(channel_at(out, 25, 0, 1) <= 1);
    CHECK(channel_at(out, 74, 99, 0) >= 254);
    CHECK(channel_at(out, 74, 99, 1) <= 1);
    for (int channel = 0; channel < 3; ++channel) {
        CHECK(channel_at(out, 24, 50, channel) == 255);
        CHECK(channel_at(out, 75, 50, channel) == 255);
        CHECK(channel_at(out, 0, 0, channel) == 255);
        CHECK(channel_at(out, 99, 99, channel) == 255);
    }
}

TEST_CASE("character sheet: a blit blends its alpha over what is there") {
    sheet::Canvas canvas(10, 10, {1.0F, 1.0F, 1.0F, 1.0F});
    const sheet::Rect covered = canvas.blit(flat_image(4, 4, 255, 0, 0, 128), {0, 0, 10, 10});
    CHECK(covered.width == 10);
    CHECK(covered.height == 10);
    const slash::render::Image& out = canvas.image();
    for (const auto [x, y] : {std::pair{0, 0}, std::pair{5, 5}, std::pair{9, 9}}) {
        CHECK(channel_at(out, x, y, 0) == 255);
        CHECK(std::abs(static_cast<int>(channel_at(out, x, y, 1)) - 128) <= 1);
        CHECK(std::abs(static_cast<int>(channel_at(out, x, y, 2)) - 128) <= 1);
        CHECK(channel_at(out, x, y, 3) == 255);
    }
}

TEST_CASE("character sheet: a blit over a clear canvas leaves the rest clear") {
    sheet::Canvas canvas(10, 10, {0.0F, 0.0F, 0.0F, 0.0F});
    // A square image in a 5x10 rect is 5x5, standing on the rect's bottom edge.
    const sheet::Rect covered = canvas.blit(flat_image(4, 4, 255, 0, 0, 255), {0, 0, 5, 10});
    CHECK(covered.x == 0);
    CHECK(covered.y == 5);
    CHECK(covered.width == 5);
    CHECK(covered.height == 5);
    CHECK(channel_at(canvas.image(), 2, 7, 0) == 255);
    CHECK(channel_at(canvas.image(), 2, 7, 3) == 255);
    CHECK(channel_at(canvas.image(), 2, 2, 3) == 0);
    CHECK(channel_at(canvas.image(), 8, 7, 3) == 0);
    // Half-alpha red over clear stays red, half clear.
    sheet::Canvas half(10, 10, {0.0F, 0.0F, 0.0F, 0.0F});
    (void)half.blit(flat_image(4, 4, 255, 0, 0, 128), {0, 0, 10, 10});
    CHECK(channel_at(half.image(), 5, 5, 0) == 255);
    CHECK(channel_at(half.image(), 5, 5, 1) == 0);
    CHECK(channel_at(half.image(), 5, 5, 3) == 128);
}

TEST_CASE("character sheet: text draws in the project's fonts") {
    Project project("sheet_text_project", kFiles);
    sheet::Canvas first(240, 80, {0.0F, 0.0F, 0.0F, 1.0F});
    auto drawn = first.text(*project.session, "Knight", 8, 8, 32.0F, {1.0F, 1.0F, 1.0F, 1.0F});
    REQUIRE_MESSAGE(drawn.ok(), drawn.error().message);
    CHECK(drawn.value().x == 8);
    CHECK(drawn.value().y == 8);
    CHECK(drawn.value().width > 16);
    CHECK(drawn.value().height > 16);
    bool lit = false;
    for (int y = 8; y < 8 + drawn.value().height; ++y) {
        for (int x = 8; x < 8 + drawn.value().width; ++x) {
            if (channel_at(first.image(), x, y, 0) > 128) {
                lit = true;
            }
        }
    }
    CHECK(lit);
    // Drawing the same text again gives the same pixels.
    sheet::Canvas second(240, 80, {0.0F, 0.0F, 0.0F, 1.0F});
    auto again = second.text(*project.session, "Knight", 8, 8, 32.0F, {1.0F, 1.0F, 1.0F, 1.0F});
    REQUIRE_MESSAGE(again.ok(), again.error().message);
    CHECK(again.value().x == drawn.value().x);
    CHECK(again.value().y == drawn.value().y);
    CHECK(again.value().width == drawn.value().width);
    CHECK(again.value().height == drawn.value().height);
    CHECK(first.image().pixels == second.image().pixels);
}

TEST_CASE("character sheet: swatches mark colors the palette lacks") {
    Project project("sheet_swatch_project", kFiles);
    const auto has_red = [](const slash::render::Image& image) {
        for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
            if (image.pixels[i] >= 200 && image.pixels[i + 1] <= 60 && image.pixels[i + 2] <= 60) {
                return true;
            }
        }
        return false;
    };
    const std::array<sheet::Swatch, 1> lacking{sheet::Swatch{{0.2F, 0.4F, 0.8F, 1.0F}, false}};
    sheet::Canvas missing(160, 100, {0.0F, 0.0F, 0.0F, 1.0F});
    sheet::swatches(missing, *project.session, lacking, {8, 8, 144, 84});
    CHECK(has_red(missing.image()));
    // The hex code is drawn beneath the square.
    bool labelled = false;
    for (int y = 64; y < 100; ++y) {
        for (int x = 0; x < 160; ++x) {
            if (channel_at(missing.image(), x, y, 0) > 150 &&
                channel_at(missing.image(), x, y, 1) > 150) {
                labelled = true;
            }
        }
    }
    CHECK(labelled);

    const std::array<sheet::Swatch, 1> included{sheet::Swatch{{0.2F, 0.4F, 0.8F, 1.0F}, true}};
    sheet::Canvas present(160, 100, {0.0F, 0.0F, 0.0F, 1.0F});
    sheet::swatches(present, *project.session, included, {8, 8, 144, 84});
    CHECK(!has_red(present.image()));
}

TEST_CASE("character sheet: swatch codes contrast with the sheet and stay out of narrow rows") {
    Project project("sheet_swatch_layout_project", kFiles);
    const std::array<sheet::Swatch, 1> one{sheet::Swatch{{0.2F, 0.4F, 0.8F, 1.0F}, true}};
    // Over a light sheet the code is dark.
    sheet::Canvas light(160, 100, {0.95F, 0.94F, 0.91F, 1.0F});
    sheet::swatches(light, *project.session, one, {8, 8, 144, 84});
    bool dark_ink = false;
    for (int y = 64; y < 100; ++y) {
        for (int x = 0; x < 160; ++x) {
            if (channel_at(light.image(), x, y, 0) < 100 &&
                channel_at(light.image(), x, y, 1) < 100) {
                dark_ink = true;
            }
        }
    }
    CHECK(dark_ink);
    // Ten colors in a 160-pixel row are 8-pixel squares, too narrow for codes: nothing is drawn
    // beneath them.
    const std::vector<sheet::Swatch> ten(10, sheet::Swatch{{0.2F, 0.4F, 0.8F, 1.0F}, true});
    sheet::Canvas narrow(160, 100, {0.0F, 0.0F, 0.0F, 1.0F});
    sheet::swatches(narrow, *project.session, ten, {0, 0, 160, 100});
    bool beneath = false;
    for (int y = 10; y < 100; ++y) {
        for (int x = 0; x < 160; ++x) {
            beneath = beneath || channel_at(narrow.image(), x, y, 0) != 0;
        }
    }
    CHECK(!beneath);
}
