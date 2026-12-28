#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef void SDL_GPURenderer;
typedef void SDL_GPUBuffer;
typedef void SDL_GPUTransferBuffer;
typedef Uint32 SDL_GPUBufferUsageFlags;

typedef enum SDL_GPUTransferBufferUsage {
    SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD = 0,
    SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD = 1
} SDL_GPUTransferBufferUsage;

typedef Uint32 MTLResourceOptions;
#define MTLResourceStorageModePrivate 0x20u
#define MTLResourceCPUCacheModeWriteCombined 0x1u
#define MTLResourceCPUCacheModeDefaultCache 0x0u

#define SDL_LOG_CATEGORY_GPU 0
#define SDL_MAX_UINT32 UINT32_MAX
static size_t mock_size_max = SIZE_MAX;
#define SDL_SIZE_MAX mock_size_max
#define nil NULL

typedef struct SDL_AtomicInt {
    int value;
} SDL_AtomicInt;

static inline int SDL_GetAtomicInt(SDL_AtomicInt* a) {
    return a->value;
}

static inline int SDL_SetAtomicInt(SDL_AtomicInt* a, int v) {
    int old = a->value;
    a->value = v;
    return old;
}

typedef struct MockMTLBuffer {
    Uint32 length;
    MTLResourceOptions options;
    char label[64];
} MockMTLBuffer;

typedef struct MockMTLDevice {
    int dummy;
} MockMTLDevice;

typedef struct MetalRenderer {
    MockMTLDevice* device;
} MetalRenderer;

typedef struct MetalBuffer {
    MockMTLBuffer* handle;
    SDL_AtomicInt referenceCount;
} MetalBuffer;

typedef struct MetalBufferContainer {
    MetalBuffer* activeBuffer;
    Uint32 size;

    Uint32 bufferCapacity;
    Uint32 bufferCount;
    MetalBuffer** buffers;

    bool isPrivate;
    bool isWriteOnly;
    char* debugName;
} MetalBufferContainer;

typedef struct AllocSlot {
    void* ptr;
    size_t bytes;
} AllocSlot;

typedef struct MockState {
    AllocSlot allocs[64];
    int live_allocs;
    size_t live_bytes;
    int calloc_calls;
    int realloc_calls;
    int free_calls;
    int fail_calloc_at_call;
    int fail_realloc_at_call;

    int new_buffer_calls;
    int fail_new_buffer_at_call;
    int live_native_buffers;
    int released_native_buffers;
    Uint64 live_native_bytes;
    Uint64 peak_native_bytes;
    Uint32 last_buffer_length;
    MTLResourceOptions last_buffer_options;
    char last_label[64];

    int log_error_calls;
    int set_error_calls;
    char last_error[128];
} MockState;

static MockState g_mock;
static int g_failures = 0;

static void check(bool condition, const char* name) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", name);
        ++g_failures;
    }
}

static void reset_mock(void) {
    memset(&g_mock, 0, sizeof(g_mock));
}

static void track_alloc(void* ptr, size_t bytes) {
    for (size_t i = 0; i < sizeof(g_mock.allocs) / sizeof(g_mock.allocs[0]); ++i) {
        if (g_mock.allocs[i].ptr == NULL) {
            g_mock.allocs[i].ptr = ptr;
            g_mock.allocs[i].bytes = bytes;
            ++g_mock.live_allocs;
            g_mock.live_bytes += bytes;
            return;
        }
    }
    check(false, "mock alloc table has free slot");
}

static void* mock_calloc(size_t count, size_t size) {
    ++g_mock.calloc_calls;
    if (g_mock.fail_calloc_at_call != 0 && g_mock.calloc_calls == g_mock.fail_calloc_at_call) {
        return NULL;
    }
    if (size != 0 && count > SIZE_MAX / size) {
        return NULL;
    }
    size_t bytes = count * size;
    void* ptr = calloc(count, size);
    if (ptr != NULL) {
        track_alloc(ptr, bytes);
    }
    return ptr;
}

