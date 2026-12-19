// The portrait module: the stage face.portrait draws on, and what the character sheet adds to it
// (whole bodies, the back, a clear background).
#include "../engine/command/src/character_brief.hpp"
#include "../engine/command/src/character_look.hpp"
#include "../engine/command/src/portrait.hpp"
#include "../engine/command/src/sheet.hpp"

#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <numbers>
#include <set>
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

// ---- character.generate's brief ----

bool contains(const json::Value& list, std::string_view word) {
    if (!list.is_array()) {
        return false;
    }
    return std::ranges::any_of(list.as_array(), [&](const json::Value& item) {
        return item.is_string() && item.as_string() == word;
    });
}

// The words of a list, joined.
std::string joined(const json::Value& list) {
    std::string out;
    if (list.is_array()) {
        for (const json::Value& item : list.as_array()) {
            out += (out.empty() ? "" : ",") + item.as_string();
        }
    }
    return out;
}

json::Value file_json(Project& project, std::string_view path) {
    auto text = project.session->read_project_file(path);
    REQUIRE(text.ok());
    REQUIRE(text.value().has_value());
    return parse(*text.value());
}

slash::scene3d::ModelReader reader_of(Project& project) {
    return [&project](std::string_view path) -> slash::Result<std::string> {
        auto text = project.session->read_project_file(path);
        if (!text) {
            return text.error();
        }
        if (!text.value()) {
            return slash::make_error(slash::ErrorCode::NotFound, "missing file");
        }
        return std::move(*text.value());
    };
}

world::CharacterRecipe recipe_at(Project& project, std::string_view path) {
    auto recipe = world::parse_character(file_json(project, path), reader_of(project));
    REQUIRE_MESSAGE(recipe.ok(), recipe.error().message);
    return std::move(recipe).value();
}

// The recipe's height in meters, from the file.
double height_of(Project& project, std::string_view path) {
    return file_json(project, path)["body"]["height"].as_double();
}

// Few candidates keep each call quick: every one builds a model.
constexpr int kCandidates = 2;

// A character made with a brief, its file path returned.
std::string generate(Project& project, std::string_view name, std::string_view brief, int seed = 2,
                     json::Value* reply = nullptr, int candidates = kCandidates) {
    json::Value params = json::Object{};
    params["name"] = std::string(name);
    params["seed"] = seed;
    params["candidates"] = candidates;
    if (!brief.empty()) {
        params["brief"] = std::string(brief);
    }
    command::Reply made = project.session->call("character.generate", params);
    REQUIRE_MESSAGE(made.ok, made.message);
    if (reply != nullptr) {
        *reply = made.value;
    }
    return made.value["out"].as_string();
}

bool wears(const world::CharacterRecipe& recipe, std::string_view kind) {
    return std::ranges::any_of(recipe.clothing,
                               [&](const world::Garment& g) { return g.kind == kind; });
}

const world::Garment* garment_of(const world::CharacterRecipe& recipe, std::string_view kind) {
    for (const world::Garment& garment : recipe.clothing) {
        if (garment.kind == kind) {
            return &garment;
        }
    }
    return nullptr;
}

bool near(slash::Vec4 a, slash::Vec4 b) {
    return std::abs(a.x - b.x) < 0.01F && std::abs(a.y - b.y) < 0.01F &&
           std::abs(a.z - b.z) < 0.01F;
}

constexpr slash::Vec4 kRed{0.75F, 0.12F, 0.12F, 1.0F};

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
    for (const auto& [x, y] : {std::pair{0, 0}, std::pair{5, 5}, std::pair{9, 9}}) {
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

TEST_CASE("character sheet: character.generate reads a brief") {
    Project project("generate_brief_project", kFiles);
    json::Value made;
    const std::string out =
        generate(project, "Old Brann",
                 "a tall, stern old soldier with a scar, in a red coat and boots", 2, &made, 4);
    CHECK(out == "characters/old_brann.character.json");
    // Every word but the filler ("a", "with", "in", "and") is understood, once, in the brief's
    // order, and none is ignored.
    CHECK(joined(made["understood"]) == "tall,stern,old,soldier,scar,red,coat,boots");
    CHECK(made.find("ignored") == nullptr);
    // The recipe has a coat, boots, a scar, and red is what it mostly shows.
    const json::Value file = file_json(project, out);
    CHECK(world::validate_character(file).empty());
    const world::CharacterRecipe recipe = recipe_at(project, out);
    REQUIRE(garment_of(recipe, "coat") != nullptr);
    CHECK(near(garment_of(recipe, "coat")->color, kRed));
    CHECK(wears(recipe, "boots"));
    REQUIRE(!recipe.face.marks.empty());
    CHECK(recipe.face.marks.front().kind == "scar");
    CHECK(recipe.face.skin.wrinkles > 0.0F);
    auto colors = command::character::main_colors(recipe, reader_of(project));
    REQUIRE(colors.ok());
    REQUIRE(!colors.value().empty());
    // The coat is worn at its full length, and candidates whose main color is red are preferred.
    CHECK(garment_of(recipe, "coat")->length == 1.0F);
    CHECK(near(colors.value().front().first, kRed));
    // The same at another seed.
    const std::string other =
        generate(project, "Old Brann",
                 "a tall, stern old soldier with a scar, in a red coat and boots", 7, nullptr, 4);
    auto other_colors =
        command::character::main_colors(recipe_at(project, other), reader_of(project));
    REQUIRE(other_colors.ok());
    REQUIRE(!other_colors.value().empty());
    CHECK(near(other_colors.value().front().first, kRed));
    // It passes the project's checks as any recipe does.
    json::Value checked =
        project.ok("character.check", R"({"paths": ["characters/old_brann.character.json"]})");
    CHECK(checked["errors"].as_array().empty());
}

TEST_CASE("character sheet: 'tall' makes a taller character than no brief, same seed") {
    Project project("generate_tall_project", kFiles);
    const std::string plain = generate(project, "Brann", "", 3);
    const double none = height_of(project, plain);
    json::Value params = json::Object{};
    params["name"] = "Brann";
    params["seed"] = 3;
    params["candidates"] = kCandidates;
    params["brief"] = "tall";
    params["out"] = "characters/brann_tall.character.json";
    command::Reply tall = project.session->call("character.generate", params);
    REQUIRE_MESSAGE(tall.ok, tall.message);
    params["brief"] = "short";
    params["out"] = "characters/brann_short.character.json";
    command::Reply shorter = project.session->call("character.generate", params);
    REQUIRE_MESSAGE(shorter.ok, shorter.message);
    const double tall_height = height_of(project, "characters/brann_tall.character.json");
    const double short_height = height_of(project, "characters/brann_short.character.json");
    // Whatever the seed, tall is taller than short; at this seed (the results are exact) it is
    // taller than no brief too.
    CHECK(tall_height > short_height);
    CHECK(tall_height > none);
}

TEST_CASE("character sheet: briefs that don't parse cleanly still generate") {
    Project project("generate_odd_briefs_project", kFiles);
    json::Value reply;
    // Nothing to read.
    generate(project, "Empty", "", 1, &reply);
    CHECK(reply.find("understood") == nullptr);
    CHECK(reply.find("ignored") == nullptr);
    // Capitals and punctuation are read as the face reader reads them.
    generate(project, "Shouted", "Tall, RED coat.", 1, &reply);
    CHECK(joined(reply["understood"]) == "tall,red,coat");
    // The later of two words for one trait wins: both are understood, and short sets the height.
    // (Two projects: each file is made among the same others.)
    json::Value both;
    const std::string both_file = generate(project, "Twice", "tall short", 1, &both);
    CHECK(joined(both["understood"]) == "tall,short");
    Project alone("generate_odd_briefs_alone_project", kFiles);
    generate(alone, "Twice", "short", 1);
    CHECK(file_json(project, both_file) == file_json(alone, both_file));
    // A word nothing knows is ignored, and the character is made anyway.
    generate(project, "Nonsense", "xyzzy", 1, &reply);
    CHECK(joined(reply["ignored"]) == "xyzzy");
    CHECK(reply.find("understood") == nullptr);
    // A height word before a face feature is about the face, not the height.
    generate(project, "Nosy", "a short nose", 1, &reply);
    CHECK(contains(reply["understood"], "short nose"));
    CHECK(!contains(reply["understood"], "short"));
    // Colors the face reader doesn't read, and eyes it does.
    generate(project, "Eyed", "blue eyes", 1, &reply);
    CHECK(!contains(reply["understood"], "blue"));
}

TEST_CASE("character sheet: the same name, brief and seed make the same bytes") {
    Project project("generate_same_bytes_project", kFiles);
    const std::string_view brief = "a slim old woman in a dark blue cloak and a white hat";
    const std::string first = generate(project, "Twin", brief, 5);
    const auto before = project.session->read_project_file(first);
    REQUIRE(before.ok());
    // The same call in another project with the same files, and again in this one (a file is made
    // among the others, never itself): the same bytes.
    Project again("generate_same_bytes_again_project", kFiles);
    generate(again, "Twin", brief, 5);
    const auto after = again.session->read_project_file(first);
    REQUIRE(after.ok());
    CHECK(*before.value() == *after.value());
    generate(project, "Twin", brief, 5);
    CHECK(*project.session->read_project_file(first).value() == *before.value());
    // Another seed or another brief makes another character.
    generate(project, "Twin", brief, 6);
    CHECK(*project.session->read_project_file(first).value() != *before.value());
}

TEST_CASE("character sheet: a brief's garments and colors dress the character") {
    Project project("generate_dress_project", kFiles);
    // A named garment replaces the one that covers its place, whatever the outfit drew, so the
    // recipe stays valid; a color before it colors it, shaded by a word before the color.
    for (int seed = 0; seed < 2; ++seed) {
        const std::string out =
            generate(project, "Dressed", "a dark blue cloak, a green robe and white boots", seed);
        const json::Value file = file_json(project, out);
        CHECK_MESSAGE(world::validate_character(file).empty(), "seed " << seed);
        const world::CharacterRecipe recipe = recipe_at(project, out);
        REQUIRE(garment_of(recipe, "cape") != nullptr);
        CHECK(near(garment_of(recipe, "cape")->color, {0.11F, 0.19F, 0.44F, 1.0F}));
        REQUIRE(garment_of(recipe, "robe") != nullptr);
        CHECK(near(garment_of(recipe, "robe")->color, {0.2F, 0.55F, 0.25F, 1.0F}));
        REQUIRE(garment_of(recipe, "boots") != nullptr);
        CHECK(near(garment_of(recipe, "boots")->color, {0.93F, 0.93F, 0.9F, 1.0F}));
    }
    // Color words no garment takes color the others in the order they are worn.
    const std::string out = generate(project, "Plain", "red and then white", 3);
    const world::CharacterRecipe recipe = recipe_at(project, out);
    REQUIRE(recipe.clothing.size() >= 2);
    CHECK(near(recipe.clothing[0].color, kRed));
    CHECK(near(recipe.clothing[1].color, {0.93F, 0.93F, 0.9F, 1.0F}));
    // A color with a face word between is no garment's.
    json::Value reply;
    generate(project, "Apart", "red old coat", 3, &reply);
    const world::CharacterRecipe apart = recipe_at(project, "characters/apart.character.json");
    REQUIRE(garment_of(apart, "coat") != nullptr);
    CHECK(!near(garment_of(apart, "coat")->color, kRed));
    CHECK(near(apart.clothing[0].color, kRed));
}

TEST_CASE("character sheet: a brief leans the build") {
    Project project("generate_build_project", kFiles);
    json::Value params = json::Object{};
    params["name"] = "Build";
    params["seed"] = 4;
    params["candidates"] = kCandidates;
    params["brief"] = "thin";
    params["out"] = "characters/thin.character.json";
    REQUIRE(project.session->call("character.generate", params).ok);
    params["brief"] = "heavy";
    params["out"] = "characters/heavy.character.json";
    REQUIRE(project.session->call("character.generate", params).ok);
    CHECK(file_json(project, "characters/thin.character.json")["body"]["build"].as_double() <
          file_json(project, "characters/heavy.character.json")["body"]["build"].as_double());
}

// ---- Fixes to the brief's reading ----

TEST_CASE("character sheet: a height word before a colored feature or a mark is about the face") {
    Project project("generate_feature_words_project", kFiles);
    for (const std::string_view brief :
         {"an old man with short grey hair", "an old man with a thin grey beard",
          "an old soldier with a small scar"}) {
        json::Value reply;
        const std::string with = generate(project, "Faced", brief, 0, &reply, 1);
        // Both calls write the file named for the character, so what is compared is read
        // after the call that wrote it.
        const double lean = height_of(project, with);
        const json::Value with_build = file_json(project, with)["body"]["build"];
        const std::string_view modifier = brief.find("short") != std::string_view::npos   ? "short"
                                          : brief.find("small") != std::string_view::npos ? "small"
                                                                                          : "thin";
        // Still understood, by the face reader.
        CHECK_MESSAGE(contains(reply["understood"], modifier), brief);
        // The same height as no brief at that seed.
        const std::string plain = generate(project, "Faced", "", 0, nullptr, 1);
        CHECK_MESSAGE(lean == height_of(project, plain), brief);
        if (modifier == "thin") {
            CHECK(with_build == file_json(project, plain)["body"]["build"]);
        }
    }
}

TEST_CASE("character sheet: a height or build word before a mark adjective still leans") {
    Project project("generate_mark_adjective_project", kFiles);
    // Each call writes the file named for the character, so each is read before the next.
    const auto made = [&](std::string_view brief, json::Value* reply = nullptr) {
        const std::string file = generate(project, "Adjective", brief, 0, reply, 1);
        return std::pair{height_of(project, file), file_json(project, file)["body"]["build"]};
    };
    const auto [plain_height, plain_build] = made("");
    // "scarred" describes the veteran, so "tall" is the veteran's height, not the scar's.
    json::Value reply;
    const auto [tall_height, tall_build] = made("a tall scarred veteran", &reply);
    CHECK(tall_height > plain_height);
    CHECK(contains(reply["understood"], "tall"));
    CHECK(contains(reply["understood"], "scarred"));
    // The same for build: "thin freckled" leans as "thin" alone does.
    const auto [freckled_height, freckled_build] = made("a thin freckled girl");
    const auto [thin_height, thin_build] = made("thin");
    CHECK(freckled_build == thin_build);
    CHECK(freckled_build != plain_build);
}

TEST_CASE("character sheet: clean-shaven reaches the recipe over a random beard") {
    Project project("generate_shaven_project", kFiles);
    int shaved = 0;
    for (int seed = 0; seed < 8 && shaved == 0; ++seed) {
        const std::string plain = generate(project, "Shave", "", seed, nullptr, 1);
        if (file_json(project, plain)["face"]["beard"].as_string() == "none") {
            continue;
        }
        // The candidate drew a beard: the brief takes it off.
        const std::string made =
            generate(project, "Shave", "a clean-shaven old man", seed, nullptr, 1);
        CHECK(file_json(project, made)["face"]["beard"].as_string() == "none");
        ++shaved;
    }
    CHECK(shaved == 1);
}

TEST_CASE("character sheet: the brief's face keeps the storyboard's face rules") {
    std::map<std::string, std::string_view> files = kFiles;
    files["storyboard/design.json"] = R"({"format": 1, "entries": {
        "face_rules/cast": {"name": "Cast", "shape_difference": 0.1, "marks": ["freckles"],
            "max_marks": 1, "controls": {"nose.hook": [0, 0.1]}, "links": ["characters"]}}})";
    Project project("generate_face_rules_project", files);
    const std::string out = generate(
        project, "Ruled", "a stern old man with a hooked nose, a scar and freckles", 1, nullptr, 1);
    const world::CharacterRecipe recipe = recipe_at(project, out);
    // The scar isn't an allowed mark; the freckles are.
    REQUIRE(recipe.face.marks.size() == 1);
    CHECK(recipe.face.marks.front().kind == "freckles");
    // The hooked nose is held to the rules' range.
    const json::Value file = file_json(project, out);
    const json::Value* controls = file.find("face")->find("controls");
    const json::Value* hook = controls != nullptr ? controls->find("nose.hook") : nullptr;
    CHECK((hook == nullptr || hook->as_double() <= 0.1));
    json::Value checked = project.ok("face.check", "{}");
    CHECK(json::write(checked).find("nose.hook") == std::string::npos);
}

