#include "slash/command/session.hpp"

#include "slash/ai/transport.hpp"
#include "slash/ai/world.hpp"
#include "slash/animation/animation.hpp"
#include "slash/audio/audio.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/net.hpp"
#include "slash/command/work.hpp"
#include "slash/core/assert.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/core/profile.hpp"
#include "slash/core/text.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/merge.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/shared.hpp"
#include "slash/input/input.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/npc/npc.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/save_data.hpp"
#include "slash/plugin/plugins.hpp"
#include "slash/scene3d/blend.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/services/services.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/aliases.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/xr/xr.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <ranges>
#include <utility>

namespace slash::command {
namespace {

bool passed_checkpoint(std::string_view name, const Reply& reply) {
    if (name == "scene.save") {
        return true;
    }
    if (name != "test.run" || !reply.value.is_object()) {
        return false;
    }
    const json::Value* failed = reply.value.find("failed");
    return failed != nullptr && failed->is_array() && failed->as_array().empty();
}

constexpr std::size_t kMaxLogLines = 1000;

bool same_world(const Session::SavedWorld& a, const Session::SavedWorld& b) {
    return a.scene == b.scene &&
           std::ranges::equal(a.links, b.links, [](const auto& left, const auto& right) {
               return left.first == right.first && left.second.path == right.second.path;
           });
}

json::Value read_project(const std::string& project_root) {
    auto text = platform::read_file_in(project_root, "project.json");
    if (!text) {
        return {};
    }
    auto project = json::parse(text.value());
    if (!project || !project.value().is_object()) {
        return {};
    }
    world::upgrade_settings(project.value());
    return std::move(project).value();
}

std::string project_version(const json::Value& project) {
    const json::Value* version = project.is_object() ? project.find("version") : nullptr;
    return version != nullptr && version->is_string() ? version->as_string() : "0.1.0";
}

physics2d::Settings physics_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("physics_2d") : nullptr;
    if (settings == nullptr || !json::validate(*settings, physics2d::settings_schema()).empty()) {
        return {};
    }
    return physics2d::parse_settings(*settings);
}

physics3d::Settings physics_3d_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("physics_3d") : nullptr;
    if (settings == nullptr || !json::validate(*settings, physics3d::settings_schema()).empty()) {
        return {};
    }
    return physics3d::parse_settings(*settings);
}

navigation::Settings navigation_settings(const json::Value& project) {
    navigation::Settings out;
    if (!project.is_object()) {
        return out;
    }
    for (const navigation::Map map : {navigation::Map::TwoD, navigation::Map::ThreeD}) {
        const json::Value* settings =
            project.find(map == navigation::Map::TwoD ? "navigation_2d" : "navigation_3d");
        if (settings == nullptr ||
            !json::validate(*settings, navigation::settings_schema(map)).empty()) {
            continue;
        }
        (map == navigation::Map::TwoD ? out.map_2d : out.map_3d) =
            navigation::parse_settings(map, *settings);
    }
    return out;
}

npc::Settings npc_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("npc") : nullptr;
    if (settings == nullptr || !json::validate(*settings, npc::settings_schema()).empty()) {
        return {};
    }
    return npc::parse_settings(*settings);
}

int max_threads(const json::Value& project) {
    const json::Value* threading = project.is_object() ? project.find("threading") : nullptr;
    if (threading == nullptr || !json::validate(*threading, jobs::settings_schema()).empty()) {
        return -1;
    }
    return jobs::parse_max_threads(*threading);
}

input::Map input_map(const json::Value& project) {
    const json::Value* map = project.is_object() ? project.find("input") : nullptr;
    if (map == nullptr) {
        return input::Map::with_defaults();
    }
    auto parsed = input::parse_map(*map);
    return parsed ? std::move(parsed).value() : input::Map::with_defaults();
}

input::Settings input_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("pointer") : nullptr;
    if (settings == nullptr || !json::validate(*settings, input::settings_schema()).empty()) {
        return {};
    }
    return input::parse_settings(*settings);
}

constexpr double kAudioHistorySeconds = 10.0;

audio::Settings audio_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("audio") : nullptr;
    audio::Settings out;
    if (settings != nullptr && audio::validate_settings(*settings, "").empty()) {
        out = audio::parse_settings(*settings);
    }
    out.history_seconds = kAudioHistorySeconds;
    return out;
}

services::Settings services_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("services") : nullptr;
    if (settings == nullptr || !services::validate_settings(*settings, "").empty()) {
        return {};
    }
    return services::parse_settings(*settings);
}

l10n::Settings l10n_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("localization") : nullptr;
    if (settings == nullptr || !l10n::validate_settings(*settings, "").empty()) {
        return {};
    }
    return l10n::parse_settings(*settings);
}

xr::Settings xr_settings(const json::Value& project) {
    const json::Value* settings = project.is_object() ? project.find("xr") : nullptr;
    if (settings == nullptr || !xr::validate_settings(*settings, "").empty()) {
        return {};
    }
    return xr::parse_settings(*settings);
}

ui::Settings ui_settings(const json::Value& project) {
    ui::Settings settings;
    const json::Value* window = project.is_object() ? project.find("window") : nullptr;
    const json::Value* width =
        window != nullptr && window->is_object() ? window->find("width") : nullptr;
    const json::Value* height =
        window != nullptr && window->is_object() ? window->find("height") : nullptr;
    if (width != nullptr && height != nullptr && width->is_number() && height->is_number() &&
        width->as_double() > 0.0 && height->as_double() > 0.0) {
        settings.viewport = {static_cast<float>(width->as_double()),
                             static_cast<float>(height->as_double())};
    }
    if (const json::Value* gui = project.is_object() ? project.find("ui") : nullptr;
        gui != nullptr) {
        ui::read_settings(*gui, settings);
    }
    return settings;
}

canvas::Settings canvas_settings(const json::Value& project) {
    canvas::Settings settings;
    if (!project.is_object()) {
        return settings;
    }
    const json::Value* rendering = project.find("rendering");
    if (rendering != nullptr && rendering->is_object()) {
        const json::Value* clear = rendering->find("clear_color");
        if (clear != nullptr && clear->is_array() && clear->as_array().size() == 4 &&
            std::ranges::all_of(clear->as_array(),
                                [](const json::Value& each) { return each.is_number(); })) {
            const json::Array& rgba = clear->as_array();
            settings.clear_color = {.r = static_cast<float>(rgba[0].as_double()),
                                    .g = static_cast<float>(rgba[1].as_double()),
                                    .b = static_cast<float>(rgba[2].as_double()),
                                    .a = static_cast<float>(rgba[3].as_double())};
        }
        const json::Value* filter = rendering->find("texture_filter");
        if (filter != nullptr && filter->is_string() && filter->as_string() == "nearest") {
            settings.texture_filter = render::Filter::Nearest;
        }
        if (const json::Value* max_anisotropy = rendering->find("max_anisotropy");
            max_anisotropy != nullptr && max_anisotropy->is_int()) {
            settings.max_anisotropy = std::clamp(static_cast<int>(max_anisotropy->as_int()), 1, 16);
        }
        if (const json::Value* scaling = rendering->find("scaling"); scaling != nullptr) {
            settings.scaling = render::scaling_from_json(*scaling);
        }
        if (const json::Value* method = rendering->find("renderer");
            method != nullptr && method->is_string()) {
            settings.rendering_method = render::parse_render_method(method->as_string())
                                            .value_or(render::RenderMethod::ForwardPlus);
        }
        settings.shadows = render::shadow_settings_from_json(*rendering);
        if (const json::Value* dof = rendering->find("depth_of_field"); dof != nullptr) {
            settings.depth_of_field = render::depth_of_field_settings_from_json(*dof);
        }
        if (const json::Value* ssao = rendering->find("ssao"); ssao != nullptr) {
            settings.ssao = render::ssao_settings_from_json(*ssao);
        }
        if (const json::Value* ssr = rendering->find("ssr"); ssr != nullptr) {
            settings.ssr = render::ssr_settings_from_json(*ssr);
        }
        if (const json::Value* fog = rendering->find("volumetric_fog"); fog != nullptr) {
            settings.volumetric_fog = render::volumetric_fog_settings_from_json(*fog);
        }
        if (const json::Value* subsurface = rendering->find("subsurface"); subsurface != nullptr) {
            settings.subsurface = render::subsurface_settings_from_json(*subsurface);
        }
        if (const json::Value* mesh_blend = rendering->find("mesh_blend"); mesh_blend != nullptr) {
            settings.mesh_blend = render::mesh_blend_settings_from_json(*mesh_blend);
        }
        if (const json::Value* reflections = rendering->find("reflections");
            reflections != nullptr) {
            settings.reflection_atlas = render::reflection_atlas_settings_from_json(*reflections);
        }
        settings.voxel_gi_high_quality = render::voxel_gi_high_quality(*rendering);
        settings.sdfgi = render::sdfgi_settings_from_json(*rendering);
        settings.use_taa = render::use_taa(*rendering);
        settings.frame_generation = render::frame_generation(*rendering);
        settings.frame_generator = render::frame_generator(*rendering);
        settings.generated_frames = render::generated_frames(*rendering);
        settings.decal_filter = render::decal_filter(*rendering);
        settings.mesh_lod_threshold = render::mesh_lod_threshold(*rendering);
        settings.cluster_streaming = scene3d::cluster_streaming_settings(*rendering);
        settings.ggx_samples = render::sky_ggx_samples(*rendering);
        settings.probe_update_speed = scene3d::lightmapping_settings(*rendering).probe_update_speed;
        settings.occlusion_culling = render::occlusion_culling(*rendering);
        settings.ray_tracing = render::ray_tracing(*rendering);
    }
    const json::Value* tick_hz = project.find("tick_hz");
    if (tick_hz != nullptr && tick_hz->is_number() && tick_hz->as_double() > 0.0) {
        settings.tick_seconds = 1.0 / tick_hz->as_double();
    }
    return settings;
}

}

