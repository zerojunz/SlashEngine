// Characters: .character.json recipes, their measures, the rigged models and 2D cut-outs they
// build, and character.generate, character.check and character.place.
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/humanoid.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace command = slash::command;
namespace json = slash::json;
namespace scene3d = slash::scene3d;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), text);
    return std::move(parsed).value();
}

// A knight in armor with a cape and a sword, a farmer in a dress, and the farmer's twin, who
// changes only her name.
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
constexpr std::string_view kTwin = R"({"format": 1, "extends": "farmer.character.json",
    "name": "Twin"})";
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

world::CharacterRecipe recipe_of(std::string_view text) {
    auto recipe = world::parse_character(parse(text), nullptr);
    REQUIRE_MESSAGE(recipe.ok(), recipe.error().message);
    return std::move(recipe).value();
}

scene3d::ModelReader files_reader(const std::map<std::string, std::string_view>& files) {
    return [files](std::string_view path) -> slash::Result<std::string> {
        const auto found = files.find(std::string(path));
        if (found == files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return std::string(found->second);
    };
}

// The model's height and width at rest.
std::pair<float, float> extent(const scene3d::Model& model) {
    float low = 1e9F;
    float high = -1e9F;
    float left = 1e9F;
    float right = -1e9F;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            for (const auto& vertex : surface.vertices) {
                low = std::min(low, vertex.position[1]);
                high = std::max(high, vertex.position[1]);
                left = std::min(left, vertex.position[0]);
                right = std::max(right, vertex.position[0]);
            }
        }
    }
    return {high - low, right - left};
}

} // namespace

TEST_CASE("character: recipes are checked: one garment a place, one cloth, one prop a point") {
    const auto errors = [](std::string_view text) {
        return world::validate_character(parse(text));
    };
    CHECK(errors(kKnight).empty());
    std::vector<json::ValidationError> found = errors(R"({"format": 1, "clothing": [
        {"kind": "jacket"}, {"kind": "coat"}]})");
    REQUIRE(found.size() == 1);
    CHECK(found[0].path == "/clothing/1/kind");
    found = errors(R"({"format": 1, "clothing": [{"kind": "shirt", "cloth": true}]})");
    REQUIRE(found.size() == 1);
    CHECK(found[0].path == "/clothing/0/cloth");
    found = errors(R"({"format": 1, "clothing": [{"kind": "skirt", "cloth": true},
        {"kind": "cape", "cloth": true}]})");
    REQUIRE(found.size() == 1);
    CHECK(found[0].path == "/clothing/1/cloth");
    found = errors(R"({"format": 1, "props": [{"model": "a.glb", "point": "back"},
        {"model": "b.glb", "point": "back"}]})");
    REQUIRE(found.size() == 1);
    CHECK(found[0].path == "/props/1/point");
    CHECK_FALSE(errors(R"({"format": 1, "body": {"height": 9}})").empty());
}

TEST_CASE("character: a recipe extends another as a merge patch") {
    const std::map<std::string, std::string_view> files{{"farmer.character.json", kFarmer}};
    auto twin = world::parse_character(parse(kTwin), files_reader(files));
    REQUIRE(twin.ok());
    CHECK(twin.value().name == "Twin");
    CHECK(twin.value().body.height == doctest::Approx(1.6));
    CHECK(twin.value().hair.style == "ponytail");
    REQUIRE(twin.value().clothing.size() == 3);
    CHECK(twin.value().clothing[0].kind == "dress");
    // A file that extends itself is refused.
    const std::map<std::string, std::string_view> loop{
        {"a.character.json", R"({"format": 1, "extends": "a.character.json"})"}};
    CHECK_FALSE(world::parse_character(parse(R"({"format": 1, "extends": "a.character.json"})"),
                                       files_reader(loop))
                    .ok());
}

TEST_CASE("character: measures put the head's top at the recipe's height") {
    const world::CharacterRecipe knight = recipe_of(kKnight);
    const world::CharacterMeasures m = world::character_measures(knight);
    CHECK(m.top == doctest::Approx(1.9));
    CHECK(m.ankle < m.knee);
    CHECK(m.knee < m.hip);
    CHECK(m.hip < m.waist);
    CHECK(m.waist < m.chest);
    CHECK(m.chest < m.shoulder);
    CHECK(m.shoulder < m.head_base);
    CHECK(m.head_base + m.head_height == doctest::Approx(m.top));
    // Each garment stands further out than the one under it.
    CHECK(world::garment_offset(knight, 3) > world::garment_offset(knight, 0));
}

TEST_CASE("character: a recipe builds a rigged humanoid with its points, layers and props") {
    auto model = scene3d::build_character(recipe_of(kKnight), files_reader(kFiles));
    REQUIRE_MESSAGE(model.ok(), model.error().message);
    const scene3d::Model& knight = model.value();
    // The humanoid bones, skinned, then the points under their bones.
    REQUIRE(knight.skins.size() == 1);
    CHECK(knight.skins[0].joints.size() == 64);
    const auto node = [&](std::string_view name) {
        return std::ranges::find_if(knight.nodes, [&](const auto& n) { return n.name == name; });
    };
    for (const std::string_view name :
         {"Hips", "Head", "LeftHand", "RightFoot", "right_hand", "back", "head_top"}) {
        CHECK_MESSAGE(node(name) != knight.nodes.end(), name);
    }
    CHECK(knight.nodes.at(static_cast<std::size_t>(node("right_hand")->parent)).name ==
          "RightHand");
    // Materials by what they draw: the cape free to hang, the props' own.
    std::vector<std::string> materials;
    for (const scene3d::ModelMaterial& material : knight.materials) {
        materials.push_back(material.name);
    }
    for (const std::string_view name :
         {"skin", "face", "eyes", "hair", "shirt", "armor", "cape", "steel"}) {
        CHECK_MESSAGE(std::ranges::find(materials, name) != materials.end(), name);
    }
    const auto armor = std::ranges::find(materials, "armor") - materials.begin();
    CHECK(knight.materials.at(static_cast<std::size_t>(armor)).standard.metallic == 1.0F);
    // Every vertex has its joints' weights.
    for (const scene3d::ModelSurface& surface : knight.meshes.at(0).surfaces) {
        REQUIRE(surface.weights.size() == surface.vertices.size());
    }
    // As tall as the recipe says, give or take the hair; a sword hangs from the hand.
    const auto [height, width] = extent(knight);
    CHECK(height > 1.85F);
    CHECK(height < 2.0F);
    CHECK(width > 0.5F);
    // The same recipe builds the same model.
    auto again = scene3d::build_character(recipe_of(kKnight), files_reader(kFiles));
    REQUIRE(again.ok());
    const auto& first = knight.meshes.at(0).surfaces.at(0).vertices;
    const auto& second = again.value().meshes.at(0).surfaces.at(0).vertices;
    REQUIRE(first.size() == second.size());
    CHECK(std::memcmp(first.data(), second.data(), first.size() * sizeof(first[0])) == 0);
    // A prop that can't be read says so.
    auto no_sword = scene3d::build_character(recipe_of(kKnight), files_reader({}));
    REQUIRE_FALSE(no_sword.ok());
    CHECK(no_sword.error().message.find("sword.model.json") != std::string::npos);
}

