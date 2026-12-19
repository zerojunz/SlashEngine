#pragma once

#include "slash/core/result.hpp"
#include "slash/server/server.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::server {

struct HttpRequest {
    std::string method = "POST";
    std::string path;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string content_type;
};

[[nodiscard]] Result<HttpResponse> send(const Endpoint& endpoint, const HttpRequest& request);

[[nodiscard]] std::string forward_mcp(const Result<Endpoint>& endpoint, std::string_view message);

}
