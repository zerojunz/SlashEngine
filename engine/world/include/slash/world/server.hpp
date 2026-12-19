#pragma once

namespace slash::world {

class World;

void set_dedicated_server(World& world, bool server);
[[nodiscard]] bool is_dedicated_server(const World& world);

}