namespace {

float distance(slash::Vec3 a, slash::Vec3 b) {
    const slash::Vec3 d = a - b;
    return static_cast<float>(std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)));
}

// Where a model's node is in its space, posed by an animation of its own (or at rest) at a time.
std::vector<world::Affine3D> posed_at(const scene3d::Model& model, std::string_view animation,
                                      double time) {
    std::vector<scene3d::NodePose> pose = scene3d::rest_pose(model);
    for (const scene3d::ModelAnimation& clip : model.animations) {
        if (clip.name == animation) {
            scene3d::blend_animation(model, model, clip, time, 1.0F, {}, pose);
        }
    }
    return scene3d::node_globals(model, pose);
}

std::vector<world::Affine3D> posed(const scene3d::Model& model, std::string_view animation) {
    return posed_at(model, animation, 0.0);
}

// The middle of the vertices of a material's surface, skinned by globals.
slash::Vec3 middle_of(const scene3d::Model& model, std::string_view material,
                      const std::vector<world::Affine3D>& globals) {
    const auto joints = scene3d::joint_transforms(model.skins.at(0), globals);
    for (const scene3d::ModelSurface& surface : model.meshes.at(0).surfaces) {
        if (model.materials.at(static_cast<std::size_t>(surface.material)).name != material) {
            continue;
        }
        std::vector<slash::render::Vertex3D> moved;
        scene3d::skin_vertices(surface, joints, moved);
        slash::Vec3 sum;
        for (const auto& vertex : moved) {
            sum = sum + slash::Vec3{vertex.position[0], vertex.position[1], vertex.position[2]};
        }
        return sum * (1.0F / static_cast<float>(moved.size()));
    }
    return {};
}

} // namespace

TEST_CASE("character: the rig has fingers, eyes, a jaw and twist bones, turned") {
    auto model = scene3d::build_character(recipe_of(kKnight), files_reader(kFiles));
    REQUIRE(model.ok());
    const scene3d::Model& knight = model.value();
    const auto index = [&](std::string_view name) {
        const int found = scene3d::find_node(knight, name);
        REQUIRE_MESSAGE(found >= 0, name);
        return static_cast<std::size_t>(found);
    };
    // Every bone of the humanoid profile, in its order, then the twist bones.
    const auto profile = scene3d::humanoid_profile();
    for (std::size_t i = 0; i < profile.size(); ++i) {
        CHECK(knight.nodes.at(i).name == profile[i].name);
    }
    for (const std::string_view name :
         {"LeftUpperArmTwist", "LeftLowerArmTwist", "RightUpperLegTwist", "RightLowerLegTwist"}) {
        const int parent = knight.nodes.at(index(name)).parent;
        REQUIRE(parent >= 0);
        CHECK(knight.nodes.at(static_cast<std::size_t>(parent)).name ==
              std::string(name.substr(0, name.size() - 5)));
    }
    // Each bone's y points down its limb, as the profile's do.
    const std::vector<world::Affine3D> rest = posed(knight, "");
    for (const auto& [bone, next] : std::vector<std::pair<std::string_view, std::string_view>>{
             {"LeftUpperArm", "LeftLowerArm"},
             {"RightLowerArm", "RightHand"},
             {"LeftIndexProximal", "LeftIndexIntermediate"},
             {"RightThumbMetacarpal", "RightThumbProximal"},
             {"LeftUpperLeg", "LeftLowerLeg"}}) {
        const slash::Vec3 way = rest[index(next)].origin - rest[index(bone)].origin;
        const slash::Vec3 y = rest[index(bone)].y;
        const float cosine =
            static_cast<float>((way.x * y.x) + (way.y * y.y) + (way.z * y.z)) / distance(way, {});
        CHECK_MESSAGE(cosine > 0.999F, bone);
    }
    // The skin at rest is the mesh, and it bends smoothly: some corners follow several joints.
    const auto joints = scene3d::joint_transforms(knight.skins.at(0), rest);
    bool blended = false;
    for (const scene3d::ModelSurface& surface : knight.meshes.at(0).surfaces) {
        std::vector<slash::render::Vertex3D> moved;
        scene3d::skin_vertices(surface, joints, moved);
        for (std::size_t v = 0; v < moved.size(); ++v) {
            for (std::size_t c = 0; c < 3; ++c) {
                REQUIRE(std::abs(moved[v].position.at(c) - surface.vertices[v].position.at(c)) <
                        0.0001F);
            }
            float sum = 0.0F;
            for (const float weight : surface.weights[v].weights) {
                sum += weight;
            }
            REQUIRE(sum == doctest::Approx(1.0F));
            blended = blended || surface.weights[v].weights[1] > 0.0F;
        }
    }
    CHECK(blended);
    // A fist closes the fingers onto the palm; the thumb tucks in.
    const std::vector<world::Affine3D> fist = posed(knight, "fist_left");
    const auto reach = [&](const std::vector<world::Affine3D>& globals, std::string_view tip) {
        return distance(globals[index(tip)].origin, globals[index("LeftHand")].origin);
    };
    CHECK(reach(fist, "LeftMiddleDistal") < reach(rest, "LeftMiddleDistal") * 0.75F);
    CHECK(reach(fist, "LeftThumbDistal") < reach(rest, "LeftThumbDistal"));
    // Pointing keeps the index straight while the rest close.
    const std::vector<world::Affine3D> point = posed(knight, "point_left");
    CHECK(reach(point, "LeftIndexDistal") == doctest::Approx(reach(rest, "LeftIndexDistal")));
    CHECK(reach(point, "LeftRingDistal") < reach(rest, "LeftRingDistal") * 0.75F);
    // The right hand's poses leave the left alone.
    const std::vector<world::Affine3D> right = posed(knight, "fist_right");
    CHECK(reach(right, "LeftMiddleDistal") == doctest::Approx(reach(rest, "LeftMiddleDistal")));
    // Opening the jaw drops the lower teeth and leaves the upper ones.
    const std::vector<world::Affine3D> open = posed(knight, "jaw_open");
    CHECK(middle_of(knight, "tongue", open).y < middle_of(knight, "tongue", rest).y - 0.01F);
    CHECK(rest[index("Jaw")].origin.y == doctest::Approx(open[index("Jaw")].origin.y));
    // The bone mapper finds every bone by its name, the twist bones aside.
    const scene3d::BoneMap map = scene3d::auto_map_bones(knight);
    for (const std::string_view name :
         {"Hips", "LeftUpperArm", "LeftLowerArm", "LeftHand", "RightUpperLeg", "RightLowerLeg",
          "Jaw", "LeftEye", "LeftIndexProximal", "RightThumbDistal"}) {
        const auto found = map.find(name);
        REQUIRE_MESSAGE(found != map.end(), name);
        CHECK(found->second == name);
    }
}

