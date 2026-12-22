#include "slash/audio/sound_graph.hpp"

#include "slash/core/text.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <numbers>
#include <utility>

namespace slash::audio {

namespace {

constexpr std::array<GraphNodeKind, 13> kKinds{{
    {"sine",
     GraphNodeType::Sine,
     {"frequency", "amplitude", "offset", "phase"},
     {440.0F, 1.0F, 0.0F, 0.0F},
     4,
     "A sine wave: frequency in Hz, offset plus amplitude times the wave, phase from 0 to 1."},
    {"saw",
     GraphNodeType::Saw,
     {"frequency", "amplitude", "offset", "phase"},
     {440.0F, 1.0F, 0.0F, 0.0F},
     4,
     "A sawtooth wave rising from -1 to 1, as sine's pins."},
    {"square",
     GraphNodeType::Square,
     {"frequency", "amplitude", "offset", "phase", "width"},
     {440.0F, 1.0F, 0.0F, 0.0F, 0.5F},
     5,
     "A square wave, 1 for width of each cycle and -1 for the rest, as sine's pins."},
    {"triangle",
     GraphNodeType::Triangle,
     {"frequency", "amplitude", "offset", "phase"},
     {440.0F, 1.0F, 0.0F, 0.0F},
     4,
     "A triangle wave, as sine's pins."},
    {"noise",
     GraphNodeType::Noise,
     {"amplitude", "offset"},
     {1.0F, 0.0F},
     2,
     "White noise from -1 to 1, scaled and offset; seed picks it."},
    {"envelope",
     GraphNodeType::Envelope,
     {"gate", "attack", "decay", "sustain", "release"},
     {1.0F, 0.01F, 0.1F, 1.0F, 0.1F},
     5,
     "An ADSR envelope from 0 to 1: while gate is above 0.5 it rises over attack seconds, falls "
     "to sustain over decay and holds; then falls to 0 over release. A gate that opens again "
     "starts it over. duration closes the gate that many seconds in."},
    {"add", GraphNodeType::Add, {}, {}, 0, "The sum of inputs."},
    {"multiply", GraphNodeType::Multiply, {}, {}, 0, "The product of inputs."},
    {"low_pass",
     GraphNodeType::LowPass,
     {"input", "cutoff", "resonance"},
     {0.0F, 1000.0F, 0.707F},
     3,
     "Keeps input below cutoff Hz, a biquad filter with resonance its Q."},
    {"high_pass",
     GraphNodeType::HighPass,
     {"input", "cutoff", "resonance"},
     {0.0F, 1000.0F, 0.707F},
     3,
     "Keeps input above cutoff Hz."},
    {"band_pass",
     GraphNodeType::BandPass,
     {"input", "cutoff", "resonance"},
     {0.0F, 1000.0F, 0.707F},
     3,
     "Keeps input around cutoff Hz, narrower as resonance rises."},
    {"delay",
     GraphNodeType::Delay,
     {"input", "time", "feedback", "mix"},
     {0.0F, 0.25F, 0.0F, 0.5F},
     4,
     "Echoes input time seconds later (up to max_time), feeding feedback of the echo back; mix "
     "of the echo with 1 - mix of the input."},
    {"wave",
     GraphNodeType::Wave,
     {"pitch"},
     {1.0F},
     1,
     "Plays stream, a sound file, pitch times as fast, once or with loop over and over; both "
     "channels mixed to one."},
}};

const GraphNodeKind* kind_named(std::string_view name) {
    for (const GraphNodeKind& kind : kKinds) {
        if (kind.name == name) {
            return &kind;
        }
    }
    return nullptr;
}

bool is_list(GraphNodeType type) {
    return type == GraphNodeType::Add || type == GraphNodeType::Multiply;
}

std::vector<std::string_view> settings_of(GraphNodeType type) {
    switch (type) {
    case GraphNodeType::Noise:
        return {"seed"};
    case GraphNodeType::Envelope:
        return {"duration"};
    case GraphNodeType::Delay:
        return {"max_time"};
    case GraphNodeType::Wave:
        return {"stream", "loop"};
    case GraphNodeType::Add:
    case GraphNodeType::Multiply:
        return {"inputs"};
    default:
        return {};
    }
}

std::string did_you_mean(std::string_view name, const std::vector<std::string>& names) {
    const std::string_view close = closest_match(name, names);
    return close.empty() ? "" : "; did you mean \"" + std::string(close) + "\"?";
}

struct Names {
    std::vector<std::string> inputs;
    std::vector<std::string> nodes;
    std::vector<std::string> all;
};

Names names_of(const json::Value& graph) {
    Names out;
    if (const json::Value* inputs = graph.find("inputs"); inputs != nullptr) {
        for (const auto& [name, value] : inputs->as_object()) {
            out.inputs.push_back(name);
        }
    }
    for (const auto& [name, value] : graph.find("nodes")->as_object()) {
        out.nodes.push_back(name);
    }
    out.all = out.inputs;
    out.all.insert(out.all.end(), out.nodes.begin(), out.nodes.end());
    return out;
}

Result<GraphValue> value_of(const json::Value& value, const Names& names) {
    if (value.is_number()) {
        return GraphValue{.constant = static_cast<float>(value.as_double())};
    }
    if (value.is_bool()) {
        return GraphValue{.constant = value.as_bool() ? 1.0F : 0.0F};
    }
    if (!value.is_string()) {
        return make_error(ErrorCode::InvalidArgument,
                          "expected a number, or the name of an input or a node");
    }
    const std::string& name = value.as_string();
    if (const auto found = std::ranges::find(names.inputs, name); found != names.inputs.end()) {
        return GraphValue{.input = static_cast<int>(found - names.inputs.begin())};
    }
    if (const auto found = std::ranges::find(names.nodes, name); found != names.nodes.end()) {
        return GraphValue{.node = static_cast<int>(found - names.nodes.begin())};
    }
    return make_error(ErrorCode::InvalidArgument,
                      "no input or node is named \"" + name + "\"" + did_you_mean(name, names.all));
}

std::pair<const json::Value*, const json::Value*> outputs_of(const json::Value& graph) {
    const json::Value& output = *graph.find("output");
    if (output.is_object()) {
        return {output.find("left"), output.find("right")};
    }
    return {&output, &output};
}

}

std::span<const GraphNodeKind> graph_node_kinds() {
    return kKinds;
}

json::Value sound_graph_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] =
        "A sound made as it plays, as Unreal's MetaSounds: nodes wired together, each pin a "
        "number, an input's name or another node's.";
    schema["required"] = json::Array{"nodes", "output"};
    json::Value& properties = schema["properties"];
    json::Value& inputs = properties["inputs"];
    inputs["type"] = "object";
    inputs["maxProperties"] = static_cast<std::int64_t>(kMaxGraphInputs);
    inputs["additionalProperties"]["type"] = "number";
    inputs["description"] = "Values a player's parameters set as it plays, by name, with their "
                            "defaults.";
    json::Value& nodes = properties["nodes"];
    nodes["type"] = "object";
    nodes["minProperties"] = 1;
    nodes["maxProperties"] = static_cast<std::int64_t>(kMaxGraphNodes);
    nodes["description"] = "The nodes by name, each with its type and pins.";
    json::Value& node = nodes["additionalProperties"];
    node["type"] = "object";
    node["required"] = json::Array{"type"};
    json::Array types;
    std::string doc = "What it makes:";
    for (const GraphNodeKind& kind : kKinds) {
        types.emplace_back(std::string(kind.name));
        doc += " " + std::string(kind.name) + ": " + std::string(kind.doc);
    }
    node["properties"]["type"]["type"] = "string";
    node["properties"]["type"]["enum"] = std::move(types);
    node["properties"]["type"]["description"] = std::move(doc);
    json::Value& output = properties["output"];
    output["type"] = json::Array{"string", "object"};
    output["description"] = R"(The node or input that plays, or {"left": ..., "right": ...}.)";
    json::Value& length = properties["length"];
    length["type"] = "number";
    length["minimum"] = 0;
    length["maximum"] = 3600;
    length["default"] = 0;
    length["description"] = "Seconds it plays; 0 plays until it is stopped.";
    return schema;
}