TEST_CASE("character sheet: two names with one brief and seed get different faces") {
    Project project("generate_names_project", kFiles);
    const std::string_view brief = "a stern old man with a scar";
    const std::string first = generate(project, "Probe", brief, 0, nullptr, 1);
    const std::string second = generate(project, "Other", brief, 0, nullptr, 1);
    const json::Value a = file_json(project, first);
    const json::Value b = file_json(project, second);
    // What the brief made of the face (not the candidate's own eyes, nose and the rest).
    const auto patch_of = [](const json::Value& file) {
        std::string text;
        for (const std::string_view key :
             {"controls", "marks", "brows", "skin", "asymmetry", "seed"}) {
            if (const json::Value* part = file.find("face")->find(key); part != nullptr) {
                text += json::write(*part);
            }
        }
        return text;
    };
    CHECK(patch_of(a) != patch_of(b));
}

// ---- character.sheet ----

namespace {

constexpr std::string_view kFarmerSheet = "characters/farmer.sheet.png";
// Each view costs a stage of its own, so most tests draw a few rows at a small size.
constexpr std::string_view kCutouts = R"("size": [512, 384], "views": ["cutout", "palette"])";
constexpr std::string_view kText = R"("size": [512, 384], "views": ["title", "palette"])";

// A field of a reply value, which indexing a const value can't reach.
const json::Value& at(const json::Value& value, std::string_view key) {
    const json::Value* found = value.find(key);
    REQUIRE_MESSAGE(found != nullptr, key);
    return *found;
}

std::string bytes_at(Project& project, std::string_view path) {
    auto bytes = slash::platform::read_file(project.root + "/" + std::string(path));
    REQUIRE_MESSAGE(bytes.ok(), path);
    return std::move(bytes).value();
}

bool exists_at(Project& project, std::string_view path) {
    return slash::platform::exists(project.root + "/" + std::string(path));
}

slash::render::Image png_at(Project& project, std::string_view path) {
    auto image = slash::render::decode_image(bytes_at(project, path));
    REQUIRE_MESSAGE(image.ok(), path);
    return std::move(image).value();
}

std::array<std::uint8_t, 3> rgb_at(const slash::render::Image& image, int x, int y) {
    return {channel_at(image, x, y, 0), channel_at(image, x, y, 1), channel_at(image, x, y, 2)};
}

// Whether every pixel of the rows from top to bottom (exclusive) is the sheet's background.
bool rows_are_clear(const slash::render::Image& image, int top, int bottom) {
    const std::array<std::uint8_t, 3> background{242, 240, 232};
    for (int y = top; y < bottom; ++y) {
        for (int x = 0; x < static_cast<int>(image.width); ++x) {
            if (rgb_at(image, x, y) != background) {
                return false;
            }
        }
    }
    return true;
}

// How many pixels in the rows from top to bottom (exclusive) are not the sheet's background.
int marked_in(const slash::render::Image& image, int top, int bottom) {
    const std::array<std::uint8_t, 3> background{242, 240, 232};
    int count = 0;
    for (int y = top; y < bottom; ++y) {
        for (int x = 0; x < static_cast<int>(image.width); ++x) {
            count += rgb_at(image, x, y) != background ? 1 : 0;
        }
    }
    return count;
}

// A run of pixel rows holding marks (what a line of text makes): its first and last row, and
// the first and last column of its marks.
struct Run {
    int top = 0;
    int bottom = 0;
    int left = 0;
    int right = 0;

    [[nodiscard]] int width() const { return right - left + 1; }
    [[nodiscard]] int height() const { return bottom - top + 1; }
    bool operator==(const Run&) const = default;
};

// The runs of rows from top to bottom (exclusive) with a pixel in the columns from left to right
// (exclusive) that is not the sheet's background, in order.
std::vector<Run> runs_in(const slash::render::Image& image, int left, int right, int top,
                         int bottom) {
    const std::array<std::uint8_t, 3> background{242, 240, 232};
    std::vector<Run> runs;
    bool inside = false;
    for (int y = top; y < bottom; ++y) {
        int first = -1;
        int last = -1;
        for (int x = left; x < right; ++x) {
            if (rgb_at(image, x, y) != background) {
                first = first < 0 ? x : first;
                last = x;
            }
        }
        if (first < 0) {
            inside = false;
            continue;
        }
        if (!inside) {
            runs.push_back({y, y, first, last});
        }
        Run& run = runs.back();
        run.bottom = y;
        run.left = std::min(run.left, first);
        run.right = std::max(run.right, last);
        inside = true;
    }
    return runs;
}

// The first and last columns holding a pixel with alpha of 128 or more.
std::pair<int, int> opaque_columns(const slash::render::Image& image) {
    int left = -1;
    int right = -1;
    for (std::uint32_t x = 0; x < image.width; ++x) {
        for (std::uint32_t y = 0; y < image.height; ++y) {
            if (alpha_at(image, x, y) >= 128) {
                if (left < 0) {
                    left = static_cast<int>(x);
                }
                right = static_cast<int>(x);
                break;
            }
        }
    }
    return {left, right};
}

std::string recipe_call(std::string_view recipe, std::string_view rest) {
    return R"({"recipe": ")" + std::string(recipe) + R"(")" + (rest.empty() ? "" : ", ") +
           std::string(rest) + "}";
}

// A call that writes the sheet alone. The default export also draws sprites and writes a .glb,
// a scene and two prefabs (several seconds more), which tests of the sheet don't look at.
std::string sheet_call(std::string_view recipe, std::string_view rest) {
    return recipe_call(recipe,
                       std::string(rest) + (rest.empty() ? "" : ", ") + R"("export": ["sheet"])");
}

} // namespace

TEST_CASE("character.sheet: writes the model sheet beside the recipe") {
    Project project("sheet_default_project", kFiles);
    json::Value reply = project.ok("character.sheet", sheet_call(kFarmerPath, ""));
    CHECK(reply["sheet"].as_string() == kFarmerSheet);
    CHECK(reply["width"].as_int() == 2048);
    CHECK(reply["height"].as_int() == 1536);
    CHECK(joined(reply["rows"]) == "title,turnaround,cutout,expressions,palette,callouts");
    REQUIRE(reply["files"].as_array().size() == 1);
    const json::Value& file = reply["files"].as_array()[0];
    const std::string bytes = bytes_at(project, kFarmerSheet);
    CHECK(at(file, "path").as_string() == kFarmerSheet);
    CHECK(at(file, "bytes").as_int() == static_cast<std::int64_t>(bytes.size()));
    CHECK(at(file, "hash").as_string() == slash::sha256_hex(bytes).substr(0, 12));
    const slash::render::Image sheet_image = png_at(project, kFarmerSheet);
    CHECK(sheet_image.width == 2048);
    CHECK(sheet_image.height == 1536);
    // The palette lists the recipe's main colors by share, none flagged without rules.
    const json::Array& palette = reply["palette"].as_array();
    REQUIRE_FALSE(palette.empty());
    for (const json::Value& entry : palette) {
        CHECK(at(entry, "hex").as_string().size() == 7);
        CHECK(at(entry, "hex").as_string()[0] == '#');
        CHECK(at(entry, "share").as_double() > 0.0);
        CHECK(at(entry, "in_palette").as_bool());
    }
    for (std::size_t i = 1; i < palette.size(); ++i) {
        CHECK(at(palette[i - 1], "share").as_double() >= at(palette[i], "share").as_double());
    }
    // One undo takes the sheet away.
    project.ok("undo");
    CHECK_FALSE(exists_at(project, kFarmerSheet));
}

TEST_CASE("character.sheet: the same recipe makes the same bytes, and a dry run writes nothing") {
    Project project("sheet_repeat_project", kFiles);
    const std::string call = sheet_call(kFarmerPath, kCutouts);
    project.ok("character.sheet", call);
    const std::string first = bytes_at(project, kFarmerSheet);
    project.ok("undo");
    REQUIRE_FALSE(exists_at(project, kFarmerSheet));
    project.ok("character.sheet", call);
    CHECK(bytes_at(project, kFarmerSheet) == first);
    project.ok("undo");

    json::Value dry = project.ok(
        "character.sheet", sheet_call(kFarmerPath, std::string(kText) + R"(, "dry_run": true)"));
    CHECK(dry["dry_run"].as_bool());
    const json::Value& listed = at(at(dry, "result"), "files").as_array()[0];
    CHECK(at(listed, "path").as_string() == kFarmerSheet);
    CHECK_FALSE(exists_at(project, kFarmerSheet));
    // What it lists is what a real run then writes.
    project.ok("character.sheet", sheet_call(kFarmerPath, kText));
    CHECK(at(listed, "bytes").as_int() ==
          static_cast<std::int64_t>(bytes_at(project, kFarmerSheet).size()));
    CHECK(at(listed, "hash").as_string() ==
          slash::sha256_hex(bytes_at(project, kFarmerSheet)).substr(0, 12));
}

TEST_CASE("character.sheet: a turnaround alone fills the sheet and leaves its top clear") {
    Project project("sheet_turnaround_project", kFiles);
    project.ok("character.sheet", sheet_call(kFarmerPath, kText));
    const std::string with_text = bytes_at(project, kFarmerSheet);
    for (const std::string_view path :
         {"characters/farmer.character.json", "characters/knight.character.json"}) {
        json::Value reply = project.ok(
            "character.sheet",
            sheet_call(path, R"("size": [512, 384], "views": ["turnaround"], "name": "alone")"));
        CHECK(joined(reply["rows"]) == "turnaround");
        const slash::render::Image image = png_at(project, "characters/alone.sheet.png");
        REQUIRE(image.height == 384);
        // The top 6% is the background (0.95, 0.94, 0.91), a hat or cape included.
        CHECK(rows_are_clear(image, 0, 384 * 6 / 100));
        // The figures and their ruler are below it.
        CHECK(marked_in(image, 384 * 6 / 100, 384) > 1000);
        CHECK(bytes_at(project, "characters/alone.sheet.png") != with_text);
    }
}