Session::Session(const world::ComponentRegistry& component_registry,
                 const Registry& command_registry, SessionOptions session_options)
    : commands_(&command_registry), options_(std::move(session_options)),
      assets_(scene3d::with_blender(
          asset::FileSource{
              .read = [this](std::string_view path) -> Result<std::string> {
                  if (auto file = resolve_path(path); !file) {
                      return file.error();
                  }
                  if (staging_) {
                      if (const auto it = staged_.find(path); it != staged_.end()) {
                          if (it->second.remove) {
                              return make_error(ErrorCode::NotFound,
                                                "the project has no file " + slash::quoted(path));
                          }
                          if (it->second.text || !it->second.append.empty()) {
                              const std::optional<std::string>& base =
                                  it->second.text ? it->second.text : it->second.seen;
                              return base.value_or(std::string()) + it->second.append;
                          }
                      }
                  }
                  if (auto given = options_.files.find(path); given != options_.files.end()) {
                      return given->second;
                  }
                  return platform::read_file_in(options_.project_root, path);
              },
              .stamp = [this](std::string_view path) -> std::optional<platform::FileStamp> {
                  if (staging_) {
                      if (const auto it = staged_.find(path); it != staged_.end()) {
                          if (it->second.remove) {
                              return std::nullopt;
                          }
                          if (it->second.text || !it->second.append.empty()) {
                              const std::optional<std::string>& base =
                                  it->second.text ? it->second.text : it->second.seen;
                              return platform::FileStamp{.modified = 0,
                                                         .size =
                                                             (base.value_or(std::string()).size() +
                                                              it->second.append.size())};
                          }
                      }
                  }
                  if (auto given = options_.files.find(path); given != options_.files.end()) {
                      return platform::FileStamp{.modified = 0, .size = given->second.size()};
                  }
                  auto file = resolve_path(path);
                  return file ? platform::file_stamp(file.value()) : std::nullopt;
              },
          },
          {.project_root = options_.project_root,
           .run_blender = std::ranges::find(options_.capabilities, Capability::Build) !=
                          options_.capabilities.end(),
           .why_not = "this session runs Blender only with the build capability (--allow build)",
           .blender = {},
           .timeout_seconds = 600})),
      world_(component_registry) {
    world_.set_event_listener([this](const world::Event& event) { on_world_event(event); });
    world_.set_file_reader(
        [this](std::string_view path) { return assets_.read(path, world::kPrefabType); });
    if (auto file = resolve_path("project.json")) {
        project_stamp_ = platform::file_stamp(file.value());
    }
    const json::Value project = read_project(options_.project_root);
    if (options_.write_files) {
        platform::set_save_folder(platform::project_save_folder(options_.project_root),
                                  project_version(project));
    }
    jobs::configure(max_threads(project));
    canvas::install(world_, assets_);
    canvas::set_settings(world_, canvas_settings(project));
    ui::set_settings(world_, ui_settings(project));
    animation::install(world_, assets_);
    physics2d::install(world_, physics_settings(project));
    physics3d::install(world_, physics_3d_settings(project));
    navigation::install(world_, assets_, navigation_settings(project));
    npc::install(world_, assets_, npc_settings(project));
    input::install(world_, input_map(project), input_settings(project));
    audio::install(world_, assets_, audio_settings(project));
    services::install(world_, services_settings(project));
    services::use_test_backend(world_);
    net::install(world_);
    net::HttpSender network;
    if (allowed(Capability::Network)) {
        network = [](net::HttpRequest request, std::function<void(net::HttpReply)> done) {
            ai::HttpRequest sent;
            sent.url = std::move(request.url);
            sent.method = std::move(request.method);
            sent.headers = std::move(request.headers);
            sent.body = std::move(request.body);
            sent.content_type = std::move(request.content_type);
            sent.timeout_seconds = request.timeout_seconds;
            ai::post_in_background(ai::http_transport(), std::move(sent),
                                   [done = std::move(done)](Result<ai::HttpResponse> reply) {
                                       net::HttpReply out;
                                       if (reply) {
                                           out.status = reply.value().status;
                                           out.headers = std::move(reply.value().headers);
                                           out.body = std::move(reply.value().body);
                                       } else {
                                           out.error = reply.error().message;
                                       }
                                       done(std::move(out));
                                   });
        };
    }
    install_session_http(world_, std::move(network));
    xr::install(world_, xr_settings(project));
    xr::use_test_interface(world_);
    l10n::install(world_, assets_, l10n_settings(project));
    ai::OpenOptions open;
    open.project_root = options_.project_root;
    open.write_replays = options_.write_files;
    if (!allowed(Capability::Network)) {
        open.transport = ai::refusing_transport(
            "this session may not call models: it lacks the network capability");
    }
    ai::install(world_, {.open = std::move(open), .wait = true});
    if (options_.capture_logs) {
        log::set_sink([this](log::Level /*level*/, std::string_view line) {
            std::fwrite(line.data(), 1, line.size(), stderr);
            std::fputc('\n', stderr);
            std::fflush(stderr);
            const std::scoped_lock lock(logs_mutex_);
            logs_.emplace_back(line);
            if (logs_.size() > kMaxLogLines) {
                logs_.pop_front();
            }
        });
    }
    if (options_.gameplay != nullptr) {
        (void)options_.gameplay->attach(world_);
    }
    if (options_.plugins != nullptr) {
        options_.plugins->attach(world_);
    }
    if (options_.history != nullptr) {
        options_.history->set_allow_network(allowed(Capability::Network));
        if (options_.history->options().settings.mode == history::Settings::Mode::Shared &&
            !options_.history->paused()) {
            if (auto scanned = options_.history->scan_outside(); !scanned) {
                log::warn("the project history could not look for edits made outside the engine",
                          {{"detail", scanned.error().message}});
            }
            if (options_.history->has_remote()) {
                if (auto applied = options_.history->maybe_apply_shared(
                        true, true, allowed(Capability::Network));
                    !applied) {
                    log::warn("the project history could not apply shared entries",
                              {{"detail", applied.error().message}});
                }
            } else {
                sync_shared_history(true);
            }
        }
        unsaved_world_from_ = options_.history->last_number();
    }
    publish_open_scene();
}

void Session::publish_open_scene() const {
    if (options_.history == nullptr) {
        return;
    }
    const std::string client =
        client_ == kEditorClient && !own_client_.empty() ? own_client_ : history_client();
    if (auto published = options_.history->set_open_scene(scene_path_, client, unsaved_);
        !published) {
        log::warn("the session could not publish the scene it has open",
                  {{"detail", published.error().message}});
    }
}

void Session::set_scene_path(std::string path) {
    scene_path_ = std::move(path);
    unsaved_ = false;
    saved_in_call_ = world::save_scene(world_);
    if (depth_ == 0) {
        publish_open_scene();
    }
}

void Session::set_saved_world(json::Value scene) {
    unsaved_ = world::save_scene(world_) != scene;
    saved_in_call_ = std::move(scene);
}

Session::~Session() {
    if (options_.history != nullptr) {
        options_.history->close_change();
    }
    if (options_.plugins != nullptr) {
        options_.plugins->detach(world_);
    }
    if (options_.gameplay != nullptr) {
        options_.gameplay->detach(world_);
    }
    world_.set_event_listener(nullptr);
    if (options_.capture_logs) {
        log::reset_sink();
    }
}

Reply Session::call(std::string_view name, const json::Value& params) {
    SLASH_PROFILE_ZONE_NAMED(name);
    if (forward_) {
        if (std::optional<Reply> sent = forward_(name, params); sent) {
            return std::move(*sent);
        }
    }
    const bool outermost = depth_ == 0;
    const bool journal = outermost && options_.journal != nullptr && !watching_;
    const auto started = std::chrono::steady_clock::now();
    if (journal) {
        journaling_ = true;
        journal_changes_ = {};
        journal_files_.clear();
    }
    const std::uint64_t tick = world_.tick();
    Reply reply = call_command(name, params);
    if (outermost) {
        publish_open_scene();
    }
    if (outermost && !watching_ && client_ != kEditorClient && !steering_.notes.empty()) {
        json::Value& target = reply.ok ? reply.value : reply.data;
        if (target.is_null()) {
            target = json::Object{};
        }
        if (target.is_object()) {
            target["notes"] = std::move(steering_.notes);
            steering_.notes = {};
        }
    }
    const bool own_line = reply.ok && (name == "work.plan" || name == "work.checkpoint");
    if (journal && own_line) {
        journaling_ = false;
        journal_changes_ = {};
        journal_files_.clear();
    } else if (journal) {
        journaling_ = false;
        const Command* command = commands_->find(name);
        const json::Value* dry_run = params.is_object() ? params.find("dry_run") : nullptr;
        const json::Value empty = json::Object{};
        const bool read = journal_files_.empty() &&
                          (command == nullptr || command->effect == Effect::Read ||
                           (dry_run != nullptr && dry_run->is_bool() && dry_run->as_bool()));
        options_.journal->record({
            .command = name,
            .params = params.is_null() ? empty : params,
            .reply = reply,
            .read = read,
            .changes = std::move(journal_changes_),
            .files = std::move(journal_files_),
            .milliseconds = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - started)
                                .count(),
            .client = client_,
        });
        journal_changes_ = {};
        journal_files_.clear();
        if (reply.ok && options_.journal->keeps_checkpoints() && options_.history != nullptr &&
            !options_.history->paused() && passed_checkpoint(name, reply)) {
            if (auto taken = work::take_checkpoint(*this, name, ""); !taken) {
                log::warn("no checkpoint was taken",
                          {{"command", std::string(name)}, {"detail", taken.error().message}});
            }
        }
    }
    if (outermost && reply.ok && call_listener_) {
        const json::Value* dry_run = params.is_object() ? params.find("dry_run") : nullptr;
        if (dry_run == nullptr || !dry_run->is_bool() || !dry_run->as_bool()) {
            const CallListener listener = call_listener_;
            listener(name, params.is_null() ? json::Value(json::Object{}) : params, tick);
        }
    }
    return reply;
}

