#import <Foundation/Foundation.h>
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

typedef NSUInteger MTLResourceOptions;
#define MTLResourceStorageModePrivate ((MTLResourceOptions)0x20u)
#define MTLResourceCPUCacheModeWriteCombined ((MTLResourceOptions)0x1u)
#define MTLResourceCPUCacheModeDefaultCache ((MTLResourceOptions)0x0u)

#define SDL_LOG_CATEGORY_GPU 0
#define SDL_MAX_UINT32 UINT32_MAX
#define SDL_SIZE_MAX SIZE_MAX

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
    int fail_calloc_at_call;
    int fail_realloc_at_call;

    int new_buffer_calls;
    int fail_new_buffer_at_call;
    int live_native_buffers;
    int released_native_buffers;
    Uint64 live_native_bytes;
    Uint32 last_buffer_length;
    MTLResourceOptions last_buffer_options;
    char last_label[64];

    int log_error_calls;
    int set_error_calls;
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
    void* ptr = calloc(count, size);
    if (ptr != NULL) {
        track_alloc(ptr, count * size);
    }
    return ptr;
}

static void* mock_realloc(void* ptr, size_t new_size) {
    ++g_mock.realloc_calls;
    if (g_mock.fail_realloc_at_call != 0 && g_mock.realloc_calls == g_mock.fail_realloc_at_call) {
        return NULL;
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
    (void)message;
    ++g_mock.set_error_calls;
}

@protocol MTLBuffer <NSObject>
- (void*)contents;
@property(nonatomic, copy) NSString* label;
@property(nonatomic, readonly) NSUInteger length;
@end

@interface MockMTLBuffer : NSObject <MTLBuffer>
@property(nonatomic, copy) NSString* label;
@property(nonatomic, readonly) NSUInteger length;
@property(nonatomic, readonly) MTLResourceOptions options;
- (instancetype)initWithLength:(NSUInteger)length options:(MTLResourceOptions)options;
@end

@implementation MockMTLBuffer
@synthesize label = _label;

- (void*)contents {
    return (__bridge void*)self;
}

- (instancetype)initWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    self = [super init];
    if (self != nil) {
        _length = length;
        _options = options;
        ++g_mock.live_native_buffers;
        g_mock.live_native_bytes += (Uint64)length;
    }
    return self;
}

- (void)setLabel:(NSString*)label {
    _label = [label copy];
    if (_label != nil) {
        snprintf(g_mock.last_label, sizeof(g_mock.last_label), "%s", [_label UTF8String]);
    }
}

- (void)dealloc {
    g_mock.live_native_bytes -= (Uint64)_length;
    --g_mock.live_native_buffers;
    ++g_mock.released_native_buffers;
}
@end

@interface MockMTLDevice : NSObject
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options;
@end

@implementation MockMTLDevice
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    ++g_mock.new_buffer_calls;
    g_mock.last_buffer_length = (Uint32)length;
    g_mock.last_buffer_options = options;
    if (g_mock.fail_new_buffer_at_call != 0 &&
        g_mock.new_buffer_calls == g_mock.fail_new_buffer_at_call) {
        return nil;
    }
    return [[MockMTLBuffer alloc] initWithLength:length options:options];
}
@end

typedef struct MetalRenderer {
    MockMTLDevice* __unsafe_unretained device;
} MetalRenderer;