TEST_CASE("character.sheet: turnaround figures stand inside their cells") {
    Project project("sheet_cells_project", kFiles);
    // The default sheet's turnaround cells: 2048 pixels less its margins and ruler, over four,
    // by 46% of 1536 less its margins. The sheet draws each figure in a frame as tall as the
    // cell and as wide as the model reaches (at least the cell's width), then fits it in.
    constexpr float kCellWidth = 461.0F;
    constexpr float kCellHeight = 642.0F;
    for (const std::string_view path : {"characters/knight.character.json", kFarmerPath}) {
        const slash::Vec2 cell{
            std::ceil(
                std::max(kCellWidth,
                         portrait::body_aspect(*project.session, std::string(path)) * kCellHeight)),
            kCellHeight};
        for (const float turn :
             {0.0F, 0.6F, std::numbers::pi_v<float> / 2.0F, std::numbers::pi_v<float>}) {
            auto image = portrait::draw(
                *project.session, std::string(path), {},
                [&](command::Session& stage) {
                    return portrait::stage_3d(stage,
                                              {.recipe = std::string(path),
                                               .turn = turn,
                                               .framing = portrait::Framing::Body,
                                               .background = {0.0F, 0.0F, 0.0F, 0.0F}},
                                              cell);
                },
                cell);
            REQUIRE_MESSAGE(image.ok(), image.error().message);
            const auto [top, bottom] = opaque_rows(image.value());
            const auto [left, right] = opaque_columns(image.value());
            INFO(path << " turned " << turn);
            CHECK(top > 0);
            CHECK(bottom < static_cast<int>(image.value().height) - 1);
            CHECK(left > 0);
            CHECK(right < static_cast<int>(image.value().width) - 1);
        }
    }
}

TEST_CASE("character.sheet: a swatch is flagged when a rule's palette lacks its color") {
    std::map<std::string, std::string_view> files = kFiles;
    Project probe("sheet_palette_probe_project", kFiles);
    auto colors = command::character::main_colors(
        recipe_at(probe, "characters/knight.character.json"), reader_of(probe));
    REQUIRE(colors.ok());
    REQUIRE(colors.value().size() >= 2);
    const auto hex = [](slash::Vec4 color) {
        constexpr std::string_view digits = "0123456789abcdef";
        std::string out = "#";
        for (const float channel : {color.x, color.y, color.z}) {
            const int byte = static_cast<int>(std::lround(channel * 255.0F));
            out += digits[static_cast<std::size_t>(byte / 16)];
            out += digits[static_cast<std::size_t>(byte % 16)];
        }
        return out;
    };
    const std::string kept = hex(colors.value().front().first);
    const std::string rules = R"({"format": 1, "entries": {
        "character_rules/cast": {"name": "Cast", "palette": "palette/cast"}}})";
    const std::string palette_file = R"({"format": 1, "entries": {
        "palette/cast": {"name": "Cast", "colors": {"kept": ")" +
                                     kept + R"("}}}})";
    files["storyboard/design.json"] = rules;
    files["storyboard/style.json"] = palette_file;
    Project project("sheet_palette_project", files);
    json::Value reply =
        project.ok("character.sheet", sheet_call("characters/knight.character.json",
                                                 R"("size": [512, 384], "views": ["palette"])"));
    const json::Array& palette = reply["palette"].as_array();
    REQUIRE(palette.size() == colors.value().size());
    CHECK(at(palette[0], "hex").as_string() == kept);
    CHECK(at(palette[0], "in_palette").as_bool());
    for (std::size_t i = 1; i < palette.size(); ++i) {
        CHECK_FALSE(at(palette[i], "in_palette").as_bool());
    }
}

TEST_CASE("character.sheet: a name is slugged into the file and set in the title") {
    Project project("sheet_name_project", kFiles);
    json::Value reply = project.ok(
        "character.sheet",
        sheet_call(kFarmerPath, R"("size": [512, 384], "name": "Ana Lúcia", "views": ["title"])"));
    CHECK(reply["sheet"].as_string() == "characters/ana_l_cia.sheet.png");
    const slash::render::Image image = png_at(project, "characters/ana_l_cia.sheet.png");
    // The title row is the whole sheet: its text is dark pixels over the background.
    CHECK(marked_in(image, 0, static_cast<int>(image.height)) > 200);
    // The other folder and name settings: out names a folder, the recipe's stem is the default.
    json::Value elsewhere = project.ok(
        "character.sheet",
        sheet_call(kFarmerPath, R"("size": [512, 384], "views": ["title"], "out": "art/sheets/")"));
    CHECK(elsewhere["sheet"].as_string() == "art/sheets/farmer.sheet.png");
    CHECK(exists_at(project, "art/sheets/farmer.sheet.png"));
}

TEST_CASE("character.sheet: the default name is the recipe's file name without its suffix") {
    std::map<std::string, std::string_view> files = kFiles;
    files["characters/hero.old.character.json"] = kFarmer;
    files["characters/hero.character.json"] = kKnight;
    Project project("sheet_stem_project", files);
    json::Value old =
        project.ok("character.sheet", sheet_call("characters/hero.old.character.json",
                                                 R"("size": [512, 384], "views": ["title"])"));
    // The name "hero.old" is slugged into the file's name: its dot becomes an underscore, so the
    // sheet doesn't take the place of hero.character.json's.
    CHECK(old["sheet"].as_string() == "characters/hero_old.sheet.png");
    json::Value plain =
        project.ok("character.sheet", sheet_call("characters/hero.character.json",
                                                 R"("size": [512, 384], "views": ["title"])"));
    CHECK(plain["sheet"].as_string() == "characters/hero.sheet.png");
    CHECK(exists_at(project, "characters/hero_old.sheet.png"));
    CHECK(exists_at(project, "characters/hero.sheet.png"));
}

// The rows the notes band takes of a sheet that draws the title, turnaround, cutout and callouts
// views: the last row, from where the bands above it (6, 46 and 30 of 100) end to the bottom.
int notes_top(int height) {
    return (height * 6 / 100) + (height * 46 / 100) + (height * 30 / 100);
}

TEST_CASE("character.sheet: callouts list every garment, in the sizes a sheet can take") {
    Project project("sheet_callouts_project", kFiles);
    // The notes row has its normal share of the sheet (18%), under the figures. The outfit's
    // column is its left half and lists its head and five garments (shirt, pants, boots, armor
    // and the cloth cape); sizes come from the stamps' measured heights, so all of them fit.
    for (const int width : {1024, 1536}) {
        const int height = width * 3 / 4;
        INFO("sheet " << width << " wide");
        project.ok("character.sheet",
                   sheet_call("characters/knight.character.json",
                              R"("size": [)" + std::to_string(width) + ", " +
                                  std::to_string(height) +
                                  R"(], "views": ["title", "turnaround", "cutout", "callouts"])"));
        const slash::render::Image image = png_at(project, "characters/knight.sheet.png");
        const int top = notes_top(height);
        CHECK(runs_in(image, 0, width / 2, top, height).size() == 6);
        // The props' column: its head and the sword.
        CHECK(runs_in(image, width / 2, width, top, height).size() == 2);
    }
}

TEST_CASE("character.sheet: callouts that don't fit end with how many were left out") {
    Project project("sheet_callouts_more_project", kFiles);
    // At 256x256 the notes row (the last of title, turnaround and callouts: 18 of 70) holds the
    // outfit's head, "1. shirt, cloth" and "+4 more" for the other four garments.
    project.ok("character.sheet",
               sheet_call("characters/knight.character.json",
                          R"("size": [256, 256], "views": ["title", "turnaround", "callouts"])"));
    const slash::render::Image small = png_at(project, "characters/knight.sheet.png");
    const int top = (256 * 6 / 70) + (256 * 46 / 70);
    const std::vector<Run> runs = runs_in(small, 0, 128, top, 256);
    REQUIRE(runs.size() == 3);

    // Stamps of the expected text, in the sheet's dark ink on its background, at each size a
    // column's lines take: the marks of one are the run's, to the pixel, at the size drawn.
    const auto stamped = [&](std::string_view text, int size) {
        sheet::Canvas canvas(256, 64, {0.95F, 0.94F, 0.91F, 1.0F});
        auto drawn = canvas.text(*project.session, text, 4, 4, static_cast<float>(size),
                                 {0.14F, 0.15F, 0.17F, 1.0F});
        REQUIRE(drawn.ok());
        const std::vector<Run> marks = runs_in(canvas.image(), 0, 256, 0, 64);
        REQUIRE(marks.size() == 1);
        return marks.front();
    };
    int size = 0;
    for (int candidate = 9; candidate <= 22 && size == 0; ++candidate) {
        const Run more = stamped("+4 more", candidate);
        if (more.width() == runs[2].width() && more.height() == runs[2].height()) {
            size = candidate;
        }
    }
    REQUIRE_MESSAGE(size > 0, "the last line isn't \"+4 more\" at any size");
    // The line above it is the first garment's, at the same size, and the last is no garment's.
    const Run shirt = stamped("1. shirt, cloth", size);
    CHECK(runs[1].width() == shirt.width());
    CHECK(runs[1].height() == shirt.height());
    CHECK(runs[2].width() < runs[1].width());
}

TEST_CASE("character.sheet: a caped character's turnaround keeps its captions") {
    Project project("sheet_captions_project", kFiles);
    // The cape widens the knight's frame and shrinks the figure, so the room under the feet is
    // only a dozen or two pixels. The captions' glyphs fit there, and the sheet draws them.
    constexpr int kWidth = 1536;
    constexpr int kHeight = 1152;
    project.ok("character.sheet",
               sheet_call("characters/knight.character.json",
                          R"("size": [1536, 1152], "views": ["title", "turnaround", "cutout",
                                                              "callouts"])"));
    const slash::render::Image image = png_at(project, "characters/knight.sheet.png");
    // The turnaround row: its band is 46% of the height, less the margins above (the sheet's
    // `down` and `above_turnaround`) and below.
    const int down = std::max(kHeight / 96, 3);
    const int above = std::max(kHeight / 48, 4);
    const int band_end = (kHeight * 6 / 100) + (kHeight * 46 / 100);
    const int bottom = band_end - down;
    const int row_height = (kHeight * 46 / 100) - (2 * down) - above;
    const int across = std::max(kWidth / 64, 4);
    const int ruler = std::max((kWidth - (2 * across)) * 7 / 100, 28);
    const int cell_width = (kWidth - (2 * across) - ruler) / 4;
    const int left = across + ruler;
    // Each figure is drawn in a frame as tall as the cell and as wide as the knight reaches (the
    // cape), then fitted into the cell, so the feet stand 6/112 of the figure's height above its
    // bottom, which is the row's.
    const float aspect =
        portrait::body_aspect(*project.session, "characters/knight.character.json");
    const float frame_width = std::ceil(
        std::max(static_cast<float>(cell_width), aspect * static_cast<float>(row_height)));
    const float shown = static_cast<float>(row_height) *
                        std::min(1.0F, static_cast<float>(cell_width) / frame_width);
    const int feet = static_cast<int>(std::lround(shown * 0.06F / portrait::kBodyView));
    // A caption stands on the feet at its cell's left edge. The figure is centered in its cell
    // and its toes reach a few pixels below the line the feet are framed on (perspective), so
    // the strip under that line, in the cell's left quarter (the figure's leftmost pixel, cape
    // included, is further in), holds the caption and nothing of the figure.
    REQUIRE(feet > 6);
    for (int i = 0; i < 4; ++i) {
        INFO("view " << i);
        const int x = left + (i * cell_width);
        CHECK(runs_in(image, x, x + (cell_width / 4), bottom - feet, bottom).size() >= 1);
    }
}

TEST_CASE("character.sheet: drawing again overwrites the sheet, and undo brings the first back") {
    Project project("sheet_overwrite_project", kFiles);
    project.ok("character.sheet", sheet_call(kFarmerPath, kText));
    const std::string first = bytes_at(project, kFarmerSheet);
    json::Value again =
        project.ok("character.sheet",
                   sheet_call(kFarmerPath, R"("size": [640, 480], "views": ["title", "palette"])"));
    CHECK(again["width"].as_int() == 640);
    const std::string second = bytes_at(project, kFarmerSheet);
    CHECK(second != first);
    CHECK(png_at(project, kFarmerSheet).width == 640);
    project.ok("undo");
    CHECK(bytes_at(project, kFarmerSheet) == first);
    project.ok("undo");
    CHECK_FALSE(exists_at(project, kFarmerSheet));
}

