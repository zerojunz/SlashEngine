#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct Similarity {
    Quat rotation{0.0F, 0.0F, 0.0F, 1.0F};
    Vec3 translation{};
    double scale = 1.0;

    [[nodiscard]] Vec3 apply(Vec3 p) const;
    [[nodiscard]] Vec3 rotate(Vec3 v) const;
    [[nodiscard]] Similarity inverse() const;
    [[nodiscard]] Similarity compose(const Similarity& inner) const;
};

[[nodiscard]] Similarity fit_similarity(std::span<const Vec3> from, std::span<const Vec3> to,
                                        std::span<const double> weights = {});

struct ScanMesh {
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    std::vector<Vec2> uvs;
    std::vector<Vec3> normals;
};

[[nodiscard]] Result<ScanMesh> prepare_scan(const Model& scan, const ModelReader& read = {});

struct Alignment {
    Similarity to_base;
    std::vector<Vec3> landmarks;
    std::vector<std::string> guessed;
};

[[nodiscard]] Result<Alignment>
align_scan(const FaceBase& base, const ScanMesh& scan,
           const std::vector<std::pair<std::string, Vec3>>& given = {});

struct ShapeFit {
    std::vector<double> weights;
    Similarity to_base;
    std::vector<double> round_mean_mm;
};

[[nodiscard]] Result<ShapeFit> fit_shape(const FaceBase& base, const ScanMesh& scan,
                                         const Alignment& alignment, int rounds = 8);

struct Refinement {
    std::vector<Vec3> offsets;
    std::vector<double> round_mean_mm;
    std::vector<std::uint32_t> unfitted;
};

[[nodiscard]] Result<Refinement> refine_fit(const FaceBase& base, const ScanMesh& scan,
                                            const ShapeFit& fit, int rounds = 6);

[[nodiscard]] Result<ScanMesh> displace_scan(const ScanMesh& scan,
                                             const render::Image& displacement, double scale_m,
                                             double mid, int levels);

[[nodiscard]] Result<ScanMesh> displace_scan(const ScanMesh& scan,
                                             const render::Gray16& displacement, double scale_m,
                                             double mid, int levels);

struct ScanMaps {
    render::Image albedo;
    render::Image specular;
    render::Image normal;
    render::Image displacement;
    render::Gray16 displacement_16;
    double displacement_scale_m = 0.0;
    double displacement_mid = 0.5;
};

struct FaceBakeOptions {
    int size = 2048;
    bool delight = true;
    double cast_mm = 4.0;
};

[[nodiscard]] double estimate_displacement_scale(const ScanMesh& scan, const ScanMaps& maps);

struct BakedMaps {
    render::Image albedo;
    render::Image normal;
    render::Image roughness;
    render::Gray16 displacement;
};

[[nodiscard]] Result<BakedMaps> bake_face_maps(const FaceBase& base, std::span<const Vec3> fitted,
                                               const ScanMesh& scan, const ScanMaps& maps,
                                               const FaceBakeOptions& options = {},
                                               jobs::Pool* pool = nullptr);

}
