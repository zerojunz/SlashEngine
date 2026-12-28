#include "../engine/render/src/small_triangle_support.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdio>

namespace {

struct FakeGpuState {
    const char* driver = nullptr;
    SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_INVALID;
    bool native_ok = false;
    void* physical = nullptr;
    void* logical = nullptr;
    bool vk_atomics = false;
    int vk_atomics_calls = 0;
    int native_calls = 0;
};

FakeGpuState& state() {
    static FakeGpuState s;
    return s;
}

int g_failures = 0;

void check(bool condition, const char* name) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++g_failures;
    }
}

void reset_state() {
    state() = FakeGpuState{};
}

}

extern "C" {

const char* SDLCALL SDL_GetGPUDeviceDriver(SDL_GPUDevice* device) {
    (void)device;
    return state().driver;
}

SDL_GPUShaderFormat SDLCALL SDL_GetGPUShaderFormats(SDL_GPUDevice* device) {
    (void)device;
    return state().formats;
}

bool SDL_SlashGPUNativeDevice(SDL_GPUDevice* device, void** instance, void** physical_device,
                              void** logical_device, void** queue, Uint32* queue_family) {
    (void)device;
    ++state().native_calls;
    *instance = nullptr;
    *physical_device = state().physical;
    *logical_device = state().logical;
    *queue = nullptr;
    *queue_family = 0;
    return state().native_ok;
}

bool SDL_SlashGPUBufferInt64Atomics(SDL_GPUDevice* device) {
    (void)device;
    ++state().vk_atomics_calls;
    return state().vk_atomics;
}
}

int main() {
    using slash::render::Backend;
    using slash::render::detail::supports_small_triangle_atomics;

    int dummy_device = 1;
    int dummy_physical = 2;
    int dummy_logical = 3;
    auto* device = reinterpret_cast<SDL_GPUDevice*>(&dummy_device);

    reset_state();
    state().driver = "vulkan";
    state().formats = SDL_GPU_SHADERFORMAT_SPIRV;
    state().native_ok = true;
    state().physical = &dummy_physical;
    state().logical = &dummy_logical;
    state().vk_atomics = true;
    check(supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan enabled with valid handles and query");
    check(state().native_calls == 1 && state().vk_atomics_calls == 1,
          "vulkan queries native handles and SDL atomic flag once");

    check(!supports_small_triangle_atomics(nullptr, Backend::Vulkan), "null vulkan device");

    state().vk_atomics = false;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false when SDL reports disabled");

    state().vk_atomics = true;
    state().physical = nullptr;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false when physical device handle is null");

    state().physical = &dummy_physical;
    state().logical = nullptr;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false when logical device handle is null");

    state().logical = &dummy_logical;
    state().native_ok = false;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false when native handle query fails");

    state().native_ok = true;
    state().formats = SDL_GPU_SHADERFORMAT_MSL;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false without SPIRV shader format");

    state().formats = SDL_GPU_SHADERFORMAT_SPIRV;
    state().driver = "metal";
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false on mismatched driver");

    state().driver = nullptr;
    check(!supports_small_triangle_atomics(device, Backend::Vulkan),
          "vulkan false on null driver name");

    reset_state();
    state().driver = "metal";
    state().formats = SDL_GPU_SHADERFORMAT_MSL;
    state().native_ok = true;
    state().logical = &dummy_logical;
    check(!supports_small_triangle_atomics(device, Backend::Metal),
          "non-Apple Metal stub returns false");

    reset_state();
    state().driver = "direct3d12";
    state().formats = SDL_GPU_SHADERFORMAT_DXIL;
    state().native_ok = true;
    state().logical = &dummy_logical;
    check(!supports_small_triangle_atomics(device, Backend::D3D12),
          "D3D12 fails closed without Windows SDK probe");

    reset_state();
    state().driver = "vulkan";
    state().formats =
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_DXIL;
    state().native_ok = true;
    state().physical = &dummy_physical;
    state().logical = &dummy_logical;
    state().vk_atomics = true;
    constexpr std::array<Backend, 5> kUnsupported{
        Backend::Null, Backend::Software, Backend::OpenGl, Backend::OpenGlEs, Backend::WebGpu,
    };
    for (const Backend backend : kUnsupported) {
        check(!supports_small_triangle_atomics(device, backend),
              "unsupported backend returns false on non-null device");
    }
    check(state().vk_atomics_calls == 0 && state().native_calls == 0,
          "unsupported backends do not probe native handles or Vulkan atomics");

    reset_state();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d dispatch test failure(s)\n", g_failures);
        return 1;
    }
    return 0;
}
