#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace slash::command {
class Session;
}

namespace slash::server {

struct ServerOptions {
    std::string host = "127.0.0.1";
    int port = 0;
    std::string token;
    std::chrono::milliseconds request_timeout{30000};
    bool watch_only = false;
    std::string watch_session;
    std::string edit_token;
};

struct Endpoint {
    std::string host;
    int port = 0;
    std::string token;

    [[nodiscard]] std::string url() const;
    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static Result<Endpoint> from_json(const json::Value& value);
};

inline constexpr std::string_view kEndpointFile = ".slash/server.json";

[[nodiscard]] Result<Endpoint> read_endpoint(std::string_view project_root);

[[nodiscard]] std::string random_token();

class Server {
public:
    [[nodiscard]] static Result<std::unique_ptr<Server>> start(command::Session& session,
                                                               ServerOptions options = {});
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    [[nodiscard]] const Endpoint& endpoint() const noexcept;

    std::size_t poll(std::chrono::milliseconds wait = std::chrono::milliseconds(0));

    void stop();

private:
    struct Impl;
    explicit Server(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}
