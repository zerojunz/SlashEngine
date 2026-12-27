if(NOT DEFINED SDL3_SOURCE_DIR OR NOT DEFINED OUT_DIR)
    message(FATAL_ERROR "SDL3_SOURCE_DIR and OUT_DIR are required")
endif()

function(extract_between out_var text start_anchor end_anchor label)
    string(FIND "${text}" "${start_anchor}" start_pos)
    if(start_pos EQUAL -1)
        message(FATAL_ERROR "Missing start anchor for ${label}: ${start_anchor}")
    endif()
    string(FIND "${text}" "${end_anchor}" end_pos)
    if(end_pos EQUAL -1 OR end_pos LESS_EQUAL start_pos)
        message(FATAL_ERROR "Missing end anchor for ${label}: ${end_anchor}")
    endif()
    math(EXPR length "${end_pos} - ${start_pos}")
    string(SUBSTRING "${text}" ${start_pos} ${length} slice)
    set(${out_var} "${slice}" PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${OUT_DIR}")

file(READ "${SDL3_SOURCE_DIR}/src/gpu/vulkan/SDL_gpu_vulkan.c" vk_text)
extract_between(validate_slice "${vk_text}"
    "static bool SLASH_IsVulkanVersionAtLeast(Uint32 version, Uint32 major, Uint32 minor)"
    "static void VULKAN_INTERNAL_AddDeviceFeatures("
    "ValidateOptInFeatures")
extract_between(core_slice "${vk_text}"
    "static Uint8 VULKAN_INTERNAL_CreateInstance("
    "static void VULKAN_INTERNAL_LoadEntryPoints(void)"
    "CreateInstance..CreateLogicalDevice")
extract_between(prepare_slice "${vk_text}"
    "static void SLASH_DestroyPreparedVulkan(VulkanRenderer *renderer)"
    "    // FIXME: just move this into this function"
    "DestroyPreparedVulkan..CreateDevice")
extract_between(vk_query_slice "${vk_text}"
    "bool SDL_SlashVulkanBufferInt64Atomics(SDL_GPUDevice *device);"
    "#endif // SDL_GPU_VULKAN"
    "SDL_SlashVulkanBufferInt64Atomics")

file(READ "${SDL3_SOURCE_DIR}/src/gpu/SDL_gpu.c" gpu_text)
string(FIND "${gpu_text}" "bool SDL_SlashGPUBufferInt64Atomics(SDL_GPUDevice *device);" gpu_start)
if(gpu_start EQUAL -1)
    message(FATAL_ERROR "Missing SDL_SlashGPUBufferInt64Atomics in src/gpu/SDL_gpu.c")
endif()
string(SUBSTRING "${gpu_text}" ${gpu_start} -1 gpu_query_slice)

file(WRITE "${OUT_DIR}/SDL_gpu_vulkan_vkfuncs.h" [=[
#ifdef VULKAN_INSTANCE_FUNCTION
VULKAN_INSTANCE_FUNCTION(vkGetDeviceProcAddr)
VULKAN_INSTANCE_FUNCTION(vkCreateDevice)
VULKAN_INSTANCE_FUNCTION(vkDestroyInstance)
VULKAN_INSTANCE_FUNCTION(vkEnumeratePhysicalDevices)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceFeatures)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceFeatures2)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceQueueFamilyProperties)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceMemoryProperties)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceProperties)
VULKAN_INSTANCE_FUNCTION(vkGetPhysicalDeviceProperties2KHR)
#endif
#ifdef VULKAN_DEVICE_FUNCTION
VULKAN_DEVICE_FUNCTION(vkGetDeviceQueue)
#endif
#undef VULKAN_GLOBAL_FUNCTION
#undef VULKAN_INSTANCE_FUNCTION
#undef VULKAN_DEVICE_FUNCTION
]=])
file(WRITE "${OUT_DIR}/sdl_vulkan_int64_atomics_slice.inc"
    "${validate_slice}\n${core_slice}\n${prepare_slice}\n    (void)i;\n    result = (SDL_GPUDevice *)renderer;\n    return result;\n}\n\n${vk_query_slice}\n${gpu_query_slice}\n")
