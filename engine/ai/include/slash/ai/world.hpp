#pragma once

#include "slash/ai/config.hpp"
#include "slash/ai/provider.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace slash::world {
class World;
}

namespace slash::ai {

struct WorldSettings {
    OpenOptions open;
    bool wait = false;
};

void install(world::World& world, WorldSettings settings);
[[nodiscard]] bool installed(const world::World& world);
void set_wait(world::World& world, bool wait);

[[nodiscard]] Result<std::string> ask(world::World& world, std::string_view role, Request request);
[[nodiscard]] Result<std::string> ask(world::World& world, std::string_view role,
                                      std::string prompt);

[[nodiscard]] std::string reply_text(const world::World& world, std::string_view request);
[[nodiscard]] bool pending(const world::World& world, std::string_view request);
void cancel(world::World& world, std::string_view request);

struct Snapshot {
    std::uint64_t next_request = 1;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

}
