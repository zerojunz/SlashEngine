// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/creature.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::animation {

inline constexpr std::string_view kAnimationSuffix = ".anim.json";

enum class LoopMode : std::uint8_t { None, Linear, PingPong };

enum class Interpolation : std::uint8_t { Nearest, Linear, Cubic, LinearAngle, CubicAngle };

enum class UpdateMode : std::uint8_t { Auto, Continuous, Discrete };

enum class TrackType : std::uint8_t { Value, Bezier, Event, Node, Animation, Audio };

inline constexpr std::string_view kStopAnimation = "[stop]";

struct Key {
    double time = 0.0;
    json::Value value;
    double transition = 1.0;
    std::array<double, 2> in{};
    std::array<double, 2> out{};
    double start_offset = 0.0;
    double end_offset = 0.0;
};

struct Track {
    TrackType type = TrackType::Value;
    std::string path;
    std::string event;
    std::string node;
    std::string target;
    scene3d::NodeProperty property = scene3d::NodeProperty::Position;
    Interpolation interpolation = Interpolation::Linear;
    UpdateMode update = UpdateMode::Auto;
    bool loop_wrap = true;
    bool use_blend = true;
    std::vector<Key> keys;
};

struct ModelClip {
    std::string model;
    std::string animation;
};

struct AnimationLayer {
    std::string name;
    float weight = 1.0F;
    float amplitude = 1.0F;
    std::map<std::string, world::MotionBone, std::less<>> bones;
    std::vector<world::MotionWave> add;
};

struct Animation {
    double length = 1.0;
    LoopMode loop = LoopMode::None;
    std::vector<Track> tracks;
    ModelClip from;
    std::map<std::string, double, std::less<>> markers;
    bool own_length = true;
    bool own_loop = true;
    double speed = 1.0;
    std::vector<AnimationLayer> layers;
    std::shared_ptr<const scene3d::Model> layered;
};

struct AnimationLibrary {
    std::map<std::string, Animation, std::less<>> animations;
};

[[nodiscard]] std::string_view loop_mode_name(LoopMode mode);
[[nodiscard]] std::string_view interpolation_name(Interpolation interpolation);
[[nodiscard]] std::string_view node_property_name(scene3d::NodeProperty property);
[[nodiscard]] std::string_view track_type_name(TrackType type);

[[nodiscard]] bool has_node_tracks(const Animation& animation);

[[nodiscard]] std::shared_ptr<const scene3d::Model>
node_animations(const AnimationLibrary& library);

[[nodiscard]] json::Value sample_node(const Animation& animation, const Track& track, double time);

[[nodiscard]] json::Value animation_schema();

[[nodiscard]] std::vector<json::ValidationError>
validate_animation_library(const json::Value& doc,
                           const world::ComponentRegistry* components = nullptr);

[[nodiscard]] Result<AnimationLibrary> parse_animation_library(const json::Value& doc);

[[nodiscard]] bool is_model_library(std::string_view path);

[[nodiscard]] AnimationLibrary model_library(const scene3d::Model& model, std::string_view path);

[[nodiscard]] Result<void> resolve_clip(Animation& animation, const scene3d::Model& model);

[[nodiscard]] const scene3d::Model& clip_source(const Animation& animation,
                                                const scene3d::Model& model);

struct Target {
    const world::ComponentType* component = nullptr;
    std::string field;
    std::vector<std::string> part;
    json::Value schema;
    bool discrete = false;
};

[[nodiscard]] Result<Target> resolve_target(std::string_view path,
                                            const world::ComponentRegistry& components);

[[nodiscard]] json::Value sample(const Animation& animation, const Track& track, double time,
                                 bool discrete);

[[nodiscard]] Result<void> apply(world::World& world, entt::entity entity, const Target& target,
                                 const json::Value& value);

[[nodiscard]] std::vector<json::ValidationError> check_players(const json::Value& as_written,
                                                               const world::FileReader& reader);

void make_current_camera(world::World& world, entt::entity camera);

[[nodiscard]] Result<void> seek(world::World& world, asset::Assets& assets, entt::entity entity,
                                double time, std::string_view animation = {});

void add_asset_types(asset::Assets& assets);

void add_systems(world::World& world, asset::Assets& assets);

void install(world::World& world, asset::Assets& assets);

}
