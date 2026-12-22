#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace slash::render::detail {

using render::kMaxTextureSize;
inline constexpr std::size_t kMaxFrameVertices = std::size_t{1} << 22;

[[nodiscard]] Result<void> check_texture_desc(const TextureDesc& desc);
[[nodiscard]] Result<void> check_pixels(const TextureDesc& desc,
                                        std::span<const std::uint8_t> texels, bool allow_empty);
[[nodiscard]] Result<void> check_texture_region(const TextureDesc& desc, std::uint32_t x,
                                                std::uint32_t y, std::uint32_t width,
                                                std::uint32_t height,
                                                std::span<const std::uint8_t> texels);
[[nodiscard]] Result<void> check_vertices(std::span<const Vertex2D> vertices, std::size_t in_frame);
[[nodiscard]] Error unknown_texture(TextureId texture);
[[nodiscard]] Error unknown_shader(ShaderId shader);
[[nodiscard]] Result<void> check_compiled_shader(const CompiledShader& shader, Backend backend);
[[nodiscard]] Error unknown_particles(ParticlesId particles);
[[nodiscard]] Result<void> check_particle_amount(std::uint32_t amount, std::uint32_t trail);
[[nodiscard]] Result<void> check_particle_process(const ParticleProcess& process,
                                                  std::span<const ParticleStep> steps,
                                                  std::span<const ParticleShape> shapes);
[[nodiscard]] Result<void> check_particle_amount_3d(std::uint32_t amount);
[[nodiscard]] Result<void> check_particle_process_3d(const ParticleProcess3D& process,
                                                     std::span<const ParticleStep3D> steps);
[[nodiscard]] Result<void> check_particle_mesh(std::size_t amount, std::size_t corners,
                                               std::size_t mesh_vertices);
[[nodiscard]] Result<void> check_particle_chain(std::span<const ParticleRun> chain,
                                                const std::function<bool(ParticlesId)>& known);
[[nodiscard]] Result<void> check_particle_draw(const ParticleDraw& look, std::uint32_t amount,
                                               std::uint32_t trail, std::size_t in_frame);
[[nodiscard]] Error not_a_render_target(TextureId texture);
[[nodiscard]] Error target_in_use(TextureId texture);
[[nodiscard]] Error no_frame(std::string_view call);
[[nodiscard]] Error frame_in_progress(std::string_view call);
[[nodiscard]] std::array<std::uint8_t, 4> to_rgba8(const Color& color);

template <typename Known>
[[nodiscard]] Result<void> check_texture_use(TextureId texture, TextureId target,
                                             const Known& known) {
    if (texture == TextureId::None) {
        return {};
    }
    if (!known(texture)) {
        return unknown_texture(texture);
    }
    if (texture == target) {
        return target_in_use(texture);
    }
    return {};
}

[[nodiscard]] constexpr std::array<std::int32_t, 4>
clamp_scissor(const std::array<std::int32_t, 4>& rect, std::uint32_t target_w,
              std::uint32_t target_h) noexcept {
    const std::int64_t tw = target_w;
    const std::int64_t th = target_h;
    const std::int64_t x0 = std::clamp<std::int64_t>(rect[0], 0, tw);
    const std::int64_t y0 = std::clamp<std::int64_t>(rect[1], 0, th);
    const std::int64_t x1 =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(rect[0]) + rect[2], 0, tw);
    const std::int64_t y1 =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(rect[1]) + rect[3], 0, th);
    if (x1 <= x0 || y1 <= y0) {
        return {0, 0, 0, 0};
    }
    return {static_cast<std::int32_t>(x0), static_cast<std::int32_t>(y0),
            static_cast<std::int32_t>(x1 - x0), static_cast<std::int32_t>(y1 - y0)};
}

