// The portrait module: the stage face.portrait draws on, and what the character sheet adds to it
// (whole bodies, the back, a clear background).
#include "../engine/command/src/portrait.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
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
