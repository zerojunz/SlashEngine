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
    bool default_compile_ok = false;
};

struct D3D12SmallTriangleCaps {
    bool has_native_device = false;
    bool has_dxil = false;
    bool has_shader_model_6_6 = false;
    bool has_int64_shader_ops = false;
    bool has_atomic_int64_on_descriptor_heap = false;
};

struct VulkanSmallTriangleRequest {
    bool uses_custom_options = false;
    bool has_api_1_2 = false;
    bool has_shader_int64 = false;
    bool has_shader_buffer_int64_atomics = false;
};

[[nodiscard]] constexpr bool
metal_small_triangle_atomics_supported(const MetalSmallTriangleCaps& caps) noexcept {
    if (!caps.has_native_device || !caps.has_msl || caps.is_simulator || !caps.os_supports_msl3 ||
        !caps.has_msl3_family || !caps.default_compile_ok) {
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

[[nodiscard]] constexpr bool
should_enable_vulkan_small_triangle_atomics(const VulkanSmallTriangleRequest& request) noexcept {
    return request.uses_custom_options && request.has_api_1_2 && request.has_shader_int64 &&
           request.has_shader_buffer_int64_atomics;
}

[[nodiscard]] void* small_triangle_vulkan_options() noexcept;

[[nodiscard]] bool metal_small_triangle_atomics_supported(SDL_GPUDevice* device) noexcept;

[[nodiscard]] bool supports_small_triangle_atomics(SDL_GPUDevice* device, Backend backend) noexcept;

}
