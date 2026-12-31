#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/face.hpp"

#include <string>
#include <vector>

namespace slash::scene3d {

struct FaceWarning {
    std::string pointer;
    std::string message;
    double sigmas = 0.0;
};

struct DragResult {
    std::string landmark;
    Vec3 target_mm;
    double remaining_mm = 0.0;
};

struct StandardHead {
    Model model;
    std::vector<Vec3> rest;
    std::vector<double> weights;
    std::vector<double> measures;
    std::vector<DragResult> drags;
    std::vector<FaceWarning> warnings;
    double out_of_space_mm = 0.0;
};

[[nodiscard]] Result<StandardHead> build_standard_head(const FaceBase& base,
                                                       const world::CharacterFace& face,
                                                       const ModelReader& read);

}
