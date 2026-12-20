#include "slash/history/server.hpp"

#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/history/remote.hpp"
#include "slash/history/store.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#if !defined(__EMSCRIPTEN__)
#include <httplib.h>
#endif

namespace slash::history {

#if defined(__EMSCRIPTEN__)

struct HistoryServer::Impl {
    std::string url;
    std::string token;
    std::string dir;
    int port = 0;
};

HistoryServer::HistoryServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

HistoryServer::~HistoryServer() = default;

Result<std::unique_ptr<HistoryServer>> HistoryServer::start(HistoryServerOptions /*options*/) {
    return make_error(ErrorCode::PlatformFailure, "the history server is not available on the web");
}

const std::string& HistoryServer::url() const noexcept {
    return impl_->url;
}

const std::string& HistoryServer::token() const noexcept {
    return impl_->token;
}

const std::string& HistoryServer::dir() const noexcept {
    return impl_->dir;
}

int HistoryServer::port() const noexcept {
    return impl_->port;
}

void HistoryServer::stop() {}

#else

namespace {

constexpr int kMaxPort = 65535;

std::string random_token() {
    constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device device;
    std::string token;
    token.reserve(32);
    for (int word = 0; word < 4; ++word) {
        std::uint32_t bits = device();
        for (int digit = 0; digit < 8; ++digit) {
            token += kHex[bits & 0xFU];
            bits >>= 4U;
        }
    }
    return token;
}

bool same_secret(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned difference = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        difference |= static_cast<unsigned>(static_cast<unsigned char>(a[i]) ^
                                            static_cast<unsigned char>(b[i]));
    }
    return difference == 0;
}

void send_json(httplib::Response& res, int status, const json::Value& body) {
    res.status = status;
    res.set_content(json::write(body, json::Style::Compact), "application/json");
}

void send_error(httplib::Response& res, int status, std::string message) {
    json::Value body;
    body["error"]["message"] = std::move(message);
    send_json(res, status, body);
}

int status_for_error(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::InvalidArgument:
        return 400;
    case ErrorCode::PermissionDenied:
        return 403;
    case ErrorCode::NotFound:
        return 404;
    case ErrorCode::Conflict:
        return 409;
    case ErrorCode::PlatformFailure:
    case ErrorCode::Unknown:
        return 500;
    }
    return 500;
}

void exclusive_port(socket_t sock) {
#ifdef _WIN32
    httplib::set_socket_opt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
    httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
}

}

struct HistoryServer::Impl {
    Store store;
    std::string token;
    std::string url;
    int port = 0;
    httplib::Server http;
    std::thread listener;
    std::mutex writes;

    explicit Impl(Store opened) : store(std::move(opened)) {}

    void install_routes() {
        http.set_payload_max_length(kMaxRequestBodyBytes);
        http.set_read_timeout(std::chrono::seconds(60));
        http.set_write_timeout(std::chrono::seconds(60));
        http.set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
            if (req.has_header("Origin")) {
                send_error(res, 403, "requests from web pages are not allowed");
                return httplib::Server::HandlerResponse::Handled;
            }
            constexpr std::string_view kBearer = "Bearer ";
            const std::string authorization = req.get_header_value("Authorization");
            if (!authorization.starts_with(kBearer) ||
                !same_secret(std::string_view(authorization).substr(kBearer.size()), token)) {
                res.set_header("WWW-Authenticate", "Bearer");
                send_error(res, 401,
                           "missing or wrong bearer token; set the variable configured by "
                           "history \"token_env\" (default SLASH_HISTORY_TOKEN) to the server's "
                           "token");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        http.set_error_handler([](const httplib::Request& /*req*/, httplib::Response& res) {
            if (res.body.empty()) {
                send_error(res, res.status, "the history server answers POST /v1/history/<op>");
            }
        });
        http.Post("/v1/history/:op", [this](const httplib::Request& req, httplib::Response& res) {
            json::Value parsed_body(json::Object{});
            if (!req.body.empty()) {
                auto parsed = json::parse(req.body);
                if (!parsed) {
                    send_error(res, 400, "the body is not JSON: " + parsed.error().message);
                    return;
                }
                if (!parsed.value().is_object()) {
                    send_error(res, 400, "request body must be a JSON object");
                    return;
                }
                parsed_body = std::move(parsed).value();
            }
            const std::string& op = req.path_params.at("op");
            const std::lock_guard<std::mutex> lock(writes);
            auto answered = answer_history_request(store, op, parsed_body);
            if (!answered) {
                send_error(res, status_for_error(answered.error().code), answered.error().message);
                return;
            }
            send_json(res, 200, answered.value());
        });
    }
};

HistoryServer::HistoryServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

HistoryServer::~HistoryServer() {
    stop();
}

Result<std::unique_ptr<HistoryServer>> HistoryServer::start(HistoryServerOptions options) {
    if (options.dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "history server directory path is empty");
    }
    if (options.port < 0 || options.port > kMaxPort) {
        return make_error(ErrorCode::InvalidArgument,
                          "port " + std::to_string(options.port) + " is not between 0 and 65535");
    }
    auto opened = Store::open(options.dir);
    if (!opened) {
        return opened.error();
    }
    auto impl = std::make_unique<Impl>(std::move(opened).value());
    impl->token = options.token.empty() ? random_token() : std::move(options.token);
    const std::string host = options.host == "localhost" ? "127.0.0.1" : options.host;
    impl->http.set_socket_options(exclusive_port);
    int bound_port = options.port;
    if (bound_port == 0) {
        bound_port = impl->http.bind_to_any_port(host);
    } else if (!impl->http.bind_to_port(host, bound_port)) {
        bound_port = -1;
    }
    if (bound_port <= 0) {
        return make_error(ErrorCode::PlatformFailure, "could not listen on " + host + ":" +
                                                          std::to_string(options.port) +
                                                          "; is the port already in use?");
    }
    const bool ipv6 = host.find(':') != std::string::npos;
    impl->port = bound_port;
    impl->url = "http://" + (ipv6 ? "[" + host + "]" : host) + ":" + std::to_string(bound_port);
    impl->install_routes();
    impl->listener = std::thread([raw = impl.get()] { raw->http.listen_after_bind(); });
    log::info("history server listening", {{"url", impl->url}, {"dir", impl->store.dir()}});
    return std::unique_ptr<HistoryServer>(new HistoryServer(std::move(impl)));
}

const std::string& HistoryServer::url() const noexcept {
    return impl_->url;
}

const std::string& HistoryServer::token() const noexcept {
    return impl_->token;
}

const std::string& HistoryServer::dir() const noexcept {
    return impl_->store.dir();
}

int HistoryServer::port() const noexcept {
    return impl_->port;
}

void HistoryServer::stop() {
    if (impl_ && impl_->listener.joinable()) {
        impl_->http.stop();
        impl_->listener.join();
    }
}

#endif

}
