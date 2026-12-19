// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/animation/animation.hpp"
#include "slash/core/expression.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::animation {

inline constexpr std::string_view kTreeSuffix = ".animtree.json";

enum class TreeNodeType : std::uint8_t {
    Animation,
    BlendTree,
    BlendSpace1D,
    BlendSpace2D,
    OneShot,
    Add2,
    Add3,
    Blend2,
    Blend3,
    Sub2,
    TimeScale,
    TimeSeek,
    Transition,
    StateMachine,
    Output,
};

enum class PlayMode : std::uint8_t { Forward, Backward };
enum class BlendMode : std::uint8_t { Interpolated, Discrete, DiscreteCarry };
enum class MixMode : std::uint8_t { Blend, Add };

using TreeCurve = std::vector<std::array<double, 2>>;

enum class StateMachineType : std::uint8_t { Root, Nested, Grouped };
enum class SwitchMode : std::uint8_t { Immediate, Sync, AtEnd };
enum class AdvanceMode : std::uint8_t { Disabled, Enabled, Auto };

struct MachineState {
    std::string name;
    int node = -1;
    Vec2 position;
};

struct MachineTransition {
    std::string from;
    std::string to;
    std::string advance_condition;
    Expression advance_expression;
    double xfade_time = 0.0;
    TreeCurve xfade_curve;
    int priority = 1;
    SwitchMode switch_mode = SwitchMode::Immediate;
    AdvanceMode advance_mode = AdvanceMode::Enabled;
    bool break_loop_at_end = false;
    bool reset = true;
};

struct TransitionInput {
    std::string name;
    bool auto_advance = false;
    bool break_loop_at_end = false;
    bool reset = true;
};

struct TreeNode {
    std::string name;
    std::string path;
    std::vector<int> children;
    std::vector<int> inputs;

    std::string animation;
    double timeline_length = 1.0;
    double start_offset = 0.0;

    std::vector<std::string> filters;

    double fadein_time = 0.0;
    double fadeout_time = 0.0;
    TreeCurve fadein_curve;
    TreeCurve fadeout_curve;
    double autorestart_delay = 1.0;
    double autorestart_random_delay = 0.0;

    double xfade_time = 0.0;
    TreeCurve xfade_curve;
    std::vector<TransitionInput> transitions;

    std::vector<Vec2> positions;
    std::string x_label = "x";
    std::string y_label = "y";
    std::vector<std::array<int, 3>> triangles;

    std::vector<MachineState> states;
    std::vector<MachineTransition> machine_transitions;

    int parent = -1;
    Vec2 min_space{-1.0F, -1.0F};
    Vec2 max_space{1.0F, 1.0F};
    Vec2 snap{0.1F, 0.1F};

    TreeNodeType type = TreeNodeType::Animation;

    BlendMode blend_mode = BlendMode::Interpolated;
    bool auto_triangles = true;

    PlayMode play_mode = PlayMode::Forward;
    bool advance_on_start = false;
    bool use_custom_timeline = false;
    bool stretch_time_scale = true;
    LoopMode loop_mode = LoopMode::None;

    bool filter_enabled = false;
    bool sync = false;

    bool break_loop_at_end = false;
    bool autorestart = false;
    MixMode mix_mode = MixMode::Blend;

    bool explicit_elapse = true;

    bool allow_transition_to_self = false;

    StateMachineType state_machine_type = StateMachineType::Root;
    bool reset_ends = false;
};

struct AnimationTreeResource {
    std::vector<TreeNode> nodes;
    json::Object variables;
    std::vector<std::string> triggers;
};

[[nodiscard]] std::string_view tree_node_type_name(TreeNodeType type);
[[nodiscard]] std::vector<std::string> tree_node_input_names(const TreeNode& node);
[[nodiscard]] bool tree_node_has_filter(TreeNodeType type);

[[nodiscard]] json::Value tree_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_tree(const json::Value& doc);

[[nodiscard]] Result<AnimationTreeResource> parse_tree(const json::Value& doc);

struct TreeParameter {
    std::string key;
    std::string name;
    int node = 0;
    json::Value default_value;
    bool input = false;
    std::string doc;
};

[[nodiscard]] std::vector<TreeParameter> tree_parameters(const AnimationTreeResource& tree);

[[nodiscard]] std::string check_parameter(const AnimationTreeResource& tree,
                                          const TreeParameter& parameter, const json::Value& value);

[[nodiscard]] std::string value_track_name(const Track& track);
[[nodiscard]] std::string event_track_name(const Track& track);
[[nodiscard]] std::string track_name(const Track& track);

[[nodiscard]] std::vector<json::ValidationError> check_trees(const json::Value& as_written,
                                                             const world::FileReader& reader);

}
