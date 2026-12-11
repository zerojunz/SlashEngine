#include "slash/runtime/game.hpp"

#include "slash/animation/animation.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/input/input.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/npc/npc.hpp"
#include "slash/platform/crash.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/save_data.hpp"
#include "slash/runtime/icon.hpp"
#include "slash/scene3d/grains.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/server.hpp"
#include "slash/xr/openxr.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#include <array>
#include <charconv>
#include <optional>
#include <system_error>
#include <utility>

namespace slash::runtime {
namespace {

// Where exports install plugins' libraries, which games look for by name: the bundle's
// Frameworks on macOS, and the loader's own search on Android.
std::vector<std::string> plugin_library_folders() {
#if defined(__ANDROID__)
    return {""};
#elif defined(__APPLE__)
    return {platform::base_path() + "../Frameworks"};
#else
    return {};
#endif
}

} // namespace

Result<GameOptions> parse_game_args(const std::vector<std::string>& args) {
    constexpr std::array<std::string_view, 4> kOptions{"--headless", "--server", "--ticks",
                                                       "--data"};
    GameOptions options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--server") {
            options.server = true;
        } else if (arg == "--ticks" && has_value) {
            const std::string& value = args[++i];
            const char* end = value.data() + value.size();
            const auto [ptr, ec] = std::from_chars(value.data(), end, options.max_ticks);
            if (ec != std::errc() || ptr != end) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--ticks needs a whole number, got \"" + value + "\"");
            }
        } else if (arg == "--data" && has_value) {
            options.data_dir = args[++i];
        } else if (arg.starts_with("--")) {
            std::string message = "unknown option or missing value: " + arg;
            if (const std::string_view hint = closest_match(arg, kOptions); !hint.empty()) {
                message += "; did you mean \"" + std::string(hint) + "\"?";
            }
            return make_error(ErrorCode::InvalidArgument, std::move(message));
        }
    }
    if (options.headless && !options.server && options.max_ticks == 0) {
        return make_error(ErrorCode::InvalidArgument, "--headless needs --ticks, or --server");
    }
    return options;
}

