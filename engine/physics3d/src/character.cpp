// Character movement: move_and_slide, on Space::test_motion.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "space.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <ranges>
#include <vector>

namespace slash::physics3d::detail {

namespace {

using world::CharacterMover3D;

constexpr float kFloorAngleThreshold = 0.01F;

struct CollisionState {
    bool floor = false;
    bool wall = false;
    bool ceiling = false;
};

constexpr CollisionState kApplyAll{.floor = true, .wall = true, .ceiling = true};

bool equal_approx(float a, float b) {
    if (a == b) {
        return true;
    }
    const float tolerance = std::max(kEpsilon * std::abs(a), kEpsilon);
    return std::abs(a - b) < tolerance;
}

bool equal_approx(Vec3 a, Vec3 b) {
    return equal_approx(a.x, b.x) && equal_approx(a.y, b.y) && equal_approx(a.z, b.z);
}

Vec3 divided(Vec3 v, float s) {
    return {v.x / s, v.y / s, v.z / s};
}

Vec3 negated(Vec3 v) {
    return v * -1.0F;
}

float length_squared(Vec3 v) {
    return dot(v, v);
}

class Mover {
public:
    Mover(const Space& space, Body& body, world::Affine3D& transform, CharacterMover3D& character)
        : space_(&space), body_(&body), transform_(&transform), c_(&character),
          grounded_mode_(character.movement != "floating"), up_(normalized(character.up)),
          margin_(character.safe_margin), floor_normal_(character.floor_normal),
          wall_normal_(character.wall_normal), platform_velocity_(character.platform_velocity),
          platform_(body.platform), platform_layer_(body.platform_layer) {}

    void move_and_slide(float delta) {
        CharacterMover3D& c = *c_;
        Vec3 current_platform_velocity = platform_velocity_;

        if ((c.on_floor || c.on_wall) && platform_ != entt::null) {
            bool excluded = false;
            if (c.on_floor) {
                excluded = (c.platform_floor_layers & platform_layer_) == 0;
            } else if (c.on_wall) {
                excluded = (c.platform_wall_layers & platform_layer_) == 0;
            }
            if (!excluded) {
                const Body* platform = space_->body(platform_);
                const std::optional<Vec3> velocity =
                    platform != nullptr ? space_->velocity_at(*platform, transform_->origin)
                                        : std::nullopt;
                if (velocity) {
                    current_platform_velocity = *velocity;
                } else {
                    current_platform_velocity = {};
                    platform_ = entt::null;
                }
            } else {
                current_platform_velocity = {};
            }
        }

        const bool was_on_floor = c.on_floor;
        state_ = {};

        if (!zero_approx(current_platform_velocity)) {
            MotionParameters parameters = parameters_for(current_platform_velocity * delta);
            parameters.recovery_as_collision = true;
            if (platform_ != entt::null) {
                parameters.exclude.push_back(platform_);
            }
            MotionResult floor_result;
            if (move_and_collide(parameters, floor_result, false, false)) {
                note(floor_result);
                CollisionState result_state;
                set_collision_direction(floor_result, result_state);
            }
        }

        if (grounded_mode_) {
            move_and_slide_grounded(delta, was_on_floor);
        } else {
            move_and_slide_floating(delta);
        }

        if (c.platform_on_leave != "do_nothing") {
            if (!state_.floor && !state_.wall) {
                if (c.platform_on_leave == "add_upward_velocity" &&
                    dot(current_platform_velocity, up_) < 0.0F) {
                    current_platform_velocity = slide(current_platform_velocity, up_);
                }
                c.velocity = c.velocity + current_platform_velocity;
            }
        }

        c.on_floor = state_.floor;
        c.on_wall = state_.wall;
        c.on_ceiling = state_.ceiling;
        c.floor_normal = floor_normal_;
        c.wall_normal = wall_normal_;
        c.platform_velocity = platform_velocity_;
        body_->platform = platform_;
        body_->platform_layer = platform_layer_;
        body_->touching = std::move(touching_);
    }

private:
    [[nodiscard]] MotionParameters parameters_for(Vec3 motion) const {
        MotionParameters parameters;
        parameters.from = *transform_;
        parameters.motion = motion;
        parameters.margin = margin_;
        return parameters;
    }

