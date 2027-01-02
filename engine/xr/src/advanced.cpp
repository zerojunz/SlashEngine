#include "slash/xr/advanced.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace slash::xr {

namespace {

constexpr std::size_t kThumbTipIndex = 5U;
constexpr std::size_t kIndexTipIndex = 10U;

[[nodiscard]] bool is_ascii_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

[[nodiscard]] bool is_ascii_alnum(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_ascii_digit(c);
}

[[nodiscard]] bool is_valid_sha256(std::string_view hex) noexcept {
    if (hex.size() != 64U) {
        return false;
    }
    return std::ranges::all_of(hex,
                               [](char c) { return is_ascii_digit(c) || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool is_valid_reverse_dns(std::string_view id) noexcept {
    if (id.empty()) {
        return false;
    }
    std::size_t label_count = 0U;
    std::size_t pos = 0U;
    while (pos <= id.size()) {
        const std::size_t dot = id.find('.', pos);
        const std::size_t end = (dot == std::string_view::npos) ? id.size() : dot;
        const std::string_view label = id.substr(pos, end - pos);
        if (label.empty() || label.front() == '-' || label.back() == '-') {
            return false;
        }
        for (const char c : label) {
            if (!is_ascii_alnum(c) && c != '-') {
                return false;
            }
        }
        ++label_count;
        if (dot == std::string_view::npos) {
            break;
        }
        pos = dot + 1U;
    }
    return label_count >= 2U;
}

[[nodiscard]] bool is_valid_dotted_version(std::string_view version) noexcept {
    if (version.empty()) {
        return false;
    }
    bool any_nonzero = false;
    std::size_t part_count = 0U;
    std::size_t pos = 0U;
    while (pos <= version.size()) {
        const std::size_t dot = version.find('.', pos);
        const std::size_t end = (dot == std::string_view::npos) ? version.size() : dot;
        const std::string_view part = version.substr(pos, end - pos);
        if (part.empty() || part.size() > 8U) {
            return false;
        }
        for (const char c : part) {
            if (!is_ascii_digit(c)) {
                return false;
            }
            if (c != '0') {
                any_nonzero = true;
            }
        }
        ++part_count;
        if (dot == std::string_view::npos) {
            break;
        }
        pos = dot + 1U;
    }
    return part_count >= 1U && part_count <= 4U && any_nonzero;
}

[[nodiscard]] bool is_valid_plugin_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 128U) {
        return false;
    }
    if (name.front() == '-' || name.front() == '.' || name.back() == '.') {
        return false;
    }
    if (name.find("..") != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(
        name, [](char c) { return is_ascii_alnum(c) || c == '-' || c == '_' || c == '.'; });
}

[[nodiscard]] bool is_valid_https_url(std::string_view url) noexcept {
    constexpr std::string_view kPrefix = "https://";
    if (!url.starts_with(kPrefix)) {
        return false;
    }
    for (const char c : url) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc <= 0x20U || uc >= 0x7FU) {
            return false;
        }
    }
    const std::string_view rest = url.substr(kPrefix.size());
    const std::size_t slash = rest.find_first_of("/?#");
    const std::string_view authority =
        (slash == std::string_view::npos) ? rest : rest.substr(0U, slash);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return false;
    }
    const std::size_t colon = authority.rfind(':');
    const std::string_view host =
        (colon == std::string_view::npos) ? authority : authority.substr(0U, colon);
    if (host.empty() || host.front() == '.' || host.back() == '.' ||
        host.find("..") != std::string_view::npos) {
        return false;
    }
    if (colon != std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1U);
        if (port.empty() || port.size() > 5U || !std::ranges::all_of(port, is_ascii_digit)) {
            return false;
        }
    }
    return std::ranges::all_of(host,
                               [](char c) { return is_ascii_alnum(c) || c == '-' || c == '.'; });
}

[[nodiscard]] bool is_valid_console_platform(ConsolePlatformKind kind) noexcept {
    switch (kind) {
    case ConsolePlatformKind::Ps5:
    case ConsolePlatformKind::XboxSeries:
    case ConsolePlatformKind::Switch2:
        return true;
    }
    return false;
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
    const double ax = a.x;
    const double ay = a.y;
    const double az = a.z;
    const double bx = b.x;
    const double by = b.y;
    const double bz = b.z;
    const double dx = ax - bx;
    const double dy = ay - by;
    const double dz = az - bz;
    const double dist = std::hypot(dx, std::hypot(dy, dz));
    if (!std::isfinite(dist)) {
        return 0.0F;
    }
    const double ratio = dist / static_cast<double>(max_d);
    if (!std::isfinite(ratio)) {
        return 0.0F;
    }
    const auto clamped = static_cast<float>(std::clamp(1.0 - ratio, 0.0, 1.0));
    return clamped;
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
    const float r_in = (std::isfinite(inner_radius) && inner_radius >= 0.0F) ? inner_radius : 0.2F;
    const float r_mid =
        std::max((std::isfinite(mid_radius) && mid_radius >= 0.0F) ? mid_radius : 0.45F, r_in);

    const float inv_x = 1.0F / static_cast<float>(map.tiles_x);
    const float inv_y = 1.0F / static_cast<float>(map.tiles_y);
    for (std::uint32_t y = 0U; y < map.tiles_y; ++y) {
        const float v = (static_cast<float>(y) + 0.5F) * inv_y;
        const float dy = v - gy;
        for (std::uint32_t x = 0U; x < map.tiles_x; ++x) {
            const float u = (static_cast<float>(x) + 0.5F) * inv_x;
            const float dx = u - gx;
            const float d = std::hypot(dx, dy);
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
    if (!is_valid_reverse_dns(desc.bundle_identifier)) {
        return make_error(ErrorCode::InvalidArgument,
                          "visionOS bundle_identifier must be valid reverse-DNS");
    }
    if (!is_valid_dotted_version(desc.minimum_visionos)) {
        return make_error(ErrorCode::InvalidArgument,
                          "minimum_visionos must be a valid positive numeric version");
    }
    return {};
}

Result<void> validate_console_sdk_manifest(const ConsoleSdkPluginManifest& manifest) {
    if (!is_valid_console_platform(manifest.platform)) {
        return make_error(ErrorCode::InvalidArgument, "unsupported console platform kind");
    }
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
    if (!is_valid_plugin_name(manifest.plugin_name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "console plugin_name must be a safe non-empty identifier");
    }
    if (!is_valid_dotted_version(manifest.vendor_sdk_min_version)) {
        return make_error(ErrorCode::InvalidArgument,
                          "console vendor_sdk_min_version must be a valid positive version");
    }
    if (!is_valid_https_url(manifest.fetcher_url)) {
        return make_error(ErrorCode::InvalidArgument,
                          "console vendor SDK fetcher_url must be a valid https:// URL");
    }
    if (!is_valid_sha256(manifest.archive_sha256)) {
        return make_error(ErrorCode::InvalidArgument,
                          "console SDK archive_sha256 must be 64 lowercase hex characters");
    }
    return {};
}

}