Result<std::unique_ptr<Game>> Game::start(const GameOptions& options) {
    const std::string data_dir =
        options.data_dir.empty() ? platform::base_path() + "data" : options.data_dir;
    auto project = load_project(data_dir);
    if (!project) {
        return project.error();
    }
    const std::string scene_path = join_path(data_dir, project.value().main_scene);
    auto text = platform::read_file(scene_path);
    if (!text) {
        return make_error(ErrorCode::NotFound,
                          "the main scene \"" + project.value().main_scene + "\" is missing");
    }
    auto scene = json::parse(text.value());
    if (!scene) {
        return make_error(ErrorCode::InvalidArgument,
                          project.value().main_scene + ": " + scene.error().message);
    }

    platform::Config config;
    config.title = project.value().name;
    config.width = project.value().window_width;
    config.height = project.value().window_height;
    // A server has no window: it ticks in real time and draws nothing.
    const bool headless = options.headless || options.server;
    config.headless = headless;
    // The window is made for the driver the game draws with, which falls back to OpenGL where its
    // GPU backend doesn't work. Asking needs video started, so the platform calls back.
    std::string driver = project.value().rendering_driver;
    config.opengl = render::uses_opengl(driver);
    config.opengl_es = driver == "opengl_es";
    config.choose_opengl = [&driver, fallback = project.value().fallback_to_opengl] {
        driver = render::choose_driver(driver, fallback);
        return render::uses_opengl(driver);
    };
#if defined(__linux__) && !defined(__ANDROID__)
    // The project's display server first, then the other.
    config.video_drivers =
        project.value().linux_display_driver == "wayland" ? "wayland,x11" : "x11,wayland";
#endif
    // Made hidden where a screen reader's adapter attaches first, as Windows needs.
    config.hidden = !headless && accessibility::available() &&
                    project.value().accessibility_support != "disabled";
    auto platform = platform::Platform::create(config);
    if (!platform) {
        return platform.error();
    }

    auto game = std::unique_ptr<Game>(
        new Game(std::move(project).value(), std::move(platform).value(), data_dir));
    // Before the game's code and scene load, so both can ask.
    game->server_ = options.server;
    world::set_dedicated_server(game->world_, options.server);
    // Save data (slash/platform/save_data.hpp) goes in the player's folder for the game; a
    // headless run's, a test's or a playtest's in the project's, so they never touch a player's.
    // A server keeps its own in the user's folder too.
    std::string saves =
        options.headless ? std::string() : platform::user_save_folder(game->project_.name);
    if (saves.empty()) {
        saves = platform::project_save_folder(data_dir);
    }
    platform::set_save_folder(std::move(saves), game->project_.version);
    // Crash reports (slash/platform/crash.hpp) go the same way: the player's folder for the game,
    // or the project's for headless runs, for crash.analyze to read.
    std::string crashes =
        options.headless ? std::string() : platform::user_crash_folder(game->project_.name);
    if (crashes.empty()) {
        crashes = platform::project_crash_folder(data_dir);
    }
    platform::install_crash_handler({.folder = std::move(crashes),
                                     .game = game->project_.name,
                                     .game_version = game->project_.version});
    if (options.gameplay != nullptr) {
        game->gameplay_ = std::make_unique<gameplay::Host>(game->components_, options.gameplay);
    } else if (!game->project_.gameplay_sources.empty()) {
        game->gameplay_ =
            std::make_unique<gameplay::Host>(game->components_, gameplay::library_path(data_dir));
    }
    if (game->gameplay_ != nullptr) {
        const gameplay::Load load = game->gameplay_->attach(game->world_);
        if (!load.error.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the game's code did not load: " + load.error);
        }
        if (!game->gameplay_->loaded()) {
            return make_error(ErrorCode::NotFound, "the game's code is not built; build it with "
                                                   "\"slash-cli build\"");
        }
    }
    // Plugins, loaded before the main scene: their components and systems.
    if (!game->project_.plugins.empty()) {
        game->plugins_ = std::make_unique<plugin::Plugins>(game->components_);
        const plugin::LoadOptions load{.linked = options.plugins,
                                       .library_folders = plugin_library_folders()};
        const auto errors = game->plugins_->load_project(data_dir, game->project_.plugins, load);
        if (!errors.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the plugin " + errors.begin()->first +
                                  " did not load: " + errors.begin()->second);
        }
        game->plugins_->attach(game->world_);
    }
    if (auto loaded = world::load_scene(game->world_, scene.value()); !loaded) {
        return make_error(loaded.error().code,
                          game->project_.main_scene + ": " + loaded.error().message);
    }
    auto loop = platform::Loop::create(game->platform_, {.tick_hz = game->project_.tick_hz,
                                                         .max_ticks = options.max_ticks,
                                                         .real_time = options.server,
                                                         .max_fps = game->project_.max_fps});
    if (!loop) {
        return loop.error();
    }
    game->loop_ = std::make_unique<platform::Loop>(std::move(loop).value());
    // A game that enables XR draws into the headset through OpenXR: the runtime picks the GPU and
    // makes the device. One whose headset won't start goes on without it; headless runs have none.
    // Headless, it only looks for the runtime, so exports' tests show whether one is found.
    std::optional<xr::OpenXRDevice> headset;
    if (game->project_.xr.enabled && !game->platform_.headless()) {
        auto prepared = xr::prepare_openxr_device(game->world_, driver);
        if (prepared) {
            headset = std::move(prepared).value();
        } else {
            log::warn("no headset", {{"error", prepared.error().message}});
            game->xr_["headset"] = false;
            game->xr_["error"] = prepared.error().message;
        }
    } else if (game->project_.xr.enabled) {
        auto runtime = xr::openxr_runtime_extensions();
        game->xr_["runtime"] = runtime.ok();
        if (!runtime) {
            log::info("no OpenXR runtime", {{"error", runtime.error().message}});
            game->xr_["error"] = runtime.error().message;
        }
    }
    if (game->platform_.headless()) {
        game->renderer_ = render::create_null_device();
    } else if (headset) {
        auto made = render::create_device({.window = game->platform_.window(),
                                           .driver = headset->driver,
                                           .debug = false,
                                           .xr = headset->hooks});
        if (made) {
            game->renderer_ = std::move(made).value();
            if (auto started = xr::use_openxr_interface(game->world_, game->renderer_.get());
                !started) {
                log::warn("no headset", {{"error", started.error().message}});
                game->xr_["headset"] = false;
                game->xr_["error"] = started.error().message;
            } else {
                game->xr_["headset"] = true;
                game->xr_["graphics"] = headset->driver;
            }
        } else {
            log::warn("no headset: the runtime's GPU device didn't start",
                      {{"error", made.error().message}});
            xr::find_interface(game->world_, "OpenXR")->uninitialize(game->world_);
            game->xr_["headset"] = false;
            game->xr_["error"] = made.error().message;
        }
    }
    if (game->renderer_ == nullptr) {
        game->renderer_ = render::create_device_or_null(
            {.window = game->platform_.window(), .driver = driver, .debug = false});
    }
    // Big bodies of grains solve on the GPU when the device can.
    scene3d::install_grains_solver(game->world_, *game->renderer_);
    // The schema only allows known names, so the mode always parses.
    game->renderer_->set_vsync(
        render::parse_vsync_mode(game->project_.vsync_mode).value_or(render::VsyncMode::Enabled));
    // The pipelines a run recorded, made before the first frame so none stalls making them.
    if (auto warmed = warm_up_pipelines(*game->renderer_, game->project_, data_dir); !warmed) {
        log::warn("no pipeline warm-up", {{"error", warmed.error().message}});
    }
    game->canvas_ = std::make_unique<canvas::CanvasRenderer>(*game->renderer_, game->assets_);
    services::Backends backends;
    if (options.register_backends != nullptr) {
        // The SDK packages' backends, from the code an export generates for them.
        options.register_backends(backends);
    }
    const auto& endpoint = game->project_.services.analytics_endpoint;
    if (endpoint && options.analytics_post && !headless) {
        // Events, and the install's ID, wait in the game's user folder until the server takes
        // them.
        std::string store;
        if (char* folder = SDL_GetPrefPath("", game->project_.name.c_str()); folder != nullptr) {
            store = std::string(folder) + "analytics.json";
            SDL_free(folder);
        }
        backends.analytics.push_back(services::make_endpoint_analytics(
            *endpoint, {.post = options.analytics_post,
                        .store_path = std::move(store),
                        .app_name = game->project_.name,
                        .app_version = game->project_.version,
                        .platform = std::string(platform::os_name()),
                        .now_ms = nullptr,
                        .new_id = nullptr}));
    }
    if (backends.ads || !backends.analytics.empty() || backends.purchases || backends.games) {
        services::set_backends(game->world_, std::move(backends));
    }
    // Game code's HTTP requests, through the client main() gives.
    net::install_http(game->world_, options.http_sender);
    // The vendor's latency reduction, which the SDK packages' register functions added.
    if (const std::string& name = game->project_.latency_reduction; !name.empty()) {
        auto reducer = render::make_latency_reducer(name, *game->renderer_);
        if (reducer) {
            game->latency_ = std::move(reducer).value();
            Game* const self = game.get();
            game->renderer_->on_present([self](bool after) {
                self->latency_->mark(after ? render::LatencyMarker::PresentEnd
                                           : render::LatencyMarker::PresentStart,
                                     self->latency_frame_);
            });
        } else {
            log::warn("the latency reduction didn't start",
                      {{"latency_reduction", name}, {"error", reducer.error().message}});
        }
    }
    log::info("game started", {{"name", game->project_.name},
                               {"scene", game->project_.main_scene},
                               {"entities", game->world_.size()},
                               {"renderer", render::backend_name(game->renderer_->backend())}});
    return game;
}

