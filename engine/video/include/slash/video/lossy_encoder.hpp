#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::video {

struct LossyOptions {
    int cq_level = 32;
    int cpu_used = 6;
    std::uint32_t kf_interval = 60;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_lossy(std::span<const render::Image> frames,
                                                             std::uint32_t rate,
                                                             std::uint32_t scale = 1,
                                                             const LossyOptions& options = {});

}
