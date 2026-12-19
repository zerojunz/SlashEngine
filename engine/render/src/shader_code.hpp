#pragma once

#include <span>
#include <string>

namespace slash::render::detail {

inline std::string joined(std::span<const char* const> pieces) {
    std::string text;
    for (const char* piece : pieces) {
        text += piece;
    }
    return text;
}

}