Reply Session::call_command(std::string_view name, const json::Value& params) {
    const bool outermost_call = depth_ == 0;
    if (outermost_call) {
        history_extra_ = json::Object{};
        history_resolution_.reset();
    }
    const Command* command = commands_->find(name);
    if (command == nullptr) {
        std::vector<std::string_view> names;
        for (const Command& candidate : commands_->commands()) {
            names.emplace_back(candidate.name);
        }
        std::string message = "unknown command \"" + std::string(name) + "\"";
        if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
            message += "; did you mean \"" + std::string(hint) + "\"?";
        }
        return Reply::failure(code::kMethodNotFound, std::move(message));
    }

    const bool reads_only = command->effect == Effect::Read &&
                            std::ranges::all_of(command->capabilities, [](Capability capability) {
                                return capability == Capability::Read;
                            });
    if (watching_ && depth_ == 0 && !reads_only) {
        return Reply::failure(code::kPermissionDenied,
                              "\"" + command->name +
                                  "\" is not open to watchers, who may run only commands that "
                                  "read and need nothing but the read capability");
    }
    if (!watching_ && depth_ == 0 && !reads_only && client_ != kEditorClient &&
        steering_.paused.is_object()) {
        const json::Value* why = steering_.paused.find("why");
        json::Value data;
        data["paused"] = steering_.paused;
        return Reply::failure(
            code::kPaused,
            "a person watching paused this session's edits: \"" +
                (why != nullptr && why->is_string() ? why->as_string() : std::string()) +
                "\"; reads still work, and edits will once they resume",
            std::move(data));
    }

    for (const Capability capability : command->capabilities) {
        if (capability == Capability::Network && command->checks_network_capability) {
            continue;
        }
        if (!allowed(capability)) {
            json::Value data;
            data["capability"] = to_string(capability);
            return Reply::failure(code::kPermissionDenied,
                                  "\"" + command->name + "\" needs the \"" +
                                      std::string(to_string(capability)) +
                                      "\" capability, which this session does not grant",
                                  std::move(data));
        }
    }

    const json::Value empty = json::Object{};
    json::Value upgraded;
    const json::Value* given = params.is_null() ? &empty : &params;
    if (world::params_have_old_names(params)) {
        upgraded = params;
        world::upgrade_params(upgraded);
        given = &upgraded;
    }
    if (std::ranges::any_of(world::param_value_aliases(), [&](const world::ParamValueAlias& alias) {
            return alias.command == command->name;
        })) {
        if (json::Value values = *given; world::upgrade_param_values(command->name, values)) {
            upgraded = std::move(values);
            given = &upgraded;
        }
    }
    if (std::ranges::any_of(world::param_name_aliases(), [&](const world::ParamNameAlias& alias) {
            return alias.command == command->name;
        })) {
        if (json::Value names = *given; world::upgrade_param_names(command->name, names)) {
            upgraded = std::move(names);
            given = &upgraded;
        }
    }
    const json::Value& args = *given;
    if (const auto errors = json::validate(args, command->params); !errors.empty()) {
        return Reply::invalid_params(errors);
    }

    if (depth_ == 0) {
        loose_writes_.clear();
        const bool is_history_sync = name == "history.sync";
        scan_outside_edits(name.starts_with("history.") && !is_history_sync, is_history_sync);
        poll_assets();
        world_.forget_prefabs();
        if (command->effect != Effect::Read) {
            ++revision_;
        }
    }

    const bool snapshots = changes_world(command->effect);

    bool dry_run = false;
    json::Value without_dry_run;
    const json::Value* command_args = &args;
    if (const json::Value* flag = snapshots ? args.find("dry_run") : nullptr; flag != nullptr) {
        dry_run = flag->as_bool();
        without_dry_run = args;
        without_dry_run.as_object().erase("dry_run");
        command_args = &without_dry_run;
    }
    if (dry_run && depth_ > 0) {
        json::Value data;
        data["path"] = "/dry_run";
        return Reply::failure(code::kInvalidParams,
                              "/dry_run: set dry_run on the batch, not on the commands in it",
                              std::move(data));
    }
    if (depth_ > 0 || !snapshots) {
        Reply reply = run(*command, *command_args);
        if (outermost_call && reply.ok && !watching_ && options_.history != nullptr &&
            !loose_writes_.empty()) {
            record_loose_writes(command->name, args, false);
        }
        if (outermost_call && reply.ok && !watching_ && options_.history != nullptr &&
            (name == "scene.save" || name == "work.checkpoint" || name == "work.plan")) {
            options_.history->close_change();
        }
        return reply;
    }

    Snapshot before{command->name,
                    save(),
                    std::nullopt,
                    {},
                    true,
                    {},
                    {},
                    WorldPlace{scene_path_, unsaved_},
                    false,
                    unsaved_world_from_};
    const input::Snapshot input_before = input::save(world_);
    const ui::Snapshot ui_before = ui::save(world_);
    const audio::Snapshot audio_before = audio::save(world_);
    const services::Snapshot services_before = services::save(world_);
    const xr::Snapshot xr_before = xr::save(world_);
    const ai::Snapshot ai_before = ai::save(world_);
    const navigation::Snapshot navigation_before = navigation::save(world_);
    const std::string path_before = scene_path_;
    const bool unsaved_before = unsaved_;
    const world::World::Counters counters_before = world_.counters();
    world::World::EventQueues events_before = world_.event_queues();
    edited_ = false;
    replaced_ = false;
    history_returned_ = false;
    saved_in_call_.reset();
    opened_.reset();
    pending_events_.clear();
    buffering_events_ = true;
    dry_running_ = dry_run;
    undo_calls_.clear();
    undo_files_.clear();
    written_files_.clear();
    begin_files();
    const std::vector<world::TreeProblem> tree_before = world::check_tree(world_);
    Reply reply = run(*command, *command_args);
    if (reply.ok && (edited_ || replaced_)) {
        reply = keeps_tree(tree_before, std::move(reply));
    }
    dry_running_ = false;
    buffering_events_ = false;
    if (reply.ok && !dry_run) {
        if (auto committed = commit_files(); !committed) {
            reply = Reply::failure(committed.error());
        }
    }
    discard_files();
    std::vector<UndoCall> calls = std::move(undo_calls_);
    undo_calls_.clear();
    std::vector<UndoFile> files = std::move(undo_files_);
    undo_files_.clear();
    if (!reply.ok || dry_run) {
        pending_events_.clear();
        json::Value changes;
        if (reply.ok) {
            const SavedWorld after = save();
            changes = world::diff_scenes(components(), before.saved.scene, after.scene,
                                         before.saved.links, after.links);
        }
        restore(before.saved);
        input::restore(world_, input_before);
        ui::restore(world_, ui_before);
        audio::restore(world_, audio_before);
        services::restore(world_, services_before);
        xr::restore(world_, xr_before);
        ai::restore(world_, ai_before);
        navigation::restore(world_, navigation_before);
        scene_path_ = path_before;
        unsaved_ = unsaved_before;
        world_.set_counters(counters_before);
        world_.set_event_queues(std::move(events_before));
        if (!reply.ok) {
            if (outermost_call) {
                history_resolution_.reset();
            }
            return reply;
        }
        if (outermost_call) {
            history_resolution_.reset();
        }
        json::Value result;
        result["dry_run"] = true;
        result["result"] = std::move(reply.value);
        result["changes"] = std::move(changes);
        return Reply::success(std::move(result));
    }
    for (const world::Event& event : pending_events_) {
        if (!replaced_ || !event.kind.starts_with("entity.")) {
            publish(event);
        }
    }
    pending_events_.clear();
    bool world_changed = true;
    std::optional<SavedWorld> after;
    if (!calls.empty() || !files.empty() || history_resolution_.has_value()) {
        after = save();
        world_changed = !same_world(before.saved, *after);
    }
    const OpenedWorld* const opened = opened_.has_value() && !replaced_ ? &*opened_ : nullptr;
    if (opened != nullptr) {
        world_changed = true;
    }
    const bool outer_history =
        outermost_call && options_.history != nullptr && !watching_ && !options_.history->paused();
    json::Value touched;
    if ((edited_ || replaced_) && world_changed &&
        (wants("command") || journaling_ || (edited_ && outer_history))) {
        if (!after) {
            after = save();
        }
        touched = world::diff_scenes(components(), before.saved.scene, after->scene,
                                     before.saved.links, after->links);
        publish_changes(command->name, before.saved, *after, &touched);
    }
    const auto take_file_edits = [&] {
        std::vector<history::FileEdit> file_edits;
        for (const std::vector<UndoFile>* source : {&files, &written_files_, &loose_writes_}) {
            for (const UndoFile& file : *source) {
                if (file.before == file.after) {
                    continue;
                }
                const bool already =
                    std::ranges::any_of(file_edits, [&](const history::FileEdit& edit) {
                        return edit.path == file.path;
                    });
                if (!already) {
                    file_edits.push_back({file.path, file.before, file.after});
                }
            }
        }
        loose_writes_.clear();
        return file_edits;
    };
    if (history_returned_) {
        history_returned_ = false;
    } else if (replaced_) {
        clear_history();
        if (outer_history && unsaved_before) {
            const std::string client = history_client();
            if (auto dropped = options_.history->dropped(path_before, before.saved.scene, client);
                !dropped) {
                log::warn("the project history could not record a dropped world",
                          {{"detail", dropped.error().message}});
            }
        }
        if (outer_history) {
            if (std::vector<history::FileEdit> file_edits = take_file_edits();
                !file_edits.empty()) {
                history::EntryInput input;
                input.client = history_client();
                input.command = std::string(command->name);
                input.params = work::short_params(args);
                input.files = std::move(file_edits);
                input.extra = history_extra_;
                if (auto recorded = options_.history->record(input); !recorded) {
                    log::warn("the project history could not record a command's files",
                              {{"command", std::string(command->name)},
                               {"detail", recorded.error().message}});
                }
            }
        }
        if (options_.history != nullptr) {
            unsaved_world_from_ = options_.history->last_number();
        }
        if (saved_in_call_) {
            unsaved_ = world::save_scene(world_) != *saved_in_call_;
        }
    } else if (edited_) {
        const bool switched = opened != nullptr && opened->scene != path_before;
        bool next_unsaved =
            saved_in_call_ ? (after ? after->scene : world::save_scene(world_)) != *saved_in_call_
                           : (unsaved_ || world_changed);
        if (opened != nullptr) {
            next_unsaved = opened->unsaved;
        }
        std::string history_id;
        if (outer_history) {
            std::vector<history::FileEdit> file_edits = take_file_edits();
            const bool file_is_world =
                opened != nullptr && !opened->unsaved &&
                std::ranges::any_of(file_edits, [&](const history::FileEdit& edit) {
                    return edit.path == scene_path_;
                });
            if (opened != nullptr && unsaved_before && (switched || file_is_world)) {
                if (auto dropped = options_.history->dropped(path_before, before.saved.scene,
                                                             history_client());
                    !dropped) {
                    log::warn("the project history could not record a dropped world",
                              {{"detail", dropped.error().message}});
                }
            }
            if (switched) {
                unsaved_world_from_ = options_.history->last_number();
            }
            history::WorldChange change;
            if (world_changed && after) {
                change = switched ? history::diff_worlds(opened->base, after->scene, json::Value())
                                  : history::diff_worlds(before.saved.scene, after->scene, touched);
                change.scene = scene_path_;
            }
            if (!change.empty() || !file_edits.empty() || history_resolution_.has_value()) {
                history::EntryInput input;
                input.client = history_client();
                input.command = std::string(command->name);
                input.params = work::short_params(args);
                input.world = std::move(change);
                input.files = std::move(file_edits);
                input.extra = history_extra_;
                input.draft = next_unsaved;
                std::optional<HistoryResolution> resolution = std::move(history_resolution_);
                history_resolution_.reset();
                bool had_resolution = false;
                decltype(HistoryResolution::on_recorded) on_recorded;
                if (resolution.has_value()) {
                    had_resolution = true;
                    HistoryResolution active = std::move(*resolution);
                    resolution.reset();
                    for (HistoryResolution::FileRecord& forced : active.force_files) {
                        const bool already =
                            std::ranges::any_of(input.files, [&](const history::FileEdit& edit) {
                                return edit.path == forced.path;
                            });
                        if (!already) {
                            input.files.push_back({std::move(forced.path), std::move(forced.before),
                                                   std::move(forced.after)});
                        }
                    }
                    input.resolves = std::move(active.resolves);
                    input.seen_override = std::move(active.seen_override);
                    on_recorded = std::move(active.on_recorded);
                    input.draft = false;
                }
                if (auto recorded = options_.history->record(input); !recorded) {
                    log::warn("the project history could not record a command",
                              {{"command", std::string(command->name)},
                               {"detail", recorded.error().message}});
                } else {
                    history_id = std::move(recorded).value();
                    if (had_resolution) {
                        options_.history->invalidate_seen_cache();
                        if (reply.value.is_object() && reply.value.find("entry") != nullptr) {
                            reply.value["entry"] = history_id;
                        }
                        if (!history_id.empty() && on_recorded) {
                            const auto& meta = options_.history->last_recorded();
                            const std::int64_t n =
                                meta.has_value() ? meta->n : options_.history->last_number();
                            const std::string time = meta.has_value() ? meta->time : std::string{};
                            const std::map<std::string, std::int64_t> view =
                                meta.has_value() ? meta->view
                                                 : std::map<std::string, std::int64_t>{};
                            if (auto done = on_recorded(history_id, n, time, view); !done) {
                                log::warn("the project history could not finish a resolution",
                                          {{"detail", done.error().message}});
                            }
                            options_.history->invalidate_shared_state_cache();
                        }
                    }
                }
            }
        }
        before.calls = std::move(calls);
        before.files = std::move(files);
        before.restores_world = world_changed;
        before.opened = opened != nullptr;
        if (!world_changed) {
            before.saved = {};
            before.delta.reset();
        } else if (opened == nullptr && before.calls.empty()) {
            if (!after) {
                after = save();
            }
            before.delta = world::compute_world_delta(
                components(), before.saved.scene, before.saved.links, after->scene, after->links);
            before.saved = {};
        }
        before.history_id = std::move(history_id);
        remember(undo_, std::move(before));
        ++recorded_steps_;
        redo_.clear();
        unsaved_ = next_unsaved;
    } else if (outer_history && !loose_writes_.empty()) {
        record_loose_writes(command->name, args, false);
    }
    return reply;
}

