#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

struct VfxCurve;

namespace detail {
[[nodiscard]] std::uint64_t vfx_expression_parse_count() noexcept;
[[nodiscard]] std::uint64_t vfx_json_reflection_count() noexcept;
[[nodiscard]] Result<json::Value> vfx_eval_curve_fast_json(const VfxCurve& curve, float t,
                                                           float length,
                                                           const json::Value& parameters,
                                                           float detail);
}

struct CompiledVfxValue;
struct CompiledCurveTarget;

inline constexpr std::string_view kVfxSuffix = ".vfx.json";
[[nodiscard]] bool is_vfx_path(std::string_view path);

struct VfxKey {
    float time = 0.0F;
    json::Value value;
    std::shared_ptr<const CompiledVfxValue> compiled;
};

struct VfxCurve {
    std::string path;
    std::vector<VfxKey> keys;
    std::string ease = "linear";
    std::shared_ptr<const CompiledCurveTarget> compiled_target;
};

struct VfxLayer {
    std::string name;
    float start = 0.0F;
    float duration = 0.0F;
    json::Value offset;
    json::Value rotation;
    json::Value components;
    std::shared_ptr<const CompiledVfxValue> compiled_offset;
    std::shared_ptr<const CompiledVfxValue> compiled_rotation;
    std::shared_ptr<const CompiledVfxValue> compiled_components;
    std::vector<VfxCurve> curves;
    float detail = 0.0F;
    bool world = false;
};

struct VfxLod {
    float distance = 0.0F;
    float detail = 1.0F;
};

struct VfxBudget {
    int particles = 0;
    int lights = 0;
    int sounds = 0;
    int decals = 0;
    int layers = 0;
};

struct VfxRecipe {
    std::string name;
    std::string dimension = "3d";
    float duration = 1.0F;
    bool loop = false;
    json::Value parameters;
    std::vector<VfxLayer> layers;
    std::vector<VfxLod> lod;
    VfxBudget budget;
};

[[nodiscard]] json::Value vfx_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_vfx(const json::Value& doc);
[[nodiscard]] Result<VfxRecipe> parse_vfx(const json::Value& doc);
[[nodiscard]] Result<std::shared_ptr<const VfxRecipe>> load_vfx(const World& world,
                                                                std::string_view path);

[[nodiscard]] json::Value vfx_parameters(const VfxRecipe& recipe, const json::Value& own);
[[nodiscard]] Result<json::Value> vfx_value(const json::Value& value, const json::Value& parameters,
                                            float detail, const json::Value& extra = {});
[[nodiscard]] Result<json::Value> vfx_components(const VfxLayer& layer,
                                                 const json::Value& parameters, float detail);
[[nodiscard]] Result<json::Value> vfx_curve_value(const VfxCurve& curve, float t, float length,
                                                  const json::Value& parameters, float detail);
[[nodiscard]] float vfx_layer_length(const VfxRecipe& recipe, const VfxLayer& layer);
[[nodiscard]] float vfx_detail(const VfxRecipe& recipe, float distance);

struct VfxCost {
    int particles = 0;
    int lights = 0;
    int sounds = 0;
    int decals = 0;
    int layers = 0;
};
[[nodiscard]] Result<VfxCost> vfx_cost(const VfxRecipe& recipe, const json::Value& parameters,
                                       float detail);
[[nodiscard]] std::vector<std::string> vfx_over_budget(const VfxRecipe& recipe,
                                                       const VfxCost& cost);

void add_vfx_system(World& world);
[[nodiscard]] entt::entity vfx_layer_entity(const World& world, entt::entity effect,
                                            std::string_view layer);
struct CameraShakeOffsets {
    Vec2 camera_3d;
    Vec2 camera_2d;
};
[[nodiscard]] CameraShakeOffsets camera_shake_offsets(const World& world);

using VfxHooks = std::map<std::string, std::string, std::less<>>;
[[nodiscard]] json::Value vfx_hooks_schema();
[[nodiscard]] VfxHooks read_vfx_hooks(const json::Value& doc);
[[nodiscard]] VfxHooks vfx_hooks_of(const World& world, entt::entity entity);
[[nodiscard]] VfxHooks foliage_vfx_hooks(const World& world, std::string_view path);
entt::entity play_vfx(World& world, std::string_view recipe, std::string_view near,
                      std::string_view what, Vec3 position, bool flat);

}
