#include "slash/input/sdl.hpp"

#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace slash::input {
namespace {

Key key_from_keycode(SDL_Keycode code) {
    if (code >= SDLK_A && code <= SDLK_Z) {
        return static_cast<Key>(static_cast<unsigned>(Key::A) + (code - SDLK_A));
    }
    if (code >= SDLK_0 && code <= SDLK_9) {
        return static_cast<Key>(static_cast<unsigned>(Key::Key0) + (code - SDLK_0));
    }
    if (code >= SDLK_F1 && code <= SDLK_F12) {
        return static_cast<Key>(static_cast<unsigned>(Key::F1) + (code - SDLK_F1));
    }
    if (code >= SDLK_F13 && code <= SDLK_F24) {
        return static_cast<Key>(static_cast<unsigned>(Key::F13) + (code - SDLK_F13));
    }
    if (code >= SDLK_KP_1 && code <= SDLK_KP_9) {
        return static_cast<Key>(static_cast<unsigned>(Key::Kp1) + (code - SDLK_KP_1));
    }
    switch (code) {
    case SDLK_RETURN:
    case SDLK_RETURN2:
        return Key::Enter;
    case SDLK_ESCAPE:
        return Key::Escape;
    case SDLK_BACKSPACE:
        return Key::Backspace;
    case SDLK_TAB:
        return Key::Tab;
    case SDLK_SPACE:
        return Key::Space;
    case SDLK_EXCLAIM:
        return Key::Exclam;
    case SDLK_DBLAPOSTROPHE:
        return Key::QuoteDbl;
    case SDLK_HASH:
        return Key::NumberSign;
    case SDLK_DOLLAR:
        return Key::Dollar;
    case SDLK_PERCENT:
        return Key::Percent;
    case SDLK_AMPERSAND:
        return Key::Ampersand;
    case SDLK_APOSTROPHE:
        return Key::Apostrophe;
    case SDLK_LEFTPAREN:
        return Key::ParenLeft;
    case SDLK_RIGHTPAREN:
        return Key::ParenRight;
    case SDLK_ASTERISK:
        return Key::Asterisk;
    case SDLK_PLUS:
        return Key::Plus;
    case SDLK_COMMA:
        return Key::Comma;
    case SDLK_MINUS:
        return Key::Minus;
    case SDLK_PERIOD:
        return Key::Period;
    case SDLK_SLASH:
        return Key::Slash;
    case SDLK_COLON:
        return Key::Colon;
    case SDLK_SEMICOLON:
        return Key::Semicolon;
    case SDLK_LESS:
        return Key::Less;
    case SDLK_EQUALS:
        return Key::Equal;
    case SDLK_GREATER:
        return Key::Greater;
    case SDLK_QUESTION:
        return Key::Question;
    case SDLK_AT:
        return Key::At;
    case SDLK_LEFTBRACKET:
        return Key::BracketLeft;
    case SDLK_BACKSLASH:
        return Key::BackSlash;
    case SDLK_RIGHTBRACKET:
        return Key::BracketRight;
    case SDLK_CARET:
        return Key::AsciiCircum;
    case SDLK_UNDERSCORE:
        return Key::UnderScore;
    case SDLK_GRAVE:
        return Key::QuoteLeft;
    case SDLK_LEFTBRACE:
        return Key::BraceLeft;
    case SDLK_PIPE:
        return Key::Bar;
    case SDLK_RIGHTBRACE:
        return Key::BraceRight;
    case SDLK_TILDE:
        return Key::AsciiTilde;
    case SDLK_DELETE:
        return Key::Delete;
    case SDLK_CAPSLOCK:
        return Key::CapsLock;
    case SDLK_PRINTSCREEN:
        return Key::Print;
    case SDLK_SCROLLLOCK:
        return Key::ScrollLock;
    case SDLK_PAUSE:
        return Key::Pause;
    case SDLK_INSERT:
        return Key::Insert;
    case SDLK_HOME:
        return Key::Home;
    case SDLK_PAGEUP:
        return Key::PageUp;
    case SDLK_END:
        return Key::End;
    case SDLK_PAGEDOWN:
        return Key::PageDown;
    case SDLK_RIGHT:
        return Key::Right;
    case SDLK_LEFT:
        return Key::Left;
    case SDLK_DOWN:
        return Key::Down;
    case SDLK_UP:
        return Key::Up;
    case SDLK_NUMLOCKCLEAR:
        return Key::NumLock;
    case SDLK_KP_DIVIDE:
        return Key::KpDivide;
    case SDLK_KP_MULTIPLY:
        return Key::KpMultiply;
    case SDLK_KP_MINUS:
        return Key::KpSubtract;
    case SDLK_KP_PLUS:
        return Key::KpAdd;
    case SDLK_KP_ENTER:
        return Key::KpEnter;
    case SDLK_KP_0:
        return Key::Kp0;
    case SDLK_KP_PERIOD:
        return Key::KpPeriod;
    case SDLK_APPLICATION:
    case SDLK_MENU:
        return Key::Menu;
    case SDLK_HELP:
        return Key::Help;
    case SDLK_STOP:
    case SDLK_AC_STOP:
        return Key::Stop;
    case SDLK_SYSREQ:
        return Key::SysReq;
    case SDLK_CLEAR:
        return Key::Clear;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return Key::Ctrl;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return Key::Shift;
    case SDLK_LALT:
    case SDLK_RALT:
        return Key::Alt;
    case SDLK_LGUI:
    case SDLK_RGUI:
        return Key::Meta;
    case SDLK_MUTE:
        return Key::VolumeMute;
    case SDLK_VOLUMEUP:
        return Key::VolumeUp;
    case SDLK_VOLUMEDOWN:
        return Key::VolumeDown;
    case SDLK_MEDIA_PLAY:
    case SDLK_MEDIA_PLAY_PAUSE:
        return Key::MediaPlay;
    case SDLK_MEDIA_STOP:
        return Key::MediaStop;
    case SDLK_MEDIA_PREVIOUS_TRACK:
        return Key::MediaPrevious;
    case SDLK_MEDIA_NEXT_TRACK:
        return Key::MediaNext;
    case SDLK_MEDIA_RECORD:
        return Key::MediaRecord;
    case SDLK_AC_SEARCH:
        return Key::Search;
    case SDLK_AC_BACK:
        return Key::Back;
    case SDLK_AC_FORWARD:
        return Key::Forward;
    case SDLK_AC_REFRESH:
        return Key::Refresh;
    default:
        return Key::None;
    }
}

Key key_from_scancode(SDL_Scancode code) {
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) {
        return static_cast<Key>(static_cast<unsigned>(Key::A) +
                                static_cast<unsigned>(code - SDL_SCANCODE_A));
    }
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9) {
        return static_cast<Key>(static_cast<unsigned>(Key::Key1) +
                                static_cast<unsigned>(code - SDL_SCANCODE_1));
    }
    switch (code) {
    case SDL_SCANCODE_0:
        return Key::Key0;
    case SDL_SCANCODE_MINUS:
        return Key::Minus;
    case SDL_SCANCODE_EQUALS:
        return Key::Equal;
    case SDL_SCANCODE_LEFTBRACKET:
        return Key::BracketLeft;
    case SDL_SCANCODE_RIGHTBRACKET:
        return Key::BracketRight;
    case SDL_SCANCODE_BACKSLASH:
    case SDL_SCANCODE_NONUSHASH:
        return Key::BackSlash;
    case SDL_SCANCODE_SEMICOLON:
        return Key::Semicolon;
    case SDL_SCANCODE_APOSTROPHE:
        return Key::Apostrophe;
    case SDL_SCANCODE_GRAVE:
        return Key::QuoteLeft;
    case SDL_SCANCODE_COMMA:
        return Key::Comma;
    case SDL_SCANCODE_PERIOD:
        return Key::Period;
    case SDL_SCANCODE_SLASH:
        return Key::Slash;
    case SDL_SCANCODE_KP_0:
        return Key::Kp0;
    default:
        break;
    }
    if (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_9) {
        return static_cast<Key>(static_cast<unsigned>(Key::Kp1) +
                                static_cast<unsigned>(code - SDL_SCANCODE_KP_1));
    }
    return key_from_keycode(SDL_GetKeyFromScancode(code, SDL_KMOD_NONE, false));
}