static void* mock_realloc(void* ptr, size_t new_size) {
    ++g_mock.realloc_calls;
    if (g_mock.fail_realloc_at_call != 0 && g_mock.realloc_calls == g_mock.fail_realloc_at_call) {
        return NULL;
    }
    if (ptr == NULL) {
        void* fresh = realloc(NULL, new_size);
        if (fresh != NULL) {
            track_alloc(fresh, new_size);
        }
        return fresh;
    }
    for (size_t i = 0; i < sizeof(g_mock.allocs) / sizeof(g_mock.allocs[0]); ++i) {
        if (g_mock.allocs[i].ptr == ptr) {
            size_t old_bytes = g_mock.allocs[i].bytes;
            void* grown = realloc(ptr, new_size);
            if (grown != NULL) {
                g_mock.allocs[i].ptr = grown;
                g_mock.allocs[i].bytes = new_size;
                g_mock.live_bytes = g_mock.live_bytes - old_bytes + new_size;
            }
            return grown;
        }
    }
    check(false, "mock_realloc called with tracked pointer");
    return NULL;
}

static void mock_free(void* ptr) {
    if (ptr == NULL) {
        return;
    }
    ++g_mock.free_calls;
    for (size_t i = 0; i < sizeof(g_mock.allocs) / sizeof(g_mock.allocs[0]); ++i) {
        if (g_mock.allocs[i].ptr == ptr) {
            g_mock.live_bytes -= g_mock.allocs[i].bytes;
            --g_mock.live_allocs;
            g_mock.allocs[i].ptr = NULL;
            g_mock.allocs[i].bytes = 0;
            free(ptr);
            return;
        }
    }
    check(false, "mock_free called with tracked pointer");
}

static char* mock_strdup(const char* s) {
    if (s == NULL) {
        return NULL;
    }
    size_t n = strlen(s) + 1;
    char* copy = (char*)mock_calloc(1, n);
    if (copy != NULL) {
        memcpy(copy, s, n);
    }
    return copy;
}

static void mock_log_error(int category, const char* message) {
    (void)category;
    (void)message;
    ++g_mock.log_error_calls;
}

static void mock_set_error(const char* message) {
    ++g_mock.set_error_calls;
    snprintf(g_mock.last_error, sizeof(g_mock.last_error), "%s", message != NULL ? message : "");
}

static MockMTLBuffer* mock_device_new_buffer(MockMTLDevice* device, Uint32 size,
                                             MTLResourceOptions options) {
    (void)device;
    ++g_mock.new_buffer_calls;
    g_mock.last_buffer_length = size;
    g_mock.last_buffer_options = options;
    if (g_mock.fail_new_buffer_at_call != 0 &&
        g_mock.new_buffer_calls == g_mock.fail_new_buffer_at_call) {
        return NULL;
    }
    MockMTLBuffer* buf = (MockMTLBuffer*)calloc(1, sizeof(MockMTLBuffer));
    if (buf == NULL) {
        return NULL;
    }
    buf->length = size;
    buf->options = options;
    ++g_mock.live_native_buffers;
    g_mock.live_native_bytes += size;
    if (g_mock.live_native_bytes > g_mock.peak_native_bytes) {
        g_mock.peak_native_bytes = g_mock.live_native_bytes;
    }
    return buf;
}

static void mock_buffer_set_label(MockMTLBuffer* buf, const char* label) {
    if (buf != NULL && label != NULL) {
        snprintf(buf->label, sizeof(buf->label), "%s", label);
        snprintf(g_mock.last_label, sizeof(g_mock.last_label), "%s", label);
    }
}

static void mock_buffer_release(MockMTLBuffer** slot) {
    if (slot == NULL || *slot == NULL) {
        return;
    }
    MockMTLBuffer* buf = *slot;
    *slot = NULL;
    g_mock.live_native_bytes -= buf->length;
    --g_mock.live_native_buffers;
    ++g_mock.released_native_buffers;
    free(buf);
}

#define SDL_calloc mock_calloc
#define SDL_realloc mock_realloc
#define SDL_free mock_free
#define SDL_strdup mock_strdup
#define SDL_LogError mock_log_error
#define SDL_SetError mock_set_error

#include "sdl_metal_buffer_alloc_slice.inc"

static void check_clean_teardown(const char* label) {
    check(g_mock.live_allocs == 0, label);
    check(g_mock.live_bytes == 0, label);
    check(g_mock.live_native_buffers == 0, label);
    check(g_mock.live_native_bytes == 0, label);
}

