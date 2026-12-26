set(file src/gpu/vulkan/SDL_gpu_vulkan.c)
file(READ ${file} text)
if(NOT text MATCHES "SDL_SlashVulkanBufferInt64Atomics")
    function(replace_once original patched)
        string(FIND "${text}" "${original}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "${file} no longer has the code the int64 atomics patch changes:\n${original}")
        endif()
        math(EXPR after_at "${at} + 1")
        string(SUBSTRING "${text}" ${after_at} -1 rest)
        string(FIND "${rest}" "${original}" second_at)
        if(NOT second_at EQUAL -1)
            message(FATAL_ERROR "${file} matched the int64 atomics patch anchor more than once:\n${original}")
        endif()
        string(REPLACE "${original}" "${patched}" changed "${text}")
        set(text "${changed}" PARENT_SCOPE)
    endfunction()

    replace_once([=[
    bool supportsMultiDrawIndirect;
]=] [=[
    bool supportsMultiDrawIndirect;
    bool slashBufferInt64Atomics;
]=])

    replace_once([=[
    } else {
        VkPhysicalDeviceVulkan11Features vk11Features = { 0 };
        vk11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
]=] [=[
    } else {
        VkPhysicalDeviceProperties slashProps;
        renderer->vkGetPhysicalDeviceProperties(physicalDevice, &slashProps);
        if (VK_API_VERSION_MAJOR(slashProps.apiVersion) < 1 ||
            (VK_API_VERSION_MAJOR(slashProps.apiVersion) == 1 &&
             VK_API_VERSION_MINOR(slashProps.apiVersion) < 2)) {
            return false;
        }

        VkPhysicalDeviceVulkan11Features vk11Features = { 0 };
        vk11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
]=])

    replace_once([=[
    if (haveDeviceFeatures.multiDrawIndirect) {
        features->desiredVulkan10DeviceFeatures.multiDrawIndirect = VK_TRUE;
        renderer->supportsMultiDrawIndirect = true;
    }
]=] [=[
    if (haveDeviceFeatures.multiDrawIndirect) {
        features->desiredVulkan10DeviceFeatures.multiDrawIndirect = VK_TRUE;
        renderer->supportsMultiDrawIndirect = true;
    }

    bool slashRequestedInt64BufferAtomics = false;
    const Uint32 slashPhysicalApiVersion = renderer->physicalDeviceProperties.properties.apiVersion;
    if (features->usesCustomVulkanOptions &&
        VK_API_VERSION_MINOR(features->desiredApiVersion) > 1 &&
        (VK_API_VERSION_MAJOR(slashPhysicalApiVersion) > 1 ||
         (VK_API_VERSION_MAJOR(slashPhysicalApiVersion) == 1 &&
          VK_API_VERSION_MINOR(slashPhysicalApiVersion) >= 2)) &&
        haveDeviceFeatures.shaderInt64 == VK_TRUE &&
        renderer->vkGetPhysicalDeviceFeatures2 != NULL) {
        VkPhysicalDeviceVulkan12Features slashSupported12;
        VkPhysicalDeviceFeatures2 slashSupported2;
        SDL_zero(slashSupported12);
        slashSupported12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        SDL_zero(slashSupported2);
        slashSupported2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        slashSupported2.pNext = &slashSupported12;
        renderer->vkGetPhysicalDeviceFeatures2(renderer->physicalDevice, &slashSupported2);
        if (slashSupported12.shaderBufferInt64Atomics == VK_TRUE) {
            features->desiredVulkan10DeviceFeatures.shaderInt64 = VK_TRUE;
            features->desiredVulkan12DeviceFeatures.shaderBufferInt64Atomics = VK_TRUE;
            slashRequestedInt64BufferAtomics = true;
        }
    }
]=])

    replace_once([=[
    CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateDevice, 0);
]=] [=[
    CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateDevice, 0);

    bool slashEnabledInt64BufferAtomics = false;
    if (slashRequestedInt64BufferAtomics && deviceCreateInfo.pEnabledFeatures == NULL) {
        const VkPhysicalDeviceFeatures2 *slashCreatedFeatures2 =
            (const VkPhysicalDeviceFeatures2 *)deviceCreateInfo.pNext;
        if (slashCreatedFeatures2 != NULL &&
            slashCreatedFeatures2->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 &&
            slashCreatedFeatures2->features.shaderInt64 == VK_TRUE) {
            const VkBaseInStructure *slashNext =
                (const VkBaseInStructure *)slashCreatedFeatures2->pNext;
            while (slashNext != NULL) {
                if (slashNext->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
                    const VkPhysicalDeviceVulkan12Features *slashCreated12 =
                        (const VkPhysicalDeviceVulkan12Features *)slashNext;
                    slashEnabledInt64BufferAtomics =
                        (slashCreated12->shaderBufferInt64Atomics == VK_TRUE);
                    break;
                }
                slashNext = slashNext->pNext;
            }
        }
    }
    renderer->slashBufferInt64Atomics = slashEnabledInt64BufferAtomics;
]=])

    string(FIND "${text}" "#endif // SDL_GPU_VULKAN" at REVERSE)
    if(at EQUAL -1)
        message(FATAL_ERROR "${file} no longer ends with #endif // SDL_GPU_VULKAN")
    endif()
    string(SUBSTRING "${text}" 0 ${at} before)
    string(SUBSTRING "${text}" ${at} -1 after)
    set(query_call [=[
bool SDL_SlashVulkanBufferInt64Atomics(SDL_GPUDevice *device);

bool SDL_SlashVulkanBufferInt64Atomics(SDL_GPUDevice *device)
{
    if (device == NULL) {
        return false;
    }
    VulkanRenderer *renderer = (VulkanRenderer *)device->driverData;
    return renderer != NULL && renderer->slashBufferInt64Atomics;
}

]=])
    set(text "${before}${query_call}${after}")
    file(WRITE ${file} "${text}")
endif()

set(file src/gpu/SDL_gpu.c)
file(READ ${file} text)
if(NOT text MATCHES "SDL_SlashGPUBufferInt64Atomics")
    file(APPEND ${file} [=[

#ifdef SDL_GPU_VULKAN
bool SDL_SlashVulkanBufferInt64Atomics(SDL_GPUDevice *device);
#endif
bool SDL_SlashGPUBufferInt64Atomics(SDL_GPUDevice *device);

bool SDL_SlashGPUBufferInt64Atomics(SDL_GPUDevice *device)
{
    if (device == NULL) {
        return false;
    }
#ifdef SDL_GPU_VULKAN
    if (SDL_strcmp(device->backend, "vulkan") == 0) {
        return SDL_SlashVulkanBufferInt64Atomics(device);
    }
#endif
    return false;
}
]=])
endif()
