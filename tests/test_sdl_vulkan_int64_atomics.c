#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#define VK_ENABLE_BETA_EXTENSIONS
// clang-format off
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_beta.h>
// clang-format on

typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef int32_t Sint32;
typedef uint64_t Uint64;
typedef Uint32 SDL_PropertiesID;
typedef void SDL_GPURenderer;

#define SDL_GPU_VULKAN 1
#define SDL_VERSION 3004018
#define SDL_MAX_UINT32 UINT32_MAX
#define SDL_LOG_CATEGORY_GPU 0
#define SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN "SDL.gpu.device.create.shaders.spirv"
#define SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN "SDL.gpu.device.create.debugmode"
#define SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN "SDL.gpu.device.create.preferlowpower"
#define SDL_PROP_GPU_DEVICE_CREATE_VERBOSE_BOOLEAN "SDL.gpu.device.create.verbose"
#define SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN                                      \
    "SDL.gpu.device.create.feature.anisotropy"
#define SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN                                  \
    "SDL.gpu.device.create.feature.depth_clamping"
#define SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN                                   \
    "SDL.gpu.device.create.feature.clip_distance"
#define SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN                    \
    "SDL.gpu.device.create.feature.indirect_draw_first_instance"
#define SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN                    \
    "SDL.gpu.device.create.vulkan.require_hardware_acceleration"
#define SDL_PROP_GPU_DEVICE_NAME_STRING "SDL.gpu.device.name"
#define SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING "SDL.gpu.device.driver_version"
#define SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING "SDL.gpu.device.driver_name"
#define SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING "SDL.gpu.device.driver_info"
#define SDL_zero(x) memset(&(x), 0, sizeof(x))
#define SDL_zerop(x) memset((x), 0, sizeof(*(x)))
#define SDL_calloc calloc
#define SDL_free free
#define SDL_memcpy memcpy
#define SDL_strcmp strcmp
#define SDL_snprintf snprintf
#define SDL_arraysize(a) (sizeof(a) / sizeof((a)[0]))
#define SDL_assert(x) ((void)(x))
#define SDL_stack_alloc(type, count) ((type*)calloc((count) > 0 ? (count) : 1, sizeof(type)))
#define SDL_stack_free(ptr) free(ptr)
#define SDL_LogInfo(...) ((void)0)
#define SDL_LogWarn(...) ((void)0)
#define SDL_LogError(...) ((void)0)
#define SDL_SetError(...) ((void)0)
#define SET_STRING_ERROR(...) ((void)0)
#define SDL_GetError() "mock error"
#define CHECK_VULKAN_ERROR_AND_RETURN(result, fn, ret)                                             \
    do {                                                                                           \
        if ((result) != VK_SUCCESS) {                                                              \
            return (ret);                                                                          \
        }                                                                                          \
    } while (0)

typedef struct SDL_VideoDevice {
    void* Vulkan_CreateSurface;
} SDL_VideoDevice;

typedef struct SDL_GPUDevice {
    const char* backend;
    SDL_GPURenderer* driverData;
} SDL_GPUDevice;

typedef struct VulkanExtensions {
    bool KHR_driver_properties;
    bool KHR_portability_subset;
    bool MSFT_layered_driver;
} VulkanExtensions;

typedef struct VulkanFeatures {
    Uint32 desiredApiVersion;
    VkPhysicalDeviceFeatures desiredVulkan10DeviceFeatures;
    VkPhysicalDeviceVulkan11Features desiredVulkan11DeviceFeatures;
    VkPhysicalDeviceVulkan12Features desiredVulkan12DeviceFeatures;
    VkPhysicalDeviceVulkan13Features desiredVulkan13DeviceFeatures;

    bool usesCustomVulkanOptions;
    void* slashExtensionFeatures;

    Uint32 additionalDeviceExtensionCount;
    const char** additionalDeviceExtensionNames;
    Uint32 additionalInstanceExtensionCount;
    const char** additionalInstanceExtensionNames;
} VulkanFeatures;

typedef struct SDL_SlashVulkanXrHooks {
    void* userdata;
    VkResult (*createInstance)(void* userdata, const VkInstanceCreateInfo* createInfo,
                               PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance* instance);
    VkResult (*choosePhysicalDevice)(void* userdata, VkInstance instance,
                                     VkPhysicalDevice* physicalDevice);
    VkResult (*createDevice)(void* userdata, VkPhysicalDevice physicalDevice,
                             const VkDeviceCreateInfo* createInfo,
                             PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkDevice* device);
} SDL_SlashVulkanXrHooks;

typedef struct VulkanRenderer {
    VkInstance instance;
    VkPhysicalDevice physicalDevice;
    VkPhysicalDeviceProperties2KHR physicalDeviceProperties;
    VkPhysicalDeviceDriverPropertiesKHR physicalDeviceDriverProperties;
    VkDevice logicalDevice;
    SDL_PropertiesID props;
    Uint32 allowedFramesInFlight;

    bool debugMode;
    bool preferLowPower;
    bool requireHardwareAcceleration;
    const SDL_SlashVulkanXrHooks* slashXrHooks;

    VulkanExtensions supports;
    bool supportsDebugUtils;
    bool supportsColorspace;
    bool supportsPhysicalDeviceProperties2;
    bool supportsPortabilityEnumeration;
    bool supportsFillModeNonSolid;
    bool supportsMultiDrawIndirect;
    bool slashBufferInt64Atomics;
    Uint32 slashInstanceApiVersion;

    VkPhysicalDeviceMemoryProperties memoryProperties;
    Uint32 queueFamilyIndex;
    VkQueue unifiedQueue;

    PFN_vkDestroyInstance vkDestroyInstance;
    PFN_vkDestroyDevice vkDestroyDevice;
    PFN_vkEnumeratePhysicalDevices vkEnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties;
    PFN_vkGetPhysicalDeviceProperties2KHR vkGetPhysicalDeviceProperties2KHR;
    PFN_vkGetPhysicalDeviceFeatures vkGetPhysicalDeviceFeatures;
    PFN_vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceFeatures2;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties;
    PFN_vkEnumerateDeviceExtensionProperties vkEnumerateDeviceExtensionProperties;
    PFN_vkCreateDevice vkCreateDevice;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr;
    PFN_vkGetDeviceQueue vkGetDeviceQueue;
} VulkanRenderer;

typedef struct MockPhysicalDevice {
    Uint32 api_version;
    VkPhysicalDeviceType type;
    Uint64 vram_bytes;
    bool has_portability;
    bool has_driver_props;
    bool has_shader_int64;
    bool has_buffer_int64_atomics;
    bool has_bda;
    bool has_non_uniform;
    bool has_ray_query;
    bool has_as;
} MockPhysicalDevice;