TEST_CASE("character.sheet: a misspelt view fails at its place and names the closest") {
    Project project("sheet_views_project", kFiles);
    command::Reply reply = project.call(
        "character.sheet", sheet_call(kFarmerPath, R"("views": ["turnaround", "turnaroud"])"));
    CHECK_FALSE(reply.ok);
    CHECK(reply.message.find("/views/1") != std::string::npos);
    INFO(reply.message);
    CHECK(reply.message.find(R"(did you mean "turnaround")") != std::string::npos);
    CHECK_FALSE(exists_at(project, kFarmerSheet));
    // A recipe that isn't one fails at /recipe.
    command::Reply missing =
        project.call("character.sheet", sheet_call("characters/nobody.character.json", ""));
    CHECK_FALSE(missing.ok);
    CHECK(missing.message.find("/recipe") != std::string::npos);
}

TEST_CASE("character.sheet: a caped, groomed and armed knight draws every row") {
    std::string groomed_recipe =
        R"({"format": 1, "name": "Groomed", "role": "player",
    "body": {"height": 1.9, "build": 0.8, "shoulders": 1.2, "skin": [0.62, 0.44, 0.31]},
    "hair": {"style": "short", "color": [0.06, 0.05, 0.05], "groom": "hair.groom.json"},
    "face": {"beard": "short"},
    "clothing": [{"kind": "shirt", "color": [0.4, 0.1, 0.1]},
                 {"kind": "pants", "color": [0.2, 0.2, 0.25]},
                 {"kind": "boots", "color": [0.3, 0.3, 0.32], "material": "metal"},
                 {"kind": "armor", "color": [0.7, 0.7, 0.72], "material": "metal"},
                 {"kind": "cape", "color": [0.5, 0.05, 0.05], "cloth": true}],
    "props": [{"model": "sword.model.json", "point": "right_hand", "rotation": [1.5708, 0, 0]}]})";
    // The same knight with the groom's place taken by the short hair its style asks for.
    std::string plain_recipe = groomed_recipe;
    const std::string_view groom = R"(, "groom": "hair.groom.json")";
    plain_recipe.erase(plain_recipe.find(groom), groom.size());
    std::map<std::string, std::string_view> files = kFiles;
    files["characters/groomed.character.json"] = groomed_recipe;
    files["characters/plain.character.json"] = plain_recipe;
    files["hair.groom.json"] = R"({"format": 1, "guides": 6, "length": 0.15})";
    Project project("sheet_groomed_project", files);
    json::Value reply =
        project.ok("character.sheet",
                   sheet_call("characters/groomed.character.json", R"("size": [1024, 768])"));
    CHECK(joined(reply["rows"]) == "title,turnaround,cutout,expressions,palette,callouts");
    const slash::render::Image groomed = png_at(project, "characters/groomed.sheet.png");
    // The rows: title 6%, turnaround 46%, cut-out and expressions 30%, palette and callouts 18%.
    const std::array<int, 5> edges{0, 46, 399, 629, 768};
    for (std::size_t row = 0; row + 1 < edges.size(); ++row) {
        INFO("row " << row);
        CHECK(marked_in(groomed, edges[row], edges[row + 1]) > 300);
    }
    // A groom gives the head its scalp, a shell of its own in the hair's color (strands are not
    // drawn on sheets): seen from behind, the groomed head differs from the plain hair's.
    const auto from_behind = [&](const char* path) {
        auto image = portrait::draw(
            *project.session, path, {},
            [&](command::Session& stage) {
                return portrait::stage_3d(stage,
                                          {.recipe = path,
                                           .turn = std::numbers::pi_v<float>,
                                           .framing = portrait::Framing::Body},
                                          kTall);
            },
            kTall);
        REQUIRE_MESSAGE(image.ok(), image.error().message);
        return std::move(image).value();
    };
    CHECK(from_behind("characters/groomed.character.json").pixels !=
          from_behind("characters/plain.character.json").pixels);
}

// ---- A recipe staged earlier in the same batch ----

namespace {

// A batch of character.generate (a new recipe or one that exists) and character.sheet on its file.
std::string sheet_batch(std::string_view name, std::string_view brief, std::string_view recipe) {
    return R"({"commands": [
        {"command": "character.generate", "params": {"name": ")" +
           std::string(name) + R"(", "seed": 1, "candidates": 2, "brief": ")" + std::string(brief) +
           R"("}},
        {"command": "character.sheet", "params": {"recipe": ")" +
           std::string(recipe) + R"(", "size": [512, 384], "export": ["sheet"]}}]})";
}

constexpr std::string_view kBatchSheet = R"("size": [512, 384])";

} // namespace

TEST_CASE("character.sheet: a recipe generated earlier in the same batch is the one drawn") {
    Project project("sheet_batch_project", kFiles);
    constexpr std::string_view recipe = "characters/new_guy.character.json";
    constexpr std::string_view sheet_file = "characters/new_guy.sheet.png";
    project.ok("batch", sheet_batch("New Guy", "a short man in a blue coat", recipe));
    REQUIRE(exists_at(project, recipe));
    const std::string in_batch = bytes_at(project, sheet_file);
    // The same sheet drawn once the recipe is on disk is the same bytes.
    project.ok("character.sheet", sheet_call(recipe, kBatchSheet));
    CHECK(bytes_at(project, sheet_file) == in_batch);
}

TEST_CASE("character.sheet: a character regenerated in the same batch is drawn as regenerated") {
    Project project("sheet_regenerate_project", kFiles);
    constexpr std::string_view recipe = "characters/guy.character.json";
    constexpr std::string_view sheet_file = "characters/guy.sheet.png";
    json::Value green = json::Object{};
    green["name"] = "Guy";
    green["seed"] = 1;
    green["candidates"] = 2;
    green["brief"] = "a man in a green coat";
    REQUIRE(project.session->call("character.generate", green).ok);
    project.ok("character.sheet", sheet_call(recipe, kBatchSheet));
    const std::string old_sheet = bytes_at(project, sheet_file);

    project.ok("batch", sheet_batch("Guy", "a man in a red coat", recipe));
    const std::string in_batch = bytes_at(project, sheet_file);
    // Not the old figure beside the new palette...
    CHECK(in_batch != old_sheet);
    // ...but the sheet the committed recipe draws.
    project.ok("character.sheet", sheet_call(recipe, kBatchSheet));
    CHECK(bytes_at(project, sheet_file) == in_batch);
}

TEST_CASE("character.sheet: drawing loads nothing into the session's assets") {
    Project project("sheet_assets_project", kFiles);
    const auto listed = [&] { return slash::json::write(project.ok("asset.list")); };
    CHECK(listed().find(".character.json") == std::string::npos);
    project.ok("character.sheet", sheet_call("characters/knight.character.json", kText));
    CHECK(listed().find(".character.json") == std::string::npos);
    project.ok("character.sheet", sheet_call("characters/knight.character.json",
                                             std::string(kText) + R"(, "dry_run": true)"));
    CHECK(listed().find(".character.json") == std::string::npos);
}

TEST_CASE("character.sheet: a stage's read failure names the file it couldn't read") {
    Project project("sheet_missing_project", kFiles);
    const std::string missing = "characters/nobody.character.json";
    auto image =
        portrait::draw(*project.session, missing, {},
                       [&](command::Session& stage) {
                           return portrait::stage_3d(stage, {.recipe = missing}, {64.0F, 64.0F});
                       },
                       {64.0F, 64.0F});
    REQUIRE_FALSE(image.ok());
    CHECK(image.error().code == slash::ErrorCode::NotFound);
    CHECK(image.error().message.find(missing) != std::string::npos);
    // The command refuses a recipe that isn't there at /recipe, naming it.
    command::Reply reply = project.call("character.sheet", sheet_call(missing, kText));
    CHECK_FALSE(reply.ok);
    CHECK(reply.message.find("/recipe") != std::string::npos);
    CHECK(reply.message.find(missing) != std::string::npos);
}

// ---- the seed a recipe records ----

namespace {

// kFarmer with a recorded seed, and a copy of kFiles that holds both farmers.
std::string seeded_farmer() {
    std::string text(kFarmer);
    const std::string name = R"("name": "Farmer",)";
    text.replace(text.find(name), name.size(), name + R"( "seed": 7,)");
    return text;
}

} // namespace

TEST_CASE("character: character.generate records the seed it was called with") {
    Project project("seed_generate_project", kFiles);
    json::Value params = json::Object{};
    params["name"] = "Mira Vale";
    params["seed"] = 7;
    params["candidates"] = kCandidates;
    REQUIRE(project.session->call("character.generate", params).ok);
    const json::Value file = file_json(project, "characters/mira_vale.character.json");
    REQUIRE(file.find("seed") != nullptr);
    CHECK(file.find("seed")->as_int() == 7);
    CHECK(world::validate_character(file).empty());
    const world::CharacterRecipe recipe = recipe_at(project, "characters/mira_vale.character.json");
    REQUIRE(recipe.seed.has_value());
    CHECK(*recipe.seed == 7);
    // Without a seed in the call, the default seed 0 is what is recorded.
    json::Value plain = json::Object{};
    plain["name"] = "Brann";
    plain["candidates"] = kCandidates;
    REQUIRE(project.session->call("character.generate", plain).ok);
    const json::Value other = file_json(project, "characters/brann.character.json");
    REQUIRE(other.find("seed") != nullptr);
    CHECK(other.find("seed")->as_int() == 0);
}

TEST_CASE("character: a recipe without a seed parses, and the seed is not part of the build") {
    CHECK_FALSE(world::parse_character(parse(kFarmer), nullptr).value().seed.has_value());
    std::map<std::string, std::string_view> files = kFiles;
    const std::string seeded = seeded_farmer();
    files["characters/seeded.character.json"] = seeded;
    Project project("seed_build_project", files);
    // The recipes are the same but for the seed, so the same figures are drawn.
    const std::string call = R"("size": [512, 384], "views": ["turnaround"], "name": "Farmer")";
    project.ok("character.sheet", sheet_call(kFarmerPath, call));
    project.ok("character.sheet",
               sheet_call("characters/seeded.character.json", call + R"(, "out": "seeded/")"));
    CHECK(bytes_at(project, "characters/farmer.sheet.png") ==
          bytes_at(project, "seeded/farmer.sheet.png"));
}

TEST_CASE("character: a negative seed fails validation at /seed") {
    json::Value doc = parse(kFarmer);
    doc["seed"] = -1;
    const auto errors = world::validate_character(doc);
    REQUIRE_FALSE(errors.empty());
    CHECK(errors.front().path == "/seed");
    doc["seed"] = 1.5;
    CHECK_FALSE(world::validate_character(doc).empty());
    doc["seed"] = 0;
    CHECK(world::validate_character(doc).empty());
}

TEST_CASE("character.sheet: the title row shows the seed a recipe records") {
    std::map<std::string, std::string_view> files = kFiles;
    const std::string seeded = seeded_farmer();
    files["characters/seeded.character.json"] = seeded;
    Project project("seed_title_project", files);
    // Wide enough that the details after the name fit in the row.
    const std::string call = R"("size": [2048, 256], "views": ["title"], "name": "Farmer")";
    project.ok("character.sheet", sheet_call(kFarmerPath, call));
    project.ok("character.sheet",
               sheet_call("characters/seeded.character.json", call + R"(, "out": "seeded/")"));
    const slash::render::Image plain = png_at(project, "characters/farmer.sheet.png");
    const slash::render::Image with_seed = png_at(project, "seeded/farmer.sheet.png");
    REQUIRE(plain.width == with_seed.width);
    REQUIRE(plain.height == with_seed.height);
    // "  /  seed 7" is more text after the height, so the title row marks more pixels.
    CHECK(plain.pixels != with_seed.pixels);
    const int height = static_cast<int>(plain.height);
    CHECK(marked_in(with_seed, 0, height) > marked_in(plain, 0, height));
}

// ---- model.export ----

namespace {

// A crate with a "broken" variant: the lid is gone.
constexpr std::string_view kCrate = R"({"format": 1,
    "materials": {"pine": {"albedo_color": [0.78, 0.6, 0.36, 1]}},
    "parts": [{"name": "box", "shape": "box", "size": [0.5, 0.5, 0.5], "position": [0, 0.25, 0],
               "material": "pine"},
              {"name": "lid", "shape": "box", "size": [0.54, 0.03, 0.54],
               "position": [0, 0.515, 0], "material": "pine"}],
    "variants": {"broken": {"parts": {"lid": null}}}})";

// The knight with a groom in the place of its short hair.
std::string groomed_knight() {
    std::string text(kKnight);
    const std::string_view style = R"("hair": {"style": "short",)";
    text.replace(text.find(style), style.size(),
                 R"("hair": {"style": "short", "groom": "hair.groom.json",)");
    return text;
}

std::map<std::string, std::string_view> export_files(const std::string& groomed) {
    std::map<std::string, std::string_view> files = kFiles;
    files["props/crate.model.json"] = kCrate;
    files["characters/groomed.character.json"] = groomed;
    files["hair.groom.json"] = R"({"format": 1, "guides": 6, "length": 0.15})";
    return files;
}

