#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

enum class PipelineStage : std::uint8_t {
    Shadows,
    VolumetricFog,
    Prepass,
    Ssao,
    RayTracing,
    Sdfgi,
    Ssr,
    Opaque,
    Subsurface,
    MeshBlend,
    Sky,
    Transparent,
    Taa,
    Scaling,
    Dof,
    MotionBlur,
    AutoExposure,
    Glow,
    Tonemap,
};

inline constexpr std::size_t kPipelineStageCount = 19;
static_assert(kPipelineStageCount <= 32);

[[nodiscard]] constexpr std::uint32_t pipeline_stage_bit(PipelineStage stage) noexcept {
    return std::uint32_t{1} << static_cast<std::uint32_t>(stage);
}

struct PipelineStageInfo {
    PipelineStage stage = PipelineStage::Shadows;
    std::string_view name;
    std::uint8_t default_index = 0;
    std::uint32_t dependencies = 0;
};

inline constexpr std::array<PipelineStageInfo, kPipelineStageCount> kPipelineStages{{
    {.stage = PipelineStage::Shadows, .name = "shadows", .default_index = 0, .dependencies = 0},
    {.stage = PipelineStage::VolumetricFog,
     .name = "volumetric_fog",
     .default_index = 1,
     .dependencies = pipeline_stage_bit(PipelineStage::Shadows)},
    {.stage = PipelineStage::Prepass, .name = "prepass", .default_index = 2, .dependencies = 0},
    {.stage = PipelineStage::Ssao,
     .name = "ssao",
     .default_index = 3,
     .dependencies = pipeline_stage_bit(PipelineStage::Prepass)},
    {.stage = PipelineStage::RayTracing,
     .name = "ray_tracing",
     .default_index = 4,
     .dependencies = pipeline_stage_bit(PipelineStage::Prepass)},
    {.stage = PipelineStage::Sdfgi,
     .name = "sdfgi",
     .default_index = 5,
     .dependencies = pipeline_stage_bit(PipelineStage::Prepass)},
    {.stage = PipelineStage::Ssr,
     .name = "ssr",
     .default_index = 6,
     .dependencies =
         pipeline_stage_bit(PipelineStage::Shadows) |
         pipeline_stage_bit(PipelineStage::VolumetricFog) |
         pipeline_stage_bit(PipelineStage::Prepass) | pipeline_stage_bit(PipelineStage::Ssao) |
         pipeline_stage_bit(PipelineStage::RayTracing) | pipeline_stage_bit(PipelineStage::Sdfgi)},
    {.stage = PipelineStage::Opaque,
     .name = "opaque",
     .default_index = 7,
     .dependencies =
         pipeline_stage_bit(PipelineStage::Shadows) |
         pipeline_stage_bit(PipelineStage::VolumetricFog) |
         pipeline_stage_bit(PipelineStage::Ssao) | pipeline_stage_bit(PipelineStage::RayTracing) |
         pipeline_stage_bit(PipelineStage::Sdfgi) | pipeline_stage_bit(PipelineStage::Ssr)},
    {.stage = PipelineStage::Subsurface,
     .name = "subsurface",
     .default_index = 8,
     .dependencies = pipeline_stage_bit(PipelineStage::Opaque)},
    {.stage = PipelineStage::MeshBlend,
     .name = "mesh_blend",
     .default_index = 9,
     .dependencies = pipeline_stage_bit(PipelineStage::Opaque)},
    {.stage = PipelineStage::Sky,
     .name = "sky",
     .default_index = 10,
     .dependencies = pipeline_stage_bit(PipelineStage::Opaque) |
                     pipeline_stage_bit(PipelineStage::VolumetricFog) |
                     pipeline_stage_bit(PipelineStage::Subsurface) |
                     pipeline_stage_bit(PipelineStage::MeshBlend)},
    {.stage = PipelineStage::Transparent,
     .name = "transparent",
     .default_index = 11,
     .dependencies =
         pipeline_stage_bit(PipelineStage::Opaque) | pipeline_stage_bit(PipelineStage::Subsurface) |
         pipeline_stage_bit(PipelineStage::MeshBlend) | pipeline_stage_bit(PipelineStage::Sky)},
    {.stage = PipelineStage::Taa,
     .name = "taa",
     .default_index = 12,
     .dependencies = pipeline_stage_bit(PipelineStage::Prepass) |
                     pipeline_stage_bit(PipelineStage::Transparent)},
    {.stage = PipelineStage::Scaling,
     .name = "scaling",
     .default_index = 13,
     .dependencies = pipeline_stage_bit(PipelineStage::Prepass) |
                     pipeline_stage_bit(PipelineStage::Transparent) |
                     pipeline_stage_bit(PipelineStage::Taa)},
    {.stage = PipelineStage::Dof,
     .name = "dof",
     .default_index = 14,
     .dependencies = pipeline_stage_bit(PipelineStage::Scaling)},
    {.stage = PipelineStage::MotionBlur,
     .name = "motion_blur",
     .default_index = 15,
     .dependencies =
         pipeline_stage_bit(PipelineStage::Prepass) | pipeline_stage_bit(PipelineStage::Scaling)},
    {.stage = PipelineStage::AutoExposure,
     .name = "auto_exposure",
     .default_index = 16,
     .dependencies = pipeline_stage_bit(PipelineStage::Scaling)},
    {.stage = PipelineStage::Glow,
     .name = "glow",
     .default_index = 17,
     .dependencies = pipeline_stage_bit(PipelineStage::Scaling) |
                     pipeline_stage_bit(PipelineStage::AutoExposure)},
    {.stage = PipelineStage::Tonemap,
     .name = "tonemap",
     .default_index = 18,
     .dependencies =
         pipeline_stage_bit(PipelineStage::Scaling) | pipeline_stage_bit(PipelineStage::Dof) |
         pipeline_stage_bit(PipelineStage::MotionBlur) |
         pipeline_stage_bit(PipelineStage::AutoExposure) | pipeline_stage_bit(PipelineStage::Glow)},
}};

