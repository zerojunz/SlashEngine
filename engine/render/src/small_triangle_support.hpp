#pragma once

#include "slash/render/device.hpp"

#include <SDL3/SDL_gpu.h>

namespace slash::render::detail {

struct MetalSmallTriangleCaps {
    bool has_native_device = false;
    bool has_msl = false;
    bool is_macos = false;
    bool is_ios = false;
    bool is_simulator = false;
    bool os_supports_msl3 = false;
    bool has_msl3_family = false;
    bool has_apple8_family = false;
    bool has_apple9_family = false;
};

struct D3D12SmallTriangleCaps {
    bool has_native_device = false;
    bool has_dxil = false;
    bool has_shader_model_6_6 = false;
    bool has_int64_shader_ops = false;
    bool has_atomic_int64_on_descriptor_heap = false;
};

[[nodiscard]] constexpr bool
metal_small_triangle_atomics_supported(const MetalSmallTriangleCaps& caps) noexcept {
    if (!caps.has_native_device || !caps.has_msl || caps.is_simulator || !caps.os_supports_msl3 ||
        !caps.has_msl3_family) {
        return false;
    }
    if (caps.is_macos) {
        return caps.has_apple8_family || caps.has_apple9_family;
    }
    if (caps.is_ios) {
        return caps.has_apple9_family;
    }
    return false;
}

[[nodiscard]] constexpr bool
d3d12_small_triangle_atomics_supported(const D3D12SmallTriangleCaps& caps) noexcept {
    return caps.has_native_device && caps.has_dxil && caps.has_shader_model_6_6 &&
           caps.has_int64_shader_ops && caps.has_atomic_int64_on_descriptor_heap;
}

[[nodiscard]] bool metal_small_triangle_atomics_supported(SDL_GPUDevice* device) noexcept;

[[nodiscard]] bool supports_small_triangle_atomics(SDL_GPUDevice* device, Backend backend) noexcept;

}
