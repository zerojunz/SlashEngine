// The mixer: each mix step over each speaker pair, the playback list's states and
// lookahead fade, and the bus setters. mix() runs on the game's thread, once per tick, so the
// same ticks make the same sound.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "filter.hpp"

#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/core/log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace slash::audio {

namespace {

constexpr int kBufferSize = Server::kMixStep;
constexpr int kLookahead = 64;
constexpr std::size_t kMaxBusesPerPlayback = 6;
constexpr float kPeakOffset = 1e-10F;
constexpr float kMinPeakDb = -200.0F;
constexpr float kChannelDisableThresholdDb = -60.0F;
constexpr double kChannelDisableTime = 2.0;
constexpr double kInputBufferSeconds = 1.0;

Frame operator*(Frame a, Frame b) {
    return {a.left * b.left, a.right * b.right};
}
Frame operator*(Frame a, float s) {
    return {a.left * s, a.right * s};
}
Frame operator+(Frame a, Frame b) {
    return {a.left + b.left, a.right + b.right};
}

constexpr std::array<std::pair<std::string_view, SpeakerMode>, 4> kSpeakerModes{{
    {"stereo", SpeakerMode::Stereo},
    {"surround_31", SpeakerMode::Surround31},
    {"surround_51", SpeakerMode::Surround51},
    {"surround_71", SpeakerMode::Surround71},
}};

}

int channel_count(SpeakerMode mode) {
    switch (mode) {
    case SpeakerMode::Stereo:
        return 1;
    case SpeakerMode::Surround31:
        return 2;
    case SpeakerMode::Surround51:
        return 3;
    case SpeakerMode::Surround71:
        return 4;
    }
    return 1;
}

std::string_view speaker_mode_name(SpeakerMode mode) {
    for (const auto& [name, each] : kSpeakerModes) {
        if (each == mode) {
            return name;
        }
    }
    return "stereo";
}

std::optional<SpeakerMode> parse_speaker_mode(std::string_view name) {
    for (const auto& [each, mode] : kSpeakerModes) {
        if (each == name) {
            return mode;
        }
    }
    return std::nullopt;
}

SpeakerMode speaker_mode_for_channels(int channels) {
    constexpr int k51 = 6;
    constexpr int k71 = 8;
    if (channels >= k71) {
        return SpeakerMode::Surround71;
    }
    return channels >= k51 ? SpeakerMode::Surround51 : SpeakerMode::Stereo;
}

std::vector<Frame> downmix_stereo(std::span<const Frame> frames, int pairs) {
    constexpr float kMinus3Db = 0.70710678F;
    const auto cs = static_cast<std::size_t>(std::max(pairs, 1));
    std::vector<Frame> out(frames.size() / cs);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Frame* frame = &frames[i * cs];
        Frame mixed = frame[0];
        if (cs > 1) {
            mixed.left += kMinus3Db * frame[1].left;
            mixed.right += kMinus3Db * frame[1].left;
        }
        for (std::size_t k = 2; k < cs; ++k) {
            mixed.left += kMinus3Db * frame[k].left;
            mixed.right += kMinus3Db * frame[k].right;
        }
        out[i] = mixed;
    }
    return out;
}

struct Server::Impl final : MixContext {
    struct Effect {
        std::string type;
        bool enabled = true;
    };

    struct Channel {
        std::vector<Frame> buffer = std::vector<Frame>(kBufferSize);
        std::vector<std::unique_ptr<EffectInstance>> effect_instances;
        bool used = false;
        bool active = false;
        Frame peak{kMinPeakDb, kMinPeakDb};
        std::uint64_t last_mix_with_audio = 0;
    };

    struct Bus {
        std::string name;
        std::string send;
        float volume_db = 0.0F;
        bool solo = false;
        bool mute = false;
        bool bypass = false;
        bool soloed = false;
        int index_cache = 0;
        int send_index = -1;
        std::vector<Effect> effects;
        std::vector<Channel> channels;
    };