// The triangles the model at `path` builds, as the session loads it.
std::size_t recipe_triangles(Project& project, std::string_view path) {
    auto model = project.session->assets().load<slash::scene3d::Model>(std::string(path));
    REQUIRE_MESSAGE(model.ok(), model.error().message);
    return slash::scene3d::summarize(*model.value()).triangles;
}

slash::scene3d::Model glb_at(Project& project, std::string_view path) {
    const std::string bytes = bytes_at(project, path);
    auto model = slash::scene3d::load_model(bytes, path, reader_of(project));
    REQUIRE_MESSAGE(model.ok(), model.error().message);
    return std::move(model).value();
}

} // namespace

TEST_CASE("model.export: a character recipe leaves as a .glb with its skin and animations") {
    const std::string groomed = groomed_knight();
    Project project("export_character_project", export_files(groomed));
    json::Value reply =
        project.ok("model.export", R"({"path": "characters/knight.character.json"})");
    CHECK(at(reply, "out").as_string() == "characters/knight.glb");
    REQUIRE(exists_at(project, "characters/knight.glb"));
    const slash::scene3d::Model model = glb_at(project, "characters/knight.glb");
    CHECK(model.skins.size() == 1);
    // A looping clip is written with "-loop" on its name, as Godot's importer expects.
    const auto clip = [&](std::string_view name) -> const slash::scene3d::ModelAnimation* {
        for (const auto& animation : model.animations) {
            if (animation.name == name) {
                return &animation;
            }
        }
        return nullptr;
    };
    for (const std::string_view looping : {"idle-loop", "walk-loop"}) {
        INFO(looping);
        REQUIRE(clip(looping) != nullptr);
        CHECK(clip(looping)->loop);
    }
    for (const std::string_view once : {"fist_right", "jaw_open"}) {
        INFO(once);
        REQUIRE(clip(once) != nullptr);
        CHECK_FALSE(clip(once)->loop);
    }
    // The file holds every triangle the recipe builds: the cape, the sword, all of it.
    const std::size_t built = recipe_triangles(project, "characters/knight.character.json");
    CHECK(built > 0);
    CHECK(at(reply, "triangles").as_int() == static_cast<std::int64_t>(built));
    // The reply says what the file holds.
    const slash::scene3d::ModelSummary summary = slash::scene3d::summarize(model);
    CHECK(summary.triangles == built);
    CHECK(at(reply, "triangles").as_int() == static_cast<std::int64_t>(summary.triangles));
    CHECK(at(reply, "nodes").as_int() == static_cast<std::int64_t>(model.nodes.size()));
    CHECK(at(reply, "skins").as_int() == 1);
    std::vector<std::string> names;
    for (const auto& animation : model.animations) {
        names.push_back(animation.name);
    }
    std::vector<std::string> listed;
    for (const json::Value& name : at(reply, "animations").as_array()) {
        listed.push_back(name.as_string());
    }
    CHECK(listed == names);
    CHECK(at(reply, "bytes").as_int() ==
          static_cast<std::int64_t>(bytes_at(project, "characters/knight.glb").size()));
    CHECK(at(reply, "left_out").as_array().empty());
    // files holds what was written, as every generator's reply does.
    const json::Value& files = at(reply, "files");
    REQUIRE(files.as_array().size() == 1);
    CHECK(at(files.as_array()[0], "path").as_string() == "characters/knight.glb");
    CHECK(at(files.as_array()[0], "bytes").as_int() == at(reply, "bytes").as_int());
    CHECK(at(files.as_array()[0], "hash").as_string() ==
          slash::sha256_hex(bytes_at(project, "characters/knight.glb")).substr(0, 12));
}

TEST_CASE("model.export: a groomed character reports its hair as left out") {
    const std::string groomed = groomed_knight();
    Project project("export_groom_project", export_files(groomed));
    json::Value reply =
        project.ok("model.export", R"({"path": "characters/groomed.character.json"})");
    const json::Value& left_out = at(reply, "left_out");
    REQUIRE(left_out.as_array().size() == 1);
    CHECK(left_out.as_array()[0].as_string() == "hair");
    REQUIRE(exists_at(project, "characters/groomed.glb"));
    // Its file holds every triangle the recipe builds, the scalp with them.
    const std::size_t built = recipe_triangles(project, "characters/groomed.character.json");
    CHECK(built > 0);
    CHECK(at(reply, "triangles").as_int() == static_cast<std::int64_t>(built));
    CHECK(slash::scene3d::summarize(glb_at(project, "characters/groomed.glb")).triangles == built);
    // A form of the recipe draws no hair, so none is left out.
    json::Value skeleton =
        project.ok("model.export", R"({"path": "characters/groomed.character.json::skeleton"})");
    CHECK(at(skeleton, "left_out").as_array().empty());
}

TEST_CASE("model.export: out must be a .glb and names where it is") {
    const std::string groomed = groomed_knight();
    Project project("export_out_project", export_files(groomed));
    command::Reply gltf =
        project.call("model.export", R"({"path": "props/crate.model.json", "out": "x.gltf"})");
    CHECK_FALSE(gltf.ok);
    CHECK(gltf.message.find("/out") != std::string::npos);
    CHECK_FALSE(exists_at(project, "x.gltf"));
    command::Reply outside =
        project.call("model.export", R"({"path": "props/crate.model.json", "out": "../x.glb"})");
    CHECK_FALSE(outside.ok);
    CHECK(outside.message.find("/out") != std::string::npos);
    command::Reply not_a_model = project.call("model.export", R"({"path": "hair.groom.json"})");
    CHECK_FALSE(not_a_model.ok);
    CHECK(not_a_model.message.find("/path") != std::string::npos);
    command::Reply missing =
        project.call("model.export", R"({"path": "props/nothing.model.json"})");
    CHECK_FALSE(missing.ok);
    CHECK(missing.message.find("/path") != std::string::npos);
    // A given out is used as it is.
    json::Value given = project.ok(
        "model.export", R"({"path": "props/crate.model.json", "out": "export/box.glb"})");
    CHECK(at(given, "out").as_string() == "export/box.glb");
    CHECK(exists_at(project, "export/box.glb"));
}

TEST_CASE("model.export: a model file isn't rewritten as its own export") {
    const std::string groomed = groomed_knight();
    Project project("export_source_project", export_files(groomed));
    project.ok("model.export", R"({"path": "props/crate.model.json"})");
    REQUIRE(exists_at(project, "props/crate.glb"));
    const std::string before = bytes_at(project, "props/crate.glb");
    // No out: a .glb's default is itself.
    command::Reply same = project.call("model.export", R"({"path": "props/crate.glb"})");
    CHECK_FALSE(same.ok);
    CHECK(same.message.find("/out") != std::string::npos);
    CHECK(same.message.find("another out") != std::string::npos);
    // The same file named as out is refused as well.
    command::Reply named =
        project.call("model.export", R"({"path": "props/crate.glb", "out": "props/crate.glb"})");
    CHECK_FALSE(named.ok);
    CHECK(named.message.find("/out") != std::string::npos);
    CHECK(bytes_at(project, "props/crate.glb") == before);
    // Another out writes a copy.
    project.ok("model.export", R"({"path": "props/crate.glb", "out": "props/copy.glb"})");
    CHECK(exists_at(project, "props/copy.glb"));
}

TEST_CASE("model.export: a recipe's variant is written beside the recipe under its name") {
    const std::string groomed = groomed_knight();
    Project project("export_variant_project", export_files(groomed));
    json::Value whole = project.ok("model.export", R"({"path": "props/crate.model.json"})");
    CHECK(at(whole, "out").as_string() == "props/crate.glb");
    json::Value broken =
        project.ok("model.export", R"({"path": "props/crate.model.json::broken"})");
    CHECK(at(broken, "out").as_string() == "props/crate.broken.glb");
    REQUIRE(exists_at(project, "props/crate.broken.glb"));
    // The variant has no lid, so it has fewer triangles than the whole crate.
    CHECK(at(broken, "triangles").as_int() < at(whole, "triangles").as_int());
    CHECK(at(broken, "triangles").as_int() ==
          static_cast<std::int64_t>(
              slash::scene3d::summarize(glb_at(project, "props/crate.broken.glb")).triangles));
}

TEST_CASE("model.export: undo takes the file away, and a repeat leaves it alone") {
    const std::string groomed = groomed_knight();
    Project project("export_undo_project", export_files(groomed));
    const std::string call = R"({"path": "props/crate.model.json"})";
    project.ok("model.export", call);
    REQUIRE(exists_at(project, "props/crate.glb"));
    project.ok("undo");
    CHECK_FALSE(exists_at(project, "props/crate.glb"));
    project.ok("model.export", call);
    const std::string first = bytes_at(project, "props/crate.glb");
    json::Value again = project.ok("model.export", call);
    CHECK(bytes_at(project, "props/crate.glb") == first);
    CHECK(again.find("unchanged") != nullptr);
    // A dry run writes nothing.
    project.ok("undo");
    CHECK_FALSE(exists_at(project, "props/crate.glb"));
    json::Value dry =
        project.ok("model.export", R"({"path": "props/crate.model.json", "dry_run": true})");
    CHECK(dry["dry_run"].as_bool());
    const json::Value& listed = at(at(dry, "result"), "files").as_array()[0];
    CHECK(at(listed, "path").as_string() == "props/crate.glb");
    CHECK_FALSE(exists_at(project, "props/crate.glb"));
    // What it lists is what a real run then writes.
    project.ok("model.export", call);
    CHECK(at(listed, "bytes").as_int() ==
          static_cast<std::int64_t>(bytes_at(project, "props/crate.glb").size()));
    CHECK(at(listed, "hash").as_string() ==
          slash::sha256_hex(bytes_at(project, "props/crate.glb")).substr(0, 12));
}

// ---- character.sheet's sprites ----

namespace {

constexpr std::string_view kFarmerAtlas = "characters/farmer.png";
constexpr std::string_view kFarmerFrames = "characters/farmer.frames.json";

// A figure whose face and hair tell its way apart: red skin in front, a blue ponytail behind.
constexpr std::string_view kSignpost = R"({"format": 1, "name": "Signpost",
    "body": {"height": 1.7, "skin": [0.85, 0.12, 0.1]},
    "hair": {"style": "ponytail", "color": [0.08, 0.12, 0.85], "length": 0.7},
    "clothing": [{"kind": "shirt", "color": [0.2, 0.6, 0.2]},
                 {"kind": "pants", "color": [0.3, 0.3, 0.3]}]})";
// A kick of the near leg, by the cut-out's bone name.
constexpr std::string_view kKick = R"({"format": 1, "animations": {"kick": {"length": 1,
    "tracks": [{"target": "upper_leg_front", "path": "Transform2D/rotation",
                "keys": [{"time": 0, "value": 0}, {"time": 1, "value": -1.2}]}]}}})";
// The farmer's model walk, played from a library.
constexpr std::string_view kStroll = R"({"format": 1, "animations": {"stroll": {
    "from": {"model": "characters/farmer.character.json", "animation": "walk"}}}})";
// An animation from a model that isn't there.
constexpr std::string_view kStray = R"({"format": 1, "animations": {"stray": {
    "from": {"model": "missing.glb", "animation": "walk"}}}})";

std::map<std::string, std::string_view> sprite_files() {
    std::map<std::string, std::string_view> files = kFiles;
    files["characters/signpost.character.json"] = kSignpost;
    files["kick.anim.json"] = kKick;
    files["stroll.anim.json"] = kStroll;
    files["stray.anim.json"] = kStray;
    return files;
}

// How many pixels of a head lean to red (the signpost's skin) in the top `rows` opaque rows.
int skin_in_head(const slash::render::Image& image, int rows) {
    const int top = opaque_rows(image).first;
    REQUIRE(top >= 0);
    int count = 0;
    for (int y = top; y < top + rows && y < static_cast<int>(image.height); ++y) {
        for (int x = 0; x < static_cast<int>(image.width); ++x) {
            if (alpha_at(image, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) >=
                    128 &&
                channel_at(image, x, y, 0) > channel_at(image, x, y, 2) + 30) {
                ++count;
            }
        }
    }
    return count;
}

// The row a grounded sprite's lowest opaque pixel stands on: 5% of the cell above its bottom.
int ground_row(int cell) {
    return cell - 1 - static_cast<int>(std::lround(0.05 * cell));
}

std::string sprites_call(std::string_view recipe, std::string_view sprites) {
    return recipe_call(recipe, R"("export": ["sprites"], "sprites": )" + std::string(sprites));
}

// Each animation's frames, cut from the atlas a .frames.json names.
std::map<std::string, std::vector<slash::render::Image>> sprite_cells(Project& project,
                                                                      std::string_view path) {
    auto parsed = slash::canvas::parse_sprite_frames(file_json(project, path));
    REQUIRE_MESSAGE(parsed.ok(), parsed.error().message);
    std::map<std::string, slash::render::Image> atlases;
    std::map<std::string, std::vector<slash::render::Image>> out;
    for (const auto& [name, animation] : parsed.value().animations) {
        for (const slash::canvas::SpriteFrame& frame : animation.frames) {
            if (!atlases.contains(frame.texture)) {
                atlases[frame.texture] = png_at(project, frame.texture);
            }
            auto cells = slash::canvas::slice_sheet(atlases[frame.texture], frame.hframes,
                                                    frame.vframes, false);
            REQUIRE(cells.ok());
            REQUIRE(static_cast<std::size_t>(frame.frame) < cells.value().size());
            out[name].push_back(cells.value()[static_cast<std::size_t>(frame.frame)]);
        }
    }
    return out;
}

