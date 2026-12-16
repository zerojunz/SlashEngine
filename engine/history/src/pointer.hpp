#pragma once

#include "slash/core/json.hpp"

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// JSON Pointer reads and edits over slash::json::Value, for the revert planner's scene changes.
namespace slash::history::detail {

// The index a JSON Pointer array segment names, or nullopt when it is not a canonical non-negative
// integer.
inline std::optional<std::size_t> array_index(std::string_view text) {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return std::nullopt;
    }
    std::size_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const std::size_t digit = static_cast<std::size_t>(c - '0');
        if (value > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        value = (value * 10) + digit;
    }
    return value;
}

// The unescaped segments of `pointer`; empty when `pointer` is "" or not a valid pointer.
inline std::vector<std::string> split_pointer(std::string_view pointer) {
    std::vector<std::string> segments;
    if (pointer.empty() || pointer.front() != '/') {
        return segments;
    }
    std::size_t start = 1;
    while (true) {
        const std::size_t slash = pointer.find('/', start);
        const std::string_view segment = slash == std::string_view::npos
                                             ? pointer.substr(start)
                                             : pointer.substr(start, slash - start);
        segments.push_back(json::pointer_unescape(segment));
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return segments;
}

// The value `pointer` names in `root`, or nullptr when it names nothing (or `pointer` is invalid).
inline const json::Value* value_at(const json::Value& root, std::string_view pointer) {
    if (pointer.empty()) {
        return &root;
    }
    if (pointer.front() != '/') {
        return nullptr;
    }
    const json::Value* current = &root;
    std::size_t start = 1;
    while (true) {
        const std::size_t slash = pointer.find('/', start);
        const std::string_view raw = slash == std::string_view::npos
                                         ? pointer.substr(start)
                                         : pointer.substr(start, slash - start);
        const std::string key = json::pointer_unescape(raw);
        if (current->is_object()) {
            current = current->find(key);
            if (current == nullptr) {
                return nullptr;
            }
        } else if (current->is_array()) {
            const std::optional<std::size_t> index = array_index(key);
            if (!index.has_value() || *index >= current->as_array().size()) {
                return nullptr;
            }
            current = &current->as_array()[*index];
        } else {
            return nullptr;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return current;
}

// Sets `value` at `pointer` in `root`, making objects on the way; "" replaces `root`.
// An array index that is not a number or is past the end changes nothing and returns false.
[[nodiscard]] inline bool set_at(json::Value& root, std::string_view pointer, json::Value value) {
    if (pointer.empty()) {
        root = std::move(value);
        return true;
    }
    if (pointer.front() != '/') {
        return false;
    }
    const std::vector<std::string> segments = split_pointer(pointer);
    {
        const json::Value* current = &root;
        for (const std::string& key : segments) {
            if (current->is_array()) {
                const std::optional<std::size_t> index = array_index(key);
                if (!index.has_value() || *index >= current->as_array().size()) {
                    return false;
                }
                current = &current->as_array()[*index];
            } else if (current->is_object()) {
                const json::Value* child = current->find(key);
                if (child == nullptr) {
                    break;
                }
                current = child;
            } else {
                break;
            }
        }
    }
    json::Value* current = &root;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const std::string& key = segments[i];
        const bool last = i + 1 == segments.size();
        if (current->is_array()) {
            const std::optional<std::size_t> index = array_index(key);
            if (!index.has_value() || *index >= current->as_array().size()) {
                return false;
            }
            json::Value& child = current->as_array()[*index];
            if (last) {
                child = std::move(value);
                return true;
            }
            if (!child.is_object() && !child.is_array()) {
                child = json::Object{};
            }
            current = &child;
            continue;
        }
        if (!current->is_object()) {
            *current = json::Object{};
        }
        if (last) {
            current->as_object()[key] = std::move(value);
            return true;
        }
        json::Value& child = current->as_object()[key];
        if (!child.is_object() && !child.is_array()) {
            child = json::Object{};
        }
        current = &child;
    }
    return true;
}

// Removes whatever `pointer` names in `root`, if anything; "" leaves `root` null.
inline void remove_at(json::Value& root, std::string_view pointer) {
    if (pointer.empty()) {
        root = json::Value();
        return;
    }
    if (pointer.front() != '/') {
        return;
    }
    const std::vector<std::string> segments = split_pointer(pointer);
    json::Value* current = &root;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        const std::string& key = segments[i];
        if (current->is_object()) {
            const auto found = current->as_object().find(key);
            if (found == current->as_object().end()) {
                return;
            }
            current = &found->second;
        } else if (current->is_array()) {
            const std::optional<std::size_t> index = array_index(key);
            if (!index.has_value() || *index >= current->as_array().size()) {
                return;
            }
            current = &current->as_array()[*index];
        } else {
            return;
        }
    }
    const std::string& last = segments.back();
    if (current->is_object()) {
        current->as_object().erase(last);
    } else if (current->is_array()) {
        const std::optional<std::size_t> index = array_index(last);
        if (index.has_value() && *index < current->as_array().size()) {
            current->as_array().erase(current->as_array().begin() +
                                      static_cast<std::ptrdiff_t>(*index));
        }
    }
}

} // namespace slash::history::detail
