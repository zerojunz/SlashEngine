// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::xr {

enum class TrackerType : std::uint8_t {
    Head = 1,
    Controller = 2,
    Basestation = 4,
    Anchor = 8,
    Hand = 16,
    Body = 32,
    Face = 64,
};
inline constexpr std::uint32_t kAnyTracker = 0xFF;
[[nodiscard]] std::string_view tracker_type_name(TrackerType type);
[[nodiscard]] std::optional<TrackerType> tracker_type_named(std::string_view name);

enum class Hand : std::uint8_t { Unknown, Left, Right };
[[nodiscard]] std::string_view hand_name(Hand hand);
[[nodiscard]] std::optional<Hand> hand_named(std::string_view name);

enum class Confidence : std::uint8_t { None, Low, High };
[[nodiscard]] std::string_view confidence_name(Confidence confidence);

struct Pose {
    std::string name;
    bool has_tracking_data = false;
    world::Affine3D transform;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    Confidence confidence = Confidence::None;

    friend bool operator==(const Pose&, const Pose&) = default;
};

using Input = std::variant<bool, float, Vec2>;

struct Tracker {
    TrackerType type = TrackerType::Head;
    std::string name;
    std::string description;
    std::string profile;
    Hand hand = Hand::Unknown;
    std::map<std::string, Pose, std::less<>> poses;
    std::map<std::string, Input, std::less<>> inputs;
    std::vector<float> blend_shapes{}; // NOLINT(readability-redundant-member-init)
};

enum Capability : std::uint8_t {
    kMono = 1,
    kStereo = 2,
    kQuad = 4,
    kVr = 8,
    kAr = 16,
    kExternal = 32,
};

enum class PlayArea : std::uint8_t { Unknown, ThreeDof, Sitting, Roomscale, Stage };
[[nodiscard]] std::string_view play_area_name(PlayArea mode);
[[nodiscard]] std::optional<PlayArea> play_area_named(std::string_view name);

enum class BlendMode : std::uint8_t { Opaque, Additive, AlphaBlend };
[[nodiscard]] std::string_view blend_mode_name(BlendMode mode);
[[nodiscard]] std::optional<BlendMode> blend_mode_named(std::string_view name);

enum class TrackingStatus : std::uint8_t {
    Normal,
    ExcessiveMotion,
    InsufficientFeatures,
    Unknown,
    NotTracking,
};
[[nodiscard]] std::string_view tracking_status_name(TrackingStatus status);

struct Fov {
    float left = -1.0F;
    float right = 1.0F;
    float down = -1.0F;
    float up = 1.0F;

    friend bool operator==(const Fov&, const Fov&) = default;
};

class Interface {
public:
    Interface() = default;
    Interface(const Interface&) = delete;
    Interface& operator=(const Interface&) = delete;
    Interface(Interface&&) = delete;
    Interface& operator=(Interface&&) = delete;
    virtual ~Interface() = default;

    [[nodiscard]] virtual std::string_view name() const = 0;
    [[nodiscard]] virtual std::uint32_t capabilities() const = 0;
    [[nodiscard]] virtual bool is_initialized() const = 0;
    virtual Result<void> initialize(world::World& world) = 0;
    virtual void uninitialize(world::World& world) = 0;
    virtual void reset(world::World& /*world*/) {}
    [[nodiscard]] virtual TrackingStatus tracking_status() const { return TrackingStatus::Unknown; }
    virtual void process(world::World& world) = 0;
    [[nodiscard]] virtual world::Affine3D camera_transform(const world::World& world) const = 0;
    [[nodiscard]] virtual std::uint32_t view_count() const { return 1; }
    [[nodiscard]] virtual Vec2i render_target_size() const { return {}; }
    [[nodiscard]] virtual world::Affine3D
    transform_for_view(const world::World& world, std::uint32_t view,
                       const world::Affine3D& cam_transform) const {
        (void)view;
        return cam_transform * camera_transform(world);
    }
    [[nodiscard]] virtual Fov fov_for_view(std::uint32_t /*view*/) const { return {}; }
    [[nodiscard]] virtual PlayArea play_area_mode() const { return PlayArea::Unknown; }
    [[nodiscard]] virtual bool supports_play_area_mode(PlayArea mode) const {
        return mode == PlayArea::Unknown;
    }
    virtual bool set_play_area_mode(world::World& /*world*/, PlayArea mode) {
        return mode == PlayArea::Unknown;
    }
    [[nodiscard]] virtual std::vector<Vec3> play_area(const world::World& /*world*/) const {
        return {};
    }
    [[nodiscard]] virtual std::vector<BlendMode> supported_environment_blend_modes() const {
        return {BlendMode::Opaque};
    }
    [[nodiscard]] virtual BlendMode environment_blend_mode() const { return BlendMode::Opaque; }
    virtual bool set_environment_blend_mode(BlendMode mode) { return mode == BlendMode::Opaque; }
    virtual void trigger_haptic_pulse(world::World& /*world*/, std::string_view /*action_name*/,
                                      std::string_view /*tracker_name*/, double /*frequency*/,
                                      double /*amplitude*/, double /*duration*/, double /*delay*/) {
    }
};

