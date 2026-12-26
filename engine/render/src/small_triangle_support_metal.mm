#include "native.hpp"
#include "small_triangle_support.hpp"

#import <Metal/Metal.h>
#import <TargetConditionals.h>

namespace slash::render::detail {
namespace {

id<MTLDevice> metal_device(SDL_GPUDevice* device) noexcept {
    void* instance = nullptr;
    void* physical = nullptr;
    void* logical = nullptr;
    void* queue = nullptr;
    Uint32 family = 0;
    if (!SDL_SlashGPUNativeDevice(device, &instance, &physical, &logical, &queue, &family) ||
        logical == nullptr) {
        return nil;
    }
    return (__bridge id<MTLDevice>)logical;
}

}

bool metal_small_triangle_atomics_supported(SDL_GPUDevice* device) noexcept {
    if (device == nullptr) {
        return false;
    }
    @autoreleasepool {
        id<MTLDevice> metal = metal_device(device);
        MetalSmallTriangleCaps caps{
            .has_native_device = metal != nil,
            .has_msl = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL) != 0,
        };
        if (metal == nil || !caps.has_msl) {
            return false;
        }
#if TARGET_OS_SIMULATOR
        caps.is_simulator = true;
#elif TARGET_OS_OSX
        caps.is_macos = true;
        if (@available(macOS 13.0, *)) {
            caps.os_supports_msl3 = true;
            caps.has_msl3_family = [metal supportsFamily:MTLGPUFamilyMetal3];
            caps.has_apple8_family = [metal supportsFamily:MTLGPUFamilyApple8];
            if (@available(macOS 14.0, *)) {
                caps.has_apple9_family = [metal supportsFamily:MTLGPUFamilyApple9];
            }
        }
#elif TARGET_OS_IOS && !TARGET_OS_MACCATALYST
        caps.is_ios = true;
        if (@available(iOS 17.0, *)) {
            caps.os_supports_msl3 = true;
            caps.has_msl3_family = [metal supportsFamily:MTLGPUFamilyMetal3];
            caps.has_apple9_family = [metal supportsFamily:MTLGPUFamilyApple9];
        }
#endif
        return metal_small_triangle_atomics_supported(caps);
    }
}

}