Modifiers modifiers_of(SDL_Keymod mod) {
    return {.shift = (mod & SDL_KMOD_SHIFT) != 0,
            .ctrl = (mod & SDL_KMOD_CTRL) != 0,
            .alt = (mod & SDL_KMOD_ALT) != 0,
            .meta = (mod & SDL_KMOD_GUI) != 0};
}

std::optional<MouseButton> mouse_button_of(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT:
        return MouseButton::Left;
    case SDL_BUTTON_RIGHT:
        return MouseButton::Right;
    case SDL_BUTTON_MIDDLE:
        return MouseButton::Middle;
    case SDL_BUTTON_X1:
        return MouseButton::Xbutton1;
    case SDL_BUTTON_X2:
        return MouseButton::Xbutton2;
    default:
        return std::nullopt;
    }
}

template <typename Map>
int lowest_free(const Map& used) {
    int index = 0;
    while (used.contains(index)) {
        ++index;
    }
    return index;
}

Vec2 window_size(SDL_WindowID id) {
    int width = 0;
    int height = 0;
    if (SDL_Window* window = SDL_GetWindowFromID(id); window != nullptr) {
        SDL_GetWindowSize(window, &width, &height);
    }
    return {static_cast<float>(width), static_cast<float>(height)};
}

template <typename Queue>
void wheel(const Queue& queue, MouseButton button, float amount, Vec2 position) {
    Event event;
    event.type = EventType::MouseButton;
    event.button = button;
    event.factor = amount;
    event.position = position;
    event.modifiers = modifiers_of(SDL_GetModState());
    event.pressed = true;
    queue(event);
    event.pressed = false;
    queue(event);
}

