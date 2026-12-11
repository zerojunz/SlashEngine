// Aseprite files (slash/canvas/aseprite.hpp): files written here by the format's specification,
// read as layers, frames, tags and slices, drawn as sheets and slices, played as animations by
// Flipbook2D, reloaded when they change, and described by aseprite.info.

#include "slash/asset/assets.hpp"
#include "slash/canvas/aseprite.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace json = slash::json;
namespace platform = slash::platform;
namespace render = slash::render;
namespace world = slash::world;

namespace {

using Rgba = std::array<std::uint8_t, 4>;

// Little-endian bytes, as Aseprite writes them.
struct Bytes {
    std::string out;
    template <typename T>
    void put(T value, int size) {
        const auto bits = static_cast<std::uint64_t>(value);
        for (int i = 0; i < size; ++i) {
            out += static_cast<char>((bits >> (8 * i)) & 0xFFU);
        }
    }
    template <typename T>
    void byte(T value) {
        put(value, 1);
    }
    template <typename T>
    void word(T value) {
        put(value, 2);
    }
    template <typename T>
    void dword(T value) {
        put(value, 4);
    }
    void zeros(int count) { out.append(static_cast<std::size_t>(count), '\0'); }
    void string(std::string_view text) {
        word(text.size());
        out += text;
    }
};

// A zlib stream of the bytes in stored (uncompressed) blocks.
std::string zlib_stored(std::string_view data) {
    Bytes z;
    z.byte(0x78);
    z.byte(0x01);
    std::size_t at = 0;
    do {
        const std::size_t size = std::min<std::size_t>(data.size() - at, 65535);
        z.byte(at + size == data.size() ? 1 : 0);
        z.word(size);
        z.word(~size & 0xFFFFU);
        z.out += data.substr(at, size);
        at += size;
    } while (at < data.size());
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const char c : data) {
        a = (a + static_cast<unsigned char>(c)) % 65521;
        b = (b + a) % 65521;
    }
    const std::uint32_t adler = (b << 16U) | a;
    for (int i = 3; i >= 0; --i) {
        z.byte((adler >> (8 * i)) & 0xFFU);
    }
    return z.out;
}

struct Chunk {
    std::uint16_t type = 0;
    std::string data;
};

Chunk layer_chunk(std::string_view name, bool visible, int level, bool group = false,
                  int opacity = 255) {
    Bytes b;
    b.word(visible ? 1 : 0);
    b.word(group ? 1 : 0);
    b.word(level);
    b.zeros(4);
    b.word(0); // normal
    b.byte(opacity);
    b.zeros(3);
    b.string(name);
    return {0x2004, b.out};
}

// A cel of one color, w x h at x, y: raw, or compressed.
Chunk cel_chunk(int layer, int x, int y, int w, int h, Rgba color, bool compressed = false,
                int opacity = 255) {
    std::string pixels;
    for (int i = 0; i < w * h; ++i) {
        pixels.append(reinterpret_cast<const char*>(color.data()), 4);
    }
    Bytes b;
    b.word(layer);
    b.word(static_cast<std::uint16_t>(x));
    b.word(static_cast<std::uint16_t>(y));
    b.byte(opacity);
    b.word(compressed ? 2 : 0);
    b.word(0);
    b.zeros(5);
    b.word(w);
    b.word(h);
    b.out += compressed ? zlib_stored(pixels) : pixels;
    return {0x2005, b.out};
}

Chunk linked_cel(int layer, int frame) {
    Bytes b;
    b.word(layer);
    b.word(0);
    b.word(0);
    b.byte(255);
    b.word(1);
    b.word(0);
    b.zeros(5);
    b.word(frame);
    return {0x2005, b.out};
}

struct Tag {
    std::string name;
    int from;
    int to;
    int direction;
    int repeat;
};

Chunk tags_chunk(const std::vector<Tag>& tags) {
    Bytes b;
    b.word(tags.size());
    b.zeros(8);
    for (const Tag& tag : tags) {
        b.word(tag.from);
        b.word(tag.to);
        b.byte(tag.direction);
        b.word(tag.repeat);
        b.zeros(6 + 3 + 1);
        b.string(tag.name);
    }
    return {0x2018, b.out};
}

