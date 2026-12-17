// Text colors the editor's panels share.
#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <string_view>

namespace slash::editor {

// A failure, in text or a mark.
inline constexpr Vec4 kErrorColor{1.0F, 0.45F, 0.4F, 1.0F};
// Plain notes and results.
inline constexpr Vec4 kNoteColor{0.75F, 0.78F, 0.84F, 1.0F};

// The History tab's details: lines a diff adds and removes, and its context.
inline constexpr Vec4 kAddedColor{0.55F, 0.9F, 0.6F, 1.0F};
inline constexpr Vec4 kRemovedColor{1.0F, 0.55F, 0.5F, 1.0F};
inline constexpr Vec4 kDimColor{0.6F, 0.63F, 0.7F, 1.0F};

// What stands in for a snapshot's picture when it has none.
inline constexpr Vec4 kPlaceholderColor{0.2F, 0.22F, 0.27F, 1.0F};

// The History tab's colors by who made a change: the editor itself, edits made outside the engine
// and slash-cli have colors of their own; every other client takes one of kClientColors by its
// name.
inline constexpr Vec4 kEditorClient{0.45F, 0.75F, 1.0F, 1.0F};
inline constexpr Vec4 kOutsideClient{0.6F, 0.6F, 0.6F, 1.0F};
inline constexpr Vec4 kCliClient{0.85F, 0.85F, 0.5F, 1.0F};
inline constexpr std::array<Vec4, 8> kClientColors{
    Vec4{0.95F, 0.55F, 0.55F, 1.0F}, Vec4{0.55F, 0.9F, 0.6F, 1.0F}, Vec4{0.8F, 0.6F, 1.0F, 1.0F},
    Vec4{1.0F, 0.7F, 0.4F, 1.0F},    Vec4{0.5F, 0.9F, 0.9F, 1.0F},  Vec4{1.0F, 0.6F, 0.85F, 1.0F},
    Vec4{0.7F, 0.85F, 0.45F, 1.0F},  Vec4{0.65F, 0.65F, 1.0F, 1.0F}};

// The color of a change's strip in the History tab. The same client always has the same color, on
// every machine: other clients' are picked by the FNV-1a hash of their names.
[[nodiscard]] Vec4 client_color(std::string_view client);

} // namespace slash::editor