// The mean column of a head's pixels whose color leans to red (skin) or blue (hair), in the
// top `rows` opaque rows of the figure.
std::pair<double, double> face_and_hair(const slash::render::Image& image, int rows) {
    const int top = opaque_rows(image).first;
    REQUIRE(top >= 0);
    double red = 0.0;
    double blue = 0.0;
    int reds = 0;
    int blues = 0;
    for (int y = top; y < top + rows && y < static_cast<int>(image.height); ++y) {
        for (int x = 0; x < static_cast<int>(image.width); ++x) {
            if (alpha_at(image, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) <
                128) {
                continue;
            }
            const int r = channel_at(image, x, y, 0);
            const int b = channel_at(image, x, y, 2);
            if (r > b + 30) {
                red += x;
                ++reds;
            } else if (b > r + 30) {
                blue += x;
                ++blues;
            }
        }
    }
    REQUIRE(reds > 0);
    REQUIRE(blues > 0);
    return {red / reds, blue / blues};
}

} // namespace

TEST_CASE("character.sheet: sprites default to idle and walk, eight frames each") {
    Project project("sprites_default_project", kFiles);
    json::Value reply =
        project.ok("character.sheet", recipe_call(kFarmerPath, R"("export": ["sprites"])"));
    // Only the sprites are asked for, so there is no sheet.
    CHECK_FALSE(exists_at(project, kFarmerSheet));
    const json::Array& files = at(reply, "files").as_array();
    REQUIRE(files.size() == 2);
    CHECK(at(files[0], "path").as_string() == kFarmerAtlas);
    CHECK(at(files[1], "path").as_string() == kFarmerFrames);
    for (const json::Value& file : files) {
        const std::string bytes = bytes_at(project, at(file, "path").as_string());
        CHECK(at(file, "bytes").as_int() == static_cast<std::int64_t>(bytes.size()));
        CHECK(at(file, "hash").as_string() == slash::sha256_hex(bytes).substr(0, 12));
    }
    const json::Value& summary = at(reply, "sprites");
    CHECK(joined(at(summary, "animations")) == "idle,walk");
    CHECK(at(summary, "frames").as_int() == 8);
    CHECK(at(summary, "cell").as_int() == 128);

    auto parsed = slash::canvas::parse_sprite_frames(file_json(project, kFarmerFrames));
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().animations.size() == 2);
    for (const std::string_view name : {"idle", "walk"}) {
        INFO(name);
        const auto found = parsed.value().animations.find(name);
        REQUIRE(found != parsed.value().animations.end());
        CHECK(found->second.frames.size() == 8);
        CHECK(found->second.fps == doctest::Approx(8.0));
        CHECK(found->second.loop);
        CHECK(found->second.frames[0].texture == kFarmerAtlas);
    }
    const slash::render::Image atlas = png_at(project, kFarmerAtlas);
    CHECK(atlas.width == static_cast<std::uint32_t>(at(summary, "columns").as_int()) * 128);
    CHECK(atlas.height == static_cast<std::uint32_t>(at(summary, "rows").as_int()) * 128);
    // Every cell is clear at its corners.
    for (std::uint32_t y = 0; y < atlas.height; y += 128) {
        for (std::uint32_t x = 0; x < atlas.width; x += 128) {
            CHECK(alpha_at(atlas, x, y) == 0);
            CHECK(alpha_at(atlas, x + 127, y) == 0);
            CHECK(alpha_at(atlas, x, y + 127) == 0);
            CHECK(alpha_at(atlas, x + 127, y + 127) == 0);
        }
    }
    // The walk follows from frame to frame, with no jump and no empty frame, and moves.
    const auto cells = sprite_cells(project, kFarmerFrames);
    const std::vector<slash::render::Image>& walk = cells.at("walk");
    const slash::canvas::SheetCheck check = slash::canvas::check_frames(walk, true);
    for (const slash::canvas::FrameIssue& issue : check.issues) {
        INFO(issue.message);
        CHECK(issue.kind != "jump");
        CHECK(issue.kind != "empty");
    }
    CHECK(walk[0].pixels != walk[2].pixels);
    // One undo takes both files away.
    project.ok("undo");
    CHECK_FALSE(exists_at(project, kFarmerAtlas));
    CHECK_FALSE(exists_at(project, kFarmerFrames));
}

TEST_CASE("character.sheet: every frame of a sprite walk stands on one ground line") {
    Project project("sprites_ground_project", kFiles);
    for (const std::string_view from : {"cutout", "model"}) {
        INFO(from);
        project.ok("character.sheet",
                   sprites_call(kFarmerPath, R"({"animations": ["walk"], "from": ")" +
                                                 std::string(from) +
                                                 R"(", "frames": 4, "cell": 64})"));
        const std::vector<slash::render::Image> walk = sprite_cells(project, kFarmerFrames)["walk"];
        REQUIRE(walk.size() == 4);
        // The ground line is 5% of the cell above its bottom row.
        const int ground = ground_row(64);
        CHECK(ground == 60);
        for (const slash::render::Image& frame : walk) {
            CHECK(opaque_rows(frame).second == ground);
        }
        // The height fills 90% of the cell by default, about 58 pixels, standing at the passing
        // pose (no hip dip, one leg straight).
        const auto [top, bottom] = opaque_rows(walk[0]);
        CHECK(bottom - top + 1 == doctest::Approx(0.9 * 64).epsilon(0.08));
        // The legs move between frames.
        CHECK(walk[0].pixels != walk[1].pixels);
    }
}

TEST_CASE("character.sheet: model sprites in four directions face their way") {
    Project project("sprites_directions_project", sprite_files());
    json::Value reply =
        project.ok("character.sheet",
                   sprites_call("characters/signpost.character.json",
                                R"({"animations": ["idle"], "from": "model", "directions": 4,
                         "frames": 2, "cell": 128})"));
    CHECK(joined(at(at(reply, "sprites"), "animations")) == "idle_s,idle_e,idle_n,idle_w");
    const auto cells = sprite_cells(project, "characters/signpost.frames.json");
    CHECK(cells.size() == 4);
    for (const std::string_view name : {"idle_s", "idle_e", "idle_n", "idle_w"}) {
        INFO(name);
        REQUIRE(cells.contains(std::string(name)));
        CHECK(cells.at(std::string(name)).size() == 2);
    }
    // The face (red) is ahead of the ponytail (blue): right of it facing east, left facing west.
    const auto [east_face, east_hair] = face_and_hair(cells.at("idle_e")[0], 20);
    CHECK(east_face > east_hair + 2.0);
    const auto [west_face, west_hair] = face_and_hair(cells.at("idle_w")[0], 20);
    CHECK(west_face < west_hair - 2.0);
    // Facing the viewer the head shows the face; from behind, mostly the hair.
    const int south = skin_in_head(cells.at("idle_s")[0], 20);
    const int north = skin_in_head(cells.at("idle_n")[0], 20);
    INFO("skin facing south " << south << ", north " << north);
    CHECK(south > north);
}

TEST_CASE("character.sheet: model sprites in eight directions are named in order") {
    Project project("sprites_eight_project", kFiles);
    json::Value reply = project.ok(
        "character.sheet",
        sprites_call(kFarmerPath, R"({"animations": ["idle"], "from": "model", "directions": 8,
                                     "frames": 2, "cell": 64})"));
    CHECK(joined(at(at(reply, "sprites"), "animations")) ==
          "idle_s,idle_e,idle_n,idle_w,idle_se,idle_ne,idle_nw,idle_sw");
    const auto cells = sprite_cells(project, kFarmerFrames);
    REQUIRE(cells.size() == 8);
    // Each way shows the figure differently.
    std::set<std::vector<std::uint8_t>> looks;
    for (const auto& [name, frames] : cells) {
        INFO(name);
        REQUIRE(frames.size() == 2);
        looks.insert(frames[0].pixels);
    }
    CHECK(looks.size() == 8);
}

TEST_CASE("character.sheet: model sprites from the top are centered, not grounded") {
    Project project("sprites_top_project", kFiles);
    project.ok("character.sheet",
               sprites_call(kFarmerPath, R"({"animations": ["idle"], "from": "model",
                                            "view": "top", "frames": 2, "cell": 64})"));
    const std::vector<slash::render::Image> idle = sprite_cells(project, kFarmerFrames)["idle"];
    REQUIRE(idle.size() == 2);
    for (const slash::render::Image& frame : idle) {
        const auto [top, bottom] = opaque_rows(frame);
        const auto [left, right] = opaque_columns(frame);
        REQUIRE(top >= 0);
        INFO("rows " << top << " to " << bottom << ", columns " << left << " to " << right);
        // From above, the figure sits in the middle of its cell...
        CHECK(std::abs((top + bottom + 1) - 64) <= 3);
        CHECK(std::abs((left + right + 1) - 64) <= 3);
        // ...not stood on the ground line.
        CHECK(bottom != ground_row(64));
        CHECK(bottom < ground_row(64) - 4);
    }
}

TEST_CASE("character.sheet: a model plays an animation library's animation from its own") {
    Project project("sprites_model_library_project", sprite_files());
    json::Value reply = project.ok(
        "character.sheet", sprites_call(kFarmerPath, R"({"animations": ["stroll"], "from": "model",
                                     "animation_library": "stroll.anim.json", "frames": 2,
                                     "cell": 64})"));
    CHECK(joined(at(at(reply, "sprites"), "animations")) == "stroll");
    const std::vector<slash::render::Image> stroll = sprite_cells(project, kFarmerFrames)["stroll"];
    REQUIRE(stroll.size() == 2);
    // Half a walk apart, the legs have swapped: the frames differ, and both stand on the ground.
    CHECK(stroll[0].pixels != stroll[1].pixels);
    for (const slash::render::Image& frame : stroll) {
        CHECK(opaque_rows(frame).second == ground_row(64));
    }
}

TEST_CASE("character.sheet: sprites cut at their cells' edges are reported") {
    Project project("sprites_clipped_project", kFiles);
    // At 80 pixels a meter the 1.6 m farmer is 128 pixels tall, twice the cell.
    json::Value reply = project.ok(
        "character.sheet",
        sprites_call(kFarmerPath, R"({"animations": ["idle", "walk"], "frames": 2, "cell": 64,
                                     "pixels_per_meter": 80})"));
    CHECK(joined(at(at(reply, "sprites"), "clipped")) == "idle,walk");
    // At 30 pixels a meter she and her hat fit, with room to spare, and nothing is reported.
    json::Value fits =
        project.ok("character.sheet",
                   sprites_call(kFarmerPath, R"({"animations": ["walk"], "frames": 2, "cell": 64,
                                     "pixels_per_meter": 30})"));
    CHECK(at(fits, "sprites").find("clipped") == nullptr);
}

TEST_CASE("character.sheet: a bad sprites param fails before the sheet is drawn") {
    Project project("sprites_first_project", sprite_files());
    // The default export draws the sheet and writes a .glb and prefabs too; the misspelt
    // animation stops all of them.
    command::Reply misspelt = project.call(
        "character.sheet", recipe_call(kFarmerPath, R"("sprites": {"animations": ["wlak"]})"));
    CHECK_FALSE(misspelt.ok);
    INFO(misspelt.message);
    CHECK(misspelt.message.find("/sprites/animations/0") != std::string::npos);
    CHECK(misspelt.message.find(R"(did you mean "walk")") != std::string::npos);
    CHECK_FALSE(exists_at(project, kFarmerSheet));
    CHECK_FALSE(exists_at(project, kFarmerAtlas));
    CHECK_FALSE(exists_at(project, kFarmerFrames));
    CHECK_FALSE(exists_at(project, "characters/farmer.glb"));
    CHECK_FALSE(exists_at(project, "characters/farmer.scene.json"));
}

TEST_CASE("character.sheet: a library animation from a missing model fails at the library") {
    Project project("sprites_stray_project", sprite_files());
    command::Reply stray =
        project.call("character.sheet", sprites_call(kFarmerPath, R"({"animations": ["stray"],
                                     "animation_library": "stray.anim.json", "frames": 2,
                                     "cell": 64})"));
    CHECK_FALSE(stray.ok);
    INFO(stray.message);
    CHECK(stray.message.find("/sprites/animation_library") != std::string::npos);
    CHECK(stray.message.find("/recipe") == std::string::npos);
    CHECK_FALSE(exists_at(project, kFarmerAtlas));
    CHECK_FALSE(exists_at(project, kFarmerFrames));
}

