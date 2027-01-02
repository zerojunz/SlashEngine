#include "slash/animation/compression.hpp"
#include "slash/animation/runtime_pose.hpp"
#include "slash/core/jobs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace {

using namespace slash;
using namespace slash::animation;

TEST_CASE("CompressedClip strips constant tracks, quantizes TRS, and eliminates JSON value "
          "round-trips") {
    const auto make_num_array = [](std::initializer_list<double> vals) -> json::Value {
        json::Array arr;
        arr.reserve(vals.size());
        for (const double v : vals) {
            arr.emplace_back(v);
        }
        return {std::move(arr)};
    };

    Animation anim;
    anim.length = 1.0;
    anim.loop = LoopMode::Linear;

    Track pos;
    pos.type = TrackType::Node;
    pos.node = "Hips";
    pos.property = scene3d::NodeProperty::Position;
    for (int i = 0; i <= 20; ++i) {
        const double t = static_cast<double>(i) * 0.05;
        pos.keys.push_back({t, make_num_array({t * 2.0, 1.0, -t})});
    }
    anim.tracks.push_back(std::move(pos));

    Track scale;
    scale.type = TrackType::Node;
    scale.node = "Hips";
    scale.property = scene3d::NodeProperty::Scale;
    for (int i = 0; i <= 20; ++i) {
        scale.keys.push_back({static_cast<double>(i) * 0.05, make_num_array({1.0, 1.0, 1.0})});
    }
    anim.tracks.push_back(std::move(scale));

    Track rot;
    rot.type = TrackType::Node;
    rot.node = "Hips";
    rot.property = scene3d::NodeProperty::Rotation;
    for (int i = 0; i <= 20; ++i) {
        const float angle = static_cast<float>(i) * 0.05F * std::numbers::pi_v<float> * 0.5F;
        const Vec2f cs = slash::cos_sin(angle * 0.5F);
        rot.keys.push_back(
            {static_cast<double>(i) * 0.05,
             make_num_array({0.0, static_cast<double>(cs.y), 0.0, static_cast<double>(cs.x)})});
    }
    anim.tracks.push_back(std::move(rot));

    Track val;
    val.type = TrackType::Value;
    val.path = "Mesh:opacity";
    val.keys.push_back({0.0, 0.25});
    val.keys.push_back({1.0, 0.75});
    anim.tracks.push_back(std::move(val));

    const CompressedClip clip = compress_animation(anim, "walk");
    REQUIRE(clip.bones.size() == 1U);
    CHECK_FALSE(clip.bones[0].position.is_constant);
    CHECK(clip.bones[0].scale.is_constant);
    CHECK_FALSE(clip.bones[0].rotation.is_constant);
    CHECK(clip.compression_ratio() > 1.0F);
    REQUIRE(clip.value_tracks.size() == 1U);
    CHECK(clip.value_tracks[0].sample_float(0.5) == doctest::Approx(0.5F).epsilon(0.01));

    std::vector<BonePose> pose;
    clip.evaluate_pose(0.5, pose);
    REQUIRE(pose.size() == 1U);
    CHECK(pose[0].position.x == doctest::Approx(1.0F).epsilon(0.01));
    CHECK(pose[0].position.y == doctest::Approx(1.0F).epsilon(0.01));
    CHECK(pose[0].position.z == doctest::Approx(-0.5F).epsilon(0.01));

    PoseBufferPool single_pool;
    PoseBufferPool mt_pool;
    const std::vector<const CompressedClip*> batch{&clip, &clip, &clip, &clip};
    const std::vector<double> times{0.1, 0.3, 0.6, 0.9};
    PoseBufferPool::evaluate_clips_parallel(batch, times, single_pool, nullptr);
    jobs::Pool workers(4);
    PoseBufferPool::evaluate_clips_parallel(batch, times, mt_pool, &workers);
    const auto& s_slots = single_pool.acquire_batch(4U, 1U);
    const auto& m_slots = mt_pool.acquire_batch(4U, 1U);
    for (std::size_t i = 0U; i < 4U; ++i) {
        CHECK(s_slots[i].pose[0].position.x == m_slots[i].pose[0].position.x);
        CHECK(s_slots[i].pose[0].rotation == m_slots[i].pose[0].rotation);
    }
}