Game::Game(Project project, platform::Platform platform, const std::string& data_dir)
    : project_(std::move(project)), data_dir_(data_dir),
      // An export ships textures as forms for its platform's GPUs: read the one this one samples.
      assets_(canvas::with_texture_forms(asset::folder_source(data_dir),
                                         [this](render::TextureFormat format) {
                                             return renderer_ != nullptr &&
                                                    renderer_->supports(format);
                                         })),
      world_(components_), platform_(std::move(platform)) {
    // Before anything uses the job system's threads: physics makes its Box2D world on them.
    if (!jobs::configure(project_.max_threads)) {
        log::warn("threading.max_threads is ignored: the job system has already started",
                  {{"max_threads", project_.max_threads}});
    }
    // The world only keeps a pointer to the registry, so filling it afterwards is fine.
    world::register_builtin_components(components_);
    world_.set_file_reader(
        [this](std::string_view path) { return assets_.read(path, world::kPrefabType); });
    canvas::install(world_, assets_);
    const auto& [r, g, b, a] = project_.clear_color;
    canvas::set_settings(world_, {.clear_color = {.r = r, .g = g, .b = b, .a = a},
                                  .texture_filter = project_.texture_filter == "nearest"
                                                        ? render::Filter::Nearest
                                                        : render::Filter::Linear,
                                  .tick_seconds = 1.0 / project_.tick_hz,
                                  .scaling = project_.scaling,
                                  .rendering_method = project_.rendering_method,
                                  .shadows = project_.shadows,
                                  .depth_of_field = project_.depth_of_field,
                                  .ssao = project_.ssao,
                                  .ssr = project_.ssr,
                                  .volumetric_fog = project_.volumetric_fog,
                                  .subsurface = project_.subsurface,
                                  .mesh_blend = project_.mesh_blend,
                                  .reflection_atlas = project_.reflection_atlas,
                                  .voxel_gi_high_quality = project_.voxel_gi_high_quality,
                                  .sdfgi = project_.sdfgi,
                                  .use_taa = project_.use_taa,
                                  .decal_filter = project_.decal_filter,
                                  .mesh_lod_threshold = project_.mesh_lod_threshold,
                                  .cluster_streaming = project_.cluster_streaming,
                                  .occlusion_culling = project_.occlusion_culling,
                                  .ray_tracing = project_.ray_tracing,
                                  .frame_generation = project_.frame_generation,
                                  .frame_generator = project_.frame_generator,
                                  .generated_frames = project_.generated_frames,
                                  .ggx_samples = project_.ggx_samples,
                                  .probe_update_speed = project_.probe_update_speed});
    ui::set_settings(
        world_,
        {.viewport = {static_cast<float>(project_.window_width),
                      static_cast<float>(project_.window_height)},
         .theme = project_.gui_theme,
         .allow_system_fallback = project_.allow_system_fallback,
         .tooltip_delay_sec = project_.tooltip_delay_sec,
         .tooltip_position_offset = project_.tooltip_position_offset,
         .drag_threshold = project_.drag_threshold,
         .text_edit_idle_detect_sec = project_.text_edit_idle_detect_sec,
         .text_edit_undo_stack_max_size = project_.text_edit_undo_stack_max_size,
         .incremental_search_max_interval_msec = project_.incremental_search_max_interval_msec,
         .button_shortcut_feedback_highlight_time =
             project_.button_shortcut_feedback_highlight_time,
         .accessibility_support = project_.accessibility_support});
    animation::install(world_, assets_);
    physics2d::install(world_, project_.physics_2d);
    physics3d::install(world_, project_.physics_3d);
    navigation::install(world_, assets_, project_.navigation);
    npc::install(world_, assets_, project_.npc);
    input::install(world_, project_.input, project_.input_devices);
    audio::install(world_, assets_, project_.audio);
    // With no backends until an SDK package's glue code gives some.
    services::install(world_, project_.services);
    // Offline until the game's code puts its multiplayer on the network.
    net::install(world_);
    // The XR server; OpenXR starts with the render device (create).
    xr::install(world_, project_.xr);
    // In the player's language, unless the project tests another.
    l10n::install(world_, assets_, project_.internationalization, l10n::preferred_locale());
    platform_.set_event_handler([this](const SDL_Event& event) { handle_event(event); });
    if (!platform_.headless()) {
        // Each tick's sound goes to the speakers; with no output device the game stays silent.
        auto output =
            audio::SdlOutput::open(project_.audio.mix_rate, project_.audio.output_latency);
        if (output) {
            audio_output_ = std::move(output).value();
            audio::set_sink(world_, audio_output_->sink(), audio_output_->speaker_mode());
        } else {
            log::warn("no sound", {{"error", output.error().message}});
        }
        if (project_.audio.enable_input) {
            // The microphone opens when a microphone player turns input on.
            audio_input_ = std::make_unique<audio::SdlInput>();
            audio::set_input_device(world_, audio_input_.get());
        }
        // Screen readers read and work the controls, unless the project's ui.accessibility_support
        // turns that off.
        if (project_.accessibility_support != "disabled") {
            screen_reader_ = accessibility::Backend::attach(platform_.window(), project_.name);
        }
        platform_.show_window();
        // LineEdits cut, copy and paste with the system's clipboard.
        ui::set_clipboard_backend(
            world_,
            {.get = [this] { return platform_.clipboard_text(); },
             .set = [this](const std::string& text) { platform_.set_clipboard_text(text); }});
#ifndef __APPLE__
        // The window shows the game's icon. A Mac shows the app bundle's, which the export made.
        const render::Image icon = window_icon(
            project_.icon, [this](std::string_view path) { return assets_.read(path, "icon"); });
        platform_.set_icon(icon.width, icon.height, icon.pixels);
#endif
    }
}

