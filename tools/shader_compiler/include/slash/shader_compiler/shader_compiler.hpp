#pragma once

#include "slash/core/result.hpp"
#include "slash/render/shader.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace slash::shader_compiler {

struct CompileOptions {
    bool optimize = true;
};

[[nodiscard]] Result<render::CompiledShader> compile(const render::ShaderSource& source);
[[nodiscard]] Result<render::CompiledShader> compile_with(const render::ShaderSource& source,
                                                          CompileOptions options);
[[nodiscard]] std::vector<std::uint32_t> optimize_spirv(std::vector<std::uint32_t> spirv);
[[nodiscard]] std::string validate_spirv(std::span<const std::uint32_t> spirv);

namespace detail {
[[nodiscard]] std::vector<std::uint32_t> select_cpu_module(std::vector<std::uint32_t> original,
                                                           std::vector<std::uint32_t> candidate);
}

struct Wrapped {
    std::string gpu;
    std::string cpu_vertex;
    std::string cpu_fragment;
    std::string cpu_light;
};
[[nodiscard]] Wrapped wrap(const render::ShaderSource& source);

void install();

}
