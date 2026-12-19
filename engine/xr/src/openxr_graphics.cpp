// The graphics extensions OpenXR sessions draw with (Vulkan, D3D12 and OpenGL): each function
// names the reference function it follows.
// Metal's follows the extension's specification in the same shape.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "openxr_graphics.hpp"

#include <vulkan/vulkan_core.h>

#if defined(_WIN32)
#include <d3d12.h>
#define XR_USE_GRAPHICS_API_D3D12
#if !defined(XR_USE_PLATFORM_WIN32)
#define XR_USE_PLATFORM_WIN32
#endif
#elif defined(__ANDROID__)
#include <EGL/egl.h>
#include <jni.h>
#define XR_USE_GRAPHICS_API_OPENGL_ES
#elif defined(__linux__)
#define EGL_NO_X11
#include <EGL/egl.h>
struct XlibDisplay;
struct GlxConfig;
struct GlxContext;
using Display = XlibDisplay;
using GLXDrawable = unsigned long; // NOLINT(google-runtime-int): Xlib's XID
using GLXFBConfig = GlxConfig*;
using GLXContext = GlxContext*;
#define XR_USE_PLATFORM_EGL
#define XR_USE_PLATFORM_XLIB
#endif
#if defined(__APPLE__)
#define XR_USE_GRAPHICS_API_METAL
#endif
#define XR_USE_GRAPHICS_API_OPENGL
#define XR_USE_GRAPHICS_API_VULKAN
#include <cstdint>
#include <openxr/openxr_platform.h>
#include <string>

namespace slash::xr::detail {
namespace {

template <typename T>
T made(XrStructureType type) {
    T value{};
    value.type = type;
    return value;
}

template <typename F>
F instance_call(XrInstance instance, const char* name) {
    PFN_xrVoidFunction function = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(instance, name, &function))) {
        return nullptr;
    }
    return reinterpret_cast<F>(function);
}

Error failed(const std::string& what, XrResult result) {
    return make_error(ErrorCode::PlatformFailure,
                      "OpenXR: " + what + " [XrResult " + std::to_string(result) + "]");
}

template <typename Image, typename ToPointer>
Result<std::vector<void*>> enumerate_images(XrSwapchain swapchain, XrStructureType type,
                                            ToPointer to_pointer) {
    std::uint32_t count = 0;
    if (const XrResult result = xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr);
        XR_FAILED(result)) {
        return failed("failed to get swapchain image count", result);
    }
    std::vector<Image> images(count, made<Image>(type));
    if (const XrResult result = xrEnumerateSwapchainImages(
            swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        XR_FAILED(result)) {
        return failed("failed to get swapchain images", result);
    }
    std::vector<void*> out;
    out.reserve(images.size());
    for (const Image& image : images) {
        out.push_back(to_pointer(image));
    }
    return out;
}

#if defined(_WIN32) || defined(__linux__) || defined(__ANDROID__)
std::vector<std::int64_t> gl_formats() {
    constexpr std::int64_t kSrgb8Alpha8 = 0x8C43;
    constexpr std::int64_t kRgba8 = 0x8058;
    return {kSrgb8Alpha8, kRgba8};
}
#endif

class Vulkan final : public OpenXRGraphics {
public:
    [[nodiscard]] std::string_view extension() const override {
        return XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME;
    }
    [[nodiscard]] std::string_view driver() const override { return "vulkan"; }