typedef struct MockState {
    bool has_enumerate_instance_version;
    bool has_features2;
    bool has_destroy_instance;
    Uint32 loader_version;
    VkResult enumerate_instance_version_result;
    Uint32 instance_api_history[4];
    int create_instance_calls;
    int instances_created;
    int instances_destroyed;
    bool fail_instance_12;
    bool fail_instance_always;
    int xr_create_instance_calls;

    int props_created;
    int props_destroyed;
    SDL_PropertiesID next_props_id;
    bool props_has_options;
    VulkanFeatures props_features;
    const SDL_SlashVulkanXrHooks* props_xr_hooks;
    int load_library_calls;
    int unload_library_calls;

    MockPhysicalDevice devices[4];
    Uint32 device_count;
    VkPhysicalDevice xr_device;

    int features2_calls;
    int create_device_calls;
    int xr_create_device_calls;
    int destroy_device_calls;
    VkPhysicalDevice create_device_physical_history[4];
    VkResult fail_first_create_result;
    bool fail_when_int64_pair_present;
    bool strip_int64_in_hook;
    bool strip_buffer_atomic_in_hook;

    bool last_had_p_enabled_features;
    bool last_shader_int64;
    bool last_buffer_int64_atomics;
    bool last_bda;
    bool last_non_uniform;
    bool last_portability_swizzle;
    bool last_ray_query;
    bool last_as;
    bool last_extension_next_intact;
} MockState;

typedef struct RayFixture {
    VkPhysicalDeviceRayQueryFeaturesKHR rq;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as;
    const char* ray_ext;
    VulkanFeatures features;
} RayFixture;

static MockState g_mock;
static int g_failures = 0;

static void check(bool condition, const char* name) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", name);
        ++g_failures;
    }
}

static const MockPhysicalDevice* find_mock_device(VkPhysicalDevice physical) {
    uintptr_t idx = (uintptr_t)physical;
    if (idx == 0 || idx > g_mock.device_count) {
        return NULL;
    }
    return &g_mock.devices[idx - 1];
}

static VkPhysicalDevice mock_handle(Uint32 index) {
    return (VkPhysicalDevice)(uintptr_t)(index + 1);
}

static bool SDL_Vulkan_LoadLibrary(const char* path) {
    (void)path;
    ++g_mock.load_library_calls;
    return true;
}

static void SDL_Vulkan_UnloadLibrary(void) {
    ++g_mock.unload_library_calls;
}

static bool SDL_GetBooleanProperty(SDL_PropertiesID props, const char* name, bool default_value) {
    (void)props;
    if (strcmp(name, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN) == 0) {
        return true;
    }
    if (strcmp(name, SDL_PROP_GPU_DEVICE_CREATE_VERBOSE_BOOLEAN) == 0 ||
        strcmp(name, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN) == 0 ||
        strcmp(name, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN) == 0 ||
        strcmp(name, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN) ==
            0) {
        return false;
    }
    return default_value;
}

static void* SDL_GetPointerProperty(SDL_PropertiesID props, const char* name, void* default_value) {
    (void)props;
    if (strcmp(name, "SlashEngine.gpu.vulkan.xr_hooks") == 0) {
        return (void*)g_mock.props_xr_hooks;
    }
    return default_value;
}

static SDL_PropertiesID SDL_CreateProperties(void) {
    ++g_mock.props_created;
    return ++g_mock.next_props_id;
}

static void SDL_DestroyProperties(SDL_PropertiesID props) {
    check(props != 0, "SDL_DestroyProperties receives valid id");
    ++g_mock.props_destroyed;
}

static bool SDL_SetStringProperty(SDL_PropertiesID props, const char* name, const char* value) {
    (void)props;
    (void)name;
    (void)value;
    return true;
}

static const char* const* SDL_Vulkan_GetInstanceExtensions(Uint32* count) {
    static const char* exts[] = {"VK_KHR_surface"};
    *count = 1;
    return exts;
}

static bool SDL_Vulkan_GetPresentationSupport(VkInstance instance, VkPhysicalDevice physical,
                                              Uint32 queue_family) {
    (void)instance;
    (void)physical;
    (void)queue_family;
    return true;
}

static void VULKAN_INTERNAL_LoadEntryPoints(void) {}

static void VULKAN_INTERNAL_AddOptInVulkanOptions(SDL_PropertiesID props, VulkanRenderer* renderer,
                                                  VulkanFeatures* features) {
    (void)props;
    (void)renderer;
    if (g_mock.props_has_options) {
        VkPhysicalDeviceFeatures defaults = features->desiredVulkan10DeviceFeatures;
        *features = g_mock.props_features;
        features->desiredVulkan10DeviceFeatures.independentBlend |= defaults.independentBlend;
        features->desiredVulkan10DeviceFeatures.sampleRateShading |= defaults.sampleRateShading;
        features->desiredVulkan10DeviceFeatures.imageCubeArray |= defaults.imageCubeArray;
    }
}

static Uint8 VULKAN_INTERNAL_CheckInstanceExtensions(const char** names, Uint32 count,
                                                     bool* debug_utils, bool* colorspace,
                                                     bool* props2, bool* portability,
                                                     int* first_unsupported) {
    (void)names;
    (void)count;
    *debug_utils = false;
    *colorspace = false;
    *props2 = true;
    *portability = false;
    *first_unsupported = 0;
    return 1;
}

static Uint8 VULKAN_INTERNAL_CheckValidationLayers(const char** layers, Uint32 count) {
    (void)layers;
    (void)count;
    return 0;
}

static bool VULKAN_INTERNAL_ValidateOptInVulkan10Features(VkPhysicalDeviceFeatures* req,
                                                          VkPhysicalDeviceFeatures* sup) {
    if (req->shaderInt64 && !sup->shaderInt64) {
        return false;
    }
    return true;
}

static bool VULKAN_INTERNAL_ValidateOptInVulkan11Features(VkPhysicalDeviceVulkan11Features* req,
                                                          VkPhysicalDeviceVulkan11Features* sup) {
    (void)req;
    (void)sup;
    return true;
}

static bool VULKAN_INTERNAL_ValidateOptInVulkan12Features(VkPhysicalDeviceVulkan12Features* req,
                                                          VkPhysicalDeviceVulkan12Features* sup) {
    if (req->bufferDeviceAddress && !sup->bufferDeviceAddress) {
        return false;
    }
    if (req->shaderSampledImageArrayNonUniformIndexing &&
        !sup->shaderSampledImageArrayNonUniformIndexing) {
        return false;
    }
    if (req->shaderBufferInt64Atomics && !sup->shaderBufferInt64Atomics) {
        return false;
    }
    return true;
}

