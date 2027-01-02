#include "slash/animation/runtime_pose.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace slash::animation {
namespace {

std::array<float, 4> quat_normalize(const std::array<float, 4>& q) noexcept {
    const float len2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(len2) || len2 <= 1e-12F) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    const float inv = 1.0F / std::sqrt(len2);
    return {q[0] * inv, q[1] * inv, q[2] * inv, q[3] * inv};
}

std::array<float, 4> quat_conj(const std::array<float, 4>& q) noexcept {
    return {-q[0], -q[1], -q[2], q[3]};
}

std::array<float, 4> quat_mul(const std::array<float, 4>& a,
                              const std::array<float, 4>& b) noexcept {
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
    };
}

Vec3 quat_rotate(const std::array<float, 4>& q, Vec3 v) noexcept {
    const Vec3 u{q[0], q[1], q[2]};
    const float s = q[3];
    const float uv = u.x * v.x + u.y * v.y + u.z * v.z;
    const float uu = u.x * u.x + u.y * u.y + u.z * u.z;
    const Vec3 cxv{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    return {2.0F * uv * u.x + (s * s - uu) * v.x + 2.0F * s * cxv.x,
            2.0F * uv * u.y + (s * s - uu) * v.y + 2.0F * s * cxv.y,
            2.0F * uv * u.z + (s * s - uu) * v.z + 2.0F * s * cxv.z};
}

std::array<float, 4> quat_nlerp(const std::array<float, 4>& a, const std::array<float, 4>& b,
                                float t) noexcept {
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float sign = dot < 0.0F ? -1.0F : 1.0F;
    return quat_normalize({
        a[0] + (sign * b[0] - a[0]) * t,
        a[1] + (sign * b[1] - a[1]) * t,
        a[2] + (sign * b[2] - a[2]) * t,
        a[3] + (sign * b[3] - a[3]) * t,
    });
}

float vec3_len(Vec3 v) noexcept {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

Vec3 vec3_norm(Vec3 v) noexcept {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
        return {0.0F, 1.0F, 0.0F};
    }
    const float l = vec3_len(v);
    if (!std::isfinite(l) || l <= 1e-8F) {
        return {0.0F, 1.0F, 0.0F};
    }
    return {v.x / l, v.y / l, v.z / l};
}

float quintic_decay(float u) noexcept {
    const float t = std::clamp(u, 0.0F, 1.0F);
    const float inv = 1.0F - t;
    return inv * inv * inv * (1.0F + 3.0F * t + 6.0F * t * t);
}

}

void Inertializer::capture_transition(const std::vector<BonePose>& current_pose,
                                      const std::vector<Vec3>& pos_velocities,
                                      const std::vector<BonePose>& target_pose,
                                      float duration_sec) {
    const std::size_t n = std::min(current_pose.size(), target_pose.size());
    duration_ = (std::isfinite(duration_sec) && duration_sec > 1e-4F) ? duration_sec : 1e-4F;
    elapsed_ = 0.0F;
    remaining_ = duration_;
    deltas_.resize(n);
    for (std::size_t i = 0U; i < n; ++i) {
        BoneDelta& d = deltas_[i];
        d.pos_offset = {current_pose[i].position.x - target_pose[i].position.x,
                        current_pose[i].position.y - target_pose[i].position.y,
                        current_pose[i].position.z - target_pose[i].position.z};
        d.pos_vel = i < pos_velocities.size() ? pos_velocities[i] : Vec3{0.0F, 0.0F, 0.0F};
        d.scale_offset = {current_pose[i].scale.x - target_pose[i].scale.x,
                          current_pose[i].scale.y - target_pose[i].scale.y,
                          current_pose[i].scale.z - target_pose[i].scale.z};
        d.rot_offset = quat_normalize(quat_mul(quat_normalize(current_pose[i].rotation),
                                               quat_conj(quat_normalize(target_pose[i].rotation))));
        if (d.rot_offset[3] < 0.0F) {
            for (float& c : d.rot_offset) {
                c = -c;
            }
        }
    }
}

