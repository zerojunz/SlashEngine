#pragma once

#include <cstddef>

namespace slash::text {

// One UTF-8 character's length from its first byte; a stray continuation byte counts as one.
inline std::size_t utf8_length(unsigned char first) {
    if (first >= 0xF0U) {
        return 4;
    }
    if (first >= 0xE0U) {
        return 3;
    }
    if (first >= 0xC0U) {
        return 2;
    }
    return 1;
}

} // namespace slash::text