GamepadType gamepad_type(SDL_Gamepad* gamepad) {
    switch (SDL_GetGamepadType(gamepad)) {
    case SDL_GAMEPAD_TYPE_XBOX360:
        return GamepadType::Xbox360;
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return GamepadType::XboxOne;
    case SDL_GAMEPAD_TYPE_PS3:
        return GamepadType::Ps3;
    case SDL_GAMEPAD_TYPE_PS4:
        return GamepadType::Ps4;
    case SDL_GAMEPAD_TYPE_PS5:
        return GamepadType::Ps5;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        return GamepadType::SwitchPro;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        return GamepadType::JoyconLeft;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        return GamepadType::JoyconRight;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return GamepadType::JoyconPair;
    default:
        return GamepadType::Standard;
    }
}

Uint16 motor(float strength) {
    constexpr float kFull = 65535.0F;
    return static_cast<Uint16>(std::lround(std::clamp(strength, 0.0F, 1.0F) * kFull));
}

}

SdlReader::~SdlReader() {
    if (mouse_window_ != nullptr && applied_mouse_mode_ != MouseMode::Normal) {
        apply_mouse_mode(mouse_window_, MouseMode::Normal);
    }
    for (const auto& [device, gamepad] : gamepads_) {
        SDL_CloseGamepad(gamepad);
    }
}

void SdlReader::update(world::World& world) {
    for (const auto& [device, shake] : take_rumbles(world)) {
        const auto found = gamepads_.find(device);
        if (found == gamepads_.end()) {
            continue;
        }
        const auto milliseconds = static_cast<Uint32>(std::lround(shake.seconds * 1000.0F));
        (void)SDL_RumbleGamepad(found->second, motor(shake.low), motor(shake.high), milliseconds);
        (void)SDL_RumbleGamepadTriggers(found->second, motor(shake.left_trigger),
                                        motor(shake.right_trigger), milliseconds);
    }
}

int SdlReader::finger_index(std::uint64_t finger, bool add) {
    if (const auto found = fingers_.find(finger); found != fingers_.end()) {
        return found->second;
    }
    if (!add) {
        return -1;
    }
    std::map<int, bool> used;
    for (const auto& [id, index] : fingers_) {
        used[index] = true;
    }
    const int index = lowest_free(used);
    fingers_[finger] = index;
    return index;
}