std::vector<BonePose> Inertializer::evaluate(const std::vector<BonePose>& target_pose,
                                             float dt_sec) {
    std::vector<BonePose> out = target_pose;
    if (remaining_ <= 0.0F || deltas_.empty()) {
        return out;
    }
    const float safe_dt = (std::isfinite(dt_sec) && dt_sec > 0.0F) ? dt_sec : 0.0F;
    elapsed_ += safe_dt;
    remaining_ = std::max(0.0F, duration_ - elapsed_);
    const float u = std::clamp(elapsed_ / duration_, 0.0F, 1.0F);
    const float w = quintic_decay(u);
    const float vel_w = elapsed_ * (1.0F - u) * (1.0F - u) * (1.0F - u);
    const std::array<float, 4> identity{0.0F, 0.0F, 0.0F, 1.0F};
    const std::size_t n = std::min(out.size(), deltas_.size());
    for (std::size_t i = 0U; i < n; ++i) {
        const BoneDelta& d = deltas_[i];
        out[i].position.x += d.pos_offset.x * w + d.pos_vel.x * vel_w;
        out[i].position.y += d.pos_offset.y * w + d.pos_vel.y * vel_w;
        out[i].position.z += d.pos_offset.z * w + d.pos_vel.z * vel_w;
        out[i].scale.x += d.scale_offset.x * w;
        out[i].scale.y += d.scale_offset.y * w;
        out[i].scale.z += d.scale_offset.z * w;
        const std::array<float, 4> decayed_rot = quat_nlerp(identity, d.rot_offset, w);
        out[i].rotation = quat_normalize(quat_mul(decayed_rot, quat_normalize(out[i].rotation)));
    }
    return out;
}

void SyncGroup::set_clips(std::vector<SyncClip> clips) {
    clips_ = std::move(clips);
}

void SyncGroup::set_weight(std::size_t index, float weight) {
    if (index < clips_.size()) {
        clips_[index].weight = (std::isfinite(weight) && weight > 0.0F) ? weight : 0.0F;
    }
}

void SyncGroup::set_phase(double normalized_phase) noexcept {
    if (!std::isfinite(normalized_phase)) {
        return;
    }
    double p = std::fmod(normalized_phase, 1.0);
    if (p < 0.0) {
        p += 1.0;
    }
    phase_ = p;
}

double SyncGroup::effective_duration() const noexcept {
    double weight_sum = 0.0;
    double dur_sum = 0.0;
    for (const SyncClip& clip : clips_) {
        if (std::isfinite(clip.weight) && clip.weight > 0.0F && std::isfinite(clip.duration) &&
            clip.duration > 1e-6) {
            weight_sum += static_cast<double>(clip.weight);
            dur_sum += static_cast<double>(clip.weight) * clip.duration;
        }
    }
    if (weight_sum <= 1e-9) {
        if (clips_.empty() || !std::isfinite(clips_.front().duration)) {
            return 1.0;
        }
        return std::max(clips_.front().duration, 1e-6);
    }
    return dur_sum / weight_sum;
}

double SyncGroup::advance(double dt_sec) {
    if (!std::isfinite(dt_sec)) {
        return phase_;
    }
    const double eff = effective_duration();
    if (eff > 1e-9) {
        set_phase(phase_ + (dt_sec / eff));
    }
    return phase_;
}

double SyncGroup::clip_time(std::size_t index) const noexcept {
    if (index >= clips_.size()) {
        return 0.0;
    }
    return phase_ * clips_[index].duration;
}

std::vector<PoseBufferPool::Slot>& PoseBufferPool::acquire_batch(std::size_t count,
                                                                 std::size_t bone_count) {
    if (slots_.size() < count) {
        slots_.resize(count);
    }
    for (std::size_t i = 0U; i < count; ++i) {
        slots_[i].pose.resize(bone_count);
    }
    return slots_;
}

void PoseBufferPool::evaluate_clips_parallel(const std::vector<const CompressedClip*>& clips,
                                             const std::vector<double>& times, PoseBufferPool& pool,
                                             jobs::Pool* workers) {
    const std::size_t count = std::min(clips.size(), times.size());
    if (count == 0U) {
        return;
    }
    pool.slots_.resize(std::max(pool.slots_.size(), count));
    auto eval_one = [&](std::size_t idx) {
        if (clips[idx] != nullptr) {
            clips[idx]->evaluate_pose(times[idx], pool.slots_[idx].pose);
        } else {
            pool.slots_[idx].pose.clear();
        }
    };
    if (workers != nullptr && workers->thread_count() > 0 && count > 1U) {
        workers->parallel_for(count, eval_one);
    } else {
        for (std::size_t i = 0U; i < count; ++i) {
            eval_one(i);
        }
    }
}

