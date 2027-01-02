// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"
#include "slash/xr/xr.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::xr {

[[nodiscard]] bool openxr_available();
[[nodiscard]] Result<std::vector<std::string>> openxr_runtime_extensions();

void set_openxr_runtime(std::string_view manifest);

enum class ActionType : std::uint8_t { Bool, Float, Vector2, Pose, Haptic };

struct MapAction {
    std::string name;
    ActionType type = ActionType::Bool;
    std::vector<std::string> toplevel_paths;
};
struct MapBinding {
    std::string action;
    std::vector<std::string> paths;
};
struct MapProfile {
    std::string path;
    std::string extension;
    std::vector<MapBinding> bindings;
};
struct ActionMap {
    std::string action_set = "game";
    std::string localized_name = "Game actions";
    std::vector<MapAction> actions;
    std::vector<MapProfile> profiles;
};
[[nodiscard]] const ActionMap& default_action_map();

enum class SessionState : std::uint8_t {
    Unknown,
    Idle,
    Ready,
    Synchronized,
    Visible,
    Focused,
    Stopping,
    LossPending,
    Exiting,
};
[[nodiscard]] std::string_view session_state_name(SessionState state);

struct OpenXRInfo {
    std::string runtime_name;
    std::string runtime_version;
    std::string api_version;
    std::string system_name;
    SessionState session_state = SessionState::Unknown;
    bool running = false;
    bool headless = false;
    bool multiview = false;
    bool depth_layer_supported = false;
    std::int64_t last_predicted_display_time = 0;
    std::int64_t last_pose_display_time = 0;
    std::string reference_space;
    std::vector<std::string> extensions;
    std::uint64_t frames = 0;
    std::string graphics;
};

[[nodiscard]] std::shared_ptr<Interface> make_openxr_interface();
[[nodiscard]] const OpenXRInfo* openxr_info(const Interface& interface);

struct OpenXRDevice {
    std::string driver;
    const render::XrDeviceHooks* hooks = nullptr;
};
Result<OpenXRDevice> prepare_openxr_device(world::World& world, std::string_view driver);
Result<void> use_openxr_interface(world::World& world, render::RenderDevice* device = nullptr);

struct OpenXRFrame {
    bool render = false;
    bool multiview = false;
    bool depth_layer_supported = false;
    std::int64_t predicted_display_time = 0;
    std::vector<render::TextureId> targets;
};
Result<OpenXRFrame> begin_openxr_frame(world::World& world);
Result<void> end_openxr_frame(world::World& world);

}
