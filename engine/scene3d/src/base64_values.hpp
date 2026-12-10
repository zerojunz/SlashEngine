#pragma once

// Arrays of plain values kept as base64 of their bytes, as the lightmap and VoxelGI files hold
// them.

#include "slash/core/text.hpp"

#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace slash::scene3d::detail {

// The bytes of values as base64.
template <typename T>
std::string encode_values(const std::vector<T>& values) {
    std::string bytes(values.size() * sizeof(T), '\0');
    if (!values.empty()) {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    return base64_encode(bytes);
}

// The values in base64 text, or nothing when it isn't base64 of whole values.
template <typename T>
std::optional<std::vector<T>> decode_values(const std::string& text) {
    const std::optional<std::string> bytes = base64_decode(text);
    if (!bytes || bytes->size() % sizeof(T) != 0) {
        return std::nullopt;
    }
    std::vector<T> out(bytes->size() / sizeof(T));
    if (!out.empty()) {
        std::memcpy(out.data(), bytes->data(), bytes->size());
    }
    return out;
}

} // namespace slash::scene3d::detail