TEST_CASE("character: every model walks and idles in loops of nine keys") {
    const world::CharacterRecipe recipe = recipe_of(kKnight);
    auto model = scene3d::build_character(recipe, files_reader(kFiles));
    REQUIRE(model.ok());
    const scene3d::Model& knight = model.value();
    const auto index = [&](std::string_view name) {
        const int found = scene3d::find_node(knight, name);
        REQUIRE_MESSAGE(found >= 0, name);
        return static_cast<std::size_t>(found);
    };
    const auto find = [&](std::string_view name) -> const scene3d::ModelAnimation& {
        for (const scene3d::ModelAnimation& clip : knight.animations) {
            if (clip.name == name) {
                return clip;
            }
        }
        FAIL(name);
        return knight.animations.front();
    };
    const scene3d::ModelAnimation& idle = find("idle");
    const scene3d::ModelAnimation& walk = find("walk");
    CHECK(idle.loop);
    CHECK(walk.loop);
    CHECK(idle.length == doctest::Approx(2.0));
    CHECK(walk.length == doctest::Approx(1.0));
    // Eight evenly spaced keys and the end, which equals the start, so the cycle joins.
    for (const scene3d::ModelAnimation* clip : {&idle, &walk}) {
        CHECK_FALSE(clip->tracks.empty());
        for (const scene3d::NodeTrack& track : clip->tracks) {
            REQUIRE(track.times.size() == 9);
            REQUIRE(track.values.size() == 9);
            for (std::size_t k = 0; k < 9; ++k) {
                CHECK(track.times[k] == doctest::Approx(static_cast<float>(clip->length) *
                                                        static_cast<float>(k) / 8.0F));
            }
            CHECK(track.values.front() == track.values.back());
        }
    }
    // The model faces +z: its toes and eyes are ahead of its heel and head.
    const std::vector<world::Affine3D> rest = posed(knight, "");
    CHECK(rest[index("LeftToes")].origin.z > rest[index("LeftFoot")].origin.z);
    CHECK(rest[index("LeftEye")].origin.z > rest[index("Head")].origin.z);
    // At 0.25 s the left leg is forward and the right back; half a cycle later they trade, each
    // mirrored in x. Compared as the thigh's and shin's directions: the legs rest mirrored, so
    // their raw rotations differ.
    const auto limb = [&](const std::vector<world::Affine3D>& globals, std::string_view from,
                          std::string_view to) {
        return globals[index(to)].origin - globals[index(from)].origin;
    };
    const auto first = posed_at(knight, "walk", 0.25);
    const auto second = posed_at(knight, "walk", 0.75);
    const slash::Vec3 left_thigh = limb(first, "LeftUpperLeg", "LeftLowerLeg");
    const slash::Vec3 right_thigh = limb(second, "RightUpperLeg", "RightLowerLeg");
    CHECK(left_thigh.x == doctest::Approx(-right_thigh.x).epsilon(1e-5));
    CHECK(left_thigh.y == doctest::Approx(right_thigh.y).epsilon(1e-5));
    CHECK(left_thigh.z == doctest::Approx(right_thigh.z).epsilon(1e-5));
    const slash::Vec3 left_shin = limb(first, "LeftLowerLeg", "LeftFoot");
    const slash::Vec3 right_shin = limb(second, "RightLowerLeg", "RightFoot");
    CHECK(left_shin.x == doctest::Approx(-right_shin.x).epsilon(1e-5));
    CHECK(left_shin.z == doctest::Approx(right_shin.z).epsilon(1e-5));
    // The left foot is ahead of the right at 0.25 s and behind it at 0.75 s.
    CHECK(first[index("LeftFoot")].origin.z > first[index("RightFoot")].origin.z + 0.2F);
    CHECK(second[index("LeftFoot")].origin.z < second[index("RightFoot")].origin.z - 0.2F);
    // The legs swing 25 degrees.
    const float thigh = distance(limb(rest, "LeftUpperLeg", "LeftLowerLeg"), {});
    CHECK(std::abs(left_thigh.z) ==
          doctest::Approx(thigh * std::sin(25.0F * 0.0174532925F)).epsilon(0.01));
    // A knee bends back only while its leg swings forward: at 0.25 s the left leg is farthest
    // forward and its shin goes on along the thigh, and passing under the body (0 s) it is bent,
    // its foot behind the straight right leg's.
    CHECK(left_shin.z / distance(left_shin, {}) ==
          doctest::Approx(left_thigh.z / distance(left_thigh, {})).epsilon(1e-4));
    const auto passing = posed_at(knight, "walk", 0.0);
    CHECK(passing[index("LeftFoot")].origin.z < passing[index("RightFoot")].origin.z - 0.1F);
    // The arms swing against the legs, and hang near the body.
    CHECK(first[index("LeftHand")].origin.z < first[index("RightHand")].origin.z - 0.2F);
    CHECK(first[index("LeftHand")].origin.x < rest[index("LeftHand")].origin.x);
    // The hips bob twice a cycle by 2% of the height: highest passing, lowest at each contact.
    const float height = world::character_measures(recipe).top;
    const float up = passing[index("Hips")].origin.y;
    CHECK(up == doctest::Approx(rest[index("Hips")].origin.y));
    CHECK(first[index("Hips")].origin.y == doctest::Approx(up - (0.02F * height)));
    CHECK(second[index("Hips")].origin.y == doctest::Approx(up - (0.02F * height)));
    CHECK(posed_at(knight, "walk", 0.5)[index("Hips")].origin.y == doctest::Approx(up));
    // Breathing: the chest leans back and forth by 2 degrees, the hands stay at the sides.
    const auto in = posed_at(knight, "idle", 0.5);
    const auto out = posed_at(knight, "idle", 1.5);
    const float chest_travel = std::abs(in[index("Head")].origin.z - out[index("Head")].origin.z);
    CHECK(chest_travel > 0.01F);
    CHECK(chest_travel < 0.12F);
    CHECK(in[index("LeftHand")].origin.x < rest[index("LeftHand")].origin.x);
    CHECK(in[index("LeftHand")].origin.y ==
          doctest::Approx(rest[index("LeftHand")].origin.y).epsilon(0.05));
}

