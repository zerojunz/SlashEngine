#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/ui/accessibility.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace slash::accessibility {

[[nodiscard]] bool available();

inline constexpr std::uint64_t kWindowNode = 1;

struct Target {
    entt::entity entity = entt::null;
    bool menu = false;
    int item = -1;
};

[[nodiscard]] std::uint64_t node_id(entt::entity entity, bool menu = false, int item = -1);
[[nodiscard]] std::optional<Target> target_of(std::uint64_t id);

struct Node {
    std::string role = "container";
    std::string name;
    std::string description;
    std::string value;
    std::string placeholder;
    std::string tooltip;
    std::string live = "off";
    std::string popup_type;
    std::optional<bool> checked;
    std::optional<std::array<double, 4>> range;
    std::optional<Vec4> color;
    std::optional<std::array<double, 4>> bounds;
    std::optional<std::array<int, 2>> selection;
    bool selected = false;
    bool busy = false;
    std::vector<std::string> flags;
    std::vector<std::string> actions;
    std::vector<std::uint64_t> children;
    std::vector<std::uint64_t> controls;
    std::vector<std::uint64_t> described_by;
    std::vector<std::uint64_t> labeled_by;
    std::vector<std::uint64_t> flow_to;
    std::vector<std::uint64_t> radio_group;

    bool operator==(const Node&) const = default;
};

struct Snapshot {
    std::vector<std::pair<std::uint64_t, Node>> nodes;
    std::uint64_t focus = kWindowNode;
};

[[nodiscard]] Snapshot snapshot(const ui::AccessTree& tree, std::string_view name,
                                double scale = 1.0);
[[nodiscard]] Snapshot snapshot(const world::World& world, std::string_view name,
                                double scale = 1.0);

[[nodiscard]] std::vector<std::size_t> changed(const Snapshot& before, const Snapshot& now);

struct Request {
    std::uint64_t node = 0;
    std::string action;
    json::Value data;
};

Result<void> perform(world::World& world, const Request& request, double scale = 1.0);

class Backend {
public:
    static std::unique_ptr<Backend> attach(SDL_Window* window, std::string name);

    Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    virtual ~Backend() = default;

    virtual void update(world::World& world) = 0;
    virtual void handle_event(const SDL_Event& event) = 0;
    [[nodiscard]] virtual bool active() const = 0;
};

}
