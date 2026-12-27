set(file src/gpu/vulkan/SDL_gpu_vulkan.c)
file(READ ${file} text)
if(NOT text MATCHES "SDL_SlashVulkanBufferInt64Atomics")
    if(NOT text MATCHES "slashExtensionFeatures")
        message(FATAL_ERROR "${file} must be patched by sdl-ray-tracing.cmake before sdl-int64-atomics.cmake")
    endif()
    if(NOT text MATCHES "SDL_SlashVulkanXrHooks")
        message(FATAL_ERROR "${file} must be patched by sdl-openxr.cmake before sdl-int64-atomics.cmake")
    endif()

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
    Uint32 slashInstanceApiVersion;
]=])

    replace_once([=[
static bool VULKAN_INTERNAL_ValidateOptInFeatures(VulkanRenderer *renderer, VulkanFeatures *features, VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures *vk10Features)
]=] [=[
static bool SLASH_IsVulkanVersionAtLeast(Uint32 version, Uint32 major, Uint32 minor)
{
    return VK_API_VERSION_VARIANT(version) == 0 &&
           (VK_API_VERSION_MAJOR(version) > major ||
            (VK_API_VERSION_MAJOR(version) == major &&
             VK_API_VERSION_MINOR(version) >= minor));
}

static bool VULKAN_INTERNAL_ValidateOptInFeatures(VulkanRenderer *renderer, VulkanFeatures *features, VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures *vk10Features)
]=])

    replace_once([=[
    } else if (minorVersion < 2) {
        // Query device features using the pre-1.2 structures
]=] [=[
    } else if (minorVersion < 2) {
        if (renderer->vkGetPhysicalDeviceFeatures2 == NULL) {
            return false;
        }
        // Query device features using the pre-1.2 structures
]=])

    replace_once([=[
    } else {
        VkPhysicalDeviceVulkan11Features vk11Features = { 0 };
        vk11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
]=] [=[
    } else {
        if (renderer->vkGetPhysicalDeviceFeatures2 == NULL) {
            return false;
        }
        VkPhysicalDeviceProperties slashProps;
        renderer->vkGetPhysicalDeviceProperties(physicalDevice, &slashProps);
        if (!SLASH_IsVulkanVersionAtLeast(renderer->slashInstanceApiVersion, 1, 1) ||
            !SLASH_IsVulkanVersionAtLeast(slashProps.apiVersion, 1, 2)) {
            return false;
        }

        VkPhysicalDeviceVulkan11Features vk11Features = { 0 };
        vk11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
]=])

    replace_once([=[
    appInfo.apiVersion = features->usesCustomVulkanOptions
                             ? features->desiredApiVersion
                             : VK_MAKE_VERSION(1, 0, 0);
]=] [=[
    Uint32 slashLoaderVersion = VK_MAKE_VERSION(1, 0, 0);
    PFN_vkEnumerateInstanceVersion slashEnumerateInstanceVersion =
        (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(
            VK_NULL_HANDLE,
            "vkEnumerateInstanceVersion");
    if (slashEnumerateInstanceVersion != NULL) {
        Uint32 slashQueriedVersion = 0;
        if (slashEnumerateInstanceVersion(&slashQueriedVersion) == VK_SUCCESS &&
            VK_API_VERSION_VARIANT(slashQueriedVersion) == 0) {
            slashLoaderVersion = slashQueriedVersion;
        }
    }
    bool slashBumpedInstanceVersion = false;
    appInfo.apiVersion = features->usesCustomVulkanOptions
                             ? features->desiredApiVersion
                             : VK_MAKE_VERSION(1, 0, 0);
    if (!features->usesCustomVulkanOptions &&
        renderer->slashXrHooks == NULL &&
        SLASH_IsVulkanVersionAtLeast(slashLoaderVersion, 1, 2)) {
        appInfo.apiVersion = VK_API_VERSION_1_2;
        slashBumpedInstanceVersion = true;
    }
]=])

    replace_once([=[
    if (renderer->slashXrHooks) {
        // SlashEngine: the OpenXR runtime adds what it needs.
        vulkanResult = renderer->slashXrHooks->createInstance(renderer->slashXrHooks->userdata, &createInfo, vkGetInstanceProcAddr, &renderer->instance);
    } else {
        vulkanResult = vkCreateInstance(&createInfo, NULL, &renderer->instance);
    }
    SDL_stack_free((char *)instanceExtensionNames);

    if (vulkanResult != VK_SUCCESS) {
        CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateInstance, 0);
    }
]=] [=[
    if (renderer->slashXrHooks) {
        // SlashEngine: the OpenXR runtime adds what it needs.
        vulkanResult = renderer->slashXrHooks->createInstance(renderer->slashXrHooks->userdata, &createInfo, vkGetInstanceProcAddr, &renderer->instance);
    } else {
        vulkanResult = vkCreateInstance(&createInfo, NULL, &renderer->instance);
        if (vulkanResult != VK_SUCCESS && slashBumpedInstanceVersion) {
            appInfo.apiVersion = VK_MAKE_VERSION(1, 0, 0);
            slashBumpedInstanceVersion = false;
            renderer->instance = VK_NULL_HANDLE;
            vulkanResult = vkCreateInstance(&createInfo, NULL, &renderer->instance);
        }
    }
    SDL_stack_free((char *)instanceExtensionNames);

    if (vulkanResult != VK_SUCCESS) {
        renderer->instance = VK_NULL_HANDLE;
        CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateInstance, 0);
    }

    renderer->slashInstanceApiVersion =
        (VK_API_VERSION_VARIANT(appInfo.apiVersion) == 0 &&
         VK_API_VERSION_VARIANT(slashLoaderVersion) == 0 &&
         slashLoaderVersion < appInfo.apiVersion)
            ? slashLoaderVersion
            : appInfo.apiVersion;
]=])

    replace_once([=[
static Uint8 VULKAN_INTERNAL_CreateLogicalDevice(
    VulkanRenderer *renderer,
    VulkanFeatures *features)
]=] [=[
static VkResult SLASH_CreateLogicalDevice(
    VulkanRenderer *renderer,
    const VkDeviceCreateInfo *deviceCreateInfo)
{
    if (renderer->slashXrHooks) {
        return renderer->slashXrHooks->createDevice(
            renderer->slashXrHooks->userdata,
            renderer->physicalDevice,
            deviceCreateInfo,
            vkGetInstanceProcAddr,
            &renderer->logicalDevice);
    }
    return renderer->vkCreateDevice(
        renderer->physicalDevice,
        deviceCreateInfo,
        NULL,
        &renderer->logicalDevice);
}

static Uint8 VULKAN_INTERNAL_CreateLogicalDevice(
    VulkanRenderer *renderer,
    VulkanFeatures *features)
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
    bool slashAddedShaderInt64 = false;
    bool slashAddedBufferInt64Atomics = false;
    const Uint32 slashPhysicalApiVersion = renderer->physicalDeviceProperties.properties.apiVersion;
    if (SLASH_IsVulkanVersionAtLeast(renderer->slashInstanceApiVersion, 1, 2) &&
        SLASH_IsVulkanVersionAtLeast(slashPhysicalApiVersion, 1, 2) &&
        renderer->physicalDeviceProperties.properties.limits.subPixelPrecisionBits == 8 &&
        renderer->physicalDeviceProperties.properties.limits.standardSampleLocations == VK_TRUE &&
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
            if (!features->desiredVulkan10DeviceFeatures.shaderInt64) {
                features->desiredVulkan10DeviceFeatures.shaderInt64 = VK_TRUE;
                slashAddedShaderInt64 = true;
            }
            if (!features->desiredVulkan12DeviceFeatures.shaderBufferInt64Atomics) {
                features->desiredVulkan12DeviceFeatures.shaderBufferInt64Atomics = VK_TRUE;
                slashAddedBufferInt64Atomics = true;
            }
            slashRequestedInt64BufferAtomics = true;
        }
    }
]=])

    replace_once([=[
    if (features->usesCustomVulkanOptions && minor > 0) {
]=] [=[
    bool slashUseFeatures2 = false;
    if (features->usesCustomVulkanOptions && minor > 0) {
]=])

    replace_once([=[
        deviceCreateInfo.pEnabledFeatures = NULL;
        deviceCreateInfo.pNext = &featureList;
    } else {
        deviceCreateInfo.pEnabledFeatures = &features->desiredVulkan10DeviceFeatures;
    }
]=] [=[
        slashUseFeatures2 = true;
    } else if (slashRequestedInt64BufferAtomics) {
        features->desiredVulkan12DeviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        features->desiredVulkan12DeviceFeatures.pNext = NULL;
        featureList.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        featureList.features = features->desiredVulkan10DeviceFeatures;
        featureList.pNext = &features->desiredVulkan12DeviceFeatures;
        slashUseFeatures2 = true;
    }
    if (slashUseFeatures2) {
        if (renderer->supports.KHR_portability_subset) {
            portabilityFeatures.pNext = featureList.pNext;
            featureList.pNext = &portabilityFeatures;
        }
        deviceCreateInfo.pEnabledFeatures = NULL;
        deviceCreateInfo.pNext = &featureList;
    } else {
        deviceCreateInfo.pEnabledFeatures = &features->desiredVulkan10DeviceFeatures;
    }
]=])

    replace_once([=[
    if (renderer->slashXrHooks) {
        // SlashEngine: the OpenXR runtime adds what it needs.
        vulkanResult = renderer->slashXrHooks->createDevice(
            renderer->slashXrHooks->userdata,
            renderer->physicalDevice,
            &deviceCreateInfo,
            vkGetInstanceProcAddr,
            &renderer->logicalDevice);
    } else {
        vulkanResult = renderer->vkCreateDevice(
            renderer->physicalDevice,
            &deviceCreateInfo,
            NULL,
            &renderer->logicalDevice);
    }
    SDL_stack_free((void *)deviceExtensions);
    CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateDevice, 0);
]=] [=[
    vulkanResult = SLASH_CreateLogicalDevice(renderer, &deviceCreateInfo);
    if (vulkanResult == VK_ERROR_FEATURE_NOT_PRESENT &&
        (slashAddedShaderInt64 || slashAddedBufferInt64Atomics)) {
        if (slashAddedShaderInt64) {
            features->desiredVulkan10DeviceFeatures.shaderInt64 = VK_FALSE;
            featureList.features.shaderInt64 = VK_FALSE;
        }
        if (slashAddedBufferInt64Atomics) {
            features->desiredVulkan12DeviceFeatures.shaderBufferInt64Atomics = VK_FALSE;
        }
        if (!features->usesCustomVulkanOptions) {
            deviceCreateInfo.pEnabledFeatures = &features->desiredVulkan10DeviceFeatures;
            if (renderer->supports.KHR_portability_subset) {
                portabilityFeatures.pNext = NULL;
                deviceCreateInfo.pNext = &portabilityFeatures;
            } else {
                deviceCreateInfo.pNext = NULL;
            }
        }
        slashRequestedInt64BufferAtomics = false;
        renderer->logicalDevice = VK_NULL_HANDLE;
        vulkanResult = SLASH_CreateLogicalDevice(renderer, &deviceCreateInfo);
    }
    SDL_stack_free((void *)deviceExtensions);
    if (vulkanResult != VK_SUCCESS) {
        renderer->logicalDevice = VK_NULL_HANDLE;
        CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateDevice, 0);
    }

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

    replace_once([=[
static bool VULKAN_INTERNAL_PrepareVulkan(
]=] [=[
static void SLASH_DestroyPreparedVulkan(VulkanRenderer *renderer)
{
    if (renderer->instance != VK_NULL_HANDLE && renderer->vkDestroyInstance != NULL) {
        renderer->vkDestroyInstance(renderer->instance, NULL);
    }
    renderer->instance = VK_NULL_HANDLE;
    if (renderer->props != 0) {
        SDL_DestroyProperties(renderer->props);
        renderer->props = 0;
    }
}

static bool VULKAN_INTERNAL_PrepareVulkan(
]=])

    replace_once([=[
    if (!VULKAN_INTERNAL_DeterminePhysicalDevice(renderer, features)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "Vulkan: Failed to determine a suitable physical device");
        return false;
    }
]=] [=[
    if (!VULKAN_INTERNAL_DeterminePhysicalDevice(renderer, features)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "Vulkan: Failed to determine a suitable physical device");
        SLASH_DestroyPreparedVulkan(renderer);
        return false;
    }
]=])

    replace_once([=[
    if (!VULKAN_INTERNAL_CreateLogicalDevice(renderer, &features)) {
        SET_STRING_ERROR("Failed to create logical device!");
        SDL_free(renderer);
        SDL_Vulkan_UnloadLibrary();
        return NULL;
    }
]=] [=[
    if (!VULKAN_INTERNAL_CreateLogicalDevice(renderer, &features)) {
        SET_STRING_ERROR("Failed to create logical device!");
        SLASH_DestroyPreparedVulkan(renderer);
        SDL_free(renderer);
        SDL_Vulkan_UnloadLibrary();
        return NULL;
    }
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

set(file src/gpu/metal/SDL_gpu_metal.m)
file(READ ${file} text)
if(NOT text MATCHES "Could not grow buffer container")
    function(slash_metal_replace_once original patched)
        string(FIND "${text}" "${original}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "${file} no longer has the code the Metal buffer allocation patch changes:\n${original}")
        endif()
        math(EXPR after_at "${at} + 1")
        string(SUBSTRING "${text}" ${after_at} -1 rest)
        string(FIND "${rest}" "${original}" second_at)
        if(NOT second_at EQUAL -1)
            message(FATAL_ERROR "${file} matched the Metal buffer allocation patch anchor more than once:\n${original}")
        endif()
        string(REPLACE "${original}" "${patched}" changed "${text}")
        set(text "${changed}" PARENT_SCOPE)
    endfunction()

    slash_metal_replace_once([=[
    bufferHandle = [renderer->device newBufferWithLength:size options:resourceOptions];
    if (bufferHandle == NULL) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not create buffer");
        return NULL;
    }

    metalBuffer = SDL_calloc(1, sizeof(MetalBuffer));
    metalBuffer->handle = bufferHandle;
    SDL_SetAtomicInt(&metalBuffer->referenceCount, 0);
]=] [=[
    bufferHandle = [renderer->device newBufferWithLength:size options:resourceOptions];
    if (bufferHandle == NULL) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not create buffer");
        SDL_SetError("Could not create buffer");
        return NULL;
    }

    metalBuffer = SDL_calloc(1, sizeof(MetalBuffer));
    if (metalBuffer == NULL) {
        bufferHandle = nil;
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not create buffer");
        SDL_SetError("Could not create buffer");
        return NULL;
    }
    metalBuffer->handle = bufferHandle;
    SDL_SetAtomicInt(&metalBuffer->referenceCount, 0);
]=])

    slash_metal_replace_once([=[
    MetalBufferContainer *container = SDL_calloc(1, sizeof(MetalBufferContainer));
    MTLResourceOptions resourceOptions;

    container->size = size;
    container->bufferCapacity = 1;
    container->bufferCount = 1;
    container->buffers = SDL_calloc(
        container->bufferCapacity, sizeof(MetalBuffer *));
    container->isPrivate = isPrivate;
    container->isWriteOnly = isWriteOnly;
    container->debugName = NULL;
    if (container->debugName != NULL) {
        container->debugName = SDL_strdup(debugName);
    }

    if (isPrivate) {
        resourceOptions = MTLResourceStorageModePrivate;
    } else {
        if (isWriteOnly) {
            resourceOptions = MTLResourceCPUCacheModeWriteCombined;
        } else {
            resourceOptions = MTLResourceCPUCacheModeDefaultCache;
        }
    }

    container->buffers[0] = METAL_INTERNAL_CreateBuffer(
        renderer,
        size,
        resourceOptions,
        debugName);

    container->activeBuffer = container->buffers[0];

    return container;
]=] [=[
    MetalBufferContainer *container = SDL_calloc(1, sizeof(MetalBufferContainer));
    MTLResourceOptions resourceOptions;
    MetalBuffer *buffer;

    if (container == NULL) {
        SDL_SetError("Could not create buffer");
        return NULL;
    }

    container->size = size;
    container->bufferCapacity = 1;
    container->bufferCount = 1;
    container->buffers = SDL_calloc(
        container->bufferCapacity, sizeof(MetalBuffer *));
    if (container->buffers == NULL) {
        SDL_free(container);
        SDL_SetError("Could not create buffer");
        return NULL;
    }
    container->isPrivate = isPrivate;
    container->isWriteOnly = isWriteOnly;
    container->debugName = NULL;
    if (container->debugName != NULL) {
        container->debugName = SDL_strdup(debugName);
    }

    if (isPrivate) {
        resourceOptions = MTLResourceStorageModePrivate;
    } else {
        if (isWriteOnly) {
            resourceOptions = MTLResourceCPUCacheModeWriteCombined;
        } else {
            resourceOptions = MTLResourceCPUCacheModeDefaultCache;
        }
    }

    buffer = METAL_INTERNAL_CreateBuffer(
        renderer,
        size,
        resourceOptions,
        debugName);
    if (buffer == NULL) {
        if (container->debugName != NULL) {
            SDL_free(container->debugName);
        }
        SDL_free(container->buffers);
        SDL_free(container);
        return NULL;
    }

    container->buffers[0] = buffer;
    container->activeBuffer = buffer;

    return container;
]=])

    slash_metal_replace_once([=[
    if (cycle && SDL_GetAtomicInt(&container->activeBuffer->referenceCount) > 0) {
        for (i = 0; i < container->bufferCount; i += 1) {
            if (SDL_GetAtomicInt(&container->buffers[i]->referenceCount) == 0) {
                container->activeBuffer = container->buffers[i];
                return container->activeBuffer;
            }
        }

        EXPAND_ARRAY_IF_NEEDED(
            container->buffers,
            MetalBuffer *,
            container->bufferCount + 1,
            container->bufferCapacity,
            container->bufferCapacity + 1);

        if (container->isPrivate) {
            resourceOptions = MTLResourceStorageModePrivate;
        } else {
            if (container->isWriteOnly) {
                resourceOptions = MTLResourceCPUCacheModeWriteCombined;
            } else {
                resourceOptions = MTLResourceCPUCacheModeDefaultCache;
            }
        }

        container->buffers[container->bufferCount] = METAL_INTERNAL_CreateBuffer(
            renderer,
            container->size,
            resourceOptions,
            container->debugName);
        container->bufferCount += 1;

        container->activeBuffer = container->buffers[container->bufferCount - 1];
    }
]=] [=[
    if (cycle && container->activeBuffer != NULL &&
        SDL_GetAtomicInt(&container->activeBuffer->referenceCount) > 0) {
        MetalBuffer *newBuffer;

        for (i = 0; i < container->bufferCount; i += 1) {
            if (SDL_GetAtomicInt(&container->buffers[i]->referenceCount) == 0) {
                container->activeBuffer = container->buffers[i];
                return container->activeBuffer;
            }
        }

        if (container->isPrivate) {
            resourceOptions = MTLResourceStorageModePrivate;
        } else {
            if (container->isWriteOnly) {
                resourceOptions = MTLResourceCPUCacheModeWriteCombined;
            } else {
                resourceOptions = MTLResourceCPUCacheModeDefaultCache;
            }
        }

        newBuffer = METAL_INTERNAL_CreateBuffer(
            renderer,
            container->size,
            resourceOptions,
            container->debugName);
        if (newBuffer == NULL) {
            return container->activeBuffer;
        }

        if (container->bufferCount >= container->bufferCapacity) {
            Uint32 newCapacity;
            MetalBuffer **newBuffers;
            if (container->bufferCapacity == SDL_MAX_UINT32) {
                newBuffer->handle = nil;
                SDL_free(newBuffer);
                SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not grow buffer container");
                return container->activeBuffer;
            }
            newCapacity = container->bufferCapacity + 1;
            if ((size_t)newCapacity > SDL_SIZE_MAX / sizeof(MetalBuffer *)) {
                newBuffer->handle = nil;
                SDL_free(newBuffer);
                SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not grow buffer container");
                return container->activeBuffer;
            }
            newBuffers = (MetalBuffer **)SDL_realloc(
                container->buffers,
                sizeof(MetalBuffer *) * (size_t)newCapacity);
            if (newBuffers == NULL) {
                newBuffer->handle = nil;
                SDL_free(newBuffer);
                SDL_LogError(SDL_LOG_CATEGORY_GPU, "Could not grow buffer container");
                return container->activeBuffer;
            }
            container->buffers = newBuffers;
            container->bufferCapacity = newCapacity;
        }

        container->buffers[container->bufferCount] = newBuffer;
        container->bufferCount += 1;

        container->activeBuffer = newBuffer;
    }
]=])

    slash_metal_replace_once([=[
        MetalBuffer *buffer = METAL_INTERNAL_PrepareBufferForWrite(renderer, container, cycle);
        return [buffer->handle contents];
]=] [=[
        MetalBuffer *buffer = METAL_INTERNAL_PrepareBufferForWrite(renderer, container, cycle);
        if (buffer == NULL || (cycle && SDL_GetAtomicInt(&buffer->referenceCount) > 0)) {
            SDL_SetError("Could not map an unused Metal transfer buffer");
            return NULL;
        }
        return [buffer->handle contents];
]=])

    file(WRITE ${file} "${text}")
endif()