TEST_CASE("character: a groom grows on a scalp of its own, and loads as any model") {
    constexpr std::string_view kGroomed = R"({"format": 1, "hair": {"groom": "long.groom.json"}})";
    auto model = scene3d::load_model(kGroomed, "groomed.character.json", files_reader({}));
    REQUIRE_MESSAGE(model.ok(), model.error().message);
    const auto has = [&](std::string_view name) {
        return std::ranges::any_of(model.value().materials,
                                   [&](const auto& m) { return m.name == name; });
    };
    CHECK(has("scalp"));
    CHECK_FALSE(has("hair"));
    CHECK(scene3d::is_model_path("a/b.character.json"));
    // check_model reports a recipe's problems at their pointers.
    const auto problems =
        scene3d::check_model(R"({"format": 1, "props": [{"model": "gone.glb", "point": "back"}]})",
                             "a.character.json", files_reader({}));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].path == "/props/0/model");
}

TEST_CASE("character: outlines tell builds apart, and colors are measured in Oklab") {
    const auto reader = files_reader(kFiles);
    auto knight = scene3d::build_character(recipe_of(kKnight), reader);
    auto farmer = scene3d::build_character(recipe_of(kFarmer), reader);
    REQUIRE(knight.ok());
    REQUIRE(farmer.ok());
    const scene3d::Silhouette a = scene3d::silhouette(knight.value(), false);
    const scene3d::Silhouette b = scene3d::silhouette(farmer.value(), false);
    CHECK(scene3d::silhouette_difference(a, a) == 0.0F);
    CHECK(scene3d::silhouette_difference(a, b) > 0.2F);
    std::size_t covered = 0;
    for (const auto cell : a.cells) {
        covered += cell;
    }
    CHECK(covered > 200);
    CHECK(world::color_difference({1, 0, 0, 1}, {1, 0, 0, 1}) == 0.0F);
    CHECK(world::color_difference({0, 0, 0, 1}, {1, 1, 1, 1}) ==
          doctest::Approx(100.0F).epsilon(0.01));
    CHECK(world::color_difference({0.5F, 0.5F, 0.5F, 1}, {0.51F, 0.5F, 0.5F, 1}) < 2.0F);
}

