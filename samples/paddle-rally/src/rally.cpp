// Paddle Rally: two paddles and a ball. A player moves a paddle with its up and down actions, or
// the computer moves it after the ball; the ball bounces off the top and bottom of the court and
// off the paddles, a little faster each hit and angled by where it hits, and a ball past a
// paddle scores for the other side. The first to points_to_win wins the match.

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

constexpr real_t kCourtWidth = 640.0F;
constexpr real_t kCourtHeight = 360.0F;
constexpr real_t kServeSpeed = 260.0F;
constexpr real_t kSpin = 160.0F; // extra up or down speed when the ball hits a paddle's end

// A paddle: a player's, moved by its actions, or the computer's.
struct Paddle {
    std::string up_action;
    std::string down_action;
    bool computer = false;
    float speed = 300.0F; // pixels a second
    float half_height = 30.0F;
    float half_width = 6.0F;
    float skill = 0.85F; // the computer's share of the paddle's speed
};
SLASH_COMPONENT(Paddle, up_action, down_action, computer, speed, half_height, half_width, skill)

struct Ball {
    Vec2 velocity{kServeSpeed, 90.0F}; // pixels a second
    float radius = 6.0F;
    float speed_up = 1.05F; // each paddle hit
    float max_speed = 720.0F;
};
SLASH_COMPONENT(Ball, velocity, radius, speed_up, max_speed)

// The match's score, shown by the entity's Label.
struct Rally {
    int left = 0;
    int right = 0;
    int points_to_win = 5;
    std::string winner; // "left" or "right" once the match is won
    int serves = 0;
};
SLASH_COMPONENT(Rally, left, right, points_to_win, winner, serves)

real_t length(Vec2 v) {
    return std::sqrt((v.x * v.x) + (v.y * v.y));
}

// Moves each paddle: by its actions, or toward the ball when the computer plays it.
void move_paddles(world::World& game_world, real_t seconds, Vec2 ball_at, Vec2 ball_velocity) {
    auto paddles = game_world.ecs().view<Paddle, world::Transform2D>();
    for (const entt::entity entity : paddles) {
        const Paddle& paddle = paddles.get<Paddle>(entity);
        world::Transform2D& place = paddles.get<world::Transform2D>(entity);
        real_t move = 0.0F;
        if (paddle.computer) {
            const bool coming = (place.position.x < kCourtWidth / 2) == (ball_velocity.x < 0);
            const real_t target = coming ? ball_at.y : kCourtHeight / 2;
            const real_t most = paddle.speed * paddle.skill * seconds;
            move = std::clamp(target - place.position.y, -most, most);
        } else {
            move = input::get_axis(game_world, paddle.up_action, paddle.down_action) *
                   paddle.speed * seconds;
        }
        place.position.y = std::clamp(place.position.y + move, paddle.half_height,
                                      kCourtHeight - paddle.half_height);
    }
}

// Puts the ball back in the middle, heading toward the side that just lost the point.
void serve(Ball& ball, world::Transform2D& place, Rally& rally, real_t toward) {
    ++rally.serves;
    place.position = {kCourtWidth / 2, kCourtHeight / 2};
    const real_t up = rally.serves % 2 == 0 ? 1.0F : -1.0F;
    ball.velocity = {toward * kServeSpeed, up * 90.0F};
}

void show(world::World& game_world, entt::entity entity, const Rally& rally) {
    auto* label = game_world.ecs().try_get<world::Label>(entity);
    if (label == nullptr) {
        return;
    }
    if (rally.winner.empty()) {
        label->text = std::to_string(rally.left) + " : " + std::to_string(rally.right);
    } else {
        label->text = rally.winner == "left" ? "Left wins" : "Right wins";
    }
}

