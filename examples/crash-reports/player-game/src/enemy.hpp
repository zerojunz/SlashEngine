#pragma once

namespace cave {

struct Player {
    float position = 0.0F;
};

class Bat {
public:
    void update(float dt);
    void on_hit(int damage);

private:
    float position_ = 0.0F;
    int health_ = 3;
    const Player* target_ = nullptr; // the player it chases; left dangling when they leave
};

} // namespace cave
