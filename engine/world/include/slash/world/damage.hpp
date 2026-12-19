#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kDamageSuffix = ".damage.json";

[[nodiscard]] bool is_damage_path(std::string_view path);

struct DamageState {
    float below = 0.5F;
    bool tinted = false;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    std::string material;
    std::string mesh;
};

struct FractureSettings {
    std::string pattern = "voronoi";
    int pieces = 8;
    std::uint32_t seed = 0;
    int levels = 1;
    int level_pieces = 4;
    float fine = 0.0F;
    float min_size = 0.0F;
};

struct DebrisSettings {
    float lifetime = 0.0F;
    float push = 0.0F;
};

struct DeformSettings {
    float dent = 0.0F;
    float dent_radius = 0.25F;
    float max_dent = 0.1F;
    float hole = 0.0F;
    float max_hole = 0.1F;
    float carve = 0.0F;
    float max_carve = 1.0F;
    float crater_depth = 0.4F;
};

struct ParticleEffect {
    int amount = 0;
    float lifetime = 1.0F;
    float speed = 2.0F;
    float spread = 180.0F;
    float size = 0.05F;
    float gravity = 1.0F;
    Vec4 color{0.5F, 0.5F, 0.5F, 1.0F};
};

struct DecalEffect {
    std::string texture;
    float size = 0.5F;
    float lifetime = 0.0F;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
};

struct SoundEffect {
    std::string stream;
    float volume_db = 0.0F;
    float pitch_scale = 1.0F;
    std::string bus = "Master";
    float lifetime = 3.0F;
};

struct EffectSet {
    ParticleEffect debris;
    ParticleEffect dust;
    DecalEffect decal;
    SoundEffect sound;
    std::string vfx;
    [[nodiscard]] bool empty() const {
        return debris.amount <= 0 && dust.amount <= 0 && decal.texture.empty() &&
               sound.stream.empty() && vfx.empty();
    }
};

struct DamageEffects {
    EffectSet hit;
    EffectSet broken;
    float hit_scale = 20.0F;
};

struct DamageProfile {
    std::string name;
    std::string material = "stone";
    float health = 100.0F;
    std::map<std::string, float> resist;
    float impact_threshold = 0.0F;
    float impact_damage = 1.0F;
    std::vector<DamageState> states;
    FractureSettings fracture;
    float density = 2000.0F;
    bool connected = false;
    float strength = 100000.0F;
    float compression = 10.0F;
    std::string anchors = "bottom";
    DebrisSettings debris;
    DeformSettings deform;
    DamageEffects effects;
};

[[nodiscard]] const std::vector<std::string>& damage_kinds();
[[nodiscard]] const std::vector<std::string>& damage_materials();
[[nodiscard]] json::Value damage_material_defaults(std::string_view material);

[[nodiscard]] json::Value damage_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_damage(const json::Value& doc);

[[nodiscard]] Result<json::Value> resolve_damage(const json::Value& doc,
                                                 const FileReader& read_file);
[[nodiscard]] Result<DamageProfile> parse_damage(const json::Value& resolved);

[[nodiscard]] Result<std::shared_ptr<const DamageProfile>>
load_damage(const World& world, std::string_view path, const json::Value& overrides);

[[nodiscard]] float damage_taken(const DamageProfile& profile, float amount, std::string_view kind);
[[nodiscard]] int damage_state(const DamageProfile& profile, float health);

struct FractureSites {
    std::vector<std::array<double, 3>> points;
    std::vector<int> groups;
};
[[nodiscard]] FractureSites fracture_sites(const FractureCut& cut, Vec3 low, Vec3 high, bool flat);

[[nodiscard]] FractureCut damage_cut(const DamageProfile& profile, Vec3 at, int level,
                                     std::uint32_t seed);

struct StressPiece {
    Vec3 center;
    float weight = 0.0F;
    bool anchored = false;
    std::vector<std::pair<std::size_t, float>> links;
};
struct StressResult {
    std::vector<std::pair<std::size_t, std::size_t>> broken;
    std::vector<bool> falls;
    std::vector<float> loads;
};
[[nodiscard]] StressResult settle_stress(const std::vector<StressPiece>& pieces, float strength,
                                         float compression, Vec3 up);

}
