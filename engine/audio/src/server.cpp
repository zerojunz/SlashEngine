// The mixer: each mix step over each speaker pair, the playback list's states and
// lookahead fade, and the bus setters. mix() runs on the game's thread, once per tick, so the
// same ticks make the same sound.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "filter.hpp"

#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/core/log.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace slash::audio {

namespace {

#ifdef SLASH_AUDIO_TEST_HOOKS
thread_local void (*g_server_before_mix_hook)(void*) = nullptr;
thread_local void* g_server_before_mix_ctx = nullptr;
thread_local void (*g_server_before_retire_hook)(void*) = nullptr;
thread_local void* g_server_before_retire_ctx = nullptr;
thread_local void (*g_server_after_retire_hook)(void*) = nullptr;
thread_local void* g_server_after_retire_ctx = nullptr;
thread_local void (*g_server_input_active_hook)(void*) = nullptr;
thread_local void* g_server_input_active_ctx = nullptr;
#endif

constexpr int kBufferSize = Server::kMixStep;
constexpr int kLookahead = 64;
constexpr std::size_t kMaxBusesPerPlayback = 6;
constexpr std::size_t kMaxVoices = 1024;
constexpr std::size_t kCommandQueueSize = 4096;
constexpr std::size_t kEventQueueSize = 4096;
constexpr float kPeakOffset = 1e-10F;
constexpr float kMinPeakDb = -200.0F;
constexpr float kChannelDisableThresholdDb = -60.0F;
constexpr double kChannelDisableTime = 2.0;
constexpr double kInputBufferSeconds = 1.0;

constexpr std::uint64_t kInputEnabledBit = std::uint64_t{1} << 0U;
constexpr std::uint64_t kInputGameBit = std::uint64_t{1} << 1U;
constexpr unsigned kInputUsersShift = 2U;
constexpr unsigned kInputUsersBits = 16U;
constexpr std::uint64_t kInputUsersMax = (std::uint64_t{1} << kInputUsersBits) - 1U;
constexpr std::uint64_t kInputUsersMask = kInputUsersMax << kInputUsersShift;
constexpr unsigned kInputGenShift = kInputUsersShift + kInputUsersBits;
constexpr unsigned kInputGenBits = 64U - kInputGenShift;
constexpr std::uint64_t kInputGenMask = (std::uint64_t{1} << kInputGenBits) - 1U;
constexpr std::uint64_t kInputHalfRange = std::uint64_t{1} << 63U;

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

[[nodiscard]] constexpr std::uint64_t input_gen(std::uint64_t state) noexcept {
    return (state >> kInputGenShift) & kInputGenMask;
}

[[nodiscard]] constexpr std::uint64_t input_users(std::uint64_t state) noexcept {
    return (state & kInputUsersMask) >> kInputUsersShift;
}

[[nodiscard]] constexpr bool input_state_enabled(std::uint64_t state) noexcept {
    return (state & kInputEnabledBit) != 0U;
}

[[nodiscard]] constexpr bool input_state_active(std::uint64_t state) noexcept {
    return (state & (kInputGameBit | kInputUsersMask)) != 0U;
}

[[nodiscard]] constexpr std::uint64_t next_input_gen(std::uint64_t gen) noexcept {
    const std::uint64_t next = (gen + 1U) & kInputGenMask;
    return next == 0U ? 1U : next;
}

[[nodiscard]] constexpr std::uint64_t pack_input_state(std::uint64_t gen, std::uint64_t users,
                                                       bool game, bool enabled) noexcept {
    return ((gen & kInputGenMask) << kInputGenShift) |
           ((users & kInputUsersMax) << kInputUsersShift) |
           (game ? kInputGameBit : std::uint64_t{0}) |
           (enabled ? kInputEnabledBit : std::uint64_t{0});
}

[[nodiscard]] constexpr std::uint64_t modular_avail(std::uint64_t recorded,
                                                    std::uint64_t read) noexcept {
    const std::uint64_t diff = recorded - read;
    return diff < kInputHalfRange ? diff : 0U;
}

[[nodiscard]] constexpr std::uint64_t next_even_seq(std::uint64_t seq) noexcept {
    const std::uint64_t next = seq + 2U;
    return next == 0U ? 2U : next;
}

[[nodiscard]] constexpr bool seq_is_after(std::uint64_t seq, std::uint64_t cutoff) noexcept {
    if (seq == 0U) {
        return false;
    }
    const std::uint64_t diff = seq - cutoff;
    return diff != 0U && diff < kInputHalfRange;
}

inline void advance_seq_cutoff(std::atomic<std::uint64_t>& cutoff,
                               std::uint64_t candidate) noexcept {
    if (candidate == 0U) {
        return;
    }
    std::uint64_t cur = cutoff.load(std::memory_order_acquire);
    while (seq_is_after(candidate, cur)) {
        if (cutoff.compare_exchange_weak(cur, candidate, std::memory_order_acq_rel,
                                         std::memory_order_acquire)) {
            return;
        }
    }
}

struct InputHeadSnap {
    Server::InputSnapshotStatus status = Server::InputSnapshotStatus::Empty;
    std::uint64_t seq = 0;
    std::uint64_t epoch = 0;
    std::uint64_t base = 0;
    std::uint64_t cursor = 0;
};

struct InputReadSnap {
    Server::InputSnapshotStatus status = Server::InputSnapshotStatus::Empty;
    std::uint64_t seq = 0;
    std::uint64_t epoch = 0;
    std::uint64_t cursor = 0;
};

[[nodiscard]] inline InputHeadSnap
load_head_snap(const std::atomic<std::uint64_t>& seq, const std::atomic<std::uint64_t>& epoch,
               const std::atomic<std::uint64_t>& base,
               const std::atomic<std::uint64_t>& cursor) noexcept {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint64_t s1 = seq.load(std::memory_order_acquire);
        if (s1 == 0U) {
            return {.status = Server::InputSnapshotStatus::Empty};
        }
        if ((s1 & 1U) != 0U) {
            continue;
        }
        const std::uint64_t ep = epoch.load(std::memory_order_relaxed);
        const std::uint64_t bs = base.load(std::memory_order_relaxed);
        const std::uint64_t cur = cursor.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) == s1) {
            return {
                .status = Server::InputSnapshotStatus::Ok,
                .seq = s1,
                .epoch = ep,
                .base = bs,
                .cursor = cur,
            };
        }
    }
    return {.status = Server::InputSnapshotStatus::Busy};
}

inline void store_head_snap(std::atomic<std::uint64_t>& seq, std::atomic<std::uint64_t>& epoch,
                            std::atomic<std::uint64_t>& base, std::atomic<std::uint64_t>& cursor,
                            InputHeadSnap next) noexcept {
    const std::uint64_t s = seq.load(std::memory_order_relaxed);
    seq.store(s + 1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    epoch.store(next.epoch, std::memory_order_relaxed);
    base.store(next.base, std::memory_order_relaxed);
    cursor.store(next.cursor, std::memory_order_relaxed);
    seq.store(next_even_seq(s), std::memory_order_release);
}

[[nodiscard]] inline InputReadSnap
load_read_snap(const std::atomic<std::uint64_t>& seq, const std::atomic<std::uint64_t>& epoch,
               const std::atomic<std::uint64_t>& cursor) noexcept {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint64_t s1 = seq.load(std::memory_order_acquire);
        if (s1 == 0U) {
            return {.status = Server::InputSnapshotStatus::Empty};
        }
        if ((s1 & 1U) != 0U) {
            continue;
        }
        const std::uint64_t ep = epoch.load(std::memory_order_relaxed);
        const std::uint64_t cur = cursor.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) == s1) {
            return {
                .status = Server::InputSnapshotStatus::Ok,
                .seq = s1,
                .epoch = ep,
                .cursor = cur,
            };
        }
    }
    return {.status = Server::InputSnapshotStatus::Busy};
}

