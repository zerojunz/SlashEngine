#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace slash::render::detail {

// A device over SDL's GPU API. driver is "auto", "vulkan", "metal" or "d3d12".
[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_gpu_device(const DeviceOptions& options);

// Whether create_gpu_device can work here for a driver, by SDL's check of the backend (for
// Vulkan, a driver with a device that has what SDL needs). Starts SDL's video for the check if
// nothing has, and leaves it as it was.
[[nodiscard]] bool gpu_backend_works(const std::string& driver);

// A platform failure that says what failed and why, from SDL's error.
[[nodiscard]] Error sdl_error(std::string_view what);

// Starts SDL's video subsystem, which devices need even with no window. A machine with no display
// can't start the usual video driver, so the offscreen one stands in.
[[nodiscard]] Result<void> init_video();

} // namespace slash::render::detail