TEST_CASE("character: the cycles' angles are pinned to their numbers") {
    const world::CharacterRecipe recipe = recipe_of(kKnight);
    auto model = scene3d::build_character(recipe, files_reader(kFiles));
    REQUIRE(model.ok());
    const scene3d::Model& knight = model.value();
    const auto index = [&](std::string_view name) {
        const int found = scene3d::find_node(knight, name);
        REQUIRE_MESSAGE(found >= 0, name);
        return static_cast<std::size_t>(found);
    };
    const auto limb = [&](const std::vector<world::Affine3D>& globals, std::string_view from,
                          std::string_view to) {
        return globals[index(to)].origin - globals[index(from)].origin;
    };
    const auto degrees_between = [](slash::Vec3 a, slash::Vec3 b) {
        const float dot = (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
        const float c = dot / (distance(a, {}) * distance(b, {}));
        return std::acos(std::clamp(c, -1.0F, 1.0F)) * 57.2957795F;
    };
    const slash::Vec3 down{0.0F, -1.0F, 0.0F};
    const std::vector<world::Affine3D> rest = posed(knight, "");
    // The arms rest 12 degrees out from straight down; in idle they hang 6 degrees out where
    // their sway is zero (0 s), and in the walk they do too.
    CHECK(degrees_between(limb(rest, "LeftUpperArm", "LeftLowerArm"), down) ==
          doctest::Approx(12.0F).epsilon(0.002));
    CHECK(degrees_between(limb(posed_at(knight, "idle", 0.0), "LeftUpperArm", "LeftLowerArm"),
                          down) == doctest::Approx(6.0F).epsilon(0.002));
    CHECK(degrees_between(limb(posed_at(knight, "walk", 0.0), "RightUpperArm", "RightLowerArm"),
                          down) == doctest::Approx(6.0F).epsilon(0.002));
    // The shin is bent 40 degrees from the thigh at the knee's most bent key (0 s, the left leg
    // passing under the body), and straight when its leg is farthest forward.
    const auto bent = posed_at(knight, "walk", 0.0);
    CHECK(degrees_between(limb(bent, "LeftUpperLeg", "LeftLowerLeg"),
                          limb(bent, "LeftLowerLeg", "LeftFoot")) ==
          doctest::Approx(40.0F).epsilon(0.002));
    const auto forward = posed_at(knight, "walk", 0.25);
    CHECK(degrees_between(limb(forward, "LeftUpperLeg", "LeftLowerLeg"),
                          limb(forward, "LeftLowerLeg", "LeftFoot")) < 0.1F);
    // The arms swing 20 degrees to either side of hanging 6 degrees out, against their legs.
    const float cos_out = std::cos(6.0F * 0.0174532925F);
    const slash::Vec3 left_arm = limb(forward, "LeftUpperArm", "LeftLowerArm");
    const slash::Vec3 right_arm = limb(forward, "RightUpperArm", "RightLowerArm");
    CHECK(left_arm.z / distance(left_arm, {}) ==
          doctest::Approx(-cos_out * std::sin(20.0F * 0.0174532925F)).epsilon(0.002));
    CHECK(right_arm.z / distance(right_arm, {}) ==
          doctest::Approx(cos_out * std::sin(20.0F * 0.0174532925F)).epsilon(0.002));
    // The spine and the chest each turn 2 degrees each way in idle: the spine's direction to
    // the chest differs by 4 degrees between the two peaks (0.5 s and 1.5 s), and the chest's
    // to the upper chest, which both turn, by 8.
    const auto in = posed_at(knight, "idle", 0.5);
    const auto out = posed_at(knight, "idle", 1.5);
    CHECK(degrees_between(limb(in, "Spine", "Chest"), limb(out, "Spine", "Chest")) ==
          doctest::Approx(4.0F).epsilon(0.002));
    CHECK(degrees_between(limb(in, "Chest", "UpperChest"), limb(out, "Chest", "UpperChest")) ==
          doctest::Approx(8.0F).epsilon(0.002));
}

namespace {

const world::CutoutPose* pose_named(const std::vector<world::CutoutPose>& poses,
                                    std::string_view bone) {
    for (const world::CutoutPose& pose : poses) {
        if (pose.bone == bone) {
            return &pose;
        }
    }
    FAIL(bone);
    return nullptr;
}

} // namespace

TEST_CASE("character: the cut-out walks and idles as the model does") {
    const world::CharacterRecipe recipe = recipe_of(kKnight);
    const float height = world::character_measures(recipe).top;
    const auto rotation = [&](std::string_view clip, float time, std::string_view bone) {
        return pose_named(world::cutout_cycle(recipe, clip, time), bone)->rotation;
    };
    CHECK(world::cutout_cycle(recipe, "run", 0.0F).empty());
    CHECK(world::cutout_cycle(recipe, "", 0.0F).empty());
    // Every pose names a bone of the cut-out, and the cycles pose the same ones.
    const std::vector<world::CutoutBone> bones = world::character_cutout(recipe);
    for (const std::string_view clip : {"idle", "walk"}) {
        const std::vector<world::CutoutPose> poses = world::cutout_cycle(recipe, clip, 0.3F);
        CHECK(poses.size() == 10);
        for (const world::CutoutPose& pose : poses) {
            CHECK(std::ranges::any_of(bones, [&](const auto& b) { return b.name == pose.bone; }));
        }
    }
    // The walk's upper legs trade places between its two contacts (0.25 s and 0.75 s), 25
    // degrees forward and back; the near leg is the model's right one, so the far leg leads.
    const float quarter = 25.0F * 0.0174532925F;
    CHECK(rotation("walk", 0.25F, "upper_leg_back") == doctest::Approx(quarter).epsilon(1e-5));
    CHECK(rotation("walk", 0.25F, "upper_leg_front") == doctest::Approx(-quarter).epsilon(1e-5));
    CHECK(rotation("walk", 0.75F, "upper_leg_back") ==
          doctest::Approx(rotation("walk", 0.25F, "upper_leg_front")).epsilon(1e-5));
    CHECK(rotation("walk", 0.75F, "upper_leg_front") ==
          doctest::Approx(rotation("walk", 0.25F, "upper_leg_back")).epsilon(1e-5));
    // Knees bend back (negative, 40 degrees) while their leg swings forward; arms swing against
    // the legs on their side; the lower arms hang.
    CHECK(rotation("walk", 0.0F, "lower_leg_back") ==
          doctest::Approx(-40.0F * 0.0174532925F).epsilon(1e-5));
    CHECK(rotation("walk", 0.0F, "lower_leg_front") == 0.0F);
    CHECK(rotation("walk", 0.25F, "upper_arm_back") ==
          doctest::Approx(-20.0F * 0.0174532925F).epsilon(1e-5));
    CHECK(rotation("walk", 0.25F, "upper_arm_front") ==
          doctest::Approx(20.0F * 0.0174532925F).epsilon(1e-5));
    CHECK(rotation("walk", 0.25F, "lower_arm_back") == 0.0F);
    // The pelvis sinks 2% of the height at each contact and is up at the passes, in meters.
    const world::CutoutPose contact =
        *pose_named(world::cutout_cycle(recipe, "walk", 0.25F), "pelvis");
    CHECK(contact.offset.x == 0.0F);
    CHECK(contact.offset.y == doctest::Approx(-0.02F * height).epsilon(1e-5));
    const world::CutoutPose passing =
        *pose_named(world::cutout_cycle(recipe, "walk", 0.5F), "pelvis");
    CHECK(passing.offset.y == doctest::Approx(0.0F).epsilon(1e-5));
    // Time wraps by the clip's length: the walk's is 1 s, idle's 2 s.
    CHECK(rotation("walk", 1.25F, "upper_leg_back") ==
          doctest::Approx(rotation("walk", 0.25F, "upper_leg_back")).epsilon(1e-5));
    CHECK(rotation("walk", -0.75F, "upper_leg_back") ==
          doctest::Approx(rotation("walk", 0.25F, "upper_leg_back")).epsilon(1e-5));
    CHECK(rotation("idle", 2.0F, "chest") == doctest::Approx(rotation("idle", 0.0F, "chest")));
    // Between keys the angle is the line between them: the walk's keys 0 and 1 (0 and 0.125 s)
    // hold 0 and 25 sin 45 degrees.
    CHECK(rotation("walk", 0.0625F, "upper_leg_back") ==
          doctest::Approx(0.5F * quarter * 0.70710678F).epsilon(1e-4));
    // Idle: the chest leans forward (negative) 4 degrees at one peak and back at the other, and
    // the legs stand.
    CHECK(rotation("idle", 0.5F, "chest") == doctest::Approx(-4.0F * 0.0174532925F).epsilon(1e-5));
    CHECK(rotation("idle", 1.5F, "chest") == doctest::Approx(4.0F * 0.0174532925F).epsilon(1e-5));
    CHECK(rotation("idle", 0.5F, "upper_leg_back") == 0.0F);
    CHECK(pose_named(world::cutout_cycle(recipe, "idle", 0.5F), "pelvis")->offset.y == 0.0F);
}

TEST_CASE("character: the cut-out's legs swing as the model's do, at the keys") {
    const world::CharacterRecipe recipe = recipe_of(kKnight);
    auto model = scene3d::build_character(recipe, files_reader(kFiles));
    REQUIRE(model.ok());
    const scene3d::Model& knight = model.value();
    const auto index = [&](std::string_view name) {
        const int found = scene3d::find_node(knight, name);
        REQUIRE_MESSAGE(found >= 0, name);
        return static_cast<std::size_t>(found);
    };
    // The model's left thigh at a key, seen from its right side as the cut-out is: its forward
    // tilt (z over its length) is the sine of the cut-out's far upper leg's rotation.
    for (const double time : {0.0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.875}) {
        const auto globals = posed_at(knight, "walk", time);
        const slash::Vec3 thigh =
            globals[index("LeftLowerLeg")].origin - globals[index("LeftUpperLeg")].origin;
        const float tilt = std::asin(thigh.z / distance(thigh, {}));
        const std::vector<world::CutoutPose> poses =
            world::cutout_cycle(recipe, "walk", static_cast<float>(time));
        CHECK(tilt == doctest::Approx(pose_named(poses, "upper_leg_back")->rotation).epsilon(1e-4));
        const slash::Vec3 hips = globals[index("Hips")].origin;
        const float dip = hips.y - posed_at(knight, "walk", 0.5)[index("Hips")].origin.y;
        CHECK(dip == doctest::Approx(pose_named(poses, "pelvis")->offset.y).epsilon(1e-4));
    }
}

TEST_CASE("character: an Animator's track on a target turns a cut-out's part") {
    std::map<std::string, std::string_view> files = kFiles;
    files["leg.anim.json"] = R"({"format": 1, "animations": {"kick": {"length": 1, "tracks": [
        {"target": "leg", "path": "Transform2D/rotation",
         "keys": [{"time": 0, "value": 0}, {"time": 1, "value": 1}]}]}}})";
    Project project("character_animator_project", files);
    project.ok(
        "character.place",
        R"({"recipe": "characters/farmer.character.json", "id": "farmer", "at": [200, 300]})");
    project.ok("step", R"({"ticks": 1})");
    world::World& world = project.session->world();
    const auto rotation_of = [&](std::string_view id) {
        const entt::entity part = world.find(id);
        REQUIRE((part != entt::null));
        return world.ecs().get<world::Transform2D>(part).rotation;
    };
    CHECK(rotation_of("farmer_upper_leg_front") == 0.0F);
    project.ok("component.set", R"({"id": "farmer", "components": {"Animator": {
        "library": "leg.anim.json", "animation": "kick",
        "targets": {"leg": "farmer_upper_leg_front"}}}})");
    project.ok("step", R"({"ticks": 30})");
    const float turned = rotation_of("farmer_upper_leg_front");
    CHECK(turned > 0.4F);
    CHECK(turned < 0.6F);
    // The character system doesn't put it back, and the other leg stays where it was.
    project.ok("step", R"({"ticks": 6})");
    CHECK(rotation_of("farmer_upper_leg_front") > turned);
    CHECK(rotation_of("farmer_upper_leg_back") == 0.0F);
}

