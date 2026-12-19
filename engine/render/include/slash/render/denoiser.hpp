#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

struct DenoiseFrame {
    NativeDevice device;
    void* commands = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    NativeTexture depth;
    NativeTexture normals;
    NativeTexture motion;
    std::array<NativeTexture, 2> shadows{};
    NativeTexture occlusion;
    NativeTexture reflections;
    NativeTexture ambient_light;
    bool reset = false;
    Mat4 projection{};
    Mat4 camera{};
};

class Denoiser {
public:
    Denoiser() = default;
    Denoiser(const Denoiser&) = delete;
    Denoiser& operator=(const Denoiser&) = delete;
    Denoiser(Denoiser&&) = delete;
    Denoiser& operator=(Denoiser&&) = delete;
    virtual ~Denoiser() = default;

    [[nodiscard]] virtual Result<void> denoise(const DenoiseFrame& frame) = 0;
};

struct DenoiserInfo {
    std::string name;
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<bool(const RenderDevice& device)> supports{};
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<std::unique_ptr<Denoiser>()> make{};
};

[[nodiscard]] Result<void> add_denoiser(DenoiserInfo info);
[[nodiscard]] std::optional<DenoiserInfo> find_denoiser(std::string_view name);
[[nodiscard]] std::vector<std::string> denoiser_names();
void clear_added_denoisers();

[[nodiscard]] std::optional<DenoiserInfo> choose_denoiser(std::string_view name,
                                                          const RenderDevice& device);

}
