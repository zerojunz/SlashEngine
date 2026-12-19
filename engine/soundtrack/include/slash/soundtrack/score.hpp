#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::soundtrack {

inline constexpr std::string_view kScoreSuffix = ".score.json";

struct Note {
    double beat = 0.0;
    double length = 1.0;
    int pitch = 60;
    int velocity = 100;
};

struct Track {
    std::string name;
    std::string instrument = "acoustic_grand_piano";
    int program = 0;
    bool drums = false;
    double volume_db = 0.0;
    double pan = 0.0;
    int velocity = 100;
    std::vector<std::string> bars;
    std::vector<Note> notes;
};

struct Section {
    std::string name;
    int bar = 0;
};

struct Score {
    double bpm = 120.0;
    int bar_beats = 4;
    int beat_unit = 4;
    std::string key;
    int bars = 0;
    std::vector<Section> sections;
    std::vector<Track> tracks;

    [[nodiscard]] double beats() const { return static_cast<double>(bars) * bar_beats; }
    [[nodiscard]] double seconds() const { return beats() * 60.0 / bpm; }
};

[[nodiscard]] json::Value score_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_score(const json::Value& doc);
[[nodiscard]] Result<Score> parse_score(const json::Value& doc);
[[nodiscard]] json::Value score_to_json(const Score& score);

struct BarNotes {
    std::vector<Note> notes;
    std::string error;
};
[[nodiscard]] BarNotes decode_bar(std::string_view text, int bar_beats, double start, int velocity,
                                  bool drums);
[[nodiscard]] std::vector<std::string> encode_bars(std::span<const Note> notes, int bar_beats,
                                                   int velocity, bool drums, bool flats, int grid);

[[nodiscard]] std::optional<int> parse_pitch(std::string_view name, bool drums);
[[nodiscard]] std::string pitch_name(int pitch, bool flats, bool drums);
[[nodiscard]] std::span<const std::string_view> instrument_names();
[[nodiscard]] std::optional<int> instrument_program(std::string_view name);
[[nodiscard]] std::span<const std::string_view> drum_names();
inline constexpr int kFirstDrum = 35;

struct Key {
    int tonic = 0;
    bool minor = false;
    int sharps = 0;
};
[[nodiscard]] std::optional<Key> parse_key(std::string_view text);
[[nodiscard]] std::string key_name(int sharps, bool minor);

}
