// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::input {

enum class EventType : std::uint8_t {
    Key,
    MouseButton,
    MouseMotion,
    ScreenTouch,
    ScreenDrag,
    JoypadButton,
    JoypadMotion,
    Action,
    Ime,
    JoypadConnection,
    JoypadSensor,
};

enum class Key : std::uint8_t {
    None,
    Escape,
    Tab,
    Backspace,
    Enter,
    KpEnter,
    Insert,
    Delete,
    Pause,
    Print,
    SysReq,
    Clear,
    Home,
    End,
    Left,
    Up,
    Right,
    Down,
    PageUp,
    PageDown,
    Shift,
    Ctrl,
    Meta,
    Alt,
    CapsLock,
    NumLock,
    ScrollLock,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    F13,
    F14,
    F15,
    F16,
    F17,
    F18,
    F19,
    F20,
    F21,
    F22,
    F23,
    F24,
    KpMultiply,
    KpDivide,
    KpSubtract,
    KpPeriod,
    KpAdd,
    Kp0,
    Kp1,
    Kp2,
    Kp3,
    Kp4,
    Kp5,
    Kp6,
    Kp7,
    Kp8,
    Kp9,
    Menu,
    Help,
    Back,
    Forward,
    Stop,
    Refresh,
    VolumeDown,
    VolumeMute,
    VolumeUp,
    MediaPlay,
    MediaStop,
    MediaPrevious,
    MediaNext,
    MediaRecord,
    Search,
    Space,
    Exclam,
    QuoteDbl,
    NumberSign,
    Dollar,
    Percent,
    Ampersand,
    Apostrophe,
    ParenLeft,
    ParenRight,
    Asterisk,
    Plus,
    Comma,
    Minus,
    Period,
    Slash,
    Key0,
    Key1,
    Key2,
    Key3,
    Key4,
    Key5,
    Key6,
    Key7,
    Key8,
    Key9,
    Colon,
    Semicolon,
    Less,
    Equal,
    Greater,
    Question,
    At,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    BracketLeft,
    BackSlash,
    BracketRight,
    AsciiCircum,
    UnderScore,
    QuoteLeft,
    BraceLeft,
    Bar,
    BraceRight,
    AsciiTilde,
};

[[nodiscard]] std::string_view key_name(Key key);
[[nodiscard]] std::optional<Key> parse_key(std::string_view name);
[[nodiscard]] std::span<const std::string_view> key_names();

enum class MouseButton : std::uint8_t {
    None,
    Left,
    Right,
    Middle,
    WheelUp,
    WheelDown,
    WheelLeft,
    WheelRight,
    Xbutton1,
    Xbutton2,
};

enum class MouseMode : std::uint8_t {
    Normal,
    Hidden,
    Confined,
    Relative,
};

[[nodiscard]] std::string_view mouse_mode_name(MouseMode mode);
[[nodiscard]] std::optional<MouseMode> parse_mouse_mode(std::string_view name);

enum class JoyButton : std::uint8_t {
    A,
    B,
    X,
    Y,
    Back,
    Guide,
    Start,
    LeftStick,
    RightStick,
    LeftShoulder,
    RightShoulder,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    Misc1,
    Paddle1,
    Paddle2,
    Paddle3,
    Paddle4,
    Touchpad,
};

enum class JoyAxis : std::uint8_t {
    LeftX,
    LeftY,
    RightX,
    RightY,
    TriggerLeft,
    TriggerRight,
};

enum class GamepadType : std::uint8_t {
    Standard,
    Xbox360,
    XboxOne,
    Ps3,
    Ps4,
    Ps5,
    SwitchPro,
    JoyconLeft,
    JoyconRight,
    JoyconPair,
};

[[nodiscard]] std::string_view mouse_button_name(MouseButton button);
[[nodiscard]] std::string_view joy_button_name(JoyButton button);
[[nodiscard]] std::string_view joy_axis_name(JoyAxis axis);
[[nodiscard]] std::string_view gamepad_type_name(GamepadType type);
[[nodiscard]] std::optional<GamepadType> parse_gamepad_type(std::string_view name);
[[nodiscard]] std::span<const std::string_view> gamepad_type_names();

inline constexpr int kAllDevices = -1;
inline constexpr int kEmulatedDevice = -1;

struct Modifiers {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool meta = false;

    friend bool operator==(const Modifiers&, const Modifiers&) = default;
};

struct Event {
    EventType type = EventType::Key;
    int device = 0;
    bool pressed = false;

