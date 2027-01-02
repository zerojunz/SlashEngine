#include "slash/accessibility/cvaa.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace slash::accessibility {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0F * kPi;
constexpr std::size_t kMaxQueueEntries = 64U;

[[nodiscard]] real_t clamp_r(real_t v, real_t lo, real_t hi, real_t nan_fallback) noexcept {
    if (std::isnan(v)) {
        return std::clamp(nan_fallback, lo, hi);
    }
    if (v <= lo) {
        return lo;
    }
    if (v >= hi) {
        return hi;
    }
    return v;
}

[[nodiscard]] float clamp_f(float v, float lo, float hi, float nan_fallback) noexcept {
    if (std::isnan(v)) {
        return std::clamp(nan_fallback, lo, hi);
    }
    if (v <= lo) {
        return lo;
    }
    if (v >= hi) {
        return hi;
    }
    return v;
}

[[nodiscard]] float srgb_to_linear(float s) noexcept {
    const float c = clamp_f(s, 0.0F, 1.0F, 0.0F);
    if (c <= 0.04045F) {
        return c / 12.92F;
    }
    return slash::exp(2.4F * slash::ln((c + 0.055F) / 1.055F));
}

[[nodiscard]] float linear_to_srgb(double l) noexcept {
    const float c = clamp_f(static_cast<float>(l), 0.0F, 1.0F, 0.0F);
    if (c <= 0.0031308F) {
        return c * 12.92F;
    }
    return clamp_f(1.055F * slash::exp((1.0F / 2.4F) * slash::ln(c)) - 0.055F, 0.0F, 1.0F, 0.0F);
}

[[nodiscard]] float wrap_angle_pi(float rad) noexcept {
    if (!std::isfinite(rad)) {
        return 0.0F;
    }
    return std::remainder(rad, kTwoPi);
}

[[nodiscard]] Vec3 mul_mat3(const float m[9], Vec3 v) noexcept {
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
}

}

void ClosedCaptionQueue::set_style(const CaptionStyle& style) noexcept {
    style_ = style;
    style_.font_scale = clamp_f(style_.font_scale, 0.5F, 3.0F, 1.0F);
    style_.background_opacity = clamp_f(style_.background_opacity, 0.0F, 1.0F, 0.75F);
    style_.max_visible_lines = std::clamp<std::size_t>(style_.max_visible_lines, 1U, 10U);
}

std::uint64_t ClosedCaptionQueue::push(std::string speaker, std::string text, float duration_sec,
                                       CaptionPriority priority,
                                       std::optional<float> direction_azimuth_rad) {
    if (text.empty()) {
        return 0U;
    }
    if (entries_.size() >= kMaxQueueEntries) {
        entries_.erase(entries_.begin());
    }
    const float dur = clamp_f(duration_sec, 0.25F, 60.0F, 4.0F);
    const bool valid_dir =
        direction_azimuth_rad.has_value() && std::isfinite(*direction_azimuth_rad);
    const std::uint64_t id = next_id_++;
    entries_.push_back(
        {.id = id,
         .speaker = std::move(speaker),
         .text = std::move(text),
         .priority = priority,
         .duration_sec = dur,
         .elapsed_sec = 0.0F,
         .direction_azimuth_rad = valid_dir ? wrap_angle_pi(*direction_azimuth_rad) : 0.0F,
         .has_direction = valid_dir});
    return id;
}

void ClosedCaptionQueue::step(float dt_seconds) {
    const float dt = (std::isfinite(dt_seconds) && dt_seconds > 0.0F) ? dt_seconds : 0.0F;
    for (CaptionEntry& e : entries_) {
        e.elapsed_sec += dt;
    }
    std::erase_if(entries_, [](const CaptionEntry& e) { return e.elapsed_sec >= e.duration_sec; });
}

void ClosedCaptionQueue::clear() noexcept {
    entries_.clear();
}

std::vector<CaptionEntry> ClosedCaptionQueue::visible_entries() const {
    std::vector<CaptionEntry> sorted = entries_;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const CaptionEntry& a, const CaptionEntry& b) {
                         if (a.priority != b.priority) {
                             return static_cast<int>(a.priority) > static_cast<int>(b.priority);
                         }
                         return a.id > b.id;
                     });
    if (sorted.size() > style_.max_visible_lines) {
        sorted.resize(style_.max_visible_lines);
    }
    return sorted;
}

std::string ClosedCaptionQueue::format_entry(const CaptionEntry& entry) const {
    std::string prefix;
    if (style_.directional_indicators && entry.has_direction &&
        std::isfinite(entry.direction_azimuth_rad)) {
        const float az = wrap_angle_pi(entry.direction_azimuth_rad);
        if (az < -kPi * 0.25F) {
            prefix += "[<] ";
        } else if (az > kPi * 0.25F) {
            prefix += "[>] ";
        } else {
            prefix += "[^] ";
        }
    }
    if (style_.speaker_labels && !entry.speaker.empty()) {
        prefix += entry.speaker + ": ";
    }
    return prefix + entry.text;
}

