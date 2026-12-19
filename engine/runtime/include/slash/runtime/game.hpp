#pragma once

#include "slash/accessibility/accessibility.hpp"
#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/input/sdl.hpp"
#include "slash/net/http.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/run.hpp"
#include "slash/plugin/plugins.hpp"
#include "slash/render/device.hpp"
#include "slash/render/latency.hpp"
#include "slash/runtime/project.hpp"
#include "slash/services/endpoint.hpp"
#include "slash/services/services.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/game_module.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

union SDL_Event;

namespace slash::gameplay {
class Host;
}

namespace slash::runtime {

struct GameOptions {
    std::string data_dir;
    bool headless = false;
    bool server = false;
    std::uint64_t max_ticks = 0;
    world::GameModuleFunction gameplay = nullptr;
    void (*register_backends)(services::Backends& backends) = nullptr;
    services::HttpPoster analytics_post = nullptr;
    net::HttpSender http_sender = nullptr;
    std::map<std::string, SlashPluginEntry, std::less<>>
        plugins{}; // NOLINT(readability-redundant-member-init)
};

inline constexpr std::string_view kGameUsage =
    "Options:\n"
    "  --headless       Run with no window or GPU (needs --ticks)\n"
    "  --server         Run as a dedicated server: headless, in real time until stopped\n"
    "  --ticks <n>      Stop after n fixed ticks and print a JSON summary\n"
    "  --data <dir>     Folder with project.json (default: the exported data folder)\n"
    "  --help           Show this message\n";

[[nodiscard]] Result<GameOptions> parse_game_args(const std::vector<std::string>& args);

class Game {
public:
    [[nodiscard]] static Result<std::unique_ptr<Game>> start(const GameOptions& options);

    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    Game(Game&&) = delete;
    Game& operator=(Game&&) = delete;
    ~Game();

    bool frame();
    void request_quit() noexcept;
    void handle_event(const SDL_Event& event);

    [[nodiscard]] json::Value summary() const;

    [[nodiscard]] const Project& project() const noexcept { return project_; }
    [[nodiscard]] const std::string& data_dir() const noexcept { return data_dir_; }
    [[nodiscard]] world::World& world() noexcept { return world_; }
    [[nodiscard]] asset::Assets& assets() noexcept { return assets_; }
    [[nodiscard]] bool headless() const noexcept { return platform_.headless(); }
    [[nodiscard]] bool server() const noexcept { return server_; }
    [[nodiscard]] render::RenderDevice& renderer() noexcept { return *renderer_; }
    [[nodiscard]] platform::Loop& loop() noexcept { return *loop_; }

private:
    Game(Project project, platform::Platform platform, const std::string& data_dir);
    void draw();
    void draw_headset(const canvas::CanvasOptions& window);
    void warn_headset(const std::string& message);

    Project project_;
    std::string data_dir_;
    asset::Assets assets_;
    world::ComponentRegistry components_;
    world::World world_;
    std::unique_ptr<plugin::Plugins> plugins_;
    std::unique_ptr<gameplay::Host> gameplay_;
    platform::Platform platform_;
    input::SdlReader input_reader_;
    std::unique_ptr<accessibility::Backend> screen_reader_;
    std::unique_ptr<render::RenderDevice> renderer_;
    std::unique_ptr<render::LatencyReducer> latency_;
    std::uint64_t latency_frame_ = 0;
    std::unique_ptr<canvas::CanvasRenderer> canvas_;
    std::unique_ptr<platform::Loop> loop_;
    std::unique_ptr<audio::SdlOutput> audio_output_;
    std::unique_ptr<audio::SdlInput> audio_input_;
    bool draw_failed_ = false;
    bool server_ = false;
    json::Value xr_;
    bool headset_failed_ = false;
};

}
