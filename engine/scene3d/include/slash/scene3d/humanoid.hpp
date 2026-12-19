// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

enum class TailDirection : std::uint8_t { AverageChildren, SpecificChild, End };

struct ProfileBone {
    std::string_view name;
    std::string_view parent;
    TailDirection tail_direction = TailDirection::AverageChildren;
    std::string_view tail;
    std::array<float, 9> basis{};
    Vec3 origin;
    std::string_view group;
    bool required = false;
};

[[nodiscard]] std::span<const ProfileBone> humanoid_profile();
[[nodiscard]] int find_profile_bone(std::string_view name);
inline constexpr std::string_view kProfileRoot = "Root";
inline constexpr std::string_view kScaleBaseBone = "Hips";

using BoneMap = std::map<std::string, std::string, std::less<>>;

[[nodiscard]] BoneMap auto_map_bones(const Model& model);

struct RetargetOptions {
    BoneMap bone_map;
    bool fix_silhouette = false;
    float silhouette_threshold = 15.0F;
    float base_height_adjustment = 0.0F;
    std::vector<std::string> silhouette_filter{}; // NOLINT(readability-redundant-member-init)
    bool remove_unimportant_positions = true;
    bool keep_global_rest_on_leftovers = true;
};

struct RetargetReport {
    std::vector<std::string> missing;
    std::vector<std::string> unmapped;
    std::map<std::string, std::string> moved_aside{}; // NOLINT(readability-redundant-member-init)
    float motion_scale = 1.0F;
};

[[nodiscard]] Result<RetargetReport> retarget_model(Model& model, const RetargetOptions& options);

[[nodiscard]] float motion_scale(const Model& model);

[[nodiscard]] Result<Model> rig_humanoid(const Model& model);

}
