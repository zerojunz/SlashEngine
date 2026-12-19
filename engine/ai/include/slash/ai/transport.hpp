#pragma once

#include "slash/ai/provider.hpp"
#include "slash/core/result.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace slash::ai {

struct HttpRequest {
    std::string url;
    std::string method = "POST";
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeout_seconds = 600;
    std::string content_type = "application/json";
};

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string retry_after;
    std::vector<std::pair<std::string, std::string>> headers;
};

using BodySink = std::function<bool(std::string_view data)>;
using ResponseCallback = std::function<void(Result<HttpResponse> response)>;

class Transport {
public:
    virtual ~Transport() = default;

    [[nodiscard]] virtual Result<HttpResponse>
    post(const HttpRequest& request, const BodySink& sink, const CancelFlag* cancel) = 0;

    // NOLINTNEXTLINE(performance-unnecessary-value-param): overrides keep them
    virtual void post_async(const HttpRequest& request, BodySink sink, ResponseCallback done,
                            const CancelFlag* cancel) {
        done(post(request, sink, cancel));
    }
    // NOLINTNEXTLINE(performance-unnecessary-value-param): overrides keep it
    virtual void later(std::chrono::milliseconds delay, std::function<void()> then) {
        std::this_thread::sleep_for(delay);
        then();
    }
};

struct HttpOptions {
    std::string ca_file{}; // NOLINT(readability-redundant-member-init)
    // A proxy, as http://[user:password@]host:port; "" for none.
    std::string proxy{}; // NOLINT(readability-redundant-member-init)
    std::function<std::string(const std::string& name)>
        environment{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] std::shared_ptr<Transport> make_http_transport(HttpOptions options);

[[nodiscard]] std::shared_ptr<Transport> http_transport();

void post_in_background(std::shared_ptr<Transport> transport, HttpRequest request,
                        ResponseCallback done);

[[nodiscard]] std::shared_ptr<Transport> refusing_transport(std::string message);

[[nodiscard]] bool retryable(int status) noexcept;

[[nodiscard]] std::chrono::milliseconds retry_delay(const HttpResponse& reply, int attempt);

[[nodiscard]] bool wait_for(std::chrono::milliseconds delay, const CancelFlag* cancel);

[[nodiscard]] Error http_error(std::string_view who, const HttpResponse& reply);

[[nodiscard]] Result<HttpResponse> post_with_retries(Transport& transport,
                                                     const HttpRequest& request,
                                                     std::string_view who, int max_retries,
                                                     const CancelFlag* cancel = nullptr);

struct Url {
    std::string scheme;
    std::string host;
    int port = 0;
    std::string path;
};

[[nodiscard]] Result<Url> parse_url(std::string_view url);

[[nodiscard]] std::string proxy_for(const Url& url, const HttpOptions& options);

struct SseEvent {
    std::string event;
    std::string data;
};

class SseParser {
public:
    [[nodiscard]] std::vector<SseEvent> feed(std::string_view data);
    [[nodiscard]] std::vector<SseEvent> finish();

private:
    void line(std::string_view text, std::vector<SseEvent>& events);

    std::string buffer_;
    SseEvent current_;
    bool has_data_ = false;
};

}
