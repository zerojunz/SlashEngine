#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

namespace slash::render::detail {

[[nodiscard]] Result<void> copy_native_vulkan(const NativeDevice& device, void* commands,
                                              const NativeTexture& source,
                                              const NativeTexture& target);
[[nodiscard]] Result<void> copy_native_d3d12(void* commands, const NativeTexture& source,
                                             const NativeTexture& target);
[[nodiscard]] Result<void> copy_native_metal(void* commands, const NativeTexture& source,
                                             const NativeTexture& target);

}
