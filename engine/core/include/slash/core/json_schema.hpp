#pragma once

#include "slash/core/json.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::json {

struct ValidationError {
    std::string path;
    std::string message;
};

[[nodiscard]] std::vector<ValidationError> validate(const Value& instance, const Value& schema);

[[nodiscard]] Error first_error(const std::vector<ValidationError>& errors);

[[nodiscard]] Value property(std::string_view type, std::string_view description);

}