Chunk slice_chunk(std::string_view name, int x, int y, int w, int h) {
    Bytes b;
    b.dword(1);
    b.dword(1 | 2); // nine-patch and pivot
    b.dword(0);
    b.string(name);
    b.dword(0);
    b.dword(static_cast<std::uint32_t>(x));
    b.dword(static_cast<std::uint32_t>(y));
    b.dword(w);
    b.dword(h);
    b.dword(1);
    b.dword(1);
    b.dword(w - 2);
    b.dword(h - 2);
    b.dword(w / 2);
    b.dword(h);
    return {0x2022, b.out};
}

Chunk palette_chunk(const std::vector<Rgba>& colors) {
    Bytes b;
    b.dword(colors.size());
    b.dword(0);
    b.dword(colors.size() - 1);
    b.zeros(8);
    for (const Rgba& color : colors) {
        b.word(0);
        for (const std::uint8_t c : color) {
            b.byte(c);
        }
    }
    return {0x2019, b.out};
}

struct Frame {
    int duration_ms = 100;
    std::vector<Chunk> chunks;
};

std::string ase_file(int width, int height, int depth, const std::vector<Frame>& frames,
                     int transparent = 0) {
    Bytes body;
    for (const Frame& frame : frames) {
        Bytes chunks;
        for (const Chunk& chunk : frame.chunks) {
            chunks.dword(chunk.data.size() + 6);
            chunks.word(chunk.type);
            chunks.out += chunk.data;
        }
        body.dword(chunks.out.size() + 16);
        body.word(0xF1FA);
        body.word(frame.chunks.size());
        body.word(frame.duration_ms);
        body.zeros(2);
        body.dword(frame.chunks.size());
        body.out += chunks.out;
    }
    Bytes head;
    head.dword(body.out.size() + 128);
    head.word(0xA5E0);
    head.word(frames.size());
    head.word(width);
    head.word(height);
    head.word(depth);
    head.dword(1); // layer opacity is valid
    head.word(100);
    head.zeros(8);
    head.byte(transparent);
    head.zeros(3);
    head.word(0);
    head.byte(1);
    head.byte(1);
    head.zeros(2 + 2 + 2 + 2 + 84);
    REQUIRE(head.out.size() == 128);
    return head.out + body.out;
}

constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kGreen{0, 255, 0, 255};
constexpr Rgba kBlue{0, 0, 255, 255};
constexpr Rgba kClear{0, 0, 0, 0};

// A 4x4 hero of three frames (100, 100 and 200 ms): a "Body" layer, a hidden "Hat" and an "FX"
// group holding "Glow". Frame 0's body is red, frame 1's green (compressed), frame 2 links frame
// 0's; Glow puts a half-transparent blue pixel at (3, 3) in frame 0. Tags "walk" (0 to 1) and
// "bounce" (0 to 2, ping-pong, played twice); a slice "Sword" at (1, 1), 2x2.
std::string hero(Rgba body0 = kRed) {
    Frame first;
    first.chunks = {layer_chunk("Body", true, 0),
                    layer_chunk("Hat", false, 0),
                    layer_chunk("FX", true, 0, true),
                    layer_chunk("Glow", true, 1, false, 128),
                    cel_chunk(0, 0, 0, 4, 4, body0),
                    cel_chunk(1, 0, 0, 4, 1, kBlue),
                    cel_chunk(3, 3, 3, 1, 1, kBlue),
                    tags_chunk({{"walk", 0, 1, 0, 0}, {"bounce", 0, 2, 2, 2}}),
                    slice_chunk("Sword", 1, 1, 2, 2)};
    Frame second;
    second.chunks = {cel_chunk(0, 0, 0, 4, 4, kGreen, true)};
    Frame third;
    third.duration_ms = 200;
    third.chunks = {linked_cel(0, 0)};
    return ase_file(4, 4, 32, {first, second, third});
}