inline void store_read_snap(std::atomic<std::uint64_t>& seq, std::atomic<std::uint64_t>& epoch,
                            std::atomic<std::uint64_t>& cursor, InputReadSnap next) noexcept {
    const std::uint64_t s = seq.load(std::memory_order_relaxed);
    seq.store(s + 1U, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    epoch.store(next.epoch, std::memory_order_relaxed);
    cursor.store(next.cursor, std::memory_order_relaxed);
    seq.store(next_even_seq(s), std::memory_order_release);
}

[[nodiscard]] inline std::uint64_t pack_frame(Frame frame) noexcept {
    const auto left = std::bit_cast<std::uint32_t>(frame.left);
    const auto right = std::bit_cast<std::uint32_t>(frame.right);
    return (static_cast<std::uint64_t>(left) << 32U) | static_cast<std::uint64_t>(right);
}

[[nodiscard]] inline Frame unpack_frame(std::uint64_t bits) noexcept {
    return {
        std::bit_cast<float>(static_cast<std::uint32_t>(bits >> 32U)),
        std::bit_cast<float>(static_cast<std::uint32_t>(bits & 0xFFFFFFFFU)),
    };
}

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
        std::unique_ptr<SpscRing<Frame>> history_ring;
        bool used = false;
        bool active = false;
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
        std::array<std::atomic<std::uint64_t>, kMaxChannels> peak_bits{};

        Bus() {
            const std::uint64_t min_bits = pack_frame({kMinPeakDb, kMinPeakDb});
            for (auto& peak : peak_bits) {
                peak.store(min_bits, std::memory_order_relaxed);
            }
        }
    };

    struct LayoutState {
        int channels = 1;
        std::vector<std::unique_ptr<Bus>> buses;
        std::vector<RecordInstance*> record_instances;
        std::vector<int> target_bus_indices;
    };

    struct LayoutMixContext final : MixContext {
        LayoutMixContext(int rate_in, LayoutState& layout_in) : rate(rate_in), layout(layout_in) {}

        [[nodiscard]] int mix_rate() const override { return rate; }

        Frame* bus_buffer(std::string_view name, int channel) override {
            const int idx = bus_index(name);
            return bus_buffer_at(idx, channel);
        }

        Frame* bus_buffer_at(int idx, int channel) override {
            if (idx < 0 || static_cast<std::size_t>(idx) >= layout.buses.size()) {
                return nullptr;
            }
            const int ch = std::clamp(channel, 0, layout.channels - 1);
            return layout.buses[static_cast<std::size_t>(idx)]
                ->channels[static_cast<std::size_t>(ch)]
                .buffer.data();
        }

        [[nodiscard]] int bus_index(std::string_view name) const override {
            for (const auto& bus : layout.buses) {
                if (bus->name == name) {
                    return bus->index_cache;
                }
            }
            return 0;
        }

        int rate;
        LayoutState& layout;
    };

    struct BusTarget {
        std::uint32_t target_id = 0;
        int bus_index = 0;
        Volumes volume{};
    };

    struct FixedBusList {
        std::array<BusTarget, kMaxBusesPerPlayback> items{};
        std::size_t count = 0;
    };

    static const BusTarget* find_bus_target(const FixedBusList& list, std::uint32_t target_id) {
        for (std::size_t i = 0; i < list.count; ++i) {
            if (list.items[i].target_id == target_id) {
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

    enum class VoiceStatusState : std::uint8_t { Inactive, Playing, Paused };

    struct VoiceStatus {
        std::atomic<PlaybackId> id{0};
        std::atomic<std::uint8_t> state{0};
        std::atomic<double> position{0.0};
        std::atomic<bool> in_use{false};
    };

    struct VoiceShadow {
        PlaybackId id = 0;
        Playback* playback = nullptr;
    };

    enum class CommandKind : std::uint8_t {
        AddVoice,
        StopVoice,
        SetPaused,
        SetBusVolumes,
        SetHighshelf,
        SetPitchScale,
        SetBusVolumeDb,
        SetBusMute,
        SetBusSolo,
        SetBusBypass,
        SetBusEffectEnabled,
        SetChannelDisable,
        SwapLayout,
    };

    struct Command {
        CommandKind kind = CommandKind::StopVoice;
        PlaybackId id = 0;
        std::uint16_t slot = 0;
        bool flag = false;
        int index = 0;
        int sub_index = 0;
        float value_a = 0.0F;
        float value_b = 0.0F;
        std::uint64_t frames = 0;
        void* ptr = nullptr;
        FixedBusList buses{};
    };

    enum class EventKind : std::uint8_t {
        RetireVoice,
        RetireLayout,
        VoiceFinished,
    };

    struct Event {
        EventKind kind = EventKind::VoiceFinished;
        PlaybackId id = 0;
        std::uint16_t slot = 0;
        void* ptr = nullptr;
    };

    struct Node {
        PlaybackId id = 0;
        std::uint16_t slot = 0;
        std::unique_ptr<Playback> playback;
        State state = State::Playing;
        FixedBusList buses{};
        FixedBusList prev{};
        float pitch_scale = 1.0F;
        float highshelf_gain = 0.0F;
        float attenuation_cutoff_hz = 0.0F;
        std::array<Filter::Processor, 2 * static_cast<std::size_t>(kMaxChannels)> filter_process{};
        std::array<Frame, kLookahead> lookahead{};
        std::uint64_t last_reset_epoch = 0;
    };

    Impl(int rate, int channel_count)
        : rate_(rate), channels(channel_count),
          channel_disable_frames(static_cast<std::uint64_t>(kChannelDisableTime * rate)) {
        static_assert(std::is_trivially_copyable_v<Command>);
        static_assert(std::is_trivially_copyable_v<Event>);
        static_assert(std::atomic<double>::is_always_lock_free);
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
        playbacks.reserve(kMaxVoices);
        pending_retire.reserve(kMaxVoices);
        free_slots.reserve(kMaxVoices);
        for (std::size_t i = kMaxVoices; i > 0; --i) {
            free_slots.push_back(static_cast<std::uint16_t>(i - 1));
        }
    }

    ~Impl() override {
        Command cmd;
        while (command_queue.try_pop(cmd)) {
            if (cmd.kind == CommandKind::AddVoice) {
                delete static_cast<Node*>(cmd.ptr);
            } else if (cmd.kind == CommandKind::SwapLayout) {
                delete static_cast<LayoutState*>(cmd.ptr);
            }
        }
        for (Node* node : playbacks) {
            delete node;
        }
        playbacks.clear();
        for (const Event& ev : pending_retire) {
            if (ev.kind == EventKind::RetireVoice) {
                delete static_cast<Node*>(ev.ptr);
            } else if (ev.kind == EventKind::RetireLayout) {
                delete static_cast<LayoutState*>(ev.ptr);
            }
        }
        pending_retire.clear();
        Event ev;
        while (event_queue.try_pop(ev)) {
            if (ev.kind == EventKind::RetireVoice) {
                delete static_cast<Node*>(ev.ptr);
            } else if (ev.kind == EventKind::RetireLayout) {
                delete static_cast<LayoutState*>(ev.ptr);
            }
        }
        if (main_layout != nullptr && main_layout != active_layout) {
            delete main_layout;
        }
        delete active_layout;
        active_layout = nullptr;
        main_layout = nullptr;
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    [[nodiscard]] int mix_rate() const override { return rate_; }

    Frame* bus_buffer(std::string_view name, int channel) override {
        return channel_mix_buffer(find_bus(name), std::clamp(channel, 0, channels - 1));
    }

    Frame* bus_buffer_at(int bus_index, int channel) override {
        if (active_layout == nullptr || bus_index < 0 ||
            static_cast<std::size_t>(bus_index) >= active_layout->buses.size()) {
            return nullptr;
        }
        return channel_mix_buffer(bus_index, std::clamp(channel, 0, channels - 1));
    }

    [[nodiscard]] int bus_index(std::string_view name) const override {
        if (building_layout != nullptr) {
            return find_bus_in_layout(*building_layout, name);
        }
        return find_bus(name);
    }

    std::uint32_t intern_bus_name(std::string_view name) {
        for (std::size_t i = 0; i < target_names.size(); ++i) {
            if (target_names[i] == name) {
                return static_cast<std::uint32_t>(i);
            }
        }
        const auto id = static_cast<std::uint32_t>(target_names.size());
        target_names.emplace_back(name);
        return id;
    }

    [[nodiscard]] static int find_bus_in_layout(const BusLayout& layout,
                                                std::string_view name) noexcept {
        for (std::size_t i = 0; i < layout.buses.size(); ++i) {
            if (layout.buses[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return 0;
    }

    [[nodiscard]] static int find_bus_in(const LayoutState& layout, std::string_view name) {
        for (std::size_t i = 0; i < layout.buses.size(); ++i) {
            if (layout.buses[i]->name == name) {
                return static_cast<int>(i);
            }
        }
        return 0;
    }

    [[nodiscard]] int find_bus(std::string_view name) const {
        find_bus_calls.fetch_add(1, std::memory_order_relaxed);
        return active_layout != nullptr ? find_bus_in(*active_layout, name) : 0;
    }

    [[nodiscard]] static const Bus* bus_named_in(const LayoutState& layout, std::string_view name) {
        for (const auto& bus : layout.buses) {
            if (bus->name == name) {
                return bus.get();
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::uint16_t alloc_slot() {
        if (free_slots.empty()) {
            return kInvalidSlot;
        }
        const std::uint16_t slot = free_slots.back();
        free_slots.pop_back();
        return slot;
    }

    void release_slot(std::uint16_t slot) {
        if (slot < kMaxVoices) {
            voice_shadows[slot] = {};
            voice_status[slot].id.store(0, std::memory_order_release);
            voice_status[slot].state.store(static_cast<std::uint8_t>(VoiceStatusState::Inactive),
                                           std::memory_order_release);
            voice_status[slot].position.store(0.0, std::memory_order_relaxed);
            voice_status[slot].in_use.store(false, std::memory_order_release);
            free_slots.push_back(slot);
        }
    }

    [[nodiscard]] std::uint16_t find_shadow_slot(PlaybackId id) const {
        if (id == 0) {
            return kInvalidSlot;
        }
        for (std::size_t i = 0; i < kMaxVoices; ++i) {
            if (voice_shadows[i].id == id) {
                return static_cast<std::uint16_t>(i);
            }
        }
        return kInvalidSlot;
    }

    void update_voice_status(const Node& node) {
        if (node.slot >= kMaxVoices) {
            return;
        }
        VoiceStatus& st = voice_status[node.slot];
        VoiceStatusState s = VoiceStatusState::Inactive;
        if (node.state == State::Paused || node.state == State::FadeOutToPause) {
            s = VoiceStatusState::Paused;
        } else if (node.state == State::Playing) {
            s = VoiceStatusState::Playing;
        }
        st.state.store(static_cast<std::uint8_t>(s), std::memory_order_release);
        if (s != VoiceStatusState::Inactive && node.playback != nullptr) {
            st.position.store(node.playback->position(), std::memory_order_relaxed);
        }
    }

    void emit_event(const Event& ev) noexcept {
        if (!event_queue.try_push(ev) && pending_retire.size() < pending_retire.capacity()) {
            pending_retire.push_back(ev);
        }
    }

    void flush_pending_retire() noexcept {
        while (!pending_retire.empty()) {
            if (!event_queue.try_push(pending_retire.back())) {
                break;
            }
            pending_retire.pop_back();
        }
    }

    void apply_command(const Command& cmd) {
        switch (cmd.kind) {
        case CommandKind::AddVoice: {
            auto* node = static_cast<Node*>(cmd.ptr);
            if (node == nullptr) {
                return;
            }
            if (playbacks.size() < playbacks.capacity()) {
                if (active_layout != nullptr) {
                    remap_node_buses(*node, *active_layout);
                }
                playbacks.push_back(node);
                active_voice_count.store(playbacks.size(), std::memory_order_release);
                update_voice_status(*node);
            } else {
                if (node->slot < kMaxVoices) {
                    voice_status[node->slot].state.store(
                        static_cast<std::uint8_t>(VoiceStatusState::Inactive),
                        std::memory_order_release);
                }
                emit_event({.kind = EventKind::RetireVoice,
                            .id = node->id,
                            .slot = node->slot,
                            .ptr = node});
            }
            return;
        }
        case CommandKind::StopVoice:
            if (Node* node = find(cmd.id); node != nullptr) {
                if (!node->playback->is_playing()) {
                    node->playback->stop();
                }
                if (node->state != State::AwaitingDeletion) {
                    node->state = State::FadeOutToDeletion;
                }
            }
            return;
        case CommandKind::SetPaused:
            if (Node* node = find(cmd.id); node != nullptr) {
                const State old = node->state;
                if (!cmd.flag && old == State::Playing) {
                    return;
                }
                if (cmd.flag && (old == State::Paused || old == State::FadeOutToPause)) {
                    return;
                }
                if (old == State::FadeOutToDeletion || old == State::AwaitingDeletion) {
                    return;
                }
                node->state = cmd.flag ? State::FadeOutToPause : State::Playing;
                update_voice_status(*node);
            }
            return;
        case CommandKind::SetBusVolumes:
            if (Node* node = find(cmd.id); node != nullptr) {
                node->buses = cmd.buses;
                if (active_layout != nullptr) {
                    remap_node_buses(*node, *active_layout);
                }
            }
            return;
        case CommandKind::SetHighshelf:
            if (Node* node = find(cmd.id); node != nullptr) {
                node->highshelf_gain = cmd.value_a;
                node->attenuation_cutoff_hz = cmd.value_b;
            }
            return;
        case CommandKind::SetPitchScale:
            if (Node* node = find(cmd.id); node != nullptr) {
                node->pitch_scale = cmd.value_a;
            }
            return;
        case CommandKind::SetBusVolumeDb:
            if (active_layout != nullptr && cmd.index >= 0 &&
                static_cast<std::size_t>(cmd.index) < active_layout->buses.size()) {
                active_layout->buses[static_cast<std::size_t>(cmd.index)]->volume_db = cmd.value_a;
            }
            return;
        case CommandKind::SetBusMute:
            if (active_layout != nullptr && cmd.index >= 0 &&
                static_cast<std::size_t>(cmd.index) < active_layout->buses.size()) {
                active_layout->buses[static_cast<std::size_t>(cmd.index)]->mute = cmd.flag;
            }
            return;
        case CommandKind::SetBusSolo:
            if (active_layout != nullptr && cmd.index >= 0 &&
                static_cast<std::size_t>(cmd.index) < active_layout->buses.size()) {
                active_layout->buses[static_cast<std::size_t>(cmd.index)]->solo = cmd.flag;
            }
            return;
        case CommandKind::SetBusBypass:
            if (active_layout != nullptr && cmd.index >= 0 &&
                static_cast<std::size_t>(cmd.index) < active_layout->buses.size()) {
                active_layout->buses[static_cast<std::size_t>(cmd.index)]->bypass = cmd.flag;
            }
            return;
        case CommandKind::SetBusEffectEnabled:
            if (active_layout != nullptr && cmd.index >= 0 &&
                static_cast<std::size_t>(cmd.index) < active_layout->buses.size()) {
                Bus& bus = *active_layout->buses[static_cast<std::size_t>(cmd.index)];
                if (cmd.sub_index >= 0 &&
                    static_cast<std::size_t>(cmd.sub_index) < bus.effects.size()) {
                    bus.effects[static_cast<std::size_t>(cmd.sub_index)].enabled = cmd.flag;
                }
            }
            return;
        case CommandKind::SetChannelDisable:
            channel_disable_threshold = cmd.value_a;
            channel_disable_frames = cmd.frames;
            return;
        case CommandKind::SwapLayout: {
            auto* next = static_cast<LayoutState*>(cmd.ptr);
            if (next == nullptr) {
                return;
            }
            LayoutState* old = active_layout;
            active_layout = next;
            channels = next->channels;
            for (Node* node : playbacks) {
                remap_node_buses(*node, *active_layout);
            }
            if (old != nullptr) {
                emit_event({.kind = EventKind::RetireLayout, .ptr = old});
            }
            return;
        }
        }
    }

    void drain_commands() {
        flush_pending_retire();
        Command cmd;
        while (command_queue.try_pop(cmd)) {
            apply_command(cmd);
        }
    }

    static void remap_node_buses(Node& node, const LayoutState& layout) noexcept {
        for (std::size_t j = 0; j < node.buses.count; ++j) {
            const std::uint32_t tid = node.buses.items[j].target_id;
            if (tid < layout.target_bus_indices.size()) {
                node.buses.items[j].bus_index = layout.target_bus_indices[tid];
            } else if (node.buses.items[j].bus_index >= static_cast<int>(layout.buses.size())) {
                node.buses.items[j].bus_index = 0;
            }
        }
        for (std::size_t j = 0; j < node.prev.count; ++j) {
            const std::uint32_t tid = node.prev.items[j].target_id;
            if (tid < layout.target_bus_indices.size()) {
                node.prev.items[j].bus_index = layout.target_bus_indices[tid];
            } else if (node.prev.items[j].bus_index >= static_cast<int>(layout.buses.size())) {
                node.prev.items[j].bus_index = 0;
            }
        }
    }

    Frame* channel_mix_buffer(int index, int channel) const {
        Channel& out = active_layout->buses[static_cast<std::size_t>(index)]
                           ->channels[static_cast<std::size_t>(channel)];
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
        return it != playbacks.end() ? *it : nullptr;
    }
    [[nodiscard]] const Node* find(PlaybackId id) const {
        const auto it = std::ranges::find(playbacks, id, &Node::id);
        return it != playbacks.end() ? *it : nullptr;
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

    void mix_step(const BusListener& listener, bool real_time_mode) {
        if (active_layout == nullptr || active_layout->buses.empty()) {
            mix_frames += kBufferSize;
            to_mix = kBufferSize;
            return;
        }
        auto& buses = active_layout->buses;
        bool solo_mode = false;
        for (std::size_t i = 0; i < buses.size(); ++i) {
            Bus* bus = buses[i].get();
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
            Node& node = **it;
            if (node.state == State::Paused) {
                ++it;
                continue;
            }
            const bool fading_out =
                node.state == State::FadeOutToDeletion || node.state == State::FadeOutToPause;
            Frame* buf = mix_buffer.data();
            const std::uint64_t entry_reset_epoch = node.playback->reset_epoch();
            if (entry_reset_epoch != node.last_reset_epoch) {
                node.lookahead.fill({});
                node.last_reset_epoch = entry_reset_epoch;
            }
            std::ranges::copy(node.lookahead, buf);
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_server_before_mix_hook != nullptr) {
                g_server_before_mix_hook(g_server_before_mix_ctx);
            }
#endif
            const int mixed = node.playback->mix(&buf[kLookahead], node.pitch_scale, kBufferSize);
            const std::uint64_t prod_epoch = node.playback->produced_epoch();
            const std::uint64_t exit_reset_epoch = node.playback->reset_epoch();
            const bool superseded = exit_reset_epoch != prod_epoch;
            if (mixed != kBufferSize) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_server_before_retire_hook != nullptr) {
                    g_server_before_retire_hook(g_server_before_retire_ctx);
                }
#endif
                if (!node.playback->try_retire_on_short_mix()) {
                    std::fill_n(buf, kLookahead, Frame{});
                    node.lookahead.fill({});
                    node.last_reset_epoch = node.playback->reset_epoch();
                } else {
                    const std::uint64_t retire_reset_epoch = node.playback->reset_epoch();
                    if (retire_reset_epoch != node.last_reset_epoch) {
                        std::fill_n(buf, kLookahead, Frame{});
                        node.lookahead.fill({});
                        node.last_reset_epoch = retire_reset_epoch;
                    }
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_server_after_retire_hook != nullptr) {
                        g_server_after_retire_hook(g_server_after_retire_ctx);
                    }
#endif
                    constexpr float kFadeoutBase = 0.94F;
                    float fadeout = 1;
                    for (int idx = std::max(mixed, 0); idx < kBufferSize; ++idx) {
                        fadeout *= kFadeoutBase;
                        buf[idx] = buf[idx] * fadeout;
                    }
                    node.state = State::AwaitingDeletion;
                }
            } else if (superseded) {
                std::fill_n(buf, kLookahead, Frame{});
                node.lookahead.fill({});
                node.last_reset_epoch = exit_reset_epoch;
            } else if (prod_epoch != node.last_reset_epoch) {
                std::fill_n(buf, kLookahead, Frame{});
                std::copy(buf + kBufferSize, buf + kBufferSize + kLookahead,
                          node.lookahead.begin());
                node.last_reset_epoch = prod_epoch;
            } else {
                std::copy(buf + kBufferSize, buf + kBufferSize + kLookahead,
                          node.lookahead.begin());
            }

            FixedBusList details = node.buses;
            for (std::size_t t = 0; t < details.count; ++t) {
                BusTarget& target = details.items[t];
                const BusTarget* was = find_bus_target(node.prev, target.target_id);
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
                if (find_bus_target(details, left.target_id) != nullptr) {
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
            case State::FadeOutToDeletion: {
                Node* dead = *it;
                it = playbacks.erase(it);
                active_voice_count.store(playbacks.size(), std::memory_order_release);
                if (dead->slot < kMaxVoices) {
                    voice_status[dead->slot].state.store(
                        static_cast<std::uint8_t>(VoiceStatusState::Inactive),
                        std::memory_order_release);
                    voice_status[dead->slot].position.store(0.0, std::memory_order_relaxed);
                }
                if (real_time_mode) {
                    emit_event({.kind = EventKind::RetireVoice,
                                .id = dead->id,
                                .slot = dead->slot,
                                .ptr = dead});
                } else {
                    release_slot(dead->slot);
                    delete dead;
                }
                continue;
            }
            case State::FadeOutToPause:
                node.state = State::Paused;
                break;
            case State::Playing:
            case State::Paused:
                break;
            }
            update_voice_status(node);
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
                    bus.peak_bits[static_cast<std::size_t>(k)].store(
                        pack_frame({kMinPeakDb, kMinPeakDb}), std::memory_order_relaxed);
                    if (channel.history_ring != nullptr) {
                        static_cast<void>(channel.history_ring->push(zero_buffer));
                    }
                    if (!real_time_mode && listener) {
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
                bus.peak_bits[static_cast<std::size_t>(k)].store(
                    pack_frame({linear_to_db(peak.left + kPeakOffset),
                                linear_to_db(peak.right + kPeakOffset)}),
                    std::memory_order_relaxed);
                if (!channel.used) {
                    if (std::max(peak.right, peak.left) > channel_disable_threshold) {
                        channel.last_mix_with_audio = mix_frames;
                    } else if (mix_frames - channel.last_mix_with_audio > channel_disable_frames) {
                        channel.active = false;
                        if (channel.history_ring != nullptr) {
                            static_cast<void>(channel.history_ring->push(zero_buffer));
                        }
                        if (!real_time_mode && listener) {
                            listener(i, k, {});
                        }
                        continue;
                    }
                }
                if (channel.history_ring != nullptr) {
                    static_cast<void>(channel.history_ring->push(channel.buffer));
                }
                if (!real_time_mode && listener) {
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

    void update_bus_effects(Bus& bus, const BusSettings& settings, int ch_count) {
        bus.effects.clear();
        bus.channels.clear();
        bus.channels.resize(static_cast<std::size_t>(ch_count));
        const auto ring_cap =
            history_seconds > 0.0
                ? std::max<std::size_t>(static_cast<std::size_t>(history_seconds * rate_) +
                                            static_cast<std::size_t>(kBufferSize),
                                        static_cast<std::size_t>(kBufferSize) * 8)
                : std::size_t{0};
        for (int k = 0; k < ch_count; ++k) {
            if (ring_cap > 0) {
                bus.channels[static_cast<std::size_t>(k)].history_ring =
                    std::make_unique<SpscRing<Frame>>(ring_cap);
            }
        }
        for (const EffectSlot& slot : settings.effects) {
            bus.effects.push_back({slot.type, slot.enabled});
            for (int k = 0; k < ch_count; ++k) {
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

    std::unique_ptr<Bus> make_bus(const BusSettings& settings, bool master, int ch_count) {
        auto bus = std::make_unique<Bus>();
        bus->name = master ? "Master" : settings.name;
        bus->send = settings.send;
        bus->volume_db = settings.volume_db;
        bus->solo = settings.solo;
        bus->mute = settings.mute;
        bus->bypass = settings.bypass_effects;
        update_bus_effects(*bus, settings, ch_count);
        return bus;
    }

    static void resolve_effect_buses(LayoutState& layout, LayoutMixContext& ctx) {
        for (const auto& bus : layout.buses) {
            for (const Channel& channel : bus->channels) {
                for (const auto& effect : channel.effect_instances) {
                    if (effect != nullptr) {
                        effect->resolve_buses(ctx);
                    }
                }
            }
        }
    }

    static void rebuild_record_cache(LayoutState& layout) {
        layout.record_instances.clear();
        for (const auto& bus : layout.buses) {
            for (std::size_t j = 0; j < bus->effects.size(); ++j) {
                if (bus->effects[j].type != "record") {
                    continue;
                }
                for (const Channel& channel : bus->channels) {
                    if (j < channel.effect_instances.size() &&
                        channel.effect_instances[j] != nullptr) {
                        layout.record_instances.push_back(
                            static_cast<RecordInstance*>(channel.effect_instances[j].get()));
                    }
                }
            }
        }
    }

    std::unique_ptr<LayoutState> build_layout(const BusLayout& layout_in, int ch_count) {
        struct BuildingGuard {
            const BusLayout*& slot;
            explicit BuildingGuard(const BusLayout*& s, const BusLayout* val) noexcept : slot(s) {
                slot = val;
            }
            ~BuildingGuard() noexcept { slot = nullptr; }
            BuildingGuard(const BuildingGuard&) = delete;
            BuildingGuard& operator=(const BuildingGuard&) = delete;
            BuildingGuard(BuildingGuard&&) = delete;
            BuildingGuard& operator=(BuildingGuard&&) = delete;
        } const guard(building_layout, &layout_in);
        auto state = std::make_unique<LayoutState>();
        state->channels = ch_count;
        for (std::size_t i = 0; i < layout_in.buses.size(); ++i) {
            state->buses.push_back(make_bus(layout_in.buses[i], i == 0, ch_count));
            state->buses.back()->index_cache = static_cast<int>(i);
        }
        for (std::size_t i = 1; i < state->buses.size(); ++i) {
            Bus& bus = *state->buses[i];
            const Bus* named = bus_named_in(*state, bus.send);
            bus.send_index =
                named == nullptr || named->index_cache >= bus.index_cache ? 0 : named->index_cache;
        }
        LayoutMixContext resolve_ctx(rate_, *state);
        resolve_effect_buses(*state, resolve_ctx);
        rebuild_record_cache(*state);
        state->target_bus_indices.reserve(target_names.size());
        for (const std::string& name : target_names) {
            state->target_bus_indices.push_back(find_bus_in(*state, name));
        }
        return state;
    }

    void drain_records_if_half_full() const {
        if (active_layout == nullptr) {
            return;
        }
        constexpr std::size_t kThreshold = RecordInstance::kRingFrames / 2;
        for (RecordInstance* record : active_layout->record_instances) {
            if (record->ring_available_read() >= kThreshold) {
                record->drain();
            }
        }
    }

    static constexpr std::uint16_t kInvalidSlot = 0xFFFFU;

    int rate_;
    int channels;
    int main_channels = 1;
    double history_seconds = 0.0;
    LayoutState* active_layout = nullptr;
    LayoutState* main_layout = nullptr;
    const BusLayout* building_layout = nullptr;
    std::vector<std::string> target_names;
    std::vector<Node*> playbacks;
    std::vector<Event> pending_retire;
    std::vector<std::uint16_t> free_slots;
    std::array<VoiceShadow, kMaxVoices> voice_shadows{};
    std::array<VoiceStatus, kMaxVoices> voice_status{};
    SpscRing<Command> command_queue{kCommandQueueSize};
    SpscRing<Event> event_queue{kEventQueueSize};
    std::vector<Frame> mix_buffer = std::vector<Frame>(kBufferSize + kLookahead);
    std::array<Frame, kBufferSize> zero_buffer{};
    std::array<std::vector<Frame>, kMaxChannels> temp_buffer{
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize),
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize)};
    int to_mix = 0;
    std::uint64_t mix_frames = 0;
    std::uint64_t channel_disable_frames;
    float channel_disable_threshold = db_to_linear(kChannelDisableThresholdDb);
    PlaybackId next_id = 1;
    std::atomic<std::size_t> active_voice_count{0};
    std::atomic<std::size_t> retired_voices{0};
    mutable std::atomic<std::uint64_t> find_bus_calls{0};
};

Server::Server(int mix_rate, SpeakerMode speakers)
    : impl_(std::make_unique<Impl>(mix_rate, audio::channel_count(speakers))), mix_rate_(mix_rate),
      speakers_(speakers) {
    impl_->main_channels = audio::channel_count(speakers);
    const int buf_len = input_buffer_length_frames();
    if (buf_len > 0) {
        input_.logical_capacity = static_cast<std::size_t>(buf_len);
        input_.capacity = detail::try_next_power_of_two(input_.logical_capacity).value_or(0);
        input_.mask = input_.capacity > 0 ? input_.capacity - 1 : 0;
        if (input_.capacity > 0) {
            input_.slots = std::make_unique<InputSlot[]>(input_.capacity);
        }
    }
    set_layout(default_bus_layout());
}

void Server::set_real_time(bool enabled) {
    const bool prev = real_time_.load(std::memory_order_acquire);
    if (enabled == prev) {
        return;
    }
    if (enabled) {
        real_time_.store(true, std::memory_order_release);
        return;
    }
    impl_->drain_commands();
    pump_events();
    real_time_.store(false, std::memory_order_release);
}

void Server::set_history_seconds(double seconds) {
    const double clamped = std::max(seconds, 0.0);
    if (clamped == impl_->history_seconds) {
        return;
    }
    impl_->history_seconds = clamped;
    set_layout(layout_);
}

void Server::pump_events() {
    Impl::Event ev;
    while (impl_->event_queue.try_pop(ev)) {
        switch (ev.kind) {
        case Impl::EventKind::RetireVoice:
            impl_->release_slot(ev.slot);
            impl_->retired_voices.fetch_add(1, std::memory_order_relaxed);
            delete static_cast<Impl::Node*>(ev.ptr);
            break;
        case Impl::EventKind::RetireLayout:
            delete static_cast<Impl::LayoutState*>(ev.ptr);
            break;
        case Impl::EventKind::VoiceFinished:
            break;
        }
    }
    if (impl_->main_layout != nullptr) {
        for (RecordInstance* record : impl_->main_layout->record_instances) {
            record->drain();
        }
    }
}

std::size_t Server::drain_bus_history(int bus, int channel, std::span<Frame> out) {
    if (impl_->main_layout == nullptr || bus < 0 ||
        static_cast<std::size_t>(bus) >= impl_->main_layout->buses.size()) {
        return 0;
    }
    auto& channels = impl_->main_layout->buses[static_cast<std::size_t>(bus)]->channels;
    if (channel < 0 || static_cast<std::size_t>(channel) >= channels.size()) {
        return 0;
    }
    auto& ring = channels[static_cast<std::size_t>(channel)].history_ring;
    return ring != nullptr ? ring->pop(out) : 0;
}

std::size_t Server::retired_voice_count() const noexcept {
    return impl_->retired_voices.load(std::memory_order_relaxed);
}

void Server::set_speaker_mode(SpeakerMode speakers) {
    if (speakers == speaker_mode()) {
        return;
    }
    const int new_channels = audio::channel_count(speakers);
    if (real_time()) {
        std::unique_ptr<Impl::LayoutState> next = impl_->build_layout(layout_, new_channels);
        Impl::LayoutState* raw = next.release();
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::SwapLayout, .ptr = raw})) {
            delete raw;
            return;
        }
        impl_->main_layout = raw;
        impl_->main_channels = new_channels;
        speakers_.store(speakers, std::memory_order_release);
        return;
    }
    speakers_.store(speakers, std::memory_order_release);
    impl_->main_channels = new_channels;
    impl_->channels = new_channels;
    std::unique_ptr<Impl::LayoutState> next = impl_->build_layout(layout_, new_channels);
    Impl::LayoutState* old = impl_->active_layout;
    impl_->active_layout = next.release();
    impl_->main_layout = impl_->active_layout;
    delete old;
    for (Impl::Node* node : impl_->playbacks) {
        Impl::remap_node_buses(*node, *impl_->active_layout);
    }
}

Server::~Server() = default;

void Server::set_layout(const BusLayout& layout) {
    BusLayout next_layout = layout.buses.empty() ? default_bus_layout() : layout;
    next_layout.buses.front().name = "Master";
    std::unique_ptr<Impl::LayoutState> built =
        impl_->build_layout(next_layout, impl_->main_channels);
    if (real_time()) {
        Impl::LayoutState* raw = built.release();
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::SwapLayout, .ptr = raw})) {
            delete raw;
            return;
        }
        layout_ = std::move(next_layout);
        impl_->main_layout = raw;
        return;
    }
    layout_ = std::move(next_layout);
    Impl::LayoutState* old = impl_->active_layout;
    impl_->active_layout = built.release();
    impl_->main_layout = impl_->active_layout;
    delete old;
    for (Impl::Node* node : impl_->playbacks) {
        Impl::remap_node_buses(*node, *impl_->active_layout);
    }
}

int Server::bus_index(std::string_view name) const {
    for (std::size_t i = 0; i < layout_.buses.size(); ++i) {
        if (layout_.buses[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Server::set_bus_volume_db(int bus, float volume_db) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return;
    }
    layout_.buses[static_cast<std::size_t>(bus)].volume_db = volume_db;
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusVolumeDb, .index = bus, .value_a = volume_db}));
        return;
    }
    impl_->active_layout->buses[static_cast<std::size_t>(bus)]->volume_db = volume_db;
}

void Server::set_bus_mute(int bus, bool mute) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return;
    }
    layout_.buses[static_cast<std::size_t>(bus)].mute = mute;
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusMute, .flag = mute, .index = bus}));
        return;
    }
    impl_->active_layout->buses[static_cast<std::size_t>(bus)]->mute = mute;
}

