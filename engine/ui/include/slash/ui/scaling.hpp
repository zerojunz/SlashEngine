#pragma once

#include "slash/core/math.hpp"

#include <cstdint>
#include <string_view>

namespace slash::ui {

enum class StretchMode : std::uint8_t { Disabled, CanvasItems, Viewport };

enum class StretchAspect : std::uint8_t { Ignore, Keep, KeepWidth, KeepHeight, Expand };

struct SafeAreaInsets {
    float top = 0.0F;
    float bottom = 0.0F;
    float left = 0.0F;
    float right = 0.0F;
    bool operator==(const SafeAreaInsets&) const = default;
};

struct CanvasScaling {
    Vec2 design_size{1280.0F, 720.0F};
    StretchMode mode = StretchMode::Disabled;
    StretchAspect aspect = StretchAspect::Keep;
    float dpi_scale = 1.0F;
    SafeAreaInsets safe_area;
    bool operator==(const CanvasScaling&) const = default;
};

struct ScaledViewport {
    Vec2 physical_size;
    Vec2 logical_size;
    Vec2 content_scale{1.0F, 1.0F};
    Vec2 offset;
    Vec4 safe_rect;
    bool operator==(const ScaledViewport&) const = default;
};

[[nodiscard]] StretchMode parse_stretch_mode(std::string_view name) noexcept;
[[nodiscard]] std::string_view stretch_mode_name(StretchMode mode) noexcept;
[[nodiscard]] StretchAspect parse_stretch_aspect(std::string_view name) noexcept;
[[nodiscard]] std::string_view stretch_aspect_name(StretchAspect aspect) noexcept;

[[nodiscard]] ScaledViewport compute_scaled_viewport(Vec2 physical_viewport,
                                                     const CanvasScaling& scaling) noexcept;

[[nodiscard]] Vec2 physical_to_logical(const ScaledViewport& viewport, Vec2 physical) noexcept;
[[nodiscard]] Vec2 logical_to_physical(const ScaledViewport& viewport, Vec2 logical) noexcept;

enum class UiEase : std::uint8_t {
    Linear,
    EaseInQuad,
    EaseOutQuad,
    EaseInOutQuad,
    EaseInCubic,
    EaseOutCubic,
    EaseInOutCubic,
    EaseOutBack,
    EaseOutExpo,
};

[[nodiscard]] float evaluate_ui_ease(UiEase ease, float t) noexcept;

struct UiTween {
    float from = 0.0F;
    float to = 0.0F;
    float current = 0.0F;
    float delay = 0.0F;
    float duration = 0.2F;
    float elapsed = 0.0F;
    UiEase ease = UiEase::EaseOutCubic;
    bool active = false;

    void start(float start_value, float target_value, float duration_sec,
               UiEase curve = UiEase::EaseOutCubic, float delay_sec = 0.0F) noexcept;
    void retarget(float target_value, float duration_sec,
                  UiEase curve = UiEase::EaseOutCubic) noexcept;
    bool advance(float dt) noexcept;
    [[nodiscard]] bool finished() const noexcept { return !active; }
};

enum class VisualState : std::uint8_t { Normal, Hover, Focused, Pressed, Disabled };

struct UiStateStyle {
    Vec4 bg_color{0.2F, 0.2F, 0.2F, 1.0F};
    Vec4 border_color{0.5F, 0.5F, 0.5F, 1.0F};
    Vec4 text_color{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2 offset{0.0F, 0.0F};
    float scale = 1.0F;
    float opacity = 1.0F;
    bool operator==(const UiStateStyle&) const = default;
};

struct UiStatePalette {
    UiStateStyle normal;
    UiStateStyle hover;
    UiStateStyle focused;
    UiStateStyle pressed;
    UiStateStyle disabled;
};

class UiStateTransition {
public:
    UiStateTransition() = default;
    explicit UiStateTransition(const UiStatePalette& palette, float duration_sec = 0.12F,
                               UiEase ease = UiEase::EaseOutCubic);

    void set_palette(const UiStatePalette& palette);
    void set_duration(float duration_sec) noexcept;
    void set_ease(UiEase ease) noexcept;

    void set_state(VisualState state, bool immediate = false);
    bool advance(float dt);

    [[nodiscard]] VisualState state() const noexcept { return state_; }
    [[nodiscard]] const UiStateStyle& current() const noexcept { return current_; }
    [[nodiscard]] bool animating() const noexcept { return progress_.active; }

private:
    [[nodiscard]] const UiStateStyle& style_for(VisualState state) const noexcept;
    void apply_state(VisualState state, bool immediate, bool force);

    UiStatePalette palette_;
    VisualState state_ = VisualState::Normal;
    UiStateStyle start_;
    UiStateStyle target_;
    UiStateStyle current_;
    UiTween progress_;
    float duration_ = 0.12F;
    UiEase ease_ = UiEase::EaseOutCubic;
};

}
