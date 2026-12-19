#pragma once

#include "slash/core/result.hpp"
#include "slash/soundtrack/score.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::soundtrack {

inline constexpr int kMidiTicksPerQuarter = 480;
inline constexpr int kDefaultGrid = 24;

[[nodiscard]] Result<std::string> write_midi(const Score& score);

struct MidiImport {
    Score score;
    int notes = 0;
    std::vector<std::string> problems;
};

[[nodiscard]] Result<MidiImport> read_midi(std::string_view data, int grid = kDefaultGrid);

}
