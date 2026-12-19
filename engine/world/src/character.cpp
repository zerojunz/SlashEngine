// Character recipes: their files, their measures and garments' coverage, which 3D builds and 2D
// cut-outs share, and the 2D cut-out with the system that keeps it.
#include "slash/world/character.hpp"

#include "creature_cutout.hpp"
#include "json_fields.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/log.hpp"
#include "slash/world/components.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/vfx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>
#include <utility>

namespace slash::world {

namespace {

using detail::bone_entity_id;
using detail::read;

constexpr std::string_view kSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine character",
  "description": "A person built from a recipe, after Unreal's MetaHuman Creator and Mutable: their body, face, hair, clothing and props. A Model3D draws it as a rigged humanoid model; a Character2D as a cut-out of Polygon2Ds. Colors are [r, g, b] or [r, g, b, a] from 0 to 1.",
  "type": "object",
  "additionalProperties": false,
  "required": ["format"],
  "$defs": {
    "color": {"type": "array", "items": {"type": "number", "minimum": 0, "maximum": 1}, "minItems": 3, "maxItems": 4},
    "scale": {"type": "number", "minimum": 0.5, "maximum": 1.5},
    "share": {"type": "number", "minimum": 0, "maximum": 1}
  },
  "properties": {
    "format": {"const": 1, "description": "Format version. Must be 1."},
    "extends": {"type": "string", "pattern": "\\.character\\.json$", "description": "A .character.json file this one changes, as a JSON Merge Patch: objects merge, other values (clothing and props included) replace."},
    "name": {"type": "string", "description": "Who it is, for checks and reports."},
    "role": {"enum": ["player", "npc"], "description": "Default npc."},
    "faction": {"type": "string", "description": "A storyboard faction's ID (faction/...)."},
    "seed": {"type": "integer", "minimum": 0, "description": "The seed character.generate made it with. Building ignores it."},
    "body": {
      "type": "object", "additionalProperties": false,
      "description": "The build. Proportions are 1 for an average adult's.",
      "properties": {
        "height": {"type": "number", "minimum": 0.4, "maximum": 3, "description": "Meters to the top of the head. Default 1.75."},
        "build": {"$ref": "#/$defs/share", "description": "0 slight to 1 heavy. Default 0.5."},
        "head": {"$ref": "#/$defs/scale", "description": "The head's size. Default 1."},
        "neck": {"$ref": "#/$defs/scale", "description": "The neck's length. Default 1."},
        "shoulders": {"$ref": "#/$defs/scale", "description": "The shoulders' width. Default 1."},
        "hips": {"$ref": "#/$defs/scale", "description": "The hips' width. Default 1."},
        "arms": {"$ref": "#/$defs/scale", "description": "The arms' length. Default 1."},
        "legs": {"$ref": "#/$defs/scale", "description": "The legs' length. Default 1."},
        "skin": {"$ref": "#/$defs/color", "description": "Default [0.87, 0.68, 0.55]."},
        "muscle": {"$ref": "#/$defs/share", "description": "How muscular, 0 to 1: the size of the muscles flesh simulates. Default 0.5."},
        "fat": {"$ref": "#/$defs/share", "description": "How much fat lies over the muscles, 0 to 1, softening how the skin follows them. Default 0.3."}
      }
    },
    "face": {"type": "object", "description": "Replaced by the face schema (slash/world/face.hpp)."},
    "hair": {
      "type": "object", "additionalProperties": false,
      "properties": {
        "style": {"enum": ["none", "short", "long", "ponytail", "bun", "mohawk"], "description": "Default short."},
        "color": {"$ref": "#/$defs/color", "description": "Default [0.18, 0.12, 0.08]."},
        "length": {"$ref": "#/$defs/share", "description": "How far long hair and ponytails hang, 0 to 1. Default 0.5."},
        "groom": {"type": "string", "pattern": "\\.groom\\.json$", "description": "A .groom.json file grown over the scalp (the model's \"scalp\" section, which a Hair3D names) in place of the style's shape. 3D only; 2D draws the style."}
      }
    },
    "clothing": {
      "type": "array", "maxItems": 16,
      "description": "What it wears, from the skin out: each later garment over the ones before.",
      "items": {
        "type": "object", "additionalProperties": false,
        "required": ["kind"],
        "properties": {
          "kind": {"enum": ["shirt", "jacket", "coat", "robe", "dress", "skirt", "pants", "shorts", "boots", "shoes", "gloves", "hat", "hood", "helmet", "cape", "belt", "armor", "scarf"], "description": "What it is, which says what it covers."},
          "color": {"$ref": "#/$defs/color", "description": "Default [0.5, 0.5, 0.5]."},
          "material": {"enum": ["cloth", "leather", "metal", "silk", "fur"], "description": "How it shines. Default cloth."},
          "length": {"$ref": "#/$defs/share", "description": "How far down it reaches: sleeves, legs, hems, boots' shafts. Default 1."},
          "loose": {"$ref": "#/$defs/share", "description": "How far it stands off the body. Default 0."},
          "cloth": {"type": "boolean", "description": "Capes, coats, robes, dresses and skirts: simulated as cloth on the garment's section (its kind's name). Default false."}
        }
      }
    },
    "props": {
      "type": "array", "maxItems": 8,
      "description": "Models held or worn at the character's points, which are also the model's attachment points.",
      "items": {
        "type": "object", "additionalProperties": false,
        "required": ["model", "point"],
        "properties": {
          "model": {"type": "string", "description": "A model file: glTF, OBJ, FBX or a .model.json recipe."},
          "point": {"enum": ["right_hand", "left_hand", "back", "hip_left", "hip_right", "head_top"], "description": "Where it is held or worn."},
          "position": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Meters from the point. Default [0, 0, 0]."},
          "rotation": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Radians, Euler angles in YXZ order. Default [0, 0, 0]."},
          "scale": {"type": "number", "exclusiveMinimum": 0, "description": "Default 1."}
        }
      }
    }
  }
})";

constexpr int kMaxExtends = 8;
constexpr float kPi = std::numbers::pi_v<float>;

void read(const json::Value& doc, std::string_view key, float& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        out = static_cast<float>(value->as_double());
    }
}

void read(const json::Value& doc, std::string_view key, bool& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        out = value->as_bool();
    }
}

void read(const json::Value& doc, std::string_view key, Vec3& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        const json::Array& items = value->as_array();
        out = {static_cast<real_t>(items[0].as_double()), static_cast<real_t>(items[1].as_double()),
               static_cast<real_t>(items[2].as_double())};
    }
}

Result<json::Value> resolve(const json::Value& doc, const FileReader& read_file,
                            std::vector<std::string>& chain) {
    const json::Value* extends = doc.find("extends");
    if (extends == nullptr) {
        return doc;
    }
    const std::string& path = extends->as_string();
    if (std::ranges::find(chain, path) != chain.end()) {
        return make_error(ErrorCode::InvalidArgument, "\"" + path + "\" extends itself");
    }
    if (chain.size() >= kMaxExtends) {
        return make_error(ErrorCode::InvalidArgument, "characters extend others at most " +
                                                          std::to_string(kMaxExtends) + " deep");
    }
    if (!read_file) {
        return make_error(ErrorCode::InvalidArgument,
                          "extends needs the project's files to read \"" + path + "\"");
    }
    auto text = read_file(path);
    if (!text) {
        return make_error(text.error().code, "\"" + path + "\": " + text.error().message);
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + path + "\": " + parsed.error().message);
    }
    if (const auto errors = validate_character(parsed.value()); !errors.empty()) {
        return make_error(
            ErrorCode::InvalidArgument,
            "\"" + path + "\": " + (errors.front().path.empty() ? "root" : errors.front().path) +
                ": " + errors.front().message);
    }
    chain.push_back(path);
    auto parent = resolve(parsed.value(), read_file, chain);
    if (!parent) {
        return parent.error();
    }
    json::Value patch = doc;
    patch.as_object().erase("extends");
    return merge_patch(parent.value(), patch);
}

Vec4 darker(Vec4 color, float by) {
    return {color.x * by, color.y * by, color.z * by, color.w};
}

