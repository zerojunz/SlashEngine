#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

[[nodiscard]] std::span<const render::TextureFormat> platform_formats(std::string_view platform);

[[nodiscard]] std::vector<render::TextureFormat> shipped_formats(std::string_view mode,
                                                                 std::string_view platform);

[[nodiscard]] std::string form_problem(const render::Image& image, render::TextureFormat format);

struct TextureForm {
    render::TextureFormat format = render::TextureFormat::Rgba8;
    std::string ktx2;
    bool cached = false;
};

struct TextureFormOptions {
    bool srgb = false;
    render::MipMode mip_mode = render::MipMode::Linear;
};

[[nodiscard]] Result<TextureForm>
texture_form(std::string_view texture, const render::Image& image, render::TextureFormat format,
             const std::string& library_dir,
             std::optional<TextureFormOptions> options = std::nullopt);

[[nodiscard]] Result<std::optional<int>> form_psnr(const render::Image& image,
                                                   const TextureForm& form);

[[nodiscard]] Result<json::Value> describe_texture_forms(const std::string& project_dir,
                                                         std::span<const std::string> platforms,
                                                         std::span<const std::string> paths,
                                                         const std::string& library_dir);

}
