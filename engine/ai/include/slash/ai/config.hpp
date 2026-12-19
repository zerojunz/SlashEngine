#pragma once

#include "slash/ai/provider.hpp"
#include "slash/ai/replay.hpp"
#include "slash/ai/transport.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::ai {

inline constexpr std::string_view kConfigFile = "providers.json";

inline constexpr std::string_view kReplayVariable = "SLASH_AI_REPLAY";

struct ProviderConfig {
    std::string type;
    std::string model;
    std::string url;
    std::string api_key_env;
    std::map<std::string, std::string> headers;
    Capabilities capabilities;
    std::optional<std::int64_t> max_tokens;
    std::string max_tokens_param = "max_tokens";
    int timeout_seconds = 600;
    int max_retries = 2;
};

struct RoleConfig {
    std::string provider;
    std::string model;
    std::string system;
    Params params;
};

struct GeneratorConfig {
    std::string type;
    std::string model;
    std::string url;
    std::string api_key_env;
    std::map<std::string, std::string> headers;
    std::string license;
    json::Value options;
    int timeout_seconds = 600;
    int max_retries = 2;
};

struct LibraryConfig {
    std::string team;
    std::string token_env = "SLASH_LIBRARY_TOKEN";
    int timeout_seconds = 60;
};

struct ReplayConfig {
    std::string file;
    ReplayMode mode = ReplayMode::Auto;
};

struct Config {
    std::map<std::string, ProviderConfig, std::less<>> providers;
    std::map<std::string, RoleConfig, std::less<>> roles;
    std::map<std::string, GeneratorConfig, std::less<>> generators;
    std::optional<ReplayConfig> replay;
    std::optional<LibraryConfig> library;
};

[[nodiscard]] const json::Value& config_schema();

[[nodiscard]] std::vector<json::ValidationError> check_config(const json::Value& document);

[[nodiscard]] Result<Config> parse_config(const json::Value& document);

[[nodiscard]] Result<Config> load_config(std::string_view project_root);

struct OpenOptions {
    std::string project_root = ".";
    std::shared_ptr<Transport> transport{}; // NOLINT(readability-redundant-member-init)
    std::function<std::string(const std::string& name)>
        environment{}; // NOLINT(readability-redundant-member-init)
    bool write_replays = true;
};

struct Opened {
    std::shared_ptr<Provider> provider;
    std::string provider_name;
    std::string type;
    std::string model;
};

[[nodiscard]] Result<Opened> open(const Config& config, std::string_view name,
                                  const OpenOptions& options = {});

}
