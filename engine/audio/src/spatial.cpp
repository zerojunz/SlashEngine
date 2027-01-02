#include "slash/audio/spatial.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace slash::audio {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0F * kPi;
constexpr float kHalfPi = 0.5F * kPi;
constexpr float kEpsilon = 1.0e-6F;

[[nodiscard]] float clamp_f(float v, float lo, float hi) noexcept {
    if (std::isnan(v)) {
        return lo;
    }
    if (v <= lo) {
        return lo;
    }
    if (v >= hi) {
        return hi;
    }
    return v;
}

[[nodiscard]] float finite_or(float v, float fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

[[nodiscard]] bool is_finite_vec(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] float db_to_linear(float db) noexcept {
    const float clamped = clamp_f(db, -96.0F, 24.0F);
    return slash::exp(clamped * (std::numbers::ln10_v<float> / 20.0F));
}

[[nodiscard]] Vec3 normalize_safe(Vec3 v, Vec3 fallback) noexcept {
    const float len2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (!std::isfinite(len2) || len2 <= kEpsilon * kEpsilon) {
        return fallback;
    }
    const float inv = 1.0F / std::sqrt(len2);
    return {v.x * inv, v.y * inv, v.z * inv};
}

[[nodiscard]] Vec3 cross_vec(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] float dot_vec(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] float distance_vec(Vec3 a, Vec3 b) noexcept {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

[[nodiscard]] float one_pole_alpha(float cutoff_hz, std::uint32_t sample_rate) noexcept {
    const float sr = sample_rate > 0U ? static_cast<float>(sample_rate) : 48000.0F;
    const float nyquist = 0.49F * sr;
    if (nyquist <= 20.0F) {
        return 1.0F;
    }
    const float fc = clamp_f(cutoff_hz, 20.0F, nyquist);
    if (fc >= nyquist * 0.98F) {
        return 1.0F;
    }
    const float x = slash::exp(-kTwoPi * fc / sr);
    return clamp_f(1.0F - x, 0.0F, 1.0F);
}

[[nodiscard]] bool segment_intersects_aabb(Vec3 p0, Vec3 p1, Vec3 bmin, Vec3 bmax,
                                           float& t_hit) noexcept {
    if (!is_finite_vec(p0) || !is_finite_vec(p1) || !is_finite_vec(bmin) || !is_finite_vec(bmax)) {
        return false;
    }
    const Vec3 d{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
    float tmin = 0.0F;
    float tmax = 1.0F;

    const std::array<float, 3> origin{static_cast<float>(p0.x), static_cast<float>(p0.y),
                                      static_cast<float>(p0.z)};
    const std::array<float, 3> dir{static_cast<float>(d.x), static_cast<float>(d.y),
                                   static_cast<float>(d.z)};
    const std::array<float, 3> mn{static_cast<float>(std::min(bmin.x, bmax.x)),
                                  static_cast<float>(std::min(bmin.y, bmax.y)),
                                  static_cast<float>(std::min(bmin.z, bmax.z))};
    const std::array<float, 3> mx{static_cast<float>(std::max(bmin.x, bmax.x)),
                                  static_cast<float>(std::max(bmin.y, bmax.y)),
                                  static_cast<float>(std::max(bmin.z, bmax.z))};

    for (std::size_t axis = 0U; axis < 3U; ++axis) {
        if (std::fabs(dir[axis]) <= kEpsilon) {
            if (origin[axis] < mn[axis] || origin[axis] > mx[axis]) {
                return false;
            }
        } else {
            const float inv = 1.0F / dir[axis];
            float t1 = (mn[axis] - origin[axis]) * inv;
            float t2 = (mx[axis] - origin[axis]) * inv;
            if (t1 > t2) {
                std::swap(t1, t2);
            }
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) {
                return false;
            }
        }
    }
    t_hit = tmin;
    return tmax >= 0.0F && tmin <= 1.0F;
}

void radix2_fft(std::vector<float>& re, std::vector<float>& im, bool inverse) noexcept {
    const std::size_t n = re.size();
    if (n <= 1U || (n & (n - 1U)) != 0U || im.size() != n) {
        return;
    }

    for (std::size_t i = 1U, j = 0U; i < n; ++i) {
        std::size_t bit = n >> 1U;
        while ((j & bit) != 0U) {
            j ^= bit;
            bit >>= 1U;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }

    const float sign = inverse ? 1.0F : -1.0F;
    for (std::size_t len = 2U; len <= n; len <<= 1U) {
        const std::size_t half = len >> 1U;
        const float angle_step = sign * kTwoPi / static_cast<float>(len);
        for (std::size_t k = 0U; k < half; ++k) {
            const float angle = angle_step * static_cast<float>(k);
            const Vec2f cs = slash::cos_sin(angle);
            const float wr = cs.x;
            const float wi = cs.y;
            for (std::size_t base = 0U; base < n; base += len) {
                const std::size_t u_idx = base + k;
                const std::size_t v_idx = base + k + half;
                const float tr = wr * re[v_idx] - wi * im[v_idx];
                const float ti = wr * im[v_idx] + wi * re[v_idx];
                const float ur = re[u_idx];
                const float ui = im[u_idx];
                re[u_idx] = ur + tr;
                im[u_idx] = ui + ti;
                re[v_idx] = ur - tr;
                im[v_idx] = ui - ti;
            }
        }
    }

    if (inverse) {
        const float inv_n = 1.0F / static_cast<float>(n);
        for (std::size_t i = 0U; i < n; ++i) {
            re[i] *= inv_n;
            im[i] *= inv_n;
        }
    }
}

[[nodiscard]] float compute_voice_audibility(const VoiceDescriptor& voice) noexcept {
    const float gain = clamp_f(voice.linear_gain, 0.0F, 16.0F);
    const float max_d = std::max(0.01F, finite_or(voice.max_distance, 100.0F));
    const float dist = std::max(0.0F, finite_or(voice.distance, max_d));
    const float dist_weight = clamp_f(1.0F - (dist / (max_d * 1.25F)), 0.05F, 1.0F);
    const float prio_weight = static_cast<float>(voice.priority) / 255.0F;
    return (prio_weight * 2.0F) + (gain * dist_weight);
}

}

HrtfParameters compute_hrtf_parameters(const ListenerPose& listener, const Vec3& source_position,
                                       const HrtfConfig& config) noexcept {
    HrtfParameters out;

    const Vec3 fwd = normalize_safe(listener.forward, {0.0F, 0.0F, -1.0F});
    const Vec3 up_hint = normalize_safe(listener.up, {0.0F, 1.0F, 0.0F});
    Vec3 right = cross_vec(fwd, up_hint);
    if (dot_vec(right, right) <= kEpsilon * kEpsilon) {
        const Vec3 alt_up =
            std::fabs(fwd.y) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{0.0F, 0.0F, 1.0F};
        right = cross_vec(fwd, alt_up);
    }
    right = normalize_safe(right, {1.0F, 0.0F, 0.0F});
    const Vec3 up = normalize_safe(cross_vec(right, fwd), {0.0F, 1.0F, 0.0F});

    const Vec3 delta{source_position.x - listener.position.x,
                     source_position.y - listener.position.y,
                     source_position.z - listener.position.z};
    const float dist =
        std::sqrt(static_cast<float>(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z));

    const float min_d = std::max(0.01F, finite_or(config.min_distance, 0.5F));
    const float max_d = std::max(min_d + 0.01F, finite_or(config.max_distance, 100.0F));
    const float rolloff = clamp_f(config.rolloff_factor, 0.0F, 8.0F);

    if (std::isinf(dist)) {
        out.distance_attenuation = 0.0F;
        out.left_gain = 0.0F;
        out.right_gain = 0.0F;
        return out;
    }

    const float clamped_d = clamp_f(dist, min_d, max_d);
    out.distance_attenuation = clamp_f(min_d / (min_d + rolloff * (clamped_d - min_d)), 0.0F, 1.0F);

    if (!std::isfinite(dist) || dist <= kEpsilon) {
        out.left_gain = out.distance_attenuation;
        out.right_gain = out.distance_attenuation;
        return out;
    }

    const Vec3 dir{delta.x / dist, delta.y / dist, delta.z / dist};
    const float local_x = clamp_f(dot_vec(dir, right), -1.0F, 1.0F);
    const float local_y = clamp_f(dot_vec(dir, up), -1.0F, 1.0F);
    const float local_z = clamp_f(dot_vec(dir, fwd), -1.0F, 1.0F);

    out.azimuth_rad = slash::atan2(local_x, local_z);
    const float horiz = std::sqrt(local_x * local_x + local_z * local_z);
    out.elevation_rad = slash::atan2(local_y, horiz);

    const float abs_lat = clamp_f(std::fabs(local_x), 0.0F, 1.0F);
    const float theta = slash::atan2(abs_lat, std::sqrt(std::max(0.0F, 1.0F - abs_lat * abs_lat)));
    const float head_r = clamp_f(config.head_radius_m, 0.03F, 0.25F);
    const float c = clamp_f(config.speed_of_sound_mps, 100.0F, 1500.0F);
    const float sr = config.sample_rate > 0U ? static_cast<float>(config.sample_rate) : 48000.0F;
    const float itd_sec = (head_r / c) * (theta + abs_lat);
    const float itd_samples = itd_sec * sr;

    const float pan_angle = (local_x + 1.0F) * (kPi * 0.25F);
    const Vec2f pan_cs = slash::cos_sin(pan_angle);
    const float base_l = clamp_f(pan_cs.x, 0.0F, 1.0F);
    const float base_r = clamp_f(pan_cs.y, 0.0F, 1.0F);

    const float rear_atten = local_z < 0.0F ? (1.0F + 0.15F * local_z) : 1.0F;
    const float elev_db = 3.0F * (out.elevation_rad / kHalfPi);
    out.elevation_shelf_gain = db_to_linear(elev_db);

    const float ild_shadow_db = -9.0F * abs_lat;
    const float shadow_gain = db_to_linear(ild_shadow_db);
    const float near_gain = db_to_linear(1.5F * abs_lat);

    if (local_x >= 0.0F) {
        out.left_delay_samples = itd_samples;
        out.right_delay_samples = 0.0F;
        out.left_gain =
            clamp_f(base_l * shadow_gain * rear_atten * out.distance_attenuation, 0.0F, 2.0F);
        out.right_gain =
            clamp_f(base_r * near_gain * rear_atten * out.distance_attenuation, 0.0F, 2.0F);
        out.left_lpf_hz = 20000.0F - 14000.0F * abs_lat;
        out.right_lpf_hz = 20000.0F;
    } else {
        out.left_delay_samples = 0.0F;
        out.right_delay_samples = itd_samples;
        out.left_gain =
            clamp_f(base_l * near_gain * rear_atten * out.distance_attenuation, 0.0F, 2.0F);
        out.right_gain =
            clamp_f(base_r * shadow_gain * rear_atten * out.distance_attenuation, 0.0F, 2.0F);
        out.left_lpf_hz = 20000.0F;
        out.right_lpf_hz = 20000.0F - 14000.0F * abs_lat;
    }

    if (local_z < 0.0F) {
        const float rear_cut = 1.0F + 0.35F * local_z;
        out.left_lpf_hz = std::max(1800.0F, out.left_lpf_hz * rear_cut);
        out.right_lpf_hz = std::max(1800.0F, out.right_lpf_hz * rear_cut);
    }

    return out;
}

HrtfSpatializer::HrtfSpatializer(const HrtfConfig& config) {
    set_config(config);
}

void HrtfSpatializer::set_config(const HrtfConfig& config) {
    config_ = config;
    const std::uint32_t sr = config_.sample_rate > 0U ? config_.sample_rate : 48000U;
    const auto max_itd =
        static_cast<std::size_t>(std::ceil((clamp_f(config_.head_radius_m, 0.03F, 0.25F) * 3.0F /
                                            clamp_f(config_.speed_of_sound_mps, 100.0F, 1500.0F)) *
                                           static_cast<float>(sr))) +
        16U;
    const std::size_t cap = std::bit_ceil(std::max<std::size_t>(max_itd, 64U));
    delay_line_.assign(cap, 0.0F);
    reset();
}

void HrtfSpatializer::reset() noexcept {
    std::fill(delay_line_.begin(), delay_line_.end(), 0.0F);
    write_cursor_ = 0U;
    left_lpf_state_ = 0.0F;
    right_lpf_state_ = 0.0F;
    prev_left_gain_ = 1.0F;
    prev_right_gain_ = 1.0F;
    primed_ = false;
}

void HrtfSpatializer::process_mono_to_stereo(const float* mono_in, float* stereo_interleaved_out,
                                             std::size_t frame_count, const ListenerPose& listener,
                                             const Vec3& source_position, float extra_gain,
                                             float extra_low_pass_hz) {
    if (mono_in == nullptr || stereo_interleaved_out == nullptr || frame_count == 0U ||
        delay_line_.empty()) {
        return;
    }

    const HrtfParameters p = compute_hrtf_parameters(listener, source_position, config_);
    const float g_extra = clamp_f(extra_gain, 0.0F, 4.0F);
    const float target_l = p.left_gain * g_extra * p.elevation_shelf_gain;
    const float target_r = p.right_gain * g_extra * p.elevation_shelf_gain;

    if (!primed_) {
        prev_left_gain_ = target_l;
        prev_right_gain_ = target_r;
        primed_ = true;
    }

    const std::size_t mask = delay_line_.size() - 1U;
    const auto max_delay = static_cast<float>(delay_line_.size() - 2U);
    const float delay_l = clamp_f(p.left_delay_samples, 0.0F, max_delay);
    const float delay_r = clamp_f(p.right_delay_samples, 0.0F, max_delay);

    const float lpf_l =
        one_pole_alpha(std::min(p.left_lpf_hz, extra_low_pass_hz), config_.sample_rate);
    const float lpf_r =
        one_pole_alpha(std::min(p.right_lpf_hz, extra_low_pass_hz), config_.sample_rate);

    const float inv_n = 1.0F / static_cast<float>(frame_count);
    const float step_l = (target_l - prev_left_gain_) * inv_n;
    const float step_r = (target_r - prev_right_gain_) * inv_n;

    auto read_delayed = [&](float delay_samples) noexcept -> float {
        const auto d_floor = static_cast<std::size_t>(delay_samples);
        const float frac = delay_samples - static_cast<float>(d_floor);
        const std::size_t i0 = (write_cursor_ - d_floor) & mask;
        const std::size_t i1 = (i0 - 1U) & mask;
        return delay_line_[i0] + frac * (delay_line_[i1] - delay_line_[i0]);
    };

    float cur_l = prev_left_gain_;
    float cur_r = prev_right_gain_;
    for (std::size_t i = 0U; i < frame_count; ++i) {
        const float sample = std::isfinite(mono_in[i]) ? mono_in[i] : 0.0F;
        delay_line_[write_cursor_] = sample;

        const float raw_l = read_delayed(delay_l);
        const float raw_r = read_delayed(delay_r);

        left_lpf_state_ += lpf_l * (raw_l - left_lpf_state_);
        right_lpf_state_ += lpf_r * (raw_r - right_lpf_state_);

        cur_l += step_l;
        cur_r += step_r;

        stereo_interleaved_out[2U * i] = left_lpf_state_ * cur_l;
        stereo_interleaved_out[2U * i + 1U] = right_lpf_state_ * cur_r;

        write_cursor_ = (write_cursor_ + 1U) & mask;
    }

    prev_left_gain_ = target_l;
    prev_right_gain_ = target_r;
}

void AcousticScene::clear() noexcept {
    occluders_.clear();
    portals_.clear();
}

void AcousticScene::upsert_occluder(const AcousticOccluder& occluder) {
    for (AcousticOccluder& existing : occluders_) {
        if (existing.id == occluder.id) {
            existing = occluder;
            return;
        }
    }
    occluders_.push_back(occluder);
}

bool AcousticScene::remove_occluder(std::uint32_t id) {
    const auto it = std::find_if(occluders_.begin(), occluders_.end(),
                                 [id](const AcousticOccluder& o) { return o.id == id; });
    if (it == occluders_.end()) {
        return false;
    }
    occluders_.erase(it);
    return true;
}

void AcousticScene::upsert_portal(const AcousticPortal& portal) {
    for (AcousticPortal& existing : portals_) {
        if (existing.id == portal.id) {
            existing = portal;
            return;
        }
    }
    portals_.push_back(portal);
}

bool AcousticScene::remove_portal(std::uint32_t id) {
    const auto it = std::find_if(portals_.begin(), portals_.end(),
                                 [id](const AcousticPortal& p) { return p.id == id; });
    if (it == portals_.end()) {
        return false;
    }
    portals_.erase(it);
    return true;
}

bool AcousticScene::set_portal_openness(std::uint32_t id, float openness) {
    for (AcousticPortal& existing : portals_) {
        if (existing.id == id) {
            existing.openness = clamp_f(openness, 0.0F, 1.0F);
            return true;
        }
    }
    return false;
}

AcousticOcclusionResult AcousticScene::query(const Vec3& listener_position,
                                             const Vec3& source_position) const noexcept {
    AcousticOcclusionResult res;
    res.effective_source_position = source_position;

    float direct_gain = 1.0F;
    float direct_lpf = 20000.0F;
    std::uint32_t hits = 0U;

    for (const AcousticOccluder& occ : occluders_) {
        if (!occ.active) {
            continue;
        }
        float t_hit = 0.0F;
        if (segment_intersects_aabb(listener_position, source_position, occ.min_bounds,
                                    occ.max_bounds, t_hit)) {
            ++hits;
            direct_gain *= clamp_f(occ.material.transmission_gain, 0.0F, 1.0F);
            direct_lpf = std::min(direct_lpf, clamp_f(occ.material.low_pass_hz, 80.0F, 20000.0F));
        }
    }

    res.hit_count = hits;
    res.direct_gain = direct_gain;
    res.low_pass_hz = direct_lpf;
    res.occlusion = clamp_f(1.0F - direct_gain, 0.0F, 1.0F);

    if (hits == 0U || portals_.empty()) {
        return res;
    }

    const float straight_dist =
        std::max(0.01F, finite_or(distance_vec(listener_position, source_position), 0.01F));
    float best_portal_gain = direct_gain;
    float best_portal_lpf = direct_lpf;
    std::uint32_t best_portal_id = 0U;
    bool found_portal = false;
    Vec3 best_portal_pos = source_position;

    for (const AcousticPortal& portal : portals_) {
        if (!is_finite_vec(portal.center)) {
            continue;
        }
        const float openness = clamp_f(portal.openness, 0.0F, 1.0F);
        if (openness <= kEpsilon) {
            continue;
        }
        bool leg1_blocked = false;
        bool leg2_blocked = false;
        for (const AcousticOccluder& occ : occluders_) {
            if (!occ.active) {
                continue;
            }
            float t_hit = 0.0F;
            if (!leg1_blocked && segment_intersects_aabb(listener_position, portal.center,
                                                         occ.min_bounds, occ.max_bounds, t_hit)) {
                leg1_blocked = true;
            }
            if (!leg2_blocked && segment_intersects_aabb(portal.center, source_position,
                                                         occ.min_bounds, occ.max_bounds, t_hit)) {
                leg2_blocked = true;
            }
            if (leg1_blocked && leg2_blocked) {
                break;
            }
        }
        if (leg1_blocked || leg2_blocked) {
            continue;
        }
        const float d1 = distance_vec(listener_position, portal.center);
        const float d2 = distance_vec(portal.center, source_position);
        const float portal_dist = std::max(straight_dist, finite_or(d1 + d2, straight_dist));
        const float detour_ratio = straight_dist / portal_dist;
        const float portal_gain = clamp_f(openness * detour_ratio, 0.0F, 1.0F);
        if (portal_gain > best_portal_gain) {
            best_portal_gain = portal_gain;
            best_portal_lpf = 2500.0F + 17500.0F * openness * detour_ratio;
            best_portal_id = portal.id;
            found_portal = true;
            best_portal_pos = portal.center;
        }
    }

    if (found_portal) {
        res.via_portal_id = best_portal_id;
        res.direct_gain = best_portal_gain;
        res.low_pass_hz = best_portal_lpf;
        res.effective_source_position = best_portal_pos;
        res.obstruction = clamp_f(1.0F - best_portal_gain, 0.0F, 1.0F);
        res.occlusion = 0.0F;
    }

    return res;
}

Result<void> PartitionedConvolver::load_impulse_response(const std::vector<float>& impulse_response,
                                                         std::size_t block_size) {
    if (impulse_response.empty()) {
        return make_error(ErrorCode::InvalidArgument, "impulse response must not be empty");
    }
    if (block_size < 16U || block_size > 16384U || (block_size & (block_size - 1U)) != 0U) {
        return make_error(ErrorCode::InvalidArgument,
                          "block_size must be a power of two in [16, 16384]");
    }

    block_size_ = block_size;
    fft_size_ = block_size * 2U;
    impulse_length_ = impulse_response.size();
    const std::size_t part_count = (impulse_length_ + block_size_ - 1U) / block_size_;

    partitions_re_.assign(part_count, std::vector<float>(fft_size_, 0.0F));
    partitions_im_.assign(part_count, std::vector<float>(fft_size_, 0.0F));
    fdl_re_.assign(part_count, std::vector<float>(fft_size_, 0.0F));
    fdl_im_.assign(part_count, std::vector<float>(fft_size_, 0.0F));

    for (std::size_t p = 0U; p < part_count; ++p) {
        const std::size_t offset = p * block_size_;
        const std::size_t count = std::min(block_size_, impulse_length_ - offset);
        for (std::size_t i = 0U; i < count; ++i) {
            const float s = impulse_response[offset + i];
            partitions_re_[p][i] = std::isfinite(s) ? s : 0.0F;
        }
        radix2_fft(partitions_re_[p], partitions_im_[p], false);
    }

    input_accum_.assign(block_size_, 0.0F);
    output_queue_.assign(block_size_, 0.0F);
    overlap_.assign(block_size_, 0.0F);
    accum_re_.assign(fft_size_, 0.0F);
    accum_im_.assign(fft_size_, 0.0F);
    reset();
    return {};
}

void PartitionedConvolver::reset() noexcept {
    fdl_cursor_ = 0U;
    input_fill_ = 0U;
    output_read_ = block_size_;
    for (auto& buf : fdl_re_) {
        std::fill(buf.begin(), buf.end(), 0.0F);
    }
    for (auto& buf : fdl_im_) {
        std::fill(buf.begin(), buf.end(), 0.0F);
    }
    std::fill(input_accum_.begin(), input_accum_.end(), 0.0F);
    std::fill(output_queue_.begin(), output_queue_.end(), 0.0F);
    std::fill(overlap_.begin(), overlap_.end(), 0.0F);
}

void PartitionedConvolver::process_block(const float* input_block, float* wet_out) {
    const std::size_t part_count = partitions_re_.size();
    if (part_count == 0U) {
        return;
    }
    std::vector<float>& slot_re = fdl_re_[fdl_cursor_];
    std::vector<float>& slot_im = fdl_im_[fdl_cursor_];
    std::fill(slot_re.begin(), slot_re.end(), 0.0F);
    std::fill(slot_im.begin(), slot_im.end(), 0.0F);
    for (std::size_t i = 0U; i < block_size_; ++i) {
        slot_re[i] = input_block[i];
    }
    radix2_fft(slot_re, slot_im, false);

    std::fill(accum_re_.begin(), accum_re_.end(), 0.0F);
    std::fill(accum_im_.begin(), accum_im_.end(), 0.0F);

    for (std::size_t p = 0U; p < part_count; ++p) {
        const std::size_t hist_idx = (fdl_cursor_ + part_count - p) % part_count;
        const std::vector<float>& x_re = fdl_re_[hist_idx];
        const std::vector<float>& x_im = fdl_im_[hist_idx];
        const std::vector<float>& h_re = partitions_re_[p];
        const std::vector<float>& h_im = partitions_im_[p];
        for (std::size_t k = 0U; k < fft_size_; ++k) {
            accum_re_[k] += x_re[k] * h_re[k] - x_im[k] * h_im[k];
            accum_im_[k] += x_re[k] * h_im[k] + x_im[k] * h_re[k];
        }
    }

    radix2_fft(accum_re_, accum_im_, true);
    for (std::size_t i = 0U; i < block_size_; ++i) {
        wet_out[i] = accum_re_[i] + overlap_[i];
        overlap_[i] = accum_re_[block_size_ + i];
    }

    fdl_cursor_ = (fdl_cursor_ + 1U) % part_count;
}

void PartitionedConvolver::process(const float* input, float* output, std::size_t sample_count,
                                   float wet, float dry) {
    if (input == nullptr || output == nullptr || sample_count == 0U) {
        return;
    }
    const float safe_wet = finite_or(wet, 0.0F);
    const float safe_dry = finite_or(dry, 0.0F);
    if (!loaded()) {
        for (std::size_t i = 0U; i < sample_count; ++i) {
            const float dry_sample = std::isfinite(input[i]) ? input[i] : 0.0F;
            output[i] = dry_sample * safe_dry;
        }
        return;
    }

    for (std::size_t i = 0U; i < sample_count; ++i) {
        const float dry_sample = std::isfinite(input[i]) ? input[i] : 0.0F;
        input_accum_[input_fill_++] = dry_sample;
        if (input_fill_ == block_size_) {
            process_block(input_accum_.data(), output_queue_.data());
            input_fill_ = 0U;
            output_read_ = 0U;
        }
        const float wet_sample = output_read_ < block_size_ ? output_queue_[output_read_++] : 0.0F;
        output[i] = wet_sample * safe_wet + dry_sample * safe_dry;
    }
}

VoicePriorityPool::VoicePriorityPool(std::size_t max_active_voices) noexcept
    : max_active_voices_(max_active_voices) {}

void VoicePriorityPool::set_max_active_voices(std::size_t max_active_voices) noexcept {
    max_active_voices_ = max_active_voices;
}

void VoicePriorityPool::clear() noexcept {
    voices_.clear();
}

bool VoicePriorityPool::add_voice(const VoiceDescriptor& voice) {
    if (voice.id == 0U) {
        return false;
    }
    for (const VoiceDescriptor& existing : voices_) {
        if (existing.id == voice.id) {
            return false;
        }
    }
    VoiceDescriptor copy = voice;
    copy.audibility_score = compute_voice_audibility(copy);
    voices_.push_back(copy);
    return true;
}

bool VoicePriorityPool::update_voice_metrics(std::uint32_t id, float linear_gain, float distance,
                                             std::uint8_t priority) {
    for (VoiceDescriptor& v : voices_) {
        if (v.id == id) {
            v.linear_gain = linear_gain;
            v.distance = distance;
            v.priority = priority;
            v.audibility_score = compute_voice_audibility(v);
            return true;
        }
    }
    return false;
}

bool VoicePriorityPool::remove_voice(std::uint32_t id) {
    const auto it = std::find_if(voices_.begin(), voices_.end(),
                                 [id](const VoiceDescriptor& v) { return v.id == id; });
    if (it == voices_.end()) {
        return false;
    }
    voices_.erase(it);
    return true;
}

const VoiceDescriptor* VoicePriorityPool::find_voice(std::uint32_t id) const noexcept {
    for (const VoiceDescriptor& v : voices_) {
        if (v.id == id) {
            return &v;
        }
    }
    return nullptr;
}

VoicePoolStats VoicePriorityPool::update(float dt_seconds) {
    const float dt = (std::isfinite(dt_seconds) && dt_seconds > 0.0F) ? dt_seconds : 0.0F;
    VoicePoolStats stats;

    for (VoiceDescriptor& v : voices_) {
        if (v.state != VoiceState::Stolen && dt > 0.0F) {
            if (!std::isfinite(v.playback_time_sec) || v.playback_time_sec < 0.0F) {
                v.playback_time_sec = 0.0F;
            }
            v.playback_time_sec += dt;
            if (std::isfinite(v.duration_sec) && v.duration_sec > 0.0F) {
                if (v.looping) {
                    v.playback_time_sec = std::isfinite(v.playback_time_sec)
                                              ? std::fmod(v.playback_time_sec, v.duration_sec)
                                              : 0.0F;
                } else if (v.playback_time_sec >= v.duration_sec) {
                    v.playback_time_sec = v.duration_sec;
                    v.state = VoiceState::Stolen;
                }
            }
        }
        v.audibility_score = compute_voice_audibility(v);
    }

    std::vector<std::size_t> live_indices;
    live_indices.reserve(voices_.size());
    for (std::size_t i = 0U; i < voices_.size(); ++i) {
        if (voices_[i].state != VoiceState::Stolen) {
            live_indices.push_back(i);
        } else {
            ++stats.stolen_count;
        }
    }

    std::stable_sort(live_indices.begin(), live_indices.end(),
                     [this](std::size_t a, std::size_t b) {
                         const VoiceDescriptor& va = voices_[a];
                         const VoiceDescriptor& vb = voices_[b];
                         if (va.audibility_score != vb.audibility_score) {
                             return va.audibility_score > vb.audibility_score;
                         }
                         return va.id < vb.id;
                     });

    for (std::size_t rank = 0U; rank < live_indices.size(); ++rank) {
        VoiceDescriptor& v = voices_[live_indices[rank]];
        const VoiceState prev = v.state;
        if (rank < max_active_voices_) {
            v.state = VoiceState::Active;
            if (prev == VoiceState::Virtual) {
                ++stats.promoted_count;
            }
            ++stats.active_count;
        } else if (v.steal_policy == VoiceStealPolicy::Virtualize) {
            v.state = VoiceState::Virtual;
            if (prev == VoiceState::Active) {
                ++stats.demoted_count;
            }
            ++stats.virtual_count;
        } else {
            v.state = VoiceState::Stolen;
            if (prev == VoiceState::Active) {
                ++stats.demoted_count;
            }
            ++stats.stolen_count;
        }
    }

    return stats;
}

void RtpcSystem::define_parameter(std::string name, float default_value, float min_value,
                                  float max_value, float slew_rate_per_sec) {
    const float safe_min = finite_or(min_value, 0.0F);
    const float safe_max = finite_or(max_value, 1.0F);
    const float lo = std::min(safe_min, safe_max);
    const float hi = std::max(safe_min, safe_max);
    const float val = clamp_f(default_value, lo, hi);
    const float safe_slew = std::max(0.0F, finite_or(slew_rate_per_sec, 0.0F));
    params_[std::move(name)] = ParamState{
        .current = val,
        .target = val,
        .min_value = lo,
        .max_value = hi,
        .slew_rate = safe_slew,
    };
}

bool RtpcSystem::set_target(std::string_view name, float value) {
    const auto it = params_.find(name);
    if (it == params_.end()) {
        return false;
    }
    it->second.target = clamp_f(value, it->second.min_value, it->second.max_value);
    if (it->second.slew_rate <= 0.0F) {
        it->second.current = it->second.target;
    }
    return true;
}

bool RtpcSystem::set_immediate(std::string_view name, float value) {
    const auto it = params_.find(name);
    if (it == params_.end()) {
        return false;
    }
    const float clamped = clamp_f(value, it->second.min_value, it->second.max_value);
    it->second.current = clamped;
    it->second.target = clamped;
    return true;
}

float RtpcSystem::current_value(std::string_view name, float fallback) const noexcept {
    const auto it = params_.find(name);
    return it != params_.end() ? it->second.current : fallback;
}

float RtpcSystem::target_value(std::string_view name, float fallback) const noexcept {
    const auto it = params_.find(name);
    return it != params_.end() ? it->second.target : fallback;
}

void RtpcSystem::step(float dt_seconds) noexcept {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return;
    }
    for (auto& [key, state] : params_) {
        (void)key;
        if (state.slew_rate <= 0.0F) {
            state.current = state.target;
            continue;
        }
        const float max_delta = state.slew_rate * dt_seconds;
        const float diff = state.target - state.current;
        if (std::fabs(diff) <= max_delta) {
            state.current = state.target;
        } else {
            state.current += diff > 0.0F ? max_delta : -max_delta;
        }
    }
}

void RtpcSystem::add_binding(RtpcBinding binding) {
    std::erase_if(binding.points, [](const RtpcCurvePoint& p) {
        return !std::isfinite(p.input) || !std::isfinite(p.output);
    });
    std::sort(binding.points.begin(), binding.points.end(),
              [](const RtpcCurvePoint& a, const RtpcCurvePoint& b) { return a.input < b.input; });
    bindings_.push_back(std::move(binding));
}

float RtpcSystem::evaluate_curve(const std::vector<RtpcCurvePoint>& points,
                                 float input) const noexcept {
    if (points.empty()) {
        return 0.0F;
    }
    const float safe_in = finite_or(input, points.front().input);
    if (points.size() == 1U || safe_in <= points.front().input) {
        return points.front().output;
    }
    if (safe_in >= points.back().input) {
        return points.back().output;
    }
    for (std::size_t i = 1U; i < points.size(); ++i) {
        if (safe_in <= points[i].input) {
            const double span =
                static_cast<double>(points[i].input) - static_cast<double>(points[i - 1U].input);
            if (!std::isfinite(span) || span <= static_cast<double>(kEpsilon)) {
                return points[i].output;
            }
            const double t =
                (static_cast<double>(safe_in) - static_cast<double>(points[i - 1U].input)) / span;
            const double out = static_cast<double>(points[i - 1U].output) +
                               t * (static_cast<double>(points[i].output) -
                                    static_cast<double>(points[i - 1U].output));
            return static_cast<float>(out);
        }
    }
    return points.back().output;
}

float RtpcSystem::evaluate_property(std::string_view target_property,
                                    float fallback) const noexcept {
    for (const RtpcBinding& binding : bindings_) {
        if (binding.target_property == target_property) {
            const auto it = params_.find(binding.parameter_name);
            if (it == params_.end()) {
                return fallback;
            }
            return evaluate_curve(binding.points, it->second.current);
        }
    }
    return fallback;
}

}
