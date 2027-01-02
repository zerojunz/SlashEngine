#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skin_statistics.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct ShapeSpace {
    std::string base_key;
    std::vector<FaceMode> modes;
    std::vector<double> variance;
    std::optional<SkinStatistics> skin;
};

[[nodiscard]] Result<ShapeSpace> learn_shape_space(const FaceBase& base,
                                                   std::span<const std::vector<Vec3>> fitted,
                                                   double keep_variance = 0.995,
                                                   int max_modes = 64);

[[nodiscard]] Result<std::pair<std::string, std::string>>
serialize_shape_space(const FaceBase& base, const ShapeSpace& space, std::string_view glb_rel_path);

[[nodiscard]] Result<void> write_shape_space(const FaceBase& base, const ShapeSpace& space,
                                             std::string_view json_path);

[[nodiscard]] Result<ShapeSpace> read_shape_space(std::string_view json_path,
                                                  const ModelReader& read);

[[nodiscard]] Result<ShapeSpace> read_shape_space(std::string_view json_path);

}
