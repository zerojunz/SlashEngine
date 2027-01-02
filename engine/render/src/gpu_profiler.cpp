#include "slash/render/gpu_profiler.hpp"

#include <cmath>
#include <utility>

namespace slash::render {

namespace {

[[nodiscard]] bool has_valid_hdr_luminance(const SwapchainCapabilities& caps) noexcept {
    return std::isfinite(caps.min_luminance_nits) && std::isfinite(caps.max_luminance_nits) &&
           caps.min_luminance_nits >= 0.0F && caps.max_luminance_nits > caps.min_luminance_nits &&
           caps.max_luminance_nits > 100.0F;
}

}

SwapchainColorSpace negotiate_swapchain_color_space(SwapchainColorSpace requested,
                                                    const SwapchainCapabilities& caps) noexcept {
    if (requested == SwapchainColorSpace::Sdr || !has_valid_hdr_luminance(caps)) {
        return SwapchainColorSpace::Sdr;
    }
    switch (requested) {
    case SwapchainColorSpace::Sdr:
        return SwapchainColorSpace::Sdr;
    case SwapchainColorSpace::Hdr10Pq:
        if (caps.hdr10_pq) {
            return SwapchainColorSpace::Hdr10Pq;
        }
        if (caps.hdr_scrgb) {
            return SwapchainColorSpace::HdrScRgb;
        }
        if (caps.hdr_edr) {
            return SwapchainColorSpace::HdrEdr;
        }
        return SwapchainColorSpace::Sdr;
    case SwapchainColorSpace::HdrScRgb:
        if (caps.hdr_scrgb) {
            return SwapchainColorSpace::HdrScRgb;
        }
        if (caps.hdr_edr) {
            return SwapchainColorSpace::HdrEdr;
        }
        if (caps.hdr10_pq) {
            return SwapchainColorSpace::Hdr10Pq;
        }
        return SwapchainColorSpace::Sdr;
    case SwapchainColorSpace::HdrEdr:
        if (caps.hdr_edr) {
            return SwapchainColorSpace::HdrEdr;
        }
        if (caps.hdr_scrgb) {
            return SwapchainColorSpace::HdrScRgb;
        }
        if (caps.hdr10_pq) {
            return SwapchainColorSpace::Hdr10Pq;
        }
        return SwapchainColorSpace::Sdr;
    }
    return SwapchainColorSpace::Sdr;
}

std::string_view swapchain_color_space_name(SwapchainColorSpace cs) noexcept {
    switch (cs) {
    case SwapchainColorSpace::Sdr:
        return "sdr";
    case SwapchainColorSpace::Hdr10Pq:
        return "hdr10_pq";
    case SwapchainColorSpace::HdrScRgb:
        return "hdr_scrgb";
    case SwapchainColorSpace::HdrEdr:
        return "hdr_edr";
    }
    return "sdr";
}

void GpuTimestampProfiler::set_enabled(bool enabled) noexcept {
    enabled_ = enabled;
    if (!enabled_) {
        current_.clear();
    }
}

void GpuTimestampProfiler::begin_frame() {
    current_.clear();
}

std::uint32_t GpuTimestampProfiler::begin_pass(std::string name, std::uint64_t timestamp_ns) {
    if (!enabled_ || current_.size() >= kInvalidPass) {
        return kInvalidPass;
    }
    const auto idx = static_cast<std::uint32_t>(current_.size());
    current_.push_back(GpuPassTiming{
        .name = std::move(name),
        .start_ns = timestamp_ns,
        .end_ns = timestamp_ns,
        .duration_ms = 0.0,
        .completed = false,
        .valid = false,
    });
    return idx;
}

void GpuTimestampProfiler::end_pass(std::uint32_t pass_index, std::uint64_t timestamp_ns) {
    if (!enabled_ || pass_index == kInvalidPass || pass_index >= current_.size()) {
        return;
    }
    GpuPassTiming& p = current_[pass_index];
    if (p.completed) {
        return;
    }
    p.completed = true;
    if (timestamp_ns < p.start_ns) {
        p.end_ns = p.start_ns;
        p.duration_ms = 0.0;
        p.valid = false;
        return;
    }
    p.end_ns = timestamp_ns;
    p.duration_ms = static_cast<double>(p.end_ns - p.start_ns) * 1.0e-6;
    p.valid = true;
}

GpuFrameTimingSummary GpuTimestampProfiler::resolve_frame() const {
    GpuFrameTimingSummary summary;
    if (!enabled_) {
        return summary;
    }
    summary.passes = current_;
    summary.pass_count = current_.size();
    double total = 0.0;
    for (const GpuPassTiming& p : current_) {
        if (p.completed && p.valid) {
            total += p.duration_ms;
        }
    }
    summary.total_gpu_ms = total;
    return summary;
}

}