    Key key = Key::None;
    Key physical_key = Key::None;
    bool echo = false;
    char32_t unicode = 0;
    Modifiers modifiers;

    MouseButton button = MouseButton::None;
    bool double_click = false;
    float factor = 1.0F;
    Vec2 position;
    std::optional<Vec2> relative;
    std::uint8_t button_mask = 0;
    int index = 0;

    JoyButton joy_button = JoyButton::A;
    JoyAxis axis = JoyAxis::LeftX;
    float axis_value = 0.0F;

    GamepadType gamepad = GamepadType::Standard;
    bool can_rumble = false;
    bool can_trigger_rumble = false;
    bool has_motion = false;
    Vec3f gyro;
    Vec3f accel;

    std::string action;
    float strength = 1.0F;

    std::string text;
    int selection_start = 0;
    int selection_length = 0;

    friend bool operator==(const Event&, const Event&) = default;
};

[[nodiscard]] std::string_view type_name(EventType type);

enum class Use : std::uint8_t { Event, Binding };

[[nodiscard]] json::Value event_schema(Use use);
[[nodiscard]] std::vector<json::ValidationError> validate_event(const json::Value& doc, Use use,
                                                                const std::string& path = "");
[[nodiscard]] Result<Event> parse_event(const json::Value& doc, Use use);
[[nodiscard]] Result<std::vector<Event>> parse_events(const json::Value& doc);
[[nodiscard]] json::Value event_json(const Event& event, Use use);
[[nodiscard]] std::vector<Event> text_events(std::string_view text);

struct Match {
    bool pressed = false;
    float strength = 0.0F;
    float raw_strength = 0.0F;
};
[[nodiscard]] std::optional<Match> match(const Event& binding, const Event& event, float deadzone,
                                         bool exact = false);

inline constexpr float kDefaultDeadzone = 0.2F;
inline constexpr float kToggleDeadzone = 0.5F;

struct Action {
    float deadzone = kDefaultDeadzone;
    std::vector<Event> events;
};

enum class Keyboard : std::uint8_t { Pc, Mac };
[[nodiscard]] Keyboard host_keyboard();

class Map {
public:
    [[nodiscard]] static Map with_defaults(Keyboard keyboard = host_keyboard());

    [[nodiscard]] bool has_action(std::string_view name) const;
    void add_action(const std::string& name, float deadzone = kDefaultDeadzone);
    void erase_action(std::string_view name);
    void action_add_event(std::string_view name, const Event& binding);
    void action_erase_event(std::string_view name, const Event& binding);
    void action_erase_events(std::string_view name);
    [[nodiscard]] const Action* find(std::string_view name) const;
    [[nodiscard]] const std::map<std::string, Action, std::less<>>& actions() const {
        return actions_;
    }
    [[nodiscard]] std::vector<std::string_view> names() const;

    struct Found {
        std::size_t index = 0;
        Match match;
    };
    [[nodiscard]] std::optional<Found> find_event(std::string_view name, const Event& event,
                                                  bool exact = false) const;

    friend bool operator==(const Map&, const Map&) = default;

private:
    std::map<std::string, Action, std::less<>> actions_;
};

[[nodiscard]] bool is_text_action(std::string_view name);

[[nodiscard]] json::Value map_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_map(const json::Value& doc,
                                                              const std::string& path = "");
[[nodiscard]] Result<Map> parse_map(const json::Value& doc, Keyboard keyboard = host_keyboard());
[[nodiscard]] json::Value action_json(const Action& action);

struct Settings {
    bool emulate_mouse_from_touch = true;
    bool emulate_touch_from_mouse = false;

    friend bool operator==(const Settings&, const Settings&) = default;
};
[[nodiscard]] json::Value settings_schema();
[[nodiscard]] Settings parse_settings(const json::Value& doc);

void install(world::World& world, Map map = Map::with_defaults(), Settings settings = {});
[[nodiscard]] Map* map(world::World& world);
[[nodiscard]] const Map* map(const world::World& world);

void push(world::World& world, Event event);
void action_press(world::World& world, std::string_view action, float strength = 1.0F);
void action_release(world::World& world, std::string_view action);
void release_pressed(world::World& world);

[[nodiscard]] bool is_action_pressed(const world::World& world, std::string_view action,
                                     bool exact = false);
[[nodiscard]] bool is_action_just_pressed(const world::World& world, std::string_view action,
                                          bool exact = false);
