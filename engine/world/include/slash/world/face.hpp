#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kFaceSuffix = ".face.json";

[[nodiscard]] bool is_face_path(std::string_view path);

struct FaceControl {
    std::string_view name;
    std::string_view doc;
};
[[nodiscard]] const std::vector<FaceControl>& face_controls();
[[nodiscard]] std::optional<std::size_t> face_control_index(std::string_view name);

struct FaceSliderDef {
    std::string_view name;
    std::string_view family;
    std::string_view unit;
};
[[nodiscard]] const std::vector<FaceSliderDef>& face_sliders();
[[nodiscard]] std::optional<std::size_t> face_slider_index(std::string_view name);
[[nodiscard]] std::optional<std::string_view> face_slider_alias(std::string_view control);
[[nodiscard]] std::vector<std::string_view> face_slider_alias_targets(std::string_view control);

[[nodiscard]] const std::vector<std::string_view>& face_landmark_names();
[[nodiscard]] const std::vector<std::string_view>& standard_landmark_names();

struct FaceCarve {
    std::string kind = "dent";
    std::string at = "cheek_left";
    Vec2 offset;
    float radius = 0.06F;
    float depth = 0.5F;
    float length = 0.0F;
    float angle = 0.0F;
    bool mirror = false;
};

struct FaceBrows {
    Vec4 color{0.0F, 0.0F, 0.0F, 0.0F};
    float thickness = 0.5F;
    std::string shape = "soft";
};

struct FaceMark {
    std::string kind = "mole";
    std::string at = "cheek_left";
    Vec2 offset;
    float size = 0.0F;
    float length = 0.0F;
    float angle = 0.0F;
    Vec4 color{0.0F, 0.0F, 0.0F, 0.0F};
    float amount = 1.0F;
    float age = 0.0F;
    std::string pattern;
    bool mirror = false;
    std::uint32_t seed = 0;
};

struct FaceSkin {
    float pores = -1.0F;
    float wrinkles = 0.0F;
    float blotches = -1.0F;
    float oil = -1.0F;
    std::uint32_t resolution = 0;
};

struct FaceDrag {
    std::string landmark;
    Vec3 offset_mm;
};

struct FaceMaps {
    std::string albedo;
    std::string normal;
    std::string roughness;
    std::string scatter;
    std::string cavity;
    std::string displacement;
};

struct FaceTone {
    float melanin = 0.25F;
    float eumelanin = 0.7F;
    float blood = 0.5F;
};

struct FaceIris {
    float pupil = 0.35F;
    float limbal_ring = 0.6F;
    float veins = 0.3F;
    std::string texture;
    std::string sclera_texture;
};

struct FaceLashes {
    float length_mm = 9.0F;
    float curl = 0.4F;
    float clumping = 0.3F;
    float density = 1.0F;
};

struct CharacterFace {
    std::string head = "procedural";
    std::string baked;
    std::string shape_space;
    std::vector<std::pair<std::string, float>> identity;
    std::vector<std::pair<std::string, float>> regions;
    std::vector<FaceDrag> drags;
    std::string sculpt;
    FaceMaps maps;
    FaceTone tone;
    float age = 35.0F;
    FaceIris iris;
    FaceLashes lashes;
    Vec4 eyes{0.3F, 0.22F, 0.12F, 1.0F};
    float eye_size = 1.0F;
    float eye_spacing = 1.0F;
    float nose = 1.0F;
    float ears = 1.0F;
    Vec4 lips{0.7F, 0.42F, 0.38F, 1.0F};
    std::string beard = "none";
    std::string style = "realistic";
    std::vector<float> controls;
    std::vector<FaceCarve> carves;
    FaceBrows brows;
    FaceSkin skin;
    std::vector<FaceMark> marks;
    float asymmetry = 0.0F;
    std::uint32_t seed = 0;
    std::vector<std::string> warnings;

    [[nodiscard]] float control(std::size_t index) const;
    [[nodiscard]] float control(std::string_view name) const;
};

[[nodiscard]] json::Value face_schema();
[[nodiscard]] json::Value inline_face_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_face(const json::Value& doc);
[[nodiscard]] std::vector<json::ValidationError>
validate_face_semantics(const json::Value& doc, std::string_view prefix = "");

[[nodiscard]] Result<CharacterFace> parse_face(const json::Value& doc, const FileReader& read_file);

struct HeadShape {
    Vec3 center;
    Vec3 radii{0.1F, 0.12F, 0.11F};
};

struct FaceEyes {
    Vec3 left;
    Vec3 right;
    real_t radius = 0.0F;
};
[[nodiscard]] FaceEyes face_eyes(const CharacterFace& face, const HeadShape& head);
[[nodiscard]] real_t face_mouth(const CharacterFace& face, const HeadShape& head);

enum class FaceArea : std::uint8_t { Skin, Lips, Brows, Mouth, Hidden };

struct FaceLandmark {
    std::string_view name;
    Vec3 position;
    Vec3 normal;
};

struct SculptedHead {
    std::size_t rings = 0;
    std::size_t segments = 0;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec3> directions;
    std::vector<Vec2> uvs;
    std::vector<std::uint32_t> indices;
    std::vector<FaceArea> areas;
    std::vector<std::uint8_t> bearded;
    std::vector<std::uint8_t> seam;
    std::vector<FaceLandmark> landmarks;
    FaceEyes eyes;
    real_t mouth = 0.0F;
    bool flat = false;
};
[[nodiscard]] SculptedHead sculpt_head(const CharacterFace& face, const HeadShape& head);

[[nodiscard]] const std::vector<std::string_view>& face_expression_names();
[[nodiscard]] std::optional<std::size_t> face_expression_index(std::string_view name);

[[nodiscard]] std::vector<std::vector<Vec3>>
face_expressions(const CharacterFace& face, const HeadShape& head, const SculptedHead& sculpt);

[[nodiscard]] Vec3 face_jaw_offset(const CharacterFace& face, const HeadShape& head,
                                   std::size_t expression, Vec3 point);

struct FaceSkinMaps {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> albedo;
    std::vector<std::uint8_t> normal;
    std::vector<std::uint8_t> roughness;
};
[[nodiscard]] FaceSkinMaps face_skin_maps(const CharacterFace& face, const HeadShape& head,
                                          Vec4 skin);

struct FaceMarkShape {
    std::vector<Vec2> points;
    Vec4 color;
    bool on_jaw = false;
};
[[nodiscard]] std::vector<FaceMarkShape> face_marks_2d(const CharacterFace& face,
                                                       const HeadShape& head);

struct FaceProfile {
    std::vector<Vec2> points;
    std::size_t front_count = 0;
    std::size_t mouth_index = 0;
    Vec2 eye;
    real_t eye_radius = 0.0F;
    Vec2 brow;
    Vec2 ear;
    real_t eye_open = 1.0F;
};
[[nodiscard]] FaceProfile face_profile(const CharacterFace& face, const HeadShape& head,
                                       std::span<const float> expressions = {});

}
