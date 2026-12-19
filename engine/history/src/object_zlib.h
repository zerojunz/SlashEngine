#pragma once

#ifdef __cplusplus
extern "C" {
#endif

unsigned char* slash_history_deflate(const unsigned char* data, int length, int* out_length);

int slash_history_inflate(const char* data, int length, char* out, int out_length);

void slash_history_free(void* p);

#ifdef __cplusplus
}
#endif