template <typename Known, typename KnownShader>
[[nodiscard]] Result<void> check_material(const Material& material, TextureId target,
                                          const Known& known, const KnownShader& known_shader) {
    if (material.scissor) {
        const auto& rect = *material.scissor;
        if (rect[2] < 0 || rect[3] < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scissor rectangle's width and height are 0 or more");
        }
    }
    const DistanceField& field = material.field;
    if (!(field.pixel_range >= 0.0F) || !(field.outline >= 0.0F) ||
        !std::isfinite(field.pixel_range) || !std::isfinite(field.outline)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a distance field's pixel range and outline are 0 or more");
    }
    if (field.pixel_range > 0.0F && !material.program.code.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a material with a program can't draw a distance field too");
    }
    if (material.coverage && field.pixel_range > 0.0F) {
        return make_error(ErrorCode::InvalidArgument,
                          "a coverage material can't draw a distance field too");
    }
    if (material.coverage && !material.program.code.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a material with a program can't use coverage sampling");
    }
    if (material.shader != ShaderId::None) {
        if (!known_shader(material.shader)) {
            return unknown_shader(material.shader);
        }
        if (material.coverage) {
            return make_error(ErrorCode::InvalidArgument,
                              "a material with a shader can't use coverage sampling");
        }
        if (!material.program.code.empty() || field.pixel_range > 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "a material with a shader has no program or distance field");
        }
        if (material.program.constants.size() > kMaxConstants) {
            return make_error(ErrorCode::InvalidArgument, "a shader reads at most " +
                                                              std::to_string(kMaxConstants) +
                                                              " constants");
        }
    }
    if (material.program.constants.size() > kMaxConstants) {
        return make_error(ErrorCode::InvalidArgument,
                          "a material program has at most " + std::to_string(kMaxConstants) +
                              " constants, not " +
                              std::to_string(material.program.constants.size()));
    }
    if (!material.program.code.empty()) {
        if (auto checked = check_program(material.program); !checked) {
            return checked;
        }
    }
    for (const MaterialTexture& slot : material.textures) {
        if (auto checked = check_texture_use(slot.texture, target, known); !checked) {
            return checked;
        }
    }
    if (auto checked = check_texture_use(material.shading.normal_map, target, known); !checked) {
        return checked;
    }
    return check_texture_use(material.shading.specular_map, target, known);
}

template <typename Known>
[[nodiscard]] Result<void> check_lighting_textures(const Lighting& lighting, const Known& known) {
    for (const TextureId texture : {lighting.atlas, lighting.shadow_map}) {
        if (texture != TextureId::None && !known(texture)) {
            return unknown_texture(texture);
        }
    }
    return {};
}

template <typename Known, typename Size>
[[nodiscard]] Result<void> check_lighting(const Lighting& lighting, TextureId target,
                                          const Known& known, const Size& size) {
    if (lighting.lights.size() > kMaxLights) {
        return make_error(ErrorCode::InvalidArgument,
                          "a frame takes up to " + std::to_string(kMaxLights) + " lights, not " +
                              std::to_string(lighting.lights.size()));
    }
    for (std::size_t i = 0; i < lighting.lights.size(); ++i) {
        const Light& light = lighting.lights[i];
        if (light.blend != BlendMode::Add && light.blend != BlendMode::Sub &&
            light.blend != BlendMode::Mix) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) + " blends with " +
                                  std::string(blend_mode_name(light.blend)) +
                                  "; lights add, sub or mix");
        }
        if (light.shadow_row >= 0 && (!(light.shadow_far > 0.0F) || !(light.shadow_span > 0.0F))) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) +
                                  " has shadows, so its shadow_far and shadow_span are above 0");
        }
    }
    for (const TextureId texture : {lighting.atlas, lighting.shadow_map}) {
        if (auto checked = check_texture_use(texture, target, known); !checked) {
            return checked;
        }
    }
    for (std::size_t i = 0; i < lighting.lights.size(); ++i) {
        const std::int32_t row = lighting.lights[i].shadow_row;
        if (row < 0) {
            continue;
        }
        if (lighting.shadow_map == TextureId::None) {
            return make_error(ErrorCode::InvalidArgument, "light " + std::to_string(i) +
                                                              " has shadows but the frame has no "
                                                              "shadow map");
        }
        const auto [width, height] = size(lighting.shadow_map);
        if (width != kShadowMapWidth || static_cast<std::uint32_t>(row) >= height) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) + "'s shadow row " +
                                  std::to_string(row) + " is outside the " + std::to_string(width) +
                                  "x" + std::to_string(height) + " shadow map, which is " +
                                  std::to_string(kShadowMapWidth) + " texels wide");
        }
    }
    return {};
}

}
