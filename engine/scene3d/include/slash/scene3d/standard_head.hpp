#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"
#include "slash/world/face.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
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
    std::vector<std::uint32_t> landmarks;
    std::vector<double> weights;
    std::vector<std::string> mode_names;
    std::vector<double> measures;
    std::vector<DragResult> drags;
    std::vector<FaceWarning> warnings;
    double out_of_space_mm = 0.0;
    bool baked = false;
};

[[nodiscard]] Result<StandardHead> build_standard_head(const FaceBase& base,
                                                       const world::CharacterFace& face,
                                                       const ModelReader& read);

[[nodiscard]] Result<StandardHead> resolve_standard_head(const world::CharacterFace& face,
                                                         const ModelReader& read);

[[nodiscard]] world::StandardHeadInfo standard_head_info(const StandardHead& head);
[[nodiscard]] Vec3 standard_head_collar_center(const StandardHead& head);

[[nodiscard]] std::string baked_head_path(std::string_view recipe_path);
[[nodiscard]] Model exportable_head_model(const StandardHead& head);

void apply_eye_shape_weights(std::string_view material_name,
                             const std::map<std::string, float>& shape_weights,
                             render::Material3D& material);

void install_standard_head_source();

}