// A rounded bar from (0, 0) down to (0, -length), radius wide, as a polygon.
std::vector<Vec2> capsule_points(real_t length, real_t radius, real_t from = 0.0F) {
    std::vector<Vec2> out;
    constexpr int kArc = 6;
    for (int i = 0; i <= kArc; ++i) {
        const auto [c, s] = slash::cos_sin(kPi * static_cast<float>(i) / kArc);
        out.push_back({radius * c, -from + (radius * s)});
    }
    for (int i = 0; i <= kArc; ++i) {
        const auto [c, s] = slash::cos_sin(kPi + (kPi * static_cast<float>(i) / kArc));
        out.push_back({radius * c, -length + (radius * s)});
    }
    return out;
}

// An ellipse about center.
std::vector<Vec2> ellipse_points(Vec2 center, real_t rx, real_t ry, int sides = 16) {
    std::vector<Vec2> out;
    out.reserve(static_cast<std::size_t>(sides));
    for (int i = 0; i < sides; ++i) {
        const auto [c, s] =
            slash::cos_sin(2.0F * kPi * static_cast<float>(i) / static_cast<float>(sides));
        out.push_back({center.x + (rx * c), center.y + (ry * s)});
    }
    return out;
}

// A quad from four corners.
std::vector<Vec2> quad(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    return {a, b, c, d};
}

struct ShapeSink {
    std::vector<CutoutBone>& bones;
    std::map<std::string, int, std::less<>> index;

    void add(std::string_view bone, std::vector<Vec2> points, Vec4 color) {
        const auto found = index.find(bone);
        if (found == index.end()) {
            return;
        }
        bones[static_cast<std::size_t>(found->second)].shapes.push_back(
            {.points = std::move(points), .color = color});
    }
};

// A recipe and the text of each file it was made from (the recipe, then what it extends), so
// it is parsed again only when one of them changes.
struct CacheEntry {
    std::vector<std::pair<std::string, std::string>> files;
    std::shared_ptr<const CharacterRecipe> recipe;
};

struct CharacterCache {
    std::mutex mutex;
    std::map<std::string, CacheEntry, std::less<>> recipes;
};
using CharacterCacheHolder = std::shared_ptr<CharacterCache>;

// What the system last built each Character2D's parts from, so they change only when it does.
// Which of a character's parts the system posed last tick, which it puts back at rest once
// their fields are unset: its eye, its jaw and its near and far hands.
struct Posed {
    bool eye = false;
    bool jaw = false;
    std::array<bool, 2> hands{};
};

struct CutoutState {
    std::map<entt::entity, std::string> built;
    std::map<entt::entity, std::string> warned;
    std::map<entt::entity, Posed> posed;
};
using CutoutStateHolder = std::shared_ptr<CutoutState>;

// A Character2D's expressions as weights by face_expression_names, and the names it doesn't
// know.
std::vector<float> expression_weights(const Character2D& character,
                                      std::vector<std::string>* unknown = nullptr) {
    std::vector<float> weights;
    for (const auto& [name, weight] : character.expressions) {
        const auto index = face_expression_index(name);
        if (!index) {
            if (unknown != nullptr) {
                unknown->push_back(name);
            }
            continue;
        }
        if (weights.size() <= *index) {
            weights.resize(face_expression_names().size(), 0.0F);
        }
        weights[*index] = std::clamp(weight, 0.0F, 1.0F);
    }
    return weights;
}

std::string cutout_key(const CharacterRecipe& recipe, const Character2D& character,
                       std::span<const float> expressions) {
    std::string key =
        std::to_string(character.pixels_per_meter) + (character.flip_h ? "/flip" : "/plain");
    for (const CutoutBone& bone : character_cutout(recipe, expressions)) {
        key += "|" + bone.name;
        for (const CutoutShape& shape : bone.shapes) {
            key += ":" + std::to_string(shape.points.size()) + "," + std::to_string(shape.color.x) +
                   "," + std::to_string(shape.color.y) + "," + std::to_string(shape.color.z) + "," +
                   std::to_string(shape.color.w) + "," + std::to_string(shape.points[0].x) + "," +
                   std::to_string(shape.points[0].y);
        }
    }
    return key;
}

void run_character(World& world, entt::entity entity, CutoutState& state) {
    auto& ecs = world.ecs();
    const Character2D character = ecs.get<const Character2D>(entity);
    auto recipe = load_character(world, character.recipe);
    if (!recipe) {
        std::string& warned = state.warned[entity];
        if (warned != recipe.error().message) {
            warned = recipe.error().message;
            log::warn("character can't be built",
                      {{"id", std::string(world.id_of(entity))}, {"problem", warned}});
        }
        return;
    }
    std::vector<std::string> unknown;
    const std::vector<float> expressions = expression_weights(character, &unknown);
    if (!unknown.empty()) {
        std::string& warned = state.warned[entity];
        const std::string problem = "no expression shape is named \"" + unknown.front() + "\"";
        if (warned != problem) {
            warned = problem;
            log::warn("character expression unknown",
                      {{"id", std::string(world.id_of(entity))}, {"problem", problem}});
        }
    } else {
        state.warned.erase(entity);
    }
    const std::string key =
        cutout_key(*recipe.value(), character, expressions) + "@" + character.recipe;
    if (const auto built = state.built.find(entity);
        built != state.built.end() && built->second == key) {
        return;
    }
    state.built[entity] = key;
    if (!ecs.all_of<Transform2D>(entity)) {
        ecs.emplace<Transform2D>(entity);
    }
    const std::vector<CutoutBone> bones = character_cutout(*recipe.value(), expressions);
    const std::string owner(world.id_of(entity));
    const real_t ppm = character.pixels_per_meter;
    const real_t facing = character.flip_h ? -1.0F : 1.0F;
    const auto pixels = [&](Vec2 p) { return Vec2{p.x * ppm * facing, -p.y * ppm}; };
    std::vector<entt::entity> made(bones.size(), entt::entity{entt::null});
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const CutoutBone& bone = bones[i];
        const std::string id = bone_entity_id(owner, bone.name);
        entt::entity part = world.find(id);
        const entt::entity parent =
            bone.parent < 0 ? entity : made[static_cast<std::size_t>(bone.parent)];
        if (parent == entt::null) {
            continue;
        }
        if (part == entt::null) {
            auto created =
                owner.find('/') != std::string::npos ? world.create_part(id) : world.create(id);
            if (!created) {
                log::warn("character part can't be made",
                          {{"id", id}, {"problem", created.error().message}});
                continue;
            }
            part = created.value();
            Transform2D transform;
            transform.position = pixels(bone.position);
            ecs.emplace<Transform2D>(part, transform);
            ecs.get<Transform2D>(parent).children.push_back(part);
        } else if (!ecs.all_of<Transform2D>(part)) {
            Transform2D transform;
            transform.position = pixels(bone.position);
            ecs.emplace<Transform2D>(part, transform);
        }
        made[i] = part;
        Polygon2D polygon =
            ecs.all_of<Polygon2D>(part) ? ecs.get<const Polygon2D>(part) : Polygon2D{};
        polygon.polygon.clear();
        polygon.polygons.clear();
        polygon.vertex_colors.clear();
        polygon.color = {1.0F, 1.0F, 1.0F, 1.0F};
        polygon.sort_order = bone.z_index;
        for (const CutoutShape& shape : bone.shapes) {
            std::vector<int> indices;
            for (const Vec2 point : shape.points) {
                indices.push_back(static_cast<int>(polygon.polygon.size()));
                polygon.polygon.push_back(pixels(point));
                polygon.vertex_colors.push_back(shape.color);
            }
            polygon.polygons.push_back(std::move(indices));
        }
        ecs.emplace_or_replace<Polygon2D>(part, std::move(polygon));
    }
}

// How far a hand pose curls the fingers, the index and the thumb toward the palm, in radians.
struct HandCurl {
    std::string_view name;
    float fingers;
    float index;
    float thumb;
};
constexpr std::array<HandCurl, 5> kHandCurls{{
    {"open", 0.0F, 0.0F, 0.0F},
    {"relaxed", 0.25F, 0.2F, 0.1F},
    {"grip", 0.9F, 0.9F, 0.5F},
    {"fist", 1.5F, 1.5F, 0.8F},
    {"point", 1.5F, 0.0F, 0.8F},
}};
constexpr float kJawOpenRadians = 0.4F;

