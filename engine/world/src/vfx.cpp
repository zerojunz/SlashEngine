#include "slash/world/vfx.hpp"

#include "hash_math.hpp"
#include "json_fields.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/assert.hpp"
#include "slash/core/expression.hpp"
#include "slash/core/hash.hpp"
#include "slash/core/log.hpp"
#include "slash/world/camera2d.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/creature.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/foliage.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/vehicle.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>

namespace slash::world {

struct CompiledVfxValue {
    enum class Kind : std::uint8_t { Constant, Expr, Array, Object };
    Kind kind = Kind::Constant;
    bool has_expression = false;
    json::Value constant;
    Expression expr;
    std::string raw_expr;
    std::vector<CompiledVfxValue> array;
    std::vector<std::string> object_keys;
    std::vector<CompiledVfxValue> object_values;
};

struct CurveValue {
    enum class Kind : std::uint8_t { Number, Integer, Bool, Vec2, Vec3, Vec4, Json };
    Kind kind = Kind::Json;
    double scalar = 0.0;
    std::int64_t integer = 0;
    bool flag = false;
    std::array<double, 4> vec{};
    json::Value json;

    [[nodiscard]] bool is_numeric() const noexcept {
        return kind == Kind::Number || kind == Kind::Integer;
    }

    [[nodiscard]] double as_double() const noexcept {
        return kind == Kind::Integer ? static_cast<double>(integer) : scalar;
    }

    [[nodiscard]] std::size_t vec_arity() const noexcept {
        switch (kind) {
        case Kind::Vec2:
            return 2;
        case Kind::Vec3:
            return 3;
        case Kind::Vec4:
            return 4;
        default:
            return 0;
        }
    }
};

using DirectCurveSetter = Result<void> (*)(World&, entt::entity, const CurveValue&,
                                           std::string_view field, int channel);

struct CompiledCurveTarget {
    enum class Kind : std::uint8_t { Direct, Fallback, Invalid };
    Kind kind = Kind::Fallback;
    DirectCurveSetter setter = nullptr;
    int channel = -1;
    std::string component;
    std::string field;
    std::vector<std::string> sub_path;
    bool marks_tree3_dirty = false;
    bool marks_tree2_dirty = false;
};

namespace {

using detail::lattice;
using detail::number;

std::atomic<std::uint64_t> g_vfx_expression_parse_count{0};
std::atomic<std::uint64_t> g_vfx_json_reflection_count{0};

Result<Expression> parse_vfx_expression(std::string_view text) {
    g_vfx_expression_parse_count.fetch_add(1, std::memory_order_relaxed);
    return Expression::parse(text);
}

constexpr std::string_view kSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine visual effect",
  "description": "A visual effect as layers on one timeline, after Unreal's Niagara systems: each layer an entity of components (particles, ribbons, mesh particles, flipbooks, decals, lights, sounds, screen flashes, camera shakes) that appears at its start, has fields moved along curves and goes at its end. Any value may be an expression ('=8 * intensity') over the parameters, detail and, in curves, t and life.",
  "type": "object",
  "additionalProperties": false,
  "required": ["format", "layers"],
  "properties": {
    "format": {"const": 1, "description": "Format version. Must be 1."},
    "name": {"type": "string", "description": "What the effect is called."},
    "dimension": {"enum": ["3d", "2d"], "description": "Whether it plays in a 3D world (a VisualEffect3D) or a 2D one (a VisualEffect2D). Default 3d."},
    "duration": {"type": "number", "exclusiveMinimum": 0, "description": "Seconds the effect lasts. Default 1."},
    "loop": {"type": "boolean", "description": "Whether it starts again at its end. Default false."},
    "parameters": {"type": "object", "description": "Parameters by name with their defaults (numbers, booleans, strings or arrays such as colors), which expressions read and effects set."},
    "layers": {
      "type": "array", "minItems": 1,
      "description": "What plays, each as an entity '<effect>_<name>' under the effect while it lasts.",
      "items": {
        "type": "object", "additionalProperties": false, "required": ["name", "components"],
        "properties": {
          "name": {"type": "string", "pattern": "^[A-Za-z0-9_]+$", "description": "The layer's name, letters, digits and underscores."},
          "start": {"type": "number", "minimum": 0, "description": "Seconds into the effect it appears. Default 0."},
          "duration": {"type": "number", "minimum": 0, "description": "Seconds it lasts; 0 lasts to the effect's end. Default 0."},
          "offset": {"type": "array", "minItems": 2, "maxItems": 3, "items": {"type": ["number", "string"]}, "description": "Where it sits in the effect's space: [x, y, z] in 3D, [x, y] in 2D."},
          "rotation": {"type": ["array", "number", "string"], "description": "Its turn: Euler radians [x, y, z] in 3D, radians in 2D."},
          "components": {"type": "object", "description": "Its entity's components by name, as a scene writes them; values may be expressions.", "additionalProperties": {"type": "object"}},
          "curves": {
            "type": "object",
            "description": "Fields moved while it lasts, by path ('PointLight3D/light_energy', 'ColorFill/color/a'): keys of [seconds into the layer, value], or an object of keys and ease.",
            "additionalProperties": {
              "oneOf": [
                {"type": "array", "minItems": 1, "items": {"type": "array", "minItems": 2, "maxItems": 2, "prefixItems": [{"type": "number", "minimum": 0}, {}]}},
                {"type": "object", "additionalProperties": false, "required": ["keys"],
                 "properties": {
                   "keys": {"type": "array", "minItems": 1, "items": {"type": "array", "minItems": 2, "maxItems": 2, "prefixItems": [{"type": "number", "minimum": 0}, {}]}},
                   "ease": {"enum": ["linear", "smooth", "step"], "description": "How values go between keys. Default linear."}
                 }}
              ]
            }
          },
          "detail": {"type": "number", "minimum": 0, "maximum": 1, "description": "The least level of detail it plays at. Default 0, always."},
          "world": {"type": "boolean", "description": "Whether it stays where it appeared rather than moving with the effect. Default false."}
        }
      }
    },
    "lod": {
      "type": "array",
      "description": "Levels of detail, nearest first: from distance (meters, or pixels in 2D) from the current camera, layers needing more detail drop and particles thin to detail.",
      "items": {
        "type": "object", "additionalProperties": false, "required": ["distance", "detail"],
        "properties": {
          "distance": {"type": "number", "minimum": 0},
          "detail": {"type": "number", "minimum": 0, "maximum": 1}
        }
      }
    },
    "budget": {
      "type": "object", "additionalProperties": false,
      "description": "What the effect may cost at its busiest at full detail; 0 is no limit. vfx.check reports what goes past it.",
      "properties": {
        "particles": {"type": "integer", "minimum": 0},
        "lights": {"type": "integer", "minimum": 0},
        "sounds": {"type": "integer", "minimum": 0},
        "decals": {"type": "integer", "minimum": 0},
        "layers": {"type": "integer", "minimum": 0}
      }
    }
  }
})";

constexpr std::array<std::string_view, 4> kEmitters = {"Emitter3D", "Emitter2D", "GpuEmitter3D",
                                                       "GpuEmitter2D"};
constexpr float kFluidLinger = 10.0F;
constexpr std::array<std::string_view, 5> kLights = {"PointLight3D", "SpotLight3D", "SunLight3D",
                                                     "PointLight2D", "SunLight2D"};
constexpr std::array<std::string_view, 3> kSounds = {"SoundPlayer", "SoundPlayer2D",
                                                     "SoundPlayer3D"};

bool is_one_of(std::string_view name, std::span<const std::string_view> names) {
    return std::ranges::find(names, name) != names.end();
}

void expressions(const json::Value& value, const std::string& at,
                 std::vector<std::pair<std::string, std::string>>& out) {
    if (value.is_string() && value.as_string().starts_with('=')) {
        out.emplace_back(at, value.as_string().substr(1));
    } else if (value.is_array()) {
        const json::Array& items = value.as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            expressions(items[i], at + "/" + std::to_string(i), out);
        }
    } else if (value.is_object()) {
        for (const auto& [key, item] : value.as_object()) {
            expressions(item, at + "/" + json::pointer_escape(key), out);
        }
    }
}

json::Value tidy_number(json::Value value) {
    if (value.is_number() && !value.is_integral()) {
        const double x = value.as_double();
        constexpr double kLimit = 9007199254740992.0;
        if (std::isfinite(x) && std::abs(x) < kLimit && std::floor(x) == x) {
            return static_cast<std::int64_t>(x);
        }
    }
    return value;
}

std::vector<VfxKey> parse_keys(const json::Value& keys, const std::string& at,
                               std::unordered_map<std::string, Expression>* compiled);

struct CurveVars {
    double t = 0.0;
    double life = 0.0;
};

Result<json::Value> eval_compiled(const CompiledVfxValue& compiled, const json::Value& parameters,
                                  float detail, const json::Value* extra = nullptr,
                                  const CurveVars* curve_vars = nullptr) {
    if (!compiled.has_expression) {
        return compiled.constant;
    }
    switch (compiled.kind) {
    case CompiledVfxValue::Kind::Constant:
        return compiled.constant;
    case CompiledVfxValue::Kind::Expr: {
        auto result =
            compiled.expr.execute([&](std::string_view name) -> std::optional<json::Value> {
                if (curve_vars != nullptr) {
                    if (name == "t") {
                        return json::Value(curve_vars->t);
                    }
                    if (name == "life") {
                        return json::Value(curve_vars->life);
                    }
                }
                if (extra != nullptr) {
                    if (const json::Value* found = extra->find(name); found != nullptr) {
                        return *found;
                    }
                }
                if (const json::Value* found = parameters.find(name); found != nullptr) {
                    return *found;
                }
                if (name == "detail") {
                    return json::Value(static_cast<double>(detail));
                }
                return std::nullopt;
            });
        if (!result) {
            return make_error(result.error().code,
                              "\"" + compiled.raw_expr + "\": " + result.error().message);
        }
        return tidy_number(std::move(result).value());
    }
    case CompiledVfxValue::Kind::Array: {
        json::Array out;
        out.reserve(compiled.array.size());
        for (const CompiledVfxValue& item : compiled.array) {
            auto worked = eval_compiled(item, parameters, detail, extra, curve_vars);
            if (!worked) {
                return worked.error();
            }
            out.push_back(std::move(worked).value());
        }
        return json::Value(std::move(out));
    }
    case CompiledVfxValue::Kind::Object: {
        json::Value out = json::Object{};
        for (std::size_t i = 0; i < compiled.object_keys.size(); ++i) {
            auto worked =
                eval_compiled(compiled.object_values[i], parameters, detail, extra, curve_vars);
            if (!worked) {
                return worked.error();
            }
            out[compiled.object_keys[i]] = std::move(worked).value();
        }
        return out;
    }
    }
    return compiled.constant;
}

CompiledVfxValue compile_value(const json::Value& value, const std::string& at,
                               std::unordered_map<std::string, Expression>* precompiled) {
    CompiledVfxValue out;
    if (value.is_string() && value.as_string().starts_with('=')) {
        out.kind = CompiledVfxValue::Kind::Expr;
        out.has_expression = true;
        out.raw_expr = value.as_string();
        if (precompiled != nullptr) {
            if (auto found = precompiled->find(at); found != precompiled->end()) {
                out.expr = std::move(found->second);
                return out;
            }
        }
        auto parsed = parse_vfx_expression(std::string_view(value.as_string()).substr(1));
        SLASH_ASSERT(parsed.ok(), "validated vfx expression compiles");
        out.expr = std::move(parsed).value();
        return out;
    }
    if (value.is_array()) {
        const json::Array& items = value.as_array();
        bool any_expr = false;
        std::vector<CompiledVfxValue> compiled_items;
        compiled_items.reserve(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            CompiledVfxValue item =
                compile_value(items[i], at + "/" + std::to_string(i), precompiled);
            any_expr = any_expr || item.has_expression;
            compiled_items.push_back(std::move(item));
        }
        if (any_expr) {
            out.kind = CompiledVfxValue::Kind::Array;
            out.has_expression = true;
            out.array = std::move(compiled_items);
        } else {
            out.kind = CompiledVfxValue::Kind::Constant;
            out.has_expression = false;
            out.constant = value;
        }
        return out;
    }
    if (value.is_object()) {
        bool any_expr = false;
        std::vector<std::string> compiled_keys;
        std::vector<CompiledVfxValue> compiled_values;
        compiled_keys.reserve(value.as_object().size());
        compiled_values.reserve(value.as_object().size());
        for (const auto& [key, item] : value.as_object()) {
            CompiledVfxValue field =
                compile_value(item, at + "/" + json::pointer_escape(key), precompiled);
            any_expr = any_expr || field.has_expression;
            compiled_keys.push_back(key);
            compiled_values.push_back(std::move(field));
        }
        if (any_expr) {
            out.kind = CompiledVfxValue::Kind::Object;
            out.has_expression = true;
            out.object_keys = std::move(compiled_keys);
            out.object_values = std::move(compiled_values);
        } else {
            out.kind = CompiledVfxValue::Kind::Constant;
            out.has_expression = false;
            out.constant = value;
        }
        return out;
    }
    out.kind = CompiledVfxValue::Kind::Constant;
    out.has_expression = false;
    out.constant = value;
    return out;
}