    void note(const MotionResult& result) {
        for (const MotionCollision& collision : result.collisions) {
            if (std::find(touching_.begin(), touching_.end(), collision.collider) ==
                touching_.end()) {
                touching_.push_back(collision.collider);
            }
        }
    }

    bool move_and_collide(const MotionParameters& parameters, MotionResult& result, bool test_only,
                          bool cancel_sliding) {
        const bool colliding = space_->test_motion(*body_, parameters, result);

        if (cancel_sliding) {
            const float motion_length = length(parameters.motion);
            float precision = 0.001F;

            if (colliding) {
                precision += motion_length *
                             (result.collision_unsafe_fraction - result.collision_safe_fraction);
                if (result.collisions.front().depth > parameters.margin + precision) {
                    cancel_sliding = false;
                }
            }

            if (cancel_sliding) {
                Vec3 motion_normal;
                if (motion_length > kEpsilon) {
                    motion_normal = divided(parameters.motion, motion_length);
                }
                const float projected_length = dot(result.travel, motion_normal);
                const Vec3 recovery = result.travel - (motion_normal * projected_length);
                if (length(recovery) < parameters.margin + precision) {
                    result.travel = motion_normal * projected_length;
                    result.remainder = parameters.motion - result.travel;
                }
            }
        }

        if (!test_only) {
            world::Affine3D moved = parameters.from;
            moved.origin = moved.origin + result.travel;
            *transform_ = moved;
        }
        return colliding;
    }

