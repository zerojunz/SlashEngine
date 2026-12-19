#pragma once

#include "slash/command/command.hpp"
#include "slash/net/http.hpp"

namespace slash::world {
class World;
}

namespace slash::command {

void register_net_commands(Registry& registry);

void install_session_http(world::World& world, net::HttpSender network);

}