// Poses a character's eye, jaw and hands as its fields say, each turned the way it faces: the
// eye's iris moved toward look_at within its white, the jaw turned down and the fingers curled
// back toward the palm. Parts whose fields were unset since last tick go back to rest.
void pose_character(World& world, entt::entity entity, CutoutState& state, const Tree2D* tree) {
    auto& ecs = world.ecs();
    const Character2D character = ecs.get<const Character2D>(entity);
    Posed& posed = state.posed[entity];
    const bool look = character.look_at != entt::null && world.valid(character.look_at);
    const auto jaw_shape = character.expressions.find("jawOpen");
    const float jaw_open = std::min(
        character.jaw_open + (jaw_shape != character.expressions.end() ? jaw_shape->second : 0.0F),
        1.0F);
    const bool open = jaw_open > 0.0F;
    const std::array<const std::string*, 2> hand_poses{&character.hand_back, &character.hand_front};
    if (!look && !open && !posed.eye && !posed.jaw && hand_poses[0]->empty() &&
        hand_poses[1]->empty() && !posed.hands[0] && !posed.hands[1]) {
        return;
    }
    auto recipe = load_character(world, character.recipe);
    if (!recipe) {
        return;
    }
    const std::vector<CutoutBone> bones = character_cutout(*recipe.value());
    const std::string owner(world.id_of(entity));
    const real_t ppm = character.pixels_per_meter;
    const real_t facing = character.flip_h ? -1.0F : 1.0F;
    const auto rest_of = [&](std::string_view name) {
        for (const CutoutBone& bone : bones) {
            if (bone.name == name) {
                return Vec2{bone.position.x * ppm * facing, -bone.position.y * ppm};
            }
        }
        return Vec2{};
    };
    const auto part = [&](std::string_view name) -> entt::entity {
        const entt::entity found = world.find(bone_entity_id(owner, name));
        return found != entt::null && ecs.all_of<Transform2D>(found) ? found
                                                                     : entt::entity{entt::null};
    };
    // The eye.
    if (const entt::entity eye = part("eye"); eye != entt::null && (look || posed.eye)) {
        Transform2D& transform = ecs.get<Transform2D>(eye);
        transform.position = rest_of("eye");
        if (look && tree != nullptr) {
            const real_t reach = 0.0035F * recipe.value()->face.eye_size *
                                 character_measures(*recipe.value()).scale * ppm;
            const entt::entity head = tree->parent(eye);
            const Affine2D from_head =
                head != entt::null ? tree->global_affine(head).inverse() : Affine2D{};
            const Vec2 target = from_head.apply(tree->global(character.look_at).position);
            const Vec2 way = target - transform.position;
            const real_t span = std::sqrt((way.x * way.x) + (way.y * way.y));
            if (span > 0.0F) {
                transform.position = transform.position + (way * (std::min(span, reach) / span));
            }
        }
        posed.eye = look;
    }
    // The jaw.
    if (const entt::entity jaw = part("jaw"); jaw != entt::null && (open || posed.jaw)) {
        ecs.get<Transform2D>(jaw).rotation = open ? facing * kJawOpenRadians * jaw_open : 0.0F;
        posed.jaw = open;
    }
    // The hands, back then front.
    for (std::size_t side = 0; side < 2; ++side) {
        const std::string& name = *hand_poses.at(side);
        const HandCurl* curl = nullptr;
        for (const HandCurl& each : kHandCurls) {
            if (each.name == name) {
                curl = &each;
            }
        }
        const bool posing = curl != nullptr;
        if (!posing && !posed.hands.at(side)) {
            continue;
        }
        const std::string tag = side == 0 ? "_back" : "_front";
        const std::array<std::pair<std::string_view, float>, 3> parts{{
            {"fingers", posing ? curl->fingers : 0.0F},
            {"index", posing ? curl->index : 0.0F},
            {"thumb", posing ? curl->thumb : 0.0F},
        }};
        for (const auto& [bone, angle] : parts) {
            if (const entt::entity finger = part(std::string(bone) + tag); finger != entt::null) {
                ecs.get<Transform2D>(finger).rotation = facing * angle;
            }
        }
        posed.hands.at(side) = posing;
    }
}

} // namespace

bool is_character_path(std::string_view path) {
    return path.ends_with(kCharacterSuffix);
}

json::Value character_schema() {
    static const json::Value schema = [] {
        json::Value made = json::parse(kSchema).value();
        made["properties"]["face"] = inline_face_schema();
        made["properties"]["vfx"] = vfx_hooks_schema();
        return made;
    }();
    return schema;
}

std::string_view garment_slot(std::string_view kind) {
    if (kind == "shirt" || kind == "dress") {
        return "top";
    }
    if (kind == "jacket" || kind == "coat" || kind == "robe") {
        return "outer";
    }
    if (kind == "pants" || kind == "shorts" || kind == "skirt") {
        return "legs";
    }
    if (kind == "boots" || kind == "shoes") {
        return "feet";
    }
    if (kind == "hat" || kind == "hood" || kind == "helmet") {
        return "head";
    }
    return kind;
}

const std::vector<std::string_view>& garment_kinds() {
    static const std::vector<std::string_view> kinds{
        "shirt", "jacket", "coat", "robe", "dress",  "skirt", "pants", "shorts", "boots",
        "shoes", "gloves", "hat",  "hood", "helmet", "cape",  "belt",  "armor",  "scarf"};
    return kinds;
}

std::vector<json::ValidationError> validate_character(const json::Value& doc) {
    std::vector<json::ValidationError> errors = json::validate(doc, character_schema());
    if (!errors.empty()) {
        return errors;
    }
    if (const json::Value* clothing = doc.find("clothing"); clothing != nullptr) {
        std::map<std::string_view, std::size_t> slots;
        std::optional<std::size_t> hanging;
        const json::Array& items = clothing->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string_view kind = items[i].find("kind")->as_string();
            const std::string_view slot = garment_slot(kind);
            if (const auto [at, fresh] = slots.emplace(slot, i); !fresh) {
                errors.push_back({"/clothing/" + std::to_string(i) + "/kind",
                                  "garment " + std::to_string(at->second) +
                                      " already covers where a " + std::string(kind) + " goes"});
            }
            if (const json::Value* cloth = items[i].find("cloth");
                cloth != nullptr && cloth->as_bool() && kind != "cape" && kind != "coat" &&
                kind != "robe" && kind != "dress" && kind != "skirt") {
                errors.push_back({"/clothing/" + std::to_string(i) + "/cloth",
                                  "only capes, coats, robes, dresses and skirts hang as cloth"});
            } else if (cloth != nullptr && cloth->as_bool()) {
                // A character's Cloth3D simulates one section.
                if (hanging) {
                    errors.push_back({"/clothing/" + std::to_string(i) + "/cloth",
                                      "garment " + std::to_string(*hanging) +
                                          " already hangs as cloth; one garment may"});
                }
                hanging = i;
            }
        }
    }
    if (const json::Value* props = doc.find("props"); props != nullptr) {
        std::set<std::string_view> points;
        const json::Array& items = props->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!points.insert(items[i].find("point")->as_string()).second) {
                errors.push_back(
                    {"/props/" + std::to_string(i) + "/point", "another prop is at this point"});
            }
        }
    }
    return errors;
}

Result<json::Value> resolve_character(const json::Value& doc, const FileReader& read_file) {
    std::vector<std::string> chain;
    auto resolved = resolve(doc, read_file, chain);
    if (!resolved) {
        return resolved.error();
    }
    json::Value out = std::move(resolved).value();
    if (out.is_object()) {
        out.as_object().erase("extends");
    }
    return out;
}

