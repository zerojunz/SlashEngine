#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::bench {

struct RuntimeSceneInfo {
    std::string_view name;
    std::string_view description;
};

[[nodiscard]] std::span<const RuntimeSceneInfo> runtime_scenes() noexcept;

struct RuntimeOptions {
    std::vector<std::string> scenes;
    std::string driver = "software";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t warmup_frames = 2;
    std::uint32_t frames = 10;
    double scale = 1.0;
    double tick_seconds = 1.0 / 60.0;
};

[[nodiscard]] Result<json::Value> run_runtime(const RuntimeOptions& options);

[[nodiscard]] json::Array runtime_regressions(const json::Value& report,
                                              const json::Value& baseline, double tolerance);

}