    struct BusTarget {
        int bus_index = 0;
        Volumes volume{};
    };

    struct FixedBusList {
        std::array<BusTarget, kMaxBusesPerPlayback> items{};
        std::size_t count = 0;
    };

    static const BusTarget* find_bus_target(const FixedBusList& list, int bus_index) {
        for (std::size_t i = 0; i < list.count; ++i) {
            if (list.items[i].bus_index == bus_index) {
                return &list.items[i];
            }
        }
        return nullptr;
    }

    enum class State : std::uint8_t {
        Playing,
        Paused,
        FadeOutToPause,
        FadeOutToDeletion,
        AwaitingDeletion
    };

    struct Node {
        PlaybackId id = 0;
        std::unique_ptr<Playback> playback;
        State state = State::Playing;
        FixedBusList buses{};
        FixedBusList prev{};
        std::array<std::string, kMaxBusesPerPlayback> bus_names{};
        float pitch_scale = 1.0F;
        float highshelf_gain = 0.0F;
        float attenuation_cutoff_hz = 0.0F;
        std::array<Filter::Processor, 2 * static_cast<std::size_t>(kMaxChannels)> filter_process{};
        std::array<Frame, kLookahead> lookahead{};
    };

    Impl(int rate, int channel_count)
        : rate_(rate), channels(channel_count),
          channel_disable_frames(static_cast<std::uint64_t>(kChannelDisableTime * rate)) {}

    [[nodiscard]] int mix_rate() const override { return rate_; }

    Frame* bus_buffer(std::string_view name, int channel) override {
        return channel_mix_buffer(find_bus(name), std::clamp(channel, 0, channels - 1));
    }

    [[nodiscard]] int find_bus(std::string_view name) const {
        for (const auto& bus : buses) {
            if (bus->name == name) {
                return bus->index_cache;
            }
        }
        return 0;
    }

    [[nodiscard]] const Bus* bus_named(std::string_view name) const {
        for (const auto& bus : buses) {
            if (bus->name == name) {
                return bus.get();
            }
        }
        return nullptr;
    }

    Frame* channel_mix_buffer(int index, int channel) {
        Channel& out =
            buses[static_cast<std::size_t>(index)]->channels[static_cast<std::size_t>(channel)];
        if (!out.used) {
            out.used = true;
            out.active = true;
            out.last_mix_with_audio = mix_frames;
            std::ranges::fill(out.buffer, Frame{});
        }
        return out.buffer.data();
    }

    Node* find(PlaybackId id) {
        const auto it = std::ranges::find(playbacks, id, &Node::id);
        return it != playbacks.end() ? &*it : nullptr;
    }
    [[nodiscard]] const Node* find(PlaybackId id) const {
        const auto it = std::ranges::find(playbacks, id, &Node::id);
        return it != playbacks.end() ? &*it : nullptr;
    }