std::vector<json::ValidationError> validate_sound_graph(const json::Value& graph,
                                                        const std::string& at) {
    std::vector<json::ValidationError> errors;
    const Names names = names_of(graph);
    for (const std::string& name : names.inputs) {
        if (std::ranges::find(names.nodes, name) != names.nodes.end()) {
            std::string where = at;
            where += "/nodes/";
            where += name;
            errors.push_back({std::move(where), "an input already has this name"});
        }
    }
    const json::Object& nodes = graph.find("nodes")->as_object();
    std::vector<std::vector<int>> reads(nodes.size());
    std::size_t index = 0;
    for (const auto& [name, node] : nodes) {
        std::string here = at;
        here += "/nodes/";
        here += name;
        const GraphNodeKind& kind = *kind_named(node.find("type")->as_string());
        const auto read = [&](const json::Value& value, const std::string& where) {
            auto parsed = value_of(value, names);
            if (!parsed) {
                errors.push_back({where, parsed.error().message});
            } else if (parsed.value().node >= 0) {
                reads[index].push_back(parsed.value().node);
            }
        };
        std::vector<std::string> keys{"type"};
        for (std::size_t p = 0; p < kind.pin_count; ++p) {
            keys.emplace_back(kind.pins[p]);
        }
        for (const std::string_view setting : settings_of(kind.type)) {
            keys.emplace_back(setting);
        }
        for (const auto& [key, value] : node.as_object()) {
            std::string where = here;
            where += '/';
            where += key;
            if (std::ranges::find(keys, key) == keys.end()) {
                errors.push_back({where, "a " + std::string(kind.name) + " node has no \"" + key +
                                             "\"" + did_you_mean(key, keys)});
                continue;
            }
            if (key == "type") {
                continue;
            }
            if (key == "inputs") {
                if (!value.is_array() || value.as_array().empty()) {
                    errors.push_back({where, "expected a list of what it takes"});
                    continue;
                }
                for (std::size_t i = 0; i < value.as_array().size(); ++i) {
                    read(value.as_array()[i], where + "/" + std::to_string(i));
                }
            } else if (key == "seed") {
                if (!value.is_number() || value.as_double() < 0 ||
                    value.as_double() > 4294967295.0 ||
                    std::floor(value.as_double()) != value.as_double()) {
                    errors.push_back({where, "expected a whole number from 0 to 4294967295"});
                }
            } else if (key == "duration") {
                if (!value.is_number()) {
                    errors.push_back({where, "expected seconds; below 0 follows gate"});
                }
            } else if (key == "max_time") {
                if (!value.is_number() || value.as_double() <= 0 ||
                    value.as_double() > static_cast<double>(kMaxGraphDelay)) {
                    errors.push_back({where, "expected seconds above 0, at most " +
                                                 std::to_string(static_cast<int>(kMaxGraphDelay))});
                }
            } else if (key == "loop") {
                if (!value.is_bool()) {
                    errors.push_back({where, "expected true or false"});
                }
            } else if (key == "stream") {
                if (!value.is_string() || !is_project_path(value.as_string()) ||
                    !is_sound_path(value.as_string())) {
                    errors.push_back({where, "expected a .wav, .ogg or .mp3 file in the project"});
                }
            } else {
                read(value, where);
            }
        }
        if (is_list(kind.type) && node.find("inputs") == nullptr) {
            errors.push_back({here, "a " + std::string(kind.name) + " node needs inputs"});
        }
        if (kind.type == GraphNodeType::Wave && node.find("stream") == nullptr) {
            errors.push_back({here, "a wave node needs a stream"});
        }
        ++index;
    }
    const auto [left, right] = outputs_of(graph);
    if (left == nullptr || right == nullptr) {
        errors.push_back({at + "/output", R"(an output object needs "left" and "right")"});
    } else {
        const bool sides = graph.find("output")->is_object();
        for (const auto& [value, where] : {std::pair{left, sides ? "/output/left" : "/output"},
                                           std::pair{sides ? right : nullptr, "/output/right"}}) {
            if (value == nullptr) {
                continue;
            }
            if (auto parsed = value_of(*value, names); !parsed) {
                errors.push_back({at + where, parsed.error().message});
            }
        }
        if (sides && graph.find("output")->as_object().size() != 2) {
            errors.push_back({at + "/output", R"(an output object has only "left" and "right")"});
        }
    }
    std::vector<int> state(nodes.size(), 0);
    std::vector<int> path;
    bool round = false;
    const auto visit = [&](auto&& self, int node) -> void {
        if (round || state[static_cast<std::size_t>(node)] == 2) {
            return;
        }
        if (state[static_cast<std::size_t>(node)] == 1) {
            std::string through;
            const auto start = std::ranges::find(path, node);
            for (auto it = start; it != path.end(); ++it) {
                through += "\"" + names.nodes[static_cast<std::size_t>(*it)] + "\" reads ";
            }
            errors.push_back({at + "/nodes/" + names.nodes[static_cast<std::size_t>(node)],
                              "the nodes read each other round: " + through + "\"" +
                                  names.nodes[static_cast<std::size_t>(node)] + "\""});
            round = true;
            return;
        }
        state[static_cast<std::size_t>(node)] = 1;
        path.push_back(node);
        for (const int next : reads[static_cast<std::size_t>(node)]) {
            self(self, next);
        }
        path.pop_back();
        state[static_cast<std::size_t>(node)] = 2;
    };
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        visit(visit, static_cast<int>(i));
    }
    return errors;
}

