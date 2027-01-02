#pragma once

#include "slash/animation/compression.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slash::animation {

class Inertializer {
public:
    void capture_transition(const std::vector<BonePose>& current_pose,
                            const std::vector<Vec3>& pos_velocities,
                            const std::vector<BonePose>& target_pose, float duration_sec);

    [[nodiscard]] std::vector<BonePose> evaluate(const std::vector<BonePose>& target_pose,
                                                 float dt_sec);

    [[nodiscard]] bool active() const noexcept { return remaining_ > 0.0F; }
    [[nodiscard]] float remaining_seconds() const noexcept { return remaining_; }

private:
    struct BoneDelta {
        Vec3 pos_offset{0.0F, 0.0F, 0.0F};
        Vec3 pos_vel{0.0F, 0.0F, 0.0F};
        Vec3 scale_offset{0.0F, 0.0F, 0.0F};
        std::array<float, 4> rot_offset{0.0F, 0.0F, 0.0F, 1.0F};
    };

    float duration_ = 0.0F;
    float elapsed_ = 0.0F;
    float remaining_ = 0.0F;
    std::vector<BoneDelta> deltas_;
};

struct SyncClip {
    std::string name;
    double duration = 1.0;
    float weight = 0.0F;
    std::vector<double> phase_markers;
};

class SyncGroup {
public:
    void set_clips(std::vector<SyncClip> clips);
    void set_weight(std::size_t index, float weight);
    void set_phase(double normalized_phase) noexcept;

    double advance(double dt_sec);

    [[nodiscard]] double phase() const noexcept { return phase_; }
    [[nodiscard]] double clip_time(std::size_t index) const noexcept;
    [[nodiscard]] double effective_duration() const noexcept;

private:
    std::vector<SyncClip> clips_;
    double phase_ = 0.0;
};

class PoseBufferPool {
public:
    struct Slot {
        std::vector<BonePose> pose;
    };

    std::vector<Slot>& acquire_batch(std::size_t count, std::size_t bone_count);

    static void evaluate_clips_parallel(const std::vector<const CompressedClip*>& clips,
                                        const std::vector<double>& times, PoseBufferPool& pool,
                                        jobs::Pool* workers = nullptr);

private:
    std::vector<Slot> slots_;
};

struct DualQuaternion {
    std::array<float, 4> real{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 4> dual{0.0F, 0.0F, 0.0F, 0.0F};

    [[nodiscard]] static DualQuaternion from_pose(const BonePose& pose) noexcept;
    [[nodiscard]] DualQuaternion normalized() const noexcept;
    [[nodiscard]] Vec3 transform_point(Vec3 point) const noexcept;
    [[nodiscard]] Vec3 transform_normal(Vec3 normal) const noexcept;
};

struct SkinVertex {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 normal{0.0F, 1.0F, 0.0F};
    std::array<std::uint16_t, 4> joints{0U, 0U, 0U, 0U};
    std::array<float, 4> weights{1.0F, 0.0F, 0.0F, 0.0F};
};

void skin_vertices_dqs(const std::vector<SkinVertex>& rest_vertices,
                       const std::vector<DualQuaternion>& bone_dqs,
                       std::vector<SkinVertex>& out_vertices);

struct SparseMorphDelta {
    std::uint32_t vertex_index = 0U;
    Vec3 delta_pos{0.0F, 0.0F, 0.0F};
    Vec3 delta_normal{0.0F, 0.0F, 0.0F};
};

struct SparseMorphTarget {
    std::string name;
    std::vector<SparseMorphDelta> deltas;
};

[[nodiscard]] SparseMorphTarget compress_morph_target(std::string name,
                                                      const std::vector<Vec3>& pos_deltas,
                                                      const std::vector<Vec3>& normal_deltas,
                                                      float epsilon = 1e-5F);

void apply_sparse_morphs(std::vector<SkinVertex>& vertices,
                         const std::vector<SparseMorphTarget>& targets,
                         const std::vector<float>& weights);

struct IkChain {
    std::vector<Vec3> joints;
    Vec3 target{0.0F, 0.0F, 0.0F};
    Vec3 pole{0.0F, 0.0F, 1.0F};
    float weight = 1.0F;
    bool use_pole = false;
};

struct FullBodyIkResult {
    std::vector<std::vector<Vec3>> solved_chains;
    float pelvis_offset_y = 0.0F;
    float max_error = 0.0F;
};

[[nodiscard]] FullBodyIkResult solve_full_body_ik(std::vector<IkChain> chains,
                                                  float max_pelvis_drop = 0.35F,
                                                  int iterations = 16);

struct FootLockConfig {
    float lock_speed_threshold = 0.15F;
    float release_speed_threshold = 0.45F;
    float blend_rate = 12.0F;
    float foot_sole_offset = 0.05F;
};

class FootLockState {
public:
    Vec3 update(Vec3 anim_foot_pos, float foot_speed, float terrain_height, float dt_sec,
                const FootLockConfig& config = {});

    [[nodiscard]] bool locked() const noexcept { return locked_; }
    [[nodiscard]] float lock_weight() const noexcept { return lock_weight_; }

private:
    bool locked_ = false;
    float lock_weight_ = 0.0F;
    Vec3 locked_world_pos{0.0F, 0.0F, 0.0F};
};

struct RetargetBoneSpec {
    std::string name;
    int parent = -1;
    Vec3 rest_local_pos{0.0F, 0.0F, 0.0F};
    std::array<float, 4> rest_local_rot{0.0F, 0.0F, 0.0F, 1.0F};
};

[[nodiscard]] std::vector<BonePose>
retarget_pose_runtime(const std::vector<RetargetBoneSpec>& source_skeleton,
                      const std::vector<RetargetBoneSpec>& target_skeleton,
                      const std::vector<BonePose>& source_pose);

}