typedef struct MetalBuffer {
    id<MTLBuffer> __strong handle;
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

#define SDL_calloc mock_calloc
#define SDL_realloc mock_realloc
#define SDL_free mock_free
#define SDL_strdup mock_strdup
#define SDL_LogError mock_log_error
#define SDL_SetError mock_set_error

#include "sdl_metal_buffer_alloc_objc_slice.inc"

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
    @autoreleasepool {
        MockMTLDevice* device = [[MockMTLDevice alloc] init];
        MetalRenderer renderer = {device};
        test_transfer_map_retry(&renderer);

        reset_mock();
        @autoreleasepool {
            MetalBufferContainer* buf =
                (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 13, "small_keys");
            check(buf != NULL && buf->activeBuffer != NULL && buf->activeBuffer->handle != nil,
                  "objc create succeeds");
            check(g_mock.last_buffer_length == 16, "objc size aligned");
            check(strcmp(g_mock.last_label, "small_keys") == 0, "objc label set");
            check(g_mock.live_native_buffers == 1, "objc one native buffer live");
            METAL_INTERNAL_DestroyBufferContainer(buf);
        }
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0 &&
                  g_mock.live_native_bytes == 0,
              "objc create teardown releases ARC object");

        reset_mock();
        @autoreleasepool {
            MetalBufferContainer* upload = (MetalBufferContainer*)METAL_CreateTransferBuffer(
                &renderer, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 32, NULL);
            check(upload != NULL &&
                      g_mock.last_buffer_options == MTLResourceCPUCacheModeWriteCombined,
                  "objc upload transfer buffer succeeds");
            METAL_INTERNAL_DestroyBufferContainer(upload);
            MetalBufferContainer* download = (MetalBufferContainer*)METAL_CreateTransferBuffer(
                &renderer, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, 32, NULL);
            check(download != NULL &&
                      g_mock.last_buffer_options == MTLResourceCPUCacheModeDefaultCache,
                  "objc download transfer buffer succeeds");
            METAL_INTERNAL_DestroyBufferContainer(download);
        }
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0,
              "objc transfer buffers teardown cleanly");

        reset_mock();
        @autoreleasepool {
            g_mock.fail_calloc_at_call = 1;
            check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
                  "objc container calloc fail returns NULL");
            g_mock.fail_calloc_at_call = g_mock.calloc_calls + 2;
            check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
                  "objc buffers array calloc fail returns NULL");
        }
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0 &&
                  g_mock.new_buffer_calls == 0,
              "objc container/array calloc fails skip native alloc and leak nothing");

        reset_mock();
        @autoreleasepool {
            g_mock.fail_new_buffer_at_call = 1;
            check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
                  "objc initial native fail returns NULL");
        }
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0,
              "objc initial native fail leaks nothing");

        reset_mock();
        @autoreleasepool {
            g_mock.fail_calloc_at_call = 3;
            check(METAL_CreateBuffer(&renderer, 0, 64, "keys") == NULL,
                  "objc wrapper calloc fail returns NULL");
        }
        check(g_mock.released_native_buffers == 1 && g_mock.live_native_buffers == 0 &&
                  g_mock.live_allocs == 0,
              "objc wrapper calloc fail releases ARC buffer");

        reset_mock();
        MetalBufferContainer* container = NULL;
        @autoreleasepool {
            container = (MetalBufferContainer*)METAL_CreateBuffer(&renderer, 0, 128, "cycle");
            check(container != NULL, "objc cycle container created");
            MetalBuffer* original = container->activeBuffer;
            SDL_SetAtomicInt(&original->referenceCount, 1);

            g_mock.fail_new_buffer_at_call = 2;
            check(METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true) == original,
                  "objc cycle native fail preserves activeBuffer");
            check(container->bufferCount == 1 && g_mock.live_native_buffers == 1,
                  "objc cycle native fail preserves state");

            g_mock.fail_new_buffer_at_call = 0;
            g_mock.fail_calloc_at_call = g_mock.calloc_calls + 1;
            check(METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true) == original,
                  "objc cycle wrapper fail preserves activeBuffer");
        }
        check(g_mock.released_native_buffers == 1 && g_mock.live_native_buffers == 1 &&
                  g_mock.live_allocs == 3 && container->bufferCount == 1,
              "objc cycle wrapper fail releases ARC buffer");

        @autoreleasepool {
            MetalBuffer* original = container->activeBuffer;
            g_mock.fail_calloc_at_call = 0;
            g_mock.fail_realloc_at_call = 1;
            check(METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true) == original,
                  "objc cycle realloc fail preserves activeBuffer");
        }
        check(g_mock.released_native_buffers == 2 && g_mock.live_native_buffers == 1 &&
                  g_mock.live_allocs == 3 && container->bufferCount == 1,
              "objc cycle realloc fail releases new ARC buffer");

        @autoreleasepool {
            g_mock.fail_realloc_at_call = 0;
            MetalBuffer* cycled = METAL_INTERNAL_PrepareBufferForWrite(&renderer, container, true);
            check(cycled != NULL && container->bufferCount == 2 && g_mock.live_native_buffers == 2,
                  "objc cycle retry succeeds");
            METAL_INTERNAL_DestroyBufferContainer(container);
        }
        check(g_mock.live_allocs == 0 && g_mock.live_native_buffers == 0 &&
                  g_mock.live_native_bytes == 0,
              "objc cycle teardown releases all ARC buffers");
    }

    if (g_failures != 0) {
        fprintf(stderr, "%d Metal ObjC ARC mock check(s) failed\n", g_failures);
        return 1;
    }
    printf("All Metal ObjC ARC mock checks passed\n");
    return 0;
}