TEST_CASE("character.sheet: pixel-art sprites keep to their palette and outline") {
    Project project("sprites_pixel_project", kFiles);
    project.ok("character.sheet",
               sprites_call(kFarmerPath, R"({"animations": ["walk"], "frames": 2, "cell": 64,
                                            "pixel_art": {"colors": 16}})"));
    const slash::render::Image atlas = png_at(project, kFarmerAtlas);
    std::map<std::uint32_t, int> colors;
    bool solid_or_clear = true;
    for (std::size_t i = 0; i + 3 < atlas.pixels.size(); i += 4) {
        const std::uint8_t alpha = atlas.pixels[i + 3];
        solid_or_clear = solid_or_clear && (alpha == 0 || alpha == 255);
        if (alpha != 0) {
            const std::uint32_t key = (static_cast<std::uint32_t>(atlas.pixels[i]) << 16U) |
                                      (static_cast<std::uint32_t>(atlas.pixels[i + 1]) << 8U) |
                                      atlas.pixels[i + 2];
            ++colors[key];
        }
    }
    CHECK(solid_or_clear);
    CHECK(colors.size() > 2);
    CHECK(colors.size() <= 16);
    // Each frame's edge is drawn in one color.
    auto cells = sprite_cells(project, kFarmerFrames);
    for (const slash::render::Image& frame : cells["walk"]) {
        CHECK(slash::canvas::outline_of(frame).has_value());
    }
}

TEST_CASE("character.sheet: an unknown sprite animation fails at its place with the closest") {
    Project project("sprites_names_project", sprite_files());
    command::Reply misspelt = project.call(
        "character.sheet", sprites_call(kFarmerPath, R"({"animations": ["idle", "wlak"]})"));
    CHECK_FALSE(misspelt.ok);
    INFO(misspelt.message);
    CHECK(misspelt.message.find("/sprites/animations/1") != std::string::npos);
    CHECK(misspelt.message.find(R"(did you mean "walk")") != std::string::npos);
    // A model's clips are its own: the hands' poses and the jaw too.
    command::Reply model =
        project.call("character.sheet",
                     sprites_call(kFarmerPath, R"({"animations": ["jaw_opne"], "from": "model"})"));
    CHECK_FALSE(model.ok);
    INFO(model.message);
    CHECK(model.message.find("/sprites/animations/0") != std::string::npos);
    CHECK(model.message.find(R"(did you mean "jaw_open")") != std::string::npos);
    // A library's animations are its own.
    command::Reply library = project.call(
        "character.sheet",
        sprites_call(kFarmerPath,
                     R"({"animations": ["kik"], "animation_library": "kick.anim.json"})"));
    CHECK_FALSE(library.ok);
    INFO(library.message);
    CHECK(library.message.find("/sprites/animations/0") != std::string::npos);
    CHECK(library.message.find(R"(did you mean "kick")") != std::string::npos);
    // A view and directions are the model's.
    for (const std::string_view field : {"view", "directions"}) {
        const std::string value = field == "view" ? R"("top")" : "4";
        command::Reply cutout =
            project.call("character.sheet", sprites_call(kFarmerPath, R"({")" + std::string(field) +
                                                                          R"(": )" + value + "}"));
        CHECK_FALSE(cutout.ok);
        INFO(cutout.message);
        CHECK(cutout.message.find("/sprites/" + std::string(field)) != std::string::npos);
        CHECK(cutout.message.find("model") != std::string::npos);
    }
    // A sheet too tall to pack fails before anything is drawn: two animations eight ways, 32
    // frames of 512 pixels, 16 to a row, are 32 rows.
    command::Reply tall = project.call(
        "character.sheet",
        sprites_call(kFarmerPath,
                     R"({"from": "model", "directions": 8, "frames": 32, "cell": 512})"));
    CHECK_FALSE(tall.ok);
    INFO(tall.message);
    CHECK(tall.message.find("/sprites/cell") != std::string::npos);
    CHECK(tall.message.find("16384") != std::string::npos);
    CHECK_FALSE(exists_at(project, kFarmerAtlas));
    CHECK_FALSE(exists_at(project, kFarmerFrames));
}

TEST_CASE("character.sheet: the same sprites make the same bytes") {
    Project project("sprites_repeat_project", kFiles);
    for (const std::string_view sprites :
         {R"({"animations": ["walk"], "frames": 4, "cell": 64, "pixel_art": {}})",
          R"({"animations": ["idle"], "from": "model", "view": "three_quarter", "frames": 2,
              "cell": 64})"}) {
        INFO(sprites);
        const std::string call = sprites_call(kFarmerPath, sprites);
        project.ok("character.sheet", call);
        const std::string atlas = bytes_at(project, kFarmerAtlas);
        const std::string frames = bytes_at(project, kFarmerFrames);
        project.ok("undo");
        REQUIRE_FALSE(exists_at(project, kFarmerAtlas));
        project.ok("character.sheet", call);
        CHECK(bytes_at(project, kFarmerAtlas) == atlas);
        CHECK(bytes_at(project, kFarmerFrames) == frames);
        project.ok("undo");
    }
}

TEST_CASE("character.sheet: a cut-out plays an animation library's tracks on its bones") {
    Project project("sprites_library_project", sprite_files());
    json::Value reply = project.ok(
        "character.sheet",
        sprites_call(kFarmerPath, R"({"animations": ["kick"], "animation_library": "kick.anim.json",
                                     "frames": 2, "cell": 64})"));
    CHECK(joined(at(at(reply, "sprites"), "animations")) == "kick");
    const std::vector<slash::render::Image> kick = sprite_cells(project, kFarmerFrames)["kick"];
    REQUIRE(kick.size() == 2);
    // Half a second in, the near leg is raised: the frames differ.
    CHECK(kick[0].pixels != kick[1].pixels);
}

TEST_CASE("character.sheet: a sprites param adds the sprites to an export that leaves them out") {
    Project project("sprites_with_sheet_project", kFiles);
    json::Value reply = project.ok(
        "character.sheet", sheet_call(kFarmerPath, R"("size": [256, 256], "views": ["title"],
                                    "sprites": {"animations": ["idle"], "frames": 2, "cell": 32})"));
    const json::Array& files = at(reply, "files").as_array();
    REQUIRE(files.size() == 3);
    CHECK(at(files[0], "path").as_string() == kFarmerSheet);
    CHECK(at(files[1], "path").as_string() == kFarmerAtlas);
    CHECK(at(files[2], "path").as_string() == kFarmerFrames);
    CHECK(at(reply, "sheet").as_string() == kFarmerSheet);
    CHECK(exists_at(project, kFarmerSheet));
    CHECK(exists_at(project, kFarmerAtlas));
    CHECK(exists_at(project, kFarmerFrames));
}

// ---- character.sheet's export: the .glb, the scene and the prefabs ----

namespace {

constexpr std::string_view kFarmerGlb = "characters/farmer.glb";
constexpr std::string_view kFarmerScene = "characters/farmer.scene.json";
constexpr std::string_view kFarmerCutoutPrefab = "characters/farmer_2d.prefab.json";
constexpr std::string_view kFarmerSpritePrefab = "characters/farmer_sprites.prefab.json";

// The paths a reply's files list, in order, joined.
std::string paths_of(const json::Value& reply) {
    std::string out;
    for (const json::Value& file : at(reply, "files").as_array()) {
        out += (out.empty() ? "" : ",") + at(file, "path").as_string();
    }
    return out;
}

std::string joined_paths(std::initializer_list<std::string_view> paths) {
    std::string out;
    for (const std::string_view path : paths) {
        out += (out.empty() ? "" : ",") + std::string(path);
    }
    return out;
}

// A component a prefab file holds, as written.
json::Value component_in(Project& project, std::string_view prefab, std::string_view name) {
    const json::Value read = file_json(project, prefab);
    return at(at(read, "components"), name);
}

const world::Sprite2D& sprite_of(Project& project, std::string_view id) {
    const entt::entity entity = project.session->world().find(id);
    REQUIRE((entity != entt::null));
    const auto* sprite = project.session->world().ecs().try_get<world::Sprite2D>(entity);
    REQUIRE(sprite != nullptr);
    return *sprite;
}

// The ticks (at 60 a second) that show one frame of a sprite animation at `fps`, rounded up.
int ticks_for_a_frame(double fps) {
    return static_cast<int>(std::ceil(60.0 / fps));
}

} // namespace

TEST_CASE(
    "character.sheet: the default export writes the sheet, sprites, .glb, scene and prefabs") {
    Project project("export_all_project", kFiles);
    // A small sheet keeps the call quick; with export left out, all four are written.
    const std::string seven =
        joined_paths({kFarmerSheet, kFarmerAtlas, kFarmerFrames, kFarmerGlb, kFarmerScene,
                      kFarmerCutoutPrefab, kFarmerSpritePrefab});

    // A dry run draws and builds everything, lists the seven files and writes none.
    json::Value dry = project.ok(
        "character.sheet", recipe_call(kFarmerPath, std::string(kText) + R"(, "dry_run": true)"));
    const json::Value& listed = at(dry, "result");
    CHECK(paths_of(listed) == seven);
    for (const json::Value& file : at(listed, "files").as_array()) {
        CHECK_FALSE(exists_at(project, at(file, "path").as_string()));
    }

    json::Value reply = project.ok("character.sheet", recipe_call(kFarmerPath, kText));
    REQUIRE(paths_of(reply) == seven);
    const json::Array& files = at(reply, "files").as_array();
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string& path = at(files[i], "path").as_string();
        INFO(path);
        const std::string bytes = bytes_at(project, path);
        CHECK(at(files[i], "bytes").as_int() == static_cast<std::int64_t>(bytes.size()));
        CHECK(at(files[i], "hash").as_string() == slash::sha256_hex(bytes).substr(0, 12));
        // What the dry run listed is what was written.
        CHECK(at(at(listed, "files").as_array()[i], "hash").as_string() ==
              at(files[i], "hash").as_string());
    }
    // The .glb holds the model with its loops; the farmer has no groom, so nothing is left out.
    const json::Value& glb = at(reply, "glb");
    CHECK(at(glb, "triangles").as_int() > 0);
    CHECK(contains(at(glb, "animations"), "idle-loop"));
    CHECK(contains(at(glb, "animations"), "walk-loop"));
    CHECK(glb.find("left_out") == nullptr);

    // One undo takes all seven away, and redo brings them back.
    project.ok("undo");
    for (const json::Value& file : files) {
        CHECK_FALSE(exists_at(project, at(file, "path").as_string()));
    }
    project.ok("redo");
    for (const json::Value& file : files) {
        CHECK(exists_at(project, at(file, "path").as_string()));
    }

    // The scene's root is the character, named by the slug, at the origin.
    const json::Value scene = file_json(project, kFarmerScene);
    CHECK(at(scene, "root").as_string() == "farmer");
    CHECK(at(at(scene, "entities"), "farmer").find("components") != nullptr);
    // Another scene places it with extends: its modifier children come with it.
    REQUIRE(slash::platform::write_file(project.root + "/town.scene.json",
                                        R"({"format": 1, "entities": {
              "hero": {"extends": "characters/farmer.scene.json"}}})")
                .ok());
    project.ok("scene.open", R"({"path": "town.scene.json"})");
    world::World& town = project.session->world();
    const entt::entity hero = town.find("hero");
    REQUIRE((hero != entt::null));
    REQUIRE(town.ecs().all_of<world::Model3D>(hero));
    CHECK(town.ecs().get<world::Model3D>(hero).mesh == kFarmerPath);
    CHECK((town.find("hero/farmer_twists") != entt::null));

    // The 2D prefab is the cut-out at the sprites' scale: by default, 90% of a 128 pixel cell
    // for the height with the hat.
    const json::Value cutout = component_in(project, kFarmerCutoutPrefab, "Character2D");
    CHECK(at(cutout, "recipe").as_string() == kFarmerPath);
    const float ppm =
        command::character::default_pixels_per_meter(recipe_at(project, kFarmerPath), 128);
    CHECK(at(cutout, "pixels_per_meter").as_double() == doctest::Approx(ppm));
    // The sprite prefab plays the first animation of the .frames.json.
    const json::Value flipbook = component_in(project, kFarmerSpritePrefab, "Flipbook2D");
    CHECK(at(flipbook, "sprite_frames").as_string() == kFarmerFrames);
    CHECK(at(flipbook, "animation").as_string() == "idle");

    // Both open in a scene: the cut-out grows its bones, and the sprite plays.
    project.ok("entity.create",
               R"({"id": "walker", "extends": "characters/farmer_2d.prefab.json"})");
    project.ok("entity.create",
               R"({"id": "sprite", "extends": "characters/farmer_sprites.prefab.json"})");
    project.ok("step", R"({"ticks": )" + std::to_string(ticks_for_a_frame(8.0)) + "}");
    CHECK((town.find("walker_head") != entt::null));
    const entt::entity sprite = town.find("sprite");
    REQUIRE((sprite != entt::null));
    CHECK(town.ecs().get<world::Flipbook2D>(sprite).frame == 1);
    const world::Sprite2D& drawn = sprite_of(project, "sprite");
    CHECK(drawn.texture == kFarmerAtlas);
    CHECK(drawn.filter == "inherit");
    // The sprite's offset stands the frames' ground line on the entity's origin, where the
    // cut-out's feet are: the lowest opaque row of a 128 pixel cell is 121, whose bottom edge is
    // 122 - 64 = 58 pixels below the middle of a centered sprite.
    const slash::render::Image first = sprite_cells(project, kFarmerFrames)["idle"].front();
    const int ground = opaque_rows(first).second;
    CHECK(ground == ground_row(128));
    CHECK(drawn.offset.x == 0.0F);
    CHECK(drawn.offset.y == doctest::Approx(-58.0));
    CHECK(static_cast<double>(ground + 1) - 64.0 + drawn.offset.y == doctest::Approx(0.0));
}

