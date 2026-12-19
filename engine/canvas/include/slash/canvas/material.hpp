// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/material.hpp"
#include "slash/render/shader.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::canvas {

inline constexpr std::string_view kMaterialSuffix = ".material.json";
inline constexpr std::string_view kShaderSuffix = ".hlsl";

inline constexpr double kMaterialTimeWrap = 3600.0;

struct MaterialParam {
    std::string type = "float";
    std::array<float, 4> value{};
    std::string texture;
    bool repeat = false;
    std::string filter = "inherit";
    std::optional<double> min;
    std::optional<double> max;
    bool source_color = false;
    std::optional<std::uint32_t> slot;
};

struct SpatialModes {
    render::BlendMode blend = render::BlendMode::Mix;
    render::CullMode cull = render::CullMode::Back;
    bool unshaded = false;
    bool fog_disabled = false;
    bool shadows_disabled = false;
    bool world_vertex_coords = false;

    bool operator==(const SpatialModes&) const = default;
};

struct CanvasMaterial {
    render::ShaderType shader_type = render::ShaderType::Canvas;
    SpatialModes modes;
    render::BlendMode blend = render::BlendMode::Mix;
    render::LightMode light_mode = render::LightMode::Normal;
    std::map<std::string, MaterialParam, std::less<>> params;
    render::MaterialProgram program;
    std::optional<std::uint32_t> time_constant;
    std::string shader;
    std::shared_ptr<const render::CompiledShader> compiled;
};

[[nodiscard]] json::Value material_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_material(const json::Value& doc);

[[nodiscard]] Result<CanvasMaterial> parse_material(const json::Value& doc);

[[nodiscard]] Result<void> read_param_value(const json::Value& value, MaterialParam& param);

[[nodiscard]] render::ShaderSource shader_source(const CanvasMaterial& material, std::string code);

[[nodiscard]] Result<std::shared_ptr<const render::CompiledShader>>
compile_material_shader(const CanvasMaterial& material, const world::FileReader& read);

[[nodiscard]] std::vector<json::ValidationError>
check_material_shader(const json::Value& doc, const world::FileReader& read);

struct ShaderTargets {
    bool spirv = true;
    bool msl = true;
    bool glsl = true;
    bool wgsl = true;
    bool hlsl = true;
};

[[nodiscard]] json::Value compiled_shader_json(const render::CompiledShader& shader,
                                               const ShaderTargets& targets = {});

struct MaterialTextureRef {
    std::string path;
    bool repeat = false;
    std::string filter = "inherit";
};

struct MaterialInstance {
    render::BlendMode blend = render::BlendMode::Mix;
    render::LightMode light_mode = render::LightMode::Normal;
    render::MaterialProgram program;
    std::array<MaterialTextureRef, render::kMaterialTextureSlots - 1> textures;
    render::ShaderType shader_type = render::ShaderType::Canvas;
    SpatialModes modes;
    std::array<MaterialTextureRef, render::kSpatialShaderTextures> spatial_textures;
    std::string shader;
    std::shared_ptr<const render::CompiledShader> compiled;
};

[[nodiscard]] Result<MaterialInstance> instantiate(const CanvasMaterial& material,
                                                   const std::map<std::string, json::Value>& params,
                                                   double time,
                                                   std::string* failed_param = nullptr);

struct PixelInputs {
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, 2> frag_coord{};
};

using ImageSource = std::function<Result<const render::Image*>(const std::string& path)>;

[[nodiscard]] Result<std::vector<std::array<float, 4>>>
evaluate(const MaterialInstance& instance, const std::string& texture, render::Filter filter,
         const PixelInputs& inputs, std::span<const std::array<float, 2>> uvs,
         const ImageSource& images);

}