DualQuaternion DualQuaternion::from_pose(const BonePose& pose) noexcept {
    DualQuaternion dq;
    dq.real = quat_normalize(pose.rotation);
    const std::array<float, 4> t_quat{pose.position.x, pose.position.y, pose.position.z, 0.0F};
    const std::array<float, 4> prod = quat_mul(t_quat, dq.real);
    dq.dual = {0.5F * prod[0], 0.5F * prod[1], 0.5F * prod[2], 0.5F * prod[3]};
    return dq;
}

DualQuaternion DualQuaternion::normalized() const noexcept {
    const float len2 =
        real[0] * real[0] + real[1] * real[1] + real[2] * real[2] + real[3] * real[3];
    if (!std::isfinite(len2) || len2 <= 1e-12F) {
        return {};
    }
    for (const float c : dual) {
        if (!std::isfinite(c)) {
            return {};
        }
    }
    const float inv = 1.0F / std::sqrt(len2);
    DualQuaternion out;
    for (std::size_t i = 0U; i < 4U; ++i) {
        out.real[i] = real[i] * inv;
        out.dual[i] = dual[i] * inv;
    }
    const float dot = out.real[0] * out.dual[0] + out.real[1] * out.dual[1] +
                      out.real[2] * out.dual[2] + out.real[3] * out.dual[3];
    for (std::size_t i = 0U; i < 4U; ++i) {
        out.dual[i] -= out.real[i] * dot;
    }
    return out;
}

Vec3 DualQuaternion::transform_point(Vec3 point) const noexcept {
    const Vec3 rot_p = quat_rotate(real, point);
    const std::array<float, 4> t_q = quat_mul(dual, quat_conj(real));
    return {rot_p.x + 2.0F * t_q[0], rot_p.y + 2.0F * t_q[1], rot_p.z + 2.0F * t_q[2]};
}

Vec3 DualQuaternion::transform_normal(Vec3 normal) const noexcept {
    return vec3_norm(quat_rotate(real, normal));
}

void skin_vertices_dqs(const std::vector<SkinVertex>& rest_vertices,
                       const std::vector<DualQuaternion>& bone_dqs,
                       std::vector<SkinVertex>& out_vertices) {
    out_vertices.resize(rest_vertices.size());
    if (bone_dqs.empty()) {
        out_vertices = rest_vertices;
        return;
    }
    for (std::size_t v = 0U; v < rest_vertices.size(); ++v) {
        const SkinVertex& src = rest_vertices[v];
        DualQuaternion blended;
        blended.real = {0.0F, 0.0F, 0.0F, 0.0F};
        blended.dual = {0.0F, 0.0F, 0.0F, 0.0F};
        std::array<float, 4> pivot{0.0F, 0.0F, 0.0F, 1.0F};
        bool has_pivot = false;
        for (std::size_t k = 0U; k < 4U; ++k) {
            const float w = src.weights[k];
            if (!std::isfinite(w) || w <= 0.0F) {
                continue;
            }
            const std::size_t j = std::min<std::size_t>(src.joints[k], bone_dqs.size() - 1U);
            const DualQuaternion& dq = bone_dqs[j];
            float sign = 1.0F;
            if (!has_pivot) {
                pivot = dq.real;
                has_pivot = true;
            } else {
                const float dot = pivot[0] * dq.real[0] + pivot[1] * dq.real[1] +
                                  pivot[2] * dq.real[2] + pivot[3] * dq.real[3];
                if (dot < 0.0F) {
                    sign = -1.0F;
                }
            }
            const float sw = w * sign;
            for (std::size_t c = 0U; c < 4U; ++c) {
                blended.real[c] += dq.real[c] * sw;
                blended.dual[c] += dq.dual[c] * sw;
            }
        }
        const DualQuaternion unit = has_pivot ? blended.normalized() : DualQuaternion{};
        SkinVertex dst = src;
        dst.position = unit.transform_point(src.position);
        dst.normal = unit.transform_normal(src.normal);
        out_vertices[v] = dst;
    }
}