void Server::set_bus_solo(int bus, bool solo) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return;
    }
    layout_.buses[static_cast<std::size_t>(bus)].solo = solo;
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusSolo, .flag = solo, .index = bus}));
        return;
    }
    impl_->active_layout->buses[static_cast<std::size_t>(bus)]->solo = solo;
}

void Server::set_bus_bypass_effects(int bus, bool bypass) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return;
    }
    layout_.buses[static_cast<std::size_t>(bus)].bypass_effects = bypass;
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusBypass, .flag = bypass, .index = bus}));
        return;
    }
    impl_->active_layout->buses[static_cast<std::size_t>(bus)]->bypass = bypass;
}

void Server::set_bus_effect_enabled(int bus, int effect, bool enabled) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return;
    }
    BusSettings& settings = layout_.buses[static_cast<std::size_t>(bus)];
    if (effect < 0 || effect >= static_cast<int>(settings.effects.size())) {
        return;
    }
    settings.effects[static_cast<std::size_t>(effect)].enabled = enabled;
    if (real_time()) {
        static_cast<void>(
            impl_->command_queue.try_push({.kind = Impl::CommandKind::SetBusEffectEnabled,
                                           .flag = enabled,
                                           .index = bus,
                                           .sub_index = effect}));
        return;
    }
    impl_->active_layout->buses[static_cast<std::size_t>(bus)]
        ->effects[static_cast<std::size_t>(effect)]
        .enabled = enabled;
}