static bool VULKAN_INTERNAL_ValidateOptInVulkan13Features(VkPhysicalDeviceVulkan13Features* req,
                                                          VkPhysicalDeviceVulkan13Features* sup) {
    (void)req;
    (void)sup;
    return true;
}

static Uint8 VULKAN_INTERNAL_CheckDeviceExtensions(VulkanRenderer* renderer,
                                                   VulkanFeatures* features,
                                                   VkPhysicalDevice physical,
                                                   VulkanExtensions* exts) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    (void)renderer;
    if (!dev) {
        return 0;
    }
    exts->KHR_driver_properties = dev->has_driver_props;
    exts->KHR_portability_subset = dev->has_portability;
    exts->MSFT_layered_driver = false;
    for (Uint32 i = 0; i < features->additionalDeviceExtensionCount; ++i) {
        if (strcmp(features->additionalDeviceExtensionNames[i], VK_KHR_RAY_QUERY_EXTENSION_NAME) ==
                0 &&
            !dev->has_ray_query) {
            return 0;
        }
    }
    return 1;
}

static Uint32 GetDeviceExtensionCount(VulkanExtensions* exts) {
    return exts->KHR_portability_subset ? 2u : 1u;
}

static void CreateDeviceExtensionArray(VulkanExtensions* exts, const char** names) {
    names[0] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    if (exts->KHR_portability_subset) {
        names[1] = "VK_KHR_portability_subset";
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL mock_vkEnumerateInstanceVersion(uint32_t* version) {
    if (g_mock.enumerate_instance_version_result != VK_SUCCESS) {
        return g_mock.enumerate_instance_version_result;
    }
    *version = g_mock.loader_version;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL mock_vkCreateInstance(const VkInstanceCreateInfo* create_info,
                                                            const VkAllocationCallbacks* alloc,
                                                            VkInstance* instance) {
    (void)alloc;
    Uint32 api = create_info->pApplicationInfo ? create_info->pApplicationInfo->apiVersion : 0;
    if (g_mock.create_instance_calls < 4) {
        g_mock.instance_api_history[g_mock.create_instance_calls] = api;
    }
    ++g_mock.create_instance_calls;
    if (g_mock.fail_instance_always || (g_mock.fail_instance_12 && api >= VK_API_VERSION_1_2)) {
        *instance = (VkInstance)(uintptr_t)0xdead;
        return VK_ERROR_INCOMPATIBLE_DRIVER;
    }
    ++g_mock.instances_created;
    *instance = (VkInstance)(uintptr_t)0x1000;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL mock_vkDestroyInstance(VkInstance instance,
                                                         const VkAllocationCallbacks* alloc) {
    (void)alloc;
    check(instance == (VkInstance)(uintptr_t)0x1000, "vkDestroyInstance receives valid instance");
    ++g_mock.instances_destroyed;
}

static VKAPI_ATTR void VKAPI_CALL mock_vkDestroyDevice(VkDevice device,
                                                       const VkAllocationCallbacks* alloc) {
    (void)device;
    (void)alloc;
    ++g_mock.destroy_device_calls;
}

static VKAPI_ATTR VkResult VKAPI_CALL mock_vkEnumeratePhysicalDevices(VkInstance instance,
                                                                      uint32_t* count,
                                                                      VkPhysicalDevice* devices) {
    (void)instance;
    if (!devices) {
        *count = g_mock.device_count;
        return VK_SUCCESS;
    }
    for (Uint32 i = 0; i < *count && i < g_mock.device_count; ++i) {
        devices[i] = mock_handle(i);
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL
mock_vkGetPhysicalDeviceProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties* props) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    memset(props, 0, sizeof(*props));
    if (!dev) {
        return;
    }
    props->apiVersion = dev->api_version;
    props->limits.subPixelPrecisionBits = 8;
    props->limits.standardSampleLocations = VK_TRUE;
    props->deviceType = dev->type;
}

static VKAPI_ATTR void VKAPI_CALL mock_vkGetPhysicalDeviceProperties2KHR(
    VkPhysicalDevice physical, VkPhysicalDeviceProperties2KHR* props) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    mock_vkGetPhysicalDeviceProperties(physical, &props->properties);
    VkBaseOutStructure* next = (VkBaseOutStructure*)props->pNext;
    while (next != NULL) {
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES_KHR && dev) {
            VkPhysicalDeviceDriverPropertiesKHR* driver =
                (VkPhysicalDeviceDriverPropertiesKHR*)next;
            driver->conformanceVersion.major = 1;
        }
        next = next->pNext;
    }
}

static VKAPI_ATTR void VKAPI_CALL
mock_vkGetPhysicalDeviceFeatures(VkPhysicalDevice physical, VkPhysicalDeviceFeatures* features) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    memset(features, 0, sizeof(*features));
    if (!dev) {
        return;
    }
    features->independentBlend = VK_TRUE;
    features->sampleRateShading = VK_TRUE;
    features->imageCubeArray = VK_TRUE;
    features->shaderInt64 = dev->has_shader_int64 ? VK_TRUE : VK_FALSE;
}

static VKAPI_ATTR void VKAPI_CALL
mock_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physical, VkPhysicalDeviceFeatures2* features) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    ++g_mock.features2_calls;
    mock_vkGetPhysicalDeviceFeatures(physical, &features->features);
    VkBaseOutStructure* next = (VkBaseOutStructure*)features->pNext;
    while (next != NULL) {
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES && dev) {
            VkPhysicalDeviceVulkan12Features* vk12 = (VkPhysicalDeviceVulkan12Features*)next;
            vk12->shaderBufferInt64Atomics = dev->has_buffer_int64_atomics ? VK_TRUE : VK_FALSE;
            vk12->bufferDeviceAddress = dev->has_bda ? VK_TRUE : VK_FALSE;
            vk12->shaderSampledImageArrayNonUniformIndexing =
                dev->has_non_uniform ? VK_TRUE : VK_FALSE;
        }
        next = next->pNext;
    }
}

static VKAPI_ATTR void VKAPI_CALL mock_vkGetPhysicalDeviceMemoryProperties(
    VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties* mem) {
    const MockPhysicalDevice* dev = find_mock_device(physical);
    memset(mem, 0, sizeof(*mem));
    if (!dev) {
        return;
    }
    mem->memoryHeapCount = 1;
    mem->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
    mem->memoryHeaps[0].size = dev->vram_bytes;
}