void SdlReader::read(const SDL_Event& event, world::World& world) {
    const auto queue = [&](Event input) {
        if (!filter_ || !filter_(input)) {
            push(world, std::move(input));
        }
    };
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        Event key;
        key.type = EventType::Key;
        key.key = key_from_keycode(event.key.key);
        key.physical_key = key_from_scancode(event.key.scancode);
        if (key.key == Key::None && key.physical_key == Key::None) {
            return;
        }
        if (key.key == Key::None) {
            key.key = key.physical_key;
        } else if (key.physical_key == Key::None) {
            key.physical_key = key.key;
        }
        key.pressed = event.key.down;
        key.echo = event.key.repeat;
        key.modifiers = modifiers_of(event.key.mod);
        queue(key);
        return;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const auto button = mouse_button_of(event.button.button);
        if (!button || event.button.which == SDL_TOUCH_MOUSEID) {
            return;
        }
        Event click;
        click.type = EventType::MouseButton;
        click.button = *button;
        click.pressed = event.button.down;
        click.double_click = event.button.down && event.button.clicks == 2;
        click.position = {event.button.x, event.button.y};
        click.modifiers = modifiers_of(SDL_GetModState());
        queue(click);
        return;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        if (event.motion.which == SDL_TOUCH_MOUSEID) {
            return;
        }
        Event motion;
        motion.type = EventType::MouseMotion;
        motion.position = {event.motion.x, event.motion.y};
        motion.relative = Vec2{event.motion.xrel, event.motion.yrel};
        queue(motion);
        return;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        if (event.wheel.which == SDL_TOUCH_MOUSEID) {
            return;
        }
        const float flip = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
        const float x = event.wheel.x * flip;
        const float y = event.wheel.y * flip;
        const Vec2 position{event.wheel.mouse_x, event.wheel.mouse_y};
        if (y != 0.0F) {
            wheel(queue, y > 0.0F ? MouseButton::WheelUp : MouseButton::WheelDown, std::abs(y),
                  position);
        }
        if (x != 0.0F) {
            wheel(queue, x > 0.0F ? MouseButton::WheelRight : MouseButton::WheelLeft, std::abs(x),
                  position);
        }
        return;
    }
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
    case SDL_EVENT_FINGER_MOTION: {
        if (event.tfinger.touchID == SDL_MOUSE_TOUCHID) {
            return;
        }
        const bool down = event.type == SDL_EVENT_FINGER_DOWN;
        const int index = finger_index(event.tfinger.fingerID, down);
        if (index < 0) {
            return;
        }
        const Vec2 size = window_size(event.tfinger.windowID);
        Event touch;
        touch.index = index;
        touch.position = {event.tfinger.x * size.x, event.tfinger.y * size.y};
        if (event.type == SDL_EVENT_FINGER_MOTION) {
            touch.type = EventType::ScreenDrag;
            touch.relative = Vec2{event.tfinger.dx * size.x, event.tfinger.dy * size.y};
        } else {
            touch.type = EventType::ScreenTouch;
            touch.pressed = down;
            if (!down) {
                fingers_.erase(event.tfinger.fingerID);
            }
        }
        queue(touch);
        return;
    }
    case SDL_EVENT_GAMEPAD_ADDED: {
        if (devices_.contains(event.gdevice.which)) {
            return;
        }
        SDL_Gamepad* gamepad = SDL_OpenGamepad(event.gdevice.which);
        if (gamepad == nullptr) {
            log::warn("a gamepad did not open", {{"error", SDL_GetError()}});
            return;
        }
        const int device = lowest_free(gamepads_);
        devices_[event.gdevice.which] = device;
        gamepads_[device] = gamepad;
        const char* name = SDL_GetGamepadName(gamepad);
        Event connected;
        connected.type = EventType::JoypadConnection;
        connected.device = device;
        connected.pressed = true;
        connected.text = name != nullptr ? name : "";
        connected.gamepad = gamepad_type(gamepad);
        const SDL_PropertiesID properties = SDL_GetGamepadProperties(gamepad);
        connected.can_rumble =
            SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
        connected.can_trigger_rumble =
            SDL_GetBooleanProperty(properties, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false);
        const bool has_gyro = SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO) &&
                              SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, true);
        const bool has_accel = SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) &&
                               SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true);
        connected.has_motion = has_gyro || has_accel;
        queue(connected);
        log::info("gamepad connected", {{"device", device},
                                        {"name", name != nullptr ? name : "unknown"},
                                        {"gamepad", gamepad_type_name(connected.gamepad)}});
        return;
    }
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE: {
        const auto found = devices_.find(event.gsensor.which);
        if (found == devices_.end()) {
            return;
        }
        auto& [gyro, accel] = sensors_[found->second];
        const Vec3f value{event.gsensor.data[0], event.gsensor.data[1], event.gsensor.data[2]};
        if (event.gsensor.sensor == SDL_SENSOR_GYRO) {
            gyro = value;
        } else if (event.gsensor.sensor == SDL_SENSOR_ACCEL) {
            accel = value;
        } else {
            return;
        }
        Event sensed;
        sensed.type = EventType::JoypadSensor;
        sensed.device = found->second;
        sensed.gyro = gyro;
        sensed.accel = accel;
        queue(sensed);
        return;
    }
    case SDL_EVENT_GAMEPAD_REMOVED: {
        const auto found = devices_.find(event.gdevice.which);
        if (found == devices_.end()) {
            return;
        }
        const int device = found->second;
        SDL_CloseGamepad(gamepads_[device]);
        gamepads_.erase(device);
        sensors_.erase(device);
        devices_.erase(found);
        Event disconnected;
        disconnected.type = EventType::JoypadConnection;
        disconnected.device = device;
        queue(disconnected);
        log::info("gamepad disconnected", {{"device", device}});
        return;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        const auto found = devices_.find(event.gbutton.which);
        if (found == devices_.end() ||
            event.gbutton.button > static_cast<Uint8>(JoyButton::Touchpad)) {
            return;
        }
        Event button;
        button.type = EventType::JoypadButton;
        button.device = found->second;
        button.joy_button = static_cast<JoyButton>(event.gbutton.button);
        button.pressed = event.gbutton.down;
        queue(button);
        return;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const auto found = devices_.find(event.gaxis.which);
        if (found == devices_.end() ||
            event.gaxis.axis > static_cast<Uint8>(JoyAxis::TriggerRight)) {
            return;
        }
        Event motion;
        motion.type = EventType::JoypadMotion;
        motion.device = found->second;
        motion.axis = static_cast<JoyAxis>(event.gaxis.axis);
        motion.axis_value =
            std::clamp(static_cast<float>(event.gaxis.value) / 32767.0F, -1.0F, 1.0F);
        queue(motion);
        return;
    }
    case SDL_EVENT_TEXT_INPUT:
        if (event.text.text != nullptr) {
            for (Event& typed : text_events(event.text.text)) {
                queue(std::move(typed));
            }
        }
        return;
    case SDL_EVENT_TEXT_EDITING: {
        Event ime;
        ime.type = EventType::Ime;
        ime.text = event.edit.text != nullptr ? event.edit.text : "";
        const int length = static_cast<int>(to_utf32(ime.text).size());
        ime.selection_start = event.edit.start >= 0 ? std::min(event.edit.start, length) : length;
        ime.selection_length =
            event.edit.length >= 0 ? std::min(event.edit.length, length - ime.selection_start) : 0;
        queue(std::move(ime));
        return;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        window_focused_ = false;
        if (mouse_window_ != nullptr && applied_mouse_mode_ != MouseMode::Normal) {
            apply_mouse_mode(mouse_window_, MouseMode::Normal);
        }
        release_pressed(world);
        return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        window_focused_ = true;
        if (mouse_window_ != nullptr && requested_mouse_mode_ != MouseMode::Normal) {
            apply_mouse_mode(mouse_window_, requested_mouse_mode_);
        }
        return;
    default:
        return;
    }
}

