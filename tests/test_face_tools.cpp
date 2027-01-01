#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace command = slash::command;
namespace json = slash::json;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), parsed.error().message);
    return std::move(parsed).value();
}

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
                                            R"({"format": 1, "entities": {}})")
                    .ok());
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        options.face_data = "stand_in";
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

constexpr std::string_view kBase = R"({"format": 1, "name": "Base",
    "controls": {"nose.length": 0.5, "jaw.width": 0.4}})";
constexpr std::string_view kCopy = R"({"format": 1, "name": "Copy",
    "controls": {"nose.length": 0.5, "jaw.width": 0.4}})";
constexpr std::string_view kWide = R"({"format": 1, "name": "Wide",
    "controls": {"nose.length": 0.5, "jaw.width": 0.4, "face.width": 0.9, "cheeks.fullness": 0.8}})";
constexpr std::string_view kBeak = R"({"format": 1, "name": "Beak",
    "controls": {"nose.length": 1, "nose.hook": 0.9, "chin.protrusion": 0.8, "jaw.width": 0.4}})";
constexpr std::string_view kToon = R"({"format": 1, "name": "Toon", "style": "toon",
    "controls": {"eyes.size": 0.8, "chin.length": -0.9},
    "marks": [{"kind": "tattoo", "at": "cheekbone_left"}, {"kind": "scar", "at": "eye_left"}]})";
constexpr std::string_view kPreset = R"({"format": 1, "name": "Preset",
    "controls": {"brow.ridge": 0.7, "cheeks.hollow": 0.6}})";
constexpr std::string_view kHero = R"({"format": 1, "name": "Hero",
    "face": {"from": "faces/preset.face.json", "eyes": [0.2, 0.4, 0.7]}})";
constexpr std::string_view kExtra = R"({"format": 1, "name": "Extra",
    "face": {"nose": 1.1}})";
constexpr std::string_view kRules = R"({"format": 1, "entries": {
    "face_rules/cast": {"name": "Cast", "shape_difference": 0.6, "profile_difference": 2,
        "styles": ["realistic"], "marks": ["scar", "freckles"], "max_marks": 1,
        "controls": {"chin.length": [-0.5, 0.5], "nose.lenght": [0, 1]},
        "links": ["faces", "characters"]}}})";

bool has(const json::Array& errors, std::string_view file, std::string_view path,
         std::string_view words) {
    return std::ranges::any_of(errors, [&](const json::Value& error) {
        return error.find("file")->as_string() == file && error.find("path")->as_string() == path &&
               error.find("message")->as_string().find(words) != std::string::npos;
    });
}

const json::Value* pair_of(const json::Array& pairs, std::string_view a, std::string_view b) {
    for (const json::Value& pair : pairs) {
        const std::string& first = pair.find("a")->as_string();
        const std::string& second = pair.find("b")->as_string();
        if ((first == a && second == b) || (first == b && second == a)) {
            return &pair;
        }
    }
    return nullptr;
}

}

TEST_CASE("face tools: face.check measures the cast against each other and the face rules") {
    Project project("face_check_project", {{"faces/base.face.json", kBase},
                                           {"faces/copy.face.json", kCopy},
                                           {"faces/wide.face.json", kWide},
                                           {"faces/beak.face.json", kBeak},
                                           {"faces/toon.face.json", kToon},
                                           {"faces/preset.face.json", kPreset},
                                           {"characters/hero.character.json", kHero},
                                           {"characters/extra.character.json", kExtra},
                                           {"storyboard/design.json", kRules}});
    json::Value checked = project.ok("face.check", R"({"measures": true})");
    CHECK(checked["faces"].as_int() == 6);
    const json::Array& errors = checked["errors"].as_array();
    const json::Array& pairs = checked["pairs"].as_array();
    CHECK(pairs.size() == 15);
    const json::Value* same = pair_of(pairs, "faces/base.face.json", "faces/copy.face.json");
    REQUIRE(same != nullptr);
    CHECK(same->find("shape")->as_double() == 0.0);
    CHECK(same->find("profile")->as_double() == 0.0);
    CHECK(has(errors, "faces/base.face.json", "", "face is too like faces/copy.face.json"));
    const json::Value* wide = pair_of(pairs, "faces/base.face.json", "faces/wide.face.json");
    const json::Value* beak = pair_of(pairs, "faces/base.face.json", "faces/beak.face.json");
    REQUIRE(wide != nullptr);
    REQUIRE(beak != nullptr);
    CHECK(wide->find("shape")->as_double() > 0.6);
    CHECK(beak->find("shape")->as_double() > 0.6);
    CHECK(beak->find("profile")->as_double() > 2.0);
    CHECK(has(errors, "faces/base.face.json", "", "profile is too like faces/wide.face.json"));
    CHECK(wide->find("profile")->as_double() < beak->find("profile")->as_double());
    CHECK(has(errors, "faces/toon.face.json", "/style", "face_rules/cast asks realistic"));
    CHECK(has(errors, "faces/toon.face.json", "/marks/0/kind", "\"tattoo\" marks"));
    CHECK(has(errors, "faces/toon.face.json", "/marks", "2 marks"));
    CHECK(has(errors, "faces/toon.face.json", "/controls/chin.length", "-0.5 to 0.5"));
    CHECK(has(errors, "storyboard/design.json", "/entries/face_rules/cast/controls/nose.lenght",
              "did you mean \"nose.length\""));
    CHECK(pair_of(pairs, "characters/hero.character.json", "faces/base.face.json") != nullptr);
    CHECK(pair_of(pairs, "faces/preset.face.json", "faces/base.face.json") == nullptr);

    json::Value one = project.ok("face.check", R"({"paths": ["faces/toon.face.json"]})");
    for (const json::Value& error : one["errors"].as_array()) {
        CHECK(error.find("file")->as_string() == "faces/toon.face.json");
    }
    CHECK(project.call("face.check", R"({"paths": ["faces/toon.json"]})").ok == false);
    json::Value run = project.ok("test.run", "{}");
    CHECK(json::write(run).find("face is too like") != std::string::npos);
}