std::vector<VfxKey> parse_keys(const json::Value& keys, const std::string& at,
                               std::unordered_map<std::string, Expression>* precompiled) {
    std::vector<VfxKey> out;
    const json::Array& list = keys.as_array();
    out.reserve(list.size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        const json::Array& pair = list[i].as_array();
        const std::string key_at = at + "/" + std::to_string(i) + "/1";
        out.push_back({.time = static_cast<float>(pair[0].as_double()),
                       .value = pair[1],
                       .compiled = std::make_shared<const CompiledVfxValue>(
                           compile_value(pair[1], key_at, precompiled))});
    }
    return out;
}

struct VfxCache {
    std::mutex mutex;
    struct Entry {
        std::optional<asset::FileStamp> stamp;
        std::string text;
        std::shared_ptr<const VfxRecipe> recipe;
    };
    std::map<std::string, Entry, std::less<>> entries;
};
using VfxCacheHolder = std::shared_ptr<VfxCache>;

json::Value* part_of(json::Value& node, std::string_view part) {
    if (node.is_array()) {
        std::size_t index = 0;
        static constexpr std::string_view kXyzw = "xyzw";
        static constexpr std::string_view kRgba = "rgba";
        if (part.size() == 1 && kXyzw.find(part[0]) != std::string_view::npos) {
            index = kXyzw.find(part[0]);
        } else if (part.size() == 1 && kRgba.find(part[0]) != std::string_view::npos) {
            index = kRgba.find(part[0]);
        } else {
            const auto parsed = std::from_chars(part.data(), part.data() + part.size(), index);
            if (parsed.ec != std::errc{}) {
                return nullptr;
            }
        }
        return index < node.size() ? &node.as_array()[index] : nullptr;
    }
    if (node.is_object() || node.is_null()) {
        return &node[part];
    }
    return nullptr;
}

std::vector<std::string_view> split(std::string_view path) {
    std::vector<std::string_view> parts;
    while (!path.empty()) {
        const std::size_t slash = path.find('/');
        parts.push_back(path.substr(0, slash));
        if (slash == std::string_view::npos) {
            break;
        }
        path.remove_prefix(slash + 1);
    }
    return parts;
}

json::Type curve_json_type(const CurveValue& value) noexcept {
    switch (value.kind) {
    case CurveValue::Kind::Number:
        return json::Type::Double;
    case CurveValue::Kind::Integer:
        return json::Type::Int;
    case CurveValue::Kind::Bool:
        return json::Type::Bool;
    case CurveValue::Kind::Vec2:
    case CurveValue::Kind::Vec3:
    case CurveValue::Kind::Vec4:
        return json::Type::Array;
    case CurveValue::Kind::Json:
        return value.json.type();
    }
    return json::Type::Null;
}

std::string curve_type_error(std::string_view field, std::string_view expected,
                             json::Type actual_type, int sub_index = -1) {
    std::string path = "/" + std::string(json::pointer_escape(field));
    if (sub_index >= 0) {
        path += "/" + std::to_string(sub_index);
    }
    return path + ": expected " + std::string(expected) + ", got " +
           std::string(json::to_string(actual_type));
}

template <typename T>
T& ensure_component(World& world, entt::entity entity) {
    if (T* existing = world.ecs().try_get<T>(entity); existing != nullptr) {
        return *existing;
    }
    return world.ecs().emplace<T>(entity);
}

template <typename Comp, auto Member>
Result<void> set_float_member(World& world, entt::entity entity, const CurveValue& value,
                              std::string_view field, int /*channel*/) {
    static_assert(
        std::is_same_v<std::remove_cvref_t<decltype(std::declval<Comp&>().*Member)>, float>);
    double num = 0.0;
    if (value.is_numeric()) {
        num = value.as_double();
    } else if (value.kind == CurveValue::Kind::Json && value.json.is_number()) {
        num = value.json.as_double();
    } else {
        return make_error(ErrorCode::InvalidArgument,
                          curve_type_error(field, "number", curve_json_type(value)));
    }
    if (!world.valid(entity)) {
        return make_error(ErrorCode::NotFound, "the entity does not exist");
    }
    ensure_component<Comp>(world, entity).*Member = static_cast<float>(num);
    return {};
}

template <typename Comp, auto Member>
Result<void> set_int_member(World& world, entt::entity entity, const CurveValue& value,
                            std::string_view field, int /*channel*/) {
    std::int64_t num = 0;
    constexpr double kLimit = 9.0e18;
    const auto from_double = [&](double raw) -> Result<std::int64_t> {
        if (!std::isfinite(raw) || std::trunc(raw) != raw) {
            return make_error(ErrorCode::InvalidArgument,
                              curve_type_error(field, "integer", json::Type::Double));
        }
        if (raw <= -kLimit || raw >= kLimit) {
            return make_error(ErrorCode::InvalidArgument,
                              "/" + std::string(json::pointer_escape(field)) + ": integer " +
                                  json::write(json::Value(raw)) + " is out of range " +
                                  std::to_string(std::numeric_limits<int>::min()) + " to " +
                                  std::to_string(std::numeric_limits<int>::max()));
        }
        return static_cast<std::int64_t>(raw);
    };
    if (value.kind == CurveValue::Kind::Integer) {
        num = value.integer;
    } else if (value.kind == CurveValue::Kind::Number) {
        const Result<std::int64_t> parsed = from_double(value.scalar);
        if (!parsed) {
            return parsed.error();
        }
        num = parsed.value();
    } else if (value.kind == CurveValue::Kind::Json && value.json.is_integral()) {
        if (value.json.is_int()) {
            num = value.json.as_int();
        } else {
            const Result<std::int64_t> parsed = from_double(value.json.as_double());
            if (!parsed) {
                return parsed.error();
            }
            num = parsed.value();
        }
    } else {
        return make_error(ErrorCode::InvalidArgument,
                          curve_type_error(field, "integer", curve_json_type(value)));
    }
    if (!std::in_range<int>(num)) {
        return make_error(ErrorCode::InvalidArgument,
                          "/" + std::string(json::pointer_escape(field)) + ": integer " +
                              std::to_string(num) + " is out of range " +
                              std::to_string(std::numeric_limits<int>::min()) + " to " +
                              std::to_string(std::numeric_limits<int>::max()));
    }
    if (!world.valid(entity)) {
        return make_error(ErrorCode::NotFound, "the entity does not exist");
    }
    ensure_component<Comp>(world, entity).*Member = static_cast<int>(num);
    return {};
}

template <typename Comp, auto Member>
Result<void> set_bool_member(World& world, entt::entity entity, const CurveValue& value,
                             std::string_view field, int /*channel*/) {
    bool flag = false;
    if (value.kind == CurveValue::Kind::Bool) {
        flag = value.flag;
    } else if (value.kind == CurveValue::Kind::Json && value.json.is_bool()) {
        flag = value.json.as_bool();
    } else {
        return make_error(ErrorCode::InvalidArgument,
                          curve_type_error(field, "boolean", curve_json_type(value)));
    }
    if (!world.valid(entity)) {
        return make_error(ErrorCode::NotFound, "the entity does not exist");
    }
    ensure_component<Comp>(world, entity).*Member = flag;
    return {};
}

template <typename Vec>
constexpr std::size_t vec_arity_of() noexcept {
    if constexpr (std::is_same_v<Vec, Vec2>) {
        return 2;
    } else if constexpr (std::is_same_v<Vec, Vec3>) {
        return 3;
    } else {
        return 4;
    }
}

template <typename Vec>
auto& vec_slot(Vec& v, int index) noexcept {
    if constexpr (std::is_same_v<Vec, Vec2>) {
        return index == 0 ? v.x : v.y;
    } else if constexpr (std::is_same_v<Vec, Vec3>) {
        if (index == 0) {
            return v.x;
        }
        return index == 1 ? v.y : v.z;
    } else {
        if (index == 0) {
            return v.x;
        }
        if (index == 1) {
            return v.y;
        }
        return index == 2 ? v.z : v.w;
    }
}

template <typename Comp, typename Vec, auto Member>
Result<void> set_vec_member(World& world, entt::entity entity, const CurveValue& value,
                            std::string_view field, int channel) {
    constexpr std::size_t kArity = vec_arity_of<Vec>();
    using Elem = std::remove_reference_t<decltype(std::declval<Vec&>().x)>;
    if (channel >= 0) {
        double num = 0.0;
        if (value.is_numeric()) {
            num = value.as_double();
        } else if (value.kind == CurveValue::Kind::Json && value.json.is_number()) {
            num = value.json.as_double();
        } else {
            return make_error(ErrorCode::InvalidArgument,
                              curve_type_error(field, "number", curve_json_type(value), channel));
        }
        if (!world.valid(entity)) {
            return make_error(ErrorCode::NotFound, "the entity does not exist");
        }
        vec_slot(ensure_component<Comp>(world, entity).*Member, channel) = static_cast<Elem>(num);
        return {};
    }
    std::array<double, kArity> out{};
    if (value.vec_arity() == kArity) {
        for (std::size_t i = 0; i < kArity; ++i) {
            out[i] = value.vec[i];
        }
    } else if (value.kind == CurveValue::Kind::Json && value.json.is_array() &&
               value.json.size() == kArity) {
        const json::Array& items = value.json.as_array();
        for (std::size_t i = 0; i < kArity; ++i) {
            if (!items[i].is_number()) {
                return make_error(
                    ErrorCode::InvalidArgument,
                    curve_type_error(field, "number", items[i].type(), static_cast<int>(i)));
            }
            out[i] = items[i].as_double();
        }
    } else {
        return make_error(ErrorCode::InvalidArgument,
                          curve_type_error(field, "array of " + std::to_string(kArity) + " numbers",
                                           curve_json_type(value)));
    }
    if (!world.valid(entity)) {
        return make_error(ErrorCode::NotFound, "the entity does not exist");
    }
    Vec& target = ensure_component<Comp>(world, entity).*Member;
    for (std::size_t i = 0; i < kArity; ++i) {
        vec_slot(target, static_cast<int>(i)) = static_cast<Elem>(out[i]);
    }
    return {};
}

std::optional<int> parse_channel(std::string_view part, std::size_t arity) {
    std::size_t index = 0;
    static constexpr std::string_view kXyzw = "xyzw";
    static constexpr std::string_view kRgba = "rgba";
    if (part.size() == 1 && kXyzw.find(part[0]) != std::string_view::npos) {
        index = kXyzw.find(part[0]);
    } else if (part.size() == 1 && kRgba.find(part[0]) != std::string_view::npos) {
        index = kRgba.find(part[0]);
    } else {
        const auto parsed = std::from_chars(part.data(), part.data() + part.size(), index);
        if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size()) {
            return std::nullopt;
        }
    }
    return index < arity ? std::optional<int>(static_cast<int>(index)) : std::nullopt;
}

struct DirectBinding {
    DirectCurveSetter setter = nullptr;
    std::size_t vec_arity = 0;
};

#define SLASH_VFX_FLOAT(Comp, Field)                                                               \
    if (field == #Field) {                                                                         \
        return DirectBinding{.setter = &set_float_member<Comp, &Comp::Field>, .vec_arity = 0};     \
    }
#define SLASH_VFX_INT(Comp, Field)                                                                 \
    if (field == #Field) {                                                                         \
        return DirectBinding{.setter = &set_int_member<Comp, &Comp::Field>, .vec_arity = 0};       \
    }
#define SLASH_VFX_BOOL(Comp, Field)                                                                \
    if (field == #Field) {                                                                         \
        return DirectBinding{.setter = &set_bool_member<Comp, &Comp::Field>, .vec_arity = 0};      \
    }
#define SLASH_VFX_VEC(Comp, VecT, Field)                                                           \
    if (field == #Field) {                                                                         \
        return DirectBinding{.setter = &set_vec_member<Comp, VecT, &Comp::Field>,                  \
                             .vec_arity = vec_arity_of<VecT>()};                                   \
    }