void SdlReader::set_text_input(SDL_Window* window, const TextInput& request) {
    if (window == nullptr || request == text_input_) {
        return;
    }
    if (!request.active) {
        if (text_input_.active) {
            SDL_StopTextInput(window);
        }
        text_input_ = request;
        return;
    }
    const bool restart = !text_input_.active || request.keyboard != text_input_.keyboard ||
                         request.show_keyboard != text_input_.show_keyboard;
    if (restart) {
        if (text_input_.active) {
            SDL_StopTextInput(window);
        }
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, request.show_keyboard ? "auto" : "0");
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_TextInputType type = SDL_TEXTINPUT_TYPE_TEXT;
        constexpr std::int64_t kClassText = 0x1;
        constexpr std::int64_t kClassNumber = 0x2;
        constexpr std::int64_t kClassPhone = 0x3;
        constexpr std::int64_t kNumberDecimal = 0x2000;
        constexpr std::int64_t kTextUri = 0x10;
        std::int64_t android = 0;
        if (request.keyboard == "email_address") {
            type = SDL_TEXTINPUT_TYPE_TEXT_EMAIL;
        } else if (request.keyboard == "password") {
            type = SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN;
        } else if (request.keyboard == "number") {
            type = SDL_TEXTINPUT_TYPE_NUMBER;
        } else if (request.keyboard == "number_decimal") {
            type = SDL_TEXTINPUT_TYPE_NUMBER;
            android = kClassNumber | kNumberDecimal;
        } else if (request.keyboard == "phone") {
            type = SDL_TEXTINPUT_TYPE_NUMBER;
            android = kClassPhone;
        } else if (request.keyboard == "url") {
            android = kClassText | kTextUri;
        }
        SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER, type);
        SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN,
                               request.keyboard == "multiline");
        if (android != 0) {
            SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER, android);
        }
        if (!SDL_StartTextInputWithProperties(window, props)) {
            log::warn("text input did not start", {{"error", SDL_GetError()}});
        }
        SDL_DestroyProperties(props);
    }
    const SDL_Rect area{static_cast<int>(std::lround(request.position.x)),
                        static_cast<int>(std::lround(request.position.y)),
                        static_cast<int>(std::lround(request.size.x)),
                        static_cast<int>(std::lround(request.size.y))};
    SDL_SetTextInputArea(window, &area, request.caret);
    text_input_ = request;
}

