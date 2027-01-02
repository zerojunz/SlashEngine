#include "slash/animation/compression.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace slash::animation {
namespace {

constexpr float kInvSqrt2 = 0.70710678118654752440F;

std::array<float, 4> normalize_quat(const std::array<float, 4>& q) noexcept {
    const float len2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(len2) || len2 <= 1e-12F) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    const float inv = 1.0F / std::sqrt(len2);
    return {q[0] * inv, q[1] * inv, q[2] * inv, q[3] * inv};
}

std::array<float, 4> nlerp_quat(const std::array<float, 4>& a, const std::array<float, 4>& b,
                                float t) noexcept {
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float sign = dot < 0.0F ? -1.0F : 1.0F;
    return normalize_quat({
        a[0] + (sign * b[0] - a[0]) * t,
        a[1] + (sign * b[1] - a[1]) * t,
        a[2] + (sign * b[2] - a[2]) * t,
        a[3] + (sign * b[3] - a[3]) * t,
    });
}

std::uint16_t quantize_u16(float value, float lo, float hi) noexcept {
    const double span = static_cast<double>(hi) - static_cast<double>(lo);
    if (!std::isfinite(value) || !std::isfinite(lo) || !std::isfinite(hi) || !std::isfinite(span) ||
        span <= 1e-12) {
        return 0U;
    }
    const double norm =
        std::clamp((static_cast<double>(value) - static_cast<double>(lo)) / span, 0.0, 1.0);
    const auto code = static_cast<std::int64_t>(std::llround(norm * 65535.0));
    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(code, 0, 65535));
}

float dequantize_u16(std::uint16_t code, float lo, float hi) noexcept {
    const double span = static_cast<double>(hi) - static_cast<double>(lo);
    if (!std::isfinite(lo) || !std::isfinite(hi) || !std::isfinite(span)) {
        return std::isfinite(lo) ? lo : 0.0F;
    }
    const double t = static_cast<double>(code) / 65535.0;
    return static_cast<float>(static_cast<double>(lo) + t * span);
}

CompressedQuatSample encode_quat_sample(const std::array<float, 4>& xyzw) noexcept {
    std::array<float, 4> q = normalize_quat(xyzw);
    std::size_t largest = 0U;
    float max_abs = std::abs(q[0]);
    for (std::size_t i = 1U; i < 4U; ++i) {
        const float a = std::abs(q[i]);
        if (a > max_abs) {
            max_abs = a;
            largest = i;
        }
    }
    if (q[largest] < 0.0F) {
        for (float& c : q) {
            c = -c;
        }
    }
    CompressedQuatSample out;
    out.largest_index = static_cast<std::uint8_t>(largest);
    std::size_t slot = 0U;
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (i == largest) {
            continue;
        }
        out.comps[slot++] = quantize_u16(q[i], -kInvSqrt2, kInvSqrt2);
    }
    return out;
}

std::array<float, 4> decode_quat_sample(const CompressedQuatSample& s) noexcept {
    std::array<float, 4> q{};
    const std::size_t largest = std::min<std::size_t>(s.largest_index, 3U);
    float sum_sq = 0.0F;
    std::size_t slot = 0U;
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (i == largest) {
            continue;
        }
        const float c = dequantize_u16(s.comps[slot++], -kInvSqrt2, kInvSqrt2);
        q[i] = c;
        sum_sq += c * c;
    }
    q[largest] = std::sqrt(std::max(0.0F, 1.0F - sum_sq));
    return normalize_quat(q);
}