[[nodiscard]] bool is_action_just_released(const world::World& world, std::string_view action,
                                           bool exact = false);
[[nodiscard]] float get_action_strength(const world::World& world, std::string_view action,
                                        bool exact = false);
[[nodiscard]] float get_action_raw_strength(const world::World& world, std::string_view action,
                                            bool exact = false);
[[nodiscard]] float get_axis(const world::World& world, std::string_view negative,
                             std::string_view positive);
[[nodiscard]] Vec2 get_vector(const world::World& world, std::string_view negative_x,
                              std::string_view positive_x, std::string_view negative_y,
                              std::string_view positive_y, float deadzone = -1.0F);

[[nodiscard]] bool is_key_pressed(const world::World& world, Key key);
[[nodiscard]] bool is_physical_key_pressed(const world::World& world, Key key);
[[nodiscard]] bool is_mouse_button_pressed(const world::World& world, MouseButton button);
[[nodiscard]] Vec2 mouse_position(const world::World& world);
void set_mouse_mode(world::World& world, MouseMode mode);
[[nodiscard]] MouseMode mouse_mode(const world::World& world);
[[nodiscard]] bool is_joy_button_pressed(const world::World& world, int device, JoyButton button);
[[nodiscard]] float get_joy_axis(const world::World& world, int device, JoyAxis axis);

[[nodiscard]] std::span<const Event> events(const world::World& world);
[[nodiscard]] std::size_t queued(const world::World& world);

[[nodiscard]] json::Value state_json(const world::World& world,
                                     std::span<const std::string> actions = {});

struct Gamepad {
    int device = 0;
    std::string name;
    GamepadType type = GamepadType::Standard;
    bool can_rumble = false;
    bool can_trigger_rumble = false;
    bool has_motion = false;
    Vec3f gyro;
    Vec3f accel;
};
[[nodiscard]] std::vector<Gamepad> gamepads(const world::World& world);
[[nodiscard]] std::optional<Gamepad> gamepad(const world::World& world, int device);
[[nodiscard]] Vec3f gamepad_gyro(const world::World& world, int device);
[[nodiscard]] Vec3f gamepad_accelerometer(const world::World& world, int device);

struct Rumble {
    float low = 0.0F;
    float high = 0.0F;
    float left_trigger = 0.0F;
    float right_trigger = 0.0F;
    float seconds = 0.0F;

    friend bool operator==(const Rumble&, const Rumble&) = default;
};
void rumble(world::World& world, int device, Rumble rumble);
void stop_rumble(world::World& world, int device);
[[nodiscard]] Rumble rumble_of(const world::World& world, int device);
[[nodiscard]] std::map<int, Rumble> take_rumbles(world::World& world);

enum class InputKind : std::uint8_t { Keyboard, Mouse, Touch, Gamepad };
struct LastInput {
    InputKind kind = InputKind::Keyboard;
    int device = 0;

    friend bool operator==(const LastInput&, const LastInput&) = default;
};
[[nodiscard]] LastInput last_input(const world::World& world);
[[nodiscard]] std::string_view input_kind_name(InputKind kind);

struct ButtonLabel {
    std::string label;
    std::string glyph;

    friend bool operator==(const ButtonLabel&, const ButtonLabel&) = default;
};
[[nodiscard]] ButtonLabel joy_button_label(GamepadType type, JoyButton button);
[[nodiscard]] ButtonLabel joy_axis_label(GamepadType type, JoyAxis axis, float direction);
[[nodiscard]] ButtonLabel binding_label(const Event& binding,
                                        GamepadType type = GamepadType::Standard);

struct Prompt {
    Event binding;
    ButtonLabel label;
};
[[nodiscard]] std::optional<Prompt> action_prompt(const world::World& world,
                                                  std::string_view action,
                                                  std::optional<LastInput> input = std::nullopt);
[[nodiscard]] std::optional<Prompt> action_prompt(const Map& map, std::string_view action,
                                                  InputKind kind, GamepadType type);

struct TextInput {
    bool active = false;
    Vec2 position;
    Vec2 size;
    int caret = 0;
    bool show_keyboard = false;
    std::string keyboard = "default";

    friend bool operator==(const TextInput&, const TextInput&) = default;
};

struct Snapshot {
    std::shared_ptr<const void> data;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

struct Recorded {
    Event event;
    bool release_all = false;
};
using Recorder = std::function<void(const Recorded& input)>;
void set_recorder(world::World& world, Recorder recorder);

}