    // NOLINTNEXTLINE(readability-function-cognitive-complexity): kept whole
    void move_and_slide_grounded(float delta, bool was_on_floor) {
        CharacterMover3D& c = *c_;
        Vec3 motion = c.velocity * delta;
        const Vec3 motion_slide_up = slide(motion, up_);
        const Vec3 prev_floor_normal = floor_normal_;

        platform_ = entt::null;
        platform_velocity_ = {};
        platform_ceiling_velocity_ = {};
        floor_normal_ = {};
        wall_normal_ = {};
        ceiling_normal_ = {};

        bool sliding_enabled = !c.floor_stop_on_slope;
        bool can_apply_constant_speed = sliding_enabled;
        bool apply_ceiling_velocity = false;
        bool first_slide = true;
        const bool vel_dir_facing_up = dot(c.velocity, up_) > 0.0F;
        Vec3 total_travel;

        for (int iteration = 0; iteration < c.max_slides; ++iteration) {
            MotionParameters parameters = parameters_for(motion);
            parameters.max_collisions = 6;
            parameters.recovery_as_collision = true;

            MotionResult result;
            bool collided = move_and_collide(parameters, result, false, !sliding_enabled);

            if (collided) {
                note(result);
                const CollisionState previous_state = state_;
                CollisionState result_state;
                set_collision_direction(result, result_state);

                if (state_.ceiling && platform_ceiling_velocity_ != Vec3{} &&
                    dot(platform_ceiling_velocity_, up_) < 0.0F) {
                    if (!c.slide_on_ceiling || dot(motion, up_) < 0.0F ||
                        length(ceiling_normal_ + up_) < 0.01F) {
                        apply_ceiling_velocity = true;
                        const Vec3 ceiling_vertical_velocity =
                            up_ * dot(up_, platform_ceiling_velocity_);
                        const Vec3 motion_vertical_velocity = up_ * dot(up_, c.velocity);
                        if (dot(motion_vertical_velocity, up_) > 0.0F ||
                            length_squared(ceiling_vertical_velocity) >
                                length_squared(motion_vertical_velocity)) {
                            c.velocity = ceiling_vertical_velocity + slide(c.velocity, up_);
                        }
                    }
                }

                if (state_.floor && c.floor_stop_on_slope &&
                    length(normalized(c.velocity) + up_) < 0.01F) {
                    world::Affine3D gt = *transform_;
                    if (length(result.travel) <= margin_ + kEpsilon) {
                        gt.origin = gt.origin - result.travel;
                    }
                    *transform_ = gt;
                    c.velocity = {};
                    motion = {};
                    break;
                }

                if (zero_approx(result.remainder)) {
                    motion = {};
                    break;
                }

                bool apply_default_sliding = true;

                if (result_state.wall && dot(motion_slide_up, wall_normal_) <= 0.0F) {
                    if (c.floor_block_on_wall) {
                        const Vec3 horizontal_motion = slide(motion, up_);
                        const Vec3 horizontal_normal = normalized(slide(wall_normal_, up_));
                        const float motion_angle =
                            std::abs(acos(-dot(horizontal_normal, normalized(horizontal_motion))));

                        if (motion_angle < 0.5F * std::numbers::pi_v<float>) {
                            apply_default_sliding = false;
                            if (was_on_floor && !vel_dir_facing_up) {
                                world::Affine3D gt = *transform_;
                                const float travel_total = length(result.travel);
                                const float cancel_dist_max = std::min(0.1F, margin_ * 20.0F);
                                if (travel_total <= margin_ + kEpsilon) {
                                    gt.origin = gt.origin - result.travel;
                                    result.travel = {};
                                } else if (travel_total < cancel_dist_max) {
                                    gt.origin = gt.origin - slide(result.travel, up_);
                                    motion = slide(motion, up_);
                                    result.travel = {};
                                } else {
                                    result.travel = slide(result.travel, up_);
                                    motion = result.remainder;
                                }
                                *transform_ = gt;
                                snap_on_floor(true, false);
                            } else {
                                motion = result.remainder;
                            }

                            const Vec3 forward = normalized(slide(wall_normal_, up_));
                            motion = slide(motion, forward);

                            if (vel_dir_facing_up) {
                                const Vec3 slide_motion =
                                    slide(c.velocity, result.collisions.front().normal);
                                c.velocity =
                                    (up_ * dot(up_, c.velocity)) + slide(slide_motion, up_);
                            } else {
                                c.velocity = slide(c.velocity, forward);
                            }

                            if (was_on_floor && !vel_dir_facing_up && dot(motion, up_) > 0.0F) {
                                const Vec3 floor_side = cross(prev_floor_normal, wall_normal_);
                                if (floor_side != Vec3{}) {
                                    motion = floor_side * dot(motion, floor_side);
                                }
                            }

                            bool stop_all_motion = previous_state.wall && !vel_dir_facing_up;

                            if (!state_.floor && dot(motion, up_) < 0.0F) {
                                const Vec3 slide_motion = slide(motion, wall_normal_);
                                if (dot(slide_motion, up_) < 0.0F) {
                                    stop_all_motion = false;
                                    motion = slide_motion;
                                }
                            }

                            if (stop_all_motion) {
                                motion = {};
                                c.velocity = {};
                            }
                        }
                    }

                    if (was_on_floor && c.wall_min_slide_angle > 0.0F && result_state.wall) {
                        const Vec3 horizontal_normal = normalized(slide(wall_normal_, up_));
                        const float motion_angle =
                            std::abs(acos(-dot(horizontal_normal, normalized(motion_slide_up))));
                        if (motion_angle < c.wall_min_slide_angle) {
                            motion = up_ * dot(motion, up_);
                            c.velocity = up_ * dot(c.velocity, up_);
                            apply_default_sliding = false;
                        }
                    }
                }

                if (apply_default_sliding) {
                    if ((sliding_enabled || !state_.floor) &&
                        (!state_.ceiling || c.slide_on_ceiling || !vel_dir_facing_up) &&
                        !apply_ceiling_velocity) {
                        const MotionCollision& collision = result.collisions.front();

                        Vec3 slide_motion = slide(result.remainder, collision.normal);
                        if (state_.floor && !state_.wall && !zero_approx(motion_slide_up)) {
                            const float motion_length = length(slide_motion);
                            slide_motion = cross(cross(up_, result.remainder), floor_normal_);

                            slide_motion = normalized(slide_motion) * motion_length;
                        }

                        if (dot(slide_motion, c.velocity) > 0.0F) {
                            motion = slide_motion;
                        } else {
                            motion = {};
                        }

                        if (c.slide_on_ceiling && result_state.ceiling) {
                            if (vel_dir_facing_up) {
                                c.velocity = slide(c.velocity, collision.normal);
                            } else {
                                c.velocity = up_ * dot(up_, c.velocity);
                            }
                        }
                    } else {
                        motion = result.remainder;
                        if (result_state.ceiling && !c.slide_on_ceiling && vel_dir_facing_up) {
                            c.velocity = slide(c.velocity, up_);
                            motion = slide(motion, up_);
                        }
                    }
                }

                total_travel = total_travel + result.travel;

                if (was_on_floor && c.floor_constant_speed && can_apply_constant_speed &&
                    state_.floor && !zero_approx(motion)) {
                    const Vec3 travel_slide_up = slide(total_travel, up_);
                    motion = normalized(motion) *
                             std::max(0.0F, length(motion_slide_up) - length(travel_slide_up));
                }
            } else if (c.floor_constant_speed && first_slide &&
                       on_floor_if_snapped(was_on_floor, vel_dir_facing_up)) {
                can_apply_constant_speed = false;
                sliding_enabled = true;
                world::Affine3D gt = *transform_;
                gt.origin = gt.origin - result.travel;
                *transform_ = gt;

                const Vec3 motion_slide_norm =
                    normalized(cross(cross(up_, motion), prev_floor_normal));
                motion = motion_slide_norm * length(motion_slide_up);
                collided = true;
            }

            if (!collided || zero_approx(motion)) {
                break;
            }

            can_apply_constant_speed = !can_apply_constant_speed && !sliding_enabled;
            sliding_enabled = true;
            first_slide = false;
        }

        snap_on_floor(was_on_floor, vel_dir_facing_up);

        if (state_.floor && !vel_dir_facing_up) {
            c.velocity = slide(c.velocity, up_);
        }
    }