static VKAPI_ATTR void VKAPI_CALL mock_vkGetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice physical, uint32_t* count, VkQueueFamilyProperties* props) {
    (void)physical;
    if (!props) {
        *count = 1;
        return;
    }
    props[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    props[0].queueCount = 1;
}

static void record_create_info(const VkDeviceCreateInfo* info) {
    g_mock.last_had_p_enabled_features = (info->pEnabledFeatures != NULL);
    g_mock.last_shader_int64 =
        info->pEnabledFeatures != NULL && info->pEnabledFeatures->shaderInt64 == VK_TRUE;
    g_mock.last_buffer_int64_atomics = false;
    g_mock.last_bda = false;
    g_mock.last_non_uniform = false;
    g_mock.last_portability_swizzle = false;
    g_mock.last_ray_query = false;
    g_mock.last_as = false;
    g_mock.last_extension_next_intact = false;

    const VkBaseInStructure* node = (const VkBaseInStructure*)info->pNext;
    while (node != NULL) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            const VkPhysicalDeviceFeatures2* f2 = (const VkPhysicalDeviceFeatures2*)node;
            if (f2->features.shaderInt64 == VK_TRUE) {
                g_mock.last_shader_int64 = true;
            }
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
            const VkPhysicalDeviceVulkan12Features* vk12 =
                (const VkPhysicalDeviceVulkan12Features*)node;
            g_mock.last_buffer_int64_atomics = (vk12->shaderBufferInt64Atomics == VK_TRUE);
            g_mock.last_bda = (vk12->bufferDeviceAddress == VK_TRUE);
            g_mock.last_non_uniform = (vk12->shaderSampledImageArrayNonUniformIndexing == VK_TRUE);
        } else if (node->sType ==
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR) {
            const VkPhysicalDevicePortabilitySubsetFeaturesKHR* p =
                (const VkPhysicalDevicePortabilitySubsetFeaturesKHR*)node;
            g_mock.last_portability_swizzle = (p->imageViewFormatSwizzle == VK_TRUE);
        } else if (node->sType ==
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR) {
            const VkPhysicalDeviceAccelerationStructureFeaturesKHR* as =
                (const VkPhysicalDeviceAccelerationStructureFeaturesKHR*)node;
            g_mock.last_as = (as->accelerationStructure == VK_TRUE);
            g_mock.last_extension_next_intact = (as->pNext != NULL);
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR) {
            const VkPhysicalDeviceRayQueryFeaturesKHR* rq =
                (const VkPhysicalDeviceRayQueryFeaturesKHR*)node;
            g_mock.last_ray_query = (rq->rayQuery == VK_TRUE);
        }
        node = node->pNext;
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL mock_vkCreateDevice(VkPhysicalDevice physical,
                                                          const VkDeviceCreateInfo* info,
                                                          const VkAllocationCallbacks* alloc,
                                                          VkDevice* device) {
    (void)alloc;
    if (g_mock.create_device_calls < 4) {
        g_mock.create_device_physical_history[g_mock.create_device_calls] = physical;
    }
    ++g_mock.create_device_calls;
    record_create_info(info);

    if (g_mock.fail_first_create_result != VK_SUCCESS && g_mock.create_device_calls == 1) {
        if (!g_mock.fail_when_int64_pair_present ||
            (g_mock.last_shader_int64 && g_mock.last_buffer_int64_atomics)) {
            *device = (VkDevice)(uintptr_t)0xbeef;
            return g_mock.fail_first_create_result;
        }
    }

    if (g_mock.strip_int64_in_hook || g_mock.strip_buffer_atomic_in_hook) {
        VkBaseOutStructure* node = (VkBaseOutStructure*)info->pNext;
        while (node != NULL) {
            if (g_mock.strip_int64_in_hook &&
                node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
                ((VkPhysicalDeviceFeatures2*)node)->features.shaderInt64 = VK_FALSE;
            }
            if (g_mock.strip_buffer_atomic_in_hook &&
                node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
                ((VkPhysicalDeviceVulkan12Features*)node)->shaderBufferInt64Atomics = VK_FALSE;
            }
            node = node->pNext;
        }
    }

    *device = (VkDevice)(uintptr_t)0x2000;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL mock_vkGetDeviceQueue(VkDevice device, uint32_t family,
                                                        uint32_t index, VkQueue* queue) {
    (void)device;
    (void)family;
    (void)index;
    *queue = (VkQueue)(uintptr_t)0x3000;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL mock_vkGetDeviceProcAddr(VkDevice device,
                                                                         const char* name) {
    (void)device;
    if (strcmp(name, "vkGetDeviceQueue") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetDeviceQueue;
    }
    return NULL;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL mock_vkGetInstanceProcAddr(VkInstance instance,
                                                                           const char* name) {
    if (strcmp(name, "vkEnumerateInstanceVersion") == 0) {
        return g_mock.has_enumerate_instance_version
                   ? (PFN_vkVoidFunction)mock_vkEnumerateInstanceVersion
                   : NULL;
    }
    if (instance == VK_NULL_HANDLE) {
        return NULL;
    }
    if (strcmp(name, "vkDestroyInstance") == 0) {
        return g_mock.has_destroy_instance ? (PFN_vkVoidFunction)mock_vkDestroyInstance : NULL;
    }
    if (strcmp(name, "vkGetPhysicalDeviceFeatures2") == 0) {
        return g_mock.has_features2 ? (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceFeatures2 : NULL;
    }
    if (strcmp(name, "vkEnumeratePhysicalDevices") == 0) {
        return (PFN_vkVoidFunction)mock_vkEnumeratePhysicalDevices;
    }
    if (strcmp(name, "vkGetPhysicalDeviceProperties") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceProperties;
    }
    if (strcmp(name, "vkGetPhysicalDeviceProperties2KHR") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceProperties2KHR;
    }
    if (strcmp(name, "vkGetPhysicalDeviceFeatures") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceFeatures;
    }
    if (strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceMemoryProperties;
    }
    if (strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetPhysicalDeviceQueueFamilyProperties;
    }
    if (strcmp(name, "vkCreateDevice") == 0) {
        return (PFN_vkVoidFunction)mock_vkCreateDevice;
    }
    if (strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return (PFN_vkVoidFunction)mock_vkGetDeviceProcAddr;
    }
    return NULL;
}

static PFN_vkCreateInstance vkCreateInstance = mock_vkCreateInstance;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = mock_vkGetInstanceProcAddr;

static VkResult mock_xr_create_instance(void* userdata, const VkInstanceCreateInfo* create_info,
                                        PFN_vkGetInstanceProcAddr get_proc, VkInstance* instance) {
    (void)userdata;
    (void)get_proc;
    ++g_mock.xr_create_instance_calls;
    return mock_vkCreateInstance(create_info, NULL, instance);
}

static VkResult mock_xr_choose_physical_device(void* userdata, VkInstance instance,
                                               VkPhysicalDevice* physical) {
    (void)userdata;
    (void)instance;
    *physical = g_mock.xr_device;
    return VK_SUCCESS;
}

static VkResult mock_xr_create_device(void* userdata, VkPhysicalDevice physical,
                                      const VkDeviceCreateInfo* create_info,
                                      PFN_vkGetInstanceProcAddr get_proc, VkDevice* device) {
    (void)userdata;
    (void)get_proc;
    ++g_mock.xr_create_device_calls;
    return mock_vkCreateDevice(physical, create_info, NULL, device);
}

static SDL_SlashVulkanXrHooks make_xr_hooks(void) {
    SDL_SlashVulkanXrHooks hooks;
    hooks.userdata = NULL;
    hooks.createInstance = mock_xr_create_instance;
    hooks.choosePhysicalDevice = mock_xr_choose_physical_device;
    hooks.createDevice = mock_xr_create_device;
    return hooks;
}

static void init_renderer(VulkanRenderer* r, const SDL_SlashVulkanXrHooks* xr) {
    SDL_zero(*r);
    r->slashXrHooks = xr;
    r->vkDestroyInstance = g_mock.has_destroy_instance ? mock_vkDestroyInstance : NULL;
    r->vkDestroyDevice = mock_vkDestroyDevice;
    r->vkEnumeratePhysicalDevices = mock_vkEnumeratePhysicalDevices;
    r->vkGetPhysicalDeviceProperties = mock_vkGetPhysicalDeviceProperties;
    r->vkGetPhysicalDeviceProperties2KHR = mock_vkGetPhysicalDeviceProperties2KHR;
    r->vkGetPhysicalDeviceFeatures = mock_vkGetPhysicalDeviceFeatures;
    r->vkGetPhysicalDeviceFeatures2 =
        g_mock.has_features2 ? mock_vkGetPhysicalDeviceFeatures2 : NULL;
    r->vkGetPhysicalDeviceMemoryProperties = mock_vkGetPhysicalDeviceMemoryProperties;
    r->vkGetPhysicalDeviceQueueFamilyProperties = mock_vkGetPhysicalDeviceQueueFamilyProperties;
    r->vkCreateDevice = mock_vkCreateDevice;
    r->vkGetDeviceProcAddr = mock_vkGetDeviceProcAddr;
}

#include "sdl_vulkan_int64_atomics_slice.inc"

static void reset_mock(void) {
    SDL_zero(g_mock);
    g_mock.has_features2 = true;
    g_mock.has_destroy_instance = true;
    g_mock.enumerate_instance_version_result = VK_SUCCESS;
    g_mock.fail_first_create_result = VK_SUCCESS;
}

static void setup_ray_fixture(RayFixture* rf, Uint32 loader_version, bool has_buffer_atomics,
                              bool has_portability, const SDL_SlashVulkanXrHooks* xr) {
    reset_mock();
    g_mock.has_enumerate_instance_version = (loader_version >= VK_API_VERSION_1_1);
    g_mock.loader_version = loader_version;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_portability = has_portability;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = has_buffer_atomics;
    g_mock.devices[0].has_bda = true;
    g_mock.devices[0].has_non_uniform = true;
    g_mock.devices[0].has_ray_query = true;
    if (xr != NULL) {
        g_mock.xr_device = mock_handle(0);
    }

    SDL_zero(*rf);
    rf->rq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    rf->rq.rayQuery = VK_TRUE;
    rf->as.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    rf->as.accelerationStructure = VK_TRUE;
    rf->as.pNext = &rf->rq;
    rf->ray_ext = VK_KHR_RAY_QUERY_EXTENSION_NAME;
    rf->features.usesCustomVulkanOptions = true;
    rf->features.desiredApiVersion = VK_API_VERSION_1_2;
    rf->features.desiredVulkan11DeviceFeatures.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    rf->features.desiredVulkan12DeviceFeatures.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    rf->features.desiredVulkan12DeviceFeatures.bufferDeviceAddress = VK_TRUE;
    rf->features.desiredVulkan12DeviceFeatures.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    rf->features.slashExtensionFeatures = &rf->as;
    rf->features.additionalDeviceExtensionCount = 1;
    rf->features.additionalDeviceExtensionNames = &rf->ray_ext;

    g_mock.props_has_options = true;
    g_mock.props_features = rf->features;
    g_mock.props_xr_hooks = xr;
}

static void check_ray_device_features(const char* label) {
    check(g_mock.last_bda && g_mock.last_non_uniform && g_mock.last_as && g_mock.last_ray_query &&
              g_mock.last_extension_next_intact,
          label);
}

static void test_instance_negotiation(void) {
    VulkanRenderer r;
    VulkanFeatures f;
    RayFixture rf;
    SDL_SlashVulkanXrHooks xr = make_xr_hooks();

    reset_mock();
    g_mock.has_enumerate_instance_version = false;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "1.0 loader bare create instance");
    check(g_mock.instance_api_history[0] == VK_MAKE_VERSION(1, 0, 0), "1.0 loader stays 1.0");
    check(r.slashInstanceApiVersion == VK_MAKE_VERSION(1, 0, 0), "1.0 loader records 1.0");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_1;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "1.1 loader bare create instance");
    check(g_mock.instance_api_history[0] == VK_MAKE_VERSION(1, 0, 0), "1.1 loader stays 1.0");
    check(r.slashInstanceApiVersion == VK_MAKE_VERSION(1, 0, 0), "1.1 loader records 1.0");

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, false, true, NULL);
    init_renderer(&r, NULL);
    check(VULKAN_INTERNAL_CreateInstance(&r, &rf.features) == 1,
          "I6: 1.1 loader custom 1.2 create instance");
    check(g_mock.instance_api_history[0] == VK_API_VERSION_1_2,
          "I6: 1.1 loader keeps appInfo at 1.2");
    check(r.slashInstanceApiVersion == VK_API_VERSION_1_1,
          "I6: 1.1 loader records instance version as 1.1");
    VkPhysicalDeviceFeatures vk10;
    SDL_zero(vk10);
    check(VULKAN_INTERNAL_ValidateOptInFeatures(&r, &rf.features, mock_handle(0), &vk10),
          "I6: 1.1 instance accepts custom 1.2 target with 1.2 device");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &rf.features) == 1,
          "I6: direct 1.1 loader selects 1.2 ray device");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &rf.features) == 1,
          "I6: direct 1.1 loader creates 1.2 ray device");
    check_ray_device_features("I6: direct 1.1 loader preserves ray features");
    check(g_mock.last_portability_swizzle, "I6: direct 1.1 loader preserves portability swizzle");
    check(!r.slashBufferInt64Atomics, "I6: direct 1.1 loader reports atomics false");

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, true, true, &xr);
    init_renderer(&r, &xr);
    check(VULKAN_INTERNAL_CreateInstance(&r, &rf.features) == 1,
          "I6: XR 1.1 loader custom 1.2 create instance");
    check(g_mock.instance_api_history[0] == VK_API_VERSION_1_2,
          "I6: XR 1.1 loader keeps appInfo at 1.2");
    check(r.slashInstanceApiVersion == VK_API_VERSION_1_1,
          "I6: XR 1.1 loader records instance version as 1.1");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &rf.features) == 1,
          "I6: XR 1.1 loader selects 1.2 ray device");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &rf.features) == 1,
          "I6: XR 1.1 loader creates 1.2 ray device");
    check(g_mock.xr_create_instance_calls == 1 && g_mock.xr_create_device_calls == 1,
          "I6: XR 1.1 loader uses XR hooks");
    check_ray_device_features("I6: XR 1.1 loader preserves ray features");
    check(g_mock.last_portability_swizzle, "I6: XR 1.1 loader preserves portability swizzle");
    check(!g_mock.last_buffer_int64_atomics && !r.slashBufferInt64Atomics,
          "I6: 1.1 loader conservatively skips new int64 atomic opt-in");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "1.2 loader bare create instance");
    check(g_mock.instance_api_history[0] == VK_API_VERSION_1_2, "1.2 loader negotiates 1.2");
    check(r.slashInstanceApiVersion == VK_API_VERSION_1_2, "1.2 loader records 1.2");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.fail_instance_12 = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "1.2 create failure retries 1.0");
    check(g_mock.create_instance_calls == 2, "1.2 create failure retries exactly once");
    check(g_mock.instance_api_history[0] == VK_API_VERSION_1_2 &&
              g_mock.instance_api_history[1] == VK_MAKE_VERSION(1, 0, 0),
          "1.2 failure falls back to 1.0");
    check(r.slashInstanceApiVersion == VK_MAKE_VERSION(1, 0, 0), "1.2 retry records 1.0");

    reset_mock();
    g_mock.fail_instance_always = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 0, "terminal create instance failure");
    check(r.instance == VK_NULL_HANDLE, "terminal create instance failure clears handle");
    check(g_mock.instances_destroyed == 0, "terminal create instance failure does not destroy");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    init_renderer(&r, &xr);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "non-ray XR create instance");
    check(g_mock.xr_create_instance_calls == 1, "non-ray XR uses hook");
    check(g_mock.instance_api_history[0] == VK_MAKE_VERSION(1, 0, 0), "non-ray XR keeps 1.0");
    check(r.slashInstanceApiVersion == VK_MAKE_VERSION(1, 0, 0), "non-ray XR records 1.0");
}

