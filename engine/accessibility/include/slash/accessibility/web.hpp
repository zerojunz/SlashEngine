#pragma once

#include "slash/accessibility/accessibility.hpp"
#include "slash/core/json.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::accessibility {

struct DomElement {
    std::string role;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string text;

    bool operator==(const DomElement&) const = default;
};

[[nodiscard]] DomElement dom_element(const Node& node);

[[nodiscard]] std::string dom_id(std::uint64_t node);

[[nodiscard]] json::Value dom_changes(const Snapshot& before, const Snapshot& now);

[[nodiscard]] std::vector<Request> dom_requests(const json::Value& queued);

}
