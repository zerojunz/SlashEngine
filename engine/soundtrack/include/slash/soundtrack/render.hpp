#pragma once

#include "slash/core/result.hpp"
#include "slash/soundtrack/score.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::soundtrack {

inline constexpr int kRenderRate = 44100;
inline constexpr double kMaxTail = 4.0;

[[nodiscard]] const std::string& builtin_sound_bank();

struct RenderOptions {
    int rate = kRenderRate;
    bool loop = false;
};

struct Stem {
    std::string track;
    std::vector<float> samples;
};

[[nodiscard]] Result<std::vector<Stem>> render_score(const Score& score,
                                                     std::string_view sound_font,
                                                     const RenderOptions& options,
                                                     std::span<const std::string> tracks = {});

[[nodiscard]] Result<std::string> encode_ogg(std::span<const float> stereo, int rate,
                                             double quality, std::uint32_t serial);

[[nodiscard]] std::string encode_wav(std::span<const float> stereo, int rate);

[[nodiscard]] double peak_db(std::span<const float> samples);

}