    void mix_step_for_channel(Frame* out, const Frame* source, Frame vol_start, Frame vol_final,
                              Node& node, int channel) const {
        if (node.highshelf_gain != 0.0F) {
            Filter filter;
            filter.set_mode(Filter::Mode::HighShelf);
            filter.set_sampling_rate(static_cast<float>(rate_));
            filter.set_cutoff(node.attenuation_cutoff_hz);
            filter.set_resonance(1);
            filter.set_stages(1);
            filter.set_gain(node.highshelf_gain);
            const bool is_just_started = vol_start.left == 0 && vol_start.right == 0;
            Filter::Processor& processor_l =
                node.filter_process.at(static_cast<std::size_t>(channel) * 2);
            Filter::Processor& processor_r =
                node.filter_process.at((static_cast<std::size_t>(channel) * 2) + 1);
            processor_l.set_filter(&filter, is_just_started);
            processor_l.update_coeffs(kBufferSize);
            processor_r.set_filter(&filter, is_just_started);
            processor_r.update_coeffs(kBufferSize);
            for (int frame_idx = 0; frame_idx < kBufferSize; ++frame_idx) {
                const float lerp_param =
                    static_cast<float>(frame_idx) / static_cast<float>(kBufferSize);
                const Frame vol =
                    vol_final * lerp_param + Frame{1 - lerp_param, 1 - lerp_param} * vol_start;
                Frame mixed = vol * source[frame_idx];
                processor_l.process_one_interp(mixed.left);
                processor_r.process_one_interp(mixed.right);
                out[frame_idx] = out[frame_idx] + mixed;
            }
            return;
        }
        for (int frame_idx = 0; frame_idx < kBufferSize; ++frame_idx) {
            const float lerp_param =
                static_cast<float>(frame_idx) / static_cast<float>(kBufferSize);
            out[frame_idx] = out[frame_idx] + (vol_final * lerp_param +
                                               Frame{1 - lerp_param, 1 - lerp_param} * vol_start) *
                                                  source[frame_idx];
        }
    }

