#pragma once

#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class ShaderId : std::uint32_t { None = 0 };

enum class ShaderType : std::uint8_t { Canvas, Spatial, Compositor };

inline constexpr std::uint32_t kSpatialShaderTextures = 5;

struct ShaderStage {
    std::vector<std::uint32_t> spirv;
    std::string msl;
    std::string wgsl;
    std::string hlsl;
    std::string glsl;

    bool operator==(const ShaderStage&) const = default;
};

struct CompiledShader {
    ShaderType type = ShaderType::Canvas;
    std::vector<std::uint32_t> spirv_vertex;
    std::vector<std::uint32_t> spirv_fragment;
    std::vector<std::uint32_t> spirv_compute;
    std::string msl_vertex;
    std::string msl_fragment;
    std::string msl_compute;
    std::string glsl_vertex;
    std::string glsl_fragment;
    std::string wgsl_vertex;
    std::string wgsl_fragment;
    std::string wgsl_compute;
    std::string hlsl;
    std::vector<std::uint32_t> cpu_vertex;
    std::vector<std::uint32_t> cpu_fragment;
    std::vector<std::uint32_t> cpu_compute;
    bool normal_map_used = false;
    bool specular_used = false;
    ShaderStage clustered;
    ShaderStage normal_roughness;
    ShaderStage motion;
    bool alpha_used = false;
    bool alpha_scissor_used = false;
    bool vertex_used = false;
    bool light_used = false;
    std::vector<std::uint32_t> cpu_light;
    [[nodiscard]] bool shadows_used() const { return vertex_used || alpha_scissor_used; }
    std::string hlsl_vertex;
    ShaderStage motion_vertex;
    ShaderStage shadow_vertex;
    ShaderStage shadow;
    std::uint8_t compositor_outputs = 1;
    bool compositor_compute = false;

    bool operator==(const CompiledShader&) const = default;
};

inline constexpr std::uint32_t kShaderTimeConstant = 31;

inline constexpr std::uint32_t kShaderWindConstant = 30;

struct ShaderSource {
    std::string path;
    std::string code;
    ShaderType type = ShaderType::Canvas;
    struct Param {
        std::string name;
        std::uint32_t components = 1;
        std::uint32_t slot = 0;
        bool source_color = false;

        bool operator==(const Param&) const = default;
    };
    std::vector<Param> params;
    bool world_vertex_coords = false;

    bool operator==(const ShaderSource&) const = default;
};

[[nodiscard]] bool shader_name_reserved(std::string_view name,
                                        ShaderType type = ShaderType::Canvas);

using ShaderCompiler = std::function<Result<CompiledShader>(const ShaderSource& source)>;

void set_shader_compiler(ShaderCompiler compiler);
[[nodiscard]] bool has_shader_compiler();

[[nodiscard]] Result<std::shared_ptr<const CompiledShader>>
compile_shader(const ShaderSource& source);

namespace cpu_shader {

inline constexpr std::uint32_t kVertex = 0;
inline constexpr std::uint32_t kUv = 1;
inline constexpr std::uint32_t kColor = 2;
inline constexpr std::uint32_t kFragCoord = 3;
inline constexpr std::uint32_t kTextureColor = 4;
inline constexpr std::uint32_t kNormalTexel = 5;
inline constexpr std::uint32_t kSpecular = 6;
inline constexpr std::uint32_t kOutColor = 0;
inline constexpr std::uint32_t kOutNormalMap = 1;
inline constexpr std::uint32_t kOutSpecular = 2;
inline constexpr std::size_t kConstants = 32;
inline constexpr std::size_t kUniformBytes = (kConstants + 1) * 16;

}