static void test_initial_success_and_alignment(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};

    reset_mock();
    MetalBufferContainer* gpu =
        (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 13, "small_keys");
    check(gpu != NULL, "METAL_CreateBuffer succeeds");
    check(gpu != NULL && gpu->bufferCount == 1, "initial bufferCount is 1");
    check(gpu != NULL && gpu->bufferCapacity == 1, "initial bufferCapacity is 1");
    check(gpu != NULL && gpu->buffers != NULL && gpu->buffers[0] != NULL, "buffers[0] populated");
    check(gpu != NULL && gpu->activeBuffer == gpu->buffers[0], "activeBuffer matches buffers[0]");
    check(gpu != NULL && gpu->activeBuffer->handle != NULL, "native handle non-null");
    check(g_mock.last_buffer_length == 16, "size rounded up to 4-byte alignment");
    check(g_mock.last_buffer_options == MTLResourceStorageModePrivate, "gpu buffer is private");
    check(strcmp(g_mock.last_label, "small_keys") == 0, "debugName label forwarded");
    check(g_mock.live_native_buffers == 1, "one native buffer live");
    check(g_mock.live_allocs == 3, "three heap allocs live");
    METAL_INTERNAL_DestroyBufferContainer(gpu);
    check_clean_teardown("gpu teardown leaves zero leaks");

    reset_mock();
    MetalBufferContainer* upload = (MetalBufferContainer*)METAL_CreateTransferBuffer(
        &renderer, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 32, NULL);
    check(upload != NULL, "upload transfer buffer succeeds");
    check(g_mock.last_buffer_options == MTLResourceCPUCacheModeWriteCombined,
          "upload buffer uses write-combined");
    METAL_INTERNAL_DestroyBufferContainer(upload);
    check_clean_teardown("upload teardown leaves zero leaks");

    reset_mock();
    MetalBufferContainer* download = (MetalBufferContainer*)METAL_CreateTransferBuffer(
        &renderer, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, 32, NULL);
    check(download != NULL, "download transfer buffer succeeds");
    check(g_mock.last_buffer_options == MTLResourceCPUCacheModeDefaultCache,
          "download buffer uses default cache");
    METAL_INTERNAL_DestroyBufferContainer(download);
    check_clean_teardown("download teardown leaves zero leaks");
}

static void test_initial_failures_and_retry(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};

    reset_mock();
    g_mock.fail_calloc_at_call = 1;
    check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
          "container calloc failure returns NULL");
    check(g_mock.new_buffer_calls == 0, "container calloc failure skips native allocation");
    check(g_mock.set_error_calls == 1, "container calloc failure sets error");
    check_clean_teardown("container calloc failure leaks nothing");
    g_mock.fail_calloc_at_call = 0;
    MetalBufferContainer* retry =
        (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 64, "keys");
    check(retry != NULL && retry->activeBuffer != NULL && retry->activeBuffer->handle != NULL,
          "retry after container calloc failure succeeds");
    METAL_INTERNAL_DestroyBufferContainer(retry);
    check_clean_teardown("retry teardown after container calloc failure");

    reset_mock();
    g_mock.fail_calloc_at_call = 2;
    check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
          "buffers array calloc failure returns NULL");
    check(g_mock.new_buffer_calls == 0, "buffers array calloc failure skips native allocation");
    check(g_mock.set_error_calls == 1, "buffers array calloc failure sets error");
    check_clean_teardown("buffers array calloc failure leaks nothing");
    g_mock.fail_calloc_at_call = 0;
    retry = (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 64, "keys");
    check(retry != NULL && retry->activeBuffer != NULL,
          "retry after buffers array calloc failure succeeds");
    METAL_INTERNAL_DestroyBufferContainer(retry);
    check_clean_teardown("retry teardown after buffers array calloc failure");

    reset_mock();
    g_mock.fail_new_buffer_at_call = 1;
    check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
          "initial native buffer failure returns NULL");
    check(g_mock.log_error_calls == 1, "initial native buffer failure logs error");
    check(g_mock.set_error_calls == 1, "initial native buffer failure sets error");
    check_clean_teardown("initial native buffer failure leaks nothing");
    g_mock.fail_new_buffer_at_call = 0;
    retry = (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 64, "keys");
    check(retry != NULL && retry->activeBuffer != NULL && retry->activeBuffer->handle != NULL,
          "retry after initial native buffer failure succeeds");
    METAL_INTERNAL_DestroyBufferContainer(retry);
    check_clean_teardown("retry teardown after initial native buffer failure");

    reset_mock();
    g_mock.fail_calloc_at_call = 3;
    check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
          "MetalBuffer wrapper calloc failure returns NULL");
    check(g_mock.new_buffer_calls == 1, "native buffer was allocated before wrapper failure");
    check(g_mock.released_native_buffers == 1, "native buffer released on wrapper failure");
    check(g_mock.log_error_calls == 1, "wrapper failure logs error");
    check(g_mock.set_error_calls == 1, "wrapper failure sets error");
    check_clean_teardown("wrapper failure leaks nothing");
    g_mock.fail_calloc_at_call = 0;
    retry = (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 64, "keys");
    check(retry != NULL && retry->activeBuffer != NULL && retry->activeBuffer->handle != NULL,
          "retry after wrapper failure succeeds");
    METAL_INTERNAL_DestroyBufferContainer(retry);
    check_clean_teardown("retry teardown after wrapper failure");
}