    void move_and_slide_floating(float delta) {
        const CharacterMover3D& c = *c_;
        Vec3 motion = c.velocity * delta;

        platform_ = entt::null;
        floor_normal_ = {};
        platform_velocity_ = {};

        bool first_slide = true;
        for (int iteration = 0; iteration < c.max_slides; ++iteration) {
            MotionParameters parameters = parameters_for(motion);
            parameters.recovery_as_collision = true;

            MotionResult result;
            const bool collided = move_and_collide(parameters, result, false, false);

            if (collided) {
                note(result);
                CollisionState result_state;
                set_collision_direction(result, result_state);

                if (zero_approx(result.remainder)) {
                    motion = {};
                    break;
                }

                if (c.wall_min_slide_angle != 0.0F &&
                    acos(dot(wall_normal_, negated(normalized(c.velocity)))) <
                        c.wall_min_slide_angle + kFloorAngleThreshold) {
                    motion = {};
                    if (length(result.travel) < margin_ + kEpsilon) {
                        world::Affine3D gt = *transform_;
                        gt.origin = gt.origin - result.travel;
                        *transform_ = gt;
                    }
                } else if (first_slide) {
                    const Vec3 motion_slide_norm =
                        normalized(slide(result.remainder, wall_normal_));
                    motion = motion_slide_norm * (length(motion) - length(result.travel));
                } else {
                    motion = slide(result.remainder, wall_normal_);
                }

                if (dot(motion, c.velocity) <= 0.0F) {
                    motion = {};
                }
            }

            if (!collided || zero_approx(motion)) {
                break;
            }
            first_slide = false;
        }
    }

    void apply_floor_snap() {
        if (state_.floor) {
            return;
        }
        const float snap = std::max(c_->floor_snap_length, margin_);

        MotionParameters parameters = parameters_for(negated(up_) * snap);
        parameters.max_collisions = 4;
        parameters.recovery_as_collision = true;

        MotionResult result;
        if (move_and_collide(parameters, result, true, false)) {
            CollisionState result_state;
            set_collision_direction(result, result_state, {.floor = true});

            if (result_state.floor) {
                if (length(result.travel) > margin_) {
                    result.travel = up_ * dot(up_, result.travel);
                } else {
                    result.travel = {};
                }
                parameters.from.origin = parameters.from.origin + result.travel;
                *transform_ = parameters.from;
            }
        }
    }

