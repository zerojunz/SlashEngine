#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

enum class SwapchainColorSpace : std::uint8_t {
    Sdr = 0U,
    Hdr10Pq = 1U,
    HdrScRgb = 2U,
    HdrEdr = 3U
};

struct SwapchainCapabilities {
    bool hdr10_pq = false;
    bool hdr_scrgb = false;
    bool hdr_edr = false;
    float max_luminance_nits = 100.0F;
    float min_luminance_nits = 0.01F;
};

[[nodiscard]] SwapchainColorSpace
negotiate_swapchain_color_space(SwapchainColorSpace requested,
                                const SwapchainCapabilities& caps) noexcept;

[[nodiscard]] std::string_view swapchain_color_space_name(SwapchainColorSpace cs) noexcept;

struct GpuPassTiming {
    std::string name;
    std::uint64_t start_ns = 0U;
    std::uint64_t end_ns = 0U;
    double duration_ms = 0.0;
    bool completed = false;
    bool valid = false;
};

struct GpuFrameTimingSummary {
    double total_gpu_ms = 0.0;
    std::size_t pass_count = 0U;
    std::vector<GpuPassTiming> passes;
};

class GpuTimestampProfiler {
public:
    static constexpr std::uint32_t kInvalidPass = std::numeric_limits<std::uint32_t>::max();

    void set_enabled(bool enabled) noexcept;
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

    void begin_frame();
    std::uint32_t begin_pass(std::string name, std::uint64_t timestamp_ns);
    void end_pass(std::uint32_t pass_index, std::uint64_t timestamp_ns);
    [[nodiscard]] GpuFrameTimingSummary resolve_frame() const;

private:
    bool enabled_ = true;
    std::vector<GpuPassTiming> current_;
};

}
