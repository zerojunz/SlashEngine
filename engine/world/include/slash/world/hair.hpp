#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kGroomSuffix = ".groom.json";

[[nodiscard]] bool is_groom_path(std::string_view path);

struct Groom {
    std::string space = "3d";
    std::string render = "strands";
    int guides = 32;
    float density = 2000.0F;
    int max_strands = 4096;
    int segments = 6;
    float length = 0.1F;
    float length_variation = 0.2F;
    std::string length_map;
    std::string density_map;
    std::string color_map;
    Vec4 root_color{0.2F, 0.13F, 0.08F, 1.0F};
    Vec4 tip_color{0.45F, 0.32F, 0.2F, 1.0F};
    float width = 0.002F;
    float tip_width = 0.0005F;
    float lift = 1.0F;
    Vec3 comb{0.0F, -1.0F, 0.0F};
    float clumping = 0.3F;
    float curl_radius = 0.0F;
    float curl_turns = 0.0F;
    std::uint32_t seed = 0;
    float card_width = 0.02F;
    std::string texture;
    int shell_count = 16;
    float shell_tiling = 8.0F;
    float roughness = 0.45F;
    float anisotropy = 0.8F;
    float specular = 0.5F;
    bool simulate = true;
    float stiffness = 0.5F;
    float tip_stiffness = 0.05F;
    float bend_stiffness = 0.2F;
    float damping = 2.0F;
    float gravity_scale = 1.0F;
    float drag_coefficient = 1.0F;
    float point_radius = 0.002F;
    int precision = 4;

    friend bool operator==(const Groom&, const Groom&) = default;
};

[[nodiscard]] json::Value groom_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_groom(const json::Value& doc);

[[nodiscard]] Result<Groom> parse_groom(const json::Value& doc);

struct LoadedGroom {
    std::shared_ptr<const Groom> groom;
    std::uint64_t version = 0;
};
[[nodiscard]] Result<LoadedGroom> load_groom(const World& world, const std::string& path);
void install_hair(World& world);

struct StrandCollider {
    bool box = false;
    Vec3 a;
    Vec3 b;
    real_t radius = 0.0F;
    Affine3D place;
    Vec3 half;
};

struct Strands {
    int points = 0;
    std::vector<Vec3> previous;
    std::vector<Vec3> current;
    std::vector<Vec3> velocity;
    std::vector<Vec3> targets;
};

struct StrandStep {
    float seconds = 0.0F;
    int steps = 1;
    Vec3 gravity;
    float stiffness = 0.5F;
    float tip_stiffness = 0.05F;
    float bend_stiffness = 0.2F;
    float damping = 0.0F;
    float drag_coefficient = 0.0F;
    real_t point_radius = 0.0F;
    std::function<Vec3(Vec3)> wind;
    std::function<Vec3(Vec3)> force;
    std::span<const StrandCollider> colliders;
};

void step_strands(Strands& strands, int points, const std::vector<Vec3>& targets,
                  const StrandStep& step);

[[nodiscard]] std::vector<StrandCollider>
strand_colliders_3d(const World& world, const Tree3D& tree, entt::entity root);
class Tree2D;
[[nodiscard]] std::vector<StrandCollider>
strand_colliders_2d(const World& world, const Tree2D& tree, entt::entity root);

[[nodiscard]] entt::entity tree_root_3d(const Tree3D& tree, entt::entity entity);
[[nodiscard]] entt::entity tree_root_2d(const Tree2D& tree, entt::entity entity);

struct HairStrands {
    int points = 0;
    std::vector<Vec3> previous;
    std::vector<Vec3> current;
    std::vector<Affine3D> previous_frames;
    std::vector<Affine3D> frames;
};
using HairSource = std::function<const HairStrands*(const World&, entt::entity)>;
void set_hair_source_3d(World& world, HairSource source);
void set_hair_source_2d(World& world, HairSource source);
[[nodiscard]] const HairStrands* hair_strands_3d(const World& world, entt::entity entity);
[[nodiscard]] const HairStrands* hair_strands_2d(const World& world, entt::entity entity);

[[nodiscard]] std::uint32_t hair_hash(std::uint32_t value);
[[nodiscard]] float hair_unit(std::uint32_t hash);

[[nodiscard]] std::shared_ptr<const void> kept_hair_3d(const World& world, std::string_view key);
void keep_hair_3d(const World& world, std::string key, std::shared_ptr<const void> growth);

struct HairGuide2D {
    real_t along = 0.0F;
    Vec2 root;
    Vec2 normal;
    std::vector<Vec2> rest;
};
struct HairStrand2D {
    real_t along = 0.0F;
    Vec2 root;
    std::uint32_t guide = 0;
    float length = 1.0F;
    float phase = 0.0F;
    float clump = 0.0F;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
};
struct HairGrowth2D {
    std::vector<HairGuide2D> guides;
    std::vector<HairStrand2D> strands;
};
struct HairMap {
    const std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    [[nodiscard]] Vec4 at(float u, float v) const;
    [[nodiscard]] bool empty() const noexcept { return pixels == nullptr || width == 0; }
};
[[nodiscard]] HairGrowth2D grow_hair_2d(const Groom& groom, std::span<const Vec2> line,
                                        const HairMap& length_map, const HairMap& density_map,
                                        const HairMap& color_map);

struct HairImage {
    std::shared_ptr<const std::vector<std::uint8_t>> pixels;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t version = 0;
    [[nodiscard]] HairMap map() const {
        return {.pixels = pixels != nullptr ? pixels->data() : nullptr,
                .width = width,
                .height = height};
    }
};
using HairImageReader = std::function<Result<HairImage>(const std::string& path)>;
void set_hair_image_reader(World& world, HairImageReader reader);
[[nodiscard]] Result<HairImage> read_hair_image(const World& world, const std::string& path);

struct HairGrown2D {
    std::shared_ptr<const Groom> groom;
    std::shared_ptr<const HairGrowth2D> growth;
    std::string key;
};
[[nodiscard]] Result<HairGrown2D> hair_growth_2d(const World& world, entt::entity entity);

void follow_guide(std::span<const Vec3> guide, Vec3 offset, float share_of_guide, float clump,
                  real_t curl_radius, float curl_turns, float phase, Vec3 side, bool flat,
                  std::vector<Vec3>& out);

}
