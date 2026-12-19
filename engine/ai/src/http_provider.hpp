#pragma once

#include "slash/ai/adapters.hpp"
#include "slash/ai/provider.hpp"
#include "slash/ai/transport.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace slash::ai::detail {

class StreamState {
public:
    virtual ~StreamState() = default;
    [[nodiscard]] virtual Result<void> event(const SseEvent& event, const StreamSink& sink) = 0;
    [[nodiscard]] virtual Result<Response> finish() = 0;
};

class HttpProvider : public Provider {
public:
    HttpProvider(std::string_view type, AdapterOptions options);

    [[nodiscard]] const Capabilities& capabilities() const final { return options_.capabilities; }
    [[nodiscard]] Result<Response> complete(const Request& original, const StreamSink& sink,
                                            const CancelFlag* cancel) final;
    void start(const Request& original, StreamSink sink, ReplyCallback done,
               const CancelFlag* cancel) final;

    [[nodiscard]] virtual Result<Response> parse(const json::Value& body) const = 0;

protected:
    [[nodiscard]] virtual HttpRequest build(const Request& request, bool stream) const = 0;
    [[nodiscard]] virtual std::unique_ptr<StreamState> start_stream() const = 0;
    virtual void note_reply(const Request& /*request*/, Response& /*response*/) const {}

    [[nodiscard]] const AdapterOptions& options() const noexcept { return options_; }
    [[nodiscard]] std::string url(std::string_view path) const;
    [[nodiscard]] std::optional<std::int64_t> max_tokens(const Request& request) const;

private:
    struct Exchange;
    [[nodiscard]] Result<Exchange> prepare(const Request& original, StreamSink sink) const;
    static void send(const std::shared_ptr<Exchange>& exchange, ReplyCallback done,
                     const CancelFlag* cancel);

    std::string type_;
    AdapterOptions options_;
};

[[nodiscard]] json::Value argument_object(const json::Value& arguments);

[[nodiscard]] std::int64_t int_or_zero(const json::Value& value, std::string_view key);

[[nodiscard]] std::shared_ptr<Provider> make_openai(AdapterOptions options);
[[nodiscard]] std::shared_ptr<Provider> make_openai_responses(AdapterOptions options);
[[nodiscard]] std::shared_ptr<Provider> make_anthropic(AdapterOptions options);
[[nodiscard]] std::shared_ptr<Provider> make_gemini(AdapterOptions options);

}