TEST_CASE("face tools: face.generate drafts a face from a brief, unlike the others") {
    Project project(
        "face_generate_project",
        {{"faces/base.face.json", kBase}, {"storyboard/design.json", R"({"format": 1, "entries": {
        "face_rules/cast": {"name": "Cast", "shape_difference": 0.6, "marks": ["scar"],
            "links": ["faces"]}}})"}});
    json::Value made = project.ok(
        "face.generate",
        R"({"name": "Old Brann", "brief": "A stern old soldier with a scar, freckles, a hooked nose, a strong jaw and a beard"})");
    CHECK(made["out"].as_string() == "faces/old_brann.face.json");
    CHECK(made["style"].as_string() == "realistic");
    const std::string understood = json::write(made["understood"]);
    for (const std::string_view word :
         {"stern", "old", "soldier", "scar", "hooked", "strong jaw", "beard"}) {
        CHECK_MESSAGE(understood.find(word) != std::string::npos, word);
    }
    CHECK(made.find("ignored") == nullptr);
    CHECK(made["marks_left_out"].as_int() == 1);
    CHECK(made["nearest"]["path"].as_string() == "faces/base.face.json");
    CHECK(made["nearest"]["shape"].as_double() >= 0.6);
    CHECK(made.find("warning") == nullptr);
    auto text = slash::platform::read_file(project.root + "/faces/old_brann.face.json");
    REQUIRE(text.ok());
    json::Value face = parse(text.value());
    CHECK(face["controls"]["nose.hook"].as_double() > 0.5);
    CHECK(face["controls"]["jaw.angle"].as_double() > 0.5);
    CHECK(face["skin"]["wrinkles"].as_double() > 0.5);
    CHECK(face["beard"].as_string() == "short");
    REQUIRE(face["marks"].as_array().size() == 1);
    CHECK(face["marks"].as_array()[0]["kind"].as_string() == "scar");
    json::Value checked = project.ok("face.check", R"({"paths": ["faces/old_brann.face.json"]})");
    CHECK(checked["errors"].as_array().empty());
    project.ok("undo");
    CHECK_FALSE(slash::platform::exists(project.root + "/faces/old_brann.face.json"));
    project.ok(
        "face.generate",
        R"({"name": "Old Brann", "brief": "A stern old soldier with a scar, freckles, a hooked nose, a strong jaw and a beard"})");
    auto again = slash::platform::read_file(project.root + "/faces/old_brann.face.json");
    REQUIRE(again.ok());
    CHECK(again.value() == text.value());

    json::Value toon =
        project.ok("face.generate",
                   R"({"name": "Pip", "brief": "a cheerful cartoon kid with big eyes and wings",
            "controls": {"chin.cleft": 0.5}})");
    CHECK(toon["style"].as_string() == "toon");
    CHECK(json::write(toon["ignored"]) == R"(["wings"])");
    auto pip = slash::platform::read_file(project.root + "/faces/pip.face.json");
    REQUIRE(pip.ok());
    CHECK(parse(pip.value())["controls"]["chin.cleft"].as_double() == 0.5);
    command::Reply misspelled =
        project.call("face.generate", R"({"name": "X", "controls": {"nose.lenght": 0.2}})");
    CHECK_FALSE(misspelled.ok);
    CHECK(misspelled.message.find("did you mean \"nose.length\"") != std::string::npos);
}

