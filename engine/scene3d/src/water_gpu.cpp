#include "slash/scene3d/water_gpu.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace slash::scene3d {

namespace {

constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kGravity = 9.81F;

[[nodiscard]] float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0F;
    }
    return std::clamp(v, 0.0F, 1.0F);
}

[[nodiscard]] Vec2f norm2(Vec2f v) noexcept {
    const double vx = v.x;
    const double vy = v.y;
    const double len = std::hypot(vx, vy);
    if (!std::isfinite(len) || len <= 1.0e-6) {
        return {1.0F, 0.0F};
    }
    return {static_cast<float>(vx / len), static_cast<float>(vy / len)};
}

[[nodiscard]] Vec3 norm3(Vec3 v, Vec3 fallback) noexcept {
    const double vx = v.x;
    const double vy = v.y;
    const double vz = v.z;
    const double len = std::hypot(vx, std::hypot(vy, vz));
    if (!std::isfinite(len) || len <= 1.0e-6) {
        return fallback;
    }
    return {static_cast<real_t>(vx / len), static_cast<real_t>(vy / len),
            static_cast<real_t>(vz / len)};
}

}

SpectralWaterSurface::SpectralWaterSurface(SpectralWaterConfig config) {
    set_config(std::move(config));
}

void SpectralWaterSurface::set_config(SpectralWaterConfig config) {
    config_ = std::move(config);
    if (!std::isfinite(config_.sea_level)) {
        config_.sea_level = 0.0F;
    }
    config_.wind_direction = norm2(config_.wind_direction);
    config_.wind_speed_mps =
        (std::isfinite(config_.wind_speed_mps) && config_.wind_speed_mps >= 0.0F)
            ? std::min(config_.wind_speed_mps, 100.0F)
            : 8.0F;
    config_.fresnel_f0 = clamp01(config_.fresnel_f0);
    config_.shoreline_foam_depth =
        (std::isfinite(config_.shoreline_foam_depth) && config_.shoreline_foam_depth > 1.0e-3F)
            ? config_.shoreline_foam_depth
            : 1.0F;
    config_.caustic_strength = clamp01(config_.caustic_strength);
    for (float& a : config_.absorption_rgb) {
        a = (std::isfinite(a) && a >= 0.0F) ? std::min(a, 100.0F) : 0.1F;
    }
    for (float& c : config_.deep_scatter_rgb) {
        c = clamp01(c);
    }
    if (config_.waves.empty()) {
        config_.waves = {
            {.direction = {1.0F, 0.2F},
             .amplitude = 0.28F,
             .wavelength = 22.0F,
             .steepness = 0.45F,
             .phase_speed = 1.0F},
            {.direction = {0.7F, -0.7F},
             .amplitude = 0.16F,
             .wavelength = 11.0F,
             .steepness = 0.35F,
             .phase_speed = 1.15F},
            {.direction = {-0.3F, 0.95F},
             .amplitude = 0.08F,
             .wavelength = 5.5F,
             .steepness = 0.25F,
             .phase_speed = 1.3F},
        };
    }
}

WaterSurfaceSample SpectralWaterSurface::evaluate_surface(float world_x, float world_z,
                                                          float time_seconds) const noexcept {
    WaterSurfaceSample out{};
    const float wx = std::isfinite(world_x) ? world_x : 0.0F;
    const float wz = std::isfinite(world_z) ? world_z : 0.0F;
    const float t = std::isfinite(time_seconds) ? time_seconds : 0.0F;

    float disp_x = 0.0F;
    float disp_y = 0.0F;
    float disp_z = 0.0F;
    float dxdx = 1.0F;
    float dzdz = 1.0F;
    float dxdz = 0.0F;
    float dydx = 0.0F;
    float dydz = 0.0F;

    for (const GerstnerWaveComponent& w : config_.waves) {
        const float amp = (std::isfinite(w.amplitude) && w.amplitude > 0.0F)
                              ? std::min(w.amplitude, 100.0F)
                              : 0.0F;
        const float wl =
            (std::isfinite(w.wavelength) && w.wavelength > 0.1F) ? w.wavelength : 10.0F;
        if (amp <= 0.0F) {
            continue;
        }
        const Vec2f d = norm2(w.direction);
        const float k = kTwoPi / wl;
        const float ka = k * amp;
        if (!std::isfinite(ka) || ka <= 0.0F) {
            continue;
        }
        const float omega =
            std::sqrt(kGravity * k) * (std::isfinite(w.phase_speed) && w.phase_speed > 0.0F
                                           ? std::min(w.phase_speed, 50.0F)
                                           : 1.0F);
        const float q =
            clamp01(w.steepness) / std::max(ka * static_cast<float>(config_.waves.size()), 1.0e-3F);
        const float phase =
            static_cast<float>(std::fmod(static_cast<double>(k) * (static_cast<double>(d.x) * wx +
                                                                   static_cast<double>(d.y) * wz) -
                                             static_cast<double>(omega) * static_cast<double>(t),
                                         static_cast<double>(kTwoPi)));
        const Vec2f cs = slash::cos_sin(phase);
        const float c = cs.x;
        const float s = cs.y;

        disp_x += q * amp * d.x * c;
        disp_y += amp * s;
        disp_z += q * amp * d.y * c;

        dxdx -= q * d.x * d.x * ka * s;
        dzdz -= q * d.y * d.y * ka * s;
        dxdz -= q * d.x * d.y * ka * s;
        dydx += d.x * ka * c;
        dydz += d.y * ka * c;
    }

    out.displaced_position = {wx + disp_x, config_.sea_level + disp_y, wz + disp_z};
    out.normal = norm3({-dydx, 1.0F, -dydz}, {0.0F, 1.0F, 0.0F});
    out.jacobian_determinant = dxdx * dzdz - dxdz * dxdz;
    out.foam_factor = clamp01((0.85F - out.jacobian_determinant) * 1.5F);
    return out;
}