std::pair<std::size_t, float> find_segment(const std::vector<float>& times, double time) noexcept {
    if (times.size() <= 1U || !std::isfinite(time) || time <= static_cast<double>(times.front())) {
        return {0U, 0.0F};
    }
    if (time >= static_cast<double>(times.back())) {
        return {times.size() - 1U, 0.0F};
    }
    const auto it =
        std::upper_bound(times.begin(), times.end(), time,
                         [](double t, float key) noexcept { return t < static_cast<double>(key); });
    const auto hi = static_cast<std::size_t>(it - times.begin());
    if (hi == 0U) {
        return {0U, 0.0F};
    }
    if (hi >= times.size()) {
        return {times.size() - 1U, 0.0F};
    }
    const std::size_t lo = hi - 1U;
    const double span = static_cast<double>(times[hi]) - static_cast<double>(times[lo]);
    const float alpha = span > 1e-9 ? static_cast<float>(std::clamp(
                                          (time - static_cast<double>(times[lo])) / span, 0.0, 1.0))
                                    : 0.0F;
    return {lo, alpha};
}

}

Vec3 CompressedVec3Track::sample(double time) const noexcept {
    if (is_constant || quantized.empty()) {
        return constant_value;
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    const std::size_t lo = std::min(raw_lo, quantized.size() - 1U);
    const auto decode = [&](std::size_t idx) -> Vec3 {
        const auto& q = quantized[idx];
        return {dequantize_u16(q[0], bounds_min.x, bounds_max.x),
                dequantize_u16(q[1], bounds_min.y, bounds_max.y),
                dequantize_u16(q[2], bounds_min.z, bounds_max.z)};
    };
    const Vec3 a = decode(lo);
    if (alpha <= 0.0F || lo + 1U >= quantized.size()) {
        return a;
    }
    const Vec3 b = decode(lo + 1U);
    return {a.x + (b.x - a.x) * alpha, a.y + (b.y - a.y) * alpha, a.z + (b.z - a.z) * alpha};
}

std::size_t CompressedVec3Track::memory_bytes() const noexcept {
    return sizeof(CompressedVec3Track) + times.size() * sizeof(float) +
           quantized.size() * sizeof(std::array<std::uint16_t, 3>);
}

std::array<float, 4> CompressedQuatTrack::sample(double time) const noexcept {
    if (is_constant || quantized.empty()) {
        return constant_value;
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    const std::size_t lo = std::min(raw_lo, quantized.size() - 1U);
    const std::array<float, 4> a = decode_quat_sample(quantized[lo]);
    if (alpha <= 0.0F || lo + 1U >= quantized.size()) {
        return a;
    }
    const std::array<float, 4> b = decode_quat_sample(quantized[lo + 1U]);
    return nlerp_quat(a, b, alpha);
}

std::size_t CompressedQuatTrack::memory_bytes() const noexcept {
    return sizeof(CompressedQuatTrack) + times.size() * sizeof(float) +
           quantized.size() * sizeof(CompressedQuatSample);
}

BonePose CompressedBoneTrack::sample(double time) const noexcept {
    return {position.sample(time), rotation.sample(time), scale.sample(time)};
}

std::size_t CompressedBoneTrack::memory_bytes() const noexcept {
    return sizeof(CompressedBoneTrack) + bone_name.size() +
           (position.memory_bytes() - sizeof(CompressedVec3Track)) +
           (rotation.memory_bytes() - sizeof(CompressedQuatTrack)) +
           (scale.memory_bytes() - sizeof(CompressedVec3Track));
}

float TypedValueTrack::sample_float(double time) const noexcept {
    if (float_values.empty()) {
        return 0.0F;
    }
    if (is_constant || float_values.size() == 1U) {
        return float_values.front();
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    const std::size_t lo = std::min(raw_lo, float_values.size() - 1U);
    if (alpha <= 0.0F || lo + 1U >= float_values.size()) {
        return float_values[lo];
    }
    return float_values[lo] + (float_values[lo + 1U] - float_values[lo]) * alpha;
}

Vec3 TypedValueTrack::sample_vec3(double time) const noexcept {
    if (vec3_values.empty()) {
        return {0.0F, 0.0F, 0.0F};
    }
    if (is_constant || vec3_values.size() == 1U) {
        return vec3_values.front();
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    const std::size_t lo = std::min(raw_lo, vec3_values.size() - 1U);
    if (alpha <= 0.0F || lo + 1U >= vec3_values.size()) {
        return vec3_values[lo];
    }
    const Vec3 a = vec3_values[lo];
    const Vec3 b = vec3_values[lo + 1U];
    return {a.x + (b.x - a.x) * alpha, a.y + (b.y - a.y) * alpha, a.z + (b.z - a.z) * alpha};
}

std::array<float, 4> TypedValueTrack::sample_quat(double time) const noexcept {
    if (quat_values.empty()) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    if (is_constant || quat_values.size() == 1U) {
        return quat_values.front();
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    const std::size_t lo = std::min(raw_lo, quat_values.size() - 1U);
    if (alpha <= 0.0F || lo + 1U >= quat_values.size()) {
        return quat_values[lo];
    }
    return nlerp_quat(quat_values[lo], quat_values[lo + 1U], alpha);
}

bool TypedValueTrack::sample_bool(double time) const noexcept {
    if (bool_values.empty()) {
        return false;
    }
    if (is_constant || bool_values.size() == 1U) {
        return bool_values.front() != 0U;
    }
    const auto [raw_lo, alpha] = find_segment(times, time);
    (void)alpha;
    const std::size_t lo = std::min(raw_lo, bool_values.size() - 1U);
    return bool_values[lo] != 0U;
}

std::size_t TypedValueTrack::memory_bytes() const noexcept {
    return sizeof(TypedValueTrack) + path.size() + times.size() * sizeof(float) +
           float_values.size() * sizeof(float) + vec3_values.size() * sizeof(Vec3) +
           quat_values.size() * sizeof(std::array<float, 4>) + bool_values.size();
}

double CompressedClip::wrap_time(double time) const noexcept {
    if (!std::isfinite(time) || !std::isfinite(duration) || duration <= 1e-9) {
        return 0.0;
    }
    if (loop == LoopMode::None) {
        return std::clamp(time, 0.0, duration);
    }
    if (loop == LoopMode::Linear) {
        double m = std::fmod(time, duration);
        if (m < 0.0) {
            m += duration;
        }
        return m;
    }
    const double period = duration * 2.0;
    double m = std::fmod(time, period);
    if (m < 0.0) {
        m += period;
    }
    return m <= duration ? m : (period - m);
}

void CompressedClip::evaluate_pose(double time, std::vector<BonePose>& out_pose) const {
    const double t = wrap_time(time);
    out_pose.resize(bones.size());
    for (std::size_t i = 0U; i < bones.size(); ++i) {
        out_pose[i] = bones[i].sample(t);
    }
}

std::size_t CompressedClip::memory_bytes() const noexcept {
    std::size_t total = sizeof(CompressedClip) + name.size();
    for (const CompressedBoneTrack& b : bones) {
        total += b.memory_bytes();
    }
    for (const TypedValueTrack& v : value_tracks) {
        total += v.memory_bytes();
    }
    return total;
}

float CompressedClip::compression_ratio() const noexcept {
    const std::size_t compressed = memory_bytes();
    if (compressed == 0U || uncompressed_bytes == 0U) {
        return 1.0F;
    }
    return static_cast<float>(uncompressed_bytes) / static_cast<float>(compressed);
}

CompressedVec3Track compress_vec3_track(const std::vector<float>& times,
                                        const std::vector<Vec3>& values, float tolerance) {
    CompressedVec3Track out;
    const std::size_t count = std::min(times.size(), values.size());
    if (count == 0U) {
        return out;
    }
    auto sanitize_vec = [](Vec3 v) noexcept -> Vec3 {
        return {std::isfinite(v.x) ? v.x : 0.0F, std::isfinite(v.y) ? v.y : 0.0F,
                std::isfinite(v.z) ? v.z : 0.0F};
    };
    const float tol = (std::isfinite(tolerance) && tolerance >= 0.0F) ? tolerance : 1e-4F;
    const Vec3 first = sanitize_vec(values.front());
    out.constant_value = first;
    Vec3 lo = first;
    Vec3 hi = first;
    bool constant = true;
    for (std::size_t i = 1U; i < count; ++i) {
        const Vec3 v = sanitize_vec(values[i]);
        lo.x = std::min(lo.x, v.x);
        lo.y = std::min(lo.y, v.y);
        lo.z = std::min(lo.z, v.z);
        hi.x = std::max(hi.x, v.x);
        hi.y = std::max(hi.y, v.y);
        hi.z = std::max(hi.z, v.z);
        if (std::abs(v.x - first.x) > tol || std::abs(v.y - first.y) > tol ||
            std::abs(v.z - first.z) > tol) {
            constant = false;
        }
    }
    if (constant) {
        out.is_constant = true;
        return out;
    }
    out.is_constant = false;
    out.bounds_min = lo;
    out.bounds_max = hi;
    out.times.assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(count));
    out.quantized.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const Vec3 v = sanitize_vec(values[i]);
        out.quantized.push_back({quantize_u16(v.x, lo.x, hi.x), quantize_u16(v.y, lo.y, hi.y),
                                 quantize_u16(v.z, lo.z, hi.z)});
    }
    return out;
}

CompressedQuatTrack compress_quat_track(const std::vector<float>& times,
                                        const std::vector<std::array<float, 4>>& values,
                                        float tolerance) {
    CompressedQuatTrack out;
    const std::size_t count = std::min(times.size(), values.size());
    if (count == 0U) {
        return out;
    }
    const std::array<float, 4> first = normalize_quat(values.front());
    out.constant_value = first;
    bool constant = true;
    for (std::size_t i = 1U; i < count; ++i) {
        const std::array<float, 4> cur = normalize_quat(values[i]);
        const float dot =
            std::abs(first[0] * cur[0] + first[1] * cur[1] + first[2] * cur[2] + first[3] * cur[3]);
        if (1.0F - dot > tolerance) {
            constant = false;
            break;
        }
    }
    if (constant) {
        out.is_constant = true;
        return out;
    }
    out.is_constant = false;
    out.times.assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(count));
    out.quantized.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        out.quantized.push_back(encode_quat_sample(values[i]));
    }
    return out;
}

CompressedClip compress_animation(const Animation& animation, std::string_view name,
                                  const CompressionSettings& settings) {
    CompressedClip clip;
    clip.name = std::string(name);
    clip.duration = animation.length;
    clip.loop = animation.loop;

    std::map<std::string, std::size_t, std::less<>> bone_lookup;
    for (const Track& track : animation.tracks) {
        clip.uncompressed_bytes += track.keys.size() * (sizeof(Key) + 64U);
        if (track.keys.empty()) {
            continue;
        }
        if (track.type == TrackType::Node) {
            auto [it, inserted] = bone_lookup.try_emplace(track.node, clip.bones.size());
            if (inserted) {
                CompressedBoneTrack bt;
                bt.bone_name = track.node;
                bt.bone_index = static_cast<std::uint32_t>(it->second);
                bt.scale.constant_value = {1.0F, 1.0F, 1.0F};
                clip.bones.push_back(std::move(bt));
            }
            CompressedBoneTrack& bt = clip.bones[it->second];
            std::vector<float> times;
            times.reserve(track.keys.size());
            for (const Key& k : track.keys) {
                times.push_back(static_cast<float>(k.time));
            }
            if (track.property == scene3d::NodeProperty::Position ||
                track.property == scene3d::NodeProperty::Scale) {
                std::vector<Vec3> vecs;
                vecs.reserve(track.keys.size());
                for (const Key& k : track.keys) {
                    if (k.value.is_array() && k.value.as_array().size() >= 3U) {
                        const auto& a = k.value.as_array();
                        vecs.push_back({static_cast<float>(a[0].as_double()),
                                        static_cast<float>(a[1].as_double()),
                                        static_cast<float>(a[2].as_double())});
                    } else {
                        vecs.push_back(track.property == scene3d::NodeProperty::Scale
                                           ? Vec3{1.0F, 1.0F, 1.0F}
                                           : Vec3{0.0F, 0.0F, 0.0F});
                    }
                }
                if (track.property == scene3d::NodeProperty::Position) {
                    bt.position = compress_vec3_track(times, vecs, settings.position_tolerance);
                } else {
                    bt.scale = compress_vec3_track(times, vecs, settings.scale_tolerance);
                }
            } else if (track.property == scene3d::NodeProperty::Rotation) {
                std::vector<std::array<float, 4>> quats;
                quats.reserve(track.keys.size());
                for (const Key& k : track.keys) {
                    if (k.value.is_array() && k.value.as_array().size() >= 4U) {
                        const auto& a = k.value.as_array();
                        quats.push_back({static_cast<float>(a[0].as_double()),
                                         static_cast<float>(a[1].as_double()),
                                         static_cast<float>(a[2].as_double()),
                                         static_cast<float>(a[3].as_double())});
                    } else {
                        quats.push_back({0.0F, 0.0F, 0.0F, 1.0F});
                    }
                }
                bt.rotation = compress_quat_track(times, quats, settings.rotation_tolerance);
            }
            continue;
        }
        if (track.type == TrackType::Value) {
            TypedValueTrack vt;
            vt.path = track.path;
            const json::Value& first = track.keys.front().value;
            if (first.is_number()) {
                vt.kind = TypedValueKind::Float;
                const auto f0 = static_cast<float>(first.as_double());
                bool constant = true;
                for (const Key& k : track.keys) {
                    const auto v =
                        k.value.is_number() ? static_cast<float>(k.value.as_double()) : f0;
                    if (std::abs(v - f0) > settings.scalar_tolerance) {
                        constant = false;
                    }
                    vt.times.push_back(static_cast<float>(k.time));
                    vt.float_values.push_back(v);
                }
                if (constant) {
                    vt.is_constant = true;
                    vt.times.clear();
                    vt.float_values.resize(1U);
                } else {
                    vt.is_constant = false;
                }
                clip.value_tracks.push_back(std::move(vt));
            } else if (first.is_bool()) {
                vt.kind = TypedValueKind::Bool;
                const bool b0 = first.as_bool();
                bool constant = true;
                for (const Key& k : track.keys) {
                    const bool v = k.value.is_bool() ? k.value.as_bool() : b0;
                    if (v != b0) {
                        constant = false;
                    }
                    vt.times.push_back(static_cast<float>(k.time));
                    vt.bool_values.push_back(v ? 1U : 0U);
                }
                if (constant) {
                    vt.is_constant = true;
                    vt.times.clear();
                    vt.bool_values.resize(1U);
                } else {
                    vt.is_constant = false;
                }
                clip.value_tracks.push_back(std::move(vt));
            } else if (first.is_array() && first.as_array().size() == 3U) {
                vt.kind = TypedValueKind::Vec3;
                bool constant = true;
                for (const Key& k : track.keys) {
                    Vec3 v{0.0F, 0.0F, 0.0F};
                    if (k.value.is_array() && k.value.as_array().size() == 3U) {
                        const auto& a = k.value.as_array();
                        v = {static_cast<float>(a[0].as_double()),
                             static_cast<float>(a[1].as_double()),
                             static_cast<float>(a[2].as_double())};
                    }
                    if (!vt.vec3_values.empty() &&
                        (std::abs(v.x - vt.vec3_values.front().x) > settings.position_tolerance ||
                         std::abs(v.y - vt.vec3_values.front().y) > settings.position_tolerance ||
                         std::abs(v.z - vt.vec3_values.front().z) > settings.position_tolerance)) {
                        constant = false;
                    }
                    vt.times.push_back(static_cast<float>(k.time));
                    vt.vec3_values.push_back(v);
                }
                if (constant) {
                    vt.is_constant = true;
                    vt.times.clear();
                    vt.vec3_values.resize(1U);
                } else {
                    vt.is_constant = false;
                }
                clip.value_tracks.push_back(std::move(vt));
            }
        }
    }
    return clip;
}

}