TEST_CASE("face tools: face.portrait draws a face in 3D and as its 2D cut-out") {
    Project project("face_portrait_project", {{"faces/beak.face.json", kBeak},
                                              {"characters/hero.character.json", kHero},
                                              {"faces/preset.face.json", kPreset}});
    const auto pixels = [&](std::string_view file) {
        auto bytes = slash::platform::read_file(project.root + "/" + std::string(file));
        REQUIRE(bytes.ok());
        auto image = slash::render::decode_image(bytes.value());
        REQUIRE(image.ok());
        return std::move(image).value();
    };
    const auto drawn = [](const slash::render::Image& image) {
        std::size_t count = 0;
        for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
            const int r = image.pixels[i];
            const int g = image.pixels[i + 1];
            const int b = image.pixels[i + 2];
            if (std::abs(r - 56) + std::abs(g - 59) + std::abs(b - 66) > 30) {
                ++count;
            }
        }
        return count;
    };
    json::Value made =
        project.ok("face.portrait", R"({"face": "faces/beak.face.json", "size": [64, 80]})");
    CHECK(made["out"].as_string() == "portraits/beak_face_json.png");
    CHECK(made["width"].as_int() == 64);
    CHECK(made["height"].as_int() == 80);
    const slash::render::Image three_quarter = pixels("portraits/beak_face_json.png");
    CHECK(three_quarter.width == 64);
    CHECK(drawn(three_quarter) > 64 * 80 / 4);
    CHECK(drawn(three_quarter) < 64 * 80 * 9 / 10);
    project.ok("face.portrait", R"({"face": "characters/hero.character.json", "out": "a.png",
        "view": "front", "size": [64, 64]})");
    project.ok("face.portrait", R"({"face": "characters/hero.character.json", "out": "b.png",
        "view": "front", "size": [64, 64],
        "expressions": {"mouthSmileLeft": 1, "mouthSmileRight": 1}})");
    CHECK(pixels("a.png").pixels != pixels("b.png").pixels);
    project.ok("face.portrait", R"({"face": "characters/hero.character.json", "out": "c.png",
        "view": "cutout", "size": [64, 64]})");
    const slash::render::Image cutout = pixels("c.png");
    CHECK(drawn(cutout) > 64 * 64 / 5);
    command::Reply wrong =
        project.call("face.portrait",
                     R"({"face": "faces/beak.face.json", "expressions": {"mouthSmilLeft": 1}})");
    CHECK_FALSE(wrong.ok);
    CHECK(wrong.message.find("did you mean \"mouthSmileLeft\"") != std::string::npos);
}

TEST_CASE("face tools: face.inspect reports standard head measures, drags, warnings and errors") {
    const auto base = slash::scene3d::stand_in_base();
    const auto rest = slash::scene3d::base_rest_positions(*base);
    const auto mean = slash::scene3d::measure_face(*base, rest);
    const auto mw_idx = slash::world::face_slider_index("mouth_width");
    const auto cp_idx = slash::world::face_slider_index("chin_projection");
    REQUIRE(mw_idx.has_value());
    REQUIRE(cp_idx.has_value());
    const double mw_sigma = base->region_sliders[*mw_idx].sigma;
    const double mw_safe = base->region_sliders[*mw_idx].safe_limit;
    const double cp_sigma = base->region_sliders[*cp_idx].sigma;
    REQUIRE(mw_sigma > 0.0);
    REQUIRE(mw_safe > 0.0);
    REQUIRE(cp_sigma > 0.0);

    const std::string std_face =
        R"({"format": 1, "head": "standard", "regions": {"mouth_width": 4}, "drags": [{"landmark": "nose_base_2", "offset_mm": [0, 0, 2]}]})";
    const std::string extreme_face =
        std::string(R"({"format": 1, "head": "standard", "regions": {"chin_projection": )") +
        std::to_string(4.0 * cp_sigma) + "}}";

    Project project(
        "face_inspect_test_project",
        {{"faces/std.face.json", std_face},
         {"faces/extreme.face.json", extreme_face},
         {"faces/proc.face.json", R"({"format": 1, "controls": {"nose.length": 0.5}})"}});

    json::Value inspected =
        project.ok("face.inspect", R"({"face": "faces/std.face.json", "landmarks": true})");
    CHECK(inspected["head"].as_string() == "standard");
    REQUIRE(inspected["measures"].find("mouth_width") != nullptr);
    json::Value& mw = inspected["measures"]["mouth_width"];
    CHECK(mw["value"].as_double() == doctest::Approx(mean[*mw_idx] + 4.0).epsilon(0.03));
    CHECK(mw["unit"].as_string() == "mm");
    CHECK(mw["range"].as_array()[0].as_double() ==
          doctest::Approx(mean[*mw_idx] - (3.0 * mw_sigma)));
    CHECK(mw["range"].as_array()[1].as_double() ==
          doctest::Approx(mean[*mw_idx] + (3.0 * mw_sigma)));
    CHECK(mw["safe_range"].as_array()[0].as_double() == doctest::Approx(mean[*mw_idx] - mw_safe));
    CHECK(mw["safe_range"].as_array()[1].as_double() == doctest::Approx(mean[*mw_idx] + mw_safe));
    REQUIRE(inspected["drags"].as_array().size() == 1);
    CHECK(inspected["drags"].as_array()[0]["remaining_mm"].as_double() < 0.1);
    CHECK(inspected["out_of_space_mm"].as_double() == doctest::Approx(0.0));
    REQUIRE(inspected.find("landmarks") != nullptr);
    CHECK(inspected["landmarks"].as_object().size() == 76);

    command::Reply bad_slider = project.call(
        "face.inspect", R"({"face": "faces/std.face.json", "sliders": ["nose_lenght"]})");
    CHECK_FALSE(bad_slider.ok);
    CHECK(bad_slider.message.find("nose_length") != std::string::npos);
    REQUIRE(bad_slider.data.find("path") != nullptr);
    CHECK(bad_slider.data["path"].as_string() == "/sliders/0");

    json::Value warned = project.ok("face.inspect", R"({"face": "faces/extreme.face.json"})");
    REQUIRE_FALSE(warned["warnings"].as_array().empty());
    CHECK(warned["warnings"].as_array()[0]["pointer"].as_string() == "/regions/chin_projection");

    json::Value proc = project.ok("face.inspect", R"({"face": "faces/proc.face.json"})");
    CHECK(proc["head"].as_string() == "procedural");
    CHECK(proc["controls"]["nose.length"].as_double() == doctest::Approx(0.5));
}

