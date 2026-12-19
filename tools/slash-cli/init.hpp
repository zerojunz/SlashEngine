#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <string>

namespace slash::cli {

struct InitOptions {
    std::string directory = ".";
    std::string mcp_command = "slash-mcp";
    bool force = false;
};

[[nodiscard]] Result<json::Value> init_project(const InitOptions& options);

}