void play(world::World& game_world, double tick_seconds) {
    const auto seconds = static_cast<real_t>(tick_seconds);
    auto& ecs = game_world.ecs();
    auto rallies = ecs.view<Rally>();
    if (rallies.empty()) {
        return;
    }
    const entt::entity scoreboard = rallies.front();
    Rally& rally = rallies.get<Rally>(scoreboard);
    auto balls = ecs.view<Ball, world::Transform2D>();
    if (balls.begin() == balls.end()) {
        return;
    }
    const entt::entity ball_entity = *balls.begin();
    Ball& ball = balls.get<Ball>(ball_entity);
    world::Transform2D& ball_place = balls.get<world::Transform2D>(ball_entity);
    move_paddles(game_world, seconds, ball_place.position, ball.velocity);
    if (!rally.winner.empty()) {
        return;
    }

    Vec2& at = ball_place.position;
    at = at + (ball.velocity * seconds);
    // The top and bottom of the court.
    if (at.y < ball.radius && ball.velocity.y < 0) {
        at.y = ball.radius;
        ball.velocity.y = -ball.velocity.y;
    } else if (at.y > kCourtHeight - ball.radius && ball.velocity.y > 0) {
        at.y = kCourtHeight - ball.radius;
        ball.velocity.y = -ball.velocity.y;
    }
    // The paddles, from the side facing the court.
    auto paddles = ecs.view<Paddle, world::Transform2D>();
    for (const entt::entity entity : paddles) {
        const Paddle& paddle = paddles.get<Paddle>(entity);
        const Vec2 middle = paddles.get<world::Transform2D>(entity).position;
        const bool left_side = middle.x < kCourtWidth / 2;
        const bool toward = left_side ? ball.velocity.x < 0 : ball.velocity.x > 0;
        if (!toward || std::abs(at.x - middle.x) > paddle.half_width + ball.radius ||
            std::abs(at.y - middle.y) > paddle.half_height + ball.radius) {
            continue;
        }
        at.x = middle.x + ((left_side ? 1.0F : -1.0F) * (paddle.half_width + ball.radius));
        const real_t speed = std::min(length(ball.velocity) * ball.speed_up, ball.max_speed);
        const real_t offset = std::clamp((at.y - middle.y) / paddle.half_height, -1.0F, 1.0F);
        Vec2 heading{left_side ? 1.0F : -1.0F, 0.0F};
        heading.y = ((ball.velocity.y / length(ball.velocity)) + (offset * kSpin / speed));
        heading = heading * (1.0F / length(heading));
        ball.velocity = heading * speed;
    }
    // Past a paddle: a point for the other side.
    if (at.x < -ball.radius || at.x > kCourtWidth + ball.radius) {
        const bool right_scored = at.x < 0;
        int& points = right_scored ? rally.right : rally.left;
        ++points;
        if (points >= rally.points_to_win) {
            rally.winner = right_scored ? "right" : "left";
            at = {kCourtWidth / 2, kCourtHeight / 2};
            ball.velocity = {};
        } else {
            serve(ball, ball_place, rally, right_scored ? -1.0F : 1.0F);
        }
        show(game_world, scoreboard, rally);
    }
}

} // namespace

SLASH_GAME_MODULE(game) {
    game.add_component<Paddle>()
        .set_doc("A paddle: a player moves it with its up and down actions, or the computer "
                 "moves it after the ball.")
        .describe("computer", {.doc = "The computer plays it."})
        .describe("speed", {.doc = "Pixels a second."})
        .describe("skill", {.doc = "The share of its speed the computer moves it at, 0 to 1."});
    game.add_component<Ball>()
        .set_doc("The ball: it bounces off the court's top and bottom and off paddles.")
        .describe("velocity", {.doc = "Pixels a second."})
        .describe("speed_up", {.doc = "How much faster each paddle hit makes it."});
    game.add_component<Rally>()
        .set_doc("The match: each side's points, shown by the entity's Label.")
        .describe("points_to_win", {.doc = "Points that win the match."})
        .describe("winner", {.doc = "left or right, once the match is won."});
    game.add_system("rally", play,
                    {.doc = "Moves the paddles and the ball, bounces it and keeps the score."});
}