EffectInstance* Server::effect_instance(int bus, int effect, std::string_view type, int channel) {
    if (impl_->main_layout == nullptr || bus < 0 ||
        bus >= static_cast<int>(impl_->main_layout->buses.size())) {
        return nullptr;
    }
    const Impl::Bus& found = *impl_->main_layout->buses[static_cast<std::size_t>(bus)];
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
    if (impl_->main_layout == nullptr || bus < 0 ||
        bus >= static_cast<int>(impl_->main_layout->buses.size())) {
        return {kMinPeakDb, kMinPeakDb};
    }
    const Impl::Bus& found = *impl_->main_layout->buses[static_cast<std::size_t>(bus)];
    if (channel < 0 || channel >= static_cast<int>(found.channels.size())) {
        return {kMinPeakDb, kMinPeakDb};
    }
    return unpack_frame(
        found.peak_bits[static_cast<std::size_t>(channel)].load(std::memory_order_relaxed));
}

Server::PlaybackId Server::start(std::unique_ptr<Playback> playback, const std::string& bus,
                                 const Volumes& volume, double from_seconds, float pitch_scale,
                                 bool paused) {
    const std::uint16_t slot = impl_->alloc_slot();
    if (slot == Impl::kInvalidSlot) {
        return 0;
    }
    auto node = std::make_unique<Impl::Node>();
    node->id = impl_->next_id++;
    node->slot = slot;
    node->state = paused ? Impl::State::Paused : Impl::State::Playing;
    node->playback = std::move(playback);
    node->playback->attach(*this);
    node->playback->start(from_seconds);
    node->last_reset_epoch = node->playback->reset_epoch();
    const int bidx = Impl::find_bus_in_layout(layout_, bus);
    node->buses.count = 1;
    node->buses.items[0] = {impl_->intern_bus_name(bus), bidx, volume};
    node->pitch_scale = pitch_scale;
    const PlaybackId id = node->id;
    impl_->voice_shadows[slot] = {.id = id, .playback = node->playback.get()};
    impl_->voice_status[slot].id.store(id, std::memory_order_release);
    impl_->voice_status[slot].state.store(
        static_cast<std::uint8_t>(paused ? Impl::VoiceStatusState::Paused
                                         : Impl::VoiceStatusState::Playing),
        std::memory_order_release);
    impl_->voice_status[slot].position.store(node->playback->position(), std::memory_order_relaxed);
    impl_->voice_status[slot].in_use.store(true, std::memory_order_release);
    if (real_time()) {
        Impl::Node* raw = node.release();
        if (!impl_->command_queue.try_push(
                {.kind = Impl::CommandKind::AddVoice, .id = id, .slot = slot, .ptr = raw})) {
            impl_->release_slot(slot);
            delete raw;
            return 0;
        }
        return id;
    }
    impl_->playbacks.push_back(node.release());
    impl_->active_voice_count.store(impl_->playbacks.size(), std::memory_order_release);
    return id;
}

