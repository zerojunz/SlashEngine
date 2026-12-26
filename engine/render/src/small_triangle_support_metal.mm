#include "native.hpp"
#include "small_triangle_support.hpp"

#import <Metal/Metal.h>
#import <TargetConditionals.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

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

bool default_compile_supports_atomic_ulong(id<MTLDevice> metal) noexcept {
    static std::mutex mutex;
    static std::array<std::pair<std::uint64_t, bool>, 8> cache{};
    static std::size_t count = 0;
    static std::size_t next = 0;

    std::uint64_t registry_id = 0;
    if (@available(macOS 10.13, iOS 11.0, *)) {
        registry_id = metal.registryID;
    }
    if (registry_id != 0) {
        try {
            const std::lock_guard<std::mutex> lock(mutex);
            for (std::size_t i = 0; i < count; ++i) {
                if (cache[i].first == registry_id) {
                    return cache[i].second;
                }
            }
        } catch (...) {
            return false;
        }
    }

    static NSString* const kProbeSource =
        @"#include <metal_stdlib>\n"
         "using namespace metal;\n"
         "kernel void slash_atomic_ulong_probe(device atomic_ulong* dst [[buffer(0)]],\n"
         "                                     uint tid [[thread_position_in_grid]]) {\n"
         "    atomic_max_explicit(dst, static_cast<ulong>(tid), memory_order_relaxed);\n"
         "}\n";
    NSError* error = nil;
    id<MTLLibrary> library = [metal newLibraryWithSource:kProbeSource options:nil error:&error];
    const bool ok =
        library != nil && [library newFunctionWithName:@"slash_atomic_ulong_probe"] != nil;

    if (registry_id != 0) {
        try {
            const std::lock_guard<std::mutex> lock(mutex);
            for (std::size_t i = 0; i < count; ++i) {
                if (cache[i].first == registry_id) {
                    return cache[i].second;
                }
            }
            cache[next] = {registry_id, ok};
            next = (next + 1) % cache.size();
            if (count < cache.size()) {
                ++count;
            }
        } catch (...) {
            return ok;
        }
    }
    return ok;
}

}

bool metal_small_triangle_atomics_supported(SDL_GPUDevice* device) noexcept {
    @autoreleasepool {
        id<MTLDevice> metal = metal_device(device);
        MetalSmallTriangleCaps caps{
            .has_native_device = metal != nil,
            .has_msl = true,
        };
        if (metal == nil) {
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
            caps.has_apple9_family = [metal supportsFamily:MTLGPUFamilyApple9];
        }
#elif TARGET_OS_IOS && !TARGET_OS_MACCATALYST
        caps.is_ios = true;
        if (@available(iOS 17.0, *)) {
            caps.os_supports_msl3 = true;
            caps.has_msl3_family = [metal supportsFamily:MTLGPUFamilyMetal3];
            caps.has_apple9_family = [metal supportsFamily:MTLGPUFamilyApple9];
        }
#endif
        caps.default_compile_ok = true;
        if (!metal_small_triangle_atomics_supported(caps)) {
            return false;
        }
        caps.default_compile_ok = default_compile_supports_atomic_ulong(metal);
        return metal_small_triangle_atomics_supported(caps);
    }
}

}
