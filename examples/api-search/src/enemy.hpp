#pragma once

#include "slash/core/math.hpp"
#include "slash/core/reflect.hpp"
#include "slash/world/world.hpp"

namespace arena {

struct Enemy {
    float speed = 90.0F;
    float sight = 160.0F;
    bool chasing = false;
};
SLASH_COMPONENT(Enemy, speed, sight, chasing)

enum class State {
    Idle,
    Chase,
};

State next_state(const Enemy& enemy, slash::Vec2 from, slash::Vec2 to);

void chase(slash::world::World& world, double tick_seconds);

}