SoundGraph parse_sound_graph(const json::Value& graph) {
    SoundGraph out;
    const Names names = names_of(graph);
    if (const json::Value* inputs = graph.find("inputs"); inputs != nullptr) {
        for (const auto& [name, value] : inputs->as_object()) {
            out.inputs.push_back(name);
            out.defaults.push_back(static_cast<float>(value.as_double()));
        }
    }
    const auto value = [&](const json::Value& json) {
        auto parsed = value_of(json, names);
        return parsed ? parsed.value() : GraphValue{};
    };
    std::vector<GraphNode> by_name;
    for (const auto& [name, node] : graph.find("nodes")->as_object()) {
        GraphNode made;
        made.name = name;
        const GraphNodeKind& kind = *kind_named(node.find("type")->as_string());
        made.type = kind.type;
        for (std::size_t p = 0; p < kind.pin_count; ++p) {
            const json::Value* pin = node.find(kind.pins[p]);
            made.pins[p] = pin != nullptr ? value(*pin) : GraphValue{.constant = kind.defaults[p]};
        }
        if (const json::Value* inputs = node.find("inputs"); inputs != nullptr) {
            for (const json::Value& each : inputs->as_array()) {
                made.inputs.push_back(value(each));
            }
        }
        if (const json::Value* seed = node.find("seed"); seed != nullptr) {
            made.seed = static_cast<std::uint32_t>(seed->as_double());
        }
        if (const json::Value* duration = node.find("duration"); duration != nullptr) {
            made.duration = static_cast<float>(duration->as_double());
        }
        if (const json::Value* max_time = node.find("max_time"); max_time != nullptr) {
            made.max_time = static_cast<float>(max_time->as_double());
        }
        if (const json::Value* stream = node.find("stream"); stream != nullptr) {
            made.stream = stream->as_string();
        }
        if (const json::Value* loop = node.find("loop"); loop != nullptr) {
            made.loop = loop->as_bool();
        }
        by_name.push_back(std::move(made));
    }
    std::vector<int> order;
    std::vector<bool> done(by_name.size(), false);
    const auto visit = [&](auto&& self, int node) -> void {
        if (done[static_cast<std::size_t>(node)]) {
            return;
        }
        done[static_cast<std::size_t>(node)] = true;
        const GraphNode& made = by_name[static_cast<std::size_t>(node)];
        for (const GraphValue& pin : made.pins) {
            if (pin.node >= 0) {
                self(self, pin.node);
            }
        }
        for (const GraphValue& pin : made.inputs) {
            if (pin.node >= 0) {
                self(self, pin.node);
            }
        }
        order.push_back(node);
    };
    for (std::size_t i = 0; i < by_name.size(); ++i) {
        visit(visit, static_cast<int>(i));
    }
    std::vector<int> moved_to(by_name.size(), 0);
    for (std::size_t i = 0; i < order.size(); ++i) {
        moved_to[static_cast<std::size_t>(order[i])] = static_cast<int>(i);
    }
    const auto renumber = [&](GraphValue& pin) {
        if (pin.node >= 0) {
            pin.node = moved_to[static_cast<std::size_t>(pin.node)];
        }
    };
    for (const int i : order) {
        GraphNode made = std::move(by_name[static_cast<std::size_t>(i)]);
        for (GraphValue& pin : made.pins) {
            renumber(pin);
        }
        for (GraphValue& pin : made.inputs) {
            renumber(pin);
        }
        out.nodes.push_back(std::move(made));
    }
    const auto [left, right] = outputs_of(graph);
    out.left = value(*left);
    out.right = value(*right);
    renumber(out.left);
    renumber(out.right);
    if (const json::Value* length = graph.find("length"); length != nullptr) {
        out.length = length->as_double();
    }
    return out;
}

