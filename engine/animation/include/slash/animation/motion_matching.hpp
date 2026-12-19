#pragma once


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

inline constexpr std::size_t kMaxMotionFrames = 65536;

struct MotionSettings {
    std::vector<std::string> animations;
    std::string root;
    std::vector<std::string> bones;
    std::vector<float> trajectory_times{0.2F, 0.4F, 0.6F};
    float pose_weight = 1.0F;
    float trajectory_weight = 1.0F;
    float frame_rate = 30.0F;
};

struct MotionFrame {
    std::uint32_t animation = 0;
    double time = 0.0;
};

struct MotionPoint {
    std::uint32_t animation = 0;
    double time = 0.0;
};

struct MotionDatabase {
    std::vector<std::string> animations;
    std::vector<std::size_t> model_animations;
    std::vector<MotionFrame> frames;
    std::size_t dimensions = 0;
    std::size_t pose_dimensions = 0;
    std::vector<float> features;
    std::vector<float> mean;
    std::vector<float> scale;
    int root = -1;
    std::vector<int> bones;
    std::vector<float> trajectory_times;
    world::Affine3D root_rest;
};

[[nodiscard]] Result<MotionDatabase> build_motion_database(const scene3d::Model& model,
                                                           const MotionSettings& settings);

[[nodiscard]] std::vector<float> motion_features(const MotionDatabase& database,
                                                 const scene3d::Model& model, MotionPoint at);

[[nodiscard]] std::vector<float> motion_query(const MotionDatabase& database,
                                              const scene3d::Model& model,
                                              std::optional<MotionPoint> playing, Vec3 velocity,
                                              Vec3 facing);

struct MotionMatch {
    std::size_t frame = 0;
    float cost = 0.0F;
    float pose_cost = 0.0F;
};

[[nodiscard]] std::vector<MotionMatch> motion_search(const MotionDatabase& database,
                                                     std::span<const float> query,
                                                     std::size_t count, bool pose);

struct RootMotion {
    Vec3 position;
    Quat rotation;
};
[[nodiscard]] RootMotion root_motion(const MotionDatabase& database, const scene3d::Model& model,
                                     MotionPoint from, double seconds);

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

[[nodiscard]] MotionSettings motion_settings(const world::MotionMatcher3D& matcher);

}
