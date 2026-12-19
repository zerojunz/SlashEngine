#pragma once


namespace slash::detail {

[[noreturn]] void assert_failed(const char* expression, const char* message, const char* file,
                                int line);

}

#define SLASH_ASSERT(expression, message)                                                          \
    do {                                                                                           \
        if (!(expression)) {                                                                       \
            ::slash::detail::assert_failed(#expression, message, __FILE__, __LINE__);              \
        }                                                                                          \
    } while (false)