static bool reserve_triple(MetalRenderer* renderer, MetalBufferContainer* slots[3],
                           Uint32 capacities[3], const Uint32 sizes[3]) {
    for (int i = 0; i < 3; ++i) {
        if (capacities[i] >= sizes[i]) {
            continue;
        }
        MetalBufferContainer* buf =
            (MetalBufferContainer*)METAL_CreateBuffer(renderer, 0, sizes[i], NULL);
        if (buf == NULL) {
            return false;
        }
        if (slots[i] != NULL) {
            METAL_INTERNAL_DestroyBufferContainer(slots[i]);
        }
        slots[i] = buf;
        capacities[i] = sizes[i];
    }
    return true;
}

static void release_triple(MetalBufferContainer* slots[3], Uint32 capacities[3]) {
    for (int i = 0; i < 3; ++i) {
        if (slots[i] != NULL) {
            METAL_INTERNAL_DestroyBufferContainer(slots[i]);
            slots[i] = NULL;
        }
        capacities[i] = 0;
    }
}

static void test_small_triangle_triple_partial_and_growth_failure(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};
    const Uint32 initial_sizes[3] = {29491200u, 14745616u, 64u};
    const Uint32 grown_sizes[3] = {33177600u, 16588816u, 64u};

    for (int fail_at = 1; fail_at <= 3; ++fail_at) {
        MetalBufferContainer* slots[3] = {NULL, NULL, NULL};
        Uint32 capacities[3] = {0, 0, 0};

        reset_mock();
        g_mock.fail_new_buffer_at_call = fail_at;
        check(!reserve_triple(&renderer, slots, capacities, initial_sizes),
              "initial triple reserve fails when one buffer fails");
        release_triple(slots, capacities);
        check_clean_teardown("initial triple partial failure cleans up");

        g_mock.fail_new_buffer_at_call = 0;
        check(reserve_triple(&renderer, slots, capacities, initial_sizes),
              "retry after initial triple failure succeeds");
        release_triple(slots, capacities);
        check_clean_teardown("initial triple retry teardown");
    }

    MetalBufferContainer* slots[3] = {NULL, NULL, NULL};
    Uint32 capacities[3] = {0, 0, 0};
    reset_mock();
    check(reserve_triple(&renderer, slots, capacities, initial_sizes),
          "initial triple reserve before growth succeeds");
    check(g_mock.live_native_bytes == 44236880u, "initial triple allocates 44236880 bytes");
    g_mock.fail_new_buffer_at_call = 5;
    check(!reserve_triple(&renderer, slots, capacities, grown_sizes),
          "partial growth fails on second grown buffer");
    release_triple(slots, capacities);
    check_clean_teardown("partial growth failure releases old and new buffers");

    g_mock.fail_new_buffer_at_call = 0;
    check(reserve_triple(&renderer, slots, capacities, grown_sizes),
          "retry after partial growth failure succeeds");
    check(g_mock.live_native_bytes == 33177600u + 16588816u + 64u,
          "grown triple holds exact grown bytes");
    release_triple(slots, capacities);
    check_clean_teardown("partial growth retry teardown");
}

