#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

inline constexpr std::string_view kTestSuffix = ".test.json";

struct Mismatch {
    std::string path;
    std::string message;
};
[[nodiscard]] std::optional<Mismatch>
mismatch(const json::Value& expected, const json::Value& actual, const std::string& path = "");

[[nodiscard]] json::Value test_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_test(const json::Value& test);

void register_test_commands(Registry& registry);

}