void Server::set_channel_disable(float threshold_db, double seconds) {
    const float thresh = db_to_linear(threshold_db);
    const auto frames = static_cast<std::uint64_t>(std::max(seconds, 0.0) * impl_->mix_rate());
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetChannelDisable, .value_a = thresh, .frames = frames}));
        return;
    }
    impl_->channel_disable_threshold = thresh;
    impl_->channel_disable_frames = frames;
}

void Server::stop(PlaybackId id) {
    if (real_time()) {
        static_cast<void>(
            impl_->command_queue.try_push({.kind = Impl::CommandKind::StopVoice, .id = id}));
        return;
    }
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
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetPaused, .id = id, .flag = paused}));
        return;
    }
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
    impl_->update_voice_status(*node);
}

void Server::set_bus_exclusive(PlaybackId id, const std::string& bus, const Volumes& volume) {
    const int bidx = Impl::find_bus_in_layout(layout_, bus);
    Impl::FixedBusList list{};
    list.count = 1;
    list.items[0] = {impl_->intern_bus_name(bus), bidx, volume};
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusVolumes, .id = id, .buses = list}));
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->buses = list;
    }
}

void Server::set_bus_volumes(PlaybackId id, std::vector<BusVolume> buses) {
    Impl::FixedBusList list{};
    const std::size_t count = std::min(buses.size(), kMaxBusesPerPlayback);
    list.count = count;
    for (std::size_t i = 0; i < count; ++i) {
        const int bidx = Impl::find_bus_in_layout(layout_, buses[i].bus);
        list.items[i] = {impl_->intern_bus_name(buses[i].bus), bidx, buses[i].volume};
    }
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetBusVolumes, .id = id, .buses = list}));
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->buses = list;
    }
}

