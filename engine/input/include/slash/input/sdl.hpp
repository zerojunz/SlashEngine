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

    void update(world::World& world);

    [[nodiscard]] std::size_t gamepads() const noexcept { return gamepads_.size(); }

private:
    int finger_index(std::uint64_t finger, bool add);

    std::map<std::uint32_t, int> devices_;
    std::map<int, SDL_Gamepad*> gamepads_;
    std::map<std::uint64_t, int> fingers_;
    std::map<int, std::pair<Vec3f, Vec3f>> sensors_;
    TextInput text_input_;
    std::function<bool(const Event&)> filter_;
};

}
