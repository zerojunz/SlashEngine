#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"

#include <string_view>

namespace slash::server {

[[nodiscard]] json::Value openapi(const command::Registry& commands, std::string_view server_url);

[[nodiscard]] int http_status(int error_code) noexcept;

}
