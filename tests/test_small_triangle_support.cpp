#include "../engine/render/src/small_triangle_support.hpp"

#include <doctest/doctest.h>

#include <array>

namespace {

using slash::render::Backend;
using slash::render::detail::d3d12_small_triangle_atomics_supported;
using slash::render::detail::D3D12SmallTriangleCaps;
using slash::render::detail::metal_small_triangle_atomics_supported;
using slash::render::detail::MetalSmallTriangleCaps;
using slash::render::detail::should_enable_vulkan_small_triangle_atomics;
using slash::render::detail::small_triangle_vulkan_options;
using slash::render::detail::supports_small_triangle_atomics;
using slash::render::detail::VulkanSmallTriangleRequest;

constexpr MetalSmallTriangleCaps kValidMacMetal{
    .has_native_device = true,
    .has_msl = true,
    .is_macos = true,
    .is_ios = false,
    .is_simulator = false,
    .os_supports_msl3 = true,
    .has_msl3_family = true,
    .has_apple8_family = true,
    .has_apple9_family = false,
    .default_compile_ok = true,
};

constexpr MetalSmallTriangleCaps kValidIosMetal{
    .has_native_device = true,
    .has_msl = true,
    .is_macos = false,
    .is_ios = true,
    .is_simulator = false,
    .os_supports_msl3 = true,
    .has_msl3_family = true,
    .has_apple8_family = true,
    .has_apple9_family = true,
    .default_compile_ok = true,
};

constexpr D3D12SmallTriangleCaps kValidD3D12{
    .has_native_device = true,
    .has_dxil = true,
    .has_shader_model_6_6 = true,
    .has_int64_shader_ops = true,
    .has_atomic_int64_on_descriptor_heap = true,
};

constexpr VulkanSmallTriangleRequest kValidVulkan{
    .uses_custom_options = true,
    .has_api_1_2 = true,
    .has_shader_int64 = true,
    .has_shader_buffer_int64_atomics = true,
};

}

TEST_CASE("small triangle atomics reject null devices across all backends") {
    constexpr std::array<Backend, 8> kBackends{
        Backend::Null,     Backend::Vulkan, Backend::Metal,    Backend::D3D12,
        Backend::Software, Backend::OpenGl, Backend::OpenGlEs, Backend::WebGpu,
    };
    for (const Backend backend : kBackends) {
        CHECK_FALSE(supports_small_triangle_atomics(nullptr, backend));
    }
}

TEST_CASE("small triangle Metal capability gate is conservative") {
    CHECK(metal_small_triangle_atomics_supported(kValidMacMetal));

    MetalSmallTriangleCaps mac_apple9 = kValidMacMetal;
    mac_apple9.has_apple8_family = false;
    mac_apple9.has_apple9_family = true;
    CHECK(metal_small_triangle_atomics_supported(mac_apple9));

    MetalSmallTriangleCaps mac_apple7_only = kValidMacMetal;
    mac_apple7_only.has_apple8_family = false;
    mac_apple7_only.has_apple9_family = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_apple7_only));

    MetalSmallTriangleCaps mac_no_native = kValidMacMetal;
    mac_no_native.has_native_device = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_no_native));

    MetalSmallTriangleCaps mac_no_msl = kValidMacMetal;
    mac_no_msl.has_msl = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_no_msl));

    MetalSmallTriangleCaps mac_old_os = kValidMacMetal;
    mac_old_os.os_supports_msl3 = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_old_os));

    MetalSmallTriangleCaps mac_no_metal3 = kValidMacMetal;
    mac_no_metal3.has_msl3_family = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_no_metal3));

    MetalSmallTriangleCaps mac_compile_failed = kValidMacMetal;
    mac_compile_failed.default_compile_ok = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_compile_failed));

    MetalSmallTriangleCaps mac_sim = kValidMacMetal;
    mac_sim.is_simulator = true;
    CHECK_FALSE(metal_small_triangle_atomics_supported(mac_sim));

    CHECK(metal_small_triangle_atomics_supported(kValidIosMetal));

    MetalSmallTriangleCaps ios_apple8_only = kValidIosMetal;
    ios_apple8_only.has_apple9_family = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(ios_apple8_only));

    MetalSmallTriangleCaps ios_old_os = kValidIosMetal;
    ios_old_os.os_supports_msl3 = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(ios_old_os));

    MetalSmallTriangleCaps ios_sim = kValidIosMetal;
    ios_sim.is_simulator = true;
    CHECK_FALSE(metal_small_triangle_atomics_supported(ios_sim));

    MetalSmallTriangleCaps ios_compile_failed = kValidIosMetal;
    ios_compile_failed.default_compile_ok = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(ios_compile_failed));

    MetalSmallTriangleCaps unknown_platform = kValidMacMetal;
    unknown_platform.is_macos = false;
    unknown_platform.is_ios = false;
    CHECK_FALSE(metal_small_triangle_atomics_supported(unknown_platform));
}

TEST_CASE("small triangle D3D12 capability gate requires SM6.6, Int64 ops, and descriptor-heap "
          "atomics") {
    CHECK(d3d12_small_triangle_atomics_supported(kValidD3D12));

    D3D12SmallTriangleCaps missing = kValidD3D12;
    missing.has_native_device = false;
    CHECK_FALSE(d3d12_small_triangle_atomics_supported(missing));

    missing = kValidD3D12;
    missing.has_dxil = false;
    CHECK_FALSE(d3d12_small_triangle_atomics_supported(missing));

    missing = kValidD3D12;
    missing.has_shader_model_6_6 = false;
    CHECK_FALSE(d3d12_small_triangle_atomics_supported(missing));

    missing = kValidD3D12;
    missing.has_int64_shader_ops = false;
    CHECK_FALSE(d3d12_small_triangle_atomics_supported(missing));

    missing = kValidD3D12;
    missing.has_atomic_int64_on_descriptor_heap = false;
    CHECK_FALSE(d3d12_small_triangle_atomics_supported(missing));
}

TEST_CASE("small triangle Vulkan opt-in requires custom Vulkan 1.2 options and both features") {
    CHECK(should_enable_vulkan_small_triangle_atomics(kValidVulkan));

    VulkanSmallTriangleRequest missing = kValidVulkan;
    missing.uses_custom_options = false;
    CHECK_FALSE(should_enable_vulkan_small_triangle_atomics(missing));

    missing = kValidVulkan;
    missing.has_api_1_2 = false;
    CHECK_FALSE(should_enable_vulkan_small_triangle_atomics(missing));

    missing = kValidVulkan;
    missing.has_shader_int64 = false;
    CHECK_FALSE(should_enable_vulkan_small_triangle_atomics(missing));

    missing = kValidVulkan;
    missing.has_shader_buffer_int64_atomics = false;
    CHECK_FALSE(should_enable_vulkan_small_triangle_atomics(missing));
}

TEST_CASE("small triangle Vulkan fallback options request only API 1.2") {
    void* raw = small_triangle_vulkan_options();
#if defined(__EMSCRIPTEN__)
    CHECK(raw == nullptr);
#else
    REQUIRE(raw != nullptr);
    const auto* options = static_cast<const SDL_GPUVulkanOptions*>(raw);
    CHECK(options->vulkan_api_version == ((1U << 22U) | (2U << 12U)));
    CHECK(options->feature_list == nullptr);
    CHECK(options->vulkan_10_physical_device_features == nullptr);
    CHECK(options->device_extension_count == 0U);
    CHECK(options->device_extension_names == nullptr);
    CHECK(options->instance_extension_count == 0U);
    CHECK(options->instance_extension_names == nullptr);
#endif
}
