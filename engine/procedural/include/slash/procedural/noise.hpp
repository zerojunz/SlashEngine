// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace slash::procedural {

enum class NoiseType : std::uint8_t { Simplex, SimplexSmooth, Cellular, Perlin, ValueCubic, Value };
enum class FractalType : std::uint8_t { None, Fbm, Ridged, PingPong };
enum class CellularDistance : std::uint8_t { Euclidean, EuclideanSquared, Manhattan, Hybrid };
enum class CellularReturn : std::uint8_t {
    CellValue,
    Distance,
    Distance2,
    Distance2Add,
    Distance2Sub,
    Distance2Mul,
    Distance2Div,
};
enum class DomainWarpType : std::uint8_t { Simplex, SimplexReduced, BasicGrid };
enum class DomainWarpFractal : std::uint8_t { None, Progressive, Independent };

struct NoiseSettings {
    NoiseType noise_type = NoiseType::SimplexSmooth;
    int seed = 0;
    float frequency = 0.01F;
    Vec3 offset;
    FractalType fractal_type = FractalType::Fbm;
    int fractal_octaves = 5;
    float fractal_lacunarity = 2.0F;
    float fractal_gain = 0.5F;
    float fractal_weighted_strength = 0.0F;
    float fractal_ping_pong_strength = 2.0F;
    CellularDistance cellular_distance_function = CellularDistance::Euclidean;
    CellularReturn cellular_return_type = CellularReturn::Distance;
    float cellular_jitter = 1.0F;
    bool domain_warp_enabled = false;
    DomainWarpType domain_warp_type = DomainWarpType::Simplex;
    float domain_warp_amplitude = 30.0F;
    float domain_warp_frequency = 0.05F;
    DomainWarpFractal domain_warp_fractal_type = DomainWarpFractal::Progressive;
    int domain_warp_fractal_octaves = 5;
    float domain_warp_fractal_lacunarity = 6.0F;
    float domain_warp_fractal_gain = 0.5F;
};

class Noise {
public:
    Noise();
    explicit Noise(const NoiseSettings& settings);
    Noise(const Noise& other);
    Noise& operator=(const Noise& other);
    Noise(Noise&&) noexcept;
    Noise& operator=(Noise&&) noexcept;
    ~Noise();

    [[nodiscard]] const NoiseSettings& settings() const { return settings_; }

    [[nodiscard]] float get_noise_1d(float x) const;
    [[nodiscard]] float get_noise_2d(float x, float y) const;
    [[nodiscard]] float get_noise_3d(float x, float y, float z) const;

    [[nodiscard]] std::vector<float> get_values(int width, int height, bool in_3d_space = false,
                                                int z = 0) const;

private:
    struct Impl;
    NoiseSettings settings_;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] json::Value noise_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_noise(const json::Value& doc,
                                                                const std::string& at = "");

[[nodiscard]] Result<NoiseSettings> parse_noise(const json::Value& doc);

[[nodiscard]] json::Value noise_to_json(const NoiseSettings& settings);

}