static void test_validation_guards(void) {
    VulkanRenderer r;
    VulkanFeatures f;
    VkPhysicalDeviceFeatures vk10;

    reset_mock();
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    SDL_zero(vk10);

    init_renderer(&r, NULL);
    r.slashInstanceApiVersion = VK_API_VERSION_1_1;
    r.vkGetPhysicalDeviceFeatures2 = NULL;
    SDL_zero(f);
    f.usesCustomVulkanOptions = true;
    f.desiredApiVersion = VK_API_VERSION_1_1;
    check(!VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "M1: 1.1 validation fails closed without vkGetPhysicalDeviceFeatures2");

    f.desiredApiVersion = VK_API_VERSION_1_2;
    check(!VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "M1: 1.1 loader + 1.2 validation fails closed without vkGetPhysicalDeviceFeatures2");

    r.slashInstanceApiVersion = VK_API_VERSION_1_2;
    check(!VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "M1: 1.2 validation fails closed without vkGetPhysicalDeviceFeatures2");

    r.vkGetPhysicalDeviceFeatures2 = mock_vkGetPhysicalDeviceFeatures2;
    r.slashInstanceApiVersion = VK_MAKE_VERSION(1, 0, 0);
    check(!VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "1.2 validation rejects 1.0 instance");
    check(g_mock.features2_calls == 0, "1.2 validation does not query on 1.0 instance");

    r.slashInstanceApiVersion = VK_API_VERSION_1_1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_1;
    check(!VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "1.2 validation rejects 1.1 physical device");
    check(g_mock.features2_calls == 0, "1.2 validation does not query 1.1 device with vk12 struct");

    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    check(VULKAN_INTERNAL_ValidateOptInFeatures(&r, &f, mock_handle(0), &vk10),
          "I6: 1.2 validation accepts 1.1 instance with 1.2 physical device");
    check(g_mock.features2_calls == 1, "1.2 validation queries eligible device");
}