    void mix_step(const BusListener& listener) {
        bool solo_mode = false;
        for (std::size_t i = 0; i < buses.size(); ++i) {
            Bus* bus = buses[i].get();
            bus->index_cache = static_cast<int>(i);
            for (Channel& channel : bus->channels) {
                channel.used = false;
            }
            if (!bus->solo) {
                bus->soloed = false;
                continue;
            }
            solo_mode = true;
            bus->soloed = true;
            while (bus != nullptr) {
                if (bus != buses[0].get()) {
                    const int target = bus->send_index >= 0 && bus->send_index < bus->index_cache
                                           ? bus->send_index
                                           : 0;
                    bus = buses[static_cast<std::size_t>(target)].get();
                    bus->soloed = true;
                } else {
                    bus = nullptr;
                }
            }
        }

        for (auto it = playbacks.begin(); it != playbacks.end();) {
            Node& node = *it;
            if (node.state == State::Paused) {
                ++it;
                continue;
            }
            const bool fading_out =
                node.state == State::FadeOutToDeletion || node.state == State::FadeOutToPause;
            Frame* buf = mix_buffer.data();
            std::ranges::copy(node.lookahead, buf);
            const int mixed = node.playback->mix(&buf[kLookahead], node.pitch_scale, kBufferSize);
            if (mixed != kBufferSize) {
                constexpr float kFadeoutBase = 0.94F;
                float fadeout = 1;
                for (int idx = std::max(mixed, 0); idx < kBufferSize; ++idx) {
                    fadeout *= kFadeoutBase;
                    buf[idx] = buf[idx] * fadeout;
                }
                node.state = State::AwaitingDeletion;
            } else {
                std::copy(buf + kBufferSize, buf + kBufferSize + kLookahead,
                          node.lookahead.begin());
            }

            FixedBusList details = node.buses;
            for (std::size_t t = 0; t < details.count; ++t) {
                BusTarget& target = details.items[t];
                const BusTarget* was = find_bus_target(node.prev, target.bus_index);
                for (int k = 0; k < channels; ++k) {
                    Frame* channel = channel_mix_buffer(target.bus_index, k);
                    Frame& volume = target.volume.at(static_cast<std::size_t>(k));
                    if (fading_out) {
                        volume = {};
                    }
                    const Frame start =
                        was != nullptr ? was->volume.at(static_cast<std::size_t>(k)) : volume;
                    mix_step_for_channel(channel, buf, start, volume, node, k);
                }
            }
            for (std::size_t p = 0; p < node.prev.count; ++p) {
                const BusTarget& left = node.prev.items[p];
                if (find_bus_target(details, left.bus_index) != nullptr) {
                    continue;
                }
                for (int k = 0; k < channels; ++k) {
                    Frame* channel = channel_mix_buffer(left.bus_index, k);
                    mix_step_for_channel(channel, buf, left.volume.at(static_cast<std::size_t>(k)),
                                         {}, node, k);
                }
            }
            node.prev = details;

            switch (node.state) {
            case State::AwaitingDeletion:
            case State::FadeOutToDeletion:
                it = playbacks.erase(it);
                continue;
            case State::FadeOutToPause:
                node.state = State::Paused;
                break;
            case State::Playing:
            case State::Paused:
                break;
            }
            ++it;
        }

        for (int i = static_cast<int>(buses.size()) - 1; i >= 0; --i) {
            Bus& bus = *buses[static_cast<std::size_t>(i)];
            for (Channel& channel : bus.channels) {
                if (channel.active && !channel.used) {
                    std::ranges::fill(channel.buffer, Frame{});
                }
            }
            if (!bus.bypass) {
                for (std::size_t j = 0; j < bus.effects.size(); ++j) {
                    if (!bus.effects[j].enabled) {
                        continue;
                    }
                    for (std::size_t k = 0; k < bus.channels.size(); ++k) {
                        Channel& channel = bus.channels[k];
                        EffectInstance* effect = channel.effect_instances[j].get();
                        if (effect == nullptr || !(channel.active || effect->process_silence())) {
                            continue;
                        }
                        effect->process(channel.buffer.data(), temp_buffer[k].data(), kBufferSize);
                        std::swap(channel.buffer, temp_buffer[k]);
                    }
                }
            }

            Bus* send = nullptr;
            if (i > 0) {
                const int target =
                    bus.send_index >= 0 && bus.send_index < bus.index_cache ? bus.send_index : 0;
                send = buses[static_cast<std::size_t>(target)].get();
            }

            float volume = db_to_linear(bus.volume_db);
            if (solo_mode ? !bus.soloed : bus.mute) {
                volume = 0.0F;
            }
            for (int k = 0; k < static_cast<int>(bus.channels.size()); ++k) {
                Channel& channel = bus.channels[static_cast<std::size_t>(k)];
                if (!channel.active) {
                    channel.peak = {kMinPeakDb, kMinPeakDb};
                    if (listener) {
                        listener(i, k, {});
                    }
                    continue;
                }
                Frame peak{};
                for (Frame& frame : channel.buffer) {
                    frame = frame * volume;
                    peak.left = std::max(peak.left, std::abs(frame.left));
                    peak.right = std::max(peak.right, std::abs(frame.right));
                }
                channel.peak = {linear_to_db(peak.left + kPeakOffset),
                                linear_to_db(peak.right + kPeakOffset)};
                if (!channel.used) {
                    if (std::max(peak.right, peak.left) > channel_disable_threshold) {
                        channel.last_mix_with_audio = mix_frames;
                    } else if (mix_frames - channel.last_mix_with_audio > channel_disable_frames) {
                        channel.active = false;
                        if (listener) {
                            listener(i, k, {});
                        }
                        continue;
                    }
                }
                if (listener) {
                    listener(i, k, channel.buffer);
                }
                if (send != nullptr) {
                    Frame* target = channel_mix_buffer(send->index_cache, k);
                    for (int j = 0; j < kBufferSize; ++j) {
                        target[j] = target[j] + channel.buffer[static_cast<std::size_t>(j)];
                    }
                }
            }
        }
        mix_frames += kBufferSize;
        to_mix = kBufferSize;
    }

    void update_bus_effects(Bus& bus, const BusSettings& settings) {
        bus.effects.clear();
        bus.channels.clear();
        bus.channels.resize(static_cast<std::size_t>(channels));
        for (const EffectSlot& slot : settings.effects) {
            bus.effects.push_back({slot.type, slot.enabled});
            for (int k = 0; k < channels; ++k) {
                auto instance = make_effect(slot, *this, k);
                if (!instance) {
                    if (k == 0) {
                        log::warn("an audio effect can't run",
                                  {{"bus", bus.name},
                                   {"type", slot.type},
                                   {"error", instance.error().message}});
                    }
                    bus.channels[static_cast<std::size_t>(k)].effect_instances.emplace_back();
                    continue;
                }
                bus.channels[static_cast<std::size_t>(k)].effect_instances.push_back(
                    std::move(instance).value());
            }
        }
    }