TEST_CASE("character.sheet: export glb writes only the .glb, and says the hair is left out") {
    const std::string groomed = groomed_knight();
    Project project("export_glb_only_project", export_files(groomed));
    constexpr std::string_view recipe = "characters/groomed.character.json";
    json::Value reply = project.ok("character.sheet", recipe_call(recipe, R"("export": ["glb"])"));
    CHECK(paths_of(reply) == "characters/groomed.glb");
    // The .glb was built on a stage: the session's assets hold no character.
    CHECK(slash::json::write(project.ok("asset.list")).find(".character.json") ==
          std::string::npos);
    CHECK(reply.find("sheet") == nullptr);
    CHECK(reply.find("sprites") == nullptr);
    for (const std::string_view other :
         {"characters/groomed.sheet.png", "characters/groomed.png",
          "characters/groomed.frames.json", "characters/groomed.scene.json",
          "characters/groomed_2d.prefab.json", "characters/groomed_sprites.prefab.json"}) {
        CHECK_FALSE(exists_at(project, other));
    }
    // The file is model.export's: every triangle the recipe builds, the loops, and the groom's
    // strands left out.
    const json::Value& glb = at(reply, "glb");
    CHECK(at(glb, "triangles").as_int() ==
          static_cast<std::int64_t>(recipe_triangles(project, recipe)));
    CHECK(contains(at(glb, "animations"), "walk-loop"));
    REQUIRE(glb.find("left_out") != nullptr);
    CHECK(joined(at(glb, "left_out")) == "hair");
    CHECK(slash::scene3d::summarize(glb_at(project, "characters/groomed.glb")).triangles ==
          static_cast<std::size_t>(at(glb, "triangles").as_int()));
}

TEST_CASE("character.sheet: prefabs without sprites leave the sprite prefab out") {
    Project project("export_prefabs_project", kFiles);
    json::Value reply = project.ok(
        "character.sheet",
        recipe_call(kFarmerPath, std::string(kText) + R"(, "export": ["sheet", "prefabs"])"));
    CHECK(paths_of(reply) == joined_paths({kFarmerSheet, kFarmerScene, kFarmerCutoutPrefab}));
    CHECK_FALSE(exists_at(project, kFarmerSpritePrefab));
    CHECK_FALSE(exists_at(project, kFarmerAtlas));
    CHECK_FALSE(exists_at(project, kFarmerGlb));
    // The cut-out keeps the scale its sprites would have, though none were drawn.
    const float ppm =
        command::character::default_pixels_per_meter(recipe_at(project, kFarmerPath), 128);
    CHECK(at(component_in(project, kFarmerCutoutPrefab, "Character2D"), "pixels_per_meter")
              .as_double() == doctest::Approx(ppm));
}

TEST_CASE("character.sheet: the sprite prefab follows the sprites' scale, view and pixel art") {
    Project project("export_sprite_prefab_project", kFiles);
    json::Value reply = project.ok(
        "character.sheet",
        recipe_call(kFarmerPath, R"("export": ["prefabs"], "sprites": {"animations": ["walk"],
                    "frames": 2, "cell": 64, "pixels_per_meter": 40, "pixel_art": {}})"));
    // The sprites param adds the sprites, so their prefab is written too.
    CHECK(paths_of(reply) == joined_paths({kFarmerAtlas, kFarmerFrames, kFarmerScene,
                                           kFarmerCutoutPrefab, kFarmerSpritePrefab}));
    CHECK(at(component_in(project, kFarmerCutoutPrefab, "Character2D"), "pixels_per_meter")
              .as_double() == doctest::Approx(40.0));
    const json::Value flipbook = component_in(project, kFarmerSpritePrefab, "Flipbook2D");
    CHECK(at(flipbook, "animation").as_string() == "walk");
    const json::Value sprite = component_in(project, kFarmerSpritePrefab, "Sprite2D");
    CHECK(at(sprite, "filter").as_string() == "nearest");
    // A 64 pixel cell's ground line is 3 pixels above its bottom edge, 29 below its middle.
    CHECK(at(sprite, "offset").as_array()[0].as_double() == doctest::Approx(0.0));
    CHECK(at(sprite, "offset").as_array()[1].as_double() == doctest::Approx(-29.0));
    CHECK(static_cast<double>(ground_row(64) + 1) - 32.0 +
              at(sprite, "offset").as_array()[1].as_double() ==
          doctest::Approx(0.0));

    // From the top nothing is grounded, so the frames' middle is the origin; with four
    // directions the first animation faces the viewer.
    project.ok("character.sheet",
               recipe_call(kFarmerPath, R"("export": ["prefabs"], "sprites": {"from": "model",
                           "view": "top", "directions": 4, "animations": ["idle"], "frames": 2,
                           "cell": 32})"));
    CHECK(at(component_in(project, kFarmerSpritePrefab, "Flipbook2D"), "animation").as_string() ==
          "idle_s");
    const json::Value top = file_json(project, kFarmerSpritePrefab);
    const json::Value* top_sprite = at(top, "components").find("Sprite2D");
    // An offset of (0, 0) and a smooth filter are the defaults, which a prefab leaves out.
    CHECK((top_sprite == nullptr || top_sprite->find("offset") == nullptr));
    CHECK((top_sprite == nullptr || top_sprite->find("filter") == nullptr));
}

TEST_CASE("character.sheet: the default sprite scale fits a hat") {
    Project project("export_hat_scale_project", kFiles);
    for (const int cell : {64, 128}) {
        INFO(cell);
        json::Value reply = project.ok(
            "character.sheet",
            sprites_call(kFarmerPath, R"({"animations": ["idle"], "frames": 2, "cell": )" +
                                          std::to_string(cell) + "}"));
        // The farmer's hat stands above her head, and still nothing is cut.
        CHECK(at(reply, "sprites").find("clipped") == nullptr);
        // The figure, hat and all, fills 90% of the cell from the ground line up.
        const slash::render::Image rest = sprite_cells(project, kFarmerFrames)["idle"].front();
        const auto [top, bottom] = opaque_rows(rest);
        CHECK(bottom == ground_row(cell));
        const int expected = bottom + 1 - static_cast<int>(std::lround(0.9 * cell));
        CHECK(std::abs(top - expected) <= 1);
    }
}

TEST_CASE("character.sheet: a .glb exported in a batch is of the recipe the batch regenerated") {
    Project project("export_batch_project", kFiles);
    constexpr std::string_view recipe = "characters/guy.character.json";
    constexpr std::string_view glb = "characters/guy.glb";
    json::Value green = json::Object{};
    green["name"] = "Guy";
    green["seed"] = 1;
    green["candidates"] = 2;
    green["brief"] = "a man in a green coat";
    REQUIRE(project.session->call("character.generate", green).ok);
    project.ok("character.sheet", recipe_call(recipe, R"("export": ["glb"])"));
    const std::string green_glb = bytes_at(project, glb);
    // The batch regenerates the recipe, then exports it before the new text is on disk.
    project.ok("batch", R"({"commands": [
        {"command": "character.generate", "params": {"name": "Guy", "seed": 1, "candidates": 2,
                                                     "brief": "a man in a red coat"}},
        {"command": "character.sheet", "params": {"recipe": ")" +
                            std::string(recipe) + R"(", "export": ["glb"]}}]})");
    const std::string in_batch = bytes_at(project, glb);
    // Not the green recipe's model...
    CHECK(in_batch != green_glb);
    // ...but the committed recipe's: it exports the same bytes.
    json::Value again = project.ok("character.sheet", recipe_call(recipe, R"("export": ["glb"])"));
    CHECK(bytes_at(project, glb) == in_batch);
    CHECK(at(at(again, "files").as_array()[0], "hash").as_string() ==
          slash::sha256_hex(in_batch).substr(0, 12));
}

namespace {

// A batch that generates a character, then exports its recipe with model.export.
std::string export_batch(std::string_view name, std::string_view brief, std::string_view recipe) {
    return R"({"commands": [
        {"command": "character.generate", "params": {"name": ")" +
           std::string(name) + R"(", "seed": 1, "candidates": 2, "brief": ")" + std::string(brief) +
           R"("}},
        {"command": "model.export", "params": {"path": ")" +
           std::string(recipe) + R"("}}]})";
}

// The hash model.export's reply in a batch's results lists for the file it wrote.
std::string exported_hash(const json::Value& batch) {
    const json::Value& results = at(batch, "results");
    REQUIRE(results.as_array().size() == 2);
    return at(at(results.as_array()[1], "files").as_array()[0], "hash").as_string();
}

} // namespace

TEST_CASE("model.export: a recipe generated earlier in the same batch is the one exported") {
    Project project("export_new_batch_project", kFiles);
    constexpr std::string_view recipe = "characters/new_guy.character.json";
    constexpr std::string_view glb = "characters/new_guy.glb";
    json::Value reply =
        project.ok("batch", export_batch("New Guy", "a short man in a blue coat", recipe));
    REQUIRE(exists_at(project, recipe));
    REQUIRE(exists_at(project, glb));
    const std::string in_batch = bytes_at(project, glb);
    CHECK(exported_hash(reply) == slash::sha256_hex(in_batch).substr(0, 12));
    // The export was built on a stage: the session's assets hold no character.
    CHECK(slash::json::write(project.ok("asset.list")).find(".character.json") ==
          std::string::npos);
    // The recipe on disk now exports the same bytes.
    json::Value again = project.ok("model.export", R"({"path": ")" + std::string(recipe) + R"("})");
    CHECK(bytes_at(project, glb) == in_batch);
    CHECK(at(again, "unchanged").as_bool());
}

TEST_CASE("model.export: a character regenerated in the same batch is exported as regenerated") {
    Project project("export_regenerate_batch_project", kFiles);
    constexpr std::string_view recipe = "characters/guy.character.json";
    constexpr std::string_view glb = "characters/guy.glb";
    const std::string call = R"({"path": ")" + std::string(recipe) + R"("})";
    json::Value green = json::Object{};
    green["name"] = "Guy";
    green["seed"] = 1;
    green["candidates"] = 2;
    green["brief"] = "a man in a green coat";
    REQUIRE(project.session->call("character.generate", green).ok);
    project.ok("model.export", call);
    const std::string green_glb = bytes_at(project, glb);

    // The batch regenerates the recipe, then exports it before the new text is on disk.
    json::Value reply = project.ok("batch", export_batch("Guy", "a man in a red coat", recipe));
    const std::string in_batch = bytes_at(project, glb);
    CHECK(exported_hash(reply) == slash::sha256_hex(in_batch).substr(0, 12));
    // Not the old recipe's model...
    CHECK(in_batch != green_glb);
    // ...but the committed recipe's: exported alone, it is the same bytes.
    json::Value again = project.ok("model.export", call);
    CHECK(bytes_at(project, glb) == in_batch);
    CHECK(at(at(again, "files").as_array()[0], "hash").as_string() ==
          slash::sha256_hex(in_batch).substr(0, 12));
}

TEST_CASE("character.sheet: a long name leaves room in its scene for the character's children") {
    Project project("export_long_name_project", kFiles);
    const std::string name =
        "Sir Bartholomew Aldous Fennimore Quentin Harrowgate the Third of Lowmere";
    REQUIRE(name.size() >= 70);
    json::Value params = parse(recipe_call(kFarmerPath, R"("export": ["prefabs"])"));
    params["name"] = name;
    json::Value reply = project.ok("character.sheet", slash::json::write(params));
    const std::string slugged = command::character::slug(name);
    REQUIRE(slugged.size() >= 70);
    const std::string scene_file = "characters/" + slugged + ".scene.json";
    CHECK(at(at(reply, "files").as_array()[0], "path").as_string() == scene_file);
    const json::Value scene = file_json(project, scene_file);
    // The root is the slug, cut short enough that every child's ID fits in 64 characters.
    const std::string& root = at(scene, "root").as_string();
    CHECK(root.size() <= 64 - std::string_view("_look_right").size());
    CHECK(slugged.starts_with(root));
    const json::Value& entities = at(scene, "entities");
    const std::string twists = root + "_twists";
    CHECK(entities.find(twists) != nullptr);
    const json::Value& transform = at(at(at(entities, root), "components"), "Transform3D");
    CHECK(contains(at(transform, "children"), twists));
}