Game::~Game() {
    // The grains solver reads the device, which goes before the world.
    world::set_grains_solver(world_, {});
    // Before SDL quits, as backends written in Java or Objective-C still call through it.
    services::stop(world_);
    audio::set_sink(world_, nullptr);
    audio::set_input_device(world_, nullptr);
    platform::uninstall_crash_handler();
}

bool Game::frame() {
    // A vendor's latency reduction waits before the frame, then times its parts.
    ++latency_frame_;
    const auto mark = [this](render::LatencyMarker marker) {
        if (latency_ != nullptr) {
            latency_->mark(marker, latency_frame_);
        }
    };
    if (latency_ != nullptr) {
        latency_->sleep(latency_frame_);
    }
    mark(render::LatencyMarker::SimulationStart);
    // The loop reads the frame's events first.
    mark(render::LatencyMarker::InputSample);
    if (gameplay_ != nullptr) {
        (void)gameplay_->poll();
    }
    const std::uint64_t ticks = loop_->stats().ticks;
    const bool running = loop_->frame([this](std::uint64_t /*tick*/, double tick_seconds) {
        canvas_->before_tick(world_);
        // Controls are laid out in the window drawn, so clicks land on what is shown.
        if (const platform::WindowSize window = platform_.window_size(); window.width > 0) {
            ui::set_viewport(world_,
                             {static_cast<float>(window.width), static_cast<float>(window.height)});
        }
        world_.step(tick_seconds);
        // Rumbles the tick started or stopped.
        input_reader_.update(world_);
        // The input method and on-screen keyboard follow the TextField being edited.
        if (!platform_.headless()) {
            input_reader_.set_text_input(platform_.window(), ui::text_input(world_));
        }
        // What screen readers asked, and the controls as they now are.
        if (screen_reader_ != nullptr) {
            screen_reader_->update(world_);
        }
    });
    mark(render::LatencyMarker::SimulationEnd);
    // The frame that runs the last tick is drawn too; a server draws nothing.
    if (!server_ && (running || loop_->stats().ticks != ticks)) {
        mark(render::LatencyMarker::RenderSubmitStart);
        draw();
        mark(render::LatencyMarker::RenderSubmitEnd);
    }
    return running;
}