SparseMorphTarget compress_morph_target(std::string name, const std::vector<Vec3>& pos_deltas,
                                        const std::vector<Vec3>& normal_deltas, float epsilon) {
    SparseMorphTarget out;
    out.name = std::move(name);
    const std::size_t n = std::max(pos_deltas.size(), normal_deltas.size());
    const float eps2 = epsilon * epsilon;
    for (std::size_t i = 0U; i < n; ++i) {
        const Vec3 dp = i < pos_deltas.size() ? pos_deltas[i] : Vec3{0.0F, 0.0F, 0.0F};
        const Vec3 dn = i < normal_deltas.size() ? normal_deltas[i] : Vec3{0.0F, 0.0F, 0.0F};
        const float p2 = dp.x * dp.x + dp.y * dp.y + dp.z * dp.z;
        const float n2 = dn.x * dn.x + dn.y * dn.y + dn.z * dn.z;
        if (p2 > eps2 || n2 > eps2) {
            out.deltas.push_back({static_cast<std::uint32_t>(i), dp, dn});
        }
    }
    return out;
}

void apply_sparse_morphs(std::vector<SkinVertex>& vertices,
                         const std::vector<SparseMorphTarget>& targets,
                         const std::vector<float>& weights) {
    const std::size_t count = std::min(targets.size(), weights.size());
    for (std::size_t t = 0U; t < count; ++t) {
        const float w = weights[t];
        if (!std::isfinite(w) || std::abs(w) <= 1e-6F) {
            continue;
        }
        for (const SparseMorphDelta& d : targets[t].deltas) {
            if (d.vertex_index >= vertices.size()) {
                continue;
            }
            SkinVertex& v = vertices[d.vertex_index];
            v.position.x += d.delta_pos.x * w;
            v.position.y += d.delta_pos.y * w;
            v.position.z += d.delta_pos.z * w;
            v.normal.x += d.delta_normal.x * w;
            v.normal.y += d.delta_normal.y * w;
            v.normal.z += d.delta_normal.z * w;
        }
    }
    for (SkinVertex& v : vertices) {
        v.normal = vec3_norm(v.normal);
    }
}

