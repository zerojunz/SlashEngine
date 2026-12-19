#pragma once

#include "slash/ai/provider.hpp"
#include "slash/ai/transport.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ai {

inline constexpr std::array<std::string_view, 4> kAdapterTypes = {"anthropic", "gemini", "openai",
                                                                  "openai-responses"};

struct AdapterOptions {
    std::string url;
    std::string model;
    std::string api_key;
    std::vector<std::pair<std::string, std::string>> headers;
    Capabilities capabilities;
    std::optional<std::int64_t> max_tokens;
    std::string max_tokens_param = "max_tokens";
    int timeout_seconds = 600;
    int max_retries = 2;
    std::shared_ptr<Transport> transport;
};

// The vendor's base URL for an adapter type: "https://api.openai.com/v1",
// "https://api.anthropic.com" or "https://generativelanguage.googleapis.com/v1beta".
[[nodiscard]] std::string_view default_url(std::string_view type) noexcept;

[[nodiscard]] Result<std::shared_ptr<Provider>> make_adapter(std::string_view type,
                                                             AdapterOptions options);

}