    void snap_on_floor(bool was_on_floor, bool vel_dir_facing_up) {
        if (state_.floor || !was_on_floor || vel_dir_facing_up) {
            return;
        }
        apply_floor_snap();
    }

    bool on_floor_if_snapped(bool was_on_floor, bool vel_dir_facing_up) {
        if (up_ == Vec3{} || state_.floor || !was_on_floor || vel_dir_facing_up) {
            return false;
        }
        const float snap = std::max(c_->floor_snap_length, margin_);

        MotionParameters parameters = parameters_for(negated(up_) * snap);
        parameters.max_collisions = 4;
        parameters.recovery_as_collision = true;

        MotionResult result;
        if (move_and_collide(parameters, result, true, false)) {
            CollisionState result_state;
            set_collision_direction(result, result_state, {});
            return result_state.floor;
        }
        return false;
    }

    void set_collision_direction(const MotionResult& result, CollisionState& state,
                                 CollisionState apply = kApplyAll) {
        state = {};

        float wall_depth = -1.0F;
        float floor_depth = -1.0F;

        const bool was_on_wall = state_.wall;
        const Vec3 prev_wall_normal = wall_normal_;
        int wall_collision_count = 0;
        Vec3 combined_wall_normal;
        Vec3 tmp_wall_col;

        for (const MotionCollision& collision : std::views::reverse(result.collisions)) {

            if (grounded_mode_) {
                const float floor_angle = collision.angle(up_);
                if (floor_angle <= c_->floor_max_angle + kFloorAngleThreshold) {
                    state.floor = true;
                    if (apply.floor && collision.depth > floor_depth) {
                        state_.floor = true;
                        floor_normal_ = collision.normal;
                        floor_depth = collision.depth;
                        set_platform_data(collision);
                    }
                    continue;
                }

                const float ceiling_angle = collision.angle(negated(up_));
                if (ceiling_angle <= c_->floor_max_angle + kFloorAngleThreshold) {
                    state.ceiling = true;
                    if (apply.ceiling) {
                        platform_ceiling_velocity_ = collision.collider_velocity;
                        ceiling_normal_ = collision.normal;
                        state_.ceiling = true;
                    }
                    continue;
                }
            }

            state.wall = true;

            if (apply.wall && collision.depth > wall_depth) {
                state_.wall = true;
                wall_depth = collision.depth;
                wall_normal_ = collision.normal;

                if (!collision.collider_is_character) {
                    set_platform_data(collision);
                }
            }

            if (!equal_approx(collision.normal, tmp_wall_col)) {
                tmp_wall_col = collision.normal;
                combined_wall_normal = combined_wall_normal + collision.normal;
                ++wall_collision_count;
            }
        }

        if (state.wall && wall_collision_count > 1 && !state.floor && grounded_mode_) {
            combined_wall_normal = normalized(combined_wall_normal);
            const float floor_angle = acos(dot(combined_wall_normal, up_));
            if (floor_angle <= c_->floor_max_angle + kFloorAngleThreshold) {
                state.floor = true;
                state.wall = false;
                if (apply.floor) {
                    state_.floor = true;
                    floor_normal_ = combined_wall_normal;
                }
                if (apply.wall) {
                    state_.wall = was_on_wall;
                    wall_normal_ = prev_wall_normal;
                }
            }
        }
    }

    void set_platform_data(const MotionCollision& collision) {
        platform_ = collision.collider;
        platform_velocity_ = collision.collider_velocity;
        platform_layer_ = collision.collider_layer;
    }

    const Space* space_;
    Body* body_;
    world::Affine3D* transform_;
    CharacterMover3D* c_;
    bool grounded_mode_;
    Vec3 up_;
    float margin_;
    CollisionState state_;
    Vec3 floor_normal_;
    Vec3 wall_normal_;
    Vec3 ceiling_normal_;
    Vec3 platform_velocity_;
    Vec3 platform_ceiling_velocity_;
    entt::entity platform_;
    std::uint32_t platform_layer_;
    std::vector<entt::entity> touching_;
};

}

void move_character(const Space& space, Body& body, world::Affine3D& transform,
                    CharacterMover3D& character, float seconds) {
    Mover(space, body, transform, character).move_and_slide(seconds);
}

}
