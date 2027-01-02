#include "slash/ui/scaling.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace slash::ui {
namespace {

constexpr float kMinViewportAxis = 1.0F;
constexpr float kMinScale = 1.0e-4F;

float sanitize_positive(float value, float fallback) noexcept {
    if (!std::isfinite(value) || value <= 0.0F) {
        return fallback;
    }
    return value;
}

float sanitize_inset(float value) noexcept {
    if (!std::isfinite(value) || value < 0.0F) {
        return 0.0F;
    }
    return value;
}

float lerp_float(float a, float b, float t) noexcept {
    return a + ((b - a) * t);
}

Vec2 lerp_vec2(Vec2 a, Vec2 b, float t) noexcept {
    return {lerp_float(a.x, b.x, t), lerp_float(a.y, b.y, t)};
}

Vec4 lerp_vec4(Vec4 a, Vec4 b, float t) noexcept {
    return {lerp_float(a.x, b.x, t), lerp_float(a.y, b.y, t), lerp_float(a.z, b.z, t),
            lerp_float(a.w, b.w, t)};
}

}

StretchMode parse_stretch_mode(std::string_view name) noexcept {
    if (name == "canvas_items" || name == "CanvasItems") {
        return StretchMode::CanvasItems;
    }
    if (name == "viewport" || name == "Viewport") {
        return StretchMode::Viewport;
    }
    return StretchMode::Disabled;
}

std::string_view stretch_mode_name(StretchMode mode) noexcept {
    switch (mode) {
    case StretchMode::Disabled:
        return "disabled";
    case StretchMode::CanvasItems:
        return "canvas_items";
    case StretchMode::Viewport:
        return "viewport";
    }
    return "disabled";
}

StretchAspect parse_stretch_aspect(std::string_view name) noexcept {
    if (name == "ignore" || name == "Ignore") {
        return StretchAspect::Ignore;
    }
    if (name == "keep_width" || name == "KeepWidth") {
        return StretchAspect::KeepWidth;
    }
    if (name == "keep_height" || name == "KeepHeight") {
        return StretchAspect::KeepHeight;
    }
    if (name == "expand" || name == "Expand") {
        return StretchAspect::Expand;
    }
    return StretchAspect::Keep;
}

std::string_view stretch_aspect_name(StretchAspect aspect) noexcept {
    switch (aspect) {
    case StretchAspect::Ignore:
        return "ignore";
    case StretchAspect::Keep:
        return "keep";
    case StretchAspect::KeepWidth:
        return "keep_width";
    case StretchAspect::KeepHeight:
        return "keep_height";
    case StretchAspect::Expand:
        return "expand";
    }
    return "keep";
}

