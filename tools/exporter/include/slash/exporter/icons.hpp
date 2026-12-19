#pragma once

#include "slash/core/result.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/render/device.hpp"
#include "slash/runtime/project.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

using Rgb = std::array<std::uint8_t, 3>;

struct IconSettings {
    render::Image icon;
    std::optional<render::Image> android_foreground;
    std::optional<render::Image> android_background_image;
    Rgb android_background{255, 255, 255};
    Rgb opaque_background{255, 255, 255};
};

struct IconFile {
    std::string path;
    std::string bytes;
};

[[nodiscard]] Result<std::vector<IconFile>> platform_icons(std::string_view platform,
                                                           const IconSettings& settings);

[[nodiscard]] Result<std::string> encode_icns(const render::Image& icon);
[[nodiscard]] Result<std::string> encode_ico(const render::Image& icon);
[[nodiscard]] render::Image macos_icon(const render::Image& icon);
[[nodiscard]] render::Image flatten_icon(const render::Image& icon, Rgb background);

[[nodiscard]] std::optional<Rgb> parse_color(std::string_view text);

struct IconProblem {
    std::string file;
    std::string path;
    std::string message;
};

[[nodiscard]] std::vector<IconProblem> check_icons(const std::filesystem::path& project_dir,
                                                   const runtime::Project& project,
                                                   const std::vector<const Preset*>& presets);

struct PresetIcons {
    IconSettings settings;
    std::string source;
};
[[nodiscard]] Result<PresetIcons> preset_icons(const std::filesystem::path& project_dir,
                                               const runtime::Project& project,
                                               const Preset& preset);

}
