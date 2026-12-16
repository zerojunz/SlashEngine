#pragma once

// stb_image_write's zlib compressor and stb_image's inflater, kept static in object_zlib.c and
// given names of their own so they meet no other copy of stb.
#ifdef __cplusplus
extern "C" {
#endif

// Zlib stream of data; the caller frees it with slash_history_free. Null on failure.
unsigned char* slash_history_deflate(const unsigned char* data, int length, int* out_length);

// Inflates a zlib stream into out, which holds out_length bytes and never grows; returns the
// number of bytes written, or -1 when the stream is damaged or inflates past out_length.
int slash_history_inflate(const char* data, int length, char* out, int out_length);

void slash_history_free(void* p);

#ifdef __cplusplus
}
#endif
