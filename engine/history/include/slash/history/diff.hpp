#pragma once

#include "slash/core/json.hpp"

#include <string>

// Project history's field-level world diff: two saved scenes compared field by field, by JSON
// Pointer.
namespace slash::history {

struct WorldChange {
    std::string scene; // the scene file's project path, "" if unsaved
    // Objects, not null. clang-tidy 18 takes json::Object{} for the default.
    // NOLINTBEGIN(readability-redundant-member-init)
    json::Value changed = json::Object{}; // id -> component -> JSON Pointer -> {"before", "after"}
    json::Value added = json::Object{};   // id -> the entity's whole scene form
    json::Value removed = json::Object{}; // id -> the entity's whole scene form before
    // NOLINTEND(readability-redundant-member-init)
    [[nodiscard]] bool empty() const;
    [[nodiscard]] json::Value
    to_json() const; // {"scene", "changed", "added", "removed"}, empty parts left out
};

// `touched` is world::diff_scenes' result for the same pair ({"added": [ids], "removed": [ids],
// "changed": {id: ...}}, empty sections left out); only the entities it names are compared.
// Null compares every entity.
[[nodiscard]] WorldChange diff_worlds(const json::Value& before, const json::Value& after,
                                      const json::Value& touched);

} // namespace slash::history
