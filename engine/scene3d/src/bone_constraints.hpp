// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace slash::scene3d::detail {

struct LookAtState {
    Vec3 forward_vector;
    Vec3 forward_vector_nrm;
    Quat from_q;
    Quat prev_q;
    float remaining = 0.0F;
};

struct LookAtPlaces {
    std::optional<Vec3> target;
    std::optional<Vec3> origin_external;
};

void run_look_at(const world::BoneLookAt3D& modifier, const Model& model,
                 std::vector<NodePose>& pose, const LookAtPlaces& places, LookAtState& state,
                 double delta);

using NodePlace = std::function<std::optional<world::Affine3D>(entt::entity)>;
void run_copy_transform(const world::BoneCopy3D& modifier, const Model& model,
                        std::vector<NodePose>& pose, const NodePlace& node_place);

}
