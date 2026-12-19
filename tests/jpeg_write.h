#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int slash_test_write_jpeg(const unsigned char* rgba, int width, int height, int quality,
                          void (*write)(void* context, void* data, int size), void* context);

#ifdef __cplusplus
}
#endif
