#pragma once

#include "slash/input/input.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

union SDL_Event;
struct SDL_Gamepad;
struct SDL_Window;

namespace slash::input {

class SdlReader {
public:
    SdlReader() = default;
    SdlReader(const SdlReader&) = delete;
    SdlReader& operator=(const SdlReader&) = delete;
    SdlReader(SdlReader&&) = delete;
    SdlReader& operator=(SdlReader&&) = delete;
    ~SdlReader();

    void read(const SDL_Event& event, world::World& world);

    void set_filter(std::function<bool(const Event&)> filter) { filter_ = std::move(filter); }

    void set_text_input(SDL_Window* window, const TextInput& request);

    void set_mouse_mode(SDL_Window* window, MouseMode mode);

    void update(world::World& world);

    [[nodiscard]] std::size_t gamepads() const noexcept { return gamepads_.size(); }

private:
    int finger_index(std::uint64_t finger, bool add);
    void apply_mouse_mode(SDL_Window* window, MouseMode target);

    std::map<std::uint32_t, int> devices_;
    std::map<int, SDL_Gamepad*> gamepads_;
    std::map<std::uint64_t, int> fingers_;
    std::map<int, std::pair<Vec3f, Vec3f>> sensors_;
    TextInput text_input_;
    SDL_Window* mouse_window_ = nullptr;
    MouseMode requested_mouse_mode_ = MouseMode::Normal;
    MouseMode applied_mouse_mode_ = MouseMode::Normal;
    bool window_focused_ = true;
    std::function<bool(const Event&)> filter_;
};

}