    std::unique_ptr<Bus> make_bus(const BusSettings& settings, bool master) {
        auto bus = std::make_unique<Bus>();
        bus->name = master ? "Master" : settings.name;
        bus->send = settings.send;
        bus->volume_db = settings.volume_db;
        bus->solo = settings.solo;
        bus->mute = settings.mute;
        bus->bypass = settings.bypass_effects;
        update_bus_effects(*bus, settings);
        return bus;
    }

    int rate_;
    int channels;
    std::vector<std::unique_ptr<Bus>> buses;
    std::vector<Node> playbacks;
    std::vector<Frame> mix_buffer = std::vector<Frame>(kBufferSize + kLookahead);
    std::array<std::vector<Frame>, kMaxChannels> temp_buffer{
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize),
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize)};
    int to_mix = 0;
    std::uint64_t mix_frames = 0;
    std::uint64_t channel_disable_frames;
    float channel_disable_threshold = db_to_linear(kChannelDisableThresholdDb);
    PlaybackId next_id = 1;
};

Server::Server(int mix_rate, SpeakerMode speakers)
    : impl_(std::make_unique<Impl>(mix_rate, audio::channel_count(speakers))), mix_rate_(mix_rate),
      speakers_(speakers) {
    set_layout(default_bus_layout());
}

void Server::set_speaker_mode(SpeakerMode speakers) {
    if (speakers == speakers_) {
        return;
    }
    speakers_ = speakers;
    impl_->channels = audio::channel_count(speakers);
    for (std::size_t i = 0; i < impl_->buses.size(); ++i) {
        impl_->update_bus_effects(*impl_->buses[i], layout_.buses[i]);
    }
}

Server::~Server() {
    impl_->playbacks.clear();
}

void Server::set_layout(const BusLayout& layout) {
    std::vector<std::string> old_names;
    old_names.reserve(impl_->buses.size());
    for (const auto& bus : impl_->buses) {
        old_names.push_back(bus->name);
    }

    layout_ = layout.buses.empty() ? default_bus_layout() : layout;
    layout_.buses.front().name = "Master";
    impl_->buses.clear();
    for (std::size_t i = 0; i < layout_.buses.size(); ++i) {
        impl_->buses.push_back(impl_->make_bus(layout_.buses[i], i == 0));
        impl_->buses.back()->index_cache = static_cast<int>(i);
    }
    for (std::size_t i = 1; i < impl_->buses.size(); ++i) {
        Impl::Bus& bus = *impl_->buses[i];
        const Impl::Bus* named = impl_->bus_named(bus.send);
        bus.send_index =
            named == nullptr || named->index_cache >= bus.index_cache ? 0 : named->index_cache;
    }

    std::vector<int> remap(old_names.size(), 0);
    for (std::size_t i = 0; i < old_names.size(); ++i) {
        remap[i] = impl_->find_bus(old_names[i]);
    }
    for (Impl::Node& node : impl_->playbacks) {
        for (std::size_t j = 0; j < node.buses.count; ++j) {
            node.buses.items[j].bus_index = impl_->find_bus(node.bus_names[j]);
        }
        for (std::size_t j = 0; j < node.prev.count; ++j) {
            const int old_idx = node.prev.items[j].bus_index;
            node.prev.items[j].bus_index =
                old_idx >= 0 && static_cast<std::size_t>(old_idx) < remap.size()
                    ? remap[static_cast<std::size_t>(old_idx)]
                    : 0;
        }
    }
}