FullBodyIkResult solve_full_body_ik(std::vector<IkChain> chains, float max_pelvis_drop,
                                    int iterations) {
    FullBodyIkResult result;
    const int iters = std::clamp(iterations, 1, 64);
    const float safe_max_drop =
        (std::isfinite(max_pelvis_drop) && max_pelvis_drop > 0.0F) ? max_pelvis_drop : 0.0F;

    float pelvis_drop = 0.0F;
    for (const IkChain& chain : chains) {
        if (chain.joints.size() < 2U || !std::isfinite(chain.weight) || chain.weight <= 0.0F) {
            continue;
        }
        float total_len = 0.0F;
        for (std::size_t i = 1U; i < chain.joints.size(); ++i) {
            total_len += vec3_len({chain.joints[i].x - chain.joints[i - 1U].x,
                                   chain.joints[i].y - chain.joints[i - 1U].y,
                                   chain.joints[i].z - chain.joints[i - 1U].z});
        }
        const float dist = vec3_len({chain.target.x - chain.joints.front().x,
                                     chain.target.y - chain.joints.front().y,
                                     chain.target.z - chain.joints.front().z});
        if (std::isfinite(dist) && dist > total_len && chain.target.y < chain.joints.front().y) {
            pelvis_drop = std::max(pelvis_drop, std::min(dist - total_len, safe_max_drop));
        }
    }
    result.pelvis_offset_y = -pelvis_drop;

    for (IkChain& chain : chains) {
        if (chain.joints.size() < 2U) {
            result.solved_chains.push_back(chain.joints);
            continue;
        }
        for (Vec3& j : chain.joints) {
            j.y += result.pelvis_offset_y;
        }
        std::vector<float> lengths(chain.joints.size() - 1U, 0.0F);
        for (std::size_t i = 0U; i < lengths.size(); ++i) {
            lengths[i] = vec3_len({chain.joints[i + 1U].x - chain.joints[i].x,
                                   chain.joints[i + 1U].y - chain.joints[i].y,
                                   chain.joints[i + 1U].z - chain.joints[i].z});
        }
        const Vec3 root = chain.joints.front();
        const float w = std::isfinite(chain.weight) ? std::clamp(chain.weight, 0.0F, 1.0F) : 0.0F;
        const Vec3 blended_target{
            chain.joints.back().x + (chain.target.x - chain.joints.back().x) * w,
            chain.joints.back().y + (chain.target.y - chain.joints.back().y) * w,
            chain.joints.back().z + (chain.target.z - chain.joints.back().z) * w,
        };
        for (int iter = 0; iter < iters; ++iter) {
            chain.joints.back() = blended_target;
            for (std::size_t i = lengths.size(); i-- > 0U;) {
                const Vec3 dir = vec3_norm({chain.joints[i].x - chain.joints[i + 1U].x,
                                            chain.joints[i].y - chain.joints[i + 1U].y,
                                            chain.joints[i].z - chain.joints[i + 1U].z});
                chain.joints[i] = {chain.joints[i + 1U].x + dir.x * lengths[i],
                                   chain.joints[i + 1U].y + dir.y * lengths[i],
                                   chain.joints[i + 1U].z + dir.z * lengths[i]};
            }
            chain.joints.front() = root;
            for (std::size_t i = 0U; i < lengths.size(); ++i) {
                const Vec3 dir = vec3_norm({chain.joints[i + 1U].x - chain.joints[i].x,
                                            chain.joints[i + 1U].y - chain.joints[i].y,
                                            chain.joints[i + 1U].z - chain.joints[i].z});
                chain.joints[i + 1U] = {chain.joints[i].x + dir.x * lengths[i],
                                        chain.joints[i].y + dir.y * lengths[i],
                                        chain.joints[i].z + dir.z * lengths[i]};
            }
        }
        if (chain.use_pole && chain.joints.size() == 3U) {
            const Vec3 end = chain.joints.back();
            const Vec3 axis_raw{end.x - root.x, end.y - root.y, end.z - root.z};
            const float axis_len = vec3_len(axis_raw);
            if (std::isfinite(axis_len) && axis_len > 1e-6F) {
                const Vec3 axis{axis_raw.x / axis_len, axis_raw.y / axis_len,
                                axis_raw.z / axis_len};
                const Vec3 pole_rel{chain.pole.x - root.x, chain.pole.y - root.y,
                                    chain.pole.z - root.z};
                const float pole_along =
                    pole_rel.x * axis.x + pole_rel.y * axis.y + pole_rel.z * axis.z;
                const Vec3 pole_perp{pole_rel.x - axis.x * pole_along,
                                     pole_rel.y - axis.y * pole_along,
                                     pole_rel.z - axis.z * pole_along};
                const float pole_perp_len = vec3_len(pole_perp);
                if (std::isfinite(pole_perp_len) && pole_perp_len > 1e-6F) {
                    const Vec3 pole_dir{pole_perp.x / pole_perp_len, pole_perp.y / pole_perp_len,
                                        pole_perp.z / pole_perp_len};
                    for (std::size_t k = 1U; k + 1U < chain.joints.size(); ++k) {
                        const Vec3 j_rel{chain.joints[k].x - root.x, chain.joints[k].y - root.y,
                                         chain.joints[k].z - root.z};
                        const float j_along =
                            j_rel.x * axis.x + j_rel.y * axis.y + j_rel.z * axis.z;
                        const Vec3 j_perp{j_rel.x - axis.x * j_along, j_rel.y - axis.y * j_along,
                                          j_rel.z - axis.z * j_along};
                        const float j_perp_len = vec3_len(j_perp);
                        if (std::isfinite(j_perp_len) && j_perp_len > 1e-6F) {
                            chain.joints[k] = {root.x + axis.x * j_along + pole_dir.x * j_perp_len,
                                               root.y + axis.y * j_along + pole_dir.y * j_perp_len,
                                               root.z + axis.z * j_along + pole_dir.z * j_perp_len};
                        }
                    }
                }
            }
        }
        const float err = vec3_len({chain.joints.back().x - blended_target.x,
                                    chain.joints.back().y - blended_target.y,
                                    chain.joints.back().z - blended_target.z});
        result.max_error = std::max(result.max_error, err);
        result.solved_chains.push_back(std::move(chain.joints));
    }
    return result;
}