Result<CharacterRecipe> parse_character(const json::Value& source, const FileReader& read_file) {
    if (const auto errors = validate_character(source); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          (errors.front().path.empty() ? "" : errors.front().path + ": ") +
                              errors.front().message);
    }
    auto resolved = resolve_character(source, read_file);
    if (!resolved) {
        return resolved.error();
    }
    const json::Value& doc = resolved.value();
    if (const auto errors = validate_character(doc); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          (errors.front().path.empty() ? "" : errors.front().path + ": ") +
                              errors.front().message + " (with what it extends)");
    }
    CharacterRecipe recipe;
    read(doc, "name", recipe.name);
    read(doc, "role", recipe.role);
    read(doc, "faction", recipe.faction);
    if (const json::Value* seed = doc.find("seed"); seed != nullptr) {
        recipe.seed = seed->as_int();
    }
    if (const json::Value* body = doc.find("body"); body != nullptr) {
        CharacterBody& b = recipe.body;
        read(*body, "height", b.height);
        read(*body, "build", b.build);
        read(*body, "head", b.head);
        read(*body, "neck", b.neck);
        read(*body, "shoulders", b.shoulders);
        read(*body, "hips", b.hips);
        read(*body, "arms", b.arms);
        read(*body, "legs", b.legs);
        read(*body, "skin", b.skin);
        read(*body, "muscle", b.muscle);
        read(*body, "fat", b.fat);
    }
    if (const json::Value* face = doc.find("face"); face != nullptr) {
        auto parsed = parse_face(*face, read_file);
        if (!parsed) {
            return make_error(parsed.error().code, "/face: " + parsed.error().message);
        }
        recipe.face = std::move(parsed).value();
    }
    if (const json::Value* hair = doc.find("hair"); hair != nullptr) {
        read(*hair, "style", recipe.hair.style);
        read(*hair, "color", recipe.hair.color);
        read(*hair, "length", recipe.hair.length);
        read(*hair, "groom", recipe.hair.groom);
    }
    if (const json::Value* clothing = doc.find("clothing"); clothing != nullptr) {
        for (const json::Value& item : clothing->as_array()) {
            Garment garment;
            garment.length = 1.0F;
            read(item, "kind", garment.kind);
            read(item, "color", garment.color);
            read(item, "material", garment.material);
            read(item, "length", garment.length);
            read(item, "loose", garment.loose);
            read(item, "cloth", garment.cloth);
            recipe.clothing.push_back(std::move(garment));
        }
    }
    if (const json::Value* props = doc.find("props"); props != nullptr) {
        for (const json::Value& item : props->as_array()) {
            CharacterProp prop;
            read(item, "model", prop.model);
            read(item, "point", prop.point);
            read(item, "position", prop.position);
            read(item, "rotation", prop.rotation);
            read(item, "scale", prop.scale);
            recipe.props.push_back(std::move(prop));
        }
    }
    recipe.vfx = read_vfx_hooks(doc);
    return recipe;
}

CharacterMeasures character_measures(const CharacterRecipe& recipe) {
    const CharacterBody& body = recipe.body;
    // An average adult's proportions in units of their height, scaled to the recipe's.
    const float legs = 0.47F * body.legs;
    const float torso = 0.33F;
    const float neck = 0.04F * body.neck;
    const float head = 0.135F * body.head;
    const float units = legs + torso + neck + head;
    const float s = body.height / units;
    const float heavy = 0.75F + (0.6F * body.build);
    CharacterMeasures m;
    m.scale = s;
    m.ankle = legs * 0.06F * s;
    m.knee = m.ankle + (legs * 0.42F * s);
    m.hip = legs * s;
    m.waist = m.hip + (0.06F * s);
    m.chest = m.hip + (0.2F * s);
    m.shoulder = m.hip + (torso * s);
    m.head_base = m.shoulder + (neck * s);
    m.top = body.height;
    m.head_height = head * s;
    m.head_radius = 0.06F * body.head * s;
    m.upper_arm = 0.19F * body.arms * s;
    m.lower_arm = 0.16F * body.arms * s;
    m.hand = 0.09F * body.arms * s;
    m.upper_leg = m.hip - m.knee;
    m.lower_leg = m.knee - m.ankle;
    m.foot_length = 0.15F * s;
    m.shoulder_half_width = 0.11F * body.shoulders * (0.9F + (0.2F * body.build)) * s;
    m.chest_half_width = 0.085F * body.shoulders * heavy * s;
    m.waist_half_width = 0.07F * body.hips * heavy * s;
    m.hip_half_width = 0.09F * body.hips * heavy * s;
    m.leg_offset = 0.055F * body.hips * s;
    m.chest_depth = 0.06F * heavy * s;
    m.hip_depth = 0.055F * heavy * s;
    m.arm_radius = 0.028F * heavy * s;
    m.forearm_radius = 0.024F * heavy * s;
    m.thigh_radius = 0.045F * heavy * s;
    m.calf_radius = 0.032F * heavy * s;
    m.neck_radius = 0.028F * heavy * s;
    return m;
}

HeadShape character_head(const CharacterMeasures& measures) {
    const real_t hh = measures.head_height;
    const real_t hr = measures.head_radius;
    return {.center = {0.0F, measures.head_base + (hh * 0.5F), 0.0F},
            .radii = {hr, hh * 0.5F, hr * 1.12F}};
}

std::vector<Covering> garment_coverage(const Garment& garment) {
    const std::string_view kind = garment.kind;
    const float length = std::clamp(garment.length, 0.0F, 1.0F);
    std::vector<Covering> out;
    const auto add = [&](Region region, float from = 0.0F, float to = 1.0F) {
        if (to > from) {
            out.push_back({.region = region, .from = from, .to = to});
        }
    };
    if (kind == "shirt") {
        add(Region::Torso);
        add(Region::UpperArms, 0.0F, std::min(1.0F, 0.3F + (1.4F * length)));
        add(Region::LowerArms, 0.0F, std::clamp((2.0F * length) - 1.0F, 0.0F, 0.95F));
    } else if (kind == "jacket" || kind == "coat" || kind == "robe") {
        add(Region::Torso);
        add(Region::UpperArms);
        add(Region::LowerArms, 0.0F, 0.95F);
        if (kind != "jacket") {
            add(Region::Skirt, 0.0F, std::max(length, 0.05F));
        }
    } else if (kind == "dress") {
        add(Region::Torso);
        add(Region::UpperArms, 0.0F, 0.35F);
        add(Region::Skirt, 0.0F, std::max(length, 0.05F));
    } else if (kind == "skirt") {
        add(Region::Skirt, 0.0F, std::max(length, 0.05F));
    } else if (kind == "pants") {
        add(Region::Pelvis);
        add(Region::UpperLegs);
        add(Region::LowerLegs, 0.0F, length);
    } else if (kind == "shorts") {
        add(Region::Pelvis);
        add(Region::UpperLegs, 0.0F, 0.3F + (0.6F * length));
    } else if (kind == "boots") {
        add(Region::Feet);
        add(Region::LowerLegs, 1.0F - (0.8F * length), 1.0F);
    } else if (kind == "shoes") {
        add(Region::Feet);
    } else if (kind == "gloves") {
        add(Region::Hands);
        add(Region::LowerArms, 1.0F - (0.5F * length), 1.0F);
    } else if (kind == "hat") {
        add(Region::Hat);
    } else if (kind == "hood") {
        add(Region::Hood);
    } else if (kind == "helmet") {
        add(Region::Helmet);
    } else if (kind == "cape") {
        add(Region::Cape, 0.0F, std::max(length, 0.1F));
    } else if (kind == "belt") {
        add(Region::Belt);
    } else if (kind == "armor") {
        add(Region::Plate);
        add(Region::Shoulders);
    } else if (kind == "scarf") {
        add(Region::Scarf);
    }
    return out;
}

float garment_offset(const CharacterRecipe& recipe, std::size_t index) {
    const CharacterMeasures m = character_measures(recipe);
    const Garment& garment = recipe.clothing[index];
    return m.scale * (0.006F + (0.03F * garment.loose) + (0.004F * static_cast<float>(index)));
}

