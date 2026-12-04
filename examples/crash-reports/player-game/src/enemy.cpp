// The game's code a player's crashes point at: a bat's update reads the player it chases after
// that player is gone.
#include "enemy.hpp"

namespace cave {

void Bat::update(float dt) {
    position_ += (target_->position - position_) * dt;
}

void Bat::on_hit(int damage) {
    health_ -= damage;
}

} // namespace cave
