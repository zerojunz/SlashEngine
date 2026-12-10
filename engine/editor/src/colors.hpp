// Text colors the editor's panels share.
#pragma once

#include "slash/core/math.hpp"

namespace slash::editor {

// A failure, in text or a mark.
inline constexpr Vec4 kErrorColor{1.0F, 0.45F, 0.4F, 1.0F};
// Plain notes and results.
inline constexpr Vec4 kNoteColor{0.75F, 0.78F, 0.84F, 1.0F};

} // namespace slash::editor