std::vector<CutoutBone> character_cutout(const CharacterRecipe& recipe,
                                         std::span<const float> expressions) {
    const CharacterMeasures m = character_measures(recipe);
    const real_t s = m.scale;
    std::vector<CutoutBone> bones;
    const auto bone = [&](std::string name, int parent, Vec2 position, int z) {
        bones.push_back({.name = std::move(name),
                         .parent = parent,
                         .position = position,
                         .z_index = z,
                         .shapes = {}});
        return static_cast<int>(bones.size()) - 1;
    };
    // Seen from the side, facing +x: the far limbs behind the body, the near ones before it.
    const int pelvis = bone("pelvis", -1, {0.0F, m.hip}, 0);
    const int chest = bone("chest", pelvis, {0.0F, m.waist - m.hip}, 0);
    const int head = bone("head", chest, {0.0F, m.shoulder - m.waist}, 0);
    // The face, in the head's space: the jaw hinged below the ear and the eye's iris, which
    // turn and move as Character2D's jaw_open and look_at say. The head's outline is the face
    // sculpt's profile (slash/world/face.hpp).
    const real_t neck = m.head_base - m.shoulder;
    const FaceProfile profile = face_profile(recipe.face, character_head(m), expressions);
    const Vec2 face_center{0.0F, neck + (m.head_height * 0.5F)};
    const real_t hr = m.head_radius;
    const real_t hh = m.head_height * 0.5F;
    const Vec2 jaw_at{face_center.x - (hr * 0.15F), face_center.y - (hh * 0.1F)};
    const Vec2 eye_at = face_center + profile.eye;
    bone("jaw", head, jaw_at, 0);
    bone("eye", head, eye_at, 0);
    std::array<int, 2> upper_arm{};
    std::array<int, 2> lower_arm{};
    std::array<int, 2> hand{};
    std::array<int, 2> fingers{};
    std::array<int, 2> index_finger{};
    std::array<int, 2> thumb{};
    const real_t fr = m.forearm_radius;
    std::array<int, 2> upper_leg{};
    std::array<int, 2> lower_leg{};
    std::array<int, 2> foot{};
    for (const std::size_t side : {std::size_t{0}, std::size_t{1}}) {
        const std::string tag = side == 0 ? "_back" : "_front";
        const int z = side == 0 ? -1 : 1;
        upper_leg[side] = bone("upper_leg" + tag, pelvis, {0.0F, 0.0F}, side == 0 ? -1 : 0);
        lower_leg[side] =
            bone("lower_leg" + tag, upper_leg[side], {0.0F, -m.upper_leg}, side == 0 ? -1 : 0);
        foot[side] = bone("foot" + tag, lower_leg[side], {0.0F, -m.lower_leg}, side == 0 ? -1 : 0);
        upper_arm[side] =
            bone("upper_arm" + tag, chest, {0.0F, m.shoulder - m.waist - (0.025F * s)}, z);
        lower_arm[side] = bone("lower_arm" + tag, upper_arm[side], {0.0F, -m.upper_arm}, z);
        hand[side] = bone("hand" + tag, lower_arm[side], {0.0F, -m.lower_arm}, z);
        // The fingers from the palm's end, the index before the rest, and the thumb.
        fingers[side] = bone("fingers" + tag, hand[side], {-fr * 0.15F, -m.hand * 0.42F}, z);
        index_finger[side] = bone("index" + tag, hand[side], {fr * 0.55F, -m.hand * 0.42F}, z);
        thumb[side] = bone("thumb" + tag, hand[side], {fr * 0.8F, -m.hand * 0.12F}, z);
    }
    // The thumb leans forward from its base.
    const auto thumb_points = [&](real_t grow) {
        std::vector<Vec2> points = capsule_points(m.hand * 0.36F, (fr * 0.3F) + grow);
        const auto [c, sn] = slash::cos_sin(kPi * 0.2F);
        for (Vec2& point : points) {
            point = {(point.x * c) - (point.y * sn), (point.x * sn) + (point.y * c)};
        }
        return points;
    };

    ShapeSink sink{bones, {}};
    for (std::size_t i = 0; i < bones.size(); ++i) {
        sink.index[bones[i].name] = static_cast<int>(i);
    }
    const auto name = [&](int index) -> std::string_view {
        return bones[static_cast<std::size_t>(index)].name;
    };
    const Vec4 skin = recipe.body.skin;
    const Vec4 far_skin = darker(skin, 0.82F);
    // A hand's palm, fingers and thumb, grown by grow for a glove.
    const auto add_hand = [&](std::size_t side, real_t grow, Vec4 tone) {
        sink.add(name(hand[side]),
                 ellipse_points({0.0F, -m.hand * 0.25F}, (fr * 1.1F) + grow,
                                (m.hand * 0.28F) + grow, 10),
                 tone);
        sink.add(name(fingers[side]), capsule_points(m.hand * 0.45F, (fr * 0.55F) + grow), tone);
        sink.add(name(index_finger[side]), capsule_points(m.hand * 0.48F, (fr * 0.3F) + grow),
                 tone);
        sink.add(name(thumb[side]), thumb_points(grow), tone);
    };
    // The body.
    for (const std::size_t side : {std::size_t{0}, std::size_t{1}}) {
        const Vec4 tone = side == 0 ? far_skin : skin;
        sink.add(name(upper_leg[side]), capsule_points(m.upper_leg, m.thigh_radius), tone);
        sink.add(name(lower_leg[side]), capsule_points(m.lower_leg, m.calf_radius), tone);
        sink.add(name(foot[side]),
                 quad({-m.calf_radius, 0.0F}, {m.foot_length * 0.8F, -m.ankle * 0.4F},
                      {m.foot_length * 0.8F, -m.ankle}, {-m.calf_radius, -m.ankle}),
                 tone);
        sink.add(name(upper_arm[side]), capsule_points(m.upper_arm, m.arm_radius), tone);
        sink.add(name(lower_arm[side]), capsule_points(m.lower_arm, m.forearm_radius), tone);
        add_hand(side, 0.0F, tone);
    }
    sink.add("pelvis",
             quad({-m.hip_depth * 1.1F, 0.04F * s}, {m.hip_depth, 0.04F * s},
                  {m.hip_depth * 0.9F, -0.06F * s}, {-m.hip_depth, -0.06F * s}),
             skin);
    const real_t torso = m.shoulder - m.waist;
    sink.add("chest",
             quad({-m.hip_depth, 0.0F}, {m.hip_depth * 0.95F, 0.0F},
                  {m.chest_depth * 1.15F, torso * 0.7F}, {-m.chest_depth, torso}),
             skin);
    sink.add("chest",
             quad({-m.chest_depth, torso * 0.65F}, {m.chest_depth * 1.15F, torso * 0.65F},
                  {m.chest_depth * 0.6F, torso}, {-m.chest_depth, torso}),
             skin);
    // The head: the neck, the skull and the face, facing +x.
    sink.add("head",
             quad({-m.neck_radius, -0.01F * s}, {m.neck_radius, -0.01F * s},
                  {m.neck_radius, neck + (0.02F * s)}, {-m.neck_radius, neck + (0.02F * s)}),
             skin);
    // The skull and face from the lips' seam up and over the crown, back down to the hinge, and
    // the chin from under it up to the seam on the jaw, so the mouth opens between them.
    const std::vector<Vec2>& outline = profile.points;
    std::vector<Vec2> skull;
    skull.reserve(outline.size() - profile.mouth_index + 1);
    for (std::size_t i = profile.mouth_index; i < outline.size(); ++i) {
        skull.push_back(face_center + outline[i]);
    }
    skull.push_back(jaw_at);
    sink.add("head", std::move(skull), skin);
    // The cheek behind the mouth, under the jaw while it is shut: a fan from the jaw's hinge
    // down to its widest open, so no gap shows as it turns.
    {
        const Vec2 reach = (face_center + profile.points[profile.mouth_index]) - jaw_at;
        constexpr int kSteps = 6;
        const auto arc = [&](int k, real_t share) {
            const Vec2f turn = cos_sin(-0.5F * static_cast<float>(k) / kSteps);
            return jaw_at + (Vec2{(reach.x * turn.x) - (reach.y * turn.y),
                                  (reach.x * turn.y) + (reach.y * turn.x)} *
                             share);
        };
        std::vector<Vec2> cheek{jaw_at};
        std::vector<Vec2> inside;
        for (int k = 0; k <= kSteps; ++k) {
            cheek.push_back(arc(k, 0.8F));
            inside.push_back(arc(k, 0.78F));
        }
        for (int k = kSteps; k >= 0; --k) {
            inside.push_back(arc(k, 0.98F));
        }
        sink.add("head", std::move(cheek), skin);
        // The mouth's dark between the cheek and the lips.
        sink.add("head", std::move(inside), {0.25F, 0.08F, 0.08F, 1.0F});
    }
    const real_t ears = recipe.face.ears * (1.0F + (0.25F * recipe.face.control("ears.size")));
    sink.add("head",
             ellipse_points(face_center + profile.ear - Vec2{hr * 0.1F, 0.0F}, 0.012F * ears * s,
                            0.022F * ears * s, 10),
             darker(skin, 0.9F));
    // The skin's marks on the side the profile shows: those over the head before the eye, those
    // below the lips' seam on the jaw after the chin.
    const std::vector<FaceMarkShape> marks = face_marks_2d(recipe.face, character_head(m));
    for (const FaceMarkShape& mark : marks) {
        if (!mark.on_jaw) {
            std::vector<Vec2> points = mark.points;
            for (Vec2& point : points) {
                point = point + face_center;
            }
            sink.add("head", std::move(points), mark.color);
        }
    }
    const real_t eye = profile.eye_radius;
    // The eye, its white and iris narrowed as its lids close.
    const real_t open = std::max<real_t>(profile.eye_open, 0.06F);
    sink.add("head", ellipse_points(eye_at, eye, eye * 1.2F * open, 10),
             {0.95F, 0.95F, 0.95F, 1.0F});
    sink.add(
        "eye",
        ellipse_points({0.0F, 0.0F}, eye * 0.55F, eye * 0.8F * std::min<real_t>(open, 1.0F), 8),
        recipe.face.eyes);
    if (recipe.face.brows.thickness > 0.0F) {
        const Vec4 brows = recipe.face.brows.color.w > 0.0F ? recipe.face.brows.color
                                                            : darker(recipe.hair.color, 0.8F);
        sink.add("head",
                 ellipse_points(face_center + profile.brow - Vec2{hr * 0.1F, -hh * 0.01F},
                                hr * 0.13F, hh * (0.015F + (0.03F * recipe.face.brows.thickness)),
                                10),
                 brows);
    }
    // The mouth: its inside on the head under the seam, which shows as the jaw opens, the upper
    // lip, then the chin and lower lip on the jaw over it.
    const auto on_jaw = [&](Vec2 p) { return Vec2{p.x - jaw_at.x, p.y - jaw_at.y}; };
    const Vec2 seam = face_center + outline[profile.mouth_index];
    sink.add("head",
             ellipse_points(seam - Vec2{hr * 0.22F, hh * 0.08F}, hr * 0.22F, hh * 0.08F, 10),
             {0.25F, 0.08F, 0.08F, 1.0F});
    // A lip: the outline's points from the seam up (or down) by reach, and the same points set
    // back into the face.
    const auto lip = [&](int way, real_t reach) {
        std::vector<Vec2> edge{seam};
        for (std::size_t i = profile.mouth_index;;) {
            if (way > 0 ? i + 1 >= profile.front_count : i == 0) {
                break;
            }
            i = way > 0 ? i + 1 : i - 1;
            const Vec2 p = face_center + outline[i];
            if (std::abs(p.y - seam.y) > reach) {
                break;
            }
            edge.push_back(p);
        }
        if (edge.size() < 2) {
            edge.push_back(seam + Vec2{0.0F, static_cast<real_t>(way) * reach});
        }
        const std::size_t count = edge.size();
        for (std::size_t i = count; i > 0; --i) {
            edge.push_back(edge[i - 1] - Vec2{hr * 0.14F, 0.0F});
        }
        return edge;
    };
    sink.add("head", lip(1, hh * 0.05F * (1.0F + (0.5F * recipe.face.control("lips.upper")))),
             recipe.face.lips);
    std::vector<Vec2> chin{on_jaw(jaw_at)};
    chin.reserve(profile.mouth_index + 2);
    for (std::size_t i = 0; i <= profile.mouth_index; ++i) {
        chin.push_back(on_jaw(face_center + outline[i]));
    }
    sink.add("jaw", std::move(chin), skin);
    std::vector<Vec2> lower =
        lip(-1, hh * 0.06F * (1.0F + (0.5F * recipe.face.control("lips.lower"))));
    for (Vec2& point : lower) {
        point = on_jaw(point);
    }
    sink.add("jaw", std::move(lower), recipe.face.lips);
    for (const FaceMarkShape& mark : marks) {
        if (mark.on_jaw) {
            std::vector<Vec2> points = mark.points;
            for (Vec2& point : points) {
                point = on_jaw(point + face_center);
            }
            sink.add("jaw", std::move(points), mark.color);
        }
    }
    const Vec4 hair = recipe.hair.color;
    if (recipe.face.beard != "none") {
        const real_t reach = recipe.face.beard == "long" ? hh * 0.9F : hh * 0.25F;
        const Vec4 tone = recipe.face.beard == "stubble"
                              ? Vec4{(hair.x + skin.x) * 0.5F, (hair.y + skin.y) * 0.5F,
                                     (hair.z + skin.z) * 0.5F, 1.0F}
                              : hair;
        sink.add("jaw",
                 {on_jaw({face_center.x - (hr * 0.2F), face_center.y - (hh * 0.15F)}),
                  on_jaw({face_center.x + (hr * 0.95F), face_center.y - (hh * 0.4F)}),
                  on_jaw({face_center.x + (hr * 0.8F), face_center.y - hh - reach}),
                  on_jaw({face_center.x + (hr * 0.1F), face_center.y - (hh * 0.85F)})},
                 tone);
    }
    // The hair's shape.
    const std::string_view style = recipe.hair.style;
    if (style != "none") {
        if (style == "mohawk") {
            sink.add("head",
                     quad({face_center.x - (hr * 0.8F), face_center.y + (hh * 0.6F)},
                          {face_center.x + (hr * 0.5F), face_center.y + (hh * 0.85F)},
                          {face_center.x + (hr * 0.3F), face_center.y + (hh * 1.35F)},
                          {face_center.x - (hr * 0.9F), face_center.y + (hh * 1.1F)}),
                     hair);
        } else {
            std::vector<Vec2> cap;
            for (int i = 0; i <= 12; ++i) {
                const auto [c, s2] =
                    slash::cos_sin((kPi * 0.05F) + (kPi * 1.05F * static_cast<float>(i) / 12.0F));
                cap.push_back({face_center.x + (hr * 1.08F * c), face_center.y + (hh * 1.1F * s2)});
            }
            cap.push_back({face_center.x - (hr * 1.05F), face_center.y - (hh * 0.3F)});
            cap.push_back({face_center.x - (hr * 0.6F), face_center.y + (hh * 0.1F)});
            sink.add("head", std::move(cap), hair);
            const real_t hang = recipe.hair.length * 0.35F * s;
            if (style == "long") {
                sink.add("head",
                         quad({face_center.x - (hr * 1.1F), face_center.y + (hh * 0.4F)},
                              {face_center.x - (hr * 0.4F), face_center.y + (hh * 0.4F)},
                              {face_center.x - (hr * 0.5F), face_center.y - hh - hang},
                              {face_center.x - (hr * 1.15F), face_center.y - hh - hang}),
                         hair);
            } else if (style == "ponytail") {
                std::vector<Vec2> tail = capsule_points(hang + hh, 0.02F * s);
                for (Vec2& point : tail) {
                    point = {point.x + face_center.x - (hr * 1.15F),
                             point.y + face_center.y + (hh * 0.5F)};
                }
                sink.add("head", std::move(tail), hair);
            } else if (style == "bun") {
                sink.add("head",
                         ellipse_points({face_center.x - (hr * 0.9F), face_center.y + (hh * 0.9F)},
                                        hr * 0.45F, hr * 0.45F, 12),
                         hair);
            }
        }
    }
    // The clothing, from the skin out.
    for (std::size_t g = 0; g < recipe.clothing.size(); ++g) {
        const Garment& garment = recipe.clothing[g];
        const real_t out = garment_offset(recipe, g);
        const Vec4 near_color = garment.color;
        const Vec4 far_color = darker(garment.color, 0.82F);
        for (const Covering& cover : garment_coverage(garment)) {
            const auto along = [&](std::string_view part, real_t length, real_t radius,
                                   Vec4 color) {
                std::vector<Vec2> points =
                    capsule_points(length * cover.to, radius + out, length * cover.from);
                sink.add(part, std::move(points), color);
            };
            for (const std::size_t side : {std::size_t{0}, std::size_t{1}}) {
                const Vec4 color = side == 0 ? far_color : near_color;
                switch (cover.region) {
                case Region::UpperArms:
                    along(name(upper_arm[side]), m.upper_arm, m.arm_radius, color);
                    break;
                case Region::LowerArms:
                    along(name(lower_arm[side]), m.lower_arm, m.forearm_radius, color);
                    break;
                case Region::Hands:
                    add_hand(side, out, color);
                    break;
                case Region::UpperLegs:
                    along(name(upper_leg[side]), m.upper_leg, m.thigh_radius, color);
                    break;
                case Region::LowerLegs:
                    along(name(lower_leg[side]), m.lower_leg, m.calf_radius, color);
                    break;
                case Region::Feet:
                    sink.add(name(foot[side]),
                             quad({-m.calf_radius - out, out},
                                  {(m.foot_length * 0.85F) + out, -m.ankle * 0.35F},
                                  {(m.foot_length * 0.85F) + out, -m.ankle - (0.2F * out)},
                                  {-m.calf_radius - out, -m.ankle - (0.2F * out)}),
                             color);
                    break;
                case Region::Shoulders:
                    sink.add(
                        name(upper_arm[side]),
                        ellipse_points({0.0F, 0.0F}, m.arm_radius * 1.6F, m.arm_radius * 1.3F, 12),
                        darker(color, 0.95F));
                    break;
                default:
                    break;
                }
                if (cover.region != Region::UpperArms && cover.region != Region::LowerArms &&
                    cover.region != Region::Hands && cover.region != Region::UpperLegs &&
                    cover.region != Region::LowerLegs && cover.region != Region::Feet &&
                    cover.region != Region::Shoulders) {
                    break; // the rest are on the body, not on a side
                }
            }
            switch (cover.region) {
            case Region::Torso:
                sink.add("chest",
                         quad({-m.hip_depth - out, -0.02F * s},
                              {(m.hip_depth * 0.95F) + out, -0.02F * s},
                              {(m.chest_depth * 1.15F) + out, torso * 0.7F},
                              {-m.chest_depth - out, torso + (0.5F * out)}),
                         near_color);
                sink.add("chest",
                         quad({-m.chest_depth - out, torso * 0.65F},
                              {(m.chest_depth * 1.15F) + out, torso * 0.65F},
                              {(m.chest_depth * 0.6F) + out, torso + (0.5F * out)},
                              {-m.chest_depth - out, torso + (0.5F * out)}),
                         near_color);
                break;
            case Region::Pelvis:
                sink.add("pelvis",
                         quad({(-m.hip_depth * 1.1F) - out, (0.06F * s) + out},
                              {m.hip_depth + out, (0.06F * s) + out},
                              {(m.hip_depth * 0.95F) + out, -0.08F * s},
                              {-m.hip_depth - out, -0.08F * s}),
                         near_color);
                break;
            case Region::Skirt: {
                const real_t hem = (m.hip - m.ankle) * cover.to;
                const real_t flare = (m.hip_depth * 1.2F) + out + (0.1F * s * cover.to);
                sink.add("pelvis",
                         quad({-m.hip_depth - out, 0.06F * s}, {m.hip_depth + out, 0.06F * s},
                              {flare, -hem}, {-flare, -hem}),
                         near_color);
                break;
            }
            case Region::Cape: {
                const real_t hem = (m.shoulder - m.ankle) * cover.to;
                std::vector<Vec2> cape =
                    quad({-m.chest_depth - out, torso}, {-m.chest_depth * 0.2F, torso},
                         {(-m.chest_depth * 1.4F) - (0.05F * s), torso - hem},
                         {(-m.chest_depth * 2.0F) - (0.08F * s), torso - hem});
                // Behind everything else of the chest: drawn first.
                CutoutBone& on = bones[static_cast<std::size_t>(chest)];
                on.shapes.insert(on.shapes.begin(),
                                 {.points = std::move(cape), .color = darker(near_color, 0.85F)});
                break;
            }
            case Region::Belt:
                sink.add("pelvis",
                         quad({-m.hip_depth - out, 0.075F * s}, {m.hip_depth + out, 0.075F * s},
                              {m.hip_depth + out, 0.045F * s}, {-m.hip_depth - out, 0.045F * s}),
                         near_color);
                break;
            case Region::Plate:
                sink.add("chest",
                         quad({-m.chest_depth - out, torso * 0.3F},
                              {(m.chest_depth * 1.3F) + out, torso * 0.3F},
                              {(m.chest_depth * 1.2F) + out, torso}, {-m.chest_depth - out, torso}),
                         near_color);
                break;
            case Region::Hat:
                sink.add("head",
                         quad({face_center.x - (hr * 1.5F), face_center.y + (hh * 0.7F)},
                              {face_center.x + (hr * 1.5F), face_center.y + (hh * 0.7F)},
                              {face_center.x + (hr * 1.5F), face_center.y + (hh * 0.8F)},
                              {face_center.x - (hr * 1.5F), face_center.y + (hh * 0.8F)}),
                         near_color);
                sink.add("head",
                         quad({face_center.x - (hr * 0.95F), face_center.y + (hh * 0.8F)},
                              {face_center.x + (hr * 0.95F), face_center.y + (hh * 0.8F)},
                              {face_center.x + (hr * 0.8F), face_center.y + (hh * 1.5F)},
                              {face_center.x - (hr * 0.8F), face_center.y + (hh * 1.5F)}),
                         near_color);
                break;
            case Region::Hood:
            case Region::Helmet: {
                std::vector<Vec2> cover_points;
                const bool hood = cover.region == Region::Hood;
                for (int i = 0; i <= 14; ++i) {
                    const float from = hood ? 0.15F : 0.0F;
                    const auto [c, s2] = slash::cos_sin(
                        (kPi * from) + (kPi * (1.2F - from) * static_cast<float>(i) / 14.0F));
                    cover_points.push_back({face_center.x + ((hr + out) * 1.15F * c),
                                            face_center.y + ((hh + out) * 1.12F * s2)});
                }
                cover_points.push_back({face_center.x - (hr * 0.4F), face_center.y - hh});
                if (hood) {
                    cover_points.push_back({face_center.x + (hr * 0.3F), face_center.y});
                }
                sink.add("head", std::move(cover_points), near_color);
                break;
            }
            case Region::Scarf:
                sink.add("head",
                         quad({-m.neck_radius - out, 0.0F}, {m.neck_radius + out, 0.0F},
                              {m.neck_radius + out, neck * 0.8F},
                              {-m.neck_radius - out, neck * 0.8F}),
                         near_color);
                break;
            default:
                break;
            }
        }
    }
    return bones;
}

