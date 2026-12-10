#pragma once

#include <algorithm>
#include <mutex>
#include <string_view>
#include <vector>

namespace slash::render::detail {

// The entries a game added to one kind of render component, and the lock that guards them.
template <typename Info>
struct Registry {
    std::mutex mutex;
    std::vector<Info> added;
};

// The registry of one kind of entry.
template <typename Info>
Registry<Info>& registry() {
    static Registry<Info> instance;
    return instance;
}

// Forgets every entry that was added.
template <typename Info>
void clear_added() {
    Registry<Info>& added = registry<Info>();
    const std::scoped_lock lock(added.mutex);
    added.added.clear();
}

// Whether a name is made of lowercase letters, digits and underscores.
inline bool valid_name(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

} // namespace slash::render::detail
