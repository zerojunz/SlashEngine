#include "enemy.hpp"

namespace cave {

void Bat::update(float dt) {
    position_ += (target_->position - position_) * dt;
}

void Bat::on_hit(int damage) {
    health_ -= damage;
}

}