void Session::record_loose_writes(std::string_view command, const json::Value& args, bool draft) {
    if (options_.history == nullptr || watching_ || options_.history->paused()) {
        loose_writes_.clear();
        return;
    }
    history::EntryInput input;
    for (const UndoFile& file : loose_writes_) {
        if (file.before != file.after) {
            input.files.push_back({file.path, file.before, file.after});
        }
    }
    loose_writes_.clear();
    if (input.files.empty()) {
        return;
    }
    input.client = history_client();
    input.command = std::string(command);
    input.params = work::short_params(args);
    input.draft = draft;
    if (auto recorded = options_.history->record(input); !recorded) {
        log::warn("the project history could not record a command's files",
                  {{"command", std::string(command)}, {"detail", recorded.error().message}});
    }
}

void Session::scan_outside_edits(bool force_shared_sync, bool skip_shared_sync) {
    if (options_.history == nullptr || watching_ || depth_ > 0) {
        return;
    }
    if (auto scanned = options_.history->maybe_scan(); !scanned) {
        log::warn("the project history could not look for edits made outside the engine",
                  {{"detail", scanned.error().message}});
    }
    if (!skip_shared_sync) {
        sync_shared_history(false, force_shared_sync);
    }
}

void Session::sync_shared_history(bool blocking_lock, bool force) {
    if (depth_ > 0 || options_.history == nullptr || watching_ || options_.history->paused() ||
        options_.history->options().settings.mode != history::Settings::Mode::Shared) {
        return;
    }
    auto applied =
        blocking_lock
            ? options_.history->apply_shared(true)
            : options_.history->maybe_apply_shared(false, force, allowed(Capability::Network));
    if (!applied) {
        log::warn("the project history could not apply shared entries",
                  {{"detail", applied.error().message}});
        return;
    }
    apply_shared_report(applied.value());
}

Result<std::int64_t> Session::apply_shared_history(bool blocking_lock) {
    if (options_.history == nullptr || watching_ || options_.history->paused() ||
        options_.history->options().settings.mode != history::Settings::Mode::Shared) {
        return std::int64_t{0};
    }
    auto applied = options_.history->apply_shared(blocking_lock);
    if (!applied) {
        return applied.error();
    }
    apply_shared_report(applied.value());
    return applied.value().applied_entries;
}

void Session::apply_shared_report(const history::ApplyReport& report) {
    if (scene_path_.empty() || report.scenes_changed.empty()) {
        return;
    }
    bool found = false;
    history::AppliedSceneEdit folded;
    for (const history::AppliedSceneEdit& edit : report.scenes_changed) {
        if (edit.path != scene_path_) {
            continue;
        }
        if (!found) {
            folded = edit;
            found = true;
        } else {
            folded.after_bytes = edit.after_bytes;
            folded.deleted = edit.deleted;
            folded.entry_id = edit.entry_id;
            folded.entry_writer = edit.entry_writer;
            folded.entry_n = edit.entry_n;
            folded.entry_client = edit.entry_client;
            folded.entry_machine = edit.entry_machine;
            folded.entry_view = edit.entry_view;
        }
    }
    if (!found) {
        return;
    }
    const auto load_scene_bytes = [this](std::string_view bytes) -> std::optional<SavedWorld> {
        auto parsed = json::parse(bytes);
        if (!parsed) {
            log::warn("the shared scene edit is not valid JSON",
                      {{"scene", scene_path_}, {"detail", parsed.error().message}});
            return std::nullopt;
        }
        world::World scratch(components());
        scratch.set_file_reader(
            [this](std::string_view path) { return assets_.read(path, world::kPrefabType); });
        auto loaded = world::load_scene(scratch, parsed.value());
        if (!loaded) {
            log::warn("the shared scene edit could not be loaded",
                      {{"scene", scene_path_}, {"detail", loaded.error().message}});
            return std::nullopt;
        }
        return SavedWorld{world::save_scene(scratch), scratch.prefab_links()};
    };

    if (!unsaved_) {
        if (!folded.deleted) {
            if (auto reloaded = load_scene_bytes(folded.after_bytes)) {
                restore(*reloaded);
                unsaved_ = false;
            } else {
                unsaved_ = true;
                publish_open_scene();
            }
        } else {
            unsaved_ = true;
            publish_open_scene();
        }
        return;
    }

    const std::string local_bytes =
        json::write(world::save_scene(world_), json::Style::Pretty) + "\n";
    const std::optional<std::string> base_opt =
        folded.existed_before ? std::optional<std::string>(folded.before_bytes) : std::nullopt;
    const std::optional<std::string> theirs_opt =
        folded.deleted ? std::nullopt : std::optional<std::string>(folded.after_bytes);
    history::MergeResult merged =
        history::merge_files(scene_path_, base_opt, local_bytes, theirs_opt);
    if (merged.bytes.has_value() && *merged.bytes != local_bytes) {
        if (auto reloaded = load_scene_bytes(*merged.bytes)) {
            restore(*reloaded);
        }
    }
    if (folded.deleted) {
        unsaved_ = true;
    } else {
        const json::Value current_doc = world::save_scene(world_);
        std::optional<json::Value> disk_doc;
        if (auto after_json = json::parse(folded.after_bytes)) {
            world::World disk_scratch(components());
            disk_scratch.set_file_reader(
                [this](std::string_view path) { return assets_.read(path, world::kPrefabType); });
            if (world::load_scene(disk_scratch, after_json.value()).ok()) {
                disk_doc = world::save_scene(disk_scratch);
            } else {
                disk_doc = std::move(after_json).value();
            }
        }
        unsaved_ = !disk_doc.has_value() || current_doc != *disk_doc;
    }
    if (!merged.conflicts.empty()) {
        history::OpenSceneConflictInput input;
        input.scene_path = scene_path_;
        input.edit = std::move(folded);
        input.local_bytes = local_bytes;
        input.conflicts = std::move(merged.conflicts);
        if (const auto& recorded = options_.history->last_recorded(); recorded.has_value()) {
            input.mine_entry = recorded->id;
            input.mine_writer = options_.history->writer().key();
            input.mine_n = recorded->n;
            input.mine_view = recorded->view;
        }
        input.mine_client = history_client();
        input.mine_machine = options_.history->machine_name();
        if (auto recorded_conflicts =
                history::record_open_scene_conflicts(options_.history->options().project_root,
                                                     options_.history->options().settings, input);
            !recorded_conflicts) {
            log::warn("the project history could not record an open scene conflict",
                      {{"scene", scene_path_}, {"detail", recorded_conflicts.error().message}});
        } else if (!recorded_conflicts.value().empty()) {
            options_.history->invalidate_shared_state_cache();
        }
    }
}

