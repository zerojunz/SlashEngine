#pragma once

#include <algorithm>
#include <mutex>
#include <string_view>
#include <vector>

namespace slash::render::detail {

template <typename Info>
struct Registry {
    std::mutex mutex;
    std::vector<Info> added;
};

template <typename Info>
Registry<Info>& registry() {
    static Registry<Info> instance;
    return instance;
}

template <typename Info>
void clear_added() {
    Registry<Info>& added = registry<Info>();
    const std::scoped_lock lock(added.mutex);
    added.added.clear();
}

inline bool valid_name(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

}
