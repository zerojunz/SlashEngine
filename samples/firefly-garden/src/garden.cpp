// Firefly Garden: a gardener catches the fireflies drifting over a night garden before the ghost
// that wakes at the far end catches the gardener. The gardener walks with four actions; each
// firefly circles its home; the ghost floats straight at the gardener, slower than a walk. Every
// firefly caught wins, and the ghost's touch loses.

#include "slash/input/input.hpp"
#include "slash/world/components.hpp"
#include "slash/world/game_module.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using slash::real_t;
using slash::Vec2;
namespace input = slash::input;
namespace world = slash::world;

constexpr real_t kGardenWidth = 640.0F;
constexpr real_t kGardenHeight = 360.0F;

// The player: walks with its four actions.
struct Gardener {
    std::string left_action = "move_left";
    std::string right_action = "move_right";
    std::string up_action = "move_up";
    std::string down_action = "move_down";
    float speed = 170.0F; // pixels a second
    float radius = 10.0F;
};
SLASH_COMPONENT(Gardener, left_action, right_action, up_action, down_action, speed, radius)

// A firefly: circles its home until the gardener touches it, then goes dark.
struct Firefly {
    Vec2 home;
    float drift = 8.0F; // the circle's radius, in pixels
    float spin = 1.5F;  // radians a second; negative turns the other way
    float phase = 0.0F; // where on the circle it is, in radians
    float radius = 6.0F;
    bool caught = false;
};
SLASH_COMPONENT(Firefly, home, drift, spin, phase, radius, caught)

// The ghost: wakes after wake_after seconds and floats straight at the gardener.
struct Ghost {
    float speed = 95.0F; // pixels a second
    float radius = 12.0F;
    float wake_after = 1.5F; // seconds
};
SLASH_COMPONENT(Ghost, speed, radius, wake_after)

// The game's state, shown by the entity's Label.
struct Garden {
    int caught = 0;
    int fireflies = 0;             // how many there are, counted on the first tick
    std::string state = "playing"; // "playing", "won" or "lost"
    float seconds = 0.0F;          // since the game began
};
SLASH_COMPONENT(Garden, caught, fireflies, state, seconds)

real_t distance(Vec2 a, Vec2 b) {
    const real_t dx = a.x - b.x;
    const real_t dy = a.y - b.y;
    return std::sqrt((dx * dx) + (dy * dy));
}

void show(world::World& game_world, entt::entity entity, const Garden& garden) {
    auto* label = game_world.ecs().try_get<world::Label>(entity);
    if (label == nullptr) {
        return;
    }
    if (garden.state == "won") {
        label->text = "Every firefly caught";
    } else if (garden.state == "lost") {
        label->text = "The ghost got you";
    } else {
        label->text =
            "Fireflies " + std::to_string(garden.caught) + " / " + std::to_string(garden.fireflies);
    }
}

// Circles each firefly that is still out around its home.
void drift_fireflies(world::World& game_world, real_t seconds) {
    auto fireflies = game_world.ecs().view<Firefly, world::Transform2D>();
    for (const entt::entity entity : fireflies) {
        Firefly& firefly = fireflies.get<Firefly>(entity);
        if (firefly.caught) {
            continue;
        }
        firefly.phase =
            std::fmod(firefly.phase + (firefly.spin * static_cast<float>(seconds)), 6.2831853F);
        world::Transform2D& place = fireflies.get<world::Transform2D>(entity);
        place.position = {firefly.home.x + (firefly.drift * std::cos(firefly.phase)),
                          firefly.home.y + (firefly.drift * std::sin(firefly.phase))};
    }
}

// Catches the fireflies the gardener touches; returns how many are left.
int catch_fireflies(world::World& game_world, Vec2 gardener_at, real_t gardener_radius,
                    Garden& garden) {
    int left = 0;
    auto fireflies = game_world.ecs().view<Firefly, world::Transform2D>();
    for (const entt::entity entity : fireflies) {
        Firefly& firefly = fireflies.get<Firefly>(entity);
        if (firefly.caught) {
            continue;
        }
        const Vec2 at = fireflies.get<world::Transform2D>(entity).position;
        if (distance(at, gardener_at) > gardener_radius + firefly.radius) {
            ++left;
            continue;
        }
        firefly.caught = true;
        ++garden.caught;
        if (auto* shape = game_world.ecs().try_get<world::Polygon2D>(entity)) {
            shape->visible = false;
        }
    }
    return left;
}

