#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/world/face.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::world {

struct SkinLayers {
    float melanin = 0.25F;
    float eumelanin = 0.7F;
    float blood = 0.5F;
    float oxygen = 0.75F;
    float epidermis_mm = 0.1F;
    float dermis_mm = 1.5F;
};

[[nodiscard]] Vec3 skin_reflectance(const SkinLayers& layers);

[[nodiscard]] FaceTone estimate_tone(Vec3 mean_linear_albedo);

[[nodiscard]] SkinLayers skin_layers(const FaceTone& tone, std::uint8_t region, float age,
                                     std::string_view beard = "none", float beard_mask = 0.0F);

struct SkinTexel {
    std::uint8_t region = 255;
    Vec3 position_mm;
    Vec3 tension;
    float crease = 0.0F;
    float beard = 0.0F;
};

struct SkinCanvas {
    int size = 0;
    std::vector<SkinTexel> texels;
    std::vector<std::pair<std::string, Vec3>> landmarks_mm;
};

struct SkinRegionTargets {
    float pore_mm = 0.0F;
    float pore_spacing_mm = 0.0F;
    Vec3 colour_offset{0.0F, 0.0F, 0.0F};
    float roughness = -1.0F;
};

struct PaintedSkin {
    render::Image albedo;
    render::Image normal;
    render::Image roughness;
    render::Image cavity;
    render::Image scatter;
};

[[nodiscard]] std::optional<std::string_view>
mark_standard_landmark(std::string_view procedural_landmark);

[[nodiscard]] PaintedSkin
paint_skin(const SkinCanvas& canvas, const CharacterFace& face, jobs::Pool* pool = nullptr,
           std::span<const std::pair<std::uint8_t, SkinRegionTargets>> targets = {});

[[nodiscard]] render::Image paint_eye(const CharacterFace& face, int size, std::uint32_t seed = 0,
                                      jobs::Pool* pool = nullptr);

}
