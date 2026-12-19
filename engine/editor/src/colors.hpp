#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <string_view>

namespace slash::editor {

inline constexpr Vec4 kErrorColor{1.0F, 0.45F, 0.4F, 1.0F};
inline constexpr Vec4 kNoteColor{0.75F, 0.78F, 0.84F, 1.0F};

inline constexpr Vec4 kAddedColor{0.55F, 0.9F, 0.6F, 1.0F};
inline constexpr Vec4 kRemovedColor{1.0F, 0.55F, 0.5F, 1.0F};
inline constexpr Vec4 kDimColor{0.6F, 0.63F, 0.7F, 1.0F};

inline constexpr Vec4 kPlaceholderColor{0.2F, 0.22F, 0.27F, 1.0F};

inline constexpr Vec4 kEditorClient{0.45F, 0.75F, 1.0F, 1.0F};
inline constexpr Vec4 kOutsideClient{0.6F, 0.6F, 0.6F, 1.0F};
inline constexpr Vec4 kCliClient{0.85F, 0.85F, 0.5F, 1.0F};
inline constexpr std::array<Vec4, 8> kClientColors{
    Vec4{0.95F, 0.55F, 0.55F, 1.0F}, Vec4{0.55F, 0.9F, 0.6F, 1.0F}, Vec4{0.8F, 0.6F, 1.0F, 1.0F},
    Vec4{1.0F, 0.7F, 0.4F, 1.0F},    Vec4{0.5F, 0.9F, 0.9F, 1.0F},  Vec4{1.0F, 0.6F, 0.85F, 1.0F},
    Vec4{0.7F, 0.85F, 0.45F, 1.0F},  Vec4{0.65F, 0.65F, 1.0F, 1.0F}};

[[nodiscard]] Vec4 client_color(std::string_view client);

}