TEST_CASE("Inertializer smoothly decays interrupted transitions and SyncGroup locks phase") {
    Inertializer inert;
    const std::vector<BonePose> from{{{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1, 1, 1}}};
    const std::vector<BonePose> to{{{2.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1, 1, 1}}};
    inert.capture_transition(from, {{0.0F, 0.0F, 0.0F}}, to, 0.4F);
    CHECK(inert.active());

    const auto p0 = inert.evaluate(to, 0.0F);
    CHECK(p0[0].position.x == doctest::Approx(0.0F).epsilon(0.01));
    const auto mid = inert.evaluate(to, 0.2F);
    CHECK(mid[0].position.x > 0.5F);
    CHECK(mid[0].position.x < 1.5F);

    const std::vector<BonePose> third{{{4.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1, 1, 1}}};
    inert.capture_transition(mid, {{0.0F, 0.0F, 0.0F}}, third, 0.3F);
    const auto re_start = inert.evaluate(third, 0.0F);
    CHECK(re_start[0].position.x == doctest::Approx(mid[0].position.x).epsilon(0.01));
    const auto done = inert.evaluate(third, 0.4F);
    CHECK_FALSE(inert.active());
    CHECK(done[0].position.x == doctest::Approx(4.0F).epsilon(0.01));

    SyncGroup group;
    group.set_clips({{"walk", 1.0, 0.5F, {0.0, 0.5}}, {"run", 0.5, 0.5F, {0.0, 0.5}}});
    CHECK(group.effective_duration() == doctest::Approx(0.75));
    group.advance(0.375);
    CHECK(group.phase() == doctest::Approx(0.5));
    CHECK(group.clip_time(0U) == doctest::Approx(0.5));
    CHECK(group.clip_time(1U) == doctest::Approx(0.25));
}

