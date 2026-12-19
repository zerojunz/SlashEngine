// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <memory>

namespace slash::render::detail {

[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_gl_device(const DeviceOptions& options);

[[nodiscard]] bool gl_library_loads();

}