Vec3 FootLockState::update(Vec3 anim_foot_pos, float foot_speed, float terrain_height, float dt_sec,
                           const FootLockConfig& config) {
    const float safe_terrain = std::isfinite(terrain_height) ? terrain_height : 0.0F;
    const float safe_speed = std::isfinite(foot_speed) ? foot_speed : 0.0F;
    const float safe_dt = (std::isfinite(dt_sec) && dt_sec > 0.0F) ? dt_sec : 0.0F;
    const float target_y = std::max(anim_foot_pos.y, safe_terrain + config.foot_sole_offset);
    const Vec3 grounded{anim_foot_pos.x, target_y, anim_foot_pos.z};
    if (!locked_ && safe_speed <= config.lock_speed_threshold &&
        anim_foot_pos.y <= safe_terrain + config.foot_sole_offset + 0.08F) {
        locked_ = true;
        locked_world_pos = grounded;
    } else if (locked_ && safe_speed >= config.release_speed_threshold) {
        locked_ = false;
    }
    const float target_weight = locked_ ? 1.0F : 0.0F;
    const float step = std::clamp(config.blend_rate * safe_dt, 0.0F, 1.0F);
    lock_weight_ += (target_weight - lock_weight_) * step;
    if (locked_) {
        locked_world_pos.y = safe_terrain + config.foot_sole_offset;
    }
    return {grounded.x + (locked_world_pos.x - grounded.x) * lock_weight_,
            grounded.y + (locked_world_pos.y - grounded.y) * lock_weight_,
            grounded.z + (locked_world_pos.z - grounded.z) * lock_weight_};
}

std::vector<BonePose> retarget_pose_runtime(const std::vector<RetargetBoneSpec>& source_skeleton,
                                            const std::vector<RetargetBoneSpec>& target_skeleton,
                                            const std::vector<BonePose>& source_pose) {
    std::unordered_map<std::string, std::size_t> src_by_name;
    src_by_name.reserve(source_skeleton.size());
    for (std::size_t i = 0U; i < source_skeleton.size(); ++i) {
        src_by_name.emplace(source_skeleton[i].name, i);
    }

    std::vector<BonePose> out(target_skeleton.size());
    for (std::size_t t = 0U; t < target_skeleton.size(); ++t) {
        const RetargetBoneSpec& tgt = target_skeleton[t];
        BonePose pose;
        pose.position = tgt.rest_local_pos;
        pose.rotation = quat_normalize(tgt.rest_local_rot);
        pose.scale = {1.0F, 1.0F, 1.0F};

        const auto it = src_by_name.find(tgt.name);
        if (it != src_by_name.end() && it->second < source_pose.size()) {
            const RetargetBoneSpec& src = source_skeleton[it->second];
            const BonePose& sp = source_pose[it->second];
            const std::array<float, 4> src_rest = quat_normalize(src.rest_local_rot);
            const std::array<float, 4> delta_rot =
                quat_normalize(quat_mul(quat_normalize(sp.rotation), quat_conj(src_rest)));
            pose.rotation = quat_normalize(quat_mul(delta_rot, pose.rotation));
            if (tgt.parent < 0) {
                float ratio = 1.0F;
                if (std::isfinite(src.rest_local_pos.y) && std::isfinite(tgt.rest_local_pos.y) &&
                    std::abs(src.rest_local_pos.y) >= 1e-3F &&
                    std::abs(tgt.rest_local_pos.y) >= 1e-3F) {
                    ratio = std::abs(tgt.rest_local_pos.y) / std::abs(src.rest_local_pos.y);
                }
                pose.position = {
                    tgt.rest_local_pos.x + (sp.position.x - src.rest_local_pos.x) * ratio,
                    tgt.rest_local_pos.y + (sp.position.y - src.rest_local_pos.y) * ratio,
                    tgt.rest_local_pos.z + (sp.position.z - src.rest_local_pos.z) * ratio,
                };
            }
            pose.scale = sp.scale;
        }
        out[t] = pose;
    }
    return out;
}

}