WaterShadingResult SpectralWaterSurface::evaluate_optics(float water_depth, Vec3 view_dir,
                                                         Vec3 normal, Vec3 sun_dir,
                                                         const std::array<float, 3>& bed_rgb,
                                                         float world_x, float world_z,
                                                         float time_seconds) const noexcept {
    WaterShadingResult out{};
    const float depth = (std::isfinite(water_depth) && water_depth > 0.0F) ? water_depth : 0.0F;
    const Vec3 v = norm3(view_dir, {0.0F, 1.0F, 0.0F});
    const Vec3 n = norm3(normal, {0.0F, 1.0F, 0.0F});
    const Vec3 l = norm3(sun_dir, {0.0F, 1.0F, 0.0F});

    const double vx = v.x;
    const double vy = v.y;
    const double vz = v.z;
    const double nx = n.x;
    const double ny = n.y;
    const double nz = n.z;
    const float ndotv = clamp01(static_cast<float>(vx * nx + vy * ny + vz * nz));
    const float om = 1.0F - ndotv;
    const float om5 = om * om * om * om * om;
    out.fresnel = clamp01(config_.fresnel_f0 + (1.0F - config_.fresnel_f0) * om5);

    const float wx = std::isfinite(world_x) ? world_x : 0.0F;
    const float wz = std::isfinite(world_z) ? world_z : 0.0F;
    const float t = std::isfinite(time_seconds) ? time_seconds : 0.0F;
    const Vec2f c1 = slash::cos_sin(wx * 1.7F + wz * 1.3F - t * 2.1F);
    const Vec2f c2 = slash::cos_sin(wx * -1.4F + wz * 2.2F + t * 1.7F);
    const float caustic_raw = std::max(0.0F, c1.x * c2.x);
    const float ndotl = clamp01(slash::to_float(l.y));
    const float caustic_atten = slash::exp(-std::min(depth * 0.35F, 40.0F));
    out.caustic_intensity =
        config_.caustic_strength * caustic_raw * caustic_raw * caustic_atten * ndotl;

    for (std::size_t ch = 0U; ch < 3U; ++ch) {
        const float tr = clamp01(slash::exp(-std::min(config_.absorption_rgb[ch] * depth, 40.0F)));
        out.transmittance_rgb[ch] = tr;
        const float bed = clamp01(bed_rgb[ch]) + out.caustic_intensity * 0.35F;
        out.refracted_rgb[ch] = clamp01(bed * tr + config_.deep_scatter_rgb[ch] * (1.0F - tr));
        out.underwater_fog_rgb[ch] = clamp01(config_.deep_scatter_rgb[ch] * (1.0F - tr));
    }

    out.shoreline_foam = clamp01(1.0F - depth / std::max(config_.shoreline_foam_depth, 1.0e-3F));
    return out;
}

std::vector<WaterClipmapRing> SpectralWaterSurface::build_clipmap_rings(Vec3 camera_pos,
                                                                        float base_cell_size,
                                                                        int ring_count) const {
    std::vector<WaterClipmapRing> rings;
    if (!std::isfinite(camera_pos.x) || !std::isfinite(camera_pos.z)) {
        return rings;
    }
    const double base = (std::isfinite(base_cell_size) && base_cell_size > 0.05F)
                            ? std::min(static_cast<double>(base_cell_size), 1.0e4)
                            : 1.0;
    const int count = std::clamp(ring_count, 1, 12);
    rings.reserve(static_cast<std::size_t>(count));
    double inner = 0.0;
    const double cam_x = camera_pos.x;
    const double cam_z = camera_pos.z;
    for (int lvl = 0; lvl < count; ++lvl) {
        const double cell = base * static_cast<double>(1 << lvl);
        const double outer = cell * 32.0;
        const double snap = cell * 2.0;
        const double ox = std::floor(cam_x / snap) * snap;
        const double oz = std::floor(cam_z / snap) * snap;
        rings.push_back(WaterClipmapRing{
            .level = lvl,
            .cell_size = static_cast<float>(cell),
            .inner_radius = static_cast<float>(inner),
            .outer_radius = static_cast<float>(outer),
            .snapped_origin = {static_cast<float>(ox), static_cast<float>(oz)},
        });
        inner = outer;
    }
    return rings;
}

std::vector<float> SpectralWaterSurface::generate_fft_height_tile(std::uint32_t grid_size,
                                                                  float patch_size,
                                                                  float time_seconds) const {
    const std::uint32_t n = std::clamp(grid_size, 4U, 128U);
    const float patch = (std::isfinite(patch_size) && patch_size > 1.0F) ? patch_size : 32.0F;
    std::vector<float> heights(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0F);
    const float inv_n = 1.0F / static_cast<float>(n);
    for (std::uint32_t z = 0U; z < n; ++z) {
        const float wz = static_cast<float>(z) * inv_n * patch;
        for (std::uint32_t x = 0U; x < n; ++x) {
            const float wx = static_cast<float>(x) * inv_n * patch;
            const WaterSurfaceSample s = evaluate_surface(wx, wz, time_seconds);
            heights[static_cast<std::size_t>(z) * static_cast<std::size_t>(n) +
                    static_cast<std::size_t>(x)] = slash::to_float(s.displaced_position.y);
        }
    }
    return heights;
}

}
