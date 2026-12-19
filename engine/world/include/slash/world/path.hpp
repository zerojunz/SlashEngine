// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <entt/entity/entity.hpp>
#include <memory>
#include <string>
#include <vector>

namespace slash::world {

class World;

class Curve2D {
public:
    Curve2D() = default;
    Curve2D(const std::vector<CurvePoint2D>& points, float bake_interval);

    [[nodiscard]] float length() const { return length_; }
    [[nodiscard]] Vec2 sample(float offset, bool cubic = false) const;
    [[nodiscard]] Affine2D sample_with_rotation(float offset, bool cubic = false) const;
    [[nodiscard]] Vec2 closest_point(Vec2 to) const;
    [[nodiscard]] float closest_offset(Vec2 to) const;
    [[nodiscard]] const std::vector<Vec2>& points() const { return points_; }

private:
    struct Interval {
        int index = 0;
        float fraction = 0.0F;
    };
    [[nodiscard]] Interval find(float offset) const;

    std::vector<Vec2> points_;
    std::vector<Vec2> forward_;
    std::vector<float> distances_;
    float length_ = 0.0F;
};

class Curve3D {
public:
    Curve3D() = default;
    Curve3D(const std::vector<CurvePoint3D>& points, bool closed, float bake_interval,
            bool up_vector_enabled);

    [[nodiscard]] float length() const { return length_; }
    [[nodiscard]] Vec3 sample(float offset, bool cubic = false) const;
    [[nodiscard]] Affine3D sample_with_rotation(float offset, bool cubic = false,
                                                bool apply_tilt = false) const;
    [[nodiscard]] float sample_tilt(float offset) const;
    [[nodiscard]] Vec3 sample_up_vector(float offset, bool apply_tilt = false) const;
    [[nodiscard]] Vec3 closest_point(Vec3 to) const;
    [[nodiscard]] float closest_offset(Vec3 to) const;
    [[nodiscard]] const std::vector<Vec3>& points() const { return points_; }
    [[nodiscard]] bool up_vector_enabled() const { return up_vector_enabled_; }

private:
    struct Interval {
        int index = 0;
        float fraction = 0.0F;
    };
    [[nodiscard]] Interval find(float offset) const;
    [[nodiscard]] Affine3D posture(Interval interval, bool apply_tilt) const;

    std::vector<Vec3> points_;
    std::vector<float> tilts_;
    std::vector<Vec3> up_;
    std::vector<Vec3> forward_;
    std::vector<float> distances_;
    float length_ = 0.0F;
    bool up_vector_enabled_ = true;
};

[[nodiscard]] std::shared_ptr<const Curve2D> curve_2d(const World& world, entt::entity entity);
[[nodiscard]] std::shared_ptr<const Curve3D> curve_3d(const World& world, entt::entity entity);

[[nodiscard]] float wrap_progress(float progress, float length, bool loop);

[[nodiscard]] Transform2D follow(const SplineFollower2D& follower, const Curve2D& curve,
                                 const Transform2D& transform);
[[nodiscard]] Transform3D follow(const SplineFollower3D& follower, const Curve3D& curve,
                                 const Transform3D& transform);

void add_path_systems(World& world);

struct PathProblem {
    entt::entity entity = entt::null;
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<PathProblem> check_paths(const World& world);

}