Rgba pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = ((static_cast<std::size_t>(y) * image.width) + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

// Files in memory; writing one again gives it a new stamp.
struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> edits;

    void write(const std::string& path, std::string text) {
        files[path] = std::move(text);
        ++edits[path];
    }

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = edits.find(path)->second,
                                        .size = it->second.size()};
            },
        };
    }
};

} // namespace

TEST_CASE("An Aseprite file's layers, frames, tags and slices are read") {
    auto file = canvas::parse_aseprite(hero());
    REQUIRE_MESSAGE(file.ok(), (file.ok() ? std::string() : file.error().message));
    const canvas::AsepriteFile& ase = file.value();
    CHECK(ase.width == 4);
    CHECK(ase.height == 4);
    REQUIRE(ase.frames.size() == 3);
    CHECK(ase.frames[2].duration_ms == 200);
    REQUIRE(ase.layers.size() == 4);
    CHECK(ase.layers[1].name == "Hat");
    CHECK_FALSE(ase.layers[1].visible);
    CHECK(ase.layers[2].group);
    CHECK(ase.layers[3].parent == 2);
    CHECK(ase.layers[3].opacity == 128);
    REQUIRE(ase.tags.size() == 2);
    CHECK(ase.tags[1].direction == "pingpong");
    CHECK(ase.tags[1].repeat == 2);
    REQUIRE(ase.slices.size() == 1);
    CHECK(ase.slices[0].keys[0].has_center);
    CHECK(ase.slices[0].keys[0].pivot_x == 1);

    // Visible layers drawn over each other: the hidden hat leaves no blue on the top row, and
    // the half-transparent glow mixes into the red.
    auto layers = canvas::aseprite_layers(ase, "");
    const render::Image first = canvas::aseprite_frame(ase, 0, layers.value());
    CHECK(pixel(first, 0, 0) == kRed);
    const Rgba glowing = pixel(first, 3, 3);
    CHECK(glowing[0] > 100);
    CHECK(glowing[2] > 100);
    CHECK(glowing[3] == 255);
    // The compressed cel, and the linked one.
    CHECK(pixel(canvas::aseprite_frame(ase, 1, layers.value()), 0, 0) == kGreen);
    CHECK(pixel(canvas::aseprite_frame(ase, 2, layers.value()), 0, 0) == kRed);

    CHECK_FALSE(canvas::parse_aseprite("not an aseprite file at all").ok());
    CHECK_FALSE(canvas::parse_aseprite(hero().substr(0, 200)).ok());
}

TEST_CASE("An Aseprite file is a sheet, a layer's sheet, a slice and animations") {
    const canvas::AsepriteFile ase = canvas::parse_aseprite(hero()).value();
    // Three frames make a 2x2 sheet.
    auto sheet = canvas::aseprite_texture(ase, "");
    REQUIRE(sheet.ok());
    CHECK(sheet.value().width == 8);
    CHECK(sheet.value().height == 8);
    CHECK(pixel(sheet.value(), 0, 0) == kRed);
    CHECK(pixel(sheet.value(), 4, 0) == kGreen);
    CHECK(pixel(sheet.value(), 0, 4) == kRed);
    CHECK(pixel(sheet.value(), 4, 4) == kClear); // no fourth frame

    // One layer: the hidden hat, asked for by name; a group's layers.
    auto hat = canvas::aseprite_texture(ase, "Hat");
    REQUIRE(hat.ok());
    CHECK(pixel(hat.value(), 0, 0) == kBlue);
    CHECK(pixel(hat.value(), 0, 1) == kClear);
    auto fx = canvas::aseprite_texture(ase, "FX");
    REQUIRE(fx.ok());
    CHECK(pixel(fx.value(), 0, 0) == kClear);
    CHECK(pixel(fx.value(), 3, 3)[3] == 128);
    auto missing = canvas::aseprite_texture(ase, "Cape");
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().message.find("Body, Hat, FX, Glow") != std::string::npos);

    auto sword = canvas::aseprite_texture(ase, "slice/Sword");
    REQUIRE(sword.ok());
    CHECK(sword.value().width == 2);
    CHECK(sword.value().height == 2);
    CHECK(pixel(sword.value(), 0, 0) == kRed);
    CHECK_FALSE(canvas::aseprite_texture(ase, "slice/Shield").ok());

    // Animations: each tag, and "default" with every frame, at the common duration's rate.
    auto frames = canvas::aseprite_animations(ase, "", "hero.aseprite");
    REQUIRE(frames.ok());
    const auto& animations = frames.value().animations;
    REQUIRE(animations.size() == 3);
    const canvas::Animation& all = animations.at("default");
    CHECK(all.fps == doctest::Approx(10.0));
    REQUIRE(all.frames.size() == 3);
    CHECK(all.frames[2].duration == doctest::Approx(2.0));
    CHECK(all.frames[2].texture == "hero.aseprite");
    CHECK(all.frames[2].hframes == 2);
    CHECK(all.frames[2].vframes == 2);
    CHECK(all.frames[2].frame == 2);
    CHECK(animations.at("walk").loop);
    // Ping-pong 0 1 2 1, twice, then stop.
    const canvas::Animation& bounce = animations.at("bounce");
    CHECK_FALSE(bounce.loop);
    std::vector<int> order;
    for (const canvas::SpriteFrame& frame : bounce.frames) {
        order.push_back(frame.frame);
    }
    CHECK(order == std::vector<int>{0, 1, 2, 1, 0, 1, 2, 1});
    CHECK_FALSE(canvas::aseprite_animations(ase, "slice/Sword", "x").ok());
}

