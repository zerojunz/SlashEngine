// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/scene3d/model.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace slash::scene3d {

struct ModelSkeleton {
    std::string path;
    std::vector<std::size_t> bones;
};

[[nodiscard]] std::vector<ModelSkeleton> model_skeletons(const Model& model);

}