DirectBinding lookup_direct_binding(std::string_view component, std::string_view field) {
    if (component == "PointLight3D") {
        SLASH_VFX_VEC(PointLight3D, Vec4, light_color)
        SLASH_VFX_FLOAT(PointLight3D, light_energy)
        SLASH_VFX_FLOAT(PointLight3D, light_specular)
        SLASH_VFX_BOOL(PointLight3D, light_negative)
        SLASH_VFX_FLOAT(PointLight3D, omni_range)
        SLASH_VFX_FLOAT(PointLight3D, omni_attenuation)
        SLASH_VFX_BOOL(PointLight3D, shadow_enabled)
        SLASH_VFX_FLOAT(PointLight3D, shadow_opacity)
        SLASH_VFX_FLOAT(PointLight3D, light_indirect_energy)
        SLASH_VFX_FLOAT(PointLight3D, light_size)
        SLASH_VFX_FLOAT(PointLight3D, light_volumetric_fog_energy)
        SLASH_VFX_FLOAT(PointLight3D, light_temperature)
        SLASH_VFX_FLOAT(PointLight3D, light_intensity_lumens)
        SLASH_VFX_VEC(PointLight3D, Vec2, light_projector_scroll)
        return {};
    }
    if (component == "SpotLight3D") {
        SLASH_VFX_VEC(SpotLight3D, Vec4, light_color)
        SLASH_VFX_FLOAT(SpotLight3D, light_energy)
        SLASH_VFX_FLOAT(SpotLight3D, light_specular)
        SLASH_VFX_BOOL(SpotLight3D, light_negative)
        SLASH_VFX_FLOAT(SpotLight3D, spot_range)
        SLASH_VFX_FLOAT(SpotLight3D, spot_attenuation)
        SLASH_VFX_FLOAT(SpotLight3D, spot_angle)
        SLASH_VFX_FLOAT(SpotLight3D, spot_angle_attenuation)
        SLASH_VFX_BOOL(SpotLight3D, shadow_enabled)
        SLASH_VFX_FLOAT(SpotLight3D, shadow_opacity)
        SLASH_VFX_FLOAT(SpotLight3D, light_indirect_energy)
        SLASH_VFX_FLOAT(SpotLight3D, light_size)
        SLASH_VFX_FLOAT(SpotLight3D, light_volumetric_fog_energy)
        SLASH_VFX_FLOAT(SpotLight3D, light_temperature)
        SLASH_VFX_FLOAT(SpotLight3D, light_intensity_lumens)
        SLASH_VFX_VEC(SpotLight3D, Vec2, light_projector_scroll)
        return {};
    }
    if (component == "SunLight3D") {
        SLASH_VFX_VEC(SunLight3D, Vec4, light_color)
        SLASH_VFX_FLOAT(SunLight3D, light_energy)
        SLASH_VFX_FLOAT(SunLight3D, light_specular)
        SLASH_VFX_BOOL(SunLight3D, light_negative)
        SLASH_VFX_BOOL(SunLight3D, shadow_enabled)
        SLASH_VFX_FLOAT(SunLight3D, shadow_opacity)
        SLASH_VFX_FLOAT(SunLight3D, light_indirect_energy)
        SLASH_VFX_FLOAT(SunLight3D, light_volumetric_fog_energy)
        SLASH_VFX_FLOAT(SunLight3D, light_temperature)
        SLASH_VFX_FLOAT(SunLight3D, light_intensity_lux)
        return {};
    }
    if (component == "PointLight2D") {
        SLASH_VFX_BOOL(PointLight2D, enabled)
        SLASH_VFX_FLOAT(PointLight2D, texture_scale)
        SLASH_VFX_VEC(PointLight2D, Vec2, offset)
        SLASH_VFX_VEC(PointLight2D, Vec2, texture_scroll)
        SLASH_VFX_VEC(PointLight2D, Vec4, color)
        SLASH_VFX_FLOAT(PointLight2D, energy)
        SLASH_VFX_FLOAT(PointLight2D, height)
        SLASH_VFX_BOOL(PointLight2D, shadow_enabled)
        SLASH_VFX_VEC(PointLight2D, Vec4, shadow_color)
        SLASH_VFX_FLOAT(PointLight2D, temperature)
        return {};
    }
    if (component == "SunLight2D") {
        SLASH_VFX_BOOL(SunLight2D, enabled)
        SLASH_VFX_VEC(SunLight2D, Vec4, color)
        SLASH_VFX_FLOAT(SunLight2D, energy)
        SLASH_VFX_FLOAT(SunLight2D, height)
        SLASH_VFX_FLOAT(SunLight2D, max_distance)
        SLASH_VFX_BOOL(SunLight2D, shadow_enabled)
        SLASH_VFX_VEC(SunLight2D, Vec4, shadow_color)
        SLASH_VFX_FLOAT(SunLight2D, temperature)
        return {};
    }
    if (component == "ColorFill") {
        SLASH_VFX_VEC(ColorFill, Vec4, color)
        return {};
    }
    if (component == "CameraShake") {
        SLASH_VFX_FLOAT(CameraShake, strength)
        SLASH_VFX_FLOAT(CameraShake, frequency)
        SLASH_VFX_FLOAT(CameraShake, radius)
        SLASH_VFX_BOOL(CameraShake, enabled)
        return {};
    }
    if (component == "ScreenDistortion3D") {
        SLASH_VFX_FLOAT(ScreenDistortion3D, radius)
        SLASH_VFX_FLOAT(ScreenDistortion3D, strength)
        SLASH_VFX_FLOAT(ScreenDistortion3D, progress)
        SLASH_VFX_FLOAT(ScreenDistortion3D, width)
        SLASH_VFX_FLOAT(ScreenDistortion3D, frequency)
        SLASH_VFX_FLOAT(ScreenDistortion3D, speed)
        SLASH_VFX_BOOL(ScreenDistortion3D, enabled)
        return {};
    }
    if (component == "ScreenDistortion2D") {
        SLASH_VFX_FLOAT(ScreenDistortion2D, radius)
        SLASH_VFX_FLOAT(ScreenDistortion2D, strength)
        SLASH_VFX_FLOAT(ScreenDistortion2D, progress)
        SLASH_VFX_FLOAT(ScreenDistortion2D, width)
        SLASH_VFX_FLOAT(ScreenDistortion2D, frequency)
        SLASH_VFX_FLOAT(ScreenDistortion2D, speed)
        SLASH_VFX_BOOL(ScreenDistortion2D, enabled)
        return {};
    }
    if (component == "Transform3D") {
        SLASH_VFX_VEC(Transform3D, Vec3, position)
        SLASH_VFX_VEC(Transform3D, Vec3, rotation)
        SLASH_VFX_VEC(Transform3D, Vec3, scale)
        SLASH_VFX_BOOL(Transform3D, visible)
        SLASH_VFX_BOOL(Transform3D, top_level)
        return {};
    }
    if (component == "Transform2D") {
        SLASH_VFX_VEC(Transform2D, Vec2, position)
        SLASH_VFX_FLOAT(Transform2D, rotation)
        SLASH_VFX_VEC(Transform2D, Vec2, scale)
        SLASH_VFX_FLOAT(Transform2D, skew)
        SLASH_VFX_BOOL(Transform2D, top_level)
        return {};
    }
    if (component == "Decal") {
        SLASH_VFX_VEC(Decal, Vec3, size)
        SLASH_VFX_FLOAT(Decal, emission_energy)
        SLASH_VFX_VEC(Decal, Vec4, tint)
        SLASH_VFX_FLOAT(Decal, albedo_mix)
        SLASH_VFX_FLOAT(Decal, normal_fade)
        SLASH_VFX_FLOAT(Decal, upper_fade)
        SLASH_VFX_FLOAT(Decal, lower_fade)
        SLASH_VFX_FLOAT(Decal, sorting_offset)
        return {};
    }
    if (component == "Emitter3D") {
        SLASH_VFX_BOOL(Emitter3D, emitting)
        SLASH_VFX_INT(Emitter3D, amount)
        SLASH_VFX_FLOAT(Emitter3D, lifetime)
        SLASH_VFX_FLOAT(Emitter3D, speed_scale)
        SLASH_VFX_FLOAT(Emitter3D, burst)
        SLASH_VFX_FLOAT(Emitter3D, randomness)
        SLASH_VFX_FLOAT(Emitter3D, scale_amount_min)
        SLASH_VFX_FLOAT(Emitter3D, scale_amount_max)
        SLASH_VFX_FLOAT(Emitter3D, wind_influence)
        SLASH_VFX_VEC(Emitter3D, Vec3, direction)
        SLASH_VFX_VEC(Emitter3D, Vec3, gravity)
        SLASH_VFX_VEC(Emitter3D, Vec4, color)
        SLASH_VFX_FLOAT(Emitter3D, spread)
        return {};
    }
    if (component == "Emitter2D") {
        SLASH_VFX_BOOL(Emitter2D, emitting)
        SLASH_VFX_INT(Emitter2D, amount)
        SLASH_VFX_FLOAT(Emitter2D, lifetime)
        SLASH_VFX_FLOAT(Emitter2D, speed_scale)
        SLASH_VFX_FLOAT(Emitter2D, burst)
        SLASH_VFX_FLOAT(Emitter2D, randomness)
        SLASH_VFX_FLOAT(Emitter2D, scale_amount_min)
        SLASH_VFX_FLOAT(Emitter2D, scale_amount_max)
        SLASH_VFX_FLOAT(Emitter2D, wind_influence)
        SLASH_VFX_VEC(Emitter2D, Vec2, direction)
        SLASH_VFX_VEC(Emitter2D, Vec2, gravity)
        SLASH_VFX_VEC(Emitter2D, Vec4, color)
        SLASH_VFX_FLOAT(Emitter2D, spread)
        SLASH_VFX_BOOL(Emitter2D, visible)
        return {};
    }
    if (component == "GpuEmitter3D") {
        SLASH_VFX_BOOL(GpuEmitter3D, emitting)
        SLASH_VFX_INT(GpuEmitter3D, amount)
        SLASH_VFX_FLOAT(GpuEmitter3D, amount_ratio)
        SLASH_VFX_FLOAT(GpuEmitter3D, lifetime)
        SLASH_VFX_FLOAT(GpuEmitter3D, speed_scale)
        SLASH_VFX_FLOAT(GpuEmitter3D, burst)
        SLASH_VFX_FLOAT(GpuEmitter3D, randomness)
        SLASH_VFX_FLOAT(GpuEmitter3D, wind_influence)
        return {};
    }
    if (component == "GpuEmitter2D") {
        SLASH_VFX_BOOL(GpuEmitter2D, emitting)
        SLASH_VFX_INT(GpuEmitter2D, amount)
        SLASH_VFX_FLOAT(GpuEmitter2D, amount_ratio)
        SLASH_VFX_FLOAT(GpuEmitter2D, lifetime)
        SLASH_VFX_FLOAT(GpuEmitter2D, speed_scale)
        SLASH_VFX_FLOAT(GpuEmitter2D, burst)
        SLASH_VFX_FLOAT(GpuEmitter2D, randomness)
        SLASH_VFX_BOOL(GpuEmitter2D, visible)
        return {};
    }
    if (component == "SoundPlayer") {
        SLASH_VFX_FLOAT(SoundPlayer, volume_db)
        SLASH_VFX_FLOAT(SoundPlayer, pitch)
        SLASH_VFX_BOOL(SoundPlayer, playing)
        SLASH_VFX_BOOL(SoundPlayer, stream_paused)
        return {};
    }
    if (component == "SoundPlayer2D") {
        SLASH_VFX_FLOAT(SoundPlayer2D, volume_db)
        SLASH_VFX_FLOAT(SoundPlayer2D, pitch)
        SLASH_VFX_BOOL(SoundPlayer2D, playing)
        SLASH_VFX_BOOL(SoundPlayer2D, stream_paused)
        SLASH_VFX_FLOAT(SoundPlayer2D, max_distance)
        SLASH_VFX_FLOAT(SoundPlayer2D, attenuation)
        SLASH_VFX_FLOAT(SoundPlayer2D, panning_strength)
        return {};
    }
    if (component == "SoundPlayer3D") {
        SLASH_VFX_FLOAT(SoundPlayer3D, volume_db)
        SLASH_VFX_FLOAT(SoundPlayer3D, pitch)
        SLASH_VFX_BOOL(SoundPlayer3D, playing)
        SLASH_VFX_BOOL(SoundPlayer3D, stream_paused)
        SLASH_VFX_FLOAT(SoundPlayer3D, reference_distance)
        SLASH_VFX_FLOAT(SoundPlayer3D, max_volume_db)
        SLASH_VFX_FLOAT(SoundPlayer3D, max_distance)
        SLASH_VFX_FLOAT(SoundPlayer3D, panning_strength)
        return {};
    }
    return {};
}

#undef SLASH_VFX_FLOAT
#undef SLASH_VFX_INT
#undef SLASH_VFX_BOOL
#undef SLASH_VFX_VEC

CompiledCurveTarget compile_curve_target(std::string_view path) {
    CompiledCurveTarget target;
    const std::vector<std::string_view> parts = split(path);
    if (parts.size() < 2) {
        target.kind = CompiledCurveTarget::Kind::Invalid;
        return target;
    }
    target.component = std::string(parts[0]);
    target.field = std::string(parts[1]);
    target.marks_tree3_dirty =
        (target.component == "Transform3D" || target.component == "Camera3D");
    target.marks_tree2_dirty =
        (target.component == "Transform2D" || target.component == "Camera2D");
    target.sub_path.reserve(parts.size() - 2);
    for (std::size_t i = 2; i < parts.size(); ++i) {
        target.sub_path.emplace_back(parts[i]);
    }
    const DirectBinding binding = lookup_direct_binding(target.component, target.field);
    if (binding.setter != nullptr) {
        if (target.sub_path.empty()) {
            target.kind = CompiledCurveTarget::Kind::Direct;
            target.setter = binding.setter;
            target.channel = -1;
            return target;
        }
        if (target.sub_path.size() == 1 && binding.vec_arity > 0) {
            if (const std::optional<int> ch = parse_channel(target.sub_path[0], binding.vec_arity);
                ch.has_value()) {
                target.kind = CompiledCurveTarget::Kind::Direct;
                target.setter = binding.setter;
                target.channel = *ch;
                return target;
            }
        }
    }
    target.kind = CompiledCurveTarget::Kind::Fallback;
    return target;
}

CurveValue::Kind vec_kind_for_size(std::size_t size) noexcept {
    if (size == 2) {
        return CurveValue::Kind::Vec2;
    }
    if (size == 3) {
        return CurveValue::Kind::Vec3;
    }
    return CurveValue::Kind::Vec4;
}

