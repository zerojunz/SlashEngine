#pragma once

#include "slash/core/json.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Readers of params and of the JSON files commands check.
namespace slash::command {

// Whether the param `key` is given and true.
inline bool flag(const json::Value& params, std::string_view key) {
    const json::Value* value = params.find(key);
    return value != nullptr && value->is_bool() && value->as_bool();
}

// The number given as the param `key`, if any.
inline std::optional<double> number_in(const json::Value& params, std::string_view key) {
    if (const json::Value* given = params.find(key); given != nullptr) {
        return given->as_double();
    }
    return std::nullopt;
}

// The strings of an array param, none when it isn't given.
inline std::vector<std::string> names_in(const json::Value* list) {
    std::vector<std::string> out;
    if (list != nullptr) {
        for (const json::Value& each : list->as_array()) {
            out.push_back(each.as_string());
        }
    }
    return out;
}

// A failure's data: the JSON Pointer of the bad value.
inline json::Value path_data(std::string pointer) {
    json::Value data;
    data["path"] = std::move(pointer);
    return data;
}

// Whether `path` is `folder` or in it; an empty folder or "." holds everything.
inline bool inside(std::string_view path, std::string_view folder) {
    while (folder.ends_with('/')) {
        folder.remove_suffix(1);
    }
    if (folder.empty() || folder == ".") {
        return true;
    }
    return path == folder ||
           (path.starts_with(folder) && path.size() > folder.size() && path[folder.size()] == '/');
}

// Whether a storyboard entry's links cover the file at `path` (an entry with no links covers
// every file when it has no refs).
inline bool covers(const json::Value& entry, std::string_view path) {
    const json::Value* links = entry.find("links");
    if (links == nullptr || !links->is_array()) {
        return entry.find("refs") == nullptr;
    }
    return std::ranges::any_of(links->as_array(), [&](const json::Value& link) {
        if (!link.is_string()) {
            return false;
        }
        const std::string_view folder = link.as_string();
        return path.starts_with(folder) && (path.size() == folder.size() ||
                                            path[folder.size()] == '/' || folder.ends_with('/'));
    });
}

// The red, green and blue (0 to 255) of a "#rrggbb" string, or nothing for any other value.
inline std::optional<std::array<int, 3>> hex_color(const json::Value& value) {
    if (!value.is_string() || value.as_string().size() != 7 || value.as_string()[0] != '#') {
        return std::nullopt;
    }
    std::array<int, 3> out{};
    for (std::size_t c = 0; c < 3; ++c) {
        int channel = 0;
        for (std::size_t k = 0; k < 2; ++k) {
            const char digit = value.as_string()[1 + (2 * c) + k];
            int v = 0;
            if (digit >= '0' && digit <= '9') {
                v = digit - '0';
            } else if (digit >= 'a' && digit <= 'f') {
                v = digit - 'a' + 10;
            } else if (digit >= 'A' && digit <= 'F') {
                v = digit - 'A' + 10;
            } else {
                return std::nullopt;
            }
            channel = (channel * 16) + v;
        }
        out[c] = channel;
    }
    return out;
}

// FNV-1a over the bytes of `text`, 64 bits.
inline std::uint64_t hash_text(std::string_view text) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return h;
}

} // namespace slash::command