    Result<void> prepare(XrInstance instance, XrSystemId system,
                         render::XrDeviceHooks& hooks) override {
        instance_ = instance;
        system_ = system;
        const auto requirements = instance_call<PFN_xrGetVulkanGraphicsRequirements2KHR>(
            instance, "xrGetVulkanGraphicsRequirements2KHR");
        create_instance_ =
            instance_call<PFN_xrCreateVulkanInstanceKHR>(instance, "xrCreateVulkanInstanceKHR");
        create_device_ =
            instance_call<PFN_xrCreateVulkanDeviceKHR>(instance, "xrCreateVulkanDeviceKHR");
        graphics_device_ = instance_call<PFN_xrGetVulkanGraphicsDevice2KHR>(
            instance, "xrGetVulkanGraphicsDevice2KHR");
        if (requirements == nullptr || create_instance_ == nullptr || create_device_ == nullptr ||
            graphics_device_ == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime lacks XR_KHR_vulkan_enable2's functions");
        }
        auto needed =
            made<XrGraphicsRequirementsVulkan2KHR>(XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR);
        if (const XrResult result = requirements(instance, system, &needed); XR_FAILED(result)) {
            return failed("the runtime's Vulkan requirements couldn't be read", result);
        }
        hooks.create_vulkan_instance = [this](const void* info, void* procs, void** made_instance) {
            auto create =
                made<XrVulkanInstanceCreateInfoKHR>(XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR);
            create.systemId = system_;
            create.pfnGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(procs);
            create.vulkanCreateInfo = static_cast<const VkInstanceCreateInfo*>(info);
            VkResult vulkan = VK_SUCCESS;
            const XrResult result = create_instance_(
                instance_, &create, reinterpret_cast<VkInstance*>(made_instance), &vulkan);
            return XR_FAILED(result) ? static_cast<int>(VK_ERROR_INITIALIZATION_FAILED)
                                     : static_cast<int>(vulkan);
        };
        hooks.vulkan_physical_device = [this](void* vulkan_instance, void** physical) {
            auto get =
                made<XrVulkanGraphicsDeviceGetInfoKHR>(XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR);
            get.systemId = system_;
            get.vulkanInstance = static_cast<VkInstance>(vulkan_instance);
            const XrResult result =
                graphics_device_(instance_, &get, reinterpret_cast<VkPhysicalDevice*>(physical));
            return XR_FAILED(result) ? static_cast<int>(VK_ERROR_INITIALIZATION_FAILED)
                                     : static_cast<int>(VK_SUCCESS);
        };
        hooks.create_vulkan_device = [this](void* physical, const void* info, void* procs,
                                            void** device) {
            auto create = made<XrVulkanDeviceCreateInfoKHR>(XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR);
            create.systemId = system_;
            create.pfnGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(procs);
            create.vulkanPhysicalDevice = static_cast<VkPhysicalDevice>(physical);
            create.vulkanCreateInfo = static_cast<const VkDeviceCreateInfo*>(info);
            VkResult vulkan = VK_SUCCESS;
            const XrResult result =
                create_device_(instance_, &create, reinterpret_cast<VkDevice*>(device), &vulkan);
            return XR_FAILED(result) ? static_cast<int>(VK_ERROR_INITIALIZATION_FAILED)
                                     : static_cast<int>(vulkan);
        };
        return {};
    }

    Result<const void*> binding(const render::NativeDevice& device,
                                const std::set<std::string, std::less<>>& /*enabled*/) override {
        binding_ = made<XrGraphicsBindingVulkan2KHR>(XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR);
        binding_.instance = static_cast<VkInstance>(device.instance);
        binding_.physicalDevice = static_cast<VkPhysicalDevice>(device.physical_device);
        binding_.device = static_cast<VkDevice>(device.device);
        binding_.queueFamilyIndex = device.queue_family;
        binding_.queueIndex = 0;
        return static_cast<const void*>(&binding_);
    }

    [[nodiscard]] std::vector<std::int64_t> formats() const override {
        return {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
    }

    Result<std::vector<void*>> images(XrSwapchain swapchain) override {
        return enumerate_images<XrSwapchainImageVulkan2KHR>(
            swapchain, XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR,
            [](const XrSwapchainImageVulkan2KHR& image) {
                return reinterpret_cast<void*>(image.image); // NOLINT(*-reinterpret-cast)
            });
    }

private:
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    PFN_xrCreateVulkanInstanceKHR create_instance_ = nullptr;
    PFN_xrCreateVulkanDeviceKHR create_device_ = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR graphics_device_ = nullptr;
    XrGraphicsBindingVulkan2KHR binding_ =
        made<XrGraphicsBindingVulkan2KHR>(XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR);
};

#if defined(_WIN32)
class D3D12 final : public OpenXRGraphics {
public:
    [[nodiscard]] std::string_view extension() const override {
        return XR_KHR_D3D12_ENABLE_EXTENSION_NAME;
    }
    [[nodiscard]] std::string_view driver() const override { return "d3d12"; }