void Game::draw() {
    const auto& [r, g, b, a] = project_.clear_color;
    const platform::WindowSize window = platform_.window_size();
    canvas::CanvasOptions options;
    options.clear = {.r = r, .g = g, .b = b, .a = a};
    // World pixels are the window's screen coordinates, on high-density displays too.
    options.width = static_cast<float>(window.width);
    options.height = static_cast<float>(window.height);
    // The render scale scales the window's pixels.
    options.pixel_width = static_cast<std::uint32_t>(window.pixel_width);
    options.pixel_height = static_cast<std::uint32_t>(window.pixel_height);
    // Headless frames run one tick each, so there is nothing between ticks to draw.
    options.interpolation =
        project_.interpolation && !platform_.headless() ? loop_->interpolation() : 1.0;
    options.texture_filter =
        project_.texture_filter == "nearest" ? render::Filter::Nearest : render::Filter::Linear;
    options.time =
        canvas::material_time(world_.tick(), 1.0 / loop_->tick_hz(), options.interpolation);
    draw_headset(options);
#ifndef __EMSCRIPTEN__
    // A frame generated between the last two shows first, half a frame before the drawn one,
    // where V-Sync doesn't pace them. The browser shows one frame a callback, so the web has none.
    options.generate = !platform_.headless();
    options.between_frames = [this](std::uint32_t frames) {
        const render::VsyncMode vsync = renderer_->vsync();
        if (vsync == render::VsyncMode::Disabled || vsync == render::VsyncMode::Mailbox) {
            loop_->wait_frame_part(frames);
        }
    };
#endif
    auto drawn = canvas_->draw(world_, options);
    // One warning, not one per frame.
    if (!drawn && !draw_failed_) {
        draw_failed_ = true;
        log::warn("drawing a frame failed", {{"error", drawn.error().message}});
    }
}

