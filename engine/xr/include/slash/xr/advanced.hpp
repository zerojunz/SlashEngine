#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slash::xr {

inline constexpr std::size_t kOpenXrHandJointCount = 26U;

enum class HandSide : std::uint8_t { Left, Right };

struct HandJointPose {
    Vec3 position{0.0F, 0.0F, 0.0F};
    std::array<float, 4> orientation{0.0F, 0.0F, 0.0F, 1.0F};
    float radius = 0.01F;
    bool valid = false;
};

struct HandTrackingState {
    HandSide side = HandSide::Left;
    bool active = false;
    std::array<HandJointPose, kOpenXrHandJointCount> joints{};
    float pinch_strength = 0.0F;
    float grip_strength = 0.0F;
};

[[nodiscard]] float compute_hand_pinch_strength(const HandTrackingState& hand,
                                                float max_pinch_distance = 0.04F) noexcept;

struct EyeGazeState {
    bool valid = false;
    Vec3 origin{0.0F, 0.0F, 0.0F};
    Vec3 direction{0.0F, 0.0F, -1.0F};
    Vec2f screen_uv{0.5F, 0.5F};
    float confidence = 0.0F;
};

enum class PassthroughBlendMode : std::uint8_t { Opaque, AlphaBlend, Additive };

struct PassthroughConfig {
    bool enabled = false;
    PassthroughBlendMode blend_mode = PassthroughBlendMode::AlphaBlend;
    float opacity = 1.0F;
    bool edge_rendering = false;
    std::array<float, 4> edge_color{1.0F, 1.0F, 1.0F, 1.0F};
};

enum class VrsShadingRate : std::uint8_t { Rate1x1 = 0U, Rate2x2 = 1U, Rate4x4 = 2U };

struct VrsFoveationMap {
    std::uint32_t tiles_x = 0U;
    std::uint32_t tiles_y = 0U;
    std::vector<VrsShadingRate> rates;
};

[[nodiscard]] VrsFoveationMap build_vrs_foveation_map(std::uint32_t tiles_x, std::uint32_t tiles_y,
                                                      Vec2f gaze_uv, float inner_radius,
                                                      float mid_radius);

struct VisionOsTargetDescriptor {
    std::string bundle_identifier;
    std::string minimum_visionos = "2.0";
    bool supports_fully_immersed = true;
    bool supports_mixed_passthrough = true;
    bool supports_hand_tracking = true;
    bool supports_foveated_render = true;
};

[[nodiscard]] Result<void> validate_visionos_target(const VisionOsTargetDescriptor& desc);

inline constexpr std::uint32_t kConsolePluginAbiVersion = 1U;

enum class ConsolePlatformKind : std::uint8_t { Ps5, XboxSeries, Switch2 };

struct ConsoleSdkPluginManifest {
    ConsolePlatformKind platform = ConsolePlatformKind::Ps5;
    std::uint32_t abi_version = kConsolePluginAbiVersion;
    std::string plugin_name;
    std::string vendor_sdk_min_version;
    std::string fetcher_url;
    std::string archive_sha256;
    bool requires_nda_devkit = true;
    bool bundles_proprietary_headers = false;
};

[[nodiscard]] Result<void> validate_console_sdk_manifest(const ConsoleSdkPluginManifest& manifest);

}
