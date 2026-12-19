#pragma once

#include "slash/autopilot/bridge.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace slash::ai {
class Provider;
}

namespace slash::world {
class World;
}

namespace slash::autopilot {

struct AgentOptions {
    std::shared_ptr<ai::Provider> provider;
    std::string model;
    std::string project_root = ".";
    int max_turns = 60;
    double play_seconds = 0.0;
    std::int64_t max_tokens = 0;
    std::int64_t reply_tokens = 4096;
    bool wait = false;
    bool pictures = true;
};

[[nodiscard]] Connector agent_connector(AgentOptions options);

[[nodiscard]] std::function<double()> game_clock(const world::World& world, double tick_seconds);

}
