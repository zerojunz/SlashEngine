#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace slash::scene3d {

struct GerstnerWaveComponent {
    Vec2f direction{1.0F, 0.0F};
    float amplitude = 0.25F;
    float wavelength = 16.0F;
    float steepness = 0.4F;
    float phase_speed = 1.0F;
};

struct SpectralWaterConfig {
    float sea_level = 0.0F;
    float wind_speed_mps = 8.0F;
    Vec2f wind_direction{1.0F, 0.25F};
    std::array<float, 3> absorption_rgb{0.42F, 0.14F, 0.06F};
    std::array<float, 3> deep_scatter_rgb{0.02F, 0.08F, 0.14F};
    float fresnel_f0 = 0.02F;
    float shoreline_foam_depth = 1.2F;
    float caustic_strength = 0.75F;
    std::vector<GerstnerWaveComponent> waves;
};

struct WaterSurfaceSample {
    Vec3 displaced_position{0.0F, 0.0F, 0.0F};
    Vec3 normal{0.0F, 1.0F, 0.0F};
    float foam_factor = 0.0F;
    float jacobian_determinant = 1.0F;
};

struct WaterShadingResult {
    std::array<float, 3> transmittance_rgb{1.0F, 1.0F, 1.0F};
    std::array<float, 3> refracted_rgb{0.0F, 0.0F, 0.0F};
    std::array<float, 3> underwater_fog_rgb{0.0F, 0.0F, 0.0F};
    float fresnel = 0.02F;
    float caustic_intensity = 0.0F;
    float shoreline_foam = 0.0F;
};

struct WaterClipmapRing {
    int level = 0;
    float cell_size = 1.0F;
    float inner_radius = 0.0F;
    float outer_radius = 32.0F;
    Vec2f snapped_origin{0.0F, 0.0F};
};

class SpectralWaterSurface {
public:
    explicit SpectralWaterSurface(SpectralWaterConfig config = {});

    [[nodiscard]] const SpectralWaterConfig& config() const noexcept { return config_; }
    void set_config(SpectralWaterConfig config);

    [[nodiscard]] WaterSurfaceSample evaluate_surface(float world_x, float world_z,
                                                      float time_seconds) const noexcept;

    [[nodiscard]] WaterShadingResult evaluate_optics(float water_depth, Vec3 view_dir, Vec3 normal,
                                                     Vec3 sun_dir,
                                                     const std::array<float, 3>& bed_rgb,
                                                     float world_x, float world_z,
                                                     float time_seconds) const noexcept;

    [[nodiscard]] std::vector<WaterClipmapRing>
    build_clipmap_rings(Vec3 camera_pos, float base_cell_size, int ring_count) const;

    [[nodiscard]] std::vector<float>
    generate_fft_height_tile(std::uint32_t grid_size, float patch_size, float time_seconds) const;

private:
    SpectralWaterConfig config_;
};

}
