#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

class Session;

inline constexpr std::string_view kReplaySuffix = ".replay.json";
inline constexpr std::int64_t kReplayFormat = 1;
inline constexpr std::uint64_t kReplayCheckTicks = 60;

[[nodiscard]] json::Value replay_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_replay(const json::Value& replay);

Result<json::Value> start_recording(Session& session, std::string path);
Result<json::Value> stop_recording(Session& session);
[[nodiscard]] bool recording(const Session& session);

void register_replay_commands(Registry& registry);

}
