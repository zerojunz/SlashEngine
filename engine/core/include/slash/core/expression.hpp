// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash {

class Expression {
public:
    struct Node;

    Expression() = default;

    [[nodiscard]] static Result<Expression> parse(std::string_view text);

    [[nodiscard]] bool empty() const { return root_ == nullptr; }
    [[nodiscard]] const std::string& text() const { return text_; }
    [[nodiscard]] const std::vector<std::string>& names() const { return names_; }

    using Lookup = std::function<std::optional<json::Value>(std::string_view name)>;
    [[nodiscard]] Result<json::Value> execute(const Lookup& lookup) const;

private:
    std::string text_;
    std::vector<std::string> names_;
    std::shared_ptr<const Node> root_;
};

[[nodiscard]] bool truthy(const json::Value& value);

}
