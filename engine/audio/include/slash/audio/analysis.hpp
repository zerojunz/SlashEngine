// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/audio/audio.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::audio {

inline constexpr std::array<std::array<double, 2>, 10> kOctaveBands{{{22, 44},
                                                                     {44, 88},
                                                                     {88, 177},
                                                                     {177, 355},
                                                                     {355, 710},
                                                                     {710, 1420},
                                                                     {1420, 2840},
                                                                     {2840, 5680},
                                                                     {5680, 11360},
                                                                     {11360, 22720}}};

struct LoopPoints {
    std::int64_t start = 0;
    std::int64_t end = 0;
    int crossfade = 0;
};

inline constexpr int kLoopCrossfade = 256;

struct Analysis {
    double seconds = 0.0;

    std::optional<double> lufs;
    std::optional<double> loudness_range;
    std::optional<double> max_short_term_lufs;
    std::optional<double> true_peak_db;
    std::optional<double> peak_db;
    std::optional<double> rms_db;

    int clips = 0;
    double first_clip = 0.0;

    double silence_start = 0.0;
    double silence_end = 0.0;
    std::vector<std::pair<double, double>> gaps;

    std::optional<double> bpm;
    double beat_offset = 0.0;
    double tempo_confidence = 0.0;

    std::optional<std::string> key;
    double key_confidence = 0.0;

    std::array<std::optional<double>, kOctaveBands.size()> bands_db{};

    struct Loop {
        double seconds = 0.0;
        std::optional<double> step_db;
        double level_change_db = 0.0;
        bool clicks = false;
    };
    std::optional<Loop> loop;
};

struct TempoRange {
    double slowest_bpm = 50.0;
    double fastest_bpm = 240.0;
    double likely_bpm = 120.0;
};

[[nodiscard]] Analysis analyze(std::span<const Frame> frames, int mix_rate,
                               std::optional<LoopPoints> loop = std::nullopt,
                               const TempoRange& tempo = {});

[[nodiscard]] std::optional<LoopPoints> loop_points(const Sound& sound, const StreamFile* settings);

[[nodiscard]] Result<std::vector<Frame>> decode_frames(const Sound& sound);

}