int Server::bus_index(std::string_view name) const {
    for (std::size_t i = 0; i < impl_->buses.size(); ++i) {
        if (impl_->buses[i]->name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Server::set_bus_volume_db(int bus, float volume_db) {
    if (bus >= 0 && bus < static_cast<int>(impl_->buses.size())) {
        impl_->buses[static_cast<std::size_t>(bus)]->volume_db = volume_db;
        layout_.buses[static_cast<std::size_t>(bus)].volume_db = volume_db;
    }
}

void Server::set_bus_mute(int bus, bool mute) {
    if (bus >= 0 && bus < static_cast<int>(impl_->buses.size())) {
        impl_->buses[static_cast<std::size_t>(bus)]->mute = mute;
        layout_.buses[static_cast<std::size_t>(bus)].mute = mute;
    }
}

void Server::set_bus_solo(int bus, bool solo) {
    if (bus >= 0 && bus < static_cast<int>(impl_->buses.size())) {
        impl_->buses[static_cast<std::size_t>(bus)]->solo = solo;
        layout_.buses[static_cast<std::size_t>(bus)].solo = solo;
    }
}

void Server::set_bus_bypass_effects(int bus, bool bypass) {
    if (bus >= 0 && bus < static_cast<int>(impl_->buses.size())) {
        impl_->buses[static_cast<std::size_t>(bus)]->bypass = bypass;
        layout_.buses[static_cast<std::size_t>(bus)].bypass_effects = bypass;
    }
}

void Server::set_bus_effect_enabled(int bus, int effect, bool enabled) {
    if (bus < 0 || bus >= static_cast<int>(impl_->buses.size())) {
        return;
    }
    BusSettings& settings = layout_.buses[static_cast<std::size_t>(bus)];
    if (effect < 0 || effect >= static_cast<int>(settings.effects.size())) {
        return;
    }
    settings.effects[static_cast<std::size_t>(effect)].enabled = enabled;
    impl_->buses[static_cast<std::size_t>(bus)]->effects[static_cast<std::size_t>(effect)].enabled =
        enabled;
}

EffectInstance* Server::effect_instance(int bus, int effect, std::string_view type, int channel) {
    if (bus < 0 || bus >= static_cast<int>(impl_->buses.size())) {
        return nullptr;
    }
    const Impl::Bus& found = *impl_->buses[static_cast<std::size_t>(bus)];
    if (effect < 0 || effect >= static_cast<int>(found.effects.size()) || channel < 0 ||
        channel >= static_cast<int>(found.channels.size())) {
        return nullptr;
    }
    if (found.effects[static_cast<std::size_t>(effect)].type != type) {
        return nullptr;
    }
    return found.channels[static_cast<std::size_t>(channel)]
        .effect_instances[static_cast<std::size_t>(effect)]
        .get();
}

Frame Server::bus_peak_db(int bus, int channel) const {
    if (bus < 0 || bus >= static_cast<int>(impl_->buses.size())) {
        return {kMinPeakDb, kMinPeakDb};
    }
    const auto& channels = impl_->buses[static_cast<std::size_t>(bus)]->channels;
    if (channel < 0 || channel >= static_cast<int>(channels.size())) {
        return {kMinPeakDb, kMinPeakDb};
    }
    return channels[static_cast<std::size_t>(channel)].peak;
}

Server::PlaybackId Server::start(std::unique_ptr<Playback> playback, std::string bus,
                                 const Volumes& volume, double from_seconds, float pitch_scale,
                                 bool paused) {
    Impl::Node node;
    node.id = impl_->next_id++;
    node.state = paused ? Impl::State::Paused : Impl::State::Playing;
    node.playback = std::move(playback);
    node.playback->attach(*this);
    node.playback->start(from_seconds);
    node.buses.count = 1;
    node.buses.items[0] = {impl_->find_bus(bus), volume};
    node.bus_names[0] = std::move(bus);
    node.pitch_scale = pitch_scale;
    impl_->playbacks.push_back(std::move(node));
    return impl_->playbacks.back().id;
}

void Server::set_channel_disable(float threshold_db, double seconds) {
    impl_->channel_disable_threshold = db_to_linear(threshold_db);
    impl_->channel_disable_frames =
        static_cast<std::uint64_t>(std::max(seconds, 0.0) * impl_->mix_rate());
}

void Server::stop(PlaybackId id) {
    Impl::Node* node = impl_->find(id);
    if (node == nullptr) {
        return;
    }
    if (!node->playback->is_playing()) {
        node->playback->stop();
    }
    if (node->state != Impl::State::AwaitingDeletion) {
        node->state = Impl::State::FadeOutToDeletion;
    }
}

void Server::set_paused(PlaybackId id, bool paused) {
    Impl::Node* node = impl_->find(id);
    if (node == nullptr) {
        return;
    }
    const Impl::State old = node->state;
    if (!paused && old == Impl::State::Playing) {
        return;
    }
    if (paused && (old == Impl::State::Paused || old == Impl::State::FadeOutToPause)) {
        return;
    }
    if (old == Impl::State::FadeOutToDeletion || old == Impl::State::AwaitingDeletion) {
        return;
    }
    node->state = paused ? Impl::State::FadeOutToPause : Impl::State::Playing;
}

void Server::set_bus_exclusive(PlaybackId id, std::string bus, const Volumes& volume) {
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->buses.count = 1;
        node->buses.items[0] = {impl_->find_bus(bus), volume};
        node->bus_names[0] = std::move(bus);
    }
}

void Server::set_bus_volumes(PlaybackId id, std::vector<BusVolume> buses) {
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        const std::size_t count = std::min(buses.size(), kMaxBusesPerPlayback);
        node->buses.count = count;
        for (std::size_t i = 0; i < count; ++i) {
            node->buses.items[i] = {impl_->find_bus(buses[i].bus), buses[i].volume};
            node->bus_names[i] = std::move(buses[i].bus);
        }
    }
}

void Server::set_highshelf(PlaybackId id, float linear_gain, float cutoff_hz) {
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->highshelf_gain = linear_gain;
        node->attenuation_cutoff_hz = cutoff_hz;
    }
}

