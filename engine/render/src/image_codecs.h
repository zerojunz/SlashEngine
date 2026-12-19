#pragma once

#ifdef __cplusplus
extern "C" {
#endif

unsigned char* slash_decode_jpeg(const unsigned char* bytes, int size, int* width, int* height);
unsigned short* slash_decode_gray16(const unsigned char* bytes, int size, int* width, int* height);
unsigned char* slash_zlib_inflate(const unsigned char* bytes, int size, int expected,
                                  int* out_size);
const char* slash_image_error(void);
void slash_free_image(void* pixels);
unsigned char* slash_encode_gray16_png(const unsigned short* pixels, int width, int height,
                                       int* size);
unsigned char* slash_encode_jpeg(const unsigned char* pixels, int width, int height, int quality,
                                 int* size);

#ifdef __cplusplus
}
#endif
