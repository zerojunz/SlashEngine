#pragma once

#include "slash/accessibility/accessibility.hpp"
#include "slash/core/json.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::accessibility {

struct AndroidElement {
    std::string class_name;
    std::string text;
    std::string hint;
    std::string tooltip;
    std::string state;
    bool checkable = false;
    bool checked = false;
    bool enabled = true;
    bool focusable = false;
    bool editable = false;
    bool multi_line = false;
    bool scrollable = false;
    bool selected = false;
    bool visible = true;
    int live_region = 0;
    std::optional<std::array<double, 3>> range;
    std::vector<std::string> actions;

    bool operator==(const AndroidElement&) const = default;
};

[[nodiscard]] AndroidElement android_element(const Node& node);

[[nodiscard]] json::Value android_changes(const Snapshot& before, const Snapshot& now);

[[nodiscard]] std::vector<Request> android_requests(const json::Value& queued,
                                                    const Snapshot& sent);

struct IosElement {
    bool element = true;
    std::string label;
    std::string value;
    std::string hint;
    std::vector<std::string> traits;

    bool operator==(const IosElement&) const = default;
};

[[nodiscard]] IosElement ios_element(const Node& node);

[[nodiscard]] std::optional<Request> ios_request(const Snapshot& sent, std::uint64_t node,
                                                 std::string_view gesture);

}