void SdlReader::apply_mouse_mode(SDL_Window* window, MouseMode target) {
    if (window == nullptr) {
        mouse_window_ = nullptr;
        applied_mouse_mode_ = MouseMode::Normal;
        return;
    }
    if (mouse_window_ != nullptr && mouse_window_ != window &&
        applied_mouse_mode_ != MouseMode::Normal) {
        if (applied_mouse_mode_ == MouseMode::Relative) {
            (void)SDL_SetWindowRelativeMouseMode(mouse_window_, false);
        } else if (applied_mouse_mode_ == MouseMode::Confined) {
            (void)SDL_SetWindowMouseGrab(mouse_window_, false);
        } else if (applied_mouse_mode_ == MouseMode::Hidden) {
            (void)SDL_ShowCursor();
        }
        applied_mouse_mode_ = MouseMode::Normal;
    }
    mouse_window_ = window;
    if (target == applied_mouse_mode_) {
        return;
    }
    if (applied_mouse_mode_ == MouseMode::Relative) {
        (void)SDL_SetWindowRelativeMouseMode(window, false);
    } else if (applied_mouse_mode_ == MouseMode::Confined) {
        (void)SDL_SetWindowMouseGrab(window, false);
    } else if (applied_mouse_mode_ == MouseMode::Hidden) {
        (void)SDL_ShowCursor();
    }
    MouseMode next = MouseMode::Normal;
    if (target == MouseMode::Relative) {
        if (SDL_SetWindowRelativeMouseMode(window, true)) {
            next = MouseMode::Relative;
        } else {
            log::warn("relative mouse mode was not set", {{"error", SDL_GetError()}});
        }
    } else if (target == MouseMode::Confined) {
        if (SDL_SetWindowMouseGrab(window, true)) {
            next = MouseMode::Confined;
        } else {
            log::warn("mouse grab was not set", {{"error", SDL_GetError()}});
        }
    } else if (target == MouseMode::Hidden) {
        if (SDL_HideCursor()) {
            next = MouseMode::Hidden;
        } else {
            log::warn("cursor was not hidden", {{"error", SDL_GetError()}});
        }
    }
    applied_mouse_mode_ = next;
}

void SdlReader::set_mouse_mode(SDL_Window* window, MouseMode mode) {
    if (window == nullptr) {
        return;
    }
    const bool changed = mode != requested_mouse_mode_ || window != mouse_window_;
    requested_mouse_mode_ = mode;
    if (changed || (!window_focused_ && applied_mouse_mode_ != MouseMode::Normal)) {
        apply_mouse_mode(window, window_focused_ ? mode : MouseMode::Normal);
    }
}

}