void curve_value_from_json(const json::Value& v, CurveValue& out) {
    if (v.is_integral()) {
        if (v.is_int()) {
            out.kind = CurveValue::Kind::Integer;
            out.integer = v.as_int();
        } else {
            out.kind = CurveValue::Kind::Number;
            out.scalar = v.as_double();
        }
        return;
    }
    if (v.is_number()) {
        out.kind = CurveValue::Kind::Number;
        out.scalar = v.as_double();
        return;
    }
    if (v.is_bool()) {
        out.kind = CurveValue::Kind::Bool;
        out.flag = v.as_bool();
        return;
    }
    if (v.is_array()) {
        const json::Array& items = v.as_array();
        if (items.size() >= 2 && items.size() <= 4) {
            bool all_numbers = true;
            std::array<double, 4> buf{};
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (!items[i].is_number()) {
                    all_numbers = false;
                    break;
                }
                buf[i] = items[i].as_double();
            }
            if (all_numbers) {
                out.vec = buf;
                out.kind = vec_kind_for_size(items.size());
                return;
            }
        }
    }
    out.kind = CurveValue::Kind::Json;
    out.json = v;
}

json::Value curve_value_to_json(const CurveValue& value) {
    switch (value.kind) {
    case CurveValue::Kind::Number:
        return {value.scalar};
    case CurveValue::Kind::Integer:
        return {value.integer};
    case CurveValue::Kind::Bool:
        return {value.flag};
    case CurveValue::Kind::Vec2:
    case CurveValue::Kind::Vec3:
    case CurveValue::Kind::Vec4: {
        const std::size_t n = value.vec_arity();
        json::Array arr;
        arr.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            arr.emplace_back(value.vec[i]);
        }
        return {std::move(arr)};
    }
    case CurveValue::Kind::Json:
        return value.json;
    }
    return {};
}

Result<CurveValue> eval_key_fast(const VfxKey& key, const CurveVars& vars,
                                 const json::Value& parameters, float detail) {
    CurveValue out;
    if (key.compiled != nullptr) {
        const CompiledVfxValue& compiled = *key.compiled;
        if (!compiled.has_expression) {
            curve_value_from_json(compiled.constant, out);
            return out;
        }
        if (compiled.kind == CompiledVfxValue::Kind::Array && compiled.array.size() >= 2 &&
            compiled.array.size() <= 4) {
            bool all_numbers = true;
            std::array<double, 4> buf{};
            json::Array fallback;
            for (std::size_t i = 0; i < compiled.array.size(); ++i) {
                const CompiledVfxValue& item = compiled.array[i];
                if (!item.has_expression) {
                    if (item.constant.is_number()) {
                        buf[i] = item.constant.as_double();
                        continue;
                    }
                    all_numbers = false;
                } else {
                    auto worked = eval_compiled(item, parameters, detail, nullptr, &vars);
                    if (!worked) {
                        return worked.error();
                    }
                    if (worked.value().is_number()) {
                        buf[i] = worked.value().as_double();
                        continue;
                    }
                    fallback.reserve(compiled.array.size());
                    for (std::size_t j = 0; j < i; ++j) {
                        fallback.emplace_back(buf[j]);
                    }
                    fallback.push_back(std::move(worked).value());
                    for (std::size_t j = i + 1; j < compiled.array.size(); ++j) {
                        auto rest =
                            eval_compiled(compiled.array[j], parameters, detail, nullptr, &vars);
                        if (!rest) {
                            return rest.error();
                        }
                        fallback.push_back(std::move(rest).value());
                    }
                    out.kind = CurveValue::Kind::Json;
                    out.json = json::Value(std::move(fallback));
                    return out;
                }
                if (!all_numbers) {
                    break;
                }
            }
            if (all_numbers) {
                out.vec = buf;
                out.kind = vec_kind_for_size(compiled.array.size());
                return out;
            }
        }
        auto worked = eval_compiled(compiled, parameters, detail, nullptr, &vars);
        if (!worked) {
            return worked.error();
        }
        curve_value_from_json(worked.value(), out);
        return out;
    }
    json::Value fallback_extra = json::Object{};
    fallback_extra["t"] = vars.t;
    fallback_extra["life"] = vars.life;
    auto worked = vfx_value(key.value, parameters, detail, fallback_extra);
    if (!worked) {
        return worked.error();
    }
    curve_value_from_json(worked.value(), out);
    return out;
}

Result<CurveValue> eval_curve_fast(const VfxCurve& curve, float t, float length,
                                   const json::Value& parameters, float detail) {
    if (curve.keys.empty()) {
        return CurveValue{};
    }
    const CurveVars vars{
        .t = static_cast<double>(t),
        .life = static_cast<double>(length > 0.0F ? std::clamp(t / length, 0.0F, 1.0F) : 0.0F)};
    if (t <= curve.keys.front().time || curve.keys.size() == 1) {
        return eval_key_fast(curve.keys[0], vars, parameters, detail);
    }
    if (t >= curve.keys.back().time) {
        return eval_key_fast(curve.keys[curve.keys.size() - 1], vars, parameters, detail);
    }
    std::size_t next = 1;
    while (next < curve.keys.size() && curve.keys[next].time <= t) {
        ++next;
    }
    const std::size_t prev = next - 1;
    auto a = eval_key_fast(curve.keys[prev], vars, parameters, detail);
    if (!a) {
        return a.error();
    }
    if (curve.ease == "step") {
        return a;
    }
    auto b = eval_key_fast(curve.keys[next], vars, parameters, detail);
    if (!b) {
        return b.error();
    }
    const float span = curve.keys[next].time - curve.keys[prev].time;
    float w = span > 0.0F ? (t - curve.keys[prev].time) / span : 1.0F;
    if (curve.ease == "smooth") {
        w = w * w * (3.0F - (2.0F * w));
    }
    const auto weight = static_cast<double>(w);
    if (a.value().is_numeric() && b.value().is_numeric()) {
        CurveValue out;
        out.kind = CurveValue::Kind::Number;
        const double from = a.value().as_double();
        const double to = b.value().as_double();
        out.scalar = from + ((to - from) * weight);
        return out;
    }
    const std::size_t arity = a.value().vec_arity();
    if (arity > 0 && b.value().vec_arity() == arity) {
        CurveValue out;
        out.kind = a.value().kind;
        for (std::size_t i = 0; i < arity; ++i) {
            const double from = a.value().vec[i];
            const double to = b.value().vec[i];
            out.vec[i] = from + ((to - from) * weight);
        }
        return out;
    }
    if (a.value().kind == CurveValue::Kind::Json && b.value().kind == CurveValue::Kind::Json &&
        a.value().json.is_array() && b.value().json.is_array() &&
        a.value().json.size() == b.value().json.size()) {
        json::Array arr;
        arr.reserve(a.value().json.size());
        for (std::size_t i = 0; i < a.value().json.size(); ++i) {
            const json::Value& x = a.value().json.as_array()[i];
            const json::Value& y = b.value().json.as_array()[i];
            if (!x.is_number() || !y.is_number()) {
                return a;
            }
            const double from = x.as_double();
            const double to = y.as_double();
            arr.emplace_back(from + ((to - from) * weight));
        }
        CurveValue out;
        out.kind = CurveValue::Kind::Json;
        out.json = json::Value(std::move(arr));
        return out;
    }
    return a;
}

Result<void> set_path_fallback(World& world, entt::entity entity, std::string_view path,
                               const ComponentType* type, std::string_view field,
                               const std::vector<std::string>& sub_path, const json::Value& value) {
    if (type == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "no component named \"" + std::string(split(path)[0]) + "\"");
    }
    json::Value set = value;
    if (!sub_path.empty()) {
        g_vfx_json_reflection_count.fetch_add(1, std::memory_order_relaxed);
        const json::Value current =
            type->has(world, entity) ? type->get(world, entity) : type->defaults();
        const json::Value* found = current.find(field);
        set = found != nullptr ? *found : json::Value{};
        json::Value* node = &set;
        for (std::size_t i = 0; i < sub_path.size() && node != nullptr; ++i) {
            node = part_of(*node, sub_path[i]);
        }
        if (node == nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + std::string(path) + "\" names no part of the field");
        }
        *node = value;
    }
    json::Value fields = json::Object{};
    fields[field] = std::move(set);
    std::string at;
    g_vfx_json_reflection_count.fetch_add(1, std::memory_order_relaxed);
    if (auto assigned = type->assign(world, entity, fields, at); !assigned) {
        return make_error(assigned.error().code,
                          (at.empty() ? std::string() : at + ": ") + assigned.error().message);
    }
    return {};
}

Result<void> set_path(World& world, entt::entity entity, std::string_view path,
                      const json::Value& value) {
    const std::vector<std::string_view> parts = split(path);
    if (parts.size() < 2) {
        return make_error(ErrorCode::InvalidArgument,
                          "a curve's path names a component and a field: \"" + std::string(path) +
                              "\"");
    }
    const ComponentType* type = world.components().find(parts[0]);
    if (type == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "no component named \"" + std::string(parts[0]) + "\"");
    }
    std::vector<std::string> sub_path;
    sub_path.reserve(parts.size() - 2);
    for (std::size_t i = 2; i < parts.size(); ++i) {
        sub_path.emplace_back(parts[i]);
    }
    return set_path_fallback(world, entity, path, type, parts[1], sub_path, value);
}

float shake_noise(double x, std::uint32_t seed) {
    const double whole = std::floor(x);
    const auto t = static_cast<float>(x - whole);
    const auto at = static_cast<std::int64_t>(whole);
    const float a = lattice(at, seed);
    const float b = lattice(at + 1, seed);
    const float eased = t * t * (3.0F - (2.0F * t));
    return ((a + ((b - a) * eased)) * 2.0F) - 1.0F;
}

struct SlotPool {
    std::size_t next = 1;
    std::vector<std::size_t> free_slots;
};

struct SlotRef {
    std::string base;
    std::size_t slot = 0;
};

struct VfxState {
    entt::entity camera_3d = entt::null;
    Vec2 written_3d;
    Vec2 applied_3d;
    entt::entity camera_2d = entt::null;
    Vec2 written_2d;
    Vec2 applied_2d;
    double seconds = 0.0;
    std::set<std::string> failed;
    std::uint64_t component_cache_revision = std::numeric_limits<std::uint64_t>::max();
    std::map<std::string, const ComponentType*, std::less<>> component_cache;
    std::unordered_map<std::string, SlotPool> effect_slots;
    std::unordered_map<std::string, SlotPool> part_slots;
    std::unordered_map<entt::entity, SlotRef> owned_effect_slots;
    std::unordered_map<entt::entity, SlotRef> owned_part_slots;
};
using VfxStateHolder = std::shared_ptr<VfxState>;

Result<entt::entity> acquire_pooled_slot(World& world,
                                         std::unordered_map<std::string, SlotPool>& pools,
                                         std::unordered_map<entt::entity, SlotRef>& owned,
                                         const std::string& base, std::size_t max_attempts = 0) {
    SlotPool& pool = pools[base];
    std::size_t attempts = 0;
    while (max_attempts == 0 || attempts < max_attempts) {
        ++attempts;
        std::size_t n = 0;
        if (!pool.free_slots.empty()) {
            n = pool.free_slots.back();
            pool.free_slots.pop_back();
        } else {
            n = pool.next++;
        }
        const std::string id = n == 1 ? base : base + "_" + std::to_string(n);
        if (world.find(id) != entt::null) {
            continue;
        }
        auto made = world.acquire_pooled(id);
        if (!made) {
            if (pool.free_slots.size() < 256) {
                pool.free_slots.push_back(n);
            }
            if (pool.free_slots.size() + 1 == pool.next) {
                pools.erase(base);
            }
            return made.error();
        }
        owned.insert_or_assign(made.value(), SlotRef{.base = base, .slot = n});
        return made;
    }
    return make_error(ErrorCode::InvalidArgument, "no free pooled slot for \"" + base + "\"");
}

void release_pooled_slot(World& world, std::unordered_map<std::string, SlotPool>& pools,
                         std::unordered_map<entt::entity, SlotRef>& owned, entt::entity entity) {
    if (const auto found = owned.find(entity); found != owned.end()) {
        const std::string base = found->second.base;
        const std::size_t slot = found->second.slot;
        owned.erase(found);
        if (const auto pool_it = pools.find(base); pool_it != pools.end()) {
            SlotPool& pool = pool_it->second;
            if (pool.free_slots.size() < 256) {
                pool.free_slots.push_back(slot);
            }
            if (pool.free_slots.size() + 1 == pool.next) {
                pools.erase(pool_it);
            }
        }
    }
    world.release_pooled(entity);
}

const ComponentType* cached_component_type(const World& world, VfxState& state,
                                           std::string_view name) {
    const std::uint64_t rev = world.components().revision();
    if (state.component_cache_revision != rev) {
        state.component_cache.clear();
        state.component_cache_revision = rev;
    }
    if (const auto found = state.component_cache.find(name); found != state.component_cache.end()) {
        return found->second;
    }
    const ComponentType* type = world.components().find(name);
    state.component_cache.emplace(std::string(name), type);
    return type;
}

