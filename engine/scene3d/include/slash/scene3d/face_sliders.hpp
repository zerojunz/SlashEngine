#pragma once

#include "slash/core/jobs.hpp"
#include "slash/scene3d/face_base.hpp"

#include <span>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] double evaluate_face_measure(const FaceBase& base, const FaceMeasure& measure,
                                           std::span<const Vec3> positions);

[[nodiscard]] std::vector<double> measure_face(const FaceBase& base,
                                               std::span<const Vec3> positions);

[[nodiscard]] std::vector<RegionSlider> build_region_sliders(const FaceBase& base,
                                                             jobs::Pool* pool = nullptr);

[[nodiscard]] std::vector<Vec3> base_rest_positions(const FaceBase& base);

}
