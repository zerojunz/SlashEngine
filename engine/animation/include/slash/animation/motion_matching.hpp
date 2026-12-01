#pragma once

// Motion matching, as Unreal's Motion Matching: a database of features from every frame of a
// model's animations (the places and speeds of some bones, and where the root goes and faces
// next), searched for the frame that best matches the pose a character is in and the path the
// game asks for. MotionMatcher3D plays it:
//
//   auto database = animation::build_motion_database(model, settings);
//   auto query = animation::motion_query(database.value(), model, playing, {1.5, 0, 0}, {});
//   auto best = animation::motion_search(database.value(), query, 1, true);

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::animation {

// The most frames a database holds.
inline constexpr std::size_t kMaxMotionFrames = 65536;

// What a database is made of: the animations it takes frames from (empty for all), the root
// node that carries the motion, the bones whose places and speeds make a pose, the seconds ahead
// the path is matched at, how much the pose and the path count, and the frames a second sampled.
struct MotionSettings {
    std::vector<std::string> animations;
    std::string root;
    std::vector<std::string> bones;
    std::vector<float> trajectory_times{0.2F, 0.4F, 0.6F};
    float pose_weight = 1.0F;
    float trajectory_weight = 1.0F;
    float frame_rate = 30.0F;
};

// A frame of an animation in a database.
struct MotionFrame {
    std::uint32_t animation = 0; // into MotionDatabase::animations
    double time = 0.0;
};

// A point in a model's animations: an animation of the database and a time in it.
struct MotionPoint {
    std::uint32_t animation = 0;
    double time = 0.0;
};

// Features of every frame: for each bone its place and speed in the root's space (6 numbers),
// then for each trajectory time where the root will be and the way it will face, on x and z, in
// its space now (4 numbers). Each is scaled to its spread across the frames, then weighted.
struct MotionDatabase {
    std::vector<std::string> animations;       // by name, as the model has them
    std::vector<std::size_t> model_animations; // each one's index in the model
    std::vector<MotionFrame> frames;
    std::size_t dimensions = 0;
    std::size_t pose_dimensions = 0; // the first ones, the pose's; the rest are the path's
    std::vector<float> features;     // frames × dimensions, scaled and weighted
    std::vector<float> mean;         // each dimension's mean, taken off before scaling
    std::vector<float> scale;        // each dimension's scale, the weight over its group's spread
    int root = -1;                   // the root node
    std::vector<int> bones;
    std::vector<float> trajectory_times;
    world::Affine3D root_rest; // the root at rest, in the model's space
};

// Samples the frames of model's animations as settings say. Fails on a root or bone the model
// hasn't (with "did you mean"), an animation it hasn't, no frames, or more than kMaxMotionFrames.
// A frame whose path runs past the end of an animation that doesn't loop is left out.
[[nodiscard]] Result<MotionDatabase> build_motion_database(const scene3d::Model& model,
                                                           const MotionSettings& settings);

// A frame's features, unscaled, at any time of one of the database's animations.
[[nodiscard]] std::vector<float> motion_features(const MotionDatabase& database,
                                                 const scene3d::Model& model, MotionPoint at);

// What to search for, scaled as the database's features: the pose of playing (or none, which
// leaves the pose out of the search), and the path of moving at velocity, facing facing, from
// now on. velocity and facing are in the model's space, on x and z; a zero facing faces the way
// of velocity, or keeps the root's way when it is about 0.
[[nodiscard]] std::vector<float> motion_query(const MotionDatabase& database,
                                              const scene3d::Model& model,
                                              std::optional<MotionPoint> playing, Vec3 velocity,
                                              Vec3 facing);

// A frame of the database and how far its features are from a query: the sum of squares of
// their differences, and the part of it the pose's make.
struct MotionMatch {
    std::size_t frame = 0;
    float cost = 0.0F;
    float pose_cost = 0.0F;
};

// The count frames nearest query, nearest first; with pose false, only the path counts.
[[nodiscard]] std::vector<MotionMatch> motion_search(const MotionDatabase& database,
                                                     std::span<const float> query,
                                                     std::size_t count, bool pose);

// How the root moves from a time of an animation over seconds: its place then and its turn, in
// its space at the start, going round a looping animation's end and stopping at the end of one
// that doesn't.
struct RootMotion {
    Vec3 position;
    Quat rotation;
};
[[nodiscard]] RootMotion root_motion(const MotionDatabase& database, const scene3d::Model& model,
                                     MotionPoint from, double seconds);

// The motion_matching system: each tick moves each active MotionMatcher3D's animations on,
// searches every search_interval, and reports its root motion (priority 905, between the
// animation_player and animation_tree systems). clips gives the clips it poses the entity's
// model with, or none when it has no MotionMatcher3D playing.
class MotionMatching {
public:
    explicit MotionMatching(asset::Assets& assets);
    ~MotionMatching();
    MotionMatching(const MotionMatching&) = delete;
    MotionMatching& operator=(const MotionMatching&) = delete;
    MotionMatching(MotionMatching&&) = delete;
    MotionMatching& operator=(MotionMatching&&) = delete;

    void run(world::World& world, double tick_seconds);
    [[nodiscard]] std::optional<std::vector<scene3d::ClipSample>> clips(const world::World& world,
                                                                        entt::entity entity) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// The settings a MotionMatcher3D builds its database with.
[[nodiscard]] MotionSettings motion_settings(const world::MotionMatcher3D& matcher);

} // namespace slash::animation
