#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "small_triangle_support.hpp"

#include "native.hpp"

#include <cstring>

#if defined(_WIN32) && defined(SLASH_HAS_D3D12_INT64_ATOMICS_SDK) &&                               \
    SLASH_HAS_D3D12_INT64_ATOMICS_SDK
#include <d3d12.h>
#endif

#if !defined(__EMSCRIPTEN__)
extern "C" {
bool SDL_SlashGPUBufferInt64Atomics(SDL_GPUDevice* device);
}
#endif

namespace slash::render::detail {
namespace {

bool supports_vulkan_small_triangle_atomics(SDL_GPUDevice* device) noexcept {
#if !defined(__EMSCRIPTEN__)
    if ((SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) == 0) {
        return false;
    }
    void* instance = nullptr;
    void* physical = nullptr;
    void* logical = nullptr;
    void* queue = nullptr;
    Uint32 family = 0;
    if (!SDL_SlashGPUNativeDevice(device, &instance, &physical, &logical, &queue, &family) ||
        physical == nullptr || logical == nullptr) {
        return false;
    }
    return SDL_SlashGPUBufferInt64Atomics(device);
#else
    (void)device;
    return false;
#endif
}

bool supports_d3d12_small_triangle_atomics(SDL_GPUDevice* device) noexcept {
#if defined(_WIN32) && defined(SLASH_HAS_D3D12_INT64_ATOMICS_SDK) &&                               \
    SLASH_HAS_D3D12_INT64_ATOMICS_SDK
    const bool has_dxil = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_DXIL) != 0;
    if (!has_dxil) {
        return false;
    }
    void* instance = nullptr;
    void* physical = nullptr;
    void* logical = nullptr;
    void* queue = nullptr;
    Uint32 family = 0;
    if (!SDL_SlashGPUNativeDevice(device, &instance, &physical, &logical, &queue, &family) ||
        logical == nullptr) {
        return false;
    }
    auto* d3d12 = static_cast<ID3D12Device*>(logical);
    D3D12_FEATURE_DATA_SHADER_MODEL shader_model{};
    shader_model.HighestShaderModel = D3D_SHADER_MODEL_6_6;
    const bool has_shader_model_6_6 =
        SUCCEEDED(d3d12->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model,
                                             sizeof(shader_model))) &&
        shader_model.HighestShaderModel >= D3D_SHADER_MODEL_6_6;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
    const bool has_int64_shader_ops =
        SUCCEEDED(d3d12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1,
                                             sizeof(options1))) &&
        options1.Int64ShaderOps != FALSE;
    D3D12_FEATURE_DATA_D3D12_OPTIONS11 options11{};
    const bool has_atomic_int64_on_descriptor_heap =
        SUCCEEDED(d3d12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS11, &options11,
                                             sizeof(options11))) &&
        options11.AtomicInt64OnDescriptorHeapResourceSupported != FALSE;
    return d3d12_small_triangle_atomics_supported(D3D12SmallTriangleCaps{
        .has_native_device = true,
        .has_dxil = has_dxil,
        .has_shader_model_6_6 = has_shader_model_6_6,
        .has_int64_shader_ops = has_int64_shader_ops,
        .has_atomic_int64_on_descriptor_heap = has_atomic_int64_on_descriptor_heap,
    });
#else
    (void)device;
    return false;
#endif
}

}

bool supports_small_triangle_atomics(SDL_GPUDevice* device, Backend backend) noexcept {
    if (device == nullptr) {
        return false;
    }
    const char* driver = SDL_GetGPUDeviceDriver(device);
    if (driver == nullptr) {
        return false;
    }
    switch (backend) {
    case Backend::Metal:
        return std::strcmp(driver, "metal") == 0 && metal_small_triangle_atomics_supported(device);
    case Backend::Vulkan:
        return std::strcmp(driver, "vulkan") == 0 && supports_vulkan_small_triangle_atomics(device);
    case Backend::D3D12:
        return std::strcmp(driver, "direct3d12") == 0 &&
               supports_d3d12_small_triangle_atomics(device);
    case Backend::Null:
    case Backend::Software:
    case Backend::OpenGl:
    case Backend::OpenGlEs:
    case Backend::WebGpu:
        break;
    }
    return false;
}

}
