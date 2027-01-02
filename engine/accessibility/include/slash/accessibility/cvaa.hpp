#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::accessibility {

enum class CaptionPosition : std::uint8_t { Bottom, Top };

enum class CaptionPriority : std::uint8_t { Ambient, Dialogue, Critical };

struct CaptionStyle {
    float font_scale = 1.0F;
    float background_opacity = 0.75F;
    std::array<std::uint8_t, 4> text_rgba{255U, 255U, 255U, 255U};
    std::array<std::uint8_t, 4> background_rgba{0U, 0U, 0U, 192U};
    bool speaker_labels = true;
    bool directional_indicators = true;
    CaptionPosition position = CaptionPosition::Bottom;
    std::size_t max_visible_lines = 3U;
};

struct CaptionEntry {
    std::uint64_t id = 0U;
    std::string speaker;
    std::string text;
    CaptionPriority priority = CaptionPriority::Dialogue;
    float duration_sec = 4.0F;
    float elapsed_sec = 0.0F;
    float direction_azimuth_rad = 0.0F;
    bool has_direction = false;
};

class ClosedCaptionQueue {
public:
    void set_style(const CaptionStyle& style) noexcept;
    [[nodiscard]] const CaptionStyle& style() const noexcept { return style_; }

    std::uint64_t push(std::string speaker, std::string text, float duration_sec,
                       CaptionPriority priority = CaptionPriority::Dialogue,
                       std::optional<float> direction_azimuth_rad = std::nullopt);
    void step(float dt_seconds);
    void clear() noexcept;

    [[nodiscard]] std::vector<CaptionEntry> visible_entries() const;
    [[nodiscard]] std::string format_entry(const CaptionEntry& entry) const;
    [[nodiscard]] std::size_t active_count() const noexcept { return entries_.size(); }

private:
    CaptionStyle style_;
    std::uint64_t next_id_ = 1U;
    std::vector<CaptionEntry> entries_;
};

enum class ColorblindMode : std::uint8_t { None, Protanopia, Deuteranopia, Tritanopia };

struct ColorFilterSettings {
    ColorblindMode mode = ColorblindMode::None;
    float strength = 1.0F;
    bool high_contrast = false;
    float contrast_boost = 1.25F;
};

[[nodiscard]] Vec3 apply_daltonization(Vec3 linear_rgb,
                                       const ColorFilterSettings& settings) noexcept;

void apply_daltonization_rgba8(std::uint8_t* rgba, std::size_t pixel_count,
                               const ColorFilterSettings& settings) noexcept;

enum class TtsPriority : std::uint8_t { Low, Normal, Interrupt };

struct TtsUtterance {
    std::uint64_t id = 0U;
    std::string text;
    std::string locale;
    float rate = 1.0F;
    TtsPriority priority = TtsPriority::Normal;
};

class TtsNarrationQueue {
public:
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }
    void set_speech_rate(float rate) noexcept;
    [[nodiscard]] float speech_rate() const noexcept { return rate_; }

    std::uint64_t enqueue(std::string text, std::string locale = "en-US",
                          TtsPriority priority = TtsPriority::Normal);
    [[nodiscard]] std::optional<TtsUtterance> pop_next();
    void clear() noexcept;
    [[nodiscard]] std::size_t pending_count() const noexcept { return queue_.size(); }

private:
    bool enabled_ = false;
    float rate_ = 1.0F;
    std::uint64_t next_id_ = 1U;
    std::deque<TtsUtterance> queue_;
};

enum class HoldBehavior : std::uint8_t { Hold, Toggle };

struct MotorAssistProfile {
    HoldBehavior hold_behavior = HoldBehavior::Hold;
    float aim_assist_strength = 0.0F;
    float input_debounce_sec = 0.0F;
    float game_speed_scale = 1.0F;
    bool one_handed_mode = false;
    bool auto_sprint = false;
};

struct CognitiveAssistProfile {
    bool reduce_motion = false;
    bool disable_screen_shake = false;
    bool simplified_hud = false;
    bool objective_reminders = false;
    float reminder_interval_sec = 30.0F;
};

struct CvaaAccessibilityProfile {
    CaptionStyle captions;
    ColorFilterSettings color_filter;
    bool tts_narration = false;
    float tts_rate = 1.0F;
    MotorAssistProfile motor;
    CognitiveAssistProfile cognitive;
};

class HoldToToggleAdapter {
public:
    explicit HoldToToggleAdapter(HoldBehavior behavior = HoldBehavior::Hold) noexcept;
    void set_behavior(HoldBehavior behavior) noexcept;
    [[nodiscard]] bool update(bool raw_pressed, float dt_seconds,
                              float debounce_sec = 0.0F) noexcept;
    void reset() noexcept;
    [[nodiscard]] bool active() const noexcept { return latched_; }

private:
    HoldBehavior behavior_ = HoldBehavior::Hold;
    bool prev_raw_ = false;
    bool latched_ = false;
    float debounce_remaining_ = 0.0F;
};

[[nodiscard]] CvaaAccessibilityProfile
sanitize_profile(const CvaaAccessibilityProfile& in) noexcept;

}