static void test_adapter_ranking_and_bare_opt_in(void) {
    VulkanRenderer r;
    VulkanFeatures f;
    SDL_GPUDevice dev;

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 2;
    g_mock.devices[0].api_version = VK_API_VERSION_1_1;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].vram_bytes = 8ull * 1024 * 1024 * 1024;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.devices[1].api_version = VK_API_VERSION_1_2;
    g_mock.devices[1].type = VK_PHYSICAL_DEVICE_TYPE_CPU;
    g_mock.devices[1].vram_bytes = 16ull * 1024 * 1024 * 1024;
    g_mock.devices[1].has_shader_int64 = true;
    g_mock.devices[1].has_buffer_int64_atomics = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "I1 create instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "I1 determine physical device");
    check(r.physicalDevice == mock_handle(0), "I1 keeps 1.1 discrete GPU over 1.2 CPU");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "I1 create logical device");
    check(g_mock.last_had_p_enabled_features, "I1 1.1 device uses bare pEnabledFeatures");
    check(!r.slashBufferInt64Atomics, "I1 1.1 device reports atomics false");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.devices[0].has_ray_query = false;
    g_mock.devices[0].has_portability = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "non-ray 1.2 create instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "non-ray 1.2 select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "non-ray 1.2 logical device");
    check(!g_mock.last_had_p_enabled_features, "non-ray 1.2 uses Features2 when enabling atomics");
    check(g_mock.last_shader_int64 && g_mock.last_buffer_int64_atomics,
          "non-ray 1.2 enables both int64 bits");
    check(g_mock.last_portability_swizzle, "I3 bare opt-in preserves portability swizzle");
    dev.backend = "vulkan";
    dev.driverData = &r;
    check(SDL_SlashVulkanBufferInt64Atomics(&dev), "non-ray 1.2 vulkan query returns true");
    check(SDL_SlashGPUBufferInt64Atomics(&dev), "non-ray 1.2 gpu query returns true");

    for (int mode = 0; mode < 3; ++mode) {
        init_renderer(&r, NULL);
        SDL_zero(f);
        check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "raster precision instance");
        check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "raster precision select");
        VkPhysicalDeviceLimits* limits = &r.physicalDeviceProperties.properties.limits;
        if (mode == 0) {
            limits->subPixelPrecisionBits = 4;
        } else if (mode == 1) {
            limits->subPixelPrecisionBits = 10;
        } else {
            limits->standardSampleLocations = VK_FALSE;
        }
        check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "other raster grids still start");
        check(!SDL_SlashGPUBufferInt64Atomics(&dev),
              "a different pixel grid keeps hardware coverage");
        check(!g_mock.last_buffer_int64_atomics, "incompatible grid skips optional atomics");
    }

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = false;
    g_mock.devices[0].has_portability = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "no-atomic 1.2 instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "no-atomic 1.2 select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "no-atomic 1.2 logical");
    check(g_mock.last_had_p_enabled_features, "no-atomic 1.2 stays on pEnabledFeatures");
    check(g_mock.last_portability_swizzle, "no-atomic 1.2 keeps portability swizzle");
    check(!r.slashBufferInt64Atomics, "no-atomic 1.2 reports false");
}

