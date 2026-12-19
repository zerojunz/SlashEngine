#pragma once

#include <cstddef>

namespace slash::text {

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

}