TEST_CASE(
    "face tools: face.portrait resolves inherited standard heads and character standard faces") {
    Project project(
        "face_portrait_inherited_std_project",
        {{"faces/std_parent.face.json", R"({"format": 1, "head": "standard"})"},
         {"faces/std_child.face.json",
          R"({"format": 1, "extends": "faces/std_parent.face.json", "regions": {"mouth_width": 4}})"},
         {"characters/std_hero.character.json",
          R"({"format": 1, "name": "StdHero", "face": {"from": "faces/std_parent.face.json", "regions": {"mouth_width": 2}}})"}});

    auto read_img = [&](std::string_view rel) {
        auto bytes = slash::platform::read_file(project.root + "/" + std::string(rel));
        REQUIRE(bytes.ok());
        auto img = slash::render::decode_image(bytes.value());
        REQUIRE(img.ok());
        return std::move(img).value();
    };
    auto drawn_count = [](const slash::render::Image& img) {
        int count = 0;
        for (std::size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
            if (img.pixels[i] != img.pixels[0] || img.pixels[i + 1] != img.pixels[1] ||
                img.pixels[i + 2] != img.pixels[2]) {
                ++count;
            }
        }
        return count;
    };

    json::Value child_p = project.ok(
        "face.portrait",
        R"({"face": "faces/std_child.face.json", "out": "child.png", "size": [64, 64]})");
    CHECK(child_p["head"].as_string() == "standard");
    CHECK(drawn_count(read_img("child.png")) > 64 * 64 / 6);

    json::Value char_p = project.ok(
        "face.portrait",
        R"({"face": "characters/std_hero.character.json", "out": "char.png", "size": [64, 64]})");
    CHECK(char_p["head"].as_string() == "standard");
    CHECK(drawn_count(read_img("char.png")) > 64 * 64 / 6);
}

