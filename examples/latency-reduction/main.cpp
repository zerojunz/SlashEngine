
#include "slash/render/device.hpp"
#include "slash/render/latency.hpp"
#include "slash/runtime/game.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace {

namespace render = slash::render;

class Printer final : public render::LatencyReducer {
public:
    void sleep(std::uint64_t frame) override {
        std::printf("frame %llu: sleep\n", static_cast<unsigned long long>(frame));
    }
    void mark(render::LatencyMarker marker, std::uint64_t frame) override {
        const std::string name(render::latency_marker_name(marker));
        std::printf("frame %llu: %s\n", static_cast<unsigned long long>(frame), name.c_str());
    }
};

}

int main() {
    if (auto added = render::add_latency_reducer(
            {.name = "printer",
             .supports = {},
             .make =
                 [](const render::NativeDevice& device) {
                     std::printf("made for the %s device\n",
                                 std::string(render::backend_name(device.backend)).c_str());
                     return std::unique_ptr<render::LatencyReducer>(std::make_unique<Printer>());
                 }});
        !added) {
        std::fprintf(stderr, "%s\n", added.error().message.c_str());
        return 1;
    }
    auto game = slash::runtime::Game::start({.data_dir = ".", .headless = true, .max_ticks = 2});
    if (!game) {
        std::fprintf(stderr, "%s\n", game.error().message.c_str());
        return 1;
    }
    while (game.value()->frame()) {
    }
    std::printf("started: %s\n",
                game.value()->summary().find("latency_reduction")->as_bool() ? "yes" : "no");
    return 0;
}
