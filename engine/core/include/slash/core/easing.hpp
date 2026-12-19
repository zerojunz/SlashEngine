// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include <cstdint>
#include <string_view>

namespace slash {

enum class Transition : std::uint8_t {
    Linear,
    Sine,
    Quint,
    Quart,
    Quad,
    Expo,
    Elastic,
    Cubic,
    Circ,
    Bounce,
    Back,
    Spring,
};

enum class Ease : std::uint8_t { In, Out, InOut, OutIn };

[[nodiscard]] bool parse_transition(std::string_view name, Transition& out);
[[nodiscard]] bool parse_ease(std::string_view name, Ease& out);

[[nodiscard]] float run_equation(Transition transition, Ease ease, float time, float initial,
                                 float delta, float duration);

}