namespace {

constexpr double kTau = 2.0 * std::numbers::pi;

struct NodeState {
    double phase = 0.0;
    std::uint32_t random = 1;
    float level = 0.0F;
    float release_from = 0.0F;
    int stage = 4;
    bool gate = false;
    std::array<float, 5> coefficients{};
    std::array<float, 4> history{};
    std::vector<float> line;
    std::size_t write = 0;
    std::unique_ptr<Playback> playback;
    std::vector<Frame> frames;
};

class GraphPlayback final : public Playback {
public:
    GraphPlayback(std::shared_ptr<const SoundGraph> graph,
                  const std::vector<std::shared_ptr<const Stream>>& waves, int mix_rate,
                  std::uint32_t random)
        : graph_(std::move(graph)), mix_rate_(std::max(mix_rate, 1)),
          input_count_(graph_->defaults.size()),
          inputs_(std::make_unique<std::atomic<float>[]>(input_count_)),
          states_(graph_->nodes.size()),
          buffers_(graph_->nodes.size(), std::vector<float>(kGraphControlFrames, 0.0F)) {
        for (std::size_t i = 0; i < input_count_; ++i) {
            inputs_[i].store(graph_->defaults[i], std::memory_order_relaxed);
        }
        std::size_t wave = 0;
        for (std::size_t i = 0; i < graph_->nodes.size(); ++i) {
            const GraphNode& node = graph_->nodes[i];
            NodeState& state = states_[i];
            state.random = (node.seed * 0x9E3779B9U) ^ random ^ static_cast<std::uint32_t>(i + 1);
            if (state.random == 0) {
                state.random = 0x6D2B79F5U;
            }
            if (node.type == GraphNodeType::Delay) {
                state.line.assign(static_cast<std::size_t>(
                                      std::ceil(std::clamp(node.max_time, 0.001F, kMaxGraphDelay) *
                                                static_cast<float>(mix_rate_))) +
                                      1,
                                  0.0F);
            }
            if (node.type == GraphNodeType::Wave && wave < waves.size() && waves[wave] != nullptr) {
                state.frames.assign(static_cast<std::size_t>(kGraphControlFrames), Frame{});
                state.playback =
                    waves[wave]->instantiate(mix_rate_, random + static_cast<std::uint32_t>(i));
                ++wave;
            }
        }
    }