static void test_replay_non_cycling_vs_cycling_storage(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};
    const Uint32 sizes[3] = {29491200u, 14745616u, 64u};

    reset_mock();
    MetalBufferContainer* slots[3] = {NULL, NULL, NULL};
    Uint32 capacities[3] = {0, 0, 0};
    check(reserve_triple(&renderer, slots, capacities, sizes), "allocate 2560x1440 triple");
    for (int write = 0; write < 3; ++write) {
        for (int i = 0; i < 3; ++i) {
            MetalBuffer* buf = METAL_INTERNAL_PrepareBufferForWrite(&renderer, slots[i], false);
            check(buf == slots[i]->buffers[0], "non-cycling write reuses buffers[0]");
            SDL_SetAtomicInt(&buf->referenceCount, SDL_GetAtomicInt(&buf->referenceCount) + 1);
        }
        check(g_mock.live_native_bytes == 44236880u, "non-cycling keeps 44236880 bytes");
    }
    check(g_mock.new_buffer_calls == 3, "non-cycling performs zero extra allocations");
    check(g_mock.peak_native_bytes == 44236880u, "non-cycling peak is 44236880 bytes");
    release_triple(slots, capacities);
    check_clean_teardown("non-cycling teardown");

    reset_mock();
    check(reserve_triple(&renderer, slots, capacities, sizes), "allocate cycling triple");
    const Uint64 expected[3] = {44236880u, 88473760u, 132710640u};
    for (int write = 0; write < 3; ++write) {
        for (int i = 0; i < 3; ++i) {
            MetalBuffer* buf = METAL_INTERNAL_PrepareBufferForWrite(&renderer, slots[i], true);
            check(buf != NULL && buf->handle != NULL, "cycling write returns valid buffer");
            SDL_SetAtomicInt(&buf->referenceCount, SDL_GetAtomicInt(&buf->referenceCount) + 1);
        }
        check(g_mock.live_native_bytes == expected[write], "cycling triples storage across writes");
    }
    check(g_mock.peak_native_bytes == 132710640u, "cycling peak is 132710640 bytes");
    release_triple(slots, capacities);
    check_clean_teardown("cycling teardown");
}

static void test_cycling_failures_reuse_and_retry(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};

    reset_mock();
    MetalBufferContainer* container =
        (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 128, "cycle_buf");
    check(container != NULL, "create cycling container");
    MetalBuffer* original_buf = container->activeBuffer;
    MetalBuffer** original_array = container->buffers;
    SDL_SetAtomicInt(&original_buf->referenceCount, 1);

    g_mock.fail_new_buffer_at_call = 2;
    MetalBuffer* out = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    check(out == original_buf, "failed cycle native alloc keeps activeBuffer");
    check(container->activeBuffer == original_buf, "activeBuffer unchanged on native fail");
    check(container->bufferCount == 1, "bufferCount stays 1 on native fail");
    check(container->bufferCapacity == 1, "bufferCapacity stays 1 on native fail");
    check(container->buffers == original_array, "buffers array unchanged on native fail");
    check(g_mock.realloc_calls == 0, "no realloc attempted when native alloc fails");
    check(g_mock.live_native_buffers == 1, "no leaked native buffer on native fail");

    g_mock.fail_new_buffer_at_call = 0;
    g_mock.fail_calloc_at_call = g_mock.calloc_calls + 1;
    out = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    check(out == original_buf, "failed cycle wrapper calloc keeps activeBuffer");
    check(container->activeBuffer == original_buf, "activeBuffer unchanged on wrapper fail");
    check(container->bufferCount == 1, "bufferCount stays 1 on wrapper fail");
    check(container->bufferCapacity == 1, "bufferCapacity stays 1 on wrapper fail");
    check(g_mock.realloc_calls == 0, "no realloc attempted on wrapper fail");
    check(g_mock.live_native_buffers == 1, "native buffer released on cycle wrapper fail");

    g_mock.fail_calloc_at_call = 0;
    mock_size_max = sizeof(MetalBuffer*);
    out = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    mock_size_max = SIZE_MAX;
    check(out == original_buf, "capacity overflow keeps the original buffer");
    check(g_mock.realloc_calls == 0, "capacity overflow stops before allocating");
    check(g_mock.live_native_buffers == 1, "capacity overflow releases the new buffer");
    check(g_mock.live_allocs == 3, "capacity overflow releases the wrapper");
    g_mock.fail_realloc_at_call = 1;
    out = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    check(out == original_buf, "failed cycle realloc keeps activeBuffer");
    check(container->activeBuffer == original_buf, "activeBuffer unchanged on realloc fail");
    check(container->bufferCount == 1, "bufferCount stays 1 on realloc fail");
    check(container->bufferCapacity == 1, "bufferCapacity stays 1 on realloc fail");
    check(container->buffers == original_array,
          "original buffers pointer preserved on realloc fail");
    check(g_mock.live_native_buffers == 1, "new native buffer released on realloc fail");
    check(g_mock.live_allocs == 3, "new MetalBuffer freed on realloc fail");

    g_mock.fail_realloc_at_call = 0;
    out = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    check(out != NULL && out != original_buf, "retry cycle succeeds after recovery");
    check(container->bufferCount == 2, "bufferCount becomes 2 on retry");
    check(container->bufferCapacity == 2, "bufferCapacity becomes 2 on retry");
    check(container->activeBuffer == out && container->buffers[1] == out, "new buffer installed");
    SDL_SetAtomicInt(&out->referenceCount, 1);
    SDL_SetAtomicInt(&original_buf->referenceCount, 0);
    int calls_before_reuse = g_mock.new_buffer_calls;
    MetalBuffer* reused = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
    check(reused == original_buf, "released slot reused on subsequent cycle");
    check(g_mock.new_buffer_calls == calls_before_reuse, "reuse allocates zero buffers");

    METAL_INTERNAL_DestroyBufferContainer(container);
    check_clean_teardown("cycling failure and retry teardown");

    MetalBufferContainer empty = {0};
    check(METAL_INTERNAL_PrepareBufferForWrite(&renderer, &empty, true) == NULL,
          "null activeBuffer guard avoids dereference");
}

