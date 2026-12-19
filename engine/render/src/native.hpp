#pragma once

#include "slash/render/device.hpp"
#include "slash/render/upscaler.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

extern "C" {
bool SDL_SlashGPUNativeDevice(SDL_GPUDevice* device, void** instance, void** physical_device,
                              void** logical_device, void** queue, Uint32* queue_family);
void* SDL_SlashGPUNativeTexture(SDL_GPUDevice* device, SDL_GPUTexture* texture, void** view,
                                Uint32* format);
void* SDL_SlashGPUNativeCommandBuffer(SDL_GPUCommandBuffer* commands);
void* SDL_SlashGPUNativeBuffer(SDL_GPUDevice* device, SDL_GPUBuffer* buffer);
void SDL_SlashGPURestoreState(SDL_GPUCommandBuffer* commands);
}

namespace slash::render::detail {

[[nodiscard]] inline NativeDevice native_device(SDL_GPUDevice* device, Backend backend) {
    NativeDevice native{.backend = backend};
    Uint32 family = 0;
    if (SDL_SlashGPUNativeDevice(device, &native.instance, &native.physical_device, &native.device,
                                 &native.queue, &family)) {
        native.queue_family = family;
    }
    return native;
}

[[nodiscard]] inline NativeTexture native_texture(SDL_GPUDevice* device, SDL_GPUTexture* texture,
                                                  std::uint32_t width, std::uint32_t height) {
    NativeTexture native{.width = width, .height = height, .pixels = {}};
    Uint32 format = 0;
    native.image = SDL_SlashGPUNativeTexture(device, texture, &native.view, &format);
    native.format = format;
    return native;
}

}