void Server::set_pitch_scale(PlaybackId id, float pitch_scale) {
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->pitch_scale = pitch_scale;
    }
}

bool Server::is_active(PlaybackId id) const {
    const Impl::Node* node = impl_->find(id);
    return node != nullptr && node->state == Impl::State::Playing;
}

bool Server::is_paused(PlaybackId id) const {
    const Impl::Node* node = impl_->find(id);
    return node != nullptr &&
           (node->state == Impl::State::Paused || node->state == Impl::State::FadeOutToPause);
}

double Server::position(PlaybackId id) const {
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback->position() : 0.0;
}

Playback* Server::playback(PlaybackId id) {
    Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback.get() : nullptr;
}

const Playback* Server::playback(PlaybackId id) const {
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback.get() : nullptr;
}

std::size_t Server::playback_count() const {
    return impl_->playbacks.size();
}

void Server::set_input_enabled(bool enabled) {
    input_.enabled.store(enabled, std::memory_order_release);
    if (!enabled) {
        input_.game.store(false, std::memory_order_release);
    }
}

bool Server::input_active() const noexcept {
    return input_.enabled.load(std::memory_order_acquire) &&
           (input_.game.load(std::memory_order_acquire) ||
            input_.users.load(std::memory_order_acquire) > 0);
}

void Server::begin_input() {
    input_.buffer.assign(static_cast<std::size_t>(input_buffer_length_frames()), Frame{});
    input_.recorded.store(0, std::memory_order_release);
    input_.read.store(0, std::memory_order_release);
}

