#pragma once

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/input/input.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace slash::debug {

struct FrameStats {
    double fps = 0.0;
    double frame_ms = 0.0;
    double tick_seconds = 1.0 / 60.0;
};

class Overlay {
public:
    explicit Overlay(asset::Assets& assets);
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    Overlay(Overlay&&) = delete;
    Overlay& operator=(Overlay&&) = delete;

    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void set_visible(bool visible);
    [[nodiscard]] bool collisions() const noexcept { return collisions_; }
    void set_collisions(bool collisions);

    bool handle(const input::Event& event);

    void update(command::Session& session, const FrameStats& frames,
                const canvas::CanvasRenderer& canvas, Vec2 viewport);

    [[nodiscard]] const world::World* world() const { return visible_ ? &world_ : nullptr; }

    [[nodiscard]] std::vector<std::string> lines() const;

private:
    [[nodiscard]] bool on_panel(Vec2 point) const;
    bool take(const input::Event& event);
    void sync_buttons(bool playing);

    world::ComponentRegistry components_;
    world::World world_;
    bool visible_ = false;
    bool collisions_ = false;
    std::uint32_t pressing_ = 0;
    Vec2 mouse_;
    bool has_mouse_ = false;
    Vec2 panel_position_;
    Vec2 panel_size_;
};

void register_commands(command::Registry& registry, Overlay& overlay);

}