struct Settings {
    bool enabled = false;
    std::string form_factor = "head_mounted";
    std::string view_configuration = "stereo";
    std::string reference_space = "stage";
    BlendMode environment_blend_mode = BlendMode::Opaque;
    bool shaders = false;
};
[[nodiscard]] json::Value settings_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                                   std::string_view at);
[[nodiscard]] Settings parse_settings(const json::Value& settings);

void install(world::World& world, const Settings& settings = {});
[[nodiscard]] const Settings& settings(const world::World& world);

[[nodiscard]] float world_scale(const world::World& world);
void set_world_scale(world::World& world, float scale);
[[nodiscard]] world::Affine3D world_origin(const world::World& world);
[[nodiscard]] world::Affine3D reference_frame(const world::World& world);
void clear_reference_frame(world::World& world);
enum class RotationMode : std::uint8_t { ResetFullRotation, ResetButKeepTilt, DontResetRotation };
void center_on_hmd(world::World& world, RotationMode rotation_mode, bool keep_height);
[[nodiscard]] world::Affine3D hmd_transform(const world::World& world);

void add_interface(world::World& world, std::shared_ptr<Interface> interface);
void remove_interface(world::World& world, std::string_view name);
[[nodiscard]] Interface* find_interface(const world::World& world, std::string_view name);
[[nodiscard]] std::vector<Interface*> interfaces(const world::World& world);
[[nodiscard]] Interface* primary_interface(const world::World& world);
void set_primary_interface(world::World& world, Interface* interface);

void add_tracker(world::World& world, Tracker tracker);
void remove_tracker(world::World& world, std::string_view name);
[[nodiscard]] const Tracker* find_tracker(const world::World& world, std::string_view name);
[[nodiscard]] std::vector<const Tracker*> trackers(const world::World& world,
                                                   std::uint32_t type_mask = kAnyTracker);

void set_pose(world::World& world, std::string_view tracker, std::string_view name,
              const world::Affine3D& transform, Vec3 linear_velocity, Vec3 angular_velocity,
              Confidence confidence);
void invalidate_pose(world::World& world, std::string_view tracker, std::string_view name);
void set_input(world::World& world, std::string_view tracker, std::string_view name, Input value);
void set_profile(world::World& world, std::string_view tracker, std::string_view profile);
void set_face_blend_shapes(world::World& world, std::string_view tracker,
                           std::span<const float> weights);

[[nodiscard]] world::Affine3D adjusted_transform(const world::World& world, const Pose& pose);

struct View {
    world::Affine3D transform;
    Fov fov;
};
[[nodiscard]] std::vector<View> views(const world::World& world);

using Matrix4 = std::array<float, 16>;

struct MultiviewEye {
    world::Affine3D transform;
    Fov fov;
    Matrix4 view{};
    Matrix4 projection{};
};

struct MultiviewState {
    bool requested = false;
    bool active = false;
    bool depth_layer_supported = false;
    bool desktop_vsync_decoupled = false;
    std::string mode;
    std::string render_mode;
    std::vector<MultiviewEye> eyes;
};

struct XrPacingPolicy {
    bool hmd_owns_pacing = false;
    bool desktop_mirror_vsync = true;
};

[[nodiscard]] Matrix4 projection_matrix(const Fov& fov, float near_plane, float far_plane);
[[nodiscard]] Matrix4 view_matrix(const world::Affine3D& transform);
[[nodiscard]] MultiviewState multiview_state(const world::World& world, float near_plane = 0.05F,
                                             float far_plane = 1000.0F);
[[nodiscard]] XrPacingPolicy pacing_policy(const world::World& world);

struct NodeBinding {
    std::string tracker;
    std::string pose;
};
[[nodiscard]] std::optional<NodeBinding> binding(const world::World& world, entt::entity node);

[[nodiscard]] bool has_tracking_data(const world::World& world, entt::entity node);
[[nodiscard]] const Pose* pose_of(const world::World& world, entt::entity node);
[[nodiscard]] std::optional<Input> get_input(const world::World& world, entt::entity node,
                                             std::string_view name);
[[nodiscard]] bool is_button_pressed(const world::World& world, entt::entity node,
                                     std::string_view name);