TEST_CASE("An indexed Aseprite file uses its palette, with its transparent color") {
    Frame frame;
    Bytes cel;
    cel.word(0);
    cel.word(0);
    cel.word(0);
    cel.byte(255);
    cel.word(0);
    cel.word(0);
    cel.zeros(5);
    cel.word(2);
    cel.word(1);
    cel.byte(1); // red
    cel.byte(0); // the transparent index
    frame.chunks = {layer_chunk("Ink", true, 0), {0x2005, cel.out}, palette_chunk({kBlue, kRed})};
    auto file = canvas::parse_aseprite(ase_file(2, 1, 8, {frame}, 0));
    REQUIRE_MESSAGE(file.ok(), (file.ok() ? std::string() : file.error().message));
    const render::Image image =
        canvas::aseprite_frame(file.value(), 0, canvas::aseprite_layers(file.value(), "").value());
    CHECK(pixel(image, 0, 0) == kRed);
    CHECK(pixel(image, 1, 0) == kClear);
}

TEST_CASE("Flipbook2D plays an Aseprite file's tags with each frame's duration, and reloads it") {
    MemoryFiles files;
    files.write("hero.aseprite", hero());
    asset::Assets assets(files.source());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);
    canvas::install(world, assets);

    // The same file as a texture and as animations.
    auto texture = assets.load<render::Image>("hero.aseprite::Body");
    REQUIRE_MESSAGE(texture.ok(), (texture.ok() ? std::string() : texture.error().message));
    CHECK(texture.value()->width == 8);
    REQUIRE(assets.load<canvas::SpriteFrames>("hero.aseprite").ok());

    const entt::entity hero_entity = world.create("hero").value();
    auto& flipbook = world.ecs().emplace<world::Flipbook2D>(hero_entity);
    flipbook.sprite_frames = "hero.aseprite";
    // At 10 frames a second, ticks of 0.1 s: frames 0 and 1 a tick each, frame 2 two ticks.
    std::vector<int> shown;
    for (int i = 0; i < 6; ++i) {
        world.step(0.1);
        shown.push_back(world.ecs().get<world::Sprite2D>(hero_entity).frame);
    }
    CHECK(shown == std::vector<int>{1, 2, 2, 0, 1, 2});
    CHECK(world.ecs().get<world::Sprite2D>(hero_entity).texture == "hero.aseprite");
    CHECK(world.ecs().get<world::Sprite2D>(hero_entity).columns == 2);

    // A save in Aseprite reloads the sheet.
    files.write("hero.aseprite", hero(kBlue));
    assets.poll();
    CHECK(pixel(*texture.value(), 0, 0) == kBlue);
}

