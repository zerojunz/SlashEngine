#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace slash::ai {

enum class Role : std::uint8_t {
    System,
    User,
    Assistant,
    Tool,
};

[[nodiscard]] std::string_view to_string(Role role) noexcept;
[[nodiscard]] std::optional<Role> role_from_string(std::string_view name) noexcept;

struct Image {
    std::string media_type;
    std::string data;
};

struct ToolCall {
    std::string id;
    std::string name;
    json::Value arguments = json::Object{}; // NOLINT(readability-redundant-member-init)
};

struct Message {
    Role role = Role::User;
    std::string text{};                 // NOLINT(readability-redundant-member-init)
    std::vector<Image> images{};        // NOLINT(readability-redundant-member-init): User messages
    std::vector<ToolCall> tool_calls{}; // NOLINT(readability-redundant-member-init): Assistant
    std::string tool_call_id{};         // NOLINT(readability-redundant-member-init): Tool messages
    bool is_error = false;
    json::Value native{}; // NOLINT(readability-redundant-member-init)
};

struct ToolSpec {
    std::string name;
    std::string description{}; // NOLINT(readability-redundant-member-init)
    json::Value parameters{};  // NOLINT(readability-redundant-member-init)
};

struct Params {
    std::optional<std::int64_t> max_tokens;
    std::optional<double> temperature;
    std::vector<std::string> stop;
    std::optional<std::int64_t> seed;
};

struct Request {
    std::vector<Message> messages;
    std::vector<ToolSpec> tools;
    json::Value output_schema;
    Params params;
};

enum class StopReason : std::uint8_t {
    End,
    ToolCalls,
    MaxTokens,
    StopSequence,
    Refused,
    Other,
};

[[nodiscard]] std::string_view to_string(StopReason reason) noexcept;
[[nodiscard]] std::optional<StopReason> stop_reason_from_string(std::string_view name) noexcept;

struct Usage {
    std::int64_t input_tokens = 0;
    std::int64_t output_tokens = 0;
};

struct Response {
    Message message;
    json::Value output;
    StopReason stop = StopReason::End;
    Usage usage;
    std::string model;
    bool replayed = false;
};

struct Capabilities {
    bool tools = true;
    bool json_schema_output = true;
    bool vision = true;
    bool streaming = true;
    std::int64_t context_tokens = 0;
};

using StreamSink = std::function<void(std::string_view text)>;

using CancelFlag = std::atomic<bool>;

using ReplyCallback = std::function<void(Result<Response> response)>;

class Provider : public std::enable_shared_from_this<Provider> {
public:
    virtual ~Provider() = default;

    [[nodiscard]] virtual const Capabilities& capabilities() const = 0;

    [[nodiscard]] virtual Result<Response> complete(const Request& request,
                                                    const StreamSink& sink = nullptr,
                                                    const CancelFlag* cancel = nullptr) = 0;

    // NOLINTNEXTLINE(performance-unnecessary-value-param)
    virtual void start(const Request& request, StreamSink sink, ReplyCallback done,
                       const CancelFlag* cancel = nullptr) {
        done(complete(request, sink, cancel));
    }
};

[[nodiscard]] Result<Request> fit_request(const Request& request, const Capabilities& capabilities);

[[nodiscard]] Result<json::Value> parse_output(std::string_view text, const json::Value& schema);

[[nodiscard]] json::Value to_json(const Message& message);
[[nodiscard]] json::Value to_json(const Request& request);
[[nodiscard]] json::Value to_json(const Response& response);
[[nodiscard]] Result<Message> message_from_json(const json::Value& value);
[[nodiscard]] Result<Request> request_from_json(const json::Value& value);
[[nodiscard]] Result<Response> response_from_json(const json::Value& value);

class Call {
public:
    Call(std::shared_ptr<Provider> provider, Request request, bool stream = false);
    ~Call();

    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;
    Call(Call&&) = delete;
    Call& operator=(Call&&) = delete;

    [[nodiscard]] bool done() const noexcept;
    [[nodiscard]] std::string text() const;
    [[nodiscard]] const Result<Response>* result() const noexcept;
    void wait();

private:
    struct Shared {
        mutable std::mutex mutex;
        std::string text;
        std::optional<Result<Response>> result;
        std::atomic<bool> done = false;
        CancelFlag cancel = false;

        void append(std::string_view piece);
        void finish(Result<Response> outcome);
    };

    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    std::thread thread_;
};

}