[[nodiscard]] float get_float(const world::World& world, entt::entity node, std::string_view name);
[[nodiscard]] Vec2 get_vector2(const world::World& world, entt::entity node, std::string_view name);
[[nodiscard]] Hand tracker_hand(const world::World& world, entt::entity node);
void trigger_haptic_pulse(world::World& world, entt::entity node, std::string_view action_name,
                          double frequency, double amplitude, double duration, double delay);

struct Problem {
    entt::entity entity = entt::null;
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<Problem> check_nodes(const world::World& world);

struct TestPose {
    world::Affine3D transform;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    bool tracking = true;
    Confidence confidence = Confidence::High;
};
struct TestTracker {
    TrackerType type = TrackerType::Controller;
    Hand hand = Hand::Unknown;
    std::string description;
    std::string profile;
    std::map<std::string, TestPose, std::less<>> poses;
    std::map<std::string, Input, std::less<>> inputs;
    std::map<std::size_t, float> blend_shapes{}; // NOLINT(readability-redundant-member-init)
};
struct HapticPulse {
    std::string action;
    std::string tracker;
    double frequency = 0.0;
    double amplitude = 0.0;
    double duration = 0.0;
    double delay = 0.0;
    std::uint64_t tick = 0;
};
class TestInterface final : public Interface {
public:
    static constexpr std::string_view kName = "Test";
    static constexpr std::size_t kMaxPulses = 16;

    [[nodiscard]] std::string_view name() const override { return kName; }
    [[nodiscard]] std::uint32_t capabilities() const override;
    [[nodiscard]] bool is_initialized() const override { return state_.initialized; }
    Result<void> initialize(world::World& world) override;
    void uninitialize(world::World& world) override;
    void reset(world::World& world) override;
    [[nodiscard]] TrackingStatus tracking_status() const override { return TrackingStatus::Normal; }
    void process(world::World& world) override;
    [[nodiscard]] world::Affine3D camera_transform(const world::World& world) const override;
    [[nodiscard]] PlayArea play_area_mode() const override { return state_.play_area_mode; }
    [[nodiscard]] bool supports_play_area_mode(PlayArea mode) const override;
    bool set_play_area_mode(world::World& world, PlayArea mode) override;
    [[nodiscard]] std::vector<Vec3> play_area(const world::World& world) const override;
    [[nodiscard]] std::vector<BlendMode> supported_environment_blend_modes() const override;
    [[nodiscard]] BlendMode environment_blend_mode() const override { return state_.blend_mode; }
    [[nodiscard]] std::uint32_t view_count() const override { return state_.stereo ? 2U : 1U; }
    [[nodiscard]] Vec2i render_target_size() const override { return state_.render_target_size; }
    [[nodiscard]] world::Affine3D
    transform_for_view(const world::World& world, std::uint32_t view,
                       const world::Affine3D& cam_transform) const override;
    [[nodiscard]] Fov fov_for_view(std::uint32_t view) const override;
    void set_ipd(float meters) { state_.ipd = meters; }
    void set_render_target_size(Vec2i size) { state_.render_target_size = size; }
    bool set_environment_blend_mode(BlendMode mode) override;
    void trigger_haptic_pulse(world::World& world, std::string_view action_name,
                              std::string_view tracker_name, double frequency, double amplitude,
                              double duration, double delay) override;

    std::map<std::string, TestTracker, std::less<>>& trackers() { return state_.trackers; }
    [[nodiscard]] const std::map<std::string, TestTracker, std::less<>>& trackers() const {
        return state_.trackers;
    }
    [[nodiscard]] Vec2 play_area_size() const { return state_.play_area_size; }
    void set_play_area_size(Vec2 size) { state_.play_area_size = size; }
    [[nodiscard]] const std::vector<HapticPulse>& pulses() const { return state_.pulses; }
    void reset_trackers(const world::World& world);

    struct State {
        bool initialized = false;
        bool stereo = true;
        PlayArea play_area_mode = PlayArea::Stage;
        BlendMode blend_mode = BlendMode::Opaque;
        Vec2 play_area_size{2.0F, 2.0F};
        float ipd = 0.064F;
        Vec2i render_target_size{1024, 1024};
        std::map<std::string, TestTracker, std::less<>> trackers;
        std::vector<std::string> published;
        std::vector<HapticPulse> pulses;
    };
    [[nodiscard]] const State& state() const { return state_; }
    void set_state(State state) { state_ = std::move(state); }

private:
    State state_;
};
TestInterface& use_test_interface(world::World& world);
[[nodiscard]] TestInterface* test_interface(const world::World& world);

[[nodiscard]] json::Value state_json(const world::World& world,
                                     const std::vector<std::string>& names = {});

struct Snapshot {
    std::shared_ptr<const void> data;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

}