// Each of the headset's views: into the view's target from the eye's place, then handed to the
// runtime. The window still shows the current camera.
void Game::draw_headset(const canvas::CanvasOptions& window) {
    auto frame = xr::begin_openxr_frame(world_);
    if (!frame) {
        warn_headset(frame.error().message);
        return;
    }
    if (frame.value().render) {
        const std::vector<xr::View> views = xr::views(world_);
        const Vec2i size = xr::primary_interface(world_)->render_target_size();
        for (std::size_t i = 0; i < frame.value().targets.size() && i < views.size(); ++i) {
            const xr::View& view = views[i];
            canvas::CanvasOptions eye = window;
            eye.target = frame.value().targets[i];
            eye.width = static_cast<float>(size.x);
            eye.height = static_cast<float>(size.y);
            eye.pixel_width = static_cast<std::uint32_t>(size.x);
            eye.pixel_height = static_cast<std::uint32_t>(size.y);
            eye.view3d = scene3d::eye_view(world_, view.transform, view.fov.left, view.fov.right,
                                           view.fov.down, view.fov.up);
            if (auto drawn = canvas_->draw(world_, eye); !drawn) {
                warn_headset(drawn.error().message);
            }
        }
    }
    if (auto ended = xr::end_openxr_frame(world_); !ended) {
        warn_headset(ended.error().message);
    }
}

void Game::warn_headset(const std::string& message) {
    // One warning, not one per frame.
    if (!headset_failed_) {
        headset_failed_ = true;
        log::warn("drawing into the headset failed", {{"error", message}});
    }
}

void Game::handle_event(const SDL_Event& event) {
    // A phone may stop the game once it is in the background, so analytics events go now.
    if (event.type == SDL_EVENT_WILL_ENTER_BACKGROUND || event.type == SDL_EVENT_TERMINATING) {
        services::flush_analytics(world_);
    }
    input_reader_.read(event, world_);
    if (screen_reader_ != nullptr) {
        screen_reader_->handle_event(event);
    }
}

void Game::request_quit() noexcept {
    loop_->request_quit();
}

json::Value Game::summary() const {
    json::Value summary;
    summary["name"] = project_.name;
    summary["scene"] = project_.main_scene;
    summary["entities"] = world_.size();
    summary["ticks"] = loop_->stats().ticks;
    summary["quit_requested"] = loop_->stats().quit_requested;
    summary["headless"] = platform_.headless();
    if (server_) {
        summary["server"] = true;
    }
    summary["renderer"] = render::backend_name(renderer_->backend());
    if (!project_.latency_reduction.empty()) {
        summary["latency_reduction"] = latency_ != nullptr;
    }
    summary["sprites"] = canvas_->sprites_drawn();
    json::Value backends = services::backends_json(world_);
    if (backends.find("ads")->as_string() != "none" ||
        !backends.find("analytics")->as_array().empty() ||
        backends.find("purchases")->as_string() != "none" ||
        backends.find("games")->as_string() != "none") {
        summary["services"] = std::move(backends);
    }
    if (!xr_.is_null()) {
        summary["xr"] = xr_;
    }
    if (plugins_ != nullptr) {
        summary["plugins"] = plugins_->status();
    }
    return summary;
}

} // namespace slash::runtime
