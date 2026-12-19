#pragma once

#if defined(_WIN32) && !defined(HELLO_STATIC)
#ifdef HELLO_BUILDING
#define HELLO_API __declspec(dllexport)
#else
#define HELLO_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define HELLO_API __attribute__((visibility("default")))
#else
#define HELLO_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

HELLO_API int hello_init(const char* app_id);

HELLO_API const char* hello_greeting(void);

#ifdef __cplusplus
}
#endif