TEST_CASE("character: a 2D cut-out keeps bones in a tree, the far limbs behind") {
    const std::vector<world::CutoutBone> bones = world::character_cutout(recipe_of(kFarmer));
    REQUIRE_FALSE(bones.empty());
    CHECK(bones[0].name == "pelvis");
    CHECK(bones[0].parent == -1);
    for (std::size_t i = 1; i < bones.size(); ++i) {
        CHECK(bones[i].parent >= 0);
        CHECK(static_cast<std::size_t>(bones[i].parent) < i);
    }
    const auto find = [&](std::string_view name) {
        return *std::ranges::find_if(bones, [&](const auto& b) { return b.name == name; });
    };
    CHECK(find("upper_arm_back").z_index < find("chest").z_index);
    CHECK(find("upper_arm_front").z_index > find("chest").z_index);
    CHECK_FALSE(find("head").shapes.empty());
    // The face's jaw and eye hang from the head, the fingers and thumb from each hand.
    const auto parent_of = [&](std::string_view name) {
        return bones.at(static_cast<std::size_t>(find(name).parent)).name;
    };
    CHECK(parent_of("jaw") == "head");
    CHECK(parent_of("eye") == "head");
    for (const std::string_view finger : {"thumb_front", "index_front", "fingers_back"}) {
        CHECK(parent_of(finger).starts_with("hand_"));
        CHECK_FALSE(find(finger).shapes.empty());
    }
}