void play(world::World& game_world, double tick_seconds) {
    const auto seconds = static_cast<real_t>(tick_seconds);
    auto& ecs = game_world.ecs();
    auto gardens = ecs.view<Garden>();
    auto gardeners = ecs.view<Gardener, world::Transform2D>();
    if (gardens.empty() || gardeners.begin() == gardeners.end()) {
        return;
    }
    const entt::entity board = gardens.front();
    Garden& garden = gardens.get<Garden>(board);
    if (garden.state != "playing") {
        return;
    }
    if (garden.fireflies == 0) {
        garden.fireflies = static_cast<int>(ecs.view<Firefly>().size());
    }
    garden.seconds += static_cast<float>(seconds);

    // The gardener walks, kept inside the garden.
    const entt::entity gardener_entity = *gardeners.begin();
    const Gardener& gardener = gardeners.get<Gardener>(gardener_entity);
    Vec2& gardener_at = gardeners.get<world::Transform2D>(gardener_entity).position;
    const Vec2 walk = input::get_vector(game_world, gardener.left_action, gardener.right_action,
                                        gardener.up_action, gardener.down_action);
    const real_t step = gardener.speed * seconds;
    const real_t radius = gardener.radius;
    gardener_at.x = std::clamp(gardener_at.x + (walk.x * step), radius, kGardenWidth - radius);
    gardener_at.y = std::clamp(gardener_at.y + (walk.y * step), radius, kGardenHeight - radius);

    drift_fireflies(game_world, seconds);
    const int before = garden.caught;
    const int left = catch_fireflies(game_world, gardener_at, radius, garden);
    if (left == 0) {
        garden.state = "won";
    }

    // The ghost floats at the gardener once awake.
    auto ghosts = ecs.view<Ghost, world::Transform2D>();
    for (const entt::entity entity : ghosts) {
        const Ghost& ghost = ghosts.get<Ghost>(entity);
        Vec2& at = ghosts.get<world::Transform2D>(entity).position;
        const real_t apart = distance(at, gardener_at);
        if (garden.state == "playing" && garden.seconds >= ghost.wake_after && apart > 0) {
            const real_t move = std::min(ghost.speed * seconds, apart);
            at = at + ((gardener_at - at) * (move / apart));
        }
        if (garden.state == "playing" && distance(at, gardener_at) <= ghost.radius + radius) {
            garden.state = "lost";
        }
    }
    if (garden.caught != before || garden.state != "playing") {
        show(game_world, board, garden);
    }
}

} // namespace

SLASH_GAME_MODULE(game) {
    game.add_component<Gardener>()
        .set_doc("The player: walks with its four actions and catches the fireflies it touches.")
        .describe("speed", {.doc = "Pixels a second."})
        .describe("radius", {.doc = "How near a firefly or the ghost must come, in pixels."});
    game.add_component<Firefly>()
        .set_doc("A firefly: circles its home until the gardener touches it, then goes dark.")
        .describe("home", {.doc = "The middle of the circle it drifts on, in pixels."})
        .describe("drift", {.doc = "The circle's radius, in pixels."})
        .describe("spin", {.doc = "Radians a second; negative turns the other way."})
        .describe("caught", {.doc = "The gardener caught it."});
    game.add_component<Ghost>()
        .set_doc("The ghost: wakes after wake_after seconds and floats straight at the gardener.")
        .describe("speed", {.doc = "Pixels a second, slower than the gardener walks."})
        .describe("wake_after", {.doc = "Seconds before it starts to move."});
    game.add_component<Garden>()
        .set_doc("The game: fireflies caught and whether it is won or lost, shown by the "
                 "entity's Label.")
        .describe("fireflies", {.doc = "How many there are, counted on the first tick."})
        .describe("state", {.doc = "playing, won or lost."});
    game.add_system("garden", play,
                    {.doc = "Walks the gardener, drifts and catches fireflies, and moves the "
                            "ghost."});
}
