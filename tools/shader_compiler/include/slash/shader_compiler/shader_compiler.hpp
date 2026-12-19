#pragma once

#include "slash/core/result.hpp"
#include "slash/render/shader.hpp"

#include <string>

namespace slash::shader_compiler {

[[nodiscard]] Result<render::CompiledShader> compile(const render::ShaderSource& source);

struct Wrapped {
    std::string gpu;
    std::string cpu_vertex;
    std::string cpu_fragment;
    std::string cpu_light;
};
[[nodiscard]] Wrapped wrap(const render::ShaderSource& source);

void install();

}