Vec3 apply_daltonization(Vec3 linear_rgb, const ColorFilterSettings& settings) noexcept {
    const real_t zero = 0.0F;
    const real_t one = 1.0F;
    const real_t half = 0.5F;
    Vec3 rgb{clamp_r(linear_rgb.x, zero, one, zero), clamp_r(linear_rgb.y, zero, one, zero),
             clamp_r(linear_rgb.z, zero, one, zero)};

    const real_t strength = clamp_f(settings.strength, 0.0F, 1.0F, 1.0F);
    if (settings.mode != ColorblindMode::None && strength > zero) {
        constexpr float kRgbToLms[9] = {17.8824F, 43.5161F,   4.11935F,  3.45565F, 27.1554F,
                                        3.86714F, 0.0299566F, 0.184309F, 1.46709F};
        // NOLINTBEGIN(modernize-use-std-numbers)
        constexpr float kLmsToRgb[9] = {0.0809444F,    -0.130504F,   0.116721F,
                                        -0.0102485F,   0.0540193F,   -0.113615F,
                                        -0.000365297F, -0.00412161F, 0.693511F};
        // NOLINTEND(modernize-use-std-numbers)
        constexpr float kProtan[9] = {0.0F, 2.02344F, -2.52581F, 0.0F, 1.0F,
                                      0.0F, 0.0F,     0.0F,      1.0F};
        constexpr float kDeutan[9] = {1.0F,     0.0F, 0.0F, 0.494207F, 0.0F,
                                      1.24827F, 0.0F, 0.0F, 1.0F};
        constexpr float kTritan[9] = {1.0F, 0.0F,       0.0F,      0.0F, 1.0F,
                                      0.0F, -0.395913F, 0.801109F, 0.0F};
        constexpr float kErrShift[9] = {0.0F, 0.0F, 0.0F, 0.7F, 1.0F, 0.0F, 0.7F, 0.0F, 1.0F};

        const Vec3 lms = mul_mat3(kRgbToLms, rgb);
        const float* sim_mat = kProtan;
        if (settings.mode == ColorblindMode::Deuteranopia) {
            sim_mat = kDeutan;
        } else if (settings.mode == ColorblindMode::Tritanopia) {
            sim_mat = kTritan;
        }
        const Vec3 raw_sim = mul_mat3(kLmsToRgb, mul_mat3(sim_mat, lms));
        const Vec3 sim_rgb{clamp_r(raw_sim.x, zero, one, zero), clamp_r(raw_sim.y, zero, one, zero),
                           clamp_r(raw_sim.z, zero, one, zero)};
        const Vec3 err{rgb.x - sim_rgb.x, rgb.y - sim_rgb.y, rgb.z - sim_rgb.z};
        const Vec3 corr = mul_mat3(kErrShift, err);
        const Vec3 daltonized{clamp_r(rgb.x + corr.x, zero, one, zero),
                              clamp_r(rgb.y + corr.y, zero, one, zero),
                              clamp_r(rgb.z + corr.z, zero, one, zero)};
        rgb = {rgb.x + (daltonized.x - rgb.x) * strength, rgb.y + (daltonized.y - rgb.y) * strength,
               rgb.z + (daltonized.z - rgb.z) * strength};
    }

    if (settings.high_contrast) {
        const real_t boost = clamp_f(settings.contrast_boost, 1.0F, 3.0F, 1.25F);
        rgb.x = clamp_r((rgb.x - half) * boost + half, zero, one, half);
        rgb.y = clamp_r((rgb.y - half) * boost + half, zero, one, half);
        rgb.z = clamp_r((rgb.z - half) * boost + half, zero, one, half);
    }
    return rgb;
}

void apply_daltonization_rgba8(std::uint8_t* rgba, std::size_t pixel_count,
                               const ColorFilterSettings& settings) noexcept {
    if (rgba == nullptr || pixel_count == 0U) {
        return;
    }
    for (std::size_t i = 0U; i < pixel_count; ++i) {
        const Vec3 in{srgb_to_linear(static_cast<float>(rgba[4U * i]) / 255.0F),
                      srgb_to_linear(static_cast<float>(rgba[4U * i + 1U]) / 255.0F),
                      srgb_to_linear(static_cast<float>(rgba[4U * i + 2U]) / 255.0F)};
        const Vec3 out = apply_daltonization(in, settings);
        rgba[4U * i] = static_cast<std::uint8_t>(
            std::lround(linear_to_srgb(static_cast<double>(out.x)) * 255.0F));
        rgba[4U * i + 1U] = static_cast<std::uint8_t>(
            std::lround(linear_to_srgb(static_cast<double>(out.y)) * 255.0F));
        rgba[4U * i + 2U] = static_cast<std::uint8_t>(
            std::lround(linear_to_srgb(static_cast<double>(out.z)) * 255.0F));
    }
}