void Server::set_highshelf(PlaybackId id, float linear_gain, float cutoff_hz) {
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push({.kind = Impl::CommandKind::SetHighshelf,
                                                         .id = id,
                                                         .value_a = linear_gain,
                                                         .value_b = cutoff_hz}));
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->highshelf_gain = linear_gain;
        node->attenuation_cutoff_hz = cutoff_hz;
    }
}

void Server::set_pitch_scale(PlaybackId id, float pitch_scale) {
    if (real_time()) {
        static_cast<void>(impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetPitchScale, .id = id, .value_a = pitch_scale}));
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->pitch_scale = pitch_scale;
    }
}

bool Server::is_active(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return false;
        }
        return impl_->voice_status[slot].state.load(std::memory_order_acquire) ==
               static_cast<std::uint8_t>(Impl::VoiceStatusState::Playing);
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr && node->state == Impl::State::Playing;
}

bool Server::is_paused(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return false;
        }
        return impl_->voice_status[slot].state.load(std::memory_order_acquire) ==
               static_cast<std::uint8_t>(Impl::VoiceStatusState::Paused);
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr &&
           (node->state == Impl::State::Paused || node->state == Impl::State::FadeOutToPause);
}

double Server::position(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return 0.0;
        }
        return impl_->voice_status[slot].position.load(std::memory_order_relaxed);
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback->position() : 0.0;
}

Playback* Server::playback(PlaybackId id) {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return nullptr;
        }
        const auto st = impl_->voice_status[slot].state.load(std::memory_order_acquire);
        if (st == static_cast<std::uint8_t>(Impl::VoiceStatusState::Inactive)) {
            return nullptr;
        }
        return impl_->voice_shadows[slot].playback;
    }
    Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback.get() : nullptr;
}