TEST_CASE(".frames.json durations hold frames longer") {
    auto parsed = json::parse(R"({"format": 1, "animations": {"blink": {
        "texture": "eyes.png", "hframes": 3, "fps": 10, "durations": [4, 1, 1]}}})");
    REQUIRE(parsed.ok());
    CHECK(canvas::validate_sprite_frames(parsed.value()).empty());
    auto frames = canvas::parse_sprite_frames(parsed.value());
    REQUIRE(frames.ok());
    CHECK(frames.value().animations.at("blink").frames[0].duration == doctest::Approx(4.0));
    auto wrong = json::parse(R"({"format": 1, "animations": {"blink": {
        "texture": "eyes.png", "hframes": 3, "durations": [4, 1]}}})");
    REQUIRE(wrong.ok());
    const auto errors = canvas::validate_sprite_frames(wrong.value());
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].path == "/animations/blink/durations");
}

TEST_CASE("aseprite.info describes a file and the paths that name its parts") {
    const std::string root = "aseprite_info";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root + "/art").ok());
    REQUIRE(platform::write_file(root + "/art/hero.aseprite", hero()).ok());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    slash::command::Registry commands;
    slash::command::register_builtin_commands(commands);
    slash::command::Session session(components, commands, {.project_root = root});
    auto parsed = json::parse(R"({"path": "art/hero.aseprite"})");
    const slash::command::Reply reply = session.call("aseprite.info", parsed.value());
    REQUIRE_MESSAGE(reply.ok, json::write(reply.value));
    const json::Value& out = reply.value;
    CHECK(out.find("frames")->as_int() == 3);
    CHECK(*out.find("durations_ms") == json::parse("[100, 100, 200]").value());
    CHECK(*out.find("sheet") == json::parse("[2, 2]").value());
    CHECK(*out.find("animations") == json::parse(R"(["default", "walk", "bounce"])").value());
    CHECK(out.find("textures")->as_array().back().as_string() == "art/hero.aseprite::slice/Sword");
    CHECK(out.find("layers")->as_array()[3].find("parent")->as_string() == "FX");
    CHECK(*out.find("slices")->as_array()[0].find("center") == json::parse("[1, 1, 0, 0]").value());
    CHECK_FALSE(
        session.call("aseprite.info", json::parse(R"({"path": "art/hero.png"})").value()).ok);
}

TEST_CASE("Aseprite tags that would play millions of frames are refused") {
    Frame first;
    first.chunks = {layer_chunk("Body", true, 0), cel_chunk(0, 0, 0, 2, 2, kRed),
                    tags_chunk({{"a", 0, 2, 0, 65535},
                                {"b", 0, 2, 0, 65535},
                                {"c", 0, 2, 0, 65535},
                                {"d", 0, 2, 0, 65535},
                                {"e", 0, 2, 0, 65535},
                                {"f", 0, 2, 0, 65535}})};
    Frame second;
    Frame third;
    const canvas::AsepriteFile ase =
        canvas::parse_aseprite(ase_file(2, 2, 32, {first, second, third})).value();
    REQUIRE(ase.tags.size() == 6);
    auto frames = canvas::aseprite_animations(ase, "", "x");
    REQUIRE_FALSE(frames.ok());
    CHECK(frames.error().message.find("plays too many frames") != std::string::npos);
}

TEST_CASE("An Aseprite slice wider than the canvas is clamped to it") {
    Frame first;
    first.chunks = {layer_chunk("Body", true, 0), cel_chunk(0, 0, 0, 4, 4, kRed),
                    slice_chunk("Big", 1, 1, 0x7FFFFFFF, 2)};
    const canvas::AsepriteFile ase = canvas::parse_aseprite(ase_file(4, 4, 32, {first})).value();
    auto big = canvas::aseprite_texture(ase, "slice/Big");
    REQUIRE(big.ok());
    CHECK(big.value().width == 3);
    CHECK(big.value().height == 2);
}