Result<void> set_curve_target(World& world, VfxState& state, entt::entity entity,
                              const VfxCurve& curve, const CurveValue& value, bool& dirty3,
                              bool& dirty2) {
    if (curve.compiled_target != nullptr) {
        const CompiledCurveTarget& target = *curve.compiled_target;
        if (target.kind == CompiledCurveTarget::Kind::Invalid) {
            return make_error(ErrorCode::InvalidArgument,
                              "a curve's path names a component and a field: \"" + curve.path +
                                  "\"");
        }
        if (target.kind == CompiledCurveTarget::Kind::Direct) {
            const Result<void> set =
                target.setter(world, entity, value, target.field, target.channel);
            if (set) {
                if (target.marks_tree3_dirty) {
                    dirty3 = true;
                } else if (target.marks_tree2_dirty) {
                    dirty2 = true;
                }
            }
            return set;
        }
        const ComponentType* type = cached_component_type(world, state, target.component);
        if (type == nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "no component named \"" + target.component + "\"");
        }
        const json::Value json_val = curve_value_to_json(value);
        const Result<void> set = set_path_fallback(world, entity, curve.path, type, target.field,
                                                   target.sub_path, json_val);
        if (set) {
            if (target.marks_tree3_dirty) {
                dirty3 = true;
            } else if (target.marks_tree2_dirty) {
                dirty2 = true;
            }
        }
        return set;
    }
    const json::Value json_val = curve_value_to_json(value);
    const Result<void> set = set_path(world, entity, curve.path, json_val);
    if (set) {
        if (curve.path.starts_with("Transform3D/") || curve.path.starts_with("Camera3D/")) {
            dirty3 = true;
        } else if (curve.path.starts_with("Transform2D/") || curve.path.starts_with("Camera2D/")) {
            dirty2 = true;
        }
    }
    return set;
}

VfxState& state_of(World& world) {
    auto& ctx = world.ecs().ctx();
    if (ctx.find<VfxStateHolder>() == nullptr) {
        ctx.emplace<VfxStateHolder>(std::make_shared<VfxState>());
    }
    return *ctx.get<VfxStateHolder>();
}

struct EffectRef {
    entt::entity entity = entt::null;
    bool flat = false;
};

struct TickTrees {
    std::optional<Tree3D> tree3;
    entt::entity camera3 = entt::null;
    std::optional<Tree2D> tree2;
    entt::entity camera2 = entt::null;
    bool dirty3 = false;
    bool dirty2 = false;

    const Tree3D& ensure3(const World& world) {
        if (!tree3 || dirty3) {
            tree3.emplace(world);
            camera3 = current_camera(world, *tree3);
            dirty3 = false;
        }
        return *tree3;
    }

    const Tree2D& ensure2(const World& world) {
        if (!tree2 || dirty2) {
            tree2.emplace(world);
            camera2 = current_camera(world, *tree2);
            dirty2 = false;
        }
        return *tree2;
    }
};

using RecipeCache = std::map<std::string, Result<std::shared_ptr<const VfxRecipe>>, std::less<>>;

struct EffectParamsView {
    const json::Value* borrowed = nullptr;
    json::Value owned;

    [[nodiscard]] const json::Value& value() const noexcept {
        return borrowed != nullptr ? *borrowed : owned;
    }
};

EffectParamsView resolve_parameters(const VfxRecipe& recipe, const json::Value& own) {
    EffectParamsView out;
    if (own.is_object() && !own.as_object().empty()) {
        out.owned = vfx_parameters(recipe, own);
    } else if (recipe.parameters.is_object()) {
        out.borrowed = &recipe.parameters;
    } else {
        out.owned = json::Object{};
    }
    return out;
}

struct Part {
    entt::entity entity = entt::null;
    std::string layer;
    int cycle = 0;
};

using PartMap = std::map<std::string, std::vector<Part>, std::less<>>;

void end_part(World& world, entt::entity entity, std::vector<entt::entity>& gone) {
    auto& ecs = world.ecs();
    auto& part = ecs.get<VfxPart>(entity);
    if (part.linger >= 0.0F) {
        return;
    }
    float linger = -1.0F;
    for (const std::string_view name : kEmitters) {
        const ComponentType* type = world.components().find(name);
        if (type == nullptr || !type->has(world, entity)) {
            continue;
        }
        const json::Value fields = type->get(world, entity);
        const float speed = std::max(number(fields.find("speed_scale"), 1.0F), 0.01F);
        const float life = number(fields.find("lifetime"), 1.0F) / speed;
        linger = std::max(linger, life + 0.05F);
        std::string at;
        json::Value stop = json::Object{};
        stop["emitting"] = false;
        (void)type->assign(world, entity, stop, at);
    }
    if (auto* emitter = ecs.try_get<FluidEmitter3D>(entity); emitter != nullptr) {
        emitter->enabled = false;
    }
    if (auto* emitter = ecs.try_get<FluidEmitter2D>(entity); emitter != nullptr) {
        emitter->enabled = false;
    }
    const auto fluid_linger = [&](const std::string& recipe, const json::Value& overrides) {
        auto loaded = load_fluid(world, recipe, overrides);
        const float life = loaded ? loaded.value()->lifetime : 0.0F;
        linger = std::max(linger, life > 0.0F ? life + 0.05F : kFluidLinger);
    };
    if (const auto* fluid = ecs.try_get<const Fluid3D>(entity); fluid != nullptr) {
        fluid_linger(fluid->recipe, fluid->overrides);
    }
    if (const auto* fluid = ecs.try_get<const Fluid2D>(entity); fluid != nullptr) {
        fluid_linger(fluid->recipe, fluid->overrides);
    }
    if (linger < 0.0F) {
        gone.push_back(entity);
    } else {
        ecs.get<VfxPart>(entity).linger = linger;
    }
}

Result<entt::entity> make_part_entity(World& world, std::string_view effect,
                                      std::string_view layer) {
    VfxState& state = state_of(world);
    const std::string base = std::string(effect) + "_" + std::string(layer);
    return acquire_pooled_slot(world, state.part_slots, state.owned_part_slots, base);
}

Vec3 vec3_of(const json::Value& value) {
    Vec3 out;
    if (value.is_array()) {
        const json::Array& items = value.as_array();
        out.x = !items.empty() ? number(items.data(), 0.0F) : 0.0F;
        out.y = items.size() > 1 ? number(&items[1], 0.0F) : 0.0F;
        out.z = items.size() > 2 ? number(&items[2], 0.0F) : 0.0F;
    }
    return out;
}

Result<entt::entity> spawn_part(World& world, entt::entity effect_entity, bool flat,
                                int effect_seed, const VfxLayer& layer,
                                const json::Value& parameters, float detail, int cycle,
                                TickTrees& trees) {
    auto components = vfx_components(layer, parameters, detail);
    if (!components) {
        return components.error();
    }
    auto offset = layer.compiled_offset ? eval_compiled(*layer.compiled_offset, parameters, detail)
                                        : vfx_value(layer.offset, parameters, detail);
    if (!offset) {
        return offset.error();
    }
    auto rotation = layer.compiled_rotation
                        ? eval_compiled(*layer.compiled_rotation, parameters, detail)
                        : vfx_value(layer.rotation, parameters, detail);
    if (!rotation) {
        return rotation.error();
    }
    const std::string id(world.id_of(effect_entity));
    auto made = make_part_entity(world, id, layer.name);
    if (!made) {
        return made.error();
    }
    const entt::entity entity = made.value();
    auto& ecs = world.ecs();
    json::Value fields = std::move(components).value();
    for (const std::string_view name : kEmitters) {
        if (json::Value* emitter = fields.find(name); emitter != nullptr) {
            const std::int64_t seed =
                emitter->find("seed") != nullptr && emitter->find("seed")->is_integral()
                    ? emitter->find("seed")->as_int()
                    : 0;
            (*emitter)["seed"] = seed + effect_seed + (static_cast<std::int64_t>(cycle) * 7919);
        }
    }
    for (const auto& [name, values] : fields.as_object()) {
        const ComponentType* type = world.components().find(name);
        if (type == nullptr) {
            VfxState& state = state_of(world);
            release_pooled_slot(world, state.part_slots, state.owned_part_slots, entity);
            return make_error(ErrorCode::InvalidArgument,
                              "layer " + layer.name + ": no component named \"" + name + "\"");
        }
        std::string at;
        if (auto assigned = type->assign(world, entity, values, at); !assigned) {
            VfxState& state = state_of(world);
            release_pooled_slot(world, state.part_slots, state.owned_part_slots, entity);
            return make_error(assigned.error().code, "layer " + layer.name + ": " + name +
                                                         (at.empty() ? "" : at) + ": " +
                                                         assigned.error().message);
        }
    }
    ecs.emplace_or_replace<VfxPart>(
        entity, VfxPart{.effect = id, .layer = layer.name, .cycle = cycle, .linger = -1.0F});
    const bool control = fields.find("Widget") != nullptr;
    if (control) {
        return entity;
    }
    if (flat) {
        Transform2D place;
        const Vec3 at = vec3_of(offset.value());
        place.position = {at.x, at.y};
        place.rotation = number(&rotation.value(), 0.0F);
        if (layer.world) {
            const Tree2D& tree = trees.ensure2(world);
            const Transform2D global = tree.global(effect_entity);
            place.position = affine(global).apply(place.position);
            place.rotation += global.rotation;
            place.top_level = true;
        }
        if (const auto* own = ecs.try_get<const Transform2D>(entity); own != nullptr) {
            place.scale = own->scale;
            place.skew = own->skew;
        }
        ecs.emplace_or_replace<Transform2D>(entity, place);
        if (ecs.all_of<Transform2D>(effect_entity)) {
            ecs.get<Transform2D>(effect_entity).children.push_back(entity);
        }
        trees.dirty2 = true;
    } else {
        Transform3D place;
        place.position = vec3_of(offset.value());
        place.rotation = vec3_of(rotation.value());
        if (layer.world) {
            const Tree3D& tree = trees.ensure3(world);
            place.position = tree.global(effect_entity).apply(place.position);
            if (const auto* own = ecs.try_get<const Transform3D>(effect_entity); own != nullptr) {
                place.rotation = place.rotation + own->rotation;
            }
            place.top_level = true;
        }
        if (const auto* own = ecs.try_get<const Transform3D>(entity); own != nullptr) {
            place.scale = own->scale;
        }
        ecs.emplace_or_replace<Transform3D>(entity, place);
        if (ecs.all_of<Transform3D>(effect_entity)) {
            ecs.get<Transform3D>(effect_entity).children.push_back(entity);
        }
        trees.dirty3 = true;
    }
    return entity;
}

float camera_distance(const World& world, EffectRef ref, TickTrees& trees) {
    if (ref.flat) {
        const Tree2D& tree = trees.ensure2(world);
        if (trees.camera2 == entt::null) {
            return 0.0F;
        }
        const Vec2 d = tree.global(ref.entity).position - tree.global(trees.camera2).position;
        return to_float(std::sqrt((d.x * d.x) + (d.y * d.y)));
    }
    const Tree3D& tree = trees.ensure3(world);
    if (trees.camera3 == entt::null) {
        return 0.0F;
    }
    const Vec3 d = tree.global(ref.entity).origin - tree.global(trees.camera3).origin;
    return to_float(std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)));
}

void write_back(World& world, EffectRef ref, bool playing, float time) {
    auto& ecs = world.ecs();
    if (ref.flat) {
        auto& own = ecs.get<VisualEffect2D>(ref.entity);
        own.playing = playing;
        own.time = time;
    } else {
        auto& own = ecs.get<VisualEffect3D>(ref.entity);
        own.playing = playing;
        own.time = time;
    }
}

const Result<std::shared_ptr<const VfxRecipe>>&
cached_load_vfx(const World& world, std::string_view path, RecipeCache& cache) {
    if (const auto found = cache.find(path); found != cache.end()) {
        return found->second;
    }
    auto [inserted, _] = cache.emplace(std::string(path), load_vfx(world, path));
    return inserted->second;
}

