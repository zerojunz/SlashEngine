#pragma once

// Sound graphs, as Unreal's MetaSounds: a .audio.json file whose "graph" wires oscillators,
// noise, envelopes, filters, delays and sounds together into what a player plays, made as it
// plays, with inputs a player's parameters set as it goes:
//
//   {"format": 1, "graph": {
//     "inputs": {"pitch": 220},
//     "nodes": {
//       "tone": {"type": "saw", "frequency": "pitch"},
//       "env": {"type": "envelope", "attack": 0.01, "release": 0.3, "duration": 0.4},
//       "voice": {"type": "multiply", "inputs": ["tone", "env", 0.5]},
//       "out": {"type": "low_pass", "input": "voice", "cutoff": 1200}},
//     "output": "out", "length": 1}}
//
// Each pin of a node takes a number, an input's name or another node's: what that node makes, a
// value a frame. Nodes run in the order their pins need, and a graph whose nodes read each other
// round is an error.

#include "slash/audio/audio.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::audio {

inline constexpr std::size_t kMaxGraphNodes = 256;
inline constexpr std::size_t kMaxGraphInputs = 64;
// Seconds a delay node holds at most.
inline constexpr float kMaxGraphDelay = 4.0F;
// Frames between the times filters, delays and sounds take their pins' values.
inline constexpr int kGraphControlFrames = 64;

// What a pin reads: a node's output (node), a graph input (input), or a number.
struct GraphValue {
    float constant = 0.0F;
    int node = -1;
    int input = -1;

    friend bool operator==(const GraphValue&, const GraphValue&) = default;
};

enum class GraphNodeType : std::uint8_t {
    Sine,
    Saw,
    Square,
    Triangle,
    Noise,
    Envelope,
    Add,
    Multiply,
    LowPass,
    HighPass,
    BandPass,
    Delay,
    Wave
};

// The pins each type of node takes, by name, with their defaults.
struct GraphNodeKind {
    std::string_view name;
    GraphNodeType type;
    std::array<std::string_view, 5> pins;
    std::array<float, 5> defaults;
    std::size_t pin_count;
    std::string_view doc;
};
[[nodiscard]] std::span<const GraphNodeKind> graph_node_kinds();

struct GraphNode {
    std::string name;
    GraphNodeType type = GraphNodeType::Sine;
    std::array<GraphValue, 5> pins{}; // as its kind lists them
    std::vector<GraphValue> inputs;   // add and multiply
    // Settings that aren't pins: a noise's seed, an envelope's duration (seconds its gate stays
    // open from the start; below 0, as its gate pin says), a delay's max_time, a wave's sound.
    std::uint32_t seed = 0;
    float duration = -1.0F;
    float max_time = 1.0F;
    std::string stream;
    bool loop = false;
};

// A parsed graph: its inputs and their defaults, its nodes in the order they run, the left and
// right outputs and its length in seconds (0: until it is stopped).
struct SoundGraph {
    std::vector<std::string> inputs;
    std::vector<float> defaults;
    std::vector<GraphNode> nodes;
    GraphValue left;
    GraphValue right;
    double length = 0.0;
};

// JSON Schema for a .audio.json file's "graph".
[[nodiscard]] json::Value sound_graph_schema();
// The errors JSON Schema can't find in a "graph" that passed it, each at its JSON Pointer under at:
// pins its type hasn't, names that are neither a node nor an input, nodes that read each other
// round, sounds that aren't sound files.
[[nodiscard]] std::vector<json::ValidationError> validate_sound_graph(const json::Value& graph,
                                                                      const std::string& at);
// A graph that validated.
[[nodiscard]] SoundGraph parse_sound_graph(const json::Value& graph);

// A stream that plays a graph; waves holds a stream for each wave node, in order.
[[nodiscard]] std::shared_ptr<const Stream>
graph_stream(std::shared_ptr<const SoundGraph> graph,
             std::vector<std::shared_ptr<const Stream>> waves);

// A stream played on its own, as a player plays it: seconds of frames at mix_rate, from its start,
// with parameters set first. Stops early where the stream ends.
[[nodiscard]] std::vector<Frame> render_stream(const Stream& stream, int mix_rate, double seconds,
                                               const std::map<std::string, json::Value>& parameters,
                                               std::uint32_t random = 1);

} // namespace slash::audio
