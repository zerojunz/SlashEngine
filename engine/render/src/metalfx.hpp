#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <memory>

namespace slash::render::detail {

struct MetalFxScaler;
struct MetalFxScalerDeleter {
    void operator()(MetalFxScaler* scaler) const;
};
using MetalFxScalerPtr = std::unique_ptr<MetalFxScaler, MetalFxScalerDeleter>;

[[nodiscard]] MetalFxSupport metalfx_support(SDL_GPUDevice* device);

[[nodiscard]] Result<void> encode_metalfx_spatial(SDL_GPUDevice* device,
                                                  SDL_GPUCommandBuffer* commands,
                                                  MetalFxScalerPtr& scaler, SDL_GPUTexture* color,
                                                  SDL_GPUTexture* output, bool perceptual);

struct MetalFxTemporalFrame {
    SDL_GPUTexture* color = nullptr;
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTexture* motion = nullptr;
    SDL_GPUTexture* output = nullptr;
    std::array<float, 2> jitter{};
    bool reset = false;
};

[[nodiscard]] Result<void> encode_metalfx_temporal(SDL_GPUDevice* device,
                                                   SDL_GPUCommandBuffer* commands,
                                                   MetalFxScalerPtr& scaler,
                                                   const MetalFxTemporalFrame& frame);

[[nodiscard]] constexpr std::array<float, 2> metalfx_jitter(const std::array<float, 2>& fsr2) {
    return {fsr2[0], -fsr2[1]};
}

}
