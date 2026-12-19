#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <memory>

namespace slash::render::detail {

[[nodiscard]] bool webgpu_available();

[[nodiscard]] Result<std::unique_ptr<RenderDevice>>
create_webgpu_device(const DeviceOptions& options);

}