TEST_CASE(
    "face tools: Task 4.2 standard face.check, face.generate, portrait center and 2D cutout") {
    slash::scene3d::install_standard_head_source();
    const auto base = slash::scene3d::stand_in_base();
    const auto mw_idx = world::face_slider_index("mouth_width");
    const auto dh_idx = world::face_slider_index("dorsum_hump");
    REQUIRE(mw_idx.has_value());
    REQUIRE(dh_idx.has_value());
    const double mw_sigma = base->region_sliders[*mw_idx].sigma;
    const double dh_sigma = base->region_sliders[*dh_idx].sigma;
    REQUIRE(mw_sigma > 0.0);
    REQUIRE(dh_sigma > 0.0);

    {
        const std::string close_b =
            std::string(R"({"format": 1, "head": "standard", "regions": {"mouth_width": )") +
            std::to_string(0.2 * mw_sigma) + "}}";
        Project close_proj("face_check_std_close",
                           {{"faces/a.face.json", R"({"format": 1, "head": "standard"})"},
                            {"faces/b.face.json", close_b}});
        json::Value checked = close_proj.ok("face.check", R"({"measures": true})");
        CHECK_FALSE(checked["errors"].as_array().empty());
    }

    {
        const std::string far_b =
            std::string(R"({"format": 1, "head": "standard", "regions": {"mouth_width": )") +
            std::to_string(2.0 * mw_sigma) + "}}";
        Project far_proj("face_check_std_far",
                         {{"faces/a.face.json", R"({"format": 1, "head": "standard"})"},
                          {"faces/b.face.json", far_b}});
        json::Value checked = far_proj.ok("face.check", R"({"measures": true})");
        CHECK(checked["errors"].as_array().empty());
    }

    {
        Project gen_proj("face_gen_std_hooked", {{"faces/.keep", ""}});
        json::Value generated = gen_proj.ok(
            "face.generate",
            R"({"name": "Hooked", "head": "standard", "brief": "a hooked nose and full lips", "seed": 4})");
        CHECK(generated["head"].as_string() == "standard");
        auto text = slash::platform::read_file(gen_proj.root + "/" + generated["out"].as_string());
        REQUIRE(text.ok());
        json::Value doc = parse(text.value());
        CHECK(doc["head"].as_string() == "standard");
        REQUIRE(doc.find("regions") != nullptr);
        REQUIRE(doc["regions"].find("dorsum_hump") != nullptr);
        CHECK(doc["regions"]["dorsum_hump"].as_double() > dh_sigma);
        if (const auto ulf = world::face_slider_index("upper_lip_fullness");
            ulf && base->region_sliders[*ulf].sigma > 0.0) {
            REQUIRE(doc["regions"].find("upper_lip_fullness") != nullptr);
            CHECK(doc["regions"]["upper_lip_fullness"].as_double() > 0.0);
        }
        if (const auto llf = world::face_slider_index("lower_lip_fullness");
            llf && base->region_sliders[*llf].sigma > 0.0) {
            REQUIRE(doc["regions"].find("lower_lip_fullness") != nullptr);
            CHECK(doc["regions"]["lower_lip_fullness"].as_double() > 0.0);
        }

        json::Value portrait = gen_proj.ok(
            "face.portrait", std::string(R"({"face": ")") + generated["out"].as_string() +
                                 R"(", "out": "portraits/hooked.png", "size": [64, 64]})");
        CHECK(portrait["head"].as_string() == "standard");
        auto png = slash::platform::read_file(gen_proj.root + "/portraits/hooked.png");
        REQUIRE(png.ok());
        auto img = slash::render::decode_image(png.value());
        REQUIRE(img.ok());
        const std::size_t cx = static_cast<std::size_t>(img.value().width / 2);
        const std::size_t cy = static_cast<std::size_t>(img.value().height / 2);
        const std::size_t off = ((cy * static_cast<std::size_t>(img.value().width)) + cx) * 4U;
        CHECK(img.value().pixels[off + 3U] == 255U);
    }

    {
        slash::scene3d::set_face_base_source(
            [base]() -> slash::Result<std::shared_ptr<const slash::scene3d::FaceBase>> {
                return base;
            });
        struct Reset {
            ~Reset() { slash::scene3d::set_face_base_source({}); }
        } reset;
        auto doc =
            json::parse(R"({"format": 1, "name": "CutoutHero", "face": {"head": "standard"}})");
        REQUIRE(doc.ok());
        auto recipe = world::parse_character(doc.value(), {});
        REQUIRE(recipe.ok());
        const auto bones = world::character_cutout(recipe.value());
        const world::CutoutBone* head = nullptr;
        for (const world::CutoutBone& b : bones) {
            if (b.name == "head") {
                head = &b;
                break;
            }
        }
        REQUIRE(head != nullptr);
        REQUIRE(head->shapes.size() >= 2);
        const auto& skull = head->shapes[1].points;
        REQUIRE(skull.size() >= 10);
        slash::Vec2 frontmost = skull[0];
        float min_y = skull[0].y;
        float max_y = skull[0].y;
        for (const slash::Vec2& p : skull) {
            if (p.x > frontmost.x) {
                frontmost = p;
            }
            min_y = std::min(min_y, static_cast<float>(p.y));
            max_y = std::max(max_y, static_cast<float>(p.y));
        }
        const float rel_y =
            (static_cast<float>(frontmost.y) - min_y) / std::max(max_y - min_y, 1e-4F);
        CHECK(rel_y > 0.15F);
        CHECK(rel_y < 0.70F);
    }

    {
        slash::scene3d::set_face_base_source(
            [base]() -> slash::Result<std::shared_ptr<const slash::scene3d::FaceBase>> {
                return base;
            });
        struct Reset {
            ~Reset() { slash::scene3d::set_face_base_source({}); }
        } reset;
        Project char_check_proj(
            "char_check_std_proj",
            {{"characters/a.character.json",
              R"({"format": 1, "name": "A", "body": {"height": 1.65, "build": 0.3}, "clothing": [{"kind": "coat", "color": [0.7, 0.15, 0.15]}], "face": {"head": "standard"}})"},
             {"characters/b.character.json",
              R"({"format": 1, "name": "B", "body": {"height": 1.95, "build": 0.85}, "clothing": [{"kind": "robe", "color": [0.15, 0.25, 0.7]}], "face": {"head": "standard", "regions": {"mouth_width": 4}}})"}});
        json::Value ok_check = char_check_proj.ok("character.check", R"({"measures": true})");
        CHECK(ok_check["errors"].as_array().empty());
        REQUIRE(ok_check["pairs"].as_array().size() == 1);
        CHECK(ok_check["pairs"].as_array()[0]["silhouette"].as_double() > 0.05);
    }

    {
        Project bad_sculpt(
            "face_check_bad_sculpt_proj",
            {{"faces/broken.face.json",
              R"({"format": 1, "head": "standard", "sculpt": "faces/does_not_exist.glb"})"}});
        json::Value checked = bad_sculpt.ok("face.check", R"({})");
        REQUIRE_FALSE(checked["errors"].as_array().empty());
        CHECK(checked["errors"].as_array()[0]["file"].as_string() == "faces/broken.face.json");
    }
}