ScaledViewport compute_scaled_viewport(Vec2 physical_viewport,
                                       const CanvasScaling& scaling) noexcept {
    const Vec2 phys{sanitize_positive(physical_viewport.x, kMinViewportAxis),
                    sanitize_positive(physical_viewport.y, kMinViewportAxis)};
    const Vec2 design{sanitize_positive(scaling.design_size.x, 1280.0F),
                      sanitize_positive(scaling.design_size.y, 720.0F)};
    const float dpi = std::max(kMinScale, sanitize_positive(scaling.dpi_scale, 1.0F));

    ScaledViewport out;
    out.physical_size = phys;

    if (scaling.mode == StretchMode::Disabled) {
        out.content_scale = {dpi, dpi};
        out.logical_size = {std::max(kMinViewportAxis, phys.x / dpi),
                            std::max(kMinViewportAxis, phys.y / dpi)};
        out.offset = {0.0F, 0.0F};
    } else {
        const float sx = phys.x / design.x;
        const float sy = phys.y / design.y;
        switch (scaling.aspect) {
        case StretchAspect::Ignore:
            out.content_scale = {std::max(kMinScale, sx), std::max(kMinScale, sy)};
            out.logical_size = design;
            out.offset = {0.0F, 0.0F};
            break;
        case StretchAspect::Keep: {
            const float s = std::max(kMinScale, std::min(sx, sy));
            out.content_scale = {s, s};
            out.logical_size = design;
            out.offset = {(phys.x - (design.x * s)) * 0.5F, (phys.y - (design.y * s)) * 0.5F};
            break;
        }
        case StretchAspect::KeepWidth: {
            const float s = std::max(kMinScale, sx);
            out.content_scale = {s, s};
            out.logical_size = {design.x, std::max(kMinViewportAxis, phys.y / s)};
            out.offset = {0.0F, 0.0F};
            break;
        }
        case StretchAspect::KeepHeight: {
            const float s = std::max(kMinScale, sy);
            out.content_scale = {s, s};
            out.logical_size = {std::max(kMinViewportAxis, phys.x / s), design.y};
            out.offset = {0.0F, 0.0F};
            break;
        }
        case StretchAspect::Expand: {
            const float s = std::max(kMinScale, std::min(sx, sy));
            out.content_scale = {s, s};
            out.logical_size = {std::max(kMinViewportAxis, phys.x / s),
                                std::max(kMinViewportAxis, phys.y / s)};
            out.offset = {0.0F, 0.0F};
            break;
        }
        }
    }

    const float raw_left =
        std::max(0.0F, sanitize_inset(scaling.safe_area.left) - out.offset.x) / out.content_scale.x;
    const float raw_right = std::max(0.0F, sanitize_inset(scaling.safe_area.right) - out.offset.x) /
                            out.content_scale.x;
    const float raw_top =
        std::max(0.0F, sanitize_inset(scaling.safe_area.top) - out.offset.y) / out.content_scale.y;
    const float raw_bottom =
        std::max(0.0F, sanitize_inset(scaling.safe_area.bottom) - out.offset.y) /
        out.content_scale.y;

    const float x0 = std::clamp(raw_left, 0.0F, out.logical_size.x);
    const float y0 = std::clamp(raw_top, 0.0F, out.logical_size.y);
    const float x1 = std::clamp(out.logical_size.x - raw_right, x0, out.logical_size.x);
    const float y1 = std::clamp(out.logical_size.y - raw_bottom, y0, out.logical_size.y);
    out.safe_rect = {x0, y0, x1 - x0, y1 - y0};
    return out;
}

Vec2 physical_to_logical(const ScaledViewport& viewport, Vec2 physical) noexcept {
    const float sx = std::max(kMinScale, viewport.content_scale.x);
    const float sy = std::max(kMinScale, viewport.content_scale.y);
    return {(physical.x - viewport.offset.x) / sx, (physical.y - viewport.offset.y) / sy};
}

Vec2 logical_to_physical(const ScaledViewport& viewport, Vec2 logical) noexcept {
    return {(logical.x * viewport.content_scale.x) + viewport.offset.x,
            (logical.y * viewport.content_scale.y) + viewport.offset.y};
}

float evaluate_ui_ease(UiEase ease, float t) noexcept {
    if (!std::isfinite(t)) {
        return 1.0F;
    }
    const float x = std::clamp(t, 0.0F, 1.0F);
    switch (ease) {
    case UiEase::Linear:
        return x;
    case UiEase::EaseInQuad:
        return x * x;
    case UiEase::EaseOutQuad:
        return 1.0F - ((1.0F - x) * (1.0F - x));
    case UiEase::EaseInOutQuad:
        return x < 0.5F ? (2.0F * x * x) : (1.0F - (2.0F * (1.0F - x) * (1.0F - x)));
    case UiEase::EaseInCubic:
        return x * x * x;
    case UiEase::EaseOutCubic: {
        const float inv = 1.0F - x;
        return 1.0F - (inv * inv * inv);
    }
    case UiEase::EaseInOutCubic:
        if (x < 0.5F) {
            return 4.0F * x * x * x;
        } else {
            const float inv = (-2.0F * x) + 2.0F;
            return 1.0F - ((inv * inv * inv) * 0.5F);
        }
    case UiEase::EaseOutBack: {
        constexpr float c1 = 1.70158F;
        constexpr float c3 = c1 + 1.0F;
        const float u = x - 1.0F;
        return 1.0F + (c3 * u * u * u) + (c1 * u * u);
    }
    case UiEase::EaseOutExpo: {
        if (x >= 1.0F) {
            return 1.0F;
        }
        constexpr float kLn2 = std::numbers::ln2_v<float>;
        return 1.0F - slash::exp(-10.0F * kLn2 * x);
    }
    }
    return x;
}