Reply Session::keeps_tree(const std::vector<world::TreeProblem>& before, Reply reply) const {
    for (const world::TreeProblem& problem : world::check_tree(world_)) {
        if (std::ranges::none_of(before, [&](const world::TreeProblem& old) {
                return old.path == problem.path && old.message == problem.message;
            })) {
            json::Value data;
            data["path"] = problem.path;
            return Reply::failure(code::kInvalidArgument, problem.path + ": " + problem.message,
                                  std::move(data));
        }
    }
    return reply;
}

Reply Session::run(const Command& command, const json::Value& params) {
    ++depth_;
    const bool outer_unchanged = unchanged_;
    unchanged_ = false;
    Reply reply = command.handler(*this, params);
    const bool unchanged = unchanged_;
    unchanged_ = outer_unchanged;
    --depth_;
    if (reply.ok) {
        edited_ = edited_ || (command.effect == Effect::Edit && !unchanged);
        replaced_ = replaced_ || command.effect == Effect::Replace;
    }
    return reply;
}

bool Session::allowed(Capability capability) const {
    return std::ranges::find(options_.capabilities, capability) != options_.capabilities.end();
}

Result<std::string> Session::resolve_path(std::string_view relative) const {
    const auto invalid = [&](std::string_view why) {
        return make_error(ErrorCode::PermissionDenied,
                          "path \"" + std::string(relative) + "\" " + std::string(why));
    };
    if (relative.empty()) {
        return make_error(ErrorCode::InvalidArgument, "path is empty");
    }
    if (relative.front() == '/' || relative.front() == '\\') {
        return invalid("is absolute; use a path relative to the project folder");
    }
    if (relative.find(':') != std::string_view::npos) {
        return invalid("contains ':'; use a path relative to the project folder");
    }
    if (!platform::reserved_device_name(relative).empty()) {
        return platform::reserved_device_error(relative);
    }
    std::string path(relative);
    std::ranges::replace(path, '\\', '/');
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        if (std::string_view(path).substr(start, end - start) == "..") {
            return invalid("leaves the project folder");
        }
        start = end + 1;
    }
    if (options_.project_root.empty() || options_.project_root == ".") {
        return path;
    }
    std::string root = options_.project_root;
    if (root.back() != '/' && root.back() != '\\') {
        root += '/';
    }
    return root + path;
}

Result<void> Session::write_file(const std::string& full, std::string_view contents) const {
    if (!options_.write_files) {
        return make_error(ErrorCode::PermissionDenied,
                          "tests don't write files, so the project stays as it was");
    }
    if (const std::size_t slash = full.find_last_of('/');
        slash != std::string::npos && slash > 0 && !platform::exists(full.substr(0, slash))) {
        if (auto made = platform::create_directories(full.substr(0, slash)); !made) {
            return made.error();
        }
    }
    std::optional<UndoFile> loose;
    if (options_.history != nullptr && !watching_ && !options_.history->paused() && depth_ > 0 &&
        !committing_) {
        std::string relative =
            options_.project_root.empty() || options_.project_root == "."
                ? full
                : std::filesystem::path(full)
                      .lexically_relative(std::filesystem::path(options_.project_root))
                      .generic_string();
        if (!relative.empty() && !relative.starts_with("..")) {
            std::optional<std::string> before;
            bool known = true;
            if (platform::exists(full)) {
                if (auto text = platform::read_file(full)) {
                    before = std::move(text).value();
                } else {
                    known = false;
                }
            }
            if (known) {
                loose = UndoFile{std::move(relative), std::move(before), std::string(contents)};
            }
        }
    }
    std::string path;
    if (journaling_) {
        path = std::filesystem::path(full)
                   .lexically_relative(std::filesystem::path(options_.project_root))
                   .generic_string();
        if (path.empty() || path.starts_with("..")) {
            path = full;
        }
    }
    if (auto written = platform::write_file(full, contents); !written) {
        return written;
    }
    if (loose) {
        const auto again = std::ranges::find(loose_writes_, loose->path, &UndoFile::path);
        if (again != loose_writes_.end()) {
            again->after = std::move(loose->after);
        } else {
            loose_writes_.push_back(std::move(*loose));
        }
    }
    if (journaling_ && std::ranges::find(journal_files_, path) == journal_files_.end()) {
        journal_files_.push_back(std::move(path));
    }
    return {};
}

Reply Session::undo() {
    if (undo_.empty()) {
        return Reply::failure(code::kInvalidArgument, "nothing to undo");
    }
    ++history_changes_;
    written_files_.clear();
    const bool record_history =
        options_.history != nullptr && !watching_ && depth_ <= 1 && !options_.history->paused();
    json::Value leaving_file;
    json::Value entering_file;
    if (record_history && undo_.back().restores_world && undo_.back().opened) {
        leaving_file = scene_file_base(scene_path_);
        entering_file = scene_file_base(undo_.back().place.scene);
    }
    if (Reply replayed = replay(undo_.back(), true); !replayed.ok) {
        return replayed;
    }
    Snapshot target = std::move(undo_.back());
    undo_.pop_back();
    const bool uses_delta = target.restores_world && target.delta.has_value();
    const bool publish =
        target.restores_world &&
        (wants("command") || (options_.journal != nullptr && !watching_ && journaling_));
    Snapshot current{
        target.label,          target.restores_world && !uses_delta ? save() : SavedWorld{},
        std::nullopt,          std::move(target.calls),
        target.restores_world, std::move(target.files),
        target.history_id,     WorldPlace{scene_path_, unsaved_},
        target.opened,         unsaved_world_from_};
    json::Value touched;
    history::WorldChange change;
    if (uses_delta) {
        std::optional<SavedWorld> before_undo;
        if (publish || record_history) {
            before_undo = save();
        }
        restore_delta(*target.delta, true);
        if (publish || record_history) {
            const SavedWorld after_undo = save();
            touched = world::diff_scenes(components(), before_undo->scene, after_undo.scene,
                                         before_undo->links, after_undo.links);
            if (record_history) {
                change = history::diff_worlds(before_undo->scene, after_undo.scene, touched);
                change.scene = scene_path_;
            }
            if (publish) {
                publish_changes("undo", *before_undo, after_undo, &touched);
            }
        }
        unsaved_ = true;
        current.delta = std::move(target.delta);
    } else {
        if (target.restores_world && (publish || record_history)) {
            touched = world::diff_scenes(components(), current.saved.scene, target.saved.scene,
                                         current.saved.links, target.saved.links);
        }
        if (record_history && target.restores_world) {
            if (target.opened && target.place.scene != scene_path_) {
                enter_scene(target.place, current.saved.scene, target.world_from, leaving_file);
                change = history::diff_worlds(entering_file, target.saved.scene, json::Value());
                change.scene = target.place.scene;
            } else {
                change = history::diff_worlds(current.saved.scene, target.saved.scene, touched);
                change.scene = scene_path_;
            }
        }
        if (target.restores_world) {
            restore(target.saved);
            if (publish) {
                publish_changes("undo", current.saved, target.saved, &touched);
            }
            if (target.opened) {
                scene_path_ = target.place.scene;
                unsaved_ = target.place.unsaved;
                if (depth_ == 0) {
                    publish_open_scene();
                }
            } else {
                unsaved_ = true;
            }
        }
    }
    remember(redo_, std::move(current));
    if (record_history) {
        std::vector<history::FileEdit> edits;
        for (const UndoFile& file : written_files_) {
            if (file.before != file.after) {
                edits.push_back({file.path, file.before, file.after});
            }
        }
        history::EntryInput input;
        input.client = history_client();
        input.command = "undo";
        input.world = std::move(change);
        input.files = std::move(edits);
        input.draft = unsaved_;
        json::Value extra = json::Object{};
        if (!target.history_id.empty()) {
            extra["reverts"] = json::Array{target.history_id};
        }
        input.extra = std::move(extra);
        if (auto recorded = options_.history->record(input); !recorded) {
            log::warn("the project history could not record an undo",
                      {{"detail", recorded.error().message}});
        }
    }
    json::Value result;
    result["undone"] = target.label;
    result["can_undo"] = undo_.size();
    result["can_redo"] = redo_.size();
    return Reply::success(std::move(result));
}

