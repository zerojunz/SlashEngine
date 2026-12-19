// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <openxr/openxr.h>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slash::xr::detail {

class OpenXRGraphics {
public:
    OpenXRGraphics() = default;
    OpenXRGraphics(const OpenXRGraphics&) = delete;
    OpenXRGraphics& operator=(const OpenXRGraphics&) = delete;
    OpenXRGraphics(OpenXRGraphics&&) = delete;
    OpenXRGraphics& operator=(OpenXRGraphics&&) = delete;
    virtual ~OpenXRGraphics() = default;

    [[nodiscard]] virtual std::string_view extension() const = 0;
    [[nodiscard]] virtual std::vector<std::string_view> optional_extensions() const { return {}; }
    [[nodiscard]] virtual std::string_view driver() const = 0;
    virtual Result<void> prepare(XrInstance instance, XrSystemId system,
                                 render::XrDeviceHooks& hooks) = 0;
    [[nodiscard]] virtual Result<const void*>
    binding(const render::NativeDevice& device,
            const std::set<std::string, std::less<>>& enabled) = 0;
    [[nodiscard]] virtual std::vector<std::int64_t> formats() const = 0;
    virtual Result<std::vector<void*>> images(XrSwapchain swapchain) = 0;
};

Result<void> initialize_platform_loader();
[[nodiscard]] std::string_view platform_instance_extension();
[[nodiscard]] const void* platform_instance_info(const void* next);

[[nodiscard]] std::unique_ptr<OpenXRGraphics> make_vulkan_graphics();
[[nodiscard]] std::unique_ptr<OpenXRGraphics> make_d3d12_graphics();
[[nodiscard]] std::unique_ptr<OpenXRGraphics> make_opengl_graphics();
[[nodiscard]] std::unique_ptr<OpenXRGraphics> make_metal_graphics();
[[nodiscard]] std::unique_ptr<OpenXRGraphics> make_opengl_es_graphics();

}
