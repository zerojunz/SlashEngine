#include "small_triangle_support.hpp"

namespace slash::render::detail {

bool metal_small_triangle_atomics_supported(SDL_GPUDevice* /*device*/) noexcept {
    return false;
}

}