Reply Session::redo() {
    if (redo_.empty()) {
        return Reply::failure(code::kInvalidArgument, "nothing to redo");
    }
    ++history_changes_;
    written_files_.clear();
    const bool record_history =
        options_.history != nullptr && !watching_ && depth_ <= 1 && !options_.history->paused();
    json::Value leaving_file;
    json::Value entering_file;
    if (record_history && redo_.back().restores_world && redo_.back().opened) {
        leaving_file = scene_file_base(scene_path_);
        entering_file = scene_file_base(redo_.back().place.scene);
    }
    if (Reply replayed = replay(redo_.back(), false); !replayed.ok) {
        return replayed;
    }
    Snapshot target = std::move(redo_.back());
    redo_.pop_back();
    const bool uses_delta = target.restores_world && target.delta.has_value();
    const bool publish =
        target.restores_world &&
        (wants("command") || (options_.journal != nullptr && !watching_ && journaling_));
    Snapshot current{
        target.label,          target.restores_world && !uses_delta ? save() : SavedWorld{},
        std::nullopt,          std::move(target.calls),
        target.restores_world, std::move(target.files),
        target.history_id,     WorldPlace{scene_path_, unsaved_},
        target.opened,         unsaved_world_from_};
    json::Value touched;
    history::WorldChange change;
    if (uses_delta) {
        std::optional<SavedWorld> before_redo;
        if (publish || record_history) {
            before_redo = save();
        }
        restore_delta(*target.delta, false);
        if (publish || record_history) {
            const SavedWorld after_redo = save();
            touched = world::diff_scenes(components(), before_redo->scene, after_redo.scene,
                                         before_redo->links, after_redo.links);
            if (record_history) {
                change = history::diff_worlds(before_redo->scene, after_redo.scene, touched);
                change.scene = scene_path_;
            }
            if (publish) {
                publish_changes("redo", *before_redo, after_redo, &touched);
            }
        }
        unsaved_ = true;
        current.delta = std::move(target.delta);
    } else {
        if (target.restores_world && (publish || record_history)) {
            touched = world::diff_scenes(components(), current.saved.scene, target.saved.scene,
                                         current.saved.links, target.saved.links);
        }
        if (record_history && target.restores_world) {
            if (target.opened && target.place.scene != scene_path_) {
                enter_scene(target.place, current.saved.scene, target.world_from, leaving_file);
                change = history::diff_worlds(entering_file, target.saved.scene, json::Value());
                change.scene = target.place.scene;
            } else {
                change = history::diff_worlds(current.saved.scene, target.saved.scene, touched);
                change.scene = scene_path_;
            }
        }
        if (target.restores_world) {
            restore(target.saved);
            if (publish) {
                publish_changes("redo", current.saved, target.saved, &touched);
            }
            if (target.opened) {
                scene_path_ = target.place.scene;
                unsaved_ = target.place.unsaved;
                if (depth_ == 0) {
                    publish_open_scene();
                }
            } else {
                unsaved_ = true;
            }
        }
    }
    remember(undo_, std::move(current));
    if (record_history) {
        std::vector<history::FileEdit> edits;
        for (const UndoFile& file : written_files_) {
            if (file.before != file.after) {
                edits.push_back({file.path, file.before, file.after});
            }
        }
        history::EntryInput input;
        input.client = history_client();
        input.command = "redo";
        input.world = std::move(change);
        input.files = std::move(edits);
        input.draft = unsaved_;
        json::Value extra = json::Object{};
        if (!target.history_id.empty()) {
            extra["reapplies"] = json::Array{target.history_id};
        }
        input.extra = std::move(extra);
        if (auto recorded = options_.history->record(input); !recorded) {
            log::warn("the project history could not record a redo",
                      {{"detail", recorded.error().message}});
        }
    }
    json::Value result;
    result["redone"] = target.label;
    result["can_undo"] = undo_.size();
    result["can_redo"] = redo_.size();
    return Reply::success(std::move(result));
}

void Session::merge_undo(std::size_t steps, std::string label) {
    steps = std::min(steps, undo_.size());
    if (steps == 0) {
        return;
    }
    const bool record_history = options_.history != nullptr && !watching_;
    if (record_history) {
        (void)options_.history->label_client(label, history_client());
    }
    Snapshot merged{.label = std::move(label),
                    .saved = {},
                    .delta = std::nullopt,
                    .calls = {},
                    .restores_world = false,
                    .files = {},
                    .history_id = {},
                    .place = {},
                    .opened = false,
                    .world_from = 0};
    const auto first = undo_.end() - static_cast<std::ptrdiff_t>(steps);
    merged.place = first->place;
    merged.world_from = first->world_from;
    bool has_full_snapshot = false;
    for (auto step = first; step != undo_.end(); ++step) {
        if (step->restores_world && !step->delta.has_value()) {
            has_full_snapshot = true;
        }
        merged.opened = merged.opened || step->opened;
    }
    if (!has_full_snapshot) {
        for (auto step = first; step != undo_.end(); ++step) {
            if (step->restores_world && step->delta.has_value()) {
                if (!merged.delta.has_value()) {
                    merged.delta = std::move(step->delta);
                } else {
                    merged.delta = world::compose_world_deltas(*merged.delta, *step->delta);
                }
                merged.restores_world = true;
            }
            if (merged.history_id.empty()) {
                merged.history_id = step->history_id;
            }
            std::ranges::move(step->calls, std::back_inserter(merged.calls));
            std::ranges::move(step->files, std::back_inserter(merged.files));
        }
    } else {
        std::optional<world::WorldDelta> leading_delta;
        for (auto step = first; step != undo_.end(); ++step) {
            if (step->restores_world && !merged.restores_world) {
                if (step->delta.has_value()) {
                    leading_delta = leading_delta.has_value()
                                        ? world::compose_world_deltas(*leading_delta, *step->delta)
                                        : std::move(step->delta);
                } else {
                    merged.saved = std::move(step->saved);
                    if (leading_delta.has_value()) {
                        world::World scratch(components());
                        scratch.set_file_reader([this](std::string_view path) {
                            return assets_.read(path, world::kPrefabType);
                        });
                        if (auto restored = world::restore_scene(scratch, merged.saved.scene,
                                                                 merged.saved.links);
                            !restored) {
                            log::warn("merge_undo could not restore base snapshot before leading "
                                      "delta",
                                      {{"detail", restored.error().message}});
                        } else if (auto rewound =
                                       world::apply_world_delta(scratch, *leading_delta, true);
                                   !rewound) {
                            log::warn("merge_undo could not rewind leading delta",
                                      {{"detail", rewound.error().message}});
                        } else {
                            merged.saved = {world::save_scene(scratch), scratch.prefab_links()};
                        }
                    }
                    merged.restores_world = true;
                }
            }
            if (merged.history_id.empty()) {
                merged.history_id = step->history_id;
            }
            std::ranges::move(step->calls, std::back_inserter(merged.calls));
            std::ranges::move(step->files, std::back_inserter(merged.files));
        }
    }
    undo_.erase(first, undo_.end());
    undo_.push_back(std::move(merged));
    if (record_history) {
        options_.history->close_change();
    }
}

std::size_t Session::undo_delta_steps() const noexcept {
    std::size_t count = 0;
    for (const Snapshot& snapshot : undo_) {
        if (snapshot.restores_world && snapshot.delta.has_value()) {
            ++count;
        }
    }
    return count;
}

std::size_t Session::undo_full_snapshot_steps() const noexcept {
    std::size_t count = 0;
    for (const Snapshot& snapshot : undo_) {
        if (snapshot.restores_world && !snapshot.delta.has_value()) {
            ++count;
        }
    }
    return count;
}

std::size_t Session::undo_touched_entities(std::size_t index) const noexcept {
    if (index >= undo_.size()) {
        return 0;
    }
    const std::optional<world::WorldDelta>& delta = undo_[index].delta;
    if (!delta.has_value()) {
        return 0;
    }
    return delta->entities.size();
}

std::vector<std::string> Session::undo_labels() const {
    std::vector<std::string> labels;
    labels.reserve(undo_.size());
    for (const Snapshot& snapshot : undo_) {
        labels.push_back(snapshot.label);
    }
    return labels;
}

std::vector<std::string> Session::redo_labels() const {
    std::vector<std::string> labels;
    labels.reserve(redo_.size());
    for (const Snapshot& snapshot : std::views::reverse(redo_)) {
        labels.push_back(snapshot.label);
    }
    return labels;
}

Result<std::optional<std::string>> Session::read_disk(std::string_view path) const {
    auto file = resolve_path(path);
    if (!file) {
        return file.error();
    }
    if (auto given = options_.files.find(path); given != options_.files.end()) {
        return std::optional<std::string>(given->second);
    }
    if (!platform::exists(file.value())) {
        return std::optional<std::string>();
    }
    auto text = platform::read_file(file.value());
    if (!text) {
        return text.error();
    }
    return std::optional<std::string>(std::move(text).value());
}

Result<std::optional<std::string>> Session::read_project_file(std::string_view path) {
    if (!staging_) {
        return read_disk(path);
    }
    auto file = staged(path);
    if (!file) {
        return file.error();
    }
    const StagedFile& staged_file = *file.value();
    if (staged_file.remove) {
        return std::optional<std::string>();
    }
    const std::optional<std::string>& text = staged_file.text ? staged_file.text : staged_file.seen;
    if (!text && staged_file.append.empty()) {
        return std::optional<std::string>();
    }
    return std::optional<std::string>(text.value_or(std::string()) + staged_file.append);
}

Result<void> Session::stage_file(std::string_view path, std::string text) {
    auto file = staged(path);
    if (!file) {
        return file.error();
    }
    file.value()->text = std::move(text);
    file.value()->remove = false;
    assets_.mark_changed(path);
    return {};
}

Result<void> Session::stage_remove(std::string_view path) {
    auto file = staged(path);
    if (!file) {
        return file.error();
    }
    file.value()->text.reset();
    file.value()->append.clear();
    file.value()->remove = true;
    assets_.mark_changed(path);
    return {};
}

std::map<std::string, std::string, std::less<>> Session::staged_texts() const {
    std::map<std::string, std::string, std::less<>> texts;
    if (!staging_) {
        return texts;
    }
    for (const auto& [path, file] : staged_) {
        if (file.remove || !file.text) {
            continue;
        }
        texts.emplace(path, *file.text + file.append);
    }
    return texts;
}

Result<void> Session::stage_append(std::string_view path, std::string_view text) {
    auto file = staged(path);
    if (!file) {
        return file.error();
    }
    file.value()->append += text;
    assets_.mark_changed(path);
    return {};
}

void Session::set_history_extra(json::Value extra) {
    if (options_.history == nullptr || replaying_ || !extra.is_object()) {
        return;
    }
    if (!history_extra_.is_object()) {
        history_extra_ = json::Object{};
    }
    for (auto& [key, value] : extra.as_object()) {
        json::Value* held = history_extra_.find(key);
        if (held == nullptr || !held->is_array() || !value.is_array()) {
            history_extra_[key] = std::move(value);
            continue;
        }
        for (json::Value& item : value.as_array()) {
            if (std::find(held->as_array().begin(), held->as_array().end(), item) ==
                held->as_array().end()) {
                held->as_array().push_back(std::move(item));
            }
        }
    }
}

void Session::set_history_resolution(HistoryResolution resolution) {
    if (options_.history == nullptr || replaying_) {
        return;
    }
    history_resolution_ = std::move(resolution);
}

void Session::add_undo_call(std::string command, json::Value undo_params, json::Value redo_params) {
    if (!replaying_) {
        undo_calls_.push_back({std::move(command), std::move(undo_params), std::move(redo_params)});
    }
}

void Session::add_undo_file(std::string path, std::optional<std::string> before,
                            std::optional<std::string> after) {
    if (!replaying_) {
        undo_files_.push_back({std::move(path), std::move(before), std::move(after)});
    }
}