TEST_CASE("face.fit writes six files, meets accuracy, supports undo and dry_run, and validates "
          "landmarks") {
    const auto base = slash::scene3d::stand_in_base();
    const auto& lm_names = slash::world::standard_landmark_names();

    slash::scene3d::StandInScanOptions opts1;
    opts1.weights = {1.2F, -0.8F, 0.6F, 0.0F, 1.5F, -0.4F};
    opts1.rotation_radians = {static_cast<slash::real_t>(0.12), static_cast<slash::real_t>(-0.08),
                              static_cast<slash::real_t>(0.04)};
    opts1.translation_mm = {static_cast<slash::real_t>(2.0), static_cast<slash::real_t>(-1.5),
                            static_cast<slash::real_t>(3.0)};
    opts1.scale = 1.03F;
    opts1.noise_mm = 0.03F;
    opts1.keep_triangles = 0.9F;
    opts1.seed = 11;
    const slash::scene3d::StandInScan scan1 = slash::scene3d::stand_in_scan(opts1);
    const slash::scene3d::ModelReader no_files =
        [](std::string_view /*p*/) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "none");
    };
    auto glb1 = slash::scene3d::write_glb(scan1.scan, "scans/ada.glb", no_files);
    REQUIRE(glb1.ok());

    slash::scene3d::StandInScanOptions opts2;
    opts2.weights = {-0.7F, 1.1F, -0.3F, 0.5F, -0.6F, 0.9F};
    opts2.noise_mm = 0.03F;
    opts2.keep_triangles = 0.9F;
    opts2.seed = 19;
    const slash::scene3d::StandInScan scan2 = slash::scene3d::stand_in_scan(opts2);
    auto glb2 = slash::scene3d::write_glb(scan2.scan, "scans/ada2.glb", no_files);
    REQUIRE(glb2.ok());

    Project project("face_fit_proj",
                    {{"scans/ada.glb", glb1.value()}, {"scans/ada2.glb", glb2.value()}});

    json::Value lm1 = json::Object{};
    for (const std::size_t idx : {std::size_t{8}, std::size_t{30}, std::size_t{36}, std::size_t{45},
                                  std::size_t{48}, std::size_t{54}}) {
        const slash::Vec3 p = scan1.landmark_points[idx];
        lm1[std::string(lm_names[idx])] = json::Array{
            static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
    }

    {
        json::Value bad_params = json::Object{};
        bad_params["scan"] = "scans/ada.glb";
        bad_params["name"] = "BadLm";
        bad_params["size"] = 64;
        bad_params["landmarks"] = json::Object{{"nose_tipp", json::Array{0.0, 0.0, 0.1}}};
        command::Reply bad = project.call("face.fit", json::write(bad_params));
        CHECK_FALSE(bad.ok);
        CHECK(bad.message.find("nose_") != std::string::npos);
    }

    {
        json::Value dry_params = json::Object{};
        dry_params["scan"] = "scans/ada.glb";
        dry_params["name"] = "DryRun";
        dry_params["size"] = 64;
        dry_params["delight"] = false;
        dry_params["landmarks"] = lm1;
        dry_params["dry_run"] = true;
        json::Value dry = project.ok("face.fit", json::write(dry_params));
        CHECK(dry["dry_run"].as_bool());
        const json::Value& dry_files = dry["result"]["files"];
        CHECK(dry_files.as_array().size() == 6U);
        for (const json::Value& f : dry_files.as_array()) {
            REQUIRE(f.is_object());
            CHECK(f.find("bytes")->as_int() > 0);
            CHECK(f.find("hash")->as_string().size() == 12U);
            CHECK_FALSE(std::filesystem::exists(std::filesystem::path(project.root) /
                                                f.find("path")->as_string()));
        }
    }

    json::Value fit_params = json::Object{};
    fit_params["scan"] = "scans/ada.glb";
    fit_params["name"] = "Ada";
    fit_params["size"] = 128;
    fit_params["delight"] = false;
    fit_params["landmarks"] = lm1;
    json::Value fitted = project.ok("face.fit", json::write(fit_params));
    CHECK(fitted["face"].as_string() == "faces/ada.face.json");
    REQUIRE(fitted["files"].as_array().size() == 6U);
    for (const json::Value& f : fitted["files"].as_array()) {
        REQUIRE(f.is_object());
        const std::string& rel = f.find("path")->as_string();
        CHECK(f.find("bytes")->as_int() > 0);
        CHECK(f.find("hash")->as_string().size() == 12U);
        CHECK(std::filesystem::exists(std::filesystem::path(project.root) / rel));
    }
    const json::Value& rep = fitted["report"];
    CHECK(rep.find("mean_mm")->as_double() < 0.15);
    CHECK(rep.find("within_1mm")->as_double() > 0.99);

    json::Value inspected = project.ok("face.inspect", R"({"face": "faces/ada.face.json"})");
    const json::Value& id_obj = inspected["identity"];
    for (std::size_t m = 0; m < opts1.weights.size(); ++m) {
        const std::string& mname = base->identity[m].name;
        const json::Value* entry = id_obj.find(mname);
        const double got = entry != nullptr ? entry->as_double() : 0.0;
        CHECK(std::abs(got - static_cast<double>(opts1.weights[m])) < 0.05);
    }

    const std::filesystem::path root_path(project.root);
    auto first_face = slash::platform::read_file((root_path / "faces/ada.face.json").string());
    auto first_sculpt = slash::platform::read_file((root_path / "faces/ada.sculpt.glb").string());
    REQUIRE(first_face.ok());
    REQUIRE(first_sculpt.ok());

    json::Value fit2_params = json::Object{};
    fit2_params["scan"] = "scans/ada2.glb";
    fit2_params["name"] = "Ada";
    fit2_params["size"] = 128;
    fit2_params["delight"] = false;
    json::Value fitted2 = project.ok("face.fit", json::write(fit2_params));
    CHECK(fitted2["face"].as_string() == "faces/ada.face.json");
    auto second_face = slash::platform::read_file((root_path / "faces/ada.face.json").string());
    REQUIRE(second_face.ok());
    CHECK(second_face.value() != first_face.value());

    (void)project.ok("undo", "{}");
    auto restored_face = slash::platform::read_file((root_path / "faces/ada.face.json").string());
    auto restored_sculpt =
        slash::platform::read_file((root_path / "faces/ada.sculpt.glb").string());
    REQUIRE(restored_face.ok());
    REQUIRE(restored_sculpt.ok());
    CHECK(restored_face.value() == first_face.value());
    CHECK(restored_sculpt.value() == first_sculpt.value());

    {
        slash::render::Image albedo_img;
        albedo_img.width = 32;
        albedo_img.height = 32;
        albedo_img.srgb = true;
        albedo_img.pixels.resize(32U * 32U * 4U);
        slash::render::Image nrm_img;
        nrm_img.width = 32;
        nrm_img.height = 32;
        nrm_img.pixels.resize(32U * 32U * 4U);
        slash::render::Gray16 disp_img;
        disp_img.width = 32;
        disp_img.height = 32;
        disp_img.values.resize(32U * 32U, 32768U);
        for (std::uint32_t y = 0; y < 32U; ++y) {
            for (std::uint32_t x = 0; x < 32U; ++x) {
                const std::size_t off = ((y * 32U) + x) * 4U;
                const auto shade = static_cast<std::uint8_t>(120U + (x * 3U));
                albedo_img.pixels[off + 0] = shade;
                albedo_img.pixels[off + 1] = static_cast<std::uint8_t>(shade * 8U / 10U);
                albedo_img.pixels[off + 2] = static_cast<std::uint8_t>(shade * 7U / 10U);
                albedo_img.pixels[off + 3] = 255U;
                nrm_img.pixels[off + 0] = 128U;
                nrm_img.pixels[off + 1] = 128U;
                nrm_img.pixels[off + 2] = 255U;
                nrm_img.pixels[off + 3] = 255U;
            }
        }
        auto a_png = slash::render::encode_png(albedo_img);
        auto n_png = slash::render::encode_png(nrm_img);
        auto d_png = slash::render::encode_gray16_png(disp_img);
        REQUIRE(a_png.ok());
        REQUIRE(n_png.ok());
        REQUIRE(d_png.ok());
        REQUIRE(
            slash::platform::write_file((root_path / "scans/a.png").string(), a_png.value()).ok());
        REQUIRE(
            slash::platform::write_file((root_path / "scans/n.png").string(), n_png.value()).ok());
        REQUIRE(
            slash::platform::write_file((root_path / "scans/d.png").string(), d_png.value()).ok());

        json::Value map_params = json::Object{};
        map_params["scan"] = "scans/ada.glb";
        map_params["name"] = "AdaMapped";
        map_params["size"] = 64;
        map_params["delight"] = true;
        map_params["landmarks"] = lm1;
        map_params["maps"] = json::Object{
            {"albedo", "scans/a.png"},
            {"normal", "scans/n.png"},
            {"displacement", "scans/d.png"},
            {"displacement_scale_mm", "from_normal_map"},
        };
        json::Value mapped = project.ok("face.fit", json::write(map_params));
        REQUIRE(mapped["files"].as_array().size() == 6U);
        auto baked_disp =
            slash::platform::read_file((root_path / "faces/adamapped.displacement.png").string());
        REQUIRE(baked_disp.ok());
        auto g16 = slash::render::decode_gray16(baked_disp.value());
        REQUIRE_MESSAGE(g16.ok(), g16.error().message);
        CHECK(g16.value().width == 64U);
    }
}