void TtsNarrationQueue::set_speech_rate(float rate) noexcept {
    rate_ = clamp_f(rate, 0.5F, 2.5F, 1.0F);
}

std::uint64_t TtsNarrationQueue::enqueue(std::string text, std::string locale,
                                         TtsPriority priority) {
    if (!enabled_ || text.empty()) {
        return 0U;
    }
    const std::uint64_t id = next_id_++;
    TtsUtterance u{.id = id,
                   .text = std::move(text),
                   .locale = std::move(locale),
                   .rate = rate_,
                   .priority = priority};
    if (priority == TtsPriority::Interrupt) {
        queue_.clear();
        queue_.push_front(std::move(u));
    } else if (priority == TtsPriority::Normal) {
        if (queue_.size() >= kMaxQueueEntries) {
            queue_.pop_back();
        }
        const auto pos = std::find_if(queue_.begin(), queue_.end(), [](const TtsUtterance& cur) {
            return cur.priority == TtsPriority::Low;
        });
        queue_.insert(pos, std::move(u));
    } else {
        if (queue_.size() < kMaxQueueEntries) {
            queue_.push_back(std::move(u));
        }
    }
    return id;
}

std::optional<TtsUtterance> TtsNarrationQueue::pop_next() {
    if (queue_.empty()) {
        return std::nullopt;
    }
    TtsUtterance next = std::move(queue_.front());
    queue_.pop_front();
    return next;
}

void TtsNarrationQueue::clear() noexcept {
    queue_.clear();
}

HoldToToggleAdapter::HoldToToggleAdapter(HoldBehavior behavior) noexcept : behavior_(behavior) {}

void HoldToToggleAdapter::set_behavior(HoldBehavior behavior) noexcept {
    behavior_ = behavior;
    reset();
}

bool HoldToToggleAdapter::update(bool raw_pressed, float dt_seconds, float debounce_sec) noexcept {
    const float dt = (std::isfinite(dt_seconds) && dt_seconds > 0.0F) ? dt_seconds : 0.0F;
    if (debounce_remaining_ > 0.0F) {
        debounce_remaining_ = std::max(0.0F, debounce_remaining_ - dt);
    }
    if (behavior_ == HoldBehavior::Hold) {
        latched_ = raw_pressed;
        prev_raw_ = raw_pressed;
        return latched_;
    }
    if (raw_pressed && !prev_raw_ && debounce_remaining_ <= 0.0F) {
        latched_ = !latched_;
        debounce_remaining_ = clamp_f(debounce_sec, 0.0F, 1.0F, 0.0F);
    }
    prev_raw_ = raw_pressed;
    return latched_;
}

void HoldToToggleAdapter::reset() noexcept {
    prev_raw_ = false;
    latched_ = false;
    debounce_remaining_ = 0.0F;
}

CvaaAccessibilityProfile sanitize_profile(const CvaaAccessibilityProfile& in) noexcept {
    CvaaAccessibilityProfile out = in;
    out.captions.font_scale = clamp_f(out.captions.font_scale, 0.5F, 3.0F, 1.0F);
    out.captions.background_opacity = clamp_f(out.captions.background_opacity, 0.0F, 1.0F, 0.75F);
    out.captions.max_visible_lines =
        std::clamp<std::size_t>(out.captions.max_visible_lines, 1U, 10U);
    out.color_filter.strength = clamp_f(out.color_filter.strength, 0.0F, 1.0F, 1.0F);
    out.color_filter.contrast_boost = clamp_f(out.color_filter.contrast_boost, 1.0F, 3.0F, 1.25F);
    out.tts_rate = clamp_f(out.tts_rate, 0.5F, 2.5F, 1.0F);
    out.motor.aim_assist_strength = clamp_f(out.motor.aim_assist_strength, 0.0F, 1.0F, 0.0F);
    out.motor.input_debounce_sec = clamp_f(out.motor.input_debounce_sec, 0.0F, 1.0F, 0.0F);
    out.motor.game_speed_scale = clamp_f(out.motor.game_speed_scale, 0.25F, 1.0F, 1.0F);
    out.cognitive.reminder_interval_sec =
        clamp_f(out.cognitive.reminder_interval_sec, 5.0F, 300.0F, 30.0F);
    return out;
}

}