    Result<void> prepare(XrInstance instance, XrSystemId system,
                         render::XrDeviceHooks& hooks) override {
        const auto requirements = instance_call<PFN_xrGetD3D12GraphicsRequirementsKHR>(
            instance, "xrGetD3D12GraphicsRequirementsKHR");
        if (requirements == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime lacks XR_KHR_D3D12_enable's functions");
        }
        auto needed = made<XrGraphicsRequirementsD3D12KHR>(XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR);
        if (const XrResult result = requirements(instance, system, &needed); XR_FAILED(result)) {
            return failed("the runtime's Direct3D 12 requirements couldn't be read", result);
        }
        hooks.d3d12_adapter = static_cast<std::int64_t>(
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(needed.adapterLuid.HighPart))
             << 32U) |
            needed.adapterLuid.LowPart);
        if (hooks.d3d12_adapter == 0) {
            hooks.d3d12_adapter = 1;
        }
        return {};
    }

    Result<const void*> binding(const render::NativeDevice& device,
                                const std::set<std::string, std::less<>>& /*enabled*/) override {
        binding_ = made<XrGraphicsBindingD3D12KHR>(XR_TYPE_GRAPHICS_BINDING_D3D12_KHR);
        binding_.device = static_cast<ID3D12Device*>(device.device);
        binding_.queue = static_cast<ID3D12CommandQueue*>(device.queue);
        return static_cast<const void*>(&binding_);
    }

    [[nodiscard]] std::vector<std::int64_t> formats() const override {
        return {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM};
    }

    Result<std::vector<void*>> images(XrSwapchain swapchain) override {
        return enumerate_images<XrSwapchainImageD3D12KHR>(
            swapchain, XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR,
            [](const XrSwapchainImageD3D12KHR& image) { return image.texture; });
    }

private:
    XrGraphicsBindingD3D12KHR binding_ =
        made<XrGraphicsBindingD3D12KHR>(XR_TYPE_GRAPHICS_BINDING_D3D12_KHR);
};
#endif

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
class OpenGL final : public OpenXRGraphics {
public:
    [[nodiscard]] std::string_view extension() const override {
        return XR_KHR_OPENGL_ENABLE_EXTENSION_NAME;
    }
    [[nodiscard]] std::vector<std::string_view> optional_extensions() const override {
#if defined(__linux__)
        return {XR_MNDX_EGL_ENABLE_EXTENSION_NAME};
#else
        return {};
#endif
    }
    [[nodiscard]] std::string_view driver() const override { return "opengl"; }