const Playback* Server::playback(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return nullptr;
        }
        const auto st = impl_->voice_status[slot].state.load(std::memory_order_acquire);
        if (st == static_cast<std::uint8_t>(Impl::VoiceStatusState::Inactive)) {
            return nullptr;
        }
        return impl_->voice_shadows[slot].playback;
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback.get() : nullptr;
}

std::size_t Server::playback_count() const {
    return impl_->active_voice_count.load(std::memory_order_acquire);
}

std::uint64_t Server::bus_name_lookups() const noexcept {
    return impl_->find_bus_calls.load(std::memory_order_relaxed);
}

bool Server::input_enabled() const noexcept {
    return input_state_enabled(input_.state.load(std::memory_order_acquire));
}

void Server::set_input_enabled(bool enabled) {
    std::lock_guard<std::mutex> const lock(input_.lifecycle_mutex_);
    std::uint64_t st = input_.state.load(std::memory_order_acquire);
    for (;;) {
        const bool was_enabled = input_state_enabled(st);
        const bool was_game = (st & kInputGameBit) != 0U;
        const std::uint64_t users = input_users(st);
        const std::uint64_t old_gen = input_gen(st);
        if (enabled) {
            if (was_enabled) {
                return;
            }
            const std::uint64_t gen = next_input_gen(old_gen);
            if (gen < old_gen) {
                advance_seq_cutoff(input_.head_min_seq,
                                   input_.head_seq.load(std::memory_order_acquire));
                advance_seq_cutoff(input_.read_min_seq,
                                   input_.read_seq.load(std::memory_order_acquire));
            }
            const std::uint64_t next = pack_input_state(gen, users, false, true);
            if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                                   std::memory_order_acquire)) {
                return;
            }
            continue;
        }
        if (!was_enabled && !was_game) {
            return;
        }
        const std::uint64_t gen = next_input_gen(old_gen);
        if (gen < old_gen) {
            advance_seq_cutoff(input_.head_min_seq,
                               input_.head_seq.load(std::memory_order_acquire));
            advance_seq_cutoff(input_.read_min_seq,
                               input_.read_seq.load(std::memory_order_acquire));
        }
        const std::uint64_t next = pack_input_state(gen, users, false, false);
        if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
            return;
        }
    }
}

bool Server::input_active() const noexcept {
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    return input_state_enabled(st) && input_state_active(st);
}

bool Server::set_input_active(bool active) {
    if (active) {
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_server_input_active_hook != nullptr) {
            g_server_input_active_hook(g_server_input_active_ctx);
        }
#endif
        bool disabled = false;
        {
            std::lock_guard<std::mutex> const lock(input_.lifecycle_mutex_);
            std::uint64_t st = input_.state.load(std::memory_order_acquire);
            for (;;) {
                if (!input_state_enabled(st)) {
                    disabled = true;
                    break;
                }
                if ((st & kInputGameBit) != 0U) {
                    return true;
                }
                const bool was_active = input_state_active(st);
                const std::uint64_t old_gen = input_gen(st);
                const std::uint64_t gen = was_active ? old_gen : next_input_gen(old_gen);
                if (gen < old_gen) {
                    advance_seq_cutoff(input_.head_min_seq,
                                       input_.head_seq.load(std::memory_order_acquire));
                    advance_seq_cutoff(input_.read_min_seq,
                                       input_.read_seq.load(std::memory_order_acquire));
                }
                const std::uint64_t next = pack_input_state(gen, input_users(st), true, true);
                if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                    return true;
                }
            }
        }
        if (disabled) {
            log::warn("microphone input is off; turn on audio.input_enabled in project.json");
        }
        return false;
    }
    std::lock_guard<std::mutex> const lock(input_.lifecycle_mutex_);
    std::uint64_t st = input_.state.load(std::memory_order_acquire);
    for (;;) {
        if ((st & kInputGameBit) == 0U) {
            return true;
        }
        const std::uint64_t users = input_users(st);
        const bool enabled = input_state_enabled(st);
        const std::uint64_t old_gen = input_gen(st);
        const std::uint64_t gen = enabled ? old_gen : next_input_gen(old_gen);
        if (gen < old_gen) {
            advance_seq_cutoff(input_.head_min_seq,
                               input_.head_seq.load(std::memory_order_acquire));
            advance_seq_cutoff(input_.read_min_seq,
                               input_.read_seq.load(std::memory_order_acquire));
        }
        const std::uint64_t next = pack_input_state(gen, users, false, enabled);
        if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
            return true;
        }
    }
}

bool Server::acquire_input() {
    bool disabled = false;
    {
        std::lock_guard<std::mutex> const lock(input_.lifecycle_mutex_);
        std::uint64_t st = input_.state.load(std::memory_order_acquire);
        for (;;) {
            if (!input_state_enabled(st)) {
                disabled = true;
                break;
            }
            const std::uint64_t users = input_users(st);
            if (users >= kInputUsersMax) {
                return false;
            }
            const bool was_active = input_state_active(st);
            const std::uint64_t old_gen = input_gen(st);
            const std::uint64_t gen = was_active ? old_gen : next_input_gen(old_gen);
            if (gen < old_gen) {
                advance_seq_cutoff(input_.head_min_seq,
                                   input_.head_seq.load(std::memory_order_acquire));
                advance_seq_cutoff(input_.read_min_seq,
                                   input_.read_seq.load(std::memory_order_acquire));
            }
            const bool game = (st & kInputGameBit) != 0U;
            const std::uint64_t next = pack_input_state(gen, users + 1U, game, true);
            if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                                   std::memory_order_acquire)) {
                return true;
            }
        }
    }
    if (disabled) {
        log::warn("microphone input is off; turn on audio.input_enabled in project.json");
    }
    return false;
}