static void test_portability_retry_and_reporting(void) {
    VulkanRenderer r;
    VulkanFeatures f;
    RayFixture rf;
    SDL_GPUDevice dev;
    SDL_SlashVulkanXrHooks xr = make_xr_hooks();

    setup_ray_fixture(&rf, VK_API_VERSION_1_2, false, true, NULL);
    init_renderer(&r, NULL);
    check(VULKAN_INTERNAL_CreateInstance(&r, &rf.features) == 1, "I3 ray instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &rf.features) == 1, "I3 ray select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &rf.features) == 1, "I3 ray logical");
    check(g_mock.last_portability_swizzle, "I3 ray without atomics preserves portability swizzle");
    check_ray_device_features("I3 ray features and extension chain preserved");
    check(!r.slashBufferInt64Atomics, "I3 ray without atomics reports false");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_portability = true;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.fail_first_create_result = VK_ERROR_FEATURE_NOT_PRESENT;
    g_mock.fail_when_int64_pair_present = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "I4 bare instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "I4 bare select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "I4 bare retry succeeds");
    check(g_mock.create_device_calls == 2, "I4 bare retries once");
    check(g_mock.last_had_p_enabled_features && !g_mock.last_shader_int64 &&
              !g_mock.last_buffer_int64_atomics,
          "I4 bare retry drops only added pair and restores pEnabledFeatures");
    check(g_mock.last_portability_swizzle, "I4 bare retry keeps portability swizzle");
    check(!r.slashBufferInt64Atomics, "I4 bare retry reports false");

    setup_ray_fixture(&rf, VK_API_VERSION_1_2, true, true, &xr);
    g_mock.fail_first_create_result = VK_ERROR_FEATURE_NOT_PRESENT;
    g_mock.fail_when_int64_pair_present = true;
    init_renderer(&r, &xr);
    check(VULKAN_INTERNAL_CreateInstance(&r, &rf.features) == 1, "I4 XR ray instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &rf.features) == 1, "I4 XR ray select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &rf.features) == 1, "I4 XR ray retry succeeds");
    check(g_mock.xr_create_device_calls == 2, "I4 XR ray retries through XR hook");
    check(g_mock.create_device_physical_history[0] == mock_handle(0) &&
              g_mock.create_device_physical_history[1] == mock_handle(0),
          "I4 XR ray retries on same physical device");
    check(!g_mock.last_shader_int64 && !g_mock.last_buffer_int64_atomics,
          "I4 XR ray retry clears added pair");
    check_ray_device_features("I4 XR ray retry preserves ray features");
    check(g_mock.last_portability_swizzle, "I4 XR ray retry preserves portability feature");
    check(!r.slashBufferInt64Atomics, "I4 XR ray retry reports false");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.fail_first_create_result = VK_ERROR_FEATURE_NOT_PRESENT;
    init_renderer(&r, NULL);
    SDL_zero(f);
    f.usesCustomVulkanOptions = true;
    f.desiredApiVersion = VK_API_VERSION_1_2;
    f.desiredVulkan10DeviceFeatures.shaderInt64 = VK_TRUE;
    f.desiredVulkan11DeviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    f.desiredVulkan12DeviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "caller shaderInt64 instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "caller shaderInt64 select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "caller shaderInt64 retry succeeds");
    check(g_mock.last_shader_int64 && !g_mock.last_buffer_int64_atomics,
          "retry keeps caller-requested shaderInt64 and clears only added atomic bit");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.fail_first_create_result = VK_ERROR_FEATURE_NOT_PRESENT;
    init_renderer(&r, NULL);
    SDL_zero(f);
    f.usesCustomVulkanOptions = true;
    f.desiredApiVersion = VK_API_VERSION_1_2;
    f.desiredVulkan10DeviceFeatures.shaderInt64 = VK_TRUE;
    f.desiredVulkan11DeviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    f.desiredVulkan12DeviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    f.desiredVulkan12DeviceFeatures.shaderBufferInt64Atomics = VK_TRUE;
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "caller pair instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "caller pair select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 0, "caller pair does not retry");
    check(g_mock.create_device_calls == 1, "caller pair calls createDevice once");
    check(r.logicalDevice == VK_NULL_HANDLE, "caller pair failure clears logicalDevice");
    check(g_mock.destroy_device_calls == 0, "caller pair failure never destroys failed device");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.fail_first_create_result = VK_ERROR_DEVICE_LOST;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "unrelated error instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "unrelated error select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 0, "unrelated error does not retry");
    check(g_mock.create_device_calls == 1, "unrelated error calls createDevice once");
    check(r.logicalDevice == VK_NULL_HANDLE, "unrelated error clears logicalDevice");
    check(g_mock.destroy_device_calls == 0, "unrelated error never destroys failed device");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.strip_buffer_atomic_in_hook = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "stripped atomic instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "stripped atomic select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "stripped atomic logical");
    dev.backend = "vulkan";
    dev.driverData = &r;
    check(!SDL_SlashGPUBufferInt64Atomics(&dev), "stripped atomic reports false");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 1;
    g_mock.devices[0].api_version = VK_API_VERSION_1_2;
    g_mock.devices[0].type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g_mock.devices[0].has_shader_int64 = true;
    g_mock.devices[0].has_buffer_int64_atomics = true;
    g_mock.strip_int64_in_hook = true;
    init_renderer(&r, NULL);
    SDL_zero(f);
    check(VULKAN_INTERNAL_CreateInstance(&r, &f) == 1, "stripped int64 instance");
    check(VULKAN_INTERNAL_DeterminePhysicalDevice(&r, &f) == 1, "stripped int64 select");
    check(VULKAN_INTERNAL_CreateLogicalDevice(&r, &f) == 1, "stripped int64 logical");
    dev.backend = "vulkan";
    dev.driverData = &r;
    check(!SDL_SlashGPUBufferInt64Atomics(&dev), "stripped int64 reports false");

    dev.backend = "metal";
    check(!SDL_SlashGPUBufferInt64Atomics(&dev), "non-vulkan query returns false");
    check(!SDL_SlashGPUBufferInt64Atomics(NULL), "null query returns false");
    check(!SDL_SlashVulkanBufferInt64Atomics(NULL), "null vulkan query returns false");
}