TEST_CASE("DQS preserves twisted volume, sparse morphs apply deltas, and FBIK/foot-lock/retarget "
          "solve accurately") {
    const DualQuaternion dq0 = DualQuaternion::from_pose({});
    const DualQuaternion dq1 =
        DualQuaternion::from_pose({{0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {1, 1, 1}});
    std::vector<SkinVertex> rest(1U);
    rest[0].position = {1.0F, 0.0F, 0.0F};
    rest[0].normal = {1.0F, 0.0F, 0.0F};
    rest[0].joints = {0U, 1U, 0U, 0U};
    rest[0].weights = {0.5F, 0.5F, 0.0F, 0.0F};
    std::vector<SkinVertex> skinned;
    skin_vertices_dqs(rest, {dq0, dq1}, skinned);
    const float radius = std::sqrt(skinned[0].position.x * skinned[0].position.x +
                                   skinned[0].position.z * skinned[0].position.z);
    CHECK(radius == doctest::Approx(1.0F).epsilon(0.01));

    std::vector<Vec3> dense_pos(100U, {0.0F, 0.0F, 0.0F});
    dense_pos[0] = {0.0F, 0.25F, 0.0F};
    const SparseMorphTarget morph = compress_morph_target("smile", dense_pos, {});
    CHECK(morph.deltas.size() == 1U);
    apply_sparse_morphs(skinned, {morph}, {0.5F});
    CHECK(skinned[0].position.y == doctest::Approx(0.125F).epsilon(0.001));

    IkChain arm;
    arm.joints = {{0.0F, 1.0F, 0.0F}, {0.5F, 1.0F, 0.0F}, {1.0F, 1.0F, 0.0F}};
    arm.target = {0.6F, 1.4F, 0.0F};
    arm.weight = 1.0F;
    const FullBodyIkResult ik = solve_full_body_ik({arm}, 0.25F, 16);
    REQUIRE(ik.solved_chains.size() == 1U);
    CHECK(ik.max_error < 0.02F);

    FootLockState foot;
    const Vec3 p1 = foot.update({0.0F, 0.02F, 0.0F}, 0.05F, 0.0F, 0.1F);
    CHECK(foot.locked());
    CHECK(p1.y >= 0.049F);
    const Vec3 p2 = foot.update({0.1F, 0.02F, 0.0F}, 0.05F, 0.0F, 0.2F);
    CHECK(p2.x < 0.05F);
    (void)foot.update({0.3F, 0.2F, 0.0F}, 1.0F, 0.0F, 0.2F);
    CHECK_FALSE(foot.locked());

    const std::vector<RetargetBoneSpec> src_skel{
        {"Hips", -1, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
        {"Spine", 0, {0.0F, 0.3F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const std::vector<RetargetBoneSpec> tgt_skel{
        {"Hips", -1, {0.0F, 2.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
        {"Spine", 0, {0.0F, 0.6F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const std::vector<BonePose> src_pose{
        {{0.0F, 1.1F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1, 1, 1}},
        {{0.0F, 0.3F, 0.0F}, {0.0F, 0.70710678F, 0.0F, 0.70710678F}, {1, 1, 1}},
    };
    const std::vector<BonePose> retargeted = retarget_pose_runtime(src_skel, tgt_skel, src_pose);
    REQUIRE(retargeted.size() == 2U);
    CHECK(retargeted[0].position.y == doctest::Approx(2.2F).epsilon(0.01));
    CHECK(retargeted[1].rotation[1] == doctest::Approx(0.70710678F).epsilon(0.01));
}

TEST_CASE("Animation regression: boundary/NaN sampling, 3-joint/4-joint pole IK, and zero-root "
          "retargeting") {
    CompressedVec3Track track;
    track.times = {0.0F, 1.0F};
    track.is_constant = false;
    track.bounds_min = {0.0F, 0.0F, 0.0F};
    track.bounds_max = {1.0F, 1.0F, 1.0F};
    track.quantized = {{0U, 0U, 0U}, {65535U, 65535U, 65535U}};
    const Vec3 near_end = track.sample(0.99999999);
    CHECK(std::isfinite(near_end.x));
    CHECK(near_end.x == doctest::Approx(1.0F).epsilon(0.01));
    const Vec3 nan_sample = track.sample(std::numeric_limits<double>::quiet_NaN());
    CHECK(std::isfinite(nan_sample.x));
    CHECK(std::isfinite(nan_sample.y));
    CHECK(std::isfinite(nan_sample.z));
    CHECK(nan_sample.x == doctest::Approx(0.0F).epsilon(0.01));

    IkChain arm3;
    arm3.joints = {{0.0F, 0.0F, 0.0F}, {0.5F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}};
    arm3.target = {0.6F, 0.4F, 0.0F};
    arm3.pole = {0.3F, 0.2F, 1.0F};
    arm3.use_pole = true;
    arm3.weight = 1.0F;
    const FullBodyIkResult ik3 = solve_full_body_ik({arm3}, 0.0F, 16);
    REQUIRE(ik3.solved_chains.size() == 1U);
    CHECK(ik3.solved_chains[0][1].z > 0.0F);
    const auto dist3 = [](const Vec3& a, const Vec3& b) {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float dz = b.z - a.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    CHECK(dist3(ik3.solved_chains[0][0], ik3.solved_chains[0][1]) ==
          doctest::Approx(0.5F).epsilon(0.02));
    CHECK(dist3(ik3.solved_chains[0][1], ik3.solved_chains[0][2]) ==
          doctest::Approx(0.5F).epsilon(0.02));

    IkChain chain4;
    chain4.joints = {
        {0.0F, 0.0F, 0.0F}, {0.4F, 0.3F, 0.0F}, {0.8F, -0.3F, 0.2F}, {1.2F, 0.0F, 0.0F}};
    const float seg0 = dist3(chain4.joints[0], chain4.joints[1]);
    const float seg1 = dist3(chain4.joints[1], chain4.joints[2]);
    const float seg2 = dist3(chain4.joints[2], chain4.joints[3]);
    chain4.target = {0.8F, 0.6F, 0.0F};
    chain4.pole = {0.4F, 0.3F, 1.0F};
    chain4.use_pole = true;
    chain4.weight = 1.0F;
    const FullBodyIkResult ik4 = solve_full_body_ik({chain4}, 0.0F, 16);
    REQUIRE(ik4.solved_chains.size() == 1U);
    CHECK(dist3(ik4.solved_chains[0][0], ik4.solved_chains[0][1]) ==
          doctest::Approx(seg0).epsilon(0.02));
    CHECK(dist3(ik4.solved_chains[0][1], ik4.solved_chains[0][2]) ==
          doctest::Approx(seg1).epsilon(0.02));
    CHECK(dist3(ik4.solved_chains[0][2], ik4.solved_chains[0][3]) ==
          doctest::Approx(seg2).epsilon(0.02));

    const std::vector<RetargetBoneSpec> zero_src{
        {"Hips", -1, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const std::vector<RetargetBoneSpec> zero_tgt{
        {"Hips", -1, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const std::vector<BonePose> zero_pose{
        {{0.0F, 0.5F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1, 1, 1}},
    };
    const std::vector<BonePose> zero_ret = retarget_pose_runtime(zero_src, zero_tgt, zero_pose);
    REQUIRE(zero_ret.size() == 1U);
    CHECK(std::isfinite(zero_ret[0].position.y));
    CHECK(zero_ret[0].position.y == doctest::Approx(1.5F).epsilon(0.01));
}

}