    void attach(Server& server) override {
        for (NodeState& state : states_) {
            if (state.playback != nullptr) {
                state.playback->attach(server);
            }
        }
    }

    void set_stream_async(bool enabled) override {
        for (NodeState& state : states_) {
            if (state.playback != nullptr) {
                state.playback->set_stream_async(enabled);
            }
        }
    }

    [[nodiscard]] std::size_t buffer_bytes() const override {
        std::size_t total = 0;
        for (const NodeState& state : states_) {
            if (state.playback != nullptr) {
                total += state.playback->buffer_bytes();
            }
        }
        return total;
    }

    void start(double from_seconds) override { start_impl(from_seconds, false); }
    void start_rt(double from_seconds) override { start_impl(from_seconds, true); }
    void start_impl(double from_seconds, bool from_rt) {
        const double start_time = std::max(from_seconds, 0.0);
        time_.store(start_time, std::memory_order_relaxed);
        playing_.store(graph_->length <= 0.0 || start_time < graph_->length,
                       std::memory_order_release);
        for (NodeState& state : states_) {
            state.phase = 0.0;
            state.level = 0.0F;
            state.stage = 4;
            state.gate = false;
            state.history = {};
            std::ranges::fill(state.line, 0.0F);
            if (state.playback != nullptr) {
                if (from_rt) {
                    state.playback->start_rt(from_seconds);
                } else {
                    state.playback->start(from_seconds);
                }
            }
        }
    }
    void stop() override {
        playing_.store(false, std::memory_order_release);
        for (NodeState& state : states_) {
            if (state.playback != nullptr) {
                state.playback->stop();
            }
        }
    }
    [[nodiscard]] bool is_playing() const override {
        return playing_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_ready() const override {
        if (!playing_.load(std::memory_order_acquire)) {
            return false;
        }
        for (std::size_t i = 0; i < states_.size() && i < graph_->nodes.size(); ++i) {
            if (graph_->nodes[i].type == GraphNodeType::Wave &&
                (states_[i].playback == nullptr || !states_[i].playback->is_ready())) {
                return false;
            }
        }
        return true;
    }
    [[nodiscard]] bool is_failed() const override {
        if (!playing_.load(std::memory_order_acquire)) {
            return true;
        }
        for (std::size_t i = 0; i < states_.size() && i < graph_->nodes.size(); ++i) {
            if (graph_->nodes[i].type == GraphNodeType::Wave &&
                (states_[i].playback == nullptr || states_[i].playback->is_failed())) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] double position() const override { return time_.load(std::memory_order_relaxed); }

    void set_parameter(std::string_view name, const json::Value& value) override {
        const auto found = std::ranges::find(graph_->inputs, name);
        if (found == graph_->inputs.end()) {
            return;
        }
        const auto i = static_cast<std::size_t>(found - graph_->inputs.begin());
        if (i >= input_count_) {
            return;
        }
        if (value.is_number()) {
            inputs_[i].store(static_cast<float>(value.as_double()), std::memory_order_relaxed);
        } else if (value.is_bool()) {
            inputs_[i].store(value.as_bool() ? 1.0F : 0.0F, std::memory_order_relaxed);
        }
    }
    [[nodiscard]] json::Value parameter(std::string_view name) const override {
        const auto found = std::ranges::find(graph_->inputs, name);
        if (found == graph_->inputs.end()) {
            return {};
        }
        const auto i = static_cast<std::size_t>(found - graph_->inputs.begin());
        if (i >= input_count_) {
            return {};
        }
        return static_cast<double>(inputs_[i].load(std::memory_order_relaxed));
    }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        int made = 0;
        double time = time_.load(std::memory_order_relaxed);
        while (made < frames && playing_.load(std::memory_order_acquire)) {
            int count = std::min(frames - made, kGraphControlFrames);
            if (graph_->length > 0.0) {
                const double left = (graph_->length - time) * static_cast<double>(mix_rate_) /
                                    std::max(static_cast<double>(rate_scale), 1e-6);
                count = std::min(count, std::max(1, static_cast<int>(std::ceil(left))));
            }
            run(count, rate_scale);
            for (int f = 0; f < count; ++f) {
                buffer[made + f] = {value(graph_->left, f), value(graph_->right, f)};
            }
            made += count;
            time += static_cast<double>(count) * static_cast<double>(rate_scale) /
                    static_cast<double>(mix_rate_);
            time_.store(time, std::memory_order_relaxed);
            if (graph_->length > 0.0 && time >= graph_->length - 1e-9) {
                playing_.store(false, std::memory_order_release);
            }
        }
        for (int f = made; f < frames; ++f) {
            buffer[f] = {};
        }
        return made;
    }

private:
    [[nodiscard]] float value(const GraphValue& pin, int frame) const {
        if (pin.node >= 0) {
            return buffers_[static_cast<std::size_t>(pin.node)][static_cast<std::size_t>(frame)];
        }
        if (pin.input >= 0 && static_cast<std::size_t>(pin.input) < input_count_) {
            return inputs_[static_cast<std::size_t>(pin.input)].load(std::memory_order_relaxed);
        }
        return pin.constant;
    }

    static float next_random(NodeState& state) {
        std::uint32_t x = state.random;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        state.random = x;
        return (static_cast<float>(x) / 4294967295.0F * 2.0F) - 1.0F;
    }

    void filter_coefficients(NodeState& state, GraphNodeType type, float cutoff, float q) const {
        const double nyquist = static_cast<double>(mix_rate_) * 0.5;
        const double w0 = kTau * std::clamp(static_cast<double>(cutoff), 1.0, nyquist * 0.99) /
                          static_cast<double>(mix_rate_);
        const double cosine = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * std::max(static_cast<double>(q), 0.05));
        double b0 = 0.0;
        double b1 = 0.0;
        double b2 = 0.0;
        if (type == GraphNodeType::LowPass) {
            b0 = (1.0 - cosine) * 0.5;
            b1 = 1.0 - cosine;
            b2 = b0;
        } else if (type == GraphNodeType::HighPass) {
            b0 = (1.0 + cosine) * 0.5;
            b1 = -(1.0 + cosine);
            b2 = b0;
        } else {
            b0 = alpha;
            b2 = -alpha;
        }
        const double a0 = 1.0 + alpha;
        state.coefficients = {static_cast<float>(b0 / a0), static_cast<float>(b1 / a0),
                              static_cast<float>(b2 / a0), static_cast<float>(-2.0 * cosine / a0),
                              static_cast<float>((1.0 - alpha) / a0)};
    }

