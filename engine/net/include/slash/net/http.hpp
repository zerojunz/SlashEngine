#pragma once

#include "slash/core/json.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::net {

struct HttpRequest {
    std::string url;            // http:// or https://, with any query string
    std::string method = "GET";
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::string content_type = "application/json";
    int timeout_seconds = 30;
};

struct HttpReply {
    int status = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return status >= 200 && status < 300; }
    [[nodiscard]] std::string_view header(std::string_view name) const;
};

using HttpSender = std::function<void(HttpRequest request, std::function<void(HttpReply)> done)>;

using HttpCallback = std::function<void(world::World& world, const HttpReply& reply)>;

void install_http(world::World& world, HttpSender sender);
void set_http_sender(world::World& world, HttpSender sender);

// when done is never called. A URL that isn't http:// or https://, an unknown method or a world
std::uint64_t http_request(world::World& world, HttpRequest request, HttpCallback done);
std::uint64_t http_get(world::World& world, std::string url, HttpCallback done);
std::uint64_t http_post_json(world::World& world, std::string url, const json::Value& body,
                             HttpCallback done);
void http_cancel(world::World& world, std::uint64_t id);

struct HttpRecord {
    std::uint64_t id = 0;
    std::string method;
    std::string url;
    bool done = false;
    int status = 0;
    std::string error;
    std::uint64_t started_tick = 0;
    std::uint64_t finished_tick = 0;
    std::size_t bytes = 0;
};
[[nodiscard]] std::vector<HttpRecord> http_requests(const world::World& world);

struct HttpFake {
    std::string url_prefix;
    std::string method;
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
class HttpFakes {
public:
    void add(HttpFake fake);
    void clear();
    [[nodiscard]] const std::vector<HttpFake>& fakes() const noexcept { return fakes_; }
    [[nodiscard]] HttpSender sender(HttpSender fallback = nullptr) const;

private:
    std::vector<HttpFake> fakes_;
};

}
