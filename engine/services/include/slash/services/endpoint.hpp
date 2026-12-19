#pragma once

#include "slash/services/services.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace slash::services {

struct HttpPost {
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
using HttpPoster = std::function<void(HttpPost post, std::function<void(int status)> done)>;

struct EndpointOptions {
    HttpPoster post;
    std::string store_path;
    std::string app_name;
    std::string app_version;
    std::string platform;
    std::function<std::int64_t()> now_ms;
    std::function<std::string()> new_id;
};

[[nodiscard]] std::unique_ptr<AnalyticsBackend> make_endpoint_analytics(AnalyticsEndpoint endpoint,
                                                                        EndpointOptions options);

}
