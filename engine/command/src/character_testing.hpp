#pragma once

// What tests of character.generate read of a recipe that its replies don't say.

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"

#include <utility>
#include <vector>

namespace slash::command {

// A recipe's main colors, largest share of its model's area first (what character.check
// compares): those covering a twentieth of it or more, at most six.
[[nodiscard]] Result<std::vector<std::pair<Vec4, float>>>
main_colors(const world::CharacterRecipe& recipe, const scene3d::ModelReader& read);

} // namespace slash::command
