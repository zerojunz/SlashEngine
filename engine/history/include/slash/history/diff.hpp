#pragma once

#include "slash/core/json.hpp"

#include <string>

namespace slash::history {

struct WorldChange {
    std::string scene;
    // Objects, not null. clang-tidy 18 takes json::Object{} for the default.
    // NOLINTBEGIN(readability-redundant-member-init)
    json::Value changed = json::Object{};
    json::Value added = json::Object{};
    json::Value removed = json::Object{};
    // NOLINTEND(readability-redundant-member-init)
    [[nodiscard]] bool empty() const;
    [[nodiscard]] json::Value
    to_json() const;
};

[[nodiscard]] WorldChange diff_worlds(const json::Value& before, const json::Value& after,
                                      const json::Value& touched);

}