static void test_transfer_map_retry(MetalRenderer* renderer) {
    for (int mode = 0; mode < 3; ++mode) {
        reset_mock();
        SDL_GPUTransferBuffer* upload =
            METAL_CreateTransferBuffer(renderer, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 32, NULL);
        MetalBufferContainer* container = (MetalBufferContainer*)upload;
        MetalBuffer* bound = container->activeBuffer;
        void* contents = METAL_MapTransferBuffer(renderer, upload, false);
        check(contents != NULL, "initial map exposes storage");
        SDL_SetAtomicInt(&bound->referenceCount, 1);
        if (mode == 0) {
            g_mock.fail_new_buffer_at_call = g_mock.new_buffer_calls + 1;
        } else if (mode == 1) {
            g_mock.fail_calloc_at_call = g_mock.calloc_calls + 1;
        } else {
            g_mock.fail_realloc_at_call = g_mock.realloc_calls + 1;
        }
        check(METAL_MapTransferBuffer(renderer, upload, true) == NULL,
              "failed cycle never exposes bound storage");
        check(g_mock.set_error_calls > 0, "failed cycle reports a map error");
        check(container->activeBuffer == bound && container->bufferCount == 1 &&
                  SDL_GetAtomicInt(&bound->referenceCount) == 1,
              "failed cycle preserves the busy slot");
        void* retry = METAL_MapTransferBuffer(renderer, upload, true);
        check(retry != NULL && retry != contents, "successful retry uses distinct storage");
        check(container->activeBuffer != bound && container->bufferCount == 2,
              "retry adds one slot");
        SDL_SetAtomicInt(&bound->referenceCount, 0);
        METAL_INTERNAL_DestroyBufferContainer(container);
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0,
              "map retry releases all storage");
    }
}

int main(void) {
    MockMTLDevice device = {0};
    MetalRenderer renderer = {&device};
    test_transfer_map_retry(&renderer);
    test_initial_success_and_alignment();
    test_initial_failures_and_retry();
    test_small_triangle_triple_partial_and_growth_failure();
    test_replay_non_cycling_vs_cycling_storage();
    test_cycling_failures_reuse_and_retry();

    if (g_failures != 0) {
        fprintf(stderr, "%d Metal buffer allocation mock check(s) failed\n", g_failures);
        return 1;
    }
    printf("All Metal buffer allocation mock checks passed\n");
    return 0;
}