namespace cpu_spatial {

inline constexpr std::uint32_t kWorld = 0;
inline constexpr std::uint32_t kNormal = 1;
inline constexpr std::uint32_t kTangent = 2;
inline constexpr std::uint32_t kBinormal = 3;
inline constexpr std::uint32_t kUv = 4;
inline constexpr std::uint32_t kVertexColor = 5;
inline constexpr std::uint32_t kFragCoord = 6;
inline constexpr std::uint32_t kOutAlbedo = 0;
inline constexpr std::uint32_t kOutMaterial = 1;
inline constexpr std::uint32_t kOutEmission = 2;
inline constexpr std::uint32_t kOutNormal = 3;

inline constexpr std::uint32_t kCornerPosition = 0;
inline constexpr std::uint32_t kCornerNormal = 1;
inline constexpr std::uint32_t kCornerTangent = 2;
inline constexpr std::uint32_t kCornerUv = 3;
inline constexpr std::uint32_t kCornerColor = 4;
inline constexpr std::uint32_t kCornerOutWorld = 0;
inline constexpr std::uint32_t kCornerOutNormal = 1;
inline constexpr std::uint32_t kCornerOutTangent = 2;
inline constexpr std::uint32_t kCornerOutBinormal = 3;
inline constexpr std::uint32_t kCornerOutUv = 4;
inline constexpr std::uint32_t kCornerOutColor = 5;

inline constexpr std::uint32_t kLightNormal = 7;
inline constexpr std::uint32_t kLightToward = 8;
inline constexpr std::uint32_t kLightView = 9;
inline constexpr std::uint32_t kLightColor = 10;
inline constexpr std::uint32_t kLightAlbedo = 11;
inline constexpr std::uint32_t kLightDiffuse = 12;
inline constexpr std::uint32_t kLightSpecular = 13;
inline constexpr std::uint32_t kOutDiffuse = 0;
inline constexpr std::uint32_t kOutSpecular = 1;

}

struct SpatialUniforms {
    std::array<std::array<float, 4>, cpu_shader::kConstants> constants{};
    std::array<float, 16> model{};
    std::array<float, 16> view{};
    std::array<float, 16> inv_view{};
    std::array<float, 16> projection{};
    std::array<float, 16> inv_projection{};
    std::array<float, 4> viewport{};
    std::array<float, 16> normal_model{};
    std::array<float, 16> previous_model{};
};
static_assert(sizeof(SpatialUniforms) == 976);

class ShaderVm {
public:
    using Float4 = std::array<float, 4>;
    static constexpr std::size_t kLanes = 4;
    static constexpr std::size_t kLocations = 16;
    static constexpr std::uint64_t kMaxSteps = std::uint64_t{1} << 22;

    struct Textures {
        std::function<Float4(std::uint32_t binding, float u, float v)> sample;
        std::function<Float4(std::uint32_t binding, std::int32_t x, std::int32_t y)> fetch;
        std::function<std::array<std::uint32_t, 2>(std::uint32_t binding)> size;
        std::function<std::array<std::uint32_t, 2>(std::uint32_t binding)> storage_size;
        std::function<void(std::uint32_t binding, std::int32_t x, std::int32_t y,
                           const Float4& value)>
            store;
    };

    struct Lanes {
        std::array<std::array<Float4, kLocations>, kLanes> inputs{};
        std::array<std::array<Float4, kLocations>, kLanes> outputs{};
        std::uint32_t count = 1;
        bool quad = false;
        std::array<bool, kLanes> discarded{};
    };

    [[nodiscard]] static Result<ShaderVm> load(std::span<const std::uint32_t> words);

    void run(Lanes& lanes, std::span<const std::span<const std::byte>> uniforms,
             const Textures& textures);

    void run_compute(const std::array<std::array<std::uint32_t, 3>, kLanes>& ids,
                     std::uint32_t count, std::span<const std::span<const std::byte>> uniforms,
                     const Textures& textures);

    ShaderVm();
    ShaderVm(const ShaderVm& other);
    ShaderVm& operator=(const ShaderVm& other);
    ShaderVm(ShaderVm&&) noexcept;
    ShaderVm& operator=(ShaderVm&&) noexcept;
    ~ShaderVm();

    struct Module;

private:
    std::unique_ptr<Module> module_;
};

}