    Result<void> prepare(XrInstance instance, XrSystemId system,
                         render::XrDeviceHooks& /*hooks*/) override {
        const auto requirements = instance_call<PFN_xrGetOpenGLGraphicsRequirementsKHR>(
            instance, "xrGetOpenGLGraphicsRequirementsKHR");
        if (requirements == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime lacks XR_KHR_opengl_enable's functions");
        }
        auto needed =
            made<XrGraphicsRequirementsOpenGLKHR>(XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR);
        if (const XrResult result = requirements(instance, system, &needed); XR_FAILED(result)) {
            return failed("the runtime's OpenGL requirements couldn't be read", result);
        }
        if (needed.minApiVersionSupported > XR_MAKE_VERSION(4, 6, 0)) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime needs an OpenGL newer than 4.6");
        }
        return {};
    }

    Result<const void*>
    binding(const render::NativeDevice& device,
            [[maybe_unused]] const std::set<std::string, std::less<>>& enabled) override {
        using System = render::NativeDevice::GlSystem;
#if defined(_WIN32)
        if (device.gl == System::Wgl) {
            win32_ =
                made<XrGraphicsBindingOpenGLWin32KHR>(XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR);
            win32_.hDC = static_cast<HDC>(device.instance);
            win32_.hGLRC = static_cast<HGLRC>(device.device);
            return static_cast<const void*>(&win32_);
        }
#else
        if (device.gl == System::Egl) {
            if (!enabled.contains(XR_MNDX_EGL_ENABLE_EXTENSION_NAME)) {
                return make_error(ErrorCode::PlatformFailure,
                                  "OpenXR: the context is EGL's, and the runtime lacks "
                                  "XR_MNDX_egl_enable");
            }
            egl_ = made<XrGraphicsBindingEGLMNDX>(XR_TYPE_GRAPHICS_BINDING_EGL_MNDX);
            egl_.getProcAddress =
                reinterpret_cast<PFN_xrEglGetProcAddressMNDX>(device.get_proc_address);
            egl_.display = device.instance;
            egl_.config = device.physical_device;
            egl_.context = device.device;
            return static_cast<const void*>(&egl_);
        }
        if (device.gl == System::Glx) {
            xlib_ = made<XrGraphicsBindingOpenGLXlibKHR>(XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR);
            xlib_.xDisplay = static_cast<Display*>(device.instance);
            xlib_.visualid = device.visual;
            xlib_.glxFBConfig = static_cast<GLXFBConfig>(device.physical_device);
            xlib_.glxDrawable = static_cast<GLXDrawable>(device.drawable);
            xlib_.glxContext = static_cast<GLXContext>(device.device);
            return static_cast<const void*>(&xlib_);
        }
#endif
        return make_error(ErrorCode::PlatformFailure,
                          "OpenXR: the OpenGL context is on a window system OpenXR can't bind");
    }

    [[nodiscard]] std::vector<std::int64_t> formats() const override { return gl_formats(); }

    Result<std::vector<void*>> images(XrSwapchain swapchain) override {
        return enumerate_images<XrSwapchainImageOpenGLKHR>(
            swapchain, XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR,
            [](const XrSwapchainImageOpenGLKHR& image) {
                return reinterpret_cast<void*>( // NOLINT(performance-no-int-to-ptr)
                    std::uintptr_t{image.image});
            });
    }

private:
#if defined(_WIN32)
    XrGraphicsBindingOpenGLWin32KHR win32_ =
        made<XrGraphicsBindingOpenGLWin32KHR>(XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR);
#else
    XrGraphicsBindingEGLMNDX egl_ =
        made<XrGraphicsBindingEGLMNDX>(XR_TYPE_GRAPHICS_BINDING_EGL_MNDX);
    XrGraphicsBindingOpenGLXlibKHR xlib_ =
        made<XrGraphicsBindingOpenGLXlibKHR>(XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR);
#endif
};
#endif

#if defined(__ANDROID__)
class OpenGLES final : public OpenXRGraphics {
public:
    [[nodiscard]] std::string_view extension() const override {
        return XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME;
    }
    [[nodiscard]] std::string_view driver() const override { return "opengl_es"; }

    Result<void> prepare(XrInstance instance, XrSystemId system,
                         render::XrDeviceHooks& /*hooks*/) override {
        const auto requirements = instance_call<PFN_xrGetOpenGLESGraphicsRequirementsKHR>(
            instance, "xrGetOpenGLESGraphicsRequirementsKHR");
        if (requirements == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime lacks XR_KHR_opengl_es_enable's functions");
        }
        auto needed =
            made<XrGraphicsRequirementsOpenGLESKHR>(XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR);
        if (const XrResult result = requirements(instance, system, &needed); XR_FAILED(result)) {
            return failed("the runtime's OpenGL ES requirements couldn't be read", result);
        }
        if (needed.minApiVersionSupported > XR_MAKE_VERSION(3, 2, 0)) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime needs an OpenGL ES newer than 3.2");
        }
        return {};
    }

    Result<const void*> binding(const render::NativeDevice& device,
                                const std::set<std::string, std::less<>>& /*enabled*/) override {
        if (device.gl != render::NativeDevice::GlSystem::Egl) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the OpenGL ES context isn't EGL's");
        }
        binding_ = made<XrGraphicsBindingOpenGLESAndroidKHR>(
            XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR);
        binding_.display = static_cast<EGLDisplay>(device.instance);
        binding_.config = static_cast<EGLConfig>(device.physical_device);
        binding_.context = static_cast<EGLContext>(device.device);
        return static_cast<const void*>(&binding_);
    }

    [[nodiscard]] std::vector<std::int64_t> formats() const override { return gl_formats(); }

    Result<std::vector<void*>> images(XrSwapchain swapchain) override {
        return enumerate_images<XrSwapchainImageOpenGLESKHR>(
            swapchain, XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR,
            [](const XrSwapchainImageOpenGLESKHR& image) {
                return reinterpret_cast<void*>( // NOLINT(performance-no-int-to-ptr)
                    std::uintptr_t{image.image});
            });
    }