TEST_CASE("face.learn builds a learned shape space, rejects <3 or procedural faces, and supports "
          "inspect/undo") {
    const auto base = slash::scene3d::stand_in_base();
    REQUIRE(base->identity.size() >= 3U);

    std::map<std::string, std::string> owned_files;
    std::map<std::string, std::string_view> init_files;
    json::Array face_list;
    for (int i = 0; i < 12; ++i) {
        const double w0 = (static_cast<double>((i % 4) - 1) * 0.7) + 0.1;
        const double w1 = (static_cast<double>(((i / 2) % 3) - 1) * 0.6) - 0.1;
        const double w2 = (static_cast<double>((i % 3) - 1) * 0.5) + 0.05;
        json::Value fdoc = json::Object{};
        fdoc["format"] = 1;
        fdoc["head"] = "standard";
        fdoc["identity"] = json::Object{
            {base->identity[0].name, w0},
            {base->identity[1].name, w1},
            {base->identity[2].name, w2},
        };
        const std::string path = "faces/cast_" + std::to_string(i) + ".face.json";
        owned_files[path] = json::write(fdoc, json::Style::Pretty) + "\n";
        face_list.emplace_back(path);
    }
    owned_files["faces/proc.face.json"] = R"({"format": 1, "head": "procedural"})";
    for (const auto& [k, v] : owned_files) {
        init_files.emplace(k, v);
    }

    Project project("face_learn_proj", init_files);

    {
        json::Value few = json::Object{};
        few["faces"] = json::Array{"faces/cast_0.face.json", "faces/cast_1.face.json"};
        few["name"] = "TooFew";
        const command::Reply r = project.call("face.learn", json::write(few));
        CHECK_FALSE(r.ok);
        CHECK(r.data.find("path")->as_string() == "/faces");
    }

    {
        json::Value with_proc = json::Object{};
        with_proc["faces"] =
            json::Array{"faces/cast_0.face.json", "faces/proc.face.json", "faces/cast_2.face.json"};
        with_proc["name"] = "BadProc";
        const command::Reply r = project.call("face.learn", json::write(with_proc));
        CHECK_FALSE(r.ok);
        CHECK(r.data.find("path")->as_string() == "/faces/1");
    }

    {
        json::Value identical = json::Object{};
        identical["faces"] = json::Array{"faces/cast_0.face.json", "faces/cast_0.face.json",
                                         "faces/cast_0.face.json"};
        identical["name"] = "Identical";
        const command::Reply r = project.call("face.learn", json::write(identical));
        CHECK_FALSE(r.ok);
        CHECK(r.data.find("path")->as_string() == "/faces");
    }

    json::Value learn_params = json::Object{};
    learn_params["faces"] = face_list;
    learn_params["name"] = "CastSpace";

    {
        json::Value dry_params = learn_params;
        dry_params["dry_run"] = true;
        const json::Value dry = project.ok("face.learn", json::write(dry_params));
        CHECK(dry.find("dry_run")->as_bool());
        CHECK(dry.find("result")->find("modes")->as_int() == 3);
        CHECK_FALSE(std::filesystem::exists(project.root + "/faces/castspace.shapes.json"));
        CHECK_FALSE(std::filesystem::exists(project.root + "/faces/castspace.shapes.glb"));
    }

    json::Value learned = project.ok("face.learn", json::write(learn_params));
    CHECK(learned["shapes"].as_string() == "faces/castspace.shapes.json");
    CHECK(learned["modes"].as_int() == 3);
    REQUIRE(learned["files"].as_array().size() == 2U);
    CHECK(learned["files"].as_array()[0].find("path")->as_string() ==
          "faces/castspace.shapes.json");
    CHECK(learned["files"].as_array()[1].find("path")->as_string() == "faces/castspace.shapes.glb");
    for (const json::Value& f : learned["files"].as_array()) {
        REQUIRE(f.is_object());
        const std::string rel = f.find("path")->as_string();
        const auto disk = slash::platform::read_file(project.root + "/" + rel);
        REQUIRE_MESSAGE(disk.ok(), disk.error().message);
        CHECK(f.find("bytes")->as_int() == static_cast<std::int64_t>(disk.value().size()));
        CHECK(f.find("hash")->as_string() == slash::sha256_hex(disk.value()).substr(0, 12));
    }
    double var_sum = 0.0;
    for (const json::Value& v : learned["variance"].as_array()) {
        var_sum += v.as_double();
    }
    CHECK(var_sum >= 0.995);

    const std::string learned_face_path = project.root + "/faces/using_learned.face.json";
    REQUIRE(
        slash::platform::write_file(
            learned_face_path,
            R"({"format": 1, "head": "standard", "shape_space": "faces/castspace.shapes.json", "identity": {"mode_01": 1.0}})")
            .ok());
    json::Value inspected =
        project.ok("face.inspect", R"({"face": "faces/using_learned.face.json"})");
    CHECK(inspected["head"].as_string() == "standard");
    REQUIRE(inspected["identity"].find("mode_01") != nullptr);
    CHECK(inspected["identity"]["mode_01"].as_double() == doctest::Approx(1.0));

    (void)project.ok("undo", "{}");
    CHECK_FALSE(std::filesystem::exists(project.root + "/faces/castspace.shapes.json"));
    CHECK_FALSE(std::filesystem::exists(project.root + "/faces/castspace.shapes.glb"));
}
