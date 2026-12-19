#include "metalfx.hpp"

namespace slash::render::detail {

struct MetalFxScaler {};

void MetalFxScalerDeleter::operator()(MetalFxScaler* scaler) const {
    delete scaler;
}

MetalFxSupport metalfx_support(SDL_GPUDevice* ) {
    return {};
}

namespace {

Result<void> none() {
    return make_error(ErrorCode::InvalidArgument, "MetalFX is only on Apple's platforms");
}

}

Result<void> encode_metalfx_spatial(SDL_GPUDevice* , SDL_GPUCommandBuffer* ,
                                    MetalFxScalerPtr& , SDL_GPUTexture* ,
                                    SDL_GPUTexture* , bool ) {
    return none();
}

Result<void> encode_metalfx_temporal(SDL_GPUDevice* , SDL_GPUCommandBuffer* ,
                                     MetalFxScalerPtr& ,
                                     const MetalFxTemporalFrame& ) {
    return none();
}

}