    void run(int count, float rate_scale) {
        const double step = static_cast<double>(rate_scale) / static_cast<double>(mix_rate_);
        const auto seconds = static_cast<float>(step);
        for (std::size_t i = 0; i < graph_->nodes.size(); ++i) {
            const GraphNode& node = graph_->nodes[i];
            NodeState& state = states_[i];
            std::vector<float>& out = buffers_[i];
            const auto pin = [&](std::size_t p, int f) { return value(node.pins[p], f); };
            switch (node.type) {
            case GraphNodeType::Sine:
            case GraphNodeType::Saw:
            case GraphNodeType::Square:
            case GraphNodeType::Triangle:
                for (int f = 0; f < count; ++f) {
                    double p = state.phase + static_cast<double>(pin(3, f));
                    p -= std::floor(p);
                    float wave = 0.0F;
                    switch (node.type) {
                    case GraphNodeType::Sine:
                        wave = static_cast<float>(std::sin(kTau * p));
                        break;
                    case GraphNodeType::Saw:
                        wave = static_cast<float>((2.0 * p) - 1.0);
                        break;
                    case GraphNodeType::Square:
                        wave = p < static_cast<double>(pin(4, f)) ? 1.0F : -1.0F;
                        break;
                    default:
                        wave = static_cast<float>((4.0 * std::abs(p - 0.5)) - 1.0);
                        break;
                    }
                    out[static_cast<std::size_t>(f)] = pin(2, f) + (pin(1, f) * wave);
                    state.phase += static_cast<double>(pin(0, f)) * step;
                    state.phase -= std::floor(state.phase);
                }
                break;
            case GraphNodeType::Noise:
                for (int f = 0; f < count; ++f) {
                    out[static_cast<std::size_t>(f)] = pin(1, f) + (pin(0, f) * next_random(state));
                }
                break;
            case GraphNodeType::Envelope:
                for (int f = 0; f < count; ++f) {
                    const double at = time_ + (static_cast<double>(f) * step);
                    const bool gate =
                        node.duration >= 0.0F
                            ? at < static_cast<double>(node.duration) && pin(0, f) > 0.5F
                            : pin(0, f) > 0.5F;
                    if (gate && !state.gate) {
                        state.stage = 0;
                    } else if (!gate && state.gate) {
                        state.stage = 3;
                        state.release_from = state.level;
                    }
                    state.gate = gate;
                    const float sustain = std::clamp(pin(3, f), 0.0F, 1.0F);
                    const auto rate = [&](float length) {
                        return length > 0.0F ? seconds / length : 1.0F;
                    };
                    switch (state.stage) {
                    case 0:
                        state.level += rate(pin(1, f));
                        if (state.level >= 1.0F) {
                            state.level = 1.0F;
                            state.stage = 1;
                        }
                        break;
                    case 1:
                        state.level -= (1.0F - sustain) * rate(pin(2, f));
                        if (state.level <= sustain) {
                            state.level = sustain;
                            state.stage = 2;
                        }
                        break;
                    case 2:
                        state.level = sustain;
                        break;
                    case 3:
                        state.level -= state.release_from * rate(pin(4, f));
                        if (state.level <= 0.0F) {
                            state.level = 0.0F;
                            state.stage = 4;
                        }
                        break;
                    default:
                        state.level = 0.0F;
                        break;
                    }
                    out[static_cast<std::size_t>(f)] = state.level;
                }
                break;
            case GraphNodeType::Add:
            case GraphNodeType::Multiply: {
                const bool sum = node.type == GraphNodeType::Add;
                for (int f = 0; f < count; ++f) {
                    float total = sum ? 0.0F : 1.0F;
                    for (const GraphValue& each : node.inputs) {
                        total = sum ? total + value(each, f) : total * value(each, f);
                    }
                    out[static_cast<std::size_t>(f)] = total;
                }
                break;
            }
            case GraphNodeType::LowPass:
            case GraphNodeType::HighPass:
            case GraphNodeType::BandPass: {
                filter_coefficients(state, node.type, pin(1, 0), pin(2, 0));
                const auto& c = state.coefficients;
                auto& h = state.history;
                for (int f = 0; f < count; ++f) {
                    const float x = pin(0, f);
                    const float y =
                        (c[0] * x) + (c[1] * h[0]) + (c[2] * h[1]) - (c[3] * h[2]) - (c[4] * h[3]);
                    h = {x, h[0], std::isfinite(y) ? y : 0.0F, h[2]};
                    out[static_cast<std::size_t>(f)] = h[2];
                }
                break;
            }
            case GraphNodeType::Delay: {
                const std::size_t size = state.line.size();
                const auto behind = static_cast<std::size_t>(
                    std::clamp(static_cast<double>(pin(1, 0)) * static_cast<double>(mix_rate_), 1.0,
                               static_cast<double>(size - 1)));
                for (int f = 0; f < count; ++f) {
                    const float x = pin(0, f);
                    const float echo = state.line[(state.write + size - behind) % size];
                    const float mixed = std::clamp(pin(3, f), 0.0F, 1.0F);
                    state.line[state.write] = x + (echo * std::clamp(pin(2, f), -0.99F, 0.99F));
                    state.write = (state.write + 1) % size;
                    out[static_cast<std::size_t>(f)] = (x * (1.0F - mixed)) + (echo * mixed);
                }
                break;
            }
            case GraphNodeType::Wave: {
                std::fill_n(out.begin(), count, 0.0F);
                if (state.playback == nullptr ||
                    (!state.playback->is_playing() && !state.playback->is_ready())) {
                    break;
                }
                const float pitch = std::max(pin(0, 0), 0.0F) * rate_scale;
                const int played = state.playback->mix(state.frames.data(), pitch, count);
                for (int f = 0; f < played; ++f) {
                    const Frame& frame = state.frames[static_cast<std::size_t>(f)];
                    out[static_cast<std::size_t>(f)] = (frame.left + frame.right) * 0.5F;
                }
                break;
            }
            }
        }
    }

