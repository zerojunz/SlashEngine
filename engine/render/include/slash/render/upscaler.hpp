#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

struct Scaling {
    std::string mode = "bilinear";
    float scale = 1.0F;
    float fsr_sharpness = 0.2F;
    std::string upscaler;

    bool operator==(const Scaling&) const = default;
};

[[nodiscard]] Scaling scaling_from_json(const json::Value& value);
[[nodiscard]] json::Value scaling_json(const Scaling& scaling);

inline constexpr float kMinRenderScale = 0.25F;
inline constexpr float kMaxRenderScale = 2.0F;
inline constexpr float kMaxFsrSharpness = 2.0F;

inline constexpr std::string_view kBilinear = "bilinear";
inline constexpr std::string_view kFsr = "fsr";
inline constexpr std::string_view kFsr2 = "fsr2";
inline constexpr std::string_view kFsr3 = "fsr3";
inline constexpr std::string_view kMetalFxSpatial = "metalfx_spatial";
inline constexpr std::string_view kMetalFxTemporal = "metalfx_temporal";
[[nodiscard]] std::vector<std::string_view> scaling_modes();
[[nodiscard]] std::string scaling_mode_problem(std::string_view mode);
[[nodiscard]] std::string_view scaling_mode_on(const Scaling& scaling, const RenderDevice& device);

[[nodiscard]] bool uses_fsr2(const Scaling& scaling, RenderMethod method,
                             const RenderDevice& device);

[[nodiscard]] std::string temporal_upscaler_on(const Scaling& scaling, RenderMethod method,
                                               const RenderDevice& device);

[[nodiscard]] std::uint32_t render_size(std::uint32_t output, float scale);

struct UpscaleSize {
    std::uint32_t render_width = 0;
    std::uint32_t render_height = 0;
    std::uint32_t output_width = 0;
    std::uint32_t output_height = 0;

    bool operator==(const UpscaleSize&) const = default;
};

struct UpscaleDraw {
    TextureId texture = TextureId::None;
    Material material;
};

class Upscaler {
public:
    Upscaler() = default;
    Upscaler(const Upscaler&) = delete;
    Upscaler& operator=(const Upscaler&) = delete;
    Upscaler(Upscaler&&) = delete;
    Upscaler& operator=(Upscaler&&) = delete;
    virtual ~Upscaler() = default;

    [[nodiscard]] virtual Result<TextureId> input(RenderDevice& device,
                                                  const UpscaleSize& size) = 0;
    [[nodiscard]] virtual Result<UpscaleDraw> upscale(RenderDevice& device, const UpscaleSize& size,
                                                      const Scaling& scaling) = 0;
    virtual void release(RenderDevice& device) = 0;
};

struct TemporalFrame {
    NativeDevice device;
    void* commands = nullptr;
    UpscaleSize size;
    NativeTexture color;
    NativeTexture depth;
    NativeTexture motion;
    NativeTexture output;
    std::array<float, 2> jitter{};
    bool reset = false;
    float sharpness = 0.2F;
    Mat4 projection{};
    Mat4 camera{};
};

class TemporalUpscaler {
public:
    TemporalUpscaler() = default;
    TemporalUpscaler(const TemporalUpscaler&) = delete;
    TemporalUpscaler& operator=(const TemporalUpscaler&) = delete;
    TemporalUpscaler(TemporalUpscaler&&) = delete;
    TemporalUpscaler& operator=(TemporalUpscaler&&) = delete;
    virtual ~TemporalUpscaler() = default;

    [[nodiscard]] virtual Result<void> upscale(const TemporalFrame& frame) = 0;
};

struct UpscalerInfo {
    std::string name;
    bool temporal = false;
    std::function<bool(const RenderDevice& device)> supports;
    std::function<std::unique_ptr<Upscaler>()> make;
    // NOLINTNEXTLINE(readability-redundant-member-init): spatial ones leave it out
    std::function<std::unique_ptr<TemporalUpscaler>()> make_temporal{};
};

[[nodiscard]] Result<void> add_upscaler(UpscalerInfo info);
[[nodiscard]] std::optional<UpscalerInfo> find_upscaler(std::string_view name);
[[nodiscard]] std::vector<std::string> upscaler_names();
void clear_added_upscalers();

[[nodiscard]] std::string choose_upscaler(const Scaling& scaling, const RenderDevice& device);

}