void run_effect(World& world, EffectRef ref, PartMap& parts_by_effect, RecipeCache& recipe_cache,
                TickTrees& trees, std::vector<entt::entity>& gone, std::vector<entt::entity>& freed,
                double tick_seconds) {
    VfxState& state = state_of(world);
    auto& ecs = world.ecs();
    const auto read_fields = [&]() {
        struct Snapshot {
            std::string_view recipe;
            bool playing = true;
            float time = 0.0F;
            float speed_scale = 1.0F;
            float lod_bias = 1.0F;
            int seed = 0;
            bool free_on_finish = false;
            const json::Value* parameters = nullptr;
        };
        if (ref.flat) {
            const auto& own = ecs.get<const VisualEffect2D>(ref.entity);
            return Snapshot{.recipe = own.recipe,
                            .playing = own.playing,
                            .time = own.time,
                            .speed_scale = own.speed_scale,
                            .lod_bias = own.lod_bias,
                            .seed = own.seed,
                            .free_on_finish = own.free_on_finish,
                            .parameters = &own.parameters};
        }
        const auto& own = ecs.get<const VisualEffect3D>(ref.entity);
        return Snapshot{.recipe = own.recipe,
                        .playing = own.playing,
                        .time = own.time,
                        .speed_scale = own.speed_scale,
                        .lod_bias = own.lod_bias,
                        .seed = own.seed,
                        .free_on_finish = own.free_on_finish,
                        .parameters = &own.parameters};
    };
    const auto initial = read_fields();
    const std::string_view id_view = world.id_of(ref.entity);
    const std::string_view recipe_path = initial.recipe;
    const Result<std::shared_ptr<const VfxRecipe>>& loaded =
        cached_load_vfx(world, recipe_path, recipe_cache);
    std::string id_owned;
    const auto id_str = [&]() -> const std::string& {
        if (id_owned.empty()) {
            id_owned = std::string(id_view);
        }
        return id_owned;
    };
    auto parts_it = parts_by_effect.find(id_view);
    std::vector<Part>* parts = parts_it != parts_by_effect.end() ? &parts_it->second : nullptr;
    if (!loaded || loaded.value()->dimension != (ref.flat ? "2d" : "3d")) {
        const std::string message = !loaded ? loaded.error().message
                                            : "\"" + std::string(recipe_path) + "\" is a " +
                                                  loaded.value()->dimension + " effect, which a " +
                                                  (ref.flat ? "VisualEffect2D" : "VisualEffect3D") +
                                                  " can't play";
        if (state.failed.insert(std::string(id_view) + "|" + std::string(recipe_path)).second) {
            json::Value data;
            data["recipe"] = std::string(recipe_path);
            data["error"] = message;
            world.emit("vfx_failed", id_str(), std::move(data));
            log::warn("a visual effect can't play", {{"id", id_str()}, {"error", message}});
        }
        return;
    }
    const std::string stable_recipe(recipe_path);
    const VfxRecipe& recipe = *loaded.value();
    const EffectParamsView params_view = resolve_parameters(recipe, *initial.parameters);
    const json::Value& parameters = params_view.value();
    const float detail = recipe.lod.empty()
                             ? 1.0F
                             : vfx_detail(recipe, camera_distance(world, ref, trees) /
                                                      std::max(initial.lod_bias, 0.001F));
    bool playing = initial.playing;
    float time = initial.time;
    if (!playing) {
        if (parts != nullptr && !parts->empty()) {
            for (const Part& part : *parts) {
                end_part(world, part.entity, gone);
            }
            return;
        }
        const bool done = recipe.loop ? time > 0.0F : time >= recipe.duration;
        if (initial.free_on_finish && done) {
            freed.push_back(ref.entity);
        }
        return;
    }
    const float before = time;
    time += static_cast<float>(tick_seconds) * initial.speed_scale;
    if (before <= 0.0F) {
        json::Value data;
        data["recipe"] = stable_recipe;
        world.emit("vfx_started", id_str(), std::move(data));
    }
    bool finished = false;
    int cycle = 0;
    float local = time;
    if (recipe.loop) {
        cycle = static_cast<int>(std::floor(time / recipe.duration));
        local = time - (static_cast<float>(cycle) * recipe.duration);
    } else if (time >= recipe.duration) {
        finished = true;
        local = recipe.duration;
    }
    for (const VfxLayer& layer : recipe.layers) {
        const float length = vfx_layer_length(recipe, layer);
        const bool active = !finished && local >= layer.start && local < layer.start + length &&
                            layer.detail <= detail;
        Part* current_part = nullptr;
        if (parts != nullptr) {
            for (Part& part : *parts) {
                if (part.layer != layer.name) {
                    continue;
                }
                if (active && part.cycle == cycle) {
                    current_part = &part;
                } else {
                    end_part(world, part.entity, gone);
                }
            }
        }
        if (active && current_part == nullptr) {
            auto made = spawn_part(world, ref.entity, ref.flat, initial.seed, layer, parameters,
                                   detail, cycle, trees);
            if (!made) {
                if (state.failed.insert(id_str() + "|" + layer.name).second) {
                    json::Value data;
                    data["recipe"] = stable_recipe;
                    data["error"] = made.error().message;
                    world.emit("vfx_failed", id_str(), std::move(data));
                    log::warn("a visual effect's layer can't play",
                              {{"id", id_str()}, {"error", made.error().message}});
                }
                continue;
            }
            if (parts == nullptr) {
                parts = &parts_by_effect[id_str()];
            }
            parts->push_back({.entity = made.value(), .layer = layer.name, .cycle = cycle});
            current_part = &parts->back();
        }
        if (current_part != nullptr) {
            const float t = local - layer.start;
            for (const VfxCurve& curve : layer.curves) {
                auto value = eval_curve_fast(curve, t, length, parameters, detail);
                const Result<void> set =
                    value ? set_curve_target(world, state, current_part->entity, curve,
                                             value.value(), trees.dirty3, trees.dirty2)
                          : Result<void>(value.error());
                if (!set &&
                    state.failed.insert(id_str() + "|" + layer.name + "|" + curve.path).second) {
                    log::warn(
                        "a visual effect's curve can't be set",
                        {{"id", id_str()}, {"path", curve.path}, {"error", set.error().message}});
                }
            }
        }
    }
    if (finished) {
        playing = false;
        time = recipe.duration;
        json::Value data;
        data["recipe"] = stable_recipe;
        world.emit("vfx_finished", id_str(), std::move(data));
    }
    write_back(world, ref, playing, time);
}

void shake_cameras(World& world, double tick_seconds) {
    VfxState& state = state_of(world);
    state.seconds += tick_seconds;
    auto& ecs = world.ecs();
    const auto shake_at = [&](entt::entity entity, const CameraShake& shake, float distance) {
        if (!shake.enabled || shake.strength <= 0.0F) {
            return Vec2{};
        }
        float reach = 1.0F;
        if (shake.radius > 0.0F) {
            reach = std::max(0.0F, 1.0F - (distance / shake.radius));
        }
        const std::uint32_t seed = fnv1a_32(world.id_of(entity));
        const double phase = state.seconds * static_cast<double>(shake.frequency);
        const float strength = shake.strength * reach;
        return Vec2{shake_noise(phase, seed) * strength,
                    shake_noise(phase + 57.0, seed ^ 0x9E3779B9U) * strength};
    };
    {
        const Tree3D tree(world);
        const entt::entity camera = current_camera(world, tree);
        Vec2 offset;
        if (camera != entt::null) {
            const Vec3 eye = tree.global(camera).origin;
            for (const auto [entity, shake] : ecs.view<const CameraShake>().each()) {
                if (!ecs.all_of<Transform3D>(entity)) {
                    continue;
                }
                const Vec3 d = tree.global(entity).origin - eye;
                const auto distance = to_float(std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)));
                offset = offset + shake_at(entity, shake, distance);
            }
            auto& view = ecs.get<Camera3D>(camera);
            Vec2 base{view.h_offset, view.v_offset};
            if (camera == state.camera_3d && base.x == state.written_3d.x &&
                base.y == state.written_3d.y) {
                base = base - state.applied_3d;
            }
            if (offset.x != 0.0F || offset.y != 0.0F || camera != state.camera_3d ||
                state.applied_3d.x != 0.0F || state.applied_3d.y != 0.0F) {
                view.h_offset = static_cast<float>(base.x + offset.x);
                view.v_offset = static_cast<float>(base.y + offset.y);
            }
            state.written_3d = {view.h_offset, view.v_offset};
        }
        state.camera_3d = camera;
        state.applied_3d = offset;
    }
    {
        const Tree2D tree(world);
        const entt::entity camera = current_camera(world, tree);
        Vec2 offset;
        if (camera != entt::null) {
            const Vec2 eye = tree.global(camera).position;
            for (const auto [entity, shake] : ecs.view<const CameraShake>().each()) {
                if (!ecs.all_of<Transform2D>(entity)) {
                    continue;
                }
                const Vec2 d = tree.global(entity).position - eye;
                const auto distance = to_float(std::sqrt((d.x * d.x) + (d.y * d.y)));
                offset = offset + shake_at(entity, shake, distance);
            }
            auto& view = ecs.get<Camera2D>(camera);
            Vec2 base = view.offset;
            if (camera == state.camera_2d && base.x == state.written_2d.x &&
                base.y == state.written_2d.y) {
                base = base - state.applied_2d;
            }
            view.offset = base + offset;
            state.written_2d = view.offset;
        }
        state.camera_2d = camera;
        state.applied_2d = offset;
    }
}

std::optional<Vec3> event_position(const json::Value& data) {
    const json::Value* position = data.is_object() ? data.find("position") : nullptr;
    if (position == nullptr && data.is_object()) {
        position = data.find("at");
    }
    if (position == nullptr || !position->is_array()) {
        return std::nullopt;
    }
    const json::Array& items = position->as_array();
    if (items.size() < 2 || items.size() > 3) {
        return std::nullopt;
    }
    Vec3 out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!items[i].is_number()) {
            return std::nullopt;
        }
        const auto v = static_cast<real_t>(items[i].as_double());
        if (i == 0) {
            out.x = v;
        } else if (i == 1) {
            out.y = v;
        } else {
            out.z = v;
        }
    }
    return out;
}

void play_hooks(World& world) {
    constexpr std::size_t kMaxHooks = 16;
    auto& ecs = world.ecs();
    std::optional<Tree3D> tree3;
    std::optional<Tree2D> tree2;
    const auto place_of = [&](entt::entity entity, bool flat) {
        if (flat) {
            if (!tree2) {
                tree2.emplace(world);
            }
            const Vec2 at = tree2->global(entity).position;
            return Vec3{at.x, at.y, 0.0F};
        }
        if (!tree3) {
            tree3.emplace(world);
        }
        return tree3->global(entity).origin;
    };
    std::size_t played = 0;
    const std::vector<Event> events(world.events().begin(), world.events().end());
    for (const Event& event : events) {
        if (played >= kMaxHooks) {
            break;
        }
        const entt::entity entity = event.id.empty() ? entt::null : world.find(event.id);
        if (entity == entt::null) {
            continue;
        }
        VfxHooks hooks;
        bool flat = ecs.all_of<Transform2D>(entity) && !ecs.all_of<Transform3D>(entity);
        if (event.kind.starts_with("foliage_")) {
            const json::Value* type = event.data.is_object() ? event.data.find("type") : nullptr;
            if (type == nullptr || !type->is_string()) {
                continue;
            }
            hooks = foliage_vfx_hooks(world, type->as_string());
            flat = ecs.all_of<Foliage2D>(entity);
        } else {
            hooks = vfx_hooks_of(world, entity);
        }
        const auto found = hooks.find(event.kind);
        if (found == hooks.end() || found->second.empty()) {
            continue;
        }
        if (!ecs.any_of<Transform2D, Transform3D>(entity)) {
            continue;
        }
        const Vec3 at = event_position(event.data).value_or(place_of(entity, flat));
        if (play_vfx(world, found->second, event.id, event.kind, at, flat) != entt::null) {
            ++played;
        }
    }
    const auto keep_running = [&]<typename Vehicle, typename Effect>(bool flat) {
        std::vector<std::pair<entt::entity, bool>> vehicles;
        for (const auto [entity, vehicle] : ecs.view<const Vehicle>().each()) {
            vehicles.emplace_back(entity,
                                  vehicle.enabled && std::abs(vehicle.controls.throttle) > 0.01F);
        }
        for (const auto& [entity, running] : vehicles) {
            const VfxHooks hooks = vfx_hooks_of(world, entity);
            const auto found = hooks.find("running");
            if (found == hooks.end() || found->second.empty()) {
                continue;
            }
            const std::string id = std::string(world.id_of(entity)) + "_running";
            entt::entity effect = world.find(id);
            if (effect != entt::null && !ecs.all_of<Effect>(effect)) {
                continue;
            }
            if (!running) {
                if (effect != entt::null) {
                    auto& playing = ecs.get<Effect>(effect);
                    playing.playing = false;
                    playing.free_on_finish = true;
                }
                continue;
            }
            const Vec3 at = place_of(entity, flat);
            if (effect == entt::null) {
                auto made = world.acquire_pooled(id);
                if (!made) {
                    continue;
                }
                effect = made.value();
                Effect started;
                started.recipe = found->second;
                ecs.emplace<Effect>(effect, std::move(started));
            } else if (auto& playing = ecs.get<Effect>(effect); !playing.playing) {
                playing.playing = true;
                playing.free_on_finish = false;
                playing.time = 0.0F;
            }
            if (flat) {
                const Transform2D global = tree2->global(entity);
                auto& placed = ecs.get_or_emplace<Transform2D>(effect);
                placed.position = global.position;
                placed.rotation = global.rotation;
                placed.scale = global.scale;
            } else {
                auto& placed = ecs.get_or_emplace<Transform3D>(effect);
                placed.position = at;
                placed.rotation = euler(orthonormalized(tree3->global(entity)));
            }
        }
    };
    if (!ecs.view<const Vehicle3D>().empty()) {
        keep_running.template operator()<Vehicle3D, VisualEffect3D>(false);
    }
    if (!ecs.view<const Vehicle2D>().empty()) {
        keep_running.template operator()<Vehicle2D, VisualEffect2D>(true);
    }
}

