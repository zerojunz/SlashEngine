#include "native_copy.hpp"

#include <SDL3/SDL_vulkan.h>

#include <vulkan/vulkan_core.h>

#if defined(_WIN32)
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_loadso.h>

#include <array>
#include <cstdio>
#include <d3d12.h>
#include <memory>
#endif

namespace slash::render::detail {

Result<void> copy_native_vulkan(const NativeDevice& device, void* commands,
                                const NativeTexture& source, const NativeTexture& target) {
    const auto instance_calls =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (instance_calls == nullptr) {
        return make_error(ErrorCode::PlatformFailure, "Vulkan's loader isn't loaded");
    }
    auto* const instance = static_cast<VkInstance>(device.instance);
    auto* const logical = static_cast<VkDevice>(device.device);
    const auto device_calls =
        reinterpret_cast<PFN_vkGetDeviceProcAddr>(instance_calls(instance, "vkGetDeviceProcAddr"));
    if (device_calls == nullptr) {
        return make_error(ErrorCode::PlatformFailure, "Vulkan has no vkGetDeviceProcAddr");
    }
    const auto barrier =
        reinterpret_cast<PFN_vkCmdPipelineBarrier>(device_calls(logical, "vkCmdPipelineBarrier"));
    const auto copy = reinterpret_cast<PFN_vkCmdCopyImage>(device_calls(logical, "vkCmdCopyImage"));
    if (barrier == nullptr || copy == nullptr) {
        return make_error(ErrorCode::PlatformFailure, "Vulkan's copy commands are missing");
    }
    auto* const list = static_cast<VkCommandBuffer>(commands);
    const auto from = reinterpret_cast<VkImage>(source.image); // NOLINT(*-qualified-auto)
    const auto to = reinterpret_cast<VkImage>(target.image);   // NOLINT(*-qualified-auto)
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const auto move = [&](VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                          VkAccessFlags before, VkAccessFlags after) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = before;
        b.dstAccessMask = after;
        b.oldLayout = old_layout;
        b.newLayout = new_layout;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = whole;
        barrier(list, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                nullptr, 0, nullptr, 1, &b);
    };
    move(from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    move(to, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {source.width, source.height, 1};
    copy(list, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         1, &region);
    move(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
         VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT);
    move(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    return {};
}

#if defined(_WIN32) && defined(SLASH_RENDER_TEST_HOOKS)
void enable_d3d12_breadcrumbs() {
#ifdef __ID3D12DeviceRemovedExtendedDataSettings_INTERFACE_DEFINED__
    static const std::unique_ptr<SDL_SharedObject, decltype(&SDL_UnloadObject)> library(
        SDL_LoadObject("d3d12.dll"), SDL_UnloadObject);
    if (!library) {
        return;
    }
    const auto get_debug = reinterpret_cast<decltype(&D3D12GetDebugInterface)>(
        SDL_LoadFunction(library.get(), "D3D12GetDebugInterface"));
    if (get_debug == nullptr) {
        return;
    }
    ID3D12DeviceRemovedExtendedDataSettings* settings = nullptr;
    if (SUCCEEDED(get_debug(IID_PPV_ARGS(&settings)))) {
        settings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        settings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        settings->Release();
    }
#ifdef __ID3D12Debug1_INTERFACE_DEFINED__
    if (SDL_GetHintBoolean("SLASH_D3D12_GBV", false)) {
        ID3D12Debug1* debug1 = nullptr;
        if (SUCCEEDED(get_debug(IID_PPV_ARGS(&debug1)))) {
            debug1->EnableDebugLayer();
            debug1->SetEnableGPUBasedValidation(TRUE);
            debug1->Release();
        }
    }
#endif
#endif
}
#endif

#if defined(_WIN32) && defined(__ID3D12DeviceRemovedExtendedData_INTERFACE_DEFINED__)
namespace {

constexpr std::uint32_t kBreadcrumbCapacity = 65536U;

constexpr bool retains_next_operation(std::uint32_t total, std::uint32_t completed) {
    return completed < total && total - completed <= kBreadcrumbCapacity;
}

static_assert(retains_next_operation(65536U, 0U));
static_assert(!retains_next_operation(65538U, 1U));
static_assert(retains_next_operation(65538U, 2U));
static_assert(!retains_next_operation(1U, 1U));

std::string d3d12_breadcrumbs(ID3D12Device* device) {
    ID3D12DeviceRemovedExtendedData* data = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&data)))) {
        return {};
    }
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT output{};
    std::string result;
    if (SUCCEEDED(data->GetAutoBreadcrumbsOutput(&output))) {
        for (const auto* node = output.pHeadAutoBreadcrumbNode; node != nullptr;
             node = node->pNext) {
            if (node->pLastBreadcrumbValue == nullptr) {
                continue;
            }
            const auto completed = *node->pLastBreadcrumbValue;
            if (completed >= node->BreadcrumbCount) {
                continue;
            }
            result += " (DRED completed " + std::to_string(completed) + "/" +
                      std::to_string(node->BreadcrumbCount);
            if (!retains_next_operation(node->BreadcrumbCount, completed)) {
                result += ", next operation overwritten";
            } else if (node->pCommandHistory != nullptr) {
                const auto op = node->pCommandHistory[completed % kBreadcrumbCapacity];
                result += ", next operation " + std::to_string(static_cast<unsigned>(op));
            }
            result += ")";
        }
    }
    data->Release();
    return result;
}

}
#endif

std::string d3d12_removal_reason([[maybe_unused]] const NativeDevice& device) {
#if defined(_WIN32)
    if (device.backend == Backend::D3D12 && device.device != nullptr) {
        const HRESULT hr = static_cast<ID3D12Device*>(device.device)->GetDeviceRemovedReason();
        if (FAILED(hr)) {
            std::array<char, 11> code{};
            std::snprintf(code.data(), code.size(), "0x%08X", static_cast<unsigned>(hr));
            std::string reason = std::string(" (D3D12 device removed, ") + code.data() + ")";
#ifdef __ID3D12DeviceRemovedExtendedData_INTERFACE_DEFINED__
            reason += d3d12_breadcrumbs(static_cast<ID3D12Device*>(device.device));
#endif
            return reason;
        }
    }
#endif
    return {};
}

Result<void> copy_native_d3d12([[maybe_unused]] void* commands,
                               [[maybe_unused]] const NativeTexture& source,
                               [[maybe_unused]] const NativeTexture& target) {
#if defined(_WIN32)
    auto* const list = static_cast<ID3D12GraphicsCommandList*>(commands);
    auto* const from = static_cast<ID3D12Resource*>(source.image);
    auto* const to = static_cast<ID3D12Resource*>(target.image);
    const auto move = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                          D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = resource;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = before;
        b.Transition.StateAfter = after;
        list->ResourceBarrier(1, &b);
    };
    move(from, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    move(to, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = to;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION origin{};
    origin.pResource = from;
    origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{0, 0, 0, source.width, source.height, 1};
    list->CopyTextureRegion(&destination, 0, 0, 0, &origin, &box);
    move(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    move(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    return {};
#else
    return make_error(ErrorCode::PlatformFailure, "Direct3D 12 is only on Windows");
#endif
}

#if !defined(__APPLE__)
Result<void> copy_native_metal(void* /*commands*/, const NativeTexture& /*source*/,
                               const NativeTexture& /*target*/) {
    return make_error(ErrorCode::PlatformFailure, "Metal is only on Apple's platforms");
}
#endif

}