static void test_prepare_and_create_cleanup(void) {
    SDL_VideoDevice video = {(void*)1};
    SDL_SlashVulkanXrHooks xr = make_xr_hooks();
    RayFixture rf;
    VulkanRenderer r;
    VulkanRenderer* created;

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, false, true, NULL);
    check(VULKAN_PrepareDriver(&video, 1), "I6+I2: PrepareDriver direct 1.1 loader + 1.2 ray");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I6+I2: PrepareDriver direct 1/1 instance lifecycle");

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, false, true, &xr);
    check(VULKAN_PrepareDriver(&video, 1), "I6+I2: PrepareDriver XR 1.1 loader + 1.2 ray");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I6+I2: PrepareDriver XR 1/1 instance lifecycle");

    setup_ray_fixture(&rf, VK_API_VERSION_1_2, false, true, &xr);
    g_mock.has_features2 = false;
    check(!VULKAN_PrepareDriver(&video, 1),
          "I2: PrepareDriver rejects 1.2 XR ray without Features2");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I2: PrepareDriver failed selection destroys instance");
    check(g_mock.destroy_device_calls == 0, "I2: PrepareDriver never destroys logical device");

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, false, true, NULL);
    g_mock.has_features2 = false;
    g_mock.has_destroy_instance = false;
    init_renderer(&r, NULL);
    check(!VULKAN_INTERNAL_PrepareVulkan(&r, &rf.features, 1),
          "I2: PrepareVulkan failed selection without vkDestroyInstance returns false");
    check(r.instance == VK_NULL_HANDLE,
          "I2: PrepareVulkan clears instance even without vkDestroyInstance");

    setup_ray_fixture(&rf, VK_MAKE_VERSION(1, 0, 0), false, true, NULL);
    check(!VULKAN_PrepareDriver(&video, 1),
          "I2: PrepareDriver rejects 1.0 loader with 1.2 custom request");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I2: PrepareDriver 1.0 loader rejection destroys instance");

    reset_mock();
    g_mock.has_enumerate_instance_version = true;
    g_mock.loader_version = VK_API_VERSION_1_2;
    g_mock.device_count = 0;
    check(!VULKAN_PrepareDriver(&video, 1), "I2: PrepareDriver bare no-device fails");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I2: PrepareDriver bare no-device destroys instance");

    reset_mock();
    g_mock.fail_instance_always = true;
    check(!VULKAN_PrepareDriver(&video, 1),
          "I2: PrepareDriver failed createInstance returns false");
    check(g_mock.instances_created == 0 && g_mock.instances_destroyed == 0,
          "I2: PrepareDriver failed createInstance destroys nothing");

    setup_ray_fixture(&rf, VK_API_VERSION_1_2, false, true, &xr);
    g_mock.has_features2 = false;
    check(VULKAN_CreateDevice(false, false, 1) == NULL,
          "I2: CreateDevice failed selection returns NULL");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I2: CreateDevice failed selection destroys instance");
    check(g_mock.props_created == 0 && g_mock.props_destroyed == 0,
          "I2: CreateDevice failed selection never creates props");
    check(g_mock.destroy_device_calls == 0,
          "I2: CreateDevice failed selection skips destroyDevice");

    setup_ray_fixture(&rf, VK_API_VERSION_1_2, true, true, &xr);
    g_mock.fail_first_create_result = VK_ERROR_DEVICE_LOST;
    check(VULKAN_CreateDevice(false, false, 1) == NULL,
          "I2: CreateDevice terminal logical failure returns NULL");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 1,
          "I2: CreateDevice terminal logical failure destroys instance");
    check(g_mock.props_created == 1 && g_mock.props_destroyed == 1,
          "I2: CreateDevice terminal logical failure destroys props");
    check(g_mock.destroy_device_calls == 0,
          "I2: CreateDevice terminal logical failure never destroys failed device");
    check(g_mock.unload_library_calls == 1, "I2: CreateDevice terminal failure unloads library");

    setup_ray_fixture(&rf, VK_API_VERSION_1_1, false, true, &xr);
    created = (VulkanRenderer*)VULKAN_CreateDevice(false, false, 1);
    check(created != NULL, "I6+I2: CreateDevice XR 1.1 loader + 1.2 ray succeeds");
    check(g_mock.instances_created == 1 && g_mock.instances_destroyed == 0,
          "I6+I2: CreateDevice keeps instance on success");
    check(g_mock.props_created == 1 && g_mock.props_destroyed == 0,
          "I6+I2: CreateDevice keeps props on success");
    check_ray_device_features("I6+I2: CreateDevice XR preserves ray features");
    check(g_mock.last_portability_swizzle, "I6+I2: CreateDevice XR preserves portability swizzle");
    if (created != NULL) {
        check(!created->slashBufferInt64Atomics, "I6+I2: CreateDevice XR reports atomics false");
        SLASH_DestroyPreparedVulkan(created);
        SDL_free(created);
    }
    check(g_mock.instances_destroyed == 1 && g_mock.props_destroyed == 1,
          "I6+I2: test cleanup destroys returned instance and props");
}

int main(void) {
    test_instance_negotiation();
    test_validation_guards();
    test_adapter_ranking_and_bare_opt_in();
    test_portability_retry_and_reporting();
    test_prepare_and_create_cleanup();
    if (g_failures != 0) {
        fprintf(stderr, "%d SDL Vulkan int64 atomic test failure(s)\n", g_failures);
        return 1;
    }
    return 0;
}