TEST_CASE("character: a Character2D keeps its cut-out's parts as Polygon2D children") {
    Project project("character_2d_project", kFiles);
    json::Value placed = project.ok(
        "character.place",
        R"({"recipe": "characters/farmer.character.json", "id": "farmer", "at": [200, 300]})");
    CHECK(placed["components"].as_array().size() == 2);
    project.ok("step", R"({"ticks": 1})");
    world::World& world = project.session->world();
    const entt::entity head = world.find("farmer_head");
    REQUIRE((head != entt::null));
    const auto* polygon = world.ecs().try_get<world::Polygon2D>(head);
    REQUIRE(polygon != nullptr);
    CHECK(polygon->polygon.size() > 3);
    CHECK_FALSE(polygon->polygons.empty());
    // Parts hang in a tree under the character, scaled to pixels.
    const auto& root = world.ecs().get<world::Transform2D>(world.find("farmer"));
    CHECK(std::ranges::find(root.children, world.find("farmer_pelvis")) != root.children.end());
    const auto& pelvis = world.ecs().get<world::Transform2D>(world.find("farmer_pelvis"));
    CHECK(pelvis.position.y < -50.0F);
    // They draw.
    json::Value summary = project.ok("frame.summary", "{}");
    CHECK(json::write(summary).find("farmer_head") != std::string::npos);
    // Its jaw opens, its hands close and its eye follows what it looks at, turned the way it
    // faces; unset, they go back to rest.
    project.ok("entity.create", R"({"id": "bird", "components": {"Transform2D": {
        "position": [600, 0]}}})");
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "jaw_open": 1, "hand_front": "fist", "hand_back": "point", "look_at": "bird"}}})");
    const auto transform = [&](std::string_view id) {
        return world.ecs().get<world::Transform2D>(world.find(id));
    };
    const slash::Vec2 eye_rest = transform("farmer_eye").position;
    project.ok("step", R"({"ticks": 1})");
    CHECK(transform("farmer_jaw").rotation > 0.3F);
    CHECK(transform("farmer_fingers_front").rotation > 1.0F);
    CHECK(transform("farmer_index_back").rotation == 0.0F);
    CHECK(transform("farmer_fingers_back").rotation > 1.0F);
    const slash::Vec2 eye = transform("farmer_eye").position;
    CHECK(eye.x > eye_rest.x);
    CHECK(eye.y < eye_rest.y);
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "flip_h": true}}})");
    project.ok("step", R"({"ticks": 1})");
    CHECK(transform("farmer_jaw").rotation < -0.3F);
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "flip_h": false, "jaw_open": 0, "hand_front": "", "hand_back": "", "look_at": null}}})");
    project.ok("step", R"({"ticks": 1})");
    CHECK(transform("farmer_jaw").rotation == 0.0F);
    CHECK(transform("farmer_fingers_front").rotation == 0.0F);
    CHECK(transform("farmer_eye").position == eye_rest);
    // ARKit's expressions move the face: jawOpen turns the jaw, a blink remakes the head's
    // outline with its eye shut.
    const std::vector<slash::Vec2> open_head =
        world.ecs().get<world::Polygon2D>(world.find("farmer_head")).polygon;
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "expressions": {"jawOpen": 1, "eyeBlinkLeft": 1, "browDownLeft": 1}}}})");
    project.ok("step", R"({"ticks": 1})");
    CHECK(transform("farmer_jaw").rotation > 0.3F);
    CHECK(world.ecs().get<world::Polygon2D>(world.find("farmer_head")).polygon != open_head);
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "expressions": {}}}})");
    project.ok("step", R"({"ticks": 1})");
    CHECK(transform("farmer_jaw").rotation == 0.0F);
    CHECK(world.ecs().get<world::Polygon2D>(world.find("farmer_head")).polygon == open_head);
    // A changed recipe rebuilds them; the parts stay where animations put them.
    project.ok("component.set", R"({"id": "farmer", "components": {"Character2D": {
        "recipe": "characters/knight.character.json"}}})");
    project.ok("step", R"({"ticks": 1})");
    CHECK((world.find("farmer_head") != entt::null));
}

TEST_CASE("character: character.place draws a 3D character with its cloth and groom") {
    std::map<std::string, std::string_view> files = kFiles;
    files["groomed.character.json"] = R"({"format": 1, "hair": {"groom": "long.groom.json"}})";
    files["long.groom.json"] = R"({"format": 1, "guides": 6, "length": 0.15})";
    Project project("character_3d_project", files);
    json::Value placed = project.ok(
        "character.place",
        R"({"recipe": "characters/knight.character.json", "id": "knight", "at": [0, 0, 0]})");
    CHECK(placed["components"] == parse(R"(["Transform3D", "Model3D", "Cloth3D"])"));
    // Its twist bones take half their limbs' turns, from a child.
    CHECK(placed["modifiers"] == parse(R"(["knight_twists"])"));
    const auto& copy = project.session->world().ecs().get<world::BoneCopy3D>(
        project.session->world().find("knight_twists"));
    CHECK(copy.settings.size() == 6);
    CHECK(scene3d::check_meshes(project.session->world()).empty());
    CHECK(project.session->world()
              .ecs()
              .get<world::Cloth3D>(project.session->world().find("knight"))
              .section == "cape");
    placed = project.ok("character.place",
                        R"({"recipe": "groomed.character.json", "id": "groomed", "at": [1, 0, 0],
                            "yaw": 1, "look_at": "camera"})");
    CHECK(placed["components"].as_array().back().as_string() == "Hair3D");
    // With look_at, its eyes turn toward it.
    CHECK(placed["modifiers"] ==
          parse(R"(["groomed_twists", "groomed_look_left", "groomed_look_right"])"));
    CHECK(scene3d::check_meshes(project.session->world()).empty());
    json::Value frame = project.ok("frame.capture", R"({"points": [[0, 0]]})");
    CHECK(frame["drawn"]["meshes"].as_int() >= 2);
    // Errors name the bad param.
    command::Reply again = project.call(
        "character.place",
        R"({"recipe": "characters/knight.character.json", "id": "knight", "at": [0, 0, 0]})");
    CHECK_FALSE(again.ok);
    CHECK(again.message.starts_with("/id"));
    again = project.call("character.place", R"({"recipe": "nope.glb", "id": "x", "at": [0, 0]})");
    CHECK(again.message.starts_with("/recipe"));
}

TEST_CASE("character: character.check holds characters to the design rules") {
    std::map<std::string, std::string_view> files = kFiles;
    files["characters/twin.character.json"] = R"({"format": 1,
        "extends": "characters/farmer.character.json", "name": "Twin"})";
    files["storyboard/design.json"] = R"({"format": 1, "entries": {
        "character_rules/cast": {"name": "Cast", "silhouette_difference": 0.1,
            "color_difference": 8, "max_height": 1.8, "max_props": 0,
            "links": ["characters"]}}})";
    Project project("character_check_project", files);
    json::Value checked = project.ok("character.check", R"({"measures": true})");
    CHECK(checked["characters"].as_int() == 3);
    const json::Array& errors = checked["errors"].as_array();
    const auto has = [&](std::string_view file, std::string_view path, std::string_view words) {
        return std::ranges::any_of(errors, [&](const json::Value& error) {
            return error.find("file")->as_string() == file &&
                   error.find("path")->as_string() == path &&
                   error.find("message")->as_string().find(words) != std::string::npos;
        });
    };
    // The twin looks just like the farmer.
    CHECK(has("characters/twin.character.json", "", "outline is too like"));
    CHECK(has("characters/twin.character.json", "", "colors are too like"));
    // The knight is too tall and carries a sword.
    CHECK(has("characters/knight.character.json", "/body/height", "character_rules/cast"));
    CHECK(has("characters/knight.character.json", "/props", "allows 0"));
    CHECK(errors.size() == 4);
    CHECK(checked["pairs"].as_array().size() == 3);
    // test.run fails on them too.
    json::Value run = project.ok("test.run", "{}");
    CHECK(json::write(run).find("outline is too like") != std::string::npos);
}