void Server::release_input() {
    std::uint64_t st = input_.state.load(std::memory_order_acquire);
    for (;;) {
        const std::uint64_t users = input_users(st);
        if (users == 0U) {
            return;
        }
        const std::uint64_t next = pack_input_state(
            input_gen(st), users - 1U, (st & kInputGameBit) != 0U, input_state_enabled(st));
        if (input_.state.compare_exchange_weak(st, next, std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
            return;
        }
    }
}

void Server::push_input(std::span<const Frame> frames) {
    if (frames.empty() || input_.capacity == 0) {
        return;
    }
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    if (!input_state_enabled(st) || !input_state_active(st)) {
        return;
    }
    const std::uint64_t gen = input_gen(st);
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const std::uint64_t head_seq = input_.head_seq.load(std::memory_order_acquire);
    const std::uint64_t head_ep = input_.head_epoch.load(std::memory_order_relaxed);
    std::uint64_t base = 0;
    std::uint64_t recorded = 0;
    if (seq_is_after(head_seq, head_min) && head_ep == gen) {
        base = input_.head_base.load(std::memory_order_relaxed);
        recorded = input_.head_cursor.load(std::memory_order_relaxed);
    }
    std::uint64_t pushed = 0;
    for (const Frame& frame : frames) {
        const std::uint64_t cur_st = input_.state.load(std::memory_order_relaxed);
        if (!input_state_enabled(cur_st) || !input_state_active(cur_st) ||
            input_gen(cur_st) != gen) {
            break;
        }
        InputSlot& slot = input_.slots[static_cast<std::size_t>(recorded) & input_.mask];
        const std::uint64_t t = slot.tag.load(std::memory_order_relaxed);
        slot.tag.store(t + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        slot.epoch.store(gen, std::memory_order_relaxed);
        slot.index.store(recorded, std::memory_order_relaxed);
        slot.bits.store(pack_frame(frame), std::memory_order_relaxed);
        slot.tag.store(next_even_seq(t), std::memory_order_release);
        ++recorded;
        ++pushed;
    }
    if (pushed > 0) {
        store_head_snap(input_.head_seq, input_.head_epoch, input_.head_base, input_.head_cursor,
                        {.epoch = gen, .base = base, .cursor = recorded});
    }
}

std::uint64_t Server::input_recorded() const noexcept {
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    const std::uint64_t gen = input_gen(st);
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const InputHeadSnap head =
        load_head_snap(input_.head_seq, input_.head_epoch, input_.head_base, input_.head_cursor);
    return head.status == InputSnapshotStatus::Ok && head.epoch == gen &&
                   seq_is_after(head.seq, head_min)
               ? (head.cursor - head.base)
               : 0;
}

Server::InputSnapshot Server::input_snapshot() const noexcept {
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    const std::uint64_t gen = input_gen(st);
    const bool active = input_state_enabled(st) && input_state_active(st);
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const InputHeadSnap head =
        load_head_snap(input_.head_seq, input_.head_epoch, input_.head_base, input_.head_cursor);
    if (head.status == InputSnapshotStatus::Busy) {
        return {
            .generation = gen,
            .recorded = 0,
            .base = 0,
            .active = active,
            .status = InputSnapshotStatus::Busy,
        };
    }
    if (head.status != InputSnapshotStatus::Ok || head.epoch != gen ||
        !seq_is_after(head.seq, head_min)) {
        return {
            .generation = gen,
            .recorded = 0,
            .base = 0,
            .active = active,
            .status = InputSnapshotStatus::Empty,
        };
    }
    return {
        .generation = gen,
        .recorded = head.cursor,
        .base = head.base,
        .active = active,
        .status = InputSnapshotStatus::Ok,
    };
}

int Server::input_frames_available() const {
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    if (!input_state_enabled(st)) {
        return 0;
    }
    const std::uint64_t gen = input_gen(st);
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const InputHeadSnap head =
        load_head_snap(input_.head_seq, input_.head_epoch, input_.head_base, input_.head_cursor);
    if (head.status != InputSnapshotStatus::Ok || head.epoch != gen ||
        !seq_is_after(head.seq, head_min)) {
        return 0;
    }
    const std::uint64_t read_min = input_.read_min_seq.load(std::memory_order_acquire);
    const InputReadSnap raw_read =
        load_read_snap(input_.read_seq, input_.read_epoch, input_.read_cursor);
    if (raw_read.status == InputSnapshotStatus::Busy) {
        return 0;
    }
    const std::uint64_t read = raw_read.status == InputSnapshotStatus::Ok &&
                                       raw_read.epoch == gen && seq_is_after(raw_read.seq, read_min)
                                   ? raw_read.cursor
                                   : head.base;
    const std::uint64_t avail = modular_avail(head.cursor, read);
    return static_cast<int>(std::min<std::uint64_t>(avail, input_.logical_capacity));
}

int Server::input_buffer_length_frames() const {
    return static_cast<int>(kInputBufferSeconds * mix_rate_);
}

bool Server::try_read_input_frame(std::uint64_t generation, std::uint64_t index,
                                  Frame& out) const noexcept {
    if (input_.capacity == 0 || generation == 0U) {
        return false;
    }
    const InputSlot& slot = input_.slots[static_cast<std::size_t>(index) & input_.mask];
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint64_t t1 = slot.tag.load(std::memory_order_acquire);
        if (t1 == 0U || (t1 & 1U) != 0U) {
            return false;
        }
        const std::uint64_t ep = slot.epoch.load(std::memory_order_relaxed);
        const std::uint64_t idx = slot.index.load(std::memory_order_relaxed);
        if (ep != generation || idx != index) {
            return false;
        }
        const std::uint64_t bits = slot.bits.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        const std::uint64_t t2 = slot.tag.load(std::memory_order_relaxed);
        if (t1 == t2) {
            out = unpack_frame(bits);
            return true;
        }
    }
    return false;
}

std::vector<Frame> Server::input_frames(int frames) {
    if (frames <= 0 || input_.capacity == 0) {
        return {};
    }
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    if (!input_state_enabled(st)) {
        return {};
    }
    const std::uint64_t gen = input_gen(st);
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const std::uint64_t read_min = input_.read_min_seq.load(std::memory_order_acquire);
    for (int attempt = 0; attempt < 4; ++attempt) {
        const InputHeadSnap head = load_head_snap(input_.head_seq, input_.head_epoch,
                                                  input_.head_base, input_.head_cursor);
        if (head.status != InputSnapshotStatus::Ok || head.epoch != gen ||
            !seq_is_after(head.seq, head_min)) {
            return {};
        }
        const InputReadSnap raw_read =
            load_read_snap(input_.read_seq, input_.read_epoch, input_.read_cursor);
        if (raw_read.status == InputSnapshotStatus::Busy) {
            continue;
        }
        std::uint64_t read = raw_read.status == InputSnapshotStatus::Ok && raw_read.epoch == gen &&
                                     seq_is_after(raw_read.seq, read_min)
                                 ? raw_read.cursor
                                 : head.base;
        const std::uint64_t lag = modular_avail(head.cursor, read);
        if (lag > input_.logical_capacity) {
            read = head.cursor - input_.logical_capacity;
        }
        const std::uint64_t avail = modular_avail(head.cursor, read);
        if (static_cast<std::uint64_t>(frames) > avail) {
            return {};
        }
        std::vector<Frame> out(static_cast<std::size_t>(frames));
        bool ok = true;
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (!try_read_input_frame(gen, read + static_cast<std::uint64_t>(i), out[i])) {
                ok = false;
                break;
            }
        }
        if (ok) {
            const std::uint64_t check_st = input_.state.load(std::memory_order_acquire);
            if (!input_state_enabled(check_st) || input_gen(check_st) != gen) {
                return {};
            }
            store_read_snap(input_.read_seq, input_.read_epoch, input_.read_cursor,
                            {.epoch = gen, .cursor = read + static_cast<std::uint64_t>(frames)});
            return out;
        }
    }
    return {};
}

Frame Server::input_frame(std::uint64_t index) const {
    const std::uint64_t st = input_.state.load(std::memory_order_acquire);
    if (!input_state_enabled(st) || input_.capacity == 0) {
        return {};
    }
    const std::uint64_t gen = input_gen(st);
    if (gen == 0U) {
        return {};
    }
    const std::uint64_t head_min = input_.head_min_seq.load(std::memory_order_acquire);
    const InputHeadSnap head =
        load_head_snap(input_.head_seq, input_.head_epoch, input_.head_base, input_.head_cursor);
    if (head.status != InputSnapshotStatus::Ok || head.epoch != gen ||
        !seq_is_after(head.seq, head_min)) {
        return {};
    }
    const std::uint64_t span = head.cursor - head.base;
    const std::uint64_t max_age = span < kInputHalfRange
                                      ? std::min<std::uint64_t>(span, input_.logical_capacity)
                                      : input_.logical_capacity;
    const std::uint64_t age = head.cursor - index;
    if (age == 0U || age >= kInputHalfRange || age > max_age) {
        return {};
    }
    Frame out{};
    return try_read_input_frame(gen, index, out) ? out : Frame{};
}

void Server::mix(std::span<Frame> out) {
    mix_internal(out, true, false);
}

void Server::mix_realtime(std::span<Frame> out) {
    mix_internal(out, false, true);
}

void Server::mix_internal(std::span<Frame> out, bool drain_records, bool real_time_mode) {
    if (real_time_mode) {
        impl_->drain_commands();
    }
    const auto cs = static_cast<std::size_t>(impl_->channels);
    const std::size_t frames = out.size() / cs;
    std::size_t done = 0;
    while (done < frames) {
        if (impl_->to_mix == 0) {
            if (real_time_mode) {
                impl_->drain_commands();
            }
            impl_->mix_step(bus_listener_, real_time_mode);
            if (drain_records) {
                impl_->drain_records_if_half_full();
            }
        }
        const auto cur_cs = static_cast<std::size_t>(impl_->channels);
        if (cur_cs != cs) {
            break;
        }
        const auto to_copy =
            std::min<std::size_t>(static_cast<std::size_t>(impl_->to_mix), frames - done);
        const Impl::Bus& master = *impl_->active_layout->buses.front();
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
    if (done < frames) {
        std::ranges::fill(out.subspan(done * cs), Frame{});
    }
    mixed_frames_.fetch_add(done, std::memory_order_relaxed);
}

#ifdef SLASH_AUDIO_TEST_HOOKS
namespace detail {
void set_server_before_mix_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_before_mix_hook = fn;
    g_server_before_mix_ctx = ctx;
}
void set_server_before_retire_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_before_retire_hook = fn;
    g_server_before_retire_ctx = ctx;
}
void set_server_after_retire_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_after_retire_hook = fn;
    g_server_after_retire_ctx = ctx;
}
void set_server_input_active_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_input_active_hook = fn;
    g_server_input_active_ctx = ctx;
}
}
#endif

}