private:
    XrGraphicsBindingOpenGLESAndroidKHR binding_ =
        made<XrGraphicsBindingOpenGLESAndroidKHR>(XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR);
};
#endif

#if defined(__APPLE__)
class Metal final : public OpenXRGraphics {
public:
    [[nodiscard]] std::string_view extension() const override {
        return XR_KHR_METAL_ENABLE_EXTENSION_NAME;
    }
    [[nodiscard]] std::string_view driver() const override { return "metal"; }

    Result<void> prepare(XrInstance instance, XrSystemId system,
                         render::XrDeviceHooks& hooks) override {
        const auto requirements = instance_call<PFN_xrGetMetalGraphicsRequirementsKHR>(
            instance, "xrGetMetalGraphicsRequirementsKHR");
        if (requirements == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenXR: the runtime lacks XR_KHR_metal_enable's functions");
        }
        auto needed = made<XrGraphicsRequirementsMetalKHR>(XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR);
        if (const XrResult result = requirements(instance, system, &needed); XR_FAILED(result)) {
            return failed("the runtime's Metal requirements couldn't be read", result);
        }
        if (needed.metalDevice == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "OpenXR: the runtime named no MTLDevice");
        }
        hooks.metal_device = needed.metalDevice;
        return {};
    }

    Result<const void*> binding(const render::NativeDevice& device,
                                const std::set<std::string, std::less<>>& /*enabled*/) override {
        binding_ = made<XrGraphicsBindingMetalKHR>(XR_TYPE_GRAPHICS_BINDING_METAL_KHR);
        binding_.commandQueue = device.queue;
        return static_cast<const void*>(&binding_);
    }

    [[nodiscard]] std::vector<std::int64_t> formats() const override {
        constexpr std::int64_t kRgba8UnormSrgb = 71;
        constexpr std::int64_t kRgba8Unorm = 70;
        return {kRgba8UnormSrgb, kRgba8Unorm};
    }

    Result<std::vector<void*>> images(XrSwapchain swapchain) override {
        return enumerate_images<XrSwapchainImageMetalKHR>(
            swapchain, XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR,
            [](const XrSwapchainImageMetalKHR& image) { return image.texture; });
    }

private:
    XrGraphicsBindingMetalKHR binding_ =
        made<XrGraphicsBindingMetalKHR>(XR_TYPE_GRAPHICS_BINDING_METAL_KHR);
};
#endif

}

std::unique_ptr<OpenXRGraphics> make_metal_graphics() {
#if defined(__APPLE__)
    return std::make_unique<Metal>();
#else
    return nullptr;
#endif
}

std::unique_ptr<OpenXRGraphics> make_opengl_es_graphics() {
#if defined(__ANDROID__)
    return std::make_unique<OpenGLES>();
#else
    return nullptr;
#endif
}

std::unique_ptr<OpenXRGraphics> make_vulkan_graphics() {
    return std::make_unique<Vulkan>();
}

std::unique_ptr<OpenXRGraphics> make_opengl_graphics() {
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    return std::make_unique<OpenGL>();
#else
    return nullptr;
#endif
}

std::unique_ptr<OpenXRGraphics> make_d3d12_graphics() {
#if defined(_WIN32)
    return std::make_unique<D3D12>();
#else
    return nullptr;
#endif
}

}