Result<std::shared_ptr<const CharacterRecipe>> load_character(const World& world,
                                                              std::string_view path) {
    if (!is_character_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) + "\" is not a .character.json file");
    }
    asset::Assets* assets = asset::assets_of(world.ecs());
    const FileReader& reader = world.file_reader();
    if (assets == nullptr) {
        if (!reader) {
            return make_error(ErrorCode::PlatformFailure,
                              "the world has no files to read characters from");
        }
        auto bytes = reader(path);
        if (!bytes) {
            return bytes.error();
        }
        auto doc = json::parse(bytes.value());
        if (!doc) {
            return doc.error();
        }
        auto recipe = parse_character(doc.value(), reader);
        if (!recipe) {
            return recipe.error();
        }
        return std::shared_ptr<const CharacterRecipe>(
            std::make_shared<const CharacterRecipe>(std::move(recipe).value()));
    }
    // The model type loads .character.json files as models (slash/scene3d/character.hpp), so
    // the recipe is read as a watched file, and parsed again only when a file of it changed.
    const auto* holder = world.ecs().ctx().find<CharacterCacheHolder>();
    CharacterCache* cache = holder != nullptr ? holder->get() : nullptr;
    std::unique_lock<std::mutex> lock;
    if (cache != nullptr) {
        lock = std::unique_lock<std::mutex>(cache->mutex);
        if (const auto found = cache->recipes.find(path); found != cache->recipes.end()) {
            const bool same = std::ranges::all_of(found->second.files, [&](const auto& file) {
                auto text = assets->read(file.first, "character");
                return text && text.value() == file.second;
            });
            if (same) {
                return found->second.recipe;
            }
        }
    }
    std::vector<std::pair<std::string, std::string>> files;
    const FileReader through_assets = [assets,
                                       &files](std::string_view file) -> Result<std::string> {
        auto text = assets->read(file, "character");
        if (text) {
            files.emplace_back(std::string(file), text.value());
        }
        return text;
    };
    auto bytes = through_assets(path);
    if (!bytes) {
        return bytes.error();
    }
    auto doc = json::parse(bytes.value());
    if (!doc) {
        return doc.error();
    }
    auto recipe = parse_character(doc.value(), through_assets);
    if (!recipe) {
        return recipe.error();
    }
    auto shared = std::make_shared<const CharacterRecipe>(std::move(recipe).value());
    if (cache != nullptr) {
        cache->recipes[std::string(path)] = {.files = std::move(files), .recipe = shared};
    }
    return std::shared_ptr<const CharacterRecipe>(shared);
}

