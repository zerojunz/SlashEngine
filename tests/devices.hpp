#pragma once

#include "slash/platform/process.hpp"
#include "slash/render/device.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <utility>
#include <vector>

namespace slash::test {

inline std::unique_ptr<render::RenderDevice> gpu_device() {
    const bool debug = !platform::environment_variable("SLASH_GPU_DEBUG").empty();
    auto device = render::create_device({.window = nullptr, .driver = "auto", .debug = debug});
    if (!device) {
        if (!platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
            FAIL("SLASH_EXPECT_GPU is set, but no GPU device works: " << device.error().message);
        }
        MESSAGE("no GPU here, so GPU checks are skipped: " << device.error().message);
        return nullptr;
    }
    return std::move(device).value();
}

inline std::unique_ptr<render::RenderDevice> gl_device(const char* driver = "opengl") {
#ifdef __EMSCRIPTEN__
    MESSAGE("the web build runs in Node, which has no WebGL, so " << driver
                                                                  << " checks are skipped");
    return nullptr;
#endif
    if (!platform::environment_variable("SLASH_SKIP_GL_TESTS").empty()) {
        MESSAGE("SLASH_SKIP_GL_TESTS is set, so " << driver << " checks are skipped");
        return nullptr;
    }
    auto device = render::create_device({.window = nullptr, .driver = driver, .debug = false});
    if (!device) {
#ifdef __linux__
        if (!platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
            FAIL("SLASH_EXPECT_GPU is set, but " << driver
                                                 << " doesn't work: " << device.error().message);
        }
#endif
        MESSAGE("no " << driver << " here, so its checks are skipped: " << device.error().message);
        return nullptr;
    }
    return std::move(device).value();
}

inline std::vector<std::unique_ptr<render::RenderDevice>> hardware_devices() {
    std::vector<std::unique_ptr<render::RenderDevice>> devices;
    if (auto gpu = gpu_device(); gpu != nullptr) {
        devices.push_back(std::move(gpu));
    }
#ifndef __EMSCRIPTEN__
    for (const char* driver : {"opengl", "opengl_es"}) {
        if (auto gl = gl_device(driver); gl != nullptr) {
            devices.push_back(std::move(gl));
        }
    }
#endif
    return devices;
}

inline std::vector<std::unique_ptr<render::RenderDevice>> drawing_devices() {
    std::vector<std::unique_ptr<render::RenderDevice>> devices = hardware_devices();
    devices.insert(devices.begin(), render::create_software_device());
    return devices;
}

}