void run(World& world, double tick_seconds) {
    play_hooks(world);
    auto& ecs = world.ecs();
    PartMap parts_by_effect;
    std::vector<entt::entity> gone;
    std::set<std::string, std::less<>> lingering;
    for (const auto [entity, part] : ecs.view<VfxPart>().each()) {
        if (part.linger >= 0.0F) {
            part.linger -= static_cast<float>(tick_seconds);
            const FluidParticles* left =
                ecs.any_of<Fluid3D, Fluid2D>(entity) ? fluid_particles(world, entity) : nullptr;
            const bool drained =
                left != nullptr && left->size() == 0 &&
                !ecs.any_of<Emitter3D, Emitter2D, GpuEmitter3D, GpuEmitter2D>(entity);
            if (part.linger <= 0.0F || drained) {
                part.linger = 0.0F;
                gone.push_back(entity);
            } else if (part.linger > 0.0F) {
                lingering.insert(part.effect);
            }
            continue;
        }
        const entt::entity effect = world.find(part.effect);
        if (effect == entt::null || !ecs.any_of<VisualEffect3D, VisualEffect2D>(effect)) {
            gone.push_back(entity);
            continue;
        }
        parts_by_effect[part.effect].push_back(
            {.entity = entity, .layer = part.layer, .cycle = part.cycle});
    }
    std::vector<entt::entity> freed;
    std::vector<EffectRef> effects;
    for (const auto entity : ecs.view<const VisualEffect3D>()) {
        effects.push_back({.entity = entity, .flat = false});
    }
    for (const auto entity : ecs.view<const VisualEffect2D>()) {
        effects.push_back({.entity = entity, .flat = true});
    }
    RecipeCache recipe_cache;
    TickTrees trees;
    for (const EffectRef ref : effects) {
        const bool playing = ref.flat ? ecs.get<const VisualEffect2D>(ref.entity).playing
                                      : ecs.get<const VisualEffect3D>(ref.entity).playing;
        if (!playing && !lingering.empty() && lingering.contains(world.id_of(ref.entity))) {
            continue;
        }
        run_effect(world, ref, parts_by_effect, recipe_cache, trees, gone, freed, tick_seconds);
    }
    VfxState& state = state_of(world);
    std::ranges::sort(gone);
    gone.erase(std::ranges::unique(gone).begin(), gone.end());
    for (const entt::entity entity : gone) {
        if (!world.valid(entity)) {
            continue;
        }
        if (const entt::entity effect = world.find(ecs.get<const VfxPart>(entity).effect);
            effect != entt::null) {
            if (auto* place = ecs.try_get<Transform3D>(effect); place != nullptr) {
                std::erase(place->children, entity);
            }
            if (auto* place = ecs.try_get<Transform2D>(effect); place != nullptr) {
                std::erase(place->children, entity);
            }
        }
        release_pooled_slot(world, state.part_slots, state.owned_part_slots, entity);
    }
    if (!freed.empty()) {
        std::erase_if(freed, [&](entt::entity entity) { return !world.valid(entity); });
        if (!freed.empty()) {
            std::ranges::sort(freed);
            freed.erase(std::ranges::unique(freed).begin(), freed.end());
            const auto is_freed = [&](entt::entity child) {
                return std::ranges::binary_search(freed, child);
            };
            for (auto [parent, place] : ecs.view<Transform3D>().each()) {
                if (!place.children.empty()) {
                    std::erase_if(place.children, is_freed);
                }
            }
            for (auto [parent, place] : ecs.view<Transform2D>().each()) {
                if (!place.children.empty()) {
                    std::erase_if(place.children, is_freed);
                }
            }
            for (const entt::entity entity : freed) {
                release_pooled_slot(world, state.effect_slots, state.owned_effect_slots, entity);
            }
        }
    }
    shake_cameras(world, tick_seconds);
}

}

bool is_vfx_path(std::string_view path) {
    return path.ends_with(kVfxSuffix);
}

json::Value vfx_schema() {
    static const json::Value schema = [] {
        auto parsed = json::parse(kSchema);
        SLASH_ASSERT(parsed.ok(), "the vfx schema parses");
        return std::move(parsed).value();
    }();
    return schema;
}

std::vector<json::ValidationError>
validate_vfx_impl(const json::Value& doc,
                  std::unordered_map<std::string, Expression>* compiled_out) {
    std::vector<json::ValidationError> errors = json::validate(doc, vfx_schema());
    if (!errors.empty()) {
        return errors;
    }
    const json::Value* dimension = doc.find("dimension");
    const bool flat = dimension != nullptr && dimension->as_string() == "2d";
    std::vector<std::pair<std::string, std::string>> found;
    std::set<std::string> names;
    const json::Array& layers = doc.find("layers")->as_array();
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const json::Value& layer = layers[i];
        const std::string at = "/layers/" + std::to_string(i);
        const std::string& name = layer.find("name")->as_string();
        const bool word = !name.empty() && std::ranges::all_of(name, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_';
        });
        if (!word) {
            errors.push_back({at + "/name", "a layer's name is letters, digits and underscores, "
                                            "as it names an entity"});
        }
        if (!names.insert(name).second) {
            errors.push_back({at + "/name", "another layer is named \"" + name + "\""});
        }
        if (const json::Value* offset = layer.find("offset"); offset != nullptr) {
            const std::size_t wanted = flat ? 2 : 3;
            if (offset->size() != wanted) {
                errors.push_back({at + "/offset",
                                  std::string("expected ") + (flat ? "[x, y] in a 2D effect"
                                                                   : "[x, y, z] in a 3D effect")});
            }
        }
        if (const json::Value* rotation = layer.find("rotation"); rotation != nullptr) {
            if (flat && rotation->is_array()) {
                errors.push_back({at + "/rotation", "expected radians in a 2D effect"});
            } else if (!flat && rotation->is_array() && rotation->size() != 3) {
                errors.push_back({at + "/rotation", "expected [x, y, z] radians in a 3D effect"});
            }
        }
        if (const json::Value* curves = layer.find("curves"); curves != nullptr) {
            for (const auto& [path, curve] : curves->as_object()) {
                const json::Value& keys = curve.is_array() ? curve : *curve.find("keys");
                float last = -1.0F;
                for (const json::Value& key : keys.as_array()) {
                    const auto time = static_cast<float>(key.as_array()[0].as_double());
                    if (time < last) {
                        errors.push_back({at + "/curves/" + json::pointer_escape(path),
                                          "keys must go in order of time"});
                        break;
                    }
                    last = time;
                }
                if (split(path).size() < 2) {
                    errors.push_back({at + "/curves/" + json::pointer_escape(path),
                                      "a path names a component and a field, such as "
                                      "PointLight3D/light_energy"});
                }
            }
        }
        expressions(layer, at, found);
    }
    if (const json::Value* lod = doc.find("lod"); lod != nullptr) {
        float distance = -1.0F;
        float detail = 2.0F;
        const json::Array& levels = lod->as_array();
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const auto d = static_cast<float>(levels[i].find("distance")->as_double());
            const auto x = static_cast<float>(levels[i].find("detail")->as_double());
            if (d <= distance || x > detail) {
                errors.push_back({"/lod/" + std::to_string(i),
                                  "levels go nearest first, each with no more detail than the "
                                  "one before"});
            }
            distance = d;
            detail = x;
        }
    }
    for (const auto& [at, text] : found) {
        auto parsed = parse_vfx_expression(text);
        if (!parsed) {
            errors.push_back({at, parsed.error().message});
        } else if (compiled_out != nullptr) {
            compiled_out->emplace(at, std::move(parsed).value());
        }
    }
    return errors;
}

std::vector<json::ValidationError> validate_vfx(const json::Value& doc) {
    return validate_vfx_impl(doc, nullptr);
}

Result<VfxRecipe> parse_vfx(const json::Value& doc) {
    std::unordered_map<std::string, Expression> precompiled;
    if (const std::vector<json::ValidationError> errors = validate_vfx_impl(doc, &precompiled);
        !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          (errors[0].path.empty() ? "" : errors[0].path + ": ") +
                              errors[0].message);
    }
    VfxRecipe recipe;
    if (const json::Value* name = doc.find("name"); name != nullptr) {
        recipe.name = name->as_string();
    }
    if (const json::Value* dimension = doc.find("dimension"); dimension != nullptr) {
        recipe.dimension = dimension->as_string();
    }
    recipe.duration = number(doc.find("duration"), 1.0F);
    if (const json::Value* loop = doc.find("loop"); loop != nullptr) {
        recipe.loop = loop->as_bool();
    }
    const json::Value* parameters = doc.find("parameters");
    recipe.parameters = parameters != nullptr ? *parameters : json::Value(json::Object{});
    const json::Array& layer_docs = doc.find("layers")->as_array();
    recipe.layers.reserve(layer_docs.size());
    for (std::size_t i = 0; i < layer_docs.size(); ++i) {
        const json::Value& item = layer_docs[i];
        const std::string layer_at = "/layers/" + std::to_string(i);
        VfxLayer layer;
        layer.name = item.find("name")->as_string();
        layer.start = number(item.find("start"), 0.0F);
        layer.duration = number(item.find("duration"), 0.0F);
        if (const json::Value* offset = item.find("offset"); offset != nullptr) {
            layer.offset = *offset;
            layer.compiled_offset = std::make_shared<const CompiledVfxValue>(
                compile_value(layer.offset, layer_at + "/offset", &precompiled));
        }
        if (const json::Value* rotation = item.find("rotation"); rotation != nullptr) {
            layer.rotation = *rotation;
            layer.compiled_rotation = std::make_shared<const CompiledVfxValue>(
                compile_value(layer.rotation, layer_at + "/rotation", &precompiled));
        }
        layer.components = *item.find("components");
        layer.compiled_components = std::make_shared<const CompiledVfxValue>(
            compile_value(layer.components, layer_at + "/components", &precompiled));
        if (const json::Value* curves = item.find("curves"); curves != nullptr) {
            for (const auto& [path, curve] : curves->as_object()) {
                VfxCurve out;
                out.path = path;
                const std::string curve_at = layer_at + "/curves/" + json::pointer_escape(path);
                if (curve.is_array()) {
                    out.keys = parse_keys(curve, curve_at, &precompiled);
                } else {
                    out.keys = parse_keys(*curve.find("keys"), curve_at + "/keys", &precompiled);
                    if (const json::Value* ease = curve.find("ease"); ease != nullptr) {
                        out.ease = ease->as_string();
                    }
                }
                out.compiled_target =
                    std::make_shared<const CompiledCurveTarget>(compile_curve_target(out.path));
                layer.curves.push_back(std::move(out));
            }
        }
        layer.detail = number(item.find("detail"), 0.0F);
        if (const json::Value* world = item.find("world"); world != nullptr) {
            layer.world = world->as_bool();
        }
        recipe.layers.push_back(std::move(layer));
    }
    if (const json::Value* lod = doc.find("lod"); lod != nullptr) {
        for (const json::Value& level : lod->as_array()) {
            recipe.lod.push_back({.distance = number(level.find("distance"), 0.0F),
                                  .detail = number(level.find("detail"), 1.0F)});
        }
    }
    if (const json::Value* budget = doc.find("budget"); budget != nullptr) {
        const auto count = [&](std::string_view name) {
            const json::Value* value = budget->find(name);
            return value != nullptr ? static_cast<int>(value->as_int()) : 0;
        };
        recipe.budget = {.particles = count("particles"),
                         .lights = count("lights"),
                         .sounds = count("sounds"),
                         .decals = count("decals"),
                         .layers = count("layers")};
    }
    return recipe;
}

Result<std::shared_ptr<const VfxRecipe>> load_vfx(const World& world, std::string_view path) {
    if (!is_vfx_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) + "\" is not a .vfx.json file");
    }
    asset::Assets* assets = asset::assets_of(world.ecs());
    VfxCache* cache = nullptr;
    std::optional<asset::FileStamp> current_stamp;
    if (assets != nullptr) {
        auto& ctx =
            const_cast<World&>(world).ecs().ctx(); // NOLINT(cppcoreguidelines-pro-type-const-cast)
        if (ctx.find<VfxCacheHolder>() == nullptr) {
            ctx.emplace<VfxCacheHolder>(std::make_shared<VfxCache>());
        }
        cache = ctx.get<VfxCacheHolder>().get();
        current_stamp = assets->stamp(path);
        if (current_stamp.has_value() && current_stamp->modified != 0) {
            const std::scoped_lock<std::mutex> lock(cache->mutex);
            if (const auto found = cache->entries.find(path);
                found != cache->entries.end() && found->second.stamp == current_stamp) {
                return found->second.recipe;
            }
        }
    }
    Result<std::string> text =
        make_error(ErrorCode::PlatformFailure, "the world has no files to read effects from");
    if (assets != nullptr) {
        text = assets->read(path, "vfx");
    } else if (world.file_reader()) {
        text = world.file_reader()(path);
    }
    if (!text) {
        return text.error();
    }
    if (cache != nullptr) {
        const std::scoped_lock<std::mutex> lock(cache->mutex);
        if (const auto found = cache->entries.find(path);
            found != cache->entries.end() && found->second.text == text.value()) {
            found->second.stamp = current_stamp;
            return found->second.recipe;
        }
    }
    auto doc = json::parse(text.value());
    if (!doc) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(path) + ": " + doc.error().message);
    }
    auto recipe = parse_vfx(doc.value());
    if (!recipe) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(path) + ": " + recipe.error().message);
    }
    auto shared = std::make_shared<const VfxRecipe>(std::move(recipe).value());
    if (cache != nullptr) {
        const std::scoped_lock<std::mutex> lock(cache->mutex);
        cache->entries[std::string(path)] = {
            .stamp = current_stamp, .text = text.value(), .recipe = shared};
    }
    return shared;
}

json::Value vfx_parameters(const VfxRecipe& recipe, const json::Value& own) {
    json::Value out =
        recipe.parameters.is_object() ? recipe.parameters : json::Value(json::Object{});
    if (own.is_object()) {
        for (const auto& [name, value] : own.as_object()) {
            out[name] = value;
        }
    }
    return out;
}

