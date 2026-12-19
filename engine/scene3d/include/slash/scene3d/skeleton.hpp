#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

struct NodePose {
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};

    friend bool operator==(const NodePose&, const NodePose&) = default;
};

struct ClipSample {
    std::string model;
    std::string animation;
    double time = 0.0;
    float weight = 1.0F;
    std::map<std::string, float> node_weights{}; // NOLINT(readability-redundant-member-init)
    std::shared_ptr<const Model> source{};       // NOLINT(readability-redundant-member-init)

    friend bool operator==(const ClipSample&, const ClipSample&) = default;
};

[[nodiscard]] Quat multiply(const Quat& a, const Quat& b);
[[nodiscard]] Quat inverse(const Quat& q);
[[nodiscard]] Quat normalized(const Quat& q);
[[nodiscard]] Quat slerp(const Quat& from, const Quat& to, float weight);
[[nodiscard]] Vec3 xform_inv(const Quat& q, Vec3 v);

[[nodiscard]] std::vector<NodePose> rest_pose(const Model& model);

[[nodiscard]] int find_node(const Model& model, std::string_view name);

[[nodiscard]] std::vector<int> node_map(const Model& target, const Model& source);

[[nodiscard]] std::array<float, 4> sample_track(const NodeTrack& track, double time, double length,
                                                bool loop);

void blend_animation(const Model& target, const Model& source, const ModelAnimation& animation,
                     double time, float weight, std::span<const int> map,
                     std::vector<NodePose>& pose);
void blend_animation(const Model& target, const Model& source, const ModelAnimation& animation,
                     double time, std::span<const float> weights, std::span<const int> map,
                     std::vector<NodePose>& pose);

void apply_skeleton(const Model& model, const world::Skeleton3D& skeleton,
                    std::vector<NodePose>& pose);

[[nodiscard]] world::Affine3D node_transform(const NodePose& pose);

[[nodiscard]] NodePose decompose(const world::Affine3D& transform);

[[nodiscard]] std::vector<world::Affine3D> node_globals(const Model& model,
                                                        std::span<const NodePose> pose);

[[nodiscard]] std::vector<world::Affine3D>
joint_transforms(const ModelSkin& skin, std::span<const world::Affine3D> globals);

void skin_vertices(const ModelSurface& surface, std::span<const world::Affine3D> joints,
                   std::vector<render::Vertex3D>& out);
void skin_vertices(std::span<const render::Vertex3D> vertices,
                   std::span<const VertexWeights> weights, std::span<const world::Affine3D> joints,
                   std::span<render::Vertex3D> out);

[[nodiscard]] std::vector<NodePose> blend_poses(std::span<const NodePose> a,
                                                std::span<const NodePose> b, float weight);

using ClipSource =
    std::function<std::vector<ClipSample>(const world::World& world, entt::entity entity)>;
void set_clip_source(world::World& world, ClipSource source);
[[nodiscard]] std::vector<ClipSample> clips(const world::World& world, entt::entity entity);

using ModelLoader = std::function<Result<std::shared_ptr<const Model>>(const std::string& path)>;

[[nodiscard]] std::vector<NodePose> pose_of(const Model& model, std::span<const ClipSample> clips,
                                            const world::Skeleton3D* skeleton,
                                            const ModelLoader& load);

struct SkeletonProblem {
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<SkeletonProblem> check_skeleton(const world::Skeleton3D& skeleton,
                                                          const Model* model);

}