void UiTween::start(float start_value, float target_value, float duration_sec, UiEase curve,
                    float delay_sec) noexcept {
    from = start_value;
    to = target_value;
    current = start_value;
    delay = std::isfinite(delay_sec) && delay_sec > 0.0F ? delay_sec : 0.0F;
    duration = std::isfinite(duration_sec) && duration_sec > 0.0F ? duration_sec : 0.0F;
    elapsed = 0.0F;
    ease = curve;
    if (duration <= 0.0F && delay <= 0.0F) {
        current = target_value;
        active = false;
    } else {
        active = true;
    }
}

void UiTween::retarget(float target_value, float duration_sec, UiEase curve) noexcept {
    start(current, target_value, duration_sec, curve, 0.0F);
}

bool UiTween::advance(float dt) noexcept {
    if (!active || !std::isfinite(dt) || dt <= 0.0F) {
        return false;
    }
    elapsed += dt;
    if (elapsed < delay) {
        return true;
    }
    const float active_time = elapsed - delay;
    if (duration <= 0.0F || active_time >= duration) {
        current = to;
        active = false;
        return true;
    }
    const float t = active_time / duration;
    current = lerp_float(from, to, evaluate_ui_ease(ease, t));
    return true;
}

UiStateTransition::UiStateTransition(const UiStatePalette& palette, float duration_sec, UiEase ease)
    : palette_(palette), start_(palette.normal), target_(palette.normal), current_(palette.normal),
      duration_(std::isfinite(duration_sec) && duration_sec >= 0.0F ? duration_sec : 0.0F),
      ease_(ease) {}

void UiStateTransition::set_palette(const UiStatePalette& palette) {
    palette_ = palette;
    apply_state(state_, !progress_.active, true);
}

void UiStateTransition::set_duration(float duration_sec) noexcept {
    duration_ = std::isfinite(duration_sec) && duration_sec >= 0.0F ? duration_sec : 0.0F;
}

void UiStateTransition::set_ease(UiEase ease) noexcept {
    ease_ = ease;
}

const UiStateStyle& UiStateTransition::style_for(VisualState state) const noexcept {
    switch (state) {
    case VisualState::Normal:
        return palette_.normal;
    case VisualState::Hover:
        return palette_.hover;
    case VisualState::Focused:
        return palette_.focused;
    case VisualState::Pressed:
        return palette_.pressed;
    case VisualState::Disabled:
        return palette_.disabled;
    }
    return palette_.normal;
}

void UiStateTransition::apply_state(VisualState state, bool immediate, bool force) {
    if (!force && !immediate && state == state_) {
        return;
    }
    state_ = state;
    const UiStateStyle& next = style_for(state);
    if (immediate || duration_ <= 0.0F) {
        start_ = next;
        target_ = next;
        current_ = next;
        progress_.active = false;
        progress_.current = 1.0F;
        return;
    }
    start_ = current_;
    target_ = next;
    progress_.start(0.0F, 1.0F, duration_, ease_, 0.0F);
}

void UiStateTransition::set_state(VisualState state, bool immediate) {
    apply_state(state, immediate, false);
}

bool UiStateTransition::advance(float dt) {
    if (!progress_.advance(dt)) {
        return false;
    }
    const float t = progress_.current;
    auto clamp_rgba = [](Vec4 c) noexcept {
        return Vec4{std::clamp(c.x, 0.0F, 1.0F), std::clamp(c.y, 0.0F, 1.0F),
                    std::clamp(c.z, 0.0F, 1.0F), std::clamp(c.w, 0.0F, 1.0F)};
    };
    current_.bg_color = clamp_rgba(lerp_vec4(start_.bg_color, target_.bg_color, t));
    current_.border_color = clamp_rgba(lerp_vec4(start_.border_color, target_.border_color, t));
    current_.text_color = clamp_rgba(lerp_vec4(start_.text_color, target_.text_color, t));
    current_.offset = lerp_vec2(start_.offset, target_.offset, t);
    current_.scale = lerp_float(start_.scale, target_.scale, t);
    current_.opacity = std::clamp(lerp_float(start_.opacity, target_.opacity, t), 0.0F, 1.0F);
    return true;
}

}
