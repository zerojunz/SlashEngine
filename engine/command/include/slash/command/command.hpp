#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

enum class Capability : std::uint8_t {
    Read,
    Edit,
    Run,
    Filesystem,
    Build,
    Network,
};

[[nodiscard]] std::string_view to_string(Capability capability) noexcept;
[[nodiscard]] std::optional<Capability> capability_from_string(std::string_view name) noexcept;

[[nodiscard]] Result<std::vector<Capability>> parse_capabilities(std::string_view list);

enum class Effect : std::uint8_t {
    Read,
    Edit,
    Replace,
    History,
    Compound,
};

[[nodiscard]] constexpr bool changes_world(Effect effect) noexcept {
    return effect == Effect::Edit || effect == Effect::Replace || effect == Effect::Compound;
}

namespace code {
inline constexpr int kParseError = -32700;
inline constexpr int kInvalidRequest = -32600;
inline constexpr int kMethodNotFound = -32601;
inline constexpr int kInvalidParams = -32602;
inline constexpr int kInternalError = -32603;
inline constexpr int kNotFound = -32001;
inline constexpr int kInvalidArgument = -32002;
inline constexpr int kPermissionDenied = -32003;
inline constexpr int kPlatformFailure = -32004;
inline constexpr int kConflict = -32005;
inline constexpr int kPaused = -32006;
}

struct Reply {
    bool ok = true;
    json::Value value;
    int code = 0;
    std::string message;
    json::Value data;

    [[nodiscard]] static Reply success(json::Value value);
    [[nodiscard]] static Reply failure(int code, std::string message, json::Value data = {});
    [[nodiscard]] static Reply failure(const Error& error);
    [[nodiscard]] static Reply invalid_params(const std::vector<json::ValidationError>& errors);
};

class Session;

using Handler = std::function<Reply(Session& session, const json::Value& params)>;

struct Command {
    std::string name;
    std::string description;
    std::vector<Capability> capabilities;
    Effect effect = Effect::Read;
    json::Value params;
    Handler handler;
    bool checks_network_capability = false;
};

class Registry {
public:
    void add(Command command);
    void replace(Command command);

    [[nodiscard]] const Command* find(std::string_view name) const;

    [[nodiscard]] std::span<const Command> commands() const noexcept { return commands_; }

private:
    std::vector<Command> commands_;
};

}
