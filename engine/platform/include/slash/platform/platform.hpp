#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace slash::platform {

struct Config {
    std::string title = "SlashEngine";
    int width = 1280;
    int height = 720;
    bool headless = false;
    bool opengl = false;
    bool opengl_es = false;
    std::function<bool()> choose_opengl{}; // NOLINT(readability-redundant-member-init)
    std::string video_drivers{}; // NOLINT(readability-redundant-member-init): designated init
    bool hidden = false;
};

struct Events {
    bool quit_requested = false;
};

struct DisplayMode {
    int width = 0;
    int height = 0;
    float refresh_rate = 0.0F;
    float pixel_density = 1.0F;
};

struct Display {
    std::uint32_t id = 0;
    std::string name;
    bool primary = false;
    bool has_window = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    float content_scale = 1.0F;
    DisplayMode mode;
    std::vector<DisplayMode> modes;
};

struct WindowSize {
    int width = 0;
    int height = 0;
    int pixel_width = 0;
    int pixel_height = 0;
};

class Platform {
public:
    static Result<Platform> create(const Config& config);

    Platform(Platform&& other) noexcept;
    Platform& operator=(Platform&& other) noexcept;
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;
    ~Platform();

    Events poll_events();
    void set_event_handler(std::function<void(const SDL_Event&)> handler);

    [[nodiscard]] double now_seconds() const;

    [[nodiscard]] bool headless() const noexcept { return headless_; }

    [[nodiscard]] SDL_Window* window() const noexcept { return window_; }

    [[nodiscard]] WindowSize window_size() const;

    [[nodiscard]] std::string_view video_driver() const;

    [[nodiscard]] std::vector<Display> displays() const;

    [[nodiscard]] std::string clipboard_text() const;
    void set_clipboard_text(const std::string& text) const;

    [[nodiscard]] bool set_relative_mouse_mode(bool enabled) const;
    [[nodiscard]] bool relative_mouse_mode() const;

    void show_window() const;

    void set_icon(std::uint32_t width, std::uint32_t height,
                  const std::vector<std::uint8_t>& pixels) const;

private:
    Platform(SDL_Window* window, bool headless) noexcept;
    void shutdown() noexcept;

    SDL_Window* window_ = nullptr;
    std::function<void(const SDL_Event&)> event_handler_;
    bool headless_ = false;
    bool active_ = false;
};

[[nodiscard]] std::string_view os_name();

}
