#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr int kStandardHeadVersion = 4;
inline constexpr std::string_view kFaceDataMissing =
    "face data is not installed; run slash-cli data install face";

enum class FaceRegion : std::uint8_t {
    Forehead,
    BrowRidge,
    Temples,
    Eyes,
    Nose,
    Cheeks,
    Mouth,
    Jaw,
    Chin,
    Ears,
    Neck,
    Scalp,
    Interior,
};

struct FaceMode {
    std::string name;
    float sigma = 1.0F;
    std::vector<std::uint32_t> vertices;
    std::vector<Vec3> offsets;
};

struct FaceMeasure {
    enum class Kind : std::uint8_t { Distance, Angle, Projection };
    Kind kind = Kind::Distance;
    std::array<std::uint32_t, 3> landmarks{};
    Vec3 axis{0.0F, 0.0F, 1.0F};
};

struct RegionSlider {
    std::string name;
    std::string family;
    FaceMeasure measure;
    std::vector<std::uint32_t> vertices;
    std::vector<float> falloff;
    std::vector<double> direction;
    double sigma = 0.0;
    double safe_limit = 0.0;
};

struct FaceBase {
    std::string key;
    Model rest;
    std::vector<FaceMode> identity;
    std::vector<FaceMode> expressions;
    std::vector<std::uint32_t> landmarks;
    std::vector<FaceRegion> regions;
    std::vector<RegionSlider> region_sliders;
    bool stand_in = false;

    [[nodiscard]] std::size_t vertex_count() const;
};

using FaceBaseSource = std::function<Result<std::shared_ptr<const FaceBase>>()>;

void set_face_base_source(FaceBaseSource source);
[[nodiscard]] Result<std::shared_ptr<const FaceBase>> face_base(bool force_stand_in = false);

[[nodiscard]] std::shared_ptr<const FaceBase> stand_in_base();

[[nodiscard]] Result<void> write_face_base(const FaceBase& base, std::string_view folder);
[[nodiscard]] Result<std::shared_ptr<const FaceBase>> read_face_base(std::string_view folder);

struct StandInScanOptions {
    std::vector<float> weights;
    Vec3 rotation_radians;
    Vec3 translation_mm;
    float scale = 1.0F;
    float noise_mm = 0.1F;
    float keep_triangles = 0.6F;
    std::uint32_t seed = 1;
};

struct StandInScan {
    Model scan;
    std::vector<Vec3> landmark_points;
};

[[nodiscard]] StandInScan stand_in_scan(const StandInScanOptions& options = {});

}