void add_character_system(World& world) {
    detail::prepare_creature_cutouts(world);
    if (world.ecs().ctx().find<CharacterCacheHolder>() == nullptr) {
        world.ecs().ctx().emplace<CharacterCacheHolder>(std::make_shared<CharacterCache>());
    }
    if (world.ecs().ctx().find<CutoutStateHolder>() != nullptr) {
        return;
    }
    auto state = std::make_shared<CutoutState>();
    world.ecs().ctx().emplace<CutoutStateHolder>(state);
    world.add_reset([](World& w) {
        if (auto* held = w.ecs().ctx().find<CutoutStateHolder>(); held != nullptr) {
            (*held)->built.clear();
            (*held)->warned.clear();
            (*held)->posed.clear();
        }
    });
    world.add_system(
        "character_2d",
        [state](World& w, double /*seconds*/) {
            std::vector<entt::entity> characters;
            for (const entt::entity entity : w.ecs().view<const Character2D>()) {
                characters.push_back(entity);
            }
            bool looking = false;
            for (const entt::entity entity : characters) {
                run_character(w, entity, *state);
                looking = looking || w.ecs().get<const Character2D>(entity).look_at != entt::null;
            }
            const std::optional<Tree2D> tree =
                looking ? std::optional<Tree2D>(std::in_place, w) : std::nullopt;
            for (const entt::entity entity : characters) {
                pose_character(w, entity, *state, tree ? &*tree : nullptr);
            }
            std::erase_if(state->built, [&](const auto& e) {
                return !w.valid(e.first) || !w.ecs().all_of<Character2D>(e.first);
            });
            std::erase_if(state->posed, [&](const auto& e) {
                return !w.valid(e.first) || !w.ecs().all_of<Character2D>(e.first);
            });
            std::erase_if(state->warned, [&](const auto& e) { return !w.valid(e.first); });
            detail::keep_creature_cutouts(w);
        },
        {.doc = "Keeps each Character2D's and Creature2D's cut-out: a child per bone with its "
                "Transform2D and a Polygon2D of what its recipe draws there.",
         .priority = 880});
}

