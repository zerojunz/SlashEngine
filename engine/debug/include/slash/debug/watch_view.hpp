#pragma once

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/debug/placement.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slash::debug {

struct Outline {
    std::string id;
    bool added = false;
    float x = 0.0F;
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    float alpha = 1.0F;

    bool operator==(const Outline&) const = default;
};

inline constexpr double kOutlineHold = 3.0;
inline constexpr double kOutlineFade = 2.0;

class WatchView {
public:
    explicit WatchView(asset::Assets& assets);
    ~WatchView();
    WatchView(const WatchView&) = delete;
    WatchView& operator=(const WatchView&) = delete;
    WatchView(WatchView&&) = delete;
    WatchView& operator=(WatchView&&) = delete;

    void touch(std::string_view id, bool added, double seconds);
    void touch(const json::Value& line, double seconds);
    void set_status(std::string text);

    void update(const world::World& watched, asset::Assets& assets,
                const canvas::FrameContents& contents, Vec2 viewport, double seconds,
                bool world_changed);

    [[nodiscard]] const std::vector<Outline>& outlines() const noexcept { return outlines_; }
    [[nodiscard]] const std::string& status() const noexcept { return status_; }
    [[nodiscard]] const world::World* world() const { return &world_; }

private:
    struct Touch {
        std::string id;
        bool added = false;
        double seconds = 0.0;
    };

    void lay_out(Vec2 viewport);

    world::ComponentRegistry components_;
    world::World world_;
    std::vector<Touch> touches_;
    std::vector<Outline> outlines_;
    std::string status_;
    Placement placement_;
    std::size_t shown_ = 0;
};

}
