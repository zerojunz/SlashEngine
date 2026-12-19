#pragma once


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
inline constexpr float kMaxGraphDelay = 4.0F;
inline constexpr int kGraphControlFrames = 64;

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
    std::array<GraphValue, 5> pins{};
    std::vector<GraphValue> inputs;
    std::uint32_t seed = 0;
    float duration = -1.0F;
    float max_time = 1.0F;
    std::string stream;
    bool loop = false;
};

struct SoundGraph {
    std::vector<std::string> inputs;
    std::vector<float> defaults;
    std::vector<GraphNode> nodes;
    GraphValue left;
    GraphValue right;
    double length = 0.0;
};

[[nodiscard]] json::Value sound_graph_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_sound_graph(const json::Value& graph,
                                                                      const std::string& at);
[[nodiscard]] SoundGraph parse_sound_graph(const json::Value& graph);

[[nodiscard]] std::shared_ptr<const Stream>
graph_stream(std::shared_ptr<const SoundGraph> graph,
             std::vector<std::shared_ptr<const Stream>> waves);

[[nodiscard]] std::vector<Frame> render_stream(const Stream& stream, int mix_rate, double seconds,
                                               const std::map<std::string, json::Value>& parameters,
                                               std::uint32_t random = 1);

}