TEST_CASE("character: character.generate writes a character unlike the others") {
    std::map<std::string, std::string_view> files = kFiles;
    files["storyboard/design.json"] = R"({"format": 1, "entries": {
        "character_rules/cast": {"name": "Cast", "palette": "palette/cast",
            "min_height": 1.6, "max_height": 1.7}}})";
    files["storyboard/style.json"] = R"({"format": 1, "entries": {
        "palette/cast": {"name": "Cast", "colors": {"tan": "#c89870", "brown": "#5a3a22",
            "red": "#a02020", "blue": "#2040a0", "cream": "#f0e8d0", "black": "#101010"}}}})";
    Project project("character_generate_project", files);
    json::Value made =
        project.ok("character.generate", R"({"name": "Mira Vale", "role": "npc", "seed": 3})");
    CHECK(made["out"].as_string() == "characters/mira_vale.character.json");
    CHECK(made["height"].as_double() >= 1.6);
    CHECK(made["height"].as_double() <= 1.7);
    CHECK(made["nearest"]["silhouette"].as_double() > 0.0);
    CHECK(made.find("warning") == nullptr);
    // It keeps the palette and builds; check passes on it.
    json::Value checked =
        project.ok("character.check", R"({"paths": ["characters/mira_vale.character.json"]})");
    CHECK(checked["errors"].as_array().empty());
    // The same name and seed make the same file; undo takes it away.
    auto first = slash::platform::read_file(project.root + "/characters/mira_vale.character.json");
    REQUIRE(first.ok());
    project.ok("undo");
    CHECK_FALSE(slash::platform::exists(project.root + "/characters/mira_vale.character.json"));
    project.ok("character.generate", R"({"name": "Mira Vale", "seed": 3})");
    auto second = slash::platform::read_file(project.root + "/characters/mira_vale.character.json");
    REQUIRE(second.ok());
    CHECK(first.value() == second.value());
}

TEST_CASE("character: a Character2D in an instanced scene gets its cut-out parts") {
    Project project("character_2d_instanced_project", kFiles);
    world::World& world = project.session->world();
    const entt::entity hero = world.create_part("hero/body").value();
    world::Character2D character;
    character.recipe = "characters/farmer.character.json";
    world.ecs().emplace<world::Character2D>(hero, character);
    project.ok("step", R"({"ticks": 1})");
    const entt::entity head = world.find("hero/body_head");
    REQUIRE((head != entt::null));
    const auto* polygon = world.ecs().try_get<world::Polygon2D>(head);
    REQUIRE(polygon != nullptr);
    CHECK(polygon->polygon.size() > 3);
    const auto& root = world.ecs().get<world::Transform2D>(hero);
    CHECK(std::ranges::find(root.children, world.find("hero/body_pelvis")) != root.children.end());
}

TEST_CASE("character: a scene whose instance holds a Character2D opens again once saved") {
    std::map<std::string, std::string_view> files = kFiles;
    files["hero.scene.json"] = R"({"format": 1, "root": "root", "entities": {
        "root": {"components": {"Transform2D": {"children": ["body"]}}},
        "body": {"components": {"Transform2D": {},
                 "Character2D": {"recipe": "characters/farmer.character.json"}}}}})";
    Project project("character_2d_saved_instance_project", files);
    project.ok("entity.create", R"({"id": "hero", "extends": "hero.scene.json"})");
    project.ok("step", R"({"ticks": 1})");
    REQUIRE((project.session->world().find("hero/body_head") != entt::null));

    // The bones are entities no scene brings, saved whole as a plain character's are.
    project.ok("scene.save", R"({"path": "saved.scene.json"})");
    project.ok("scene.open", R"({"path": "saved.scene.json"})");
    world::World& world = project.session->world();
    const entt::entity head = world.find("hero/body_head");
    REQUIRE((head != entt::null));
    CHECK(world.ecs().all_of<world::Polygon2D>(head));
    project.ok("step", R"({"ticks": 1})");
    CHECK((world.find("hero/body_head") == head));

    // Any other entry for an entity the instance doesn't bring is still a mistake.
    REQUIRE(slash::platform::write_file(project.root + "/typo.scene.json",
                                        R"({"format": 1, "entities": {
        "hero": {"extends": "hero.scene.json"},
        "hero/bdy": {"components": {"Transform2D": {"position": [1, 2]}}}}})")
                .ok());
    const command::Reply typo = project.call("scene.open", R"({"path": "typo.scene.json"})");
    REQUIRE_FALSE(typo.ok);
    CHECK(typo.message.find("no instanced scene brings an entity \"hero/bdy\"") !=
          std::string::npos);

    // So is one named like a bone that no children list names, such as a misspelled override,
    REQUIRE(slash::platform::write_file(project.root + "/stray.scene.json",
                                        R"({"format": 1, "entities": {
        "hero": {"extends": "hero.scene.json"},
        "hero/body_hat": {"components": {"Transform2D": {"position": [1, 2]}}}}})")
                .ok());
    const command::Reply stray = project.call("scene.open", R"({"path": "stray.scene.json"})");
    REQUIRE_FALSE(stray.ok);
    CHECK(stray.message.find("no instanced scene brings an entity \"hero/body_hat\"") !=
          std::string::npos);

    // and a bone of an owner whose entry takes its Character2D away.
    REQUIRE(slash::platform::write_file(project.root + "/bare.scene.json",
                                        R"({"format": 1, "entities": {
        "hero": {"extends": "hero.scene.json"},
        "hero/body": {"components": {"Character2D": null,
                      "Transform2D": {"children": ["hero/body_head"]}}},
        "hero/body_head": {"components": {"Transform2D": {}}}}})")
                .ok());
    const command::Reply bare = project.call("scene.open", R"({"path": "bare.scene.json"})");
    REQUIRE_FALSE(bare.ok);
    CHECK(bare.message.find("no instanced scene brings an entity \"hero/body_head\"") !=
          std::string::npos);
}
