#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <memory>

namespace slash::render::detail {

[[nodiscard]] bool webgpu_available();

#ifdef SLASH_RENDER_TEST_HOOKS
void set_webgpu_async_visibility_for_test(bool forced) noexcept;
#endif

[[nodiscard]] Result<std::unique_ptr<RenderDevice>>
create_webgpu_device(const DeviceOptions& options);

}
