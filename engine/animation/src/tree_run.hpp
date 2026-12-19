// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once


#include "internal.hpp"

#include "slash/animation/tree.hpp"
#include "slash/core/json.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::animation::detail {

struct PlaybackInfo {
    double time = 0.0;
    double delta = 0.0;
    double start = 0.0;
    double end = 0.0;
    bool seeked = false;
    bool external = false;
    LoopedFlag looped = LoopedFlag::None;
    float weight = 0.0F;
};

struct AnimationInstance {
    std::string name;
    const Animation* animation = nullptr;
    PlaybackInfo info;
    std::vector<float> track_weights;
};

struct TreeSignal {
    std::string kind;
    std::string animation;
};

struct TreeTick {
    std::vector<AnimationInstance> instances;
    std::vector<TreeSignal> signals;
    std::string invalid;
};

class TreeParameters {
public:
    TreeParameters(const std::vector<TreeParameter>& list, json::Object& inputs,
                   json::Object& state);

    [[nodiscard]] json::Value get(const TreeNode& node, std::string_view name) const;
    void set(const TreeNode& node, std::string_view name, json::Value value);

private:
    std::map<std::string, const TreeParameter*, std::less<>> by_key_;
    json::Object& inputs_;
    json::Object& state_;
};

struct TreeContext {
    const AnimationTreeResource& tree;
    std::function<const Animation*(const std::string& name)> animation;
    std::size_t track_count = 0;
    const std::vector<std::vector<int>>& filters;
    std::uint64_t seed = 0;
};

[[nodiscard]] TreeTick run_tree(const TreeContext& context, TreeParameters& parameters,
                                double delta, bool started);

[[nodiscard]] double sample_curve(const TreeCurve& curve, double offset);

}
