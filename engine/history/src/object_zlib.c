/* The zlib compressor and inflater the history store's objects use: stb_image_write's deflate and
   stb_image's inflate, kept static here and given to the store under names of their own, so they
   meet no other copy of stb. */
#include "object_zlib.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#include <stdlib.h>

unsigned char* slash_history_deflate(const unsigned char* data, int length, int* out_length) {
    return stbi_zlib_compress((unsigned char*)data, length, out_length, 8);
}

int slash_history_inflate(const char* data, int length, char* out, int out_length) {
    return stbi_zlib_decode_buffer(out, out_length, data, length);
}

void slash_history_free(void* p) {
    free(p);
}
