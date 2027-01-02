#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/standard_head.hpp"

#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct RegionSkin {
    double pore_mm = 0.0;
    double pore_spacing_mm = 0.0;
    double colour_spread = 0.0;
    double gloss = 0.0;
    Vec3 colour_mean;
};

struct SkinStatistics {
    std::vector<std::pair<std::string, RegionSkin>> regions;
};

[[nodiscard]] std::string_view face_region_name(FaceRegion region);
[[nodiscard]] std::optional<FaceRegion> face_region_from_name(std::string_view name);

[[nodiscard]] SkinStatistics measure_skin(const FaceBase& base, const StandardHead& head,
                                          const render::Image& albedo,
                                          const render::Image& normal_or_cavity,
                                          const render::Image& roughness);

[[nodiscard]] std::vector<std::string>
skin_outside(const SkinStatistics& painted, const SkinStatistics& reference, double widen = 0.2);

}