    std::shared_ptr<const SoundGraph> graph_;
    int mix_rate_;
    std::size_t input_count_ = 0;
    std::unique_ptr<std::atomic<float>[]> inputs_;
    std::vector<NodeState> states_;
    std::vector<std::vector<float>> buffers_;
    std::atomic<double> time_{0.0};
    std::atomic<bool> playing_{false};
};

class GraphStream final : public Stream {
public:
    GraphStream(std::shared_ptr<const SoundGraph> graph,
                std::vector<std::shared_ptr<const Stream>> waves)
        : graph_(std::move(graph)), waves_(std::move(waves)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        return std::make_unique<GraphPlayback>(graph_, waves_, mix_rate, random);
    }
    [[nodiscard]] double length() const override { return graph_->length; }

private:
    std::shared_ptr<const SoundGraph> graph_;
    std::vector<std::shared_ptr<const Stream>> waves_;
};

}

std::shared_ptr<const Stream> graph_stream(std::shared_ptr<const SoundGraph> graph,
                                           std::vector<std::shared_ptr<const Stream>> waves) {
    return std::make_shared<GraphStream>(std::move(graph), std::move(waves));
}

std::vector<Frame> render_stream(const Stream& stream, int mix_rate, double seconds,
                                 const std::map<std::string, json::Value>& parameters,
                                 std::uint32_t random) {
    std::vector<Frame> out;
    const auto playback = stream.instantiate(mix_rate, random);
    for (const auto& [name, value] : parameters) {
        playback->set_parameter(name, value);
    }
    playback->start(0.0);
    const auto total = static_cast<std::size_t>(std::max(seconds, 0.0) * mix_rate);
    out.resize(total);
    std::size_t made = 0;
    while (made < total && playback->is_playing()) {
        const int count = static_cast<int>(std::min<std::size_t>(total - made, 1024));
        const int played = playback->mix(out.data() + made, 1.0F, count);
        made += static_cast<std::size_t>(played);
        if (played < count) {
            break;
        }
    }
    out.resize(made);
    return out;
}

}
