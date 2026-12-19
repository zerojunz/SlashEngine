#pragma once

#include "slash/ai/provider.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::ai {

enum class ReplayMode : std::uint8_t {
    Replay,
    Record,
    Auto,
};

[[nodiscard]] std::string_view to_string(ReplayMode mode) noexcept;
[[nodiscard]] std::optional<ReplayMode> replay_mode_from_string(std::string_view name) noexcept;

class ReplayProvider : public Provider {
public:
    struct Options {
        std::string path;
        std::string model;
        ReplayMode mode = ReplayMode::Auto;
        std::shared_ptr<Provider> inner{}; // NOLINT(readability-redundant-member-init)
        bool write = true;
    };

    explicit ReplayProvider(Options options);

    [[nodiscard]] const Capabilities& capabilities() const override;
    [[nodiscard]] Result<Response> complete(const Request& request,
                                            const StreamSink& sink = nullptr,
                                            const CancelFlag* cancel = nullptr) override;
    void start(const Request& request, StreamSink sink, ReplyCallback done,
               const CancelFlag* cancel = nullptr) override;

    [[nodiscard]] static std::string key(std::string_view model, const Request& request);

private:
    struct Recording {
        json::Value request;
        json::Value response;
        std::vector<std::string> chunks;
    };

    Result<void> load();
    Result<void> save() const;
    [[nodiscard]] std::optional<Result<Response>> answer(const std::string& request_key,
                                                         const StreamSink& sink);
    [[nodiscard]] Result<Response> record(const std::string& request_key, const Request& request,
                                          Result<Response> response,
                                          std::vector<std::string> chunks);

    Options options_;
    Capabilities capabilities_;
    std::mutex mutex_;
    bool loaded_ = false;
    std::map<std::string, Recording, std::less<>> recordings_;
};

}