Vec3 oklab(Vec4 rgb) {
    const auto linear = [](float c) {
        c = std::clamp(c, 0.0F, 1.0F);
        return c <= 0.04045F ? c / 12.92F : slash::exp(2.4F * slash::ln((c + 0.055F) / 1.055F));
    };
    const float r = linear(rgb.x);
    const float g = linear(rgb.y);
    const float b = linear(rgb.z);
    const auto cube_root = [](float v) {
        return v <= 0.0F ? 0.0F : slash::exp(slash::ln(v) / 3.0F);
    };
    const float l = cube_root((0.4122214708F * r) + (0.5363325363F * g) + (0.0514459929F * b));
    const float m = cube_root((0.2119034982F * r) + (0.6806995451F * g) + (0.1073969566F * b));
    const float s = cube_root((0.0883024619F * r) + (0.2817188376F * g) + (0.6299787005F * b));
    return {(0.2104542553F * l) + (0.7936177850F * m) - (0.0040720468F * s),
            (1.9779984951F * l) - (2.4285922050F * m) + (0.4505937099F * s),
            (0.0259040371F * l) + (0.7827717662F * m) - (0.8086757660F * s)};
}

float color_difference(Vec4 a, Vec4 b) {
    const Vec3 x = oklab(a);
    const Vec3 y = oklab(b);
    const Vec3f d = to_float(x - y);
    return 100.0F * std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
}

namespace {

constexpr float kRadians = 0.017453292519943295F;
// The arms hang half as far out in the cycles as at rest.
constexpr float kCycleArmOut = 0.5F * kRestArmOut;
// The hips sink this share of the height at each contact of the walk.
constexpr float kHipDipShare = 0.02F;

// The sine and cosine of a share of a loop (1 is a whole turn).
struct Wave {
    float sin = 0.0F;
    float cos = 0.0F;
};
Wave wave(float phase) {
    const Vec2f cs = cos_sin(phase * 6.2831853F);
    return {.sin = cs.y, .cos = cs.x};
}

// Angles are worked out in degrees and turned to radians once, in the same order everywhere.
float swing_of(float degrees) {
    return degrees * kRadians;
}

CycleAngles idle_angles(float phase) {
    // The spine and chest breathe 2 degrees back and forth; the arms sway 2 degrees about
    // hanging 6 degrees out, as the chest rises.
    const Wave w = wave(phase);
    CycleAngles angles;
    angles.spine = swing_of(-2.0F * w.sin);
    for (CycleSide* side : {&angles.left, &angles.right}) {
        side->arm_out = kCycleArmOut + swing_of(2.0F * w.sin);
    }
    return angles;
}

CycleAngles walk_angles(float phase) {
    // The left leg is farthest forward a quarter of the way through; the right is half a loop
    // behind, and each arm swings against the leg on its side. A knee bends back 0 to 40 degrees
    // while its leg swings forward, so the foot clears the ground.
    const Wave w = wave(phase);
    CycleAngles angles;
    const auto fill = [&](CycleSide& side, float sign) {
        side.upper_leg = swing_of(sign * 25.0F * w.sin);
        side.lower_leg = -swing_of(40.0F * std::max(0.0F, sign * w.cos));
        side.upper_arm = swing_of(-sign * 20.0F * w.sin);
        side.arm_out = kCycleArmOut;
    };
    fill(angles.left, 1.0F);
    fill(angles.right, -1.0F);
    // The hips sink at each contact (a quarter and three quarters through) and rise to their
    // rest as the legs pass.
    angles.hip_dip = kHipDipShare * (0.5F * (wave(phase * 2.0F).cos - 1.0F));
    return angles;
}

} // namespace

float cycle_length(std::string_view clip) {
    if (clip == "idle") {
        return 2.0F;
    }
    return clip == "walk" ? 1.0F : 0.0F;
}

std::optional<CycleAngles> cycle_angles(std::string_view clip, float phase) {
    if (clip == "idle") {
        return idle_angles(phase);
    }
    if (clip == "walk") {
        return walk_angles(phase);
    }
    return std::nullopt;
}

std::vector<CutoutPose> cutout_cycle(const CharacterRecipe& recipe, std::string_view clip,
                                     float time) {
    const float length = cycle_length(clip);
    if (length <= 0.0F) {
        return {};
    }
    // The two keys the time falls between, and how far along the line between them; a time that
    // isn't finite counts as 0.
    const float phase = std::isfinite(time) ? time / length : 0.0F;
    const float at = (phase - std::floor(phase)) * static_cast<float>(kCycleKeys);
    const float key = std::floor(at);
    const float along = at - key;
    const int first = static_cast<int>(key) % kCycleKeys;
    const int second = (first + 1) % kCycleKeys;
    const auto keyed = [&](int k) {
        return cycle_angles(clip, static_cast<float>(k) / static_cast<float>(kCycleKeys))
            .value_or(CycleAngles{});
    };
    const CycleAngles a = keyed(first);
    const CycleAngles b = keyed(second);
    const auto line = [along](float from, float to) { return from + ((to - from) * along); };
    const float height = character_measures(recipe).top;
    std::vector<CutoutPose> poses;
    poses.push_back({.bone = "pelvis",
                     .rotation = 0.0F,
                     .offset = {0.0F, line(a.hip_dip, b.hip_dip) * height}});
    // The spine and the chest above it, both turning, are the cut-out's one chest.
    poses.push_back({.bone = "chest", .rotation = 2.0F * line(a.spine, b.spine), .offset = {}});
    // Seen from the model's right side: the near limbs are its right ones, the far its left.
    const auto limbs = [&](std::string_view tag, bool left) {
        const CycleSide& from = left ? a.left : a.right;
        const CycleSide& to = left ? b.left : b.right;
        const std::string name(tag);
        poses.push_back({.bone = "upper_leg" + name,
                         .rotation = line(from.upper_leg, to.upper_leg),
                         .offset = {}});
        poses.push_back({.bone = "lower_leg" + name,
                         .rotation = line(from.lower_leg, to.lower_leg),
                         .offset = {}});
        poses.push_back({.bone = "upper_arm" + name,
                         .rotation = line(from.upper_arm, to.upper_arm),
                         .offset = {}});
        // The forearm hangs from the arm, as in 3D.
        poses.push_back({.bone = "lower_arm" + name, .rotation = 0.0F, .offset = {}});
    };
    limbs("_back", true);
    limbs("_front", false);
    return poses;
}

} // namespace slash::world