void Session::record_file_step(std::string label, std::string path,
                               std::optional<std::string> before, std::string after) {
    if (replaying_ || before == after) {
        return;
    }
    if (depth_ > 0) {
        edited_ = true;
        add_undo_file(std::move(path), std::move(before), std::move(after));
        return;
    }
    Snapshot step{.label = std::move(label),
                  .saved = {},
                  .delta = std::nullopt,
                  .calls = {},
                  .restores_world = false,
                  .files = {{std::move(path), std::move(before), std::move(after)}},
                  .history_id = {},
                  .place = WorldPlace{scene_path_, unsaved_},
                  .opened = false,
                  .world_from = unsaved_world_from_};
    remember(undo_, std::move(step));
    ++recorded_steps_;
    redo_.clear();
}

void Session::begin_files() {
    staged_.clear();
    staging_ = true;
}

void Session::discard_files() {
    for (const auto& [path, file] : staged_) {
        if (file.text || !file.append.empty() || file.remove) {
            assets_.mark_changed(path);
        }
    }
    staged_.clear();
    staging_ = false;
}

Result<Session::StagedFile*> Session::staged(std::string_view path) {
    if (!staging_) {
        return make_error(ErrorCode::InvalidArgument,
                          "only commands that change the world can write project files");
    }
    auto it = staged_.find(path);
    if (it == staged_.end()) {
        auto seen = read_disk(path);
        if (!seen) {
            return seen.error();
        }
        it = staged_.emplace(std::string(path), StagedFile{std::move(seen).value(), {}, {}}).first;
    }
    return &it->second;
}

Result<void> Session::commit_files() {
    struct Committing {
        bool& flag;
        explicit Committing(bool& value) : flag(value) { flag = true; }
        ~Committing() { flag = false; }
        Committing(const Committing&) = delete;
        Committing& operator=(const Committing&) = delete;
    } const committing(committing_);
    for (const auto& [path, file] : staged_) {
        if (!file.text && !file.remove) {
            continue;
        }
        auto now = read_disk(path);
        if (!now) {
            return now.error();
        }
        if (now.value() != file.seen) {
            return make_error(ErrorCode::Conflict,
                              slash::quoted(path) +
                                  " changed on disk while the command ran; nothing was written, "
                                  "so read it again and retry");
        }
    }
    for (const auto& [path, file] : staged_) {
        if (!file.text && file.append.empty() && (!file.remove || !file.seen)) {
            continue;
        }
        auto resolved = resolve_path(path);
        if (!resolved) {
            return resolved.error();
        }
        assets_.mark_changed(path);
        std::optional<std::string> before = file.seen;
        std::optional<std::string> after;
        if (file.remove) {
            if (auto removed = platform::remove_file(resolved.value()); !removed) {
                return removed.error();
            }
            if (journaling_ && std::ranges::find(journal_files_, path) == journal_files_.end()) {
                journal_files_.push_back(path);
            }
        } else {
            std::string text;
            if (file.text) {
                text = *file.text;
            } else {
                auto now = read_disk(path);
                if (!now) {
                    return now.error();
                }
                before = std::move(now).value();
                text = before.value_or(std::string());
            }
            text += file.append;
            if (auto written = write_file(resolved.value(), text); !written) {
                return written.error();
            }
            after = std::move(text);
        }
        if (before != after) {
            written_files_.push_back({path, std::move(before), std::move(after)});
        }
    }
    return {};
}

Reply Session::replay(const Snapshot& step, bool undo) {
    if (step.calls.empty() && step.files.empty()) {
        return Reply::success({});
    }
    begin_files();
    replaying_ = true;
    Reply reply = Reply::success({});
    const auto run_call = [&](const UndoCall& call) {
        const Command* command = commands_->find(call.command);
        SLASH_ASSERT(command != nullptr, "undo calls name registered commands");
        reply = run(*command, undo ? call.undo : call.redo);
        return reply.ok;
    };
    const auto put_back = [&](const UndoFile& file) {
        const std::optional<std::string>& expected = undo ? file.after : file.before;
        const std::optional<std::string>& wanted = undo ? file.before : file.after;
        auto now = read_project_file(file.path);
        if (!now) {
            reply = Reply::failure(now.error());
            return false;
        }
        if (now.value() != expected) {
            reply = Reply::failure(code::kConflict, slash::quoted(file.path) +
                                                        " changed since; nothing was changed");
            return false;
        }
        auto staged = wanted ? stage_file(file.path, *wanted) : stage_remove(file.path);
        if (!staged) {
            reply = Reply::failure(staged.error());
        }
        return staged.ok();
    };
    if (undo) {
        for (const UndoFile& file : std::views::reverse(step.files)) {
            if (!put_back(file)) {
                break;
            }
        }
        for (const UndoCall& call : std::views::reverse(step.calls)) {
            if (!reply.ok || !run_call(call)) {
                break;
            }
        }
    } else {
        for (const UndoCall& call : step.calls) {
            if (!run_call(call)) {
                break;
            }
        }
        for (const UndoFile& file : step.files) {
            if (!reply.ok || !put_back(file)) {
                break;
            }
        }
    }
    replaying_ = false;
    if (reply.ok) {
        if (auto committed = commit_files(); !committed) {
            reply = Reply::failure(committed.error());
        }
    }
    discard_files();
    if (!reply.ok) {
        return Reply::failure(reply.code,
                              std::string(undo ? "could not undo " : "could not redo ") +
                                  slash::quoted(step.label) + ": " + reply.message,
                              std::move(reply.data));
    }
    return reply;
}

void Session::clear_history() {
    ++history_changes_;
    undo_.clear();
    redo_.clear();
}

Result<void> Session::take_snapshot(std::string name) {
    if (snapshots_.size() >= kMaxSnapshots && !snapshots_.contains(name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a session keeps at most " + std::to_string(kMaxSnapshots) +
                              " snapshots; reuse a name to replace one");
    }
    snapshots_[std::move(name)] = save();
    return {};
}

const Session::SavedWorld* Session::find_snapshot(std::string_view name) const {
    const auto it = snapshots_.find(name);
    return it != snapshots_.end() ? &it->second : nullptr;
}

std::vector<std::string_view> Session::snapshot_names() const {
    std::vector<std::string_view> names;
    names.reserve(snapshots_.size());
    for (const auto& [name, unused] : snapshots_) {
        names.emplace_back(name);
    }
    return names;
}

std::vector<std::string> Session::recent_logs(std::size_t count) const {
    const std::scoped_lock lock(logs_mutex_);
    const std::size_t first = logs_.size() > count ? logs_.size() - count : 0;
    return {logs_.begin() + static_cast<std::ptrdiff_t>(first), logs_.end()};
}

void Session::poll_project() {
    auto file = resolve_path("project.json");
    const std::optional<platform::FileStamp> stamp =
        file ? platform::file_stamp(file.value()) : std::nullopt;
    if (stamp == project_stamp_) {
        return;
    }
    project_stamp_ = stamp;
    const json::Value project = read_project(options_.project_root);
    canvas::set_settings(world_, canvas_settings(project));
    ui::set_settings(world_, ui_settings(project));
    physics2d::set_settings(world_, physics_settings(project));
    physics3d::set_settings(world_, physics_3d_settings(project));
    navigation::set_settings(world_, navigation_settings(project));
    npc::set_settings(world_, npc_settings(project));
    input::install(world_, input_map(project), input_settings(project));
    audio::set_settings(world_, audio_settings(project));
    services::install(world_, services_settings(project));
    l10n::install(world_, assets_, l10n_settings(project));
    xr::install(world_, xr_settings(project));
}

std::optional<gameplay::Load> Session::poll_gameplay() {
    if (options_.gameplay == nullptr || !options_.gameplay->changed()) {
        return std::nullopt;
    }
    std::optional<SavedWorld> before;
    if (wants("command")) {
        before = save();
    }
    std::optional<gameplay::Load> load = options_.gameplay->poll();
    if (!load) {
        return load;
    }
    ++revision_;
    publish({"gameplay.reloaded", "", load->to_json(), world_.tick()});
    if (before) {
        publish_changes("gameplay.reload", *before, save());
    }
    return load;
}

void Session::poll_assets() {
    SLASH_PROFILE_ZONE("Session::poll_assets");
    poll_project();
    (void)poll_gameplay();
    std::vector<asset::Assets::Change> changes = assets_.poll();
    if (changes.empty()) {
        return;
    }
    ++revision_;
    std::optional<SavedWorld> before;
    world::PrefabReload reload;
    if (std::ranges::any_of(changes, [](const asset::Assets::Change& change) {
            return change.type == world::kPrefabType;
        })) {
        if (wants("command")) {
            before = save();
        }
        reload = world::reload_prefabs(world_);
        for (const json::ValidationError& error : reload.errors) {
            log::warn("prefab did not reload", {{"path", error.path}, {"detail", error.message}});
            const auto it = std::ranges::find(changes, error.path, &asset::Assets::Change::path);
            if (it != changes.end()) {
                it->error = error.message;
            } else {
                changes.push_back({error.path, std::string(world::kPrefabType), 0, error.message});
            }
        }
    }
    for (const asset::Assets::Change& change : changes) {
        json::Value data;
        data["path"] = change.path;
        data["type"] = change.type;
        if (change.error.empty()) {
            data["version"] = change.version;
        } else {
            data["error"] = change.error;
        }
        publish({"asset.reloaded", "", std::move(data), world_.tick()});
    }
    if (before && !reload.changed.empty()) {
        publish_changes("asset.reload", *before, save());
    }
    if (!reload.changed.empty() && call_listener_) {
        const CallListener listener = call_listener_;
        listener("asset.reload", json::Value(json::Object{}), world_.tick());
    }
}

Session::SavedWorld Session::save() const {
    return {world::save_scene(world_), world_.prefab_links()};
}

Result<void> Session::mirror(const json::Value& scene) {
    const bool muted = std::exchange(muted_events_, true);
    world_.clear();
    auto loaded = world::restore_scene(world_, scene, {});
    if (!loaded) {
        world_.clear();
        loaded = world::load_scene(world_, scene);
    }
    muted_events_ = muted;
    ++revision_;
    if (!loaded) {
        world_.clear();
        return loaded.error();
    }
    return {};
}