Result<json::Value> vfx_value(const json::Value& value, const json::Value& parameters, float detail,
                              const json::Value& extra) {
    if (value.is_string() && value.as_string().starts_with('=')) {
        auto parsed = parse_vfx_expression(std::string_view(value.as_string()).substr(1));
        if (!parsed) {
            return parsed.error();
        }
        auto result =
            parsed.value().execute([&](std::string_view name) -> std::optional<json::Value> {
                if (const json::Value* found = extra.find(name); found != nullptr) {
                    return *found;
                }
                if (const json::Value* found = parameters.find(name); found != nullptr) {
                    return *found;
                }
                if (name == "detail") {
                    return json::Value(static_cast<double>(detail));
                }
                return std::nullopt;
            });
        if (!result) {
            return make_error(result.error().code,
                              "\"" + value.as_string() + "\": " + result.error().message);
        }
        return tidy_number(std::move(result).value());
    }
    if (value.is_array()) {
        json::Array out;
        for (const json::Value& item : value.as_array()) {
            auto worked = vfx_value(item, parameters, detail, extra);
            if (!worked) {
                return worked.error();
            }
            out.push_back(std::move(worked).value());
        }
        return json::Value(std::move(out));
    }
    if (value.is_object()) {
        json::Value out = json::Object{};
        for (const auto& [key, item] : value.as_object()) {
            auto worked = vfx_value(item, parameters, detail, extra);
            if (!worked) {
                return worked.error();
            }
            out[key] = std::move(worked).value();
        }
        return out;
    }
    return value;
}

Result<json::Value> vfx_components(const VfxLayer& layer, const json::Value& parameters,
                                   float detail) {
    auto worked = layer.compiled_components
                      ? eval_compiled(*layer.compiled_components, parameters, detail)
                      : vfx_value(layer.components, parameters, detail);
    if (!worked) {
        return make_error(worked.error().code,
                          "layer " + layer.name + ": " + worked.error().message);
    }
    json::Value out = std::move(worked).value();
    for (const std::string_view name : kEmitters) {
        json::Value* emitter = out.find(name);
        if (emitter == nullptr || detail >= 1.0F) {
            continue;
        }
        const float full = number(emitter->find("amount"), 8.0F);
        (*emitter)["amount"] =
            static_cast<std::int64_t>(std::max(1.0F, std::floor((full * detail) + 0.5F)));
    }
    return out;
}

Result<json::Value> vfx_curve_value(const VfxCurve& curve, float t, float length,
                                    const json::Value& parameters, float detail) {
    const CurveVars vars{
        .t = static_cast<double>(t),
        .life = static_cast<double>(length > 0.0F ? std::clamp(t / length, 0.0F, 1.0F) : 0.0F)};
    json::Value fallback_extra;
    const auto value_at = [&](std::size_t index) -> Result<json::Value> {
        const VfxKey& key = curve.keys[index];
        if (key.compiled != nullptr) {
            return eval_compiled(*key.compiled, parameters, detail, nullptr, &vars);
        }
        if (!fallback_extra.is_object()) {
            fallback_extra = json::Object{};
            fallback_extra["t"] = vars.t;
            fallback_extra["life"] = vars.life;
        }
        return vfx_value(key.value, parameters, detail, fallback_extra);
    };
    if (curve.keys.empty()) {
        return json::Value{};
    }
    if (t <= curve.keys.front().time || curve.keys.size() == 1) {
        return value_at(0);
    }
    if (t >= curve.keys.back().time) {
        return value_at(curve.keys.size() - 1);
    }
    std::size_t next = 1;
    while (next < curve.keys.size() && curve.keys[next].time <= t) {
        ++next;
    }
    const std::size_t prev = next - 1;
    auto a = value_at(prev);
    if (!a) {
        return a.error();
    }
    if (curve.ease == "step") {
        return a;
    }
    auto b = value_at(next);
    if (!b) {
        return b.error();
    }
    const float span = curve.keys[next].time - curve.keys[prev].time;
    float w = span > 0.0F ? (t - curve.keys[prev].time) / span : 1.0F;
    if (curve.ease == "smooth") {
        w = w * w * (3.0F - (2.0F * w));
    }
    const auto blend = [w](const json::Value& x, const json::Value& y) -> json::Value {
        const double from = x.as_double();
        const double to = y.as_double();
        return from + ((to - from) * static_cast<double>(w));
    };
    if (a.value().is_number() && b.value().is_number()) {
        return blend(a.value(), b.value());
    }
    if (a.value().is_array() && b.value().is_array() && a.value().size() == b.value().size()) {
        json::Array out;
        for (std::size_t i = 0; i < a.value().size(); ++i) {
            const json::Value& x = a.value().as_array()[i];
            const json::Value& y = b.value().as_array()[i];
            if (!x.is_number() || !y.is_number()) {
                return a;
            }
            out.emplace_back(blend(x, y));
        }
        return json::Value(std::move(out));
    }
    return a;
}

float vfx_layer_length(const VfxRecipe& recipe, const VfxLayer& layer) {
    const float left = std::max(recipe.duration - layer.start, 0.0F);
    return layer.duration > 0.0F ? std::min(layer.duration, left) : left;
}

float vfx_detail(const VfxRecipe& recipe, float distance) {
    float detail = 1.0F;
    for (const VfxLod& level : recipe.lod) {
        if (distance >= level.distance) {
            detail = level.detail;
        }
    }
    return detail;
}

Result<VfxCost> vfx_cost(const VfxRecipe& recipe, const json::Value& parameters, float detail) {
    struct LayerCost {
        float start = 0.0F;
        float end = 0.0F;
        VfxCost cost;
    };
    std::vector<LayerCost> costs;
    for (const VfxLayer& layer : recipe.layers) {
        if (layer.detail > detail) {
            continue;
        }
        auto components = vfx_components(layer, parameters, detail);
        if (!components) {
            return components.error();
        }
        LayerCost out{.start = layer.start,
                      .end = layer.start + vfx_layer_length(recipe, layer),
                      .cost = {.layers = 1}};
        for (const auto& [name, fields] : components.value().as_object()) {
            if (is_one_of(name, kEmitters)) {
                const json::Value* amount = fields.find("amount");
                out.cost.particles += amount != nullptr && amount->is_number()
                                          ? static_cast<int>(amount->as_double())
                                          : 8;
            } else if (is_one_of(name, kLights)) {
                ++out.cost.lights;
            } else if (is_one_of(name, kSounds)) {
                ++out.cost.sounds;
            } else if (name == "Decal") {
                ++out.cost.decals;
            }
        }
        costs.push_back(out);
    }
    VfxCost busiest;
    for (const LayerCost& at : costs) {
        VfxCost now;
        for (const LayerCost& other : costs) {
            if (other.start <= at.start && at.start < std::max(other.end, other.start + 1e-4F)) {
                now.particles += other.cost.particles;
                now.lights += other.cost.lights;
                now.sounds += other.cost.sounds;
                now.decals += other.cost.decals;
                now.layers += other.cost.layers;
            }
        }
        busiest.particles = std::max(busiest.particles, now.particles);
        busiest.lights = std::max(busiest.lights, now.lights);
        busiest.sounds = std::max(busiest.sounds, now.sounds);
        busiest.decals = std::max(busiest.decals, now.decals);
        busiest.layers = std::max(busiest.layers, now.layers);
    }
    return busiest;
}

std::vector<std::string> vfx_over_budget(const VfxRecipe& recipe, const VfxCost& cost) {
    std::vector<std::string> out;
    const auto check = [&](std::string_view what, int spent, int limit) {
        if (limit > 0 && spent > limit) {
            out.push_back(std::string(what) + ": " + std::to_string(spent) + " of " +
                          std::to_string(limit));
        }
    };
    check("particles", cost.particles, recipe.budget.particles);
    check("lights", cost.lights, recipe.budget.lights);
    check("sounds", cost.sounds, recipe.budget.sounds);
    check("decals", cost.decals, recipe.budget.decals);
    check("layers", cost.layers, recipe.budget.layers);
    return out;
}

void add_vfx_system(World& world) {
    world.add_reset([](World& w) {
        if (auto* held = w.ecs().ctx().find<VfxStateHolder>(); held != nullptr) {
            **held = VfxState{};
        }
    });
    world.add_system("vfx", [](World& w, double tick_seconds) { run(w, tick_seconds); },
                     {.doc = "Plays each VisualEffect3D's and VisualEffect2D's recipe, its layers "
                             "as entities under it, and shakes the current cameras by "
                             "CameraShakes.",
                      .priority = 1090});
}

entt::entity vfx_layer_entity(const World& world, entt::entity effect, std::string_view layer) {
    const std::string_view id = world.id_of(effect);
    for (const auto [entity, part] : world.ecs().view<const VfxPart>().each()) {
        if (part.effect == id && part.layer == layer && part.linger < 0.0F) {
            return entity;
        }
    }
    return entt::null;
}

json::Value vfx_hooks_schema() {
    return json::parse(R"({"type": "object",
        "description": "Effects it plays, by the world event that plays them: each key an event kind about it (such as creature_attacked, vehicle_hit, killed or foliage_harvested; a vehicle's running plays while its throttle is open), each value a .vfx.json file.",
        "additionalProperties": {"type": "string", "pattern": "\\.vfx\\.json$"}})")
        .value();
}

VfxHooks read_vfx_hooks(const json::Value& doc) {
    VfxHooks out;
    const json::Value* hooks = doc.is_object() ? doc.find("vfx") : nullptr;
    if (hooks == nullptr || !hooks->is_object()) {
        return out;
    }
    for (const auto& [kind, recipe] : hooks->as_object()) {
        if (recipe.is_string()) {
            out.emplace(kind, recipe.as_string());
        }
    }
    return out;
}

VfxHooks vfx_hooks_of(const World& world, entt::entity entity) {
    const auto& ecs = world.ecs();
    if (!world.valid(entity)) {
        return {};
    }
    const auto hooks = [](const auto& loaded) { return loaded ? loaded.value()->vfx : VfxHooks{}; };
    if (const auto* c = ecs.try_get<Creature3D>(entity); c != nullptr && !c->recipe.empty()) {
        return hooks(load_creature(world, c->recipe));
    }
    if (const auto* c = ecs.try_get<Creature2D>(entity); c != nullptr && !c->recipe.empty()) {
        return hooks(load_creature(world, c->recipe));
    }
    if (const auto* v = ecs.try_get<Vehicle3D>(entity); v != nullptr && !v->recipe.empty()) {
        return hooks(load_vehicle(world, v->recipe));
    }
    if (const auto* v = ecs.try_get<Vehicle2D>(entity); v != nullptr && !v->recipe.empty()) {
        return hooks(load_vehicle(world, v->recipe));
    }
    if (const auto* c = ecs.try_get<Character2D>(entity); c != nullptr && !c->recipe.empty()) {
        return hooks(load_character(world, c->recipe));
    }
    if (const auto* m = ecs.try_get<Model3D>(entity); m != nullptr && is_character_path(m->mesh)) {
        return hooks(load_character(world, m->mesh));
    }
    if (const auto* g = ecs.try_get<Grains3D>(entity); g != nullptr && !g->recipe.empty()) {
        return hooks(load_grains(world, g->recipe, g->overrides));
    }
    if (const auto* g = ecs.try_get<Grains2D>(entity); g != nullptr && !g->recipe.empty()) {
        return hooks(load_grains(world, g->recipe, g->overrides));
    }
    return {};
}

VfxHooks foliage_vfx_hooks(const World& world, std::string_view path) {
    if (!is_foliage_path(path)) {
        return {};
    }
    asset::Assets* assets = asset::assets_of(world.ecs());
    if (assets == nullptr) {
        return {};
    }
    const auto doc = assets->load<json::Value>(path);
    if (!doc) {
        return {};
    }
    return read_vfx_hooks(*doc.value());
}

entt::entity play_vfx(World& world, std::string_view recipe, std::string_view near,
                      std::string_view what, Vec3 position, bool flat) {
    if (recipe.empty()) {
        return entt::null;
    }
    VfxState& state = state_of(world);
    const std::string base =
        std::string(near.empty() ? "vfx" : near) + "_" + std::string(what.empty() ? "vfx" : what);
    const Result<entt::entity> created =
        acquire_pooled_slot(world, state.effect_slots, state.owned_effect_slots, base, 9999);
    if (!created) {
        return entt::null;
    }
    const entt::entity made = created.value();
    auto& ecs = world.ecs();
    if (flat) {
        Transform2D placed;
        placed.position = {position.x, position.y};
        ecs.emplace<Transform2D>(made, placed);
        VisualEffect2D effect;
        effect.recipe = std::string(recipe);
        effect.free_on_finish = true;
        ecs.emplace<VisualEffect2D>(made, std::move(effect));
    } else {
        Transform3D placed;
        placed.position = position;
        ecs.emplace<Transform3D>(made, placed);
        VisualEffect3D effect;
        effect.recipe = std::string(recipe);
        effect.free_on_finish = true;
        ecs.emplace<VisualEffect3D>(made, std::move(effect));
    }
    return made;
}

CameraShakeOffsets camera_shake_offsets(const World& world) {
    const auto* held = world.ecs().ctx().find<VfxStateHolder>();
    if (held == nullptr) {
        return {};
    }
    return {.camera_3d = (*held)->applied_3d, .camera_2d = (*held)->applied_2d};
}

namespace detail {
std::uint64_t vfx_expression_parse_count() noexcept {
    return g_vfx_expression_parse_count.load(std::memory_order_relaxed);
}
std::uint64_t vfx_json_reflection_count() noexcept {
    return g_vfx_json_reflection_count.load(std::memory_order_relaxed);
}
Result<json::Value> vfx_eval_curve_fast_json(const VfxCurve& curve, float t, float length,
                                             const json::Value& parameters, float detail) {
    auto evaluated = eval_curve_fast(curve, t, length, parameters, detail);
    if (!evaluated) {
        return evaluated.error();
    }
    return curve_value_to_json(evaluated.value());
}
}

}