bool Server::set_input_active(bool active) {
    if (active == input_.game.load(std::memory_order_acquire)) {
        return true;
    }
    if (active) {
        if (!input_.enabled.load(std::memory_order_acquire)) {
            log::warn("microphone input is off; turn on audio.input_enabled in project.json");
            return false;
        }
        if (!input_active()) {
            begin_input();
        }
    }
    input_.game.store(active, std::memory_order_release);
    return true;
}

bool Server::acquire_input() {
    if (!input_.enabled.load(std::memory_order_acquire)) {
        log::warn("microphone input is off; turn on audio.input_enabled in project.json");
        return false;
    }
    if (!input_active()) {
        begin_input();
    }
    input_.users.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

void Server::release_input() {
    int current = input_.users.load(std::memory_order_relaxed);
    while (current > 0 &&
           !input_.users.compare_exchange_weak(current, current - 1, std::memory_order_acq_rel,
                                               std::memory_order_relaxed)) {
    }
}

void Server::push_input(std::span<const Frame> frames) {
    if (!input_active() || input_.buffer.empty()) {
        return;
    }
    std::uint64_t recorded = input_.recorded.load(std::memory_order_relaxed);
    const std::size_t size = input_.buffer.size();
    for (const Frame& frame : frames) {
        input_.buffer[recorded % size] = frame;
        ++recorded;
    }
    input_.recorded.store(recorded, std::memory_order_release);
}

int Server::input_frames_available() const {
    const std::uint64_t read = input_.read.load(std::memory_order_acquire);
    const std::uint64_t recorded = input_.recorded.load(std::memory_order_acquire);
    return static_cast<int>(
        std::min<std::uint64_t>(recorded >= read ? recorded - read : 0, input_.buffer.size()));
}

int Server::input_buffer_length_frames() const {
    return static_cast<int>(kInputBufferSeconds * mix_rate_);
}

std::vector<Frame> Server::input_frames(int frames) {
    if (frames < 0 || frames > input_frames_available()) {
        return {};
    }
    const std::uint64_t recorded = input_.recorded.load(std::memory_order_acquire);
    std::uint64_t read = input_.read.load(std::memory_order_relaxed);
    if (recorded > input_.buffer.size()) {
        read = std::max(read, recorded - input_.buffer.size());
    }
    std::vector<Frame> out(static_cast<std::size_t>(frames));
    for (Frame& frame : out) {
        frame = input_.buffer[read % input_.buffer.size()];
        ++read;
    }
    input_.read.store(read, std::memory_order_release);
    return out;
}

Frame Server::input_frame(std::uint64_t index) const {
    const std::uint64_t recorded = input_.recorded.load(std::memory_order_acquire);
    if (index >= recorded || input_.buffer.empty() || index + input_.buffer.size() < recorded) {
        return {};
    }
    return input_.buffer[index % input_.buffer.size()];
}

void Server::mix(std::span<Frame> out) {
    const auto cs = static_cast<std::size_t>(impl_->channels);
    const std::size_t frames = out.size() / cs;
    std::size_t done = 0;
    while (done < frames) {
        if (impl_->to_mix == 0) {
            impl_->mix_step(bus_listener_);
        }
        const auto to_copy =
            std::min<std::size_t>(static_cast<std::size_t>(impl_->to_mix), frames - done);
        const Impl::Bus& master = *impl_->buses.front();
        const std::size_t from = kBufferSize - static_cast<std::size_t>(impl_->to_mix);
        for (std::size_t k = 0; k < cs; ++k) {
            const Impl::Channel& channel = master.channels[k];
            for (std::size_t j = 0; j < to_copy; ++j) {
                Frame& dest = out[((done + j) * cs) + k];
                if (channel.active) {
                    const Frame& frame = channel.buffer[from + j];
                    dest = {std::clamp(frame.left, -1.0F, 1.0F),
                            std::clamp(frame.right, -1.0F, 1.0F)};
                } else {
                    dest = {};
                }
            }
        }
        done += to_copy;
        impl_->to_mix -= static_cast<int>(to_copy);
    }
    mixed_frames_ += frames;
}

}
