#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"

#include <functional>
#include <string>
#include <string_view>

// JSON-RPC 2.0 framing (https://www.jsonrpc.org/specification). The adapter is transport
namespace slash::command {
class Session;
}

namespace slash::command::rpc {

using Method = std::function<Reply(std::string_view method, const json::Value& params)>;

[[nodiscard]] std::string handle(std::string_view message, const Method& method);

[[nodiscard]] std::string handle(Session& session, std::string_view message);

}