void Session::restore(const SavedWorld& saved) {
    muted_events_ = true;
    world_.clear();
    const auto loaded = world::restore_scene(world_, saved.scene, saved.links);
    muted_events_ = false;
    SLASH_ASSERT(loaded.ok(), "a session snapshot failed to load");
    net::multiplayer(world_).rebind();
}

void Session::restore_delta(const world::WorldDelta& delta, bool reverse) {
    if (delta.empty()) {
        return;
    }
    const auto touches_any = [&](const std::initializer_list<std::string_view>& names) {
        for (const auto& [id, ed] : delta.entities) {
            for (const auto& [comp, unused] : ed.components) {
                (void)unused;
                if (std::ranges::find(names, comp) != names.end()) {
                    return true;
                }
            }
            if (const entt::entity e = world_.find(id); e != entt::null) {
                for (const std::string_view name : names) {
                    if (const world::ComponentType* type = components().find(name);
                        type != nullptr && type->has(world_, e)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    const bool reset_2d = touches_any({
        "RigidBody2D",       "StaticBody2D", "MovingBody2D",   "CharacterMover2D", "Collider2D",
        "PolygonCollider2D", "Zone2D",       "PinJoint2D",     "SpringJoint2D",    "TrackJoint2D",
        "TileLayer2D",       "Foliage2D",    "Destructible2D", "FracturePiece2D",  "Ragdoll2D",
        "Cloth2D",           "Hair2D",       "Fluid2D",        "Water2D",          "Vehicle2D",
        "PhysicsField2D",    "WindSource2D",
    });
    const bool reset_3d = touches_any({
        "RigidBody3D",     "StaticBody3D",     "MovingBody3D",     "CharacterMover3D",
        "Collider3D",      "Zone3D",           "PinJoint3D",       "HingeJoint3D",
        "SlideJoint3D",    "ConeJoint3D",      "SixAxisJoint3D",   "WheeledBody3D",
        "Wheel3D",         "BoneSimulation3D", "SimulatedBone3D",  "Ragdoll3D",
        "SoftBody3D",      "Cloth3D",          "Hair3D",           "Destructible3D",
        "FracturePiece3D", "Fluid3D",          "Water3D",          "Vehicle3D",
        "PhysicsField3D",  "WindSource3D",     "Terrain3D",        "BlockMap3D",
        "Foliage3D",       "SolidGroup3D",     "SolidBox3D",       "SolidSphere3D",
        "SolidCylinder3D", "SolidTorus3D",     "SolidExtrusion3D", "SolidMesh3D",
        "Spline3D",        "Surface3D",        "Model3D",          "BoxGeometry",
        "SphereGeometry",  "CylinderGeometry", "CapsuleGeometry",  "PlaneGeometry",
        "QuadGeometry",    "PrismGeometry",    "TorusGeometry",
    });

    muted_events_ = true;
    const auto applied = world::apply_world_delta(world_, delta, reverse);
    muted_events_ = false;
    SLASH_ASSERT(applied.ok(), "a session delta failed to apply");
    if (reset_2d) {
        physics2d::reset(world_);
    }
    if (reset_3d) {
        physics3d::reset(world_);
    }
    net::multiplayer(world_).rebind();
}

Result<void> Session::open_world(const SavedWorld& saved, std::string scene, bool unsaved,
                                 const json::Value& base) {
    if (depth_ == 0 || replaying_) {
        return make_error(ErrorCode::InvalidArgument,
                          "a world is opened only by a command that edits");
    }
    restore(saved);
    scene_path_ = scene;
    unsaved_ = unsaved;
    opened_ = OpenedWorld{std::move(scene), unsaved, base};
    return {};
}

json::Value Session::scene_file_base(const std::string& scene) const {
    if (scene.empty()) {
        return {};
    }
    const auto text = read_disk(scene);
    if (!text) {
        return {};
    }
    const std::optional<std::string>& bytes = text.value();
    if (!bytes.has_value()) {
        return {};
    }
    auto parsed = json::parse(*bytes);
    if (!parsed) {
        return {};
    }
    return std::move(parsed).value();
}

void Session::enter_scene(const WorldPlace& place, const json::Value& leaving,
                          std::int64_t world_from, const json::Value& leaving_file) {
    if (unsaved_ && (scene_path_.empty() || leaving != leaving_file)) {
        if (auto dropped = options_.history->dropped(scene_path_, leaving, history_client());
            !dropped) {
            log::warn("the project history could not record a dropped world",
                      {{"detail", dropped.error().message}});
        }
    }
    unsaved_world_from_ = place.scene.empty() ? world_from : options_.history->last_number();
}

Result<std::string> Session::subscribe(std::vector<std::string> kinds,
                                       std::vector<std::string> ids) {
    if (subscriptions_.size() >= kMaxSubscriptions) {
        return make_error(ErrorCode::InvalidArgument, "a session keeps at most " +
                                                          std::to_string(kMaxSubscriptions) +
                                                          " subscriptions; unsubscribe one first");
    }
    std::string name = "events_" + std::to_string(next_subscription_++);
    subscriptions_[name] = Subscription{std::move(kinds), std::move(ids), {}, 0};
    return name;
}

std::optional<Session::EventBatch> Session::read_events(std::string_view subscription,
                                                        std::size_t limit) {
    const auto it = subscriptions_.find(subscription);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    Subscription& queue = it->second;
    EventBatch batch;
    while (!queue.events.empty() && batch.events.size() < limit) {
        batch.events.push_back(std::move(queue.events.front()));
        queue.events.pop_front();
    }
    batch.dropped = std::exchange(queue.dropped, 0);
    batch.more = !queue.events.empty();
    return batch;
}

bool Session::unsubscribe(std::string_view subscription) {
    const auto it = subscriptions_.find(subscription);
    if (it == subscriptions_.end()) {
        return false;
    }
    subscriptions_.erase(it);
    return true;
}

std::vector<std::string_view> Session::subscription_names() const {
    std::vector<std::string_view> names;
    names.reserve(subscriptions_.size());
    for (const auto& [name, unused] : subscriptions_) {
        names.emplace_back(name);
    }
    return names;
}

void Session::on_world_event(const world::Event& event) {
    if (muted_events_ || subscriptions_.empty()) {
        return;
    }
    if (buffering_events_) {
        pending_events_.push_back(event);
        return;
    }
    publish(event);
}

void Session::publish(const world::Event& event) {
    json::Value item;
    item["tick"] = event.tick;
    item["kind"] = event.kind;
    std::vector<std::string> ids;
    if (!event.id.empty()) {
        item["id"] = event.id;
        ids.push_back(event.id);
    }
    if (!event.data.is_null()) {
        item["data"] = event.data;
    }
    deliver(event.kind, ids, std::move(item));
}

void Session::publish_changes(std::string_view command, const SavedWorld& before,
                              const SavedWorld& after, const json::Value* precomputed) {
    const bool reload = command == "asset.reload" || command == "gameplay.reload";
    const bool journal = options_.journal != nullptr && !watching_ && (journaling_ || reload);
    if (!wants("command") && !journal) {
        return;
    }
    json::Value changes = precomputed != nullptr
                              ? *precomputed
                              : world::diff_scenes(components(), before.scene, after.scene,
                                                   before.links, after.links);
    if (journal) {
        if (reload) {
            options_.journal->record_event(command, changes);
        } else {
            journal_changes_ = changes;
        }
        if (!wants("command")) {
            return;
        }
    }
    std::vector<std::string> ids;
    for (const std::string_view section : {"added", "removed"}) {
        if (const json::Value* list = changes.find(section); list != nullptr) {
            for (const json::Value& id : list->as_array()) {
                ids.push_back(id.as_string());
            }
        }
    }
    if (const json::Value* changed = changes.find("changed"); changed != nullptr) {
        for (const auto& [id, unused] : changed->as_object()) {
            ids.push_back(id);
        }
    }
    json::Value item;
    item["tick"] = world_.tick();
    item["kind"] = "command";
    item["command"] = command;
    item["changes"] = std::move(changes);
    deliver("command", ids, std::move(item));
}

bool Session::wants(std::string_view kind) const {
    return std::ranges::any_of(subscriptions_, [&](const auto& entry) {
        const std::vector<std::string>& kinds = entry.second.kinds;
        return kinds.empty() || std::ranges::find(kinds, kind) != kinds.end();
    });
}

void Session::deliver(std::string_view kind, const std::vector<std::string>& ids,
                      json::Value event) {
    const auto matches = [&](const Subscription& subscription) {
        const bool kind_ok =
            subscription.kinds.empty() ||
            std::ranges::find(subscription.kinds, kind) != subscription.kinds.end();
        const bool id_ok =
            subscription.ids.empty() || std::ranges::any_of(ids, [&](const std::string& id) {
                return std::ranges::find(subscription.ids, id) != subscription.ids.end();
            });
        return kind_ok && id_ok;
    };
    bool numbered = false;
    for (auto& [name, subscription] : subscriptions_) {
        if (!matches(subscription)) {
            continue;
        }
        if (!numbered) {
            event["seq"] = next_event_++;
            numbered = true;
        }
        subscription.events.push_back(event);
        if (subscription.events.size() > kMaxQueuedEvents) {
            subscription.events.pop_front();
            ++subscription.dropped;
        }
    }
}

void Session::set_aside_history() {
    ++history_changes_;
    if (options_.history != nullptr) {
        options_.history->pause();
    }
    unsaved_aside_ = unsaved_;
    undo_aside_ = std::move(undo_);
    redo_aside_ = std::move(redo_);
    undo_.clear();
    redo_.clear();
}

void Session::bring_back_history() {
    ++history_changes_;
    if (options_.history != nullptr) {
        options_.history->resume();
    }
    unsaved_ = unsaved_aside_;
    history_returned_ = depth_ > 0;
    undo_ = std::move(undo_aside_);
    redo_ = std::move(redo_aside_);
    undo_aside_.clear();
    redo_aside_.clear();
}

void Session::remember(std::deque<Snapshot>& stack, Snapshot snapshot) const {
    if (options_.history_limit == 0) {
        return;
    }
    stack.push_back(std::move(snapshot));
    while (stack.size() > options_.history_limit) {
        stack.pop_front();
    }
}

}