consteval bool pipeline_stage_table_valid() noexcept {
    for (std::size_t i = 0; i < kPipelineStageCount; ++i) {
        const PipelineStageInfo& info = kPipelineStages.at(i);
        if (static_cast<std::size_t>(info.stage) != i || info.default_index != i ||
            info.name.empty()) {
            return false;
        }
        const std::uint32_t earlier = (std::uint32_t{1} << static_cast<std::uint32_t>(i)) - 1U;
        if ((info.dependencies & ~earlier) != 0U) {
            return false;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (kPipelineStages.at(j).name == info.name) {
                return false;
            }
        }
    }
    return true;
}
static_assert(pipeline_stage_table_valid());

[[nodiscard]] constexpr std::array<PipelineStage, kPipelineStageCount>
default_pipeline_stages() noexcept {
    std::array<PipelineStage, kPipelineStageCount> out{};
    for (std::size_t i = 0; i < kPipelineStageCount; ++i) {
        out.at(i) = kPipelineStages.at(i).stage;
    }
    return out;
}

struct PipelineOrder {
    std::array<PipelineStage, kPipelineStageCount> stages = default_pipeline_stages();

    [[nodiscard]] constexpr bool valid() const noexcept {
        std::uint32_t seen = 0;
        for (const PipelineStage stage : stages) {
            const auto index = static_cast<std::size_t>(stage);
            if (index >= kPipelineStageCount) {
                return false;
            }
            const std::uint32_t bit = pipeline_stage_bit(stage);
            if ((seen & bit) != 0U || (kPipelineStages.at(index).dependencies & ~seen) != 0U) {
                return false;
            }
            seen |= bit;
        }
        return true;
    }

    [[nodiscard]] constexpr std::size_t position(PipelineStage stage) const noexcept {
        for (std::size_t i = 0; i < stages.size(); ++i) {
            if (stages.at(i) == stage) {
                return i;
            }
        }
        return stages.size();
    }

    [[nodiscard]] constexpr bool operator==(const PipelineOrder&) const noexcept = default;
};
static_assert(sizeof(PipelineOrder) == kPipelineStageCount);

[[nodiscard]] constexpr PipelineOrder default_pipeline_order() noexcept {
    return {};
}

[[nodiscard]] constexpr const PipelineStageInfo& pipeline_stage_info(PipelineStage stage) noexcept {
    return kPipelineStages.at(static_cast<std::size_t>(stage));
}

[[nodiscard]] constexpr std::string_view pipeline_stage_name(PipelineStage stage) noexcept {
    return pipeline_stage_info(stage).name;
}

[[nodiscard]] constexpr std::optional<PipelineStage>
pipeline_stage_named(std::string_view name) noexcept {
    for (const PipelineStageInfo& info : kPipelineStages) {
        if (info.name == name) {
            return info.stage;
        }
    }
    return std::nullopt;
}

struct PipelineOrderError {
    std::size_t index = 0;
    std::string message;
};

struct PipelineOrderResult {
    PipelineOrder order;
    std::vector<PipelineOrderError> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

[[nodiscard]] PipelineOrderResult resolve_pipeline_order(std::span<const std::string_view> names);

}
