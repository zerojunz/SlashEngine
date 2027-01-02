#include "slash/xr/advanced.hpp"

#include <algorithm>
#include <cmath>

namespace slash::xr {

namespace {

constexpr std::size_t kThumbTipIndex = 5U;
constexpr std::size_t kIndexTipIndex = 10U;

[[nodiscard]] bool is_valid_sha256(std::string_view hex) noexcept {
    if (hex.size() != 64U) {
        return false;
    }
    return std::ranges::all_of(
        hex, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}

float compute_hand_pinch_strength(const HandTrackingState& hand,
                                  float max_pinch_distance) noexcept {
    if (!hand.active || !hand.joints[kThumbTipIndex].valid || !hand.joints[kIndexTipIndex].valid) {
        return 0.0F;
    }
    const float max_d = (std::isfinite(max_pinch_distance) && max_pinch_distance > 1.0e-4F)
                            ? max_pinch_distance
                            : 0.04F;
    const Vec3& a = hand.joints[kThumbTipIndex].position;
    const Vec3& b = hand.joints[kIndexTipIndex].position;
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
    const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);
    const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
    const auto d = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
    if (!std::isfinite(d)) {
        return 0.0F;
    }
    return std::clamp(1.0F - (d / max_d), 0.0F, 1.0F);
}

VrsFoveationMap build_vrs_foveation_map(std::uint32_t tiles_x, std::uint32_t tiles_y, Vec2f gaze_uv,
                                        float inner_radius, float mid_radius) {
    VrsFoveationMap map;
    map.tiles_x = std::clamp(tiles_x, 1U, 256U);
    map.tiles_y = std::clamp(tiles_y, 1U, 256U);
    map.rates.resize(static_cast<std::size_t>(map.tiles_x) * static_cast<std::size_t>(map.tiles_y),
                     VrsShadingRate::Rate4x4);

    const float gx = std::isfinite(gaze_uv.x) ? std::clamp(gaze_uv.x, 0.0F, 1.0F) : 0.5F;
    const float gy = std::isfinite(gaze_uv.y) ? std::clamp(gaze_uv.y, 0.0F, 1.0F) : 0.5F;
    const float r_in = (std::isfinite(inner_radius) && inner_radius > 0.0F) ? inner_radius : 0.2F;
    const float r_mid =
        std::max((std::isfinite(mid_radius) && mid_radius > 0.0F) ? mid_radius : 0.45F, r_in);

    const float inv_x = 1.0F / static_cast<float>(map.tiles_x);
    const float inv_y = 1.0F / static_cast<float>(map.tiles_y);
    for (std::uint32_t y = 0U; y < map.tiles_y; ++y) {
        const float v = (static_cast<float>(y) + 0.5F) * inv_y;
        const float dy = v - gy;
        for (std::uint32_t x = 0U; x < map.tiles_x; ++x) {
            const float u = (static_cast<float>(x) + 0.5F) * inv_x;
            const float dx = u - gx;
            const float d = std::sqrt(dx * dx + dy * dy);
            VrsShadingRate rate = VrsShadingRate::Rate4x4;
            if (d <= r_in) {
                rate = VrsShadingRate::Rate1x1;
            } else if (d <= r_mid) {
                rate = VrsShadingRate::Rate2x2;
            }
            map.rates[static_cast<std::size_t>(y) * static_cast<std::size_t>(map.tiles_x) +
                      static_cast<std::size_t>(x)] = rate;
        }
    }
    return map;
}

Result<void> validate_visionos_target(const VisionOsTargetDescriptor& desc) {
    if (desc.bundle_identifier.empty() || desc.bundle_identifier.find('.') == std::string::npos) {
        return make_error(ErrorCode::InvalidArgument,
                          "visionOS bundle_identifier must be reverse-DNS");
    }
    if (desc.minimum_visionos.empty()) {
        return make_error(ErrorCode::InvalidArgument, "minimum_visionos must not be empty");
    }
    return {};
}

Result<void> validate_console_sdk_manifest(const ConsoleSdkPluginManifest& manifest) {
    if (manifest.abi_version != kConsolePluginAbiVersion) {
        return make_error(ErrorCode::InvalidArgument, "unsupported console plugin ABI version");
    }
    if (manifest.bundles_proprietary_headers) {
        return make_error(
            ErrorCode::PermissionDenied,
            "NDA violation: console plugin manifest must not bundle proprietary SDK headers");
    }
    if (!manifest.requires_nda_devkit) {
        return make_error(ErrorCode::InvalidArgument,
                          "console SDK plugins must declare requires_nda_devkit = true");
    }
    if (manifest.plugin_name.empty() || manifest.vendor_sdk_min_version.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "console plugin_name and vendor_sdk_min_version are required");
    }
    if (!manifest.fetcher_url.starts_with("https://")) {
        return make_error(ErrorCode::InvalidArgument,
                          "console vendor SDK fetcher_url must use https://");
    }
    if (!is_valid_sha256(manifest.archive_sha256)) {
        return make_error(ErrorCode::InvalidArgument,
                          "console SDK archive_sha256 must be 64 lowercase hex characters");
    }
    return {};
}

}
