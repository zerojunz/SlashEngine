// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "filter.hpp"
#include "sound_io.hpp"

#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/core/log.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <list>
#include <mutex>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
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
thread_local void (*g_server_natural_complete_hook)(void*, Server::PlaybackId) = nullptr;
thread_local void* g_server_natural_complete_ctx = nullptr;
thread_local void (*g_server_input_active_hook)(void*) = nullptr;
thread_local void* g_server_input_active_ctx = nullptr;
thread_local void (*g_server_layout_destroy_hook)(void*) = nullptr;
thread_local void* g_server_layout_destroy_ctx = nullptr;
thread_local void (*g_server_input_release_hook)(void*) = nullptr;
thread_local void* g_server_input_release_ctx = nullptr;
thread_local void (*g_server_history_read_hook)(void*) = nullptr;
thread_local void* g_server_history_read_ctx = nullptr;
thread_local void (*g_server_pause_hook)(void*, std::uint32_t, bool) = nullptr;
thread_local void* g_server_pause_ctx = nullptr;
#endif

std::atomic<std::uint64_t> g_next_consumer_token{1};

constexpr int kBufferSize = Server::kMixStep;
constexpr int kLookahead = 64;
constexpr std::size_t kMaxBusesPerPlayback = 6;
constexpr std::size_t kCommandQueueSize = 4096;
constexpr std::size_t kEventQueueSize = 4096;
constexpr std::size_t kMaxPendingClipChangeVoices = 1024;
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
        bool used = false;
        bool active = false;
        std::uint64_t last_mix_with_audio = 0;
    };

    struct BusHistoryRing {
        struct SlotMeta {
            std::atomic<std::uint64_t> version{0};
            std::atomic<std::uint64_t> seq{0};
        };

        std::size_t capacity = 0;
        std::size_t mask = 0;
        int channels = 0;
        std::unique_ptr<std::atomic<std::uint64_t>[]> data;
        std::unique_ptr<SlotMeta[]> meta;
        std::atomic<std::uint64_t> write_seq{0};
        std::uint64_t read_seq = 0;

        BusHistoryRing(std::size_t min_blocks, int ch_count)
            : capacity(detail::next_power_of_two(std::max<std::size_t>(min_blocks, 8))),
              mask(capacity > 0 ? capacity - 1 : 0), channels(std::max(ch_count, 0)) {
            if (capacity > 0 && channels > 0) {
                const std::size_t total = capacity * static_cast<std::size_t>(channels) *
                                          static_cast<std::size_t>(kBufferSize);
                data = std::make_unique<std::atomic<std::uint64_t>[]>(total);
                for (std::size_t i = 0; i < total; ++i) {
                    data[i].store(0U, std::memory_order_relaxed);
                }
                meta = std::make_unique<SlotMeta[]>(capacity);
            }
        }

        void reset_quiescent() noexcept {
            write_seq.store(0, std::memory_order_relaxed);
            read_seq = 0;
            for (std::size_t i = 0; i < capacity; ++i) {
                meta[i].version.store(0, std::memory_order_relaxed);
                meta[i].seq.store(0, std::memory_order_relaxed);
            }
        }

        void push_block(const std::vector<Channel>& chs) noexcept {
            if (capacity == 0 || channels == 0) {
                return;
            }
            const std::uint64_t seq = write_seq.load(std::memory_order_relaxed) + 1U;
            const std::size_t idx = static_cast<std::size_t>(seq) & mask;
            SlotMeta& slot = meta[idx];
            const std::uint64_t v = slot.version.load(std::memory_order_relaxed);
            slot.version.store(v + 1U, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            const auto stride = static_cast<std::size_t>(kBufferSize);
            std::atomic<std::uint64_t>* base =
                data.get() + (idx * static_cast<std::size_t>(channels) * stride);
            const std::uint64_t zero_bits = pack_frame(Frame{});
            for (int k = 0; k < channels; ++k) {
                std::atomic<std::uint64_t>* dst = base + (static_cast<std::size_t>(k) * stride);
                if (static_cast<std::size_t>(k) < chs.size() &&
                    chs[static_cast<std::size_t>(k)].active) {
                    const auto& src = chs[static_cast<std::size_t>(k)].buffer;
                    for (std::size_t j = 0; j < stride; ++j) {
                        dst[j].store(pack_frame(src[j]), std::memory_order_relaxed);
                    }
                } else {
                    for (std::size_t j = 0; j < stride; ++j) {
                        dst[j].store(zero_bits, std::memory_order_relaxed);
                    }
                }
            }
            slot.seq.store(seq, std::memory_order_relaxed);
            slot.version.store(next_even_seq(v), std::memory_order_release);
            write_seq.store(seq, std::memory_order_release);
        }

        Server::HistoryBlockResult pop_block(std::span<Frame> out) noexcept {
            Server::HistoryBlockResult res{};
            res.channels = channels;
            if (capacity == 0 || channels == 0) {
                return res;
            }
            const auto stride = static_cast<std::size_t>(kBufferSize);
            const std::size_t total = static_cast<std::size_t>(channels) * stride;
            if (out.size() < total) {
                return res;
            }
            bool saw_gap = false;
            for (int attempt = 0; attempt < 8; ++attempt) {
                const std::uint64_t latest = write_seq.load(std::memory_order_acquire);
                if (latest == read_seq) {
                    res.gap = saw_gap;
                    return res;
                }
                const std::uint64_t diff = latest - read_seq;
                std::uint64_t seq = read_seq + 1U;
                if (diff > capacity) {
                    seq = latest - static_cast<std::uint64_t>(capacity) + 1U;
                    saw_gap = true;
                }
                const std::size_t idx = static_cast<std::size_t>(seq) & mask;
                const SlotMeta& slot = meta[idx];
                const std::uint64_t v1 = slot.version.load(std::memory_order_acquire);
                if (v1 == 0U || (v1 & 1U) != 0U) {
                    saw_gap = true;
                    continue;
                }
                const std::uint64_t got_seq = slot.seq.load(std::memory_order_relaxed);
                if (got_seq != seq) {
                    saw_gap = true;
                    read_seq = latest >= capacity ? (latest - capacity) : 0U;
                    continue;
                }
                const std::atomic<std::uint64_t>* base = data.get() + (idx * total);
#ifdef SLASH_AUDIO_TEST_HOOKS
                const std::size_t half = total / 2U;
#endif
                for (std::size_t i = 0; i < total; ++i) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (i == half && g_server_history_read_hook != nullptr) {
                        g_server_history_read_hook(g_server_history_read_ctx);
                    }
#endif
                    out[i] = unpack_frame(base[i].load(std::memory_order_relaxed));
                }
                std::atomic_thread_fence(std::memory_order_acquire);
                if (slot.version.load(std::memory_order_relaxed) != v1 ||
                    slot.seq.load(std::memory_order_relaxed) != seq) {
                    saw_gap = true;
                    continue;
                }
                read_seq = seq;
                res.frames = stride;
                res.gap = saw_gap;
                return res;
            }
            res.gap = saw_gap;
            return res;
        }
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
        std::unique_ptr<BusHistoryRing> history_ring;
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
        SpeakerMode speakers = SpeakerMode::Stereo;
        std::vector<std::unique_ptr<Bus>> buses;
        std::vector<RecordInstance*> record_instances;
        std::vector<int> target_bus_indices;
    };

    static void destroy_layout(LayoutState* layout) noexcept {
        if (layout == nullptr) {
            return;
        }
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_server_layout_destroy_hook != nullptr) {
            g_server_layout_destroy_hook(g_server_layout_destroy_ctx);
        }
#endif
        delete layout;
    }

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

    struct AtomicBusTarget {
        std::atomic<std::uint32_t> target_id{0};
        std::atomic<int> bus_index{0};
        std::array<std::atomic<std::uint64_t>, kMaxChannels> volume_bits{};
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

    struct VoiceStatus {
        std::atomic<std::uint64_t> seq{0};
        std::atomic<std::uint8_t> state{0};
        std::atomic<bool> completed{false};
        std::atomic<bool> failed{false};
        std::atomic<double> position{0.0};
    };

    static void store_voice_status(VoiceStatus& st, Server::VoiceState s, double pos,
                                   bool completed, bool failed = false) noexcept {
        const std::uint64_t seq = st.seq.load(std::memory_order_relaxed);
        st.seq.store(seq + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        st.state.store(static_cast<std::uint8_t>(s), std::memory_order_relaxed);
        st.completed.store(completed, std::memory_order_relaxed);
        st.failed.store(failed, std::memory_order_relaxed);
        st.position.store(pos, std::memory_order_relaxed);
        st.seq.store(next_even_seq(seq), std::memory_order_release);
    }

    enum class VoiceReadStatus : std::uint8_t { Empty, Ok, Busy };

    static VoiceReadStatus load_voice_status(const VoiceStatus& st,
                                             Server::VoiceSnapshot& out) noexcept {
        for (int attempt = 0; attempt < 64; ++attempt) {
            const std::uint64_t s1 = st.seq.load(std::memory_order_acquire);
            if (s1 == 0U) {
                return VoiceReadStatus::Empty;
            }
            if ((s1 & 1U) != 0U) {
                continue;
            }
            const auto state =
                static_cast<Server::VoiceState>(st.state.load(std::memory_order_relaxed));
            const bool completed = st.completed.load(std::memory_order_relaxed);
            const bool failed = st.failed.load(std::memory_order_relaxed);
            const double position = st.position.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (st.seq.load(std::memory_order_relaxed) == s1) {
                out = {
                    .state = state, .position = position, .completed = completed, .failed = failed};
                return VoiceReadStatus::Ok;
            }
        }
        return VoiceReadStatus::Busy;
    }

    struct Node;

    struct VoiceShadow {
        PlaybackId id = 0;
        Playback* playback = nullptr;
        Node* node = nullptr;
        Server::VoiceCategory category = Server::VoiceCategory::Standard;
    };

    enum class CommandKind : std::uint8_t {
        AddVoice,
        SetBusVolumeDb,
        SetBusMute,
        SetBusSolo,
        SetBusBypass,
        SetBusEffectEnabled,
        SetChannelDisable,
        SwapLayout,
    };

    struct Command {
        CommandKind kind = CommandKind::SetBusVolumeDb;
        bool flag = false;
        int index = 0;
        int sub_index = 0;
        float value_a = 0.0F;
        std::uint64_t frames = 0;
        void* ptr = nullptr;
    };

    enum class EventKind : std::uint8_t {
        RetireVoice,
        RetireLayout,
    };

    struct Event {
        EventKind kind = EventKind::RetireVoice;
        void* ptr = nullptr;
    };

    struct PendingClipEntry {
        std::vector<ClipChange> changes;
        std::list<PlaybackId>::iterator order_it;
        bool sync_owned = false;
    };

    struct Node {
        PlaybackId id = 0;
        std::uint16_t slot = kInvalidSlot;
        Server::VoiceCategory category = Server::VoiceCategory::Standard;
        bool draining_tail = false;
        bool natural_finish = false;
        bool failed = false;
        double finish_position = 0.0;
        State state = State::Playing;
        std::unique_ptr<Playback> playback;
        FixedBusList buses{};
        FixedBusList prev{};
        float pitch_scale = 1.0F;
        float highshelf_gain = 0.0F;
        float attenuation_cutoff_hz = 0.0F;
        std::atomic<bool> stop_requested{false};
        std::atomic<std::uint8_t> pause_mailbox{0};
        std::atomic<float> pitch_mailbox{1.0F};
        std::atomic<std::uint64_t> highshelf_seq{0};
        std::atomic<float> highshelf_gain_mb{0.0F};
        std::atomic<float> highshelf_cutoff_mb{0.0F};
        std::uint64_t applied_highshelf_seq = 0;
        std::atomic<std::uint64_t> buses_seq{0};
        std::atomic<std::uint32_t> buses_count_mb{0};
        std::array<AtomicBusTarget, kMaxBusesPerPlayback> buses_mb{};
        std::uint64_t applied_buses_seq = 0;
        std::atomic<bool> discard_clips{false};
        std::atomic<bool> retain_clips{false};
        std::array<Filter::Processor, 2 * static_cast<std::size_t>(kMaxChannels)> filter_process{};
        std::array<Frame, kLookahead> lookahead{};
        std::uint64_t last_reset_epoch = 0;
    };

    static void store_buses_mailbox(Node& node, const FixedBusList& list) noexcept {
        const std::uint64_t s = node.buses_seq.load(std::memory_order_relaxed);
        node.buses_seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        node.buses_count_mb.store(static_cast<std::uint32_t>(list.count),
                                  std::memory_order_relaxed);
        for (std::size_t i = 0; i < list.count; ++i) {
            AtomicBusTarget& dst = node.buses_mb[i];
            dst.target_id.store(list.items[i].target_id, std::memory_order_relaxed);
            dst.bus_index.store(list.items[i].bus_index, std::memory_order_relaxed);
            for (std::size_t k = 0; k < kMaxChannels; ++k) {
                dst.volume_bits[k].store(pack_frame(list.items[i].volume[k]),
                                         std::memory_order_relaxed);
            }
        }
        node.buses_seq.store(next_even_seq(s), std::memory_order_release);
    }

    static bool try_load_buses_mailbox(Node& node) noexcept {
        const std::uint64_t s1 = node.buses_seq.load(std::memory_order_acquire);
        if (s1 == 0U || (s1 & 1U) != 0U || s1 == node.applied_buses_seq) {
            return false;
        }
        FixedBusList staged{};
        const auto count = std::min<std::size_t>(
            node.buses_count_mb.load(std::memory_order_relaxed), kMaxBusesPerPlayback);
        staged.count = count;
        for (std::size_t i = 0; i < count; ++i) {
            const AtomicBusTarget& src = node.buses_mb[i];
            staged.items[i].target_id = src.target_id.load(std::memory_order_relaxed);
            staged.items[i].bus_index = src.bus_index.load(std::memory_order_relaxed);
            for (std::size_t k = 0; k < kMaxChannels; ++k) {
                staged.items[i].volume[k] =
                    unpack_frame(src.volume_bits[k].load(std::memory_order_relaxed));
            }
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (node.buses_seq.load(std::memory_order_relaxed) != s1) {
            return false;
        }
        node.buses = staged;
        node.applied_buses_seq = s1;
        return true;
    }

    static void store_highshelf_mailbox(Node& node, float gain, float cutoff_hz) noexcept {
        const std::uint64_t s = node.highshelf_seq.load(std::memory_order_relaxed);
        node.highshelf_seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        node.highshelf_gain_mb.store(gain, std::memory_order_relaxed);
        node.highshelf_cutoff_mb.store(cutoff_hz, std::memory_order_relaxed);
        node.highshelf_seq.store(next_even_seq(s), std::memory_order_release);
    }

    static void try_load_highshelf_mailbox(Node& node) noexcept {
        const std::uint64_t s1 = node.highshelf_seq.load(std::memory_order_acquire);
        if (s1 == 0U || (s1 & 1U) != 0U || s1 == node.applied_highshelf_seq) {
            return;
        }
        const float gain = node.highshelf_gain_mb.load(std::memory_order_relaxed);
        const float cutoff = node.highshelf_cutoff_mb.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (node.highshelf_seq.load(std::memory_order_relaxed) != s1) {
            return;
        }
        node.highshelf_gain = gain;
        node.attenuation_cutoff_hz = cutoff;
        node.applied_highshelf_seq = s1;
    }

    Impl(int rate, int channel_count)
        : rate_(rate), channels(channel_count),
          channel_disable_frames(static_cast<std::uint64_t>(kChannelDisableTime * rate)) {
        static_assert(std::is_trivially_copyable_v<Command>);
        static_assert(std::is_trivially_copyable_v<Event>);
        static_assert(std::atomic<double>::is_always_lock_free);
        static_assert(std::atomic<float>::is_always_lock_free);
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
        playbacks.reserve(Server::kMaxVoices);
        pending_retire_voices.reserve(Server::kMaxVoices);
        pending_retire_layouts.reserve(Server::kMaxInFlightLayouts + 1);
        free_slots.reserve(Server::kMaxVoices);
        for (std::size_t i = Server::kMaxVoices; i > 0; --i) {
            free_slots.push_back(static_cast<std::uint16_t>(i - 1));
        }
    }

    ~Impl() override {
        Command cmd;
        while (command_queue.try_pop(cmd)) {
            if (cmd.kind == CommandKind::AddVoice) {
                delete static_cast<Node*>(cmd.ptr);
            } else if (cmd.kind == CommandKind::SwapLayout) {
                destroy_layout(static_cast<LayoutState*>(cmd.ptr));
            }
        }
        for (Node* node : playbacks) {
            delete node;
        }
        playbacks.clear();
        for (const Event& ev : pending_retire_voices) {
            delete static_cast<Node*>(ev.ptr);
        }
        pending_retire_voices.clear();
        for (const Event& ev : pending_retire_layouts) {
            destroy_layout(static_cast<LayoutState*>(ev.ptr));
        }
        pending_retire_layouts.clear();
        Event ev;
        while (event_queue.try_pop(ev)) {
            if (ev.kind == EventKind::RetireVoice) {
                delete static_cast<Node*>(ev.ptr);
            } else if (ev.kind == EventKind::RetireLayout) {
                destroy_layout(static_cast<LayoutState*>(ev.ptr));
            }
        }
        destroy_layout(active_layout);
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
        if (slot < Server::kMaxVoices) {
            voice_shadows[slot] = {};
            voice_status[slot].state.store(static_cast<std::uint8_t>(Server::VoiceState::Inactive),
                                           std::memory_order_relaxed);
            voice_status[slot].completed.store(false, std::memory_order_relaxed);
            voice_status[slot].position.store(0.0, std::memory_order_relaxed);
            voice_status[slot].seq.store(0U, std::memory_order_release);
            free_slots.push_back(slot);
        }
    }

    void record_completed(PlaybackId id, double pos) {
        if (id == 0U) {
            return;
        }
        auto found = completed_voices.find(id);
        if (found != completed_voices.end()) {
            found->second = pos;
            return;
        }
        completed_order.push_back(id);
        completed_voices.emplace(id, pos);
        while (completed_order.size() > kMaxCompletedVoices) {
            const PlaybackId oldest = completed_order.front();
            completed_order.pop_front();
            completed_voices.erase(oldest);
        }
    }

    void erase_completed(PlaybackId id) {
        tracked_completion_ids.erase(id);
        tracked_completed_voices.erase(id);
        tracked_failed_voices.erase(id);
        if (completed_voices.erase(id) > 0) {
            completed_order.remove(id);
        }
        if (failed_voices.erase(id) > 0) {
            failed_order.remove(id);
        }
    }

    void record_failed(PlaybackId id, std::string error) {
        if (id == 0U) {
            return;
        }
        if (error.empty()) {
            error = "audio stream failed to decode";
        }
        auto found = failed_voices.find(id);
        if (found != failed_voices.end()) {
            found->second = std::move(error);
            return;
        }
        failed_order.push_back(id);
        failed_voices.emplace(id, std::move(error));
        while (failed_order.size() > kMaxCompletedVoices) {
            const PlaybackId oldest = failed_order.front();
            failed_order.pop_front();
            failed_voices.erase(oldest);
        }
    }

    void collect_clip_changes(Node& node, bool sync_owned) {
        if (node.playback == nullptr || node.discard_clips.load(std::memory_order_acquire)) {
            return;
        }
        const bool protected_owner =
            sync_owned || node.retain_clips.load(std::memory_order_acquire);
        std::vector<ClipChange> buf;
        node.playback->take_clip_changes(buf);
        if (buf.empty()) {
            return;
        }
        auto found = pending_clip_changes.find(node.id);
        if (found == pending_clip_changes.end()) {
            pending_clip_order.push_back(node.id);
            const auto order_it = std::prev(pending_clip_order.end());
            auto [inserted, ok] = pending_clip_changes.emplace(
                node.id, PendingClipEntry{
                             .changes = {}, .order_it = order_it, .sync_owned = protected_owner});
            static_cast<void>(ok);
            found = inserted;
            if (!protected_owner) {
                ++rt_pending_clip_count;
            }
        } else if (protected_owner && !found->second.sync_owned) {
            found->second.sync_owned = true;
            if (rt_pending_clip_count > 0) {
                --rt_pending_clip_count;
            }
        }
        for (ClipChange& change : buf) {
            found->second.changes.push_back(std::move(change));
        }
        while (rt_pending_clip_count > kMaxPendingClipChangeVoices && !pending_clip_order.empty()) {
            bool evicted = false;
            for (auto it = pending_clip_order.begin(); it != pending_clip_order.end(); ++it) {
                const auto entry = pending_clip_changes.find(*it);
                if (entry == pending_clip_changes.end()) {
                    pending_clip_order.erase(it);
                    evicted = true;
                    break;
                }
                if (entry->second.sync_owned) {
                    continue;
                }
                pending_clip_order.erase(it);
                pending_clip_changes.erase(entry);
                --rt_pending_clip_count;
                evicted = true;
                break;
            }
            if (!evicted) {
                break;
            }
        }
    }

    [[nodiscard]] static double node_position(const Node& node, double fallback = 0.0) noexcept {
        if (node.natural_finish) {
            return node.finish_position;
        }
        return node.playback != nullptr ? node.playback->position() : fallback;
    }

    void retire_node_main(Node* node, bool sync_owned = false) {
        if (node == nullptr) {
            return;
        }
        collect_clip_changes(*node, sync_owned);
        const bool is_tracked = tracked_completion_ids.contains(node->id);
        const bool failed =
            node->failed || (node->playback != nullptr && node->playback->has_error());
        const bool completed = !failed && node->natural_finish &&
                               !node->stop_requested.load(std::memory_order_acquire) &&
                               !node->discard_clips.load(std::memory_order_acquire);
        const double final_pos = node_position(*node);
        if (failed) {
            std::string msg = node->playback != nullptr ? node->playback->error_message()
                                                        : std::string("audio stream failed");
            if (msg.empty()) {
                msg = "audio stream failed to decode";
            }
            if (is_tracked) {
                tracked_failed_voices[node->id] = std::move(msg);
                tracked_completion_ids.erase(node->id);
            } else {
                record_failed(node->id, std::move(msg));
            }
        } else if (completed) {
            if (is_tracked) {
                tracked_completed_voices[node->id] = final_pos;
            } else {
                record_completed(node->id, final_pos);
            }
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_server_natural_complete_hook != nullptr) {
                g_server_natural_complete_hook(g_server_natural_complete_ctx, node->id);
            }
#endif
        } else if (is_tracked) {
            tracked_completion_ids.erase(node->id);
        }
        if (node->slot < Server::kMaxVoices) {
            store_voice_status(voice_status[node->slot], Server::VoiceState::Finished, final_pos,
                               completed, failed);
        }
        release_slot(node->slot);
        retired_voices.fetch_add(1, std::memory_order_relaxed);
        delete node;
    }

    void retire_layout_main(LayoutState* layout) {
        if (layout == nullptr) {
            return;
        }
        if (in_flight_layouts > 0) {
            --in_flight_layouts;
        }
        retired_layouts.fetch_add(1, std::memory_order_relaxed);
        destroy_layout(layout);
    }

    [[nodiscard]] std::uint16_t find_shadow_slot(PlaybackId id) const {
        if (id == 0) {
            return kInvalidSlot;
        }
        for (std::size_t i = 0; i < Server::kMaxVoices; ++i) {
            if (voice_shadows[i].id == id) {
                return static_cast<std::uint16_t>(i);
            }
        }
        return kInvalidSlot;
    }

    static Server::VoiceState map_node_state(State state) noexcept {
        switch (state) {
        case State::Playing:
            return Server::VoiceState::Active;
        case State::Paused:
        case State::FadeOutToPause:
            return Server::VoiceState::Paused;
        case State::FadeOutToDeletion:
            return Server::VoiceState::Stopping;
        case State::AwaitingDeletion:
            return Server::VoiceState::Finished;
        }
        return Server::VoiceState::Inactive;
    }

    void update_voice_status(const Node& node) {
        if (node.slot >= Server::kMaxVoices) {
            return;
        }
        VoiceStatus& st = voice_status[node.slot];
        const Server::VoiceState s = map_node_state(node.state);
        const bool completed = !node.failed && node.natural_finish &&
                               !node.stop_requested.load(std::memory_order_acquire);
        const double pos = node_position(node, st.position.load(std::memory_order_relaxed));
        store_voice_status(st, s, pos, completed, node.failed);
    }

    void emit_voice_event(const Event& ev) noexcept {
        if (!event_queue.try_push(ev) &&
            pending_retire_voices.size() < pending_retire_voices.capacity()) {
            pending_retire_voices.push_back(ev);
        }
    }

    void emit_layout_event(const Event& ev) noexcept {
        if (!event_queue.try_push(ev) &&
            pending_retire_layouts.size() < pending_retire_layouts.capacity()) {
            pending_retire_layouts.push_back(ev);
        }
    }

    void flush_pending_retire() noexcept {
        while (!pending_retire_voices.empty()) {
            if (!event_queue.try_push(pending_retire_voices.back())) {
                return;
            }
            pending_retire_voices.pop_back();
        }
        while (!pending_retire_layouts.empty()) {
            if (!event_queue.try_push(pending_retire_layouts.back())) {
                return;
            }
            pending_retire_layouts.pop_back();
        }
    }

    void poll_voice_mailboxes(Node& node) noexcept {
        if (node.stop_requested.load(std::memory_order_acquire)) {
            if (node.playback != nullptr && !node.playback->is_playing() && !node.draining_tail) {
                node.playback->stop();
            }
            if (node.state != State::AwaitingDeletion) {
                node.state = State::FadeOutToDeletion;
                update_voice_status(node);
            }
        }
        const std::uint8_t pause_req = node.pause_mailbox.exchange(0U, std::memory_order_acq_rel);
        if (pause_req != 0U && node.state != State::FadeOutToDeletion &&
            node.state != State::AwaitingDeletion) {
            const bool want_pause = pause_req == 2U;
            if (!want_pause && node.state != State::Playing) {
                node.state = State::Playing;
                update_voice_status(node);
            } else if (want_pause && node.state != State::Paused &&
                       node.state != State::FadeOutToPause) {
                node.state = State::FadeOutToPause;
                update_voice_status(node);
            }
        }
        node.pitch_scale = node.pitch_mailbox.load(std::memory_order_relaxed);
        try_load_highshelf_mailbox(node);
        if (try_load_buses_mailbox(node) && active_layout != nullptr) {
            remap_node_buses(node, *active_layout);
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
                poll_voice_mailboxes(*node);
                playbacks.push_back(node);
                active_voice_count.store(playbacks.size(), std::memory_order_release);
                update_voice_status(*node);
            } else {
                if (node->slot < Server::kMaxVoices) {
                    const double pos = node->playback != nullptr ? node->playback->position() : 0.0;
                    store_voice_status(voice_status[node->slot], Server::VoiceState::Retiring, pos,
                                       false);
                }
                emit_voice_event({.kind = EventKind::RetireVoice, .ptr = node});
            }
            return;
        }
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
                emit_layout_event({.kind = EventKind::RetireLayout, .ptr = old});
            }
            return;
        }
        }
    }

    void drain_commands(std::size_t max_commands, bool allow_layout_swap) {
        flush_pending_retire();
        std::size_t processed = 0;
        Command cmd;
        while (processed < max_commands && command_queue.try_peek(cmd)) {
            if (cmd.kind == CommandKind::SwapLayout && !allow_layout_swap) {
                break;
            }
            static_cast<void>(command_queue.try_pop(cmd));
            apply_command(cmd);
            ++processed;
        }
    }

    void begin_realtime_step(const Server::BusListener& bus_listener) {
        drain_commands(kMaxCommandsPerStep, true);
        mix_step(bus_listener, true);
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
            if (real_time_mode) {
                poll_voice_mailboxes(node);
            }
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
                node.draining_tail = false;
            }
            std::ranges::copy(node.lookahead, buf);
            std::fill_n(buf + kLookahead, kBufferSize, Frame{});
            if (node.draining_tail) {
                node.lookahead.fill({});
                node.draining_tail = false;
                node.failed = node.playback != nullptr && node.playback->has_error();
                node.natural_finish =
                    !node.failed && !node.stop_requested.load(std::memory_order_acquire);
                node.finish_position = node.playback != nullptr ? node.playback->position() : 0.0;
                node.state = State::AwaitingDeletion;
            } else {
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_server_before_mix_hook != nullptr) {
                    g_server_before_mix_hook(g_server_before_mix_ctx);
                }
#endif
                const int mixed =
                    node.playback->mix(&buf[kLookahead], node.pitch_scale, kBufferSize);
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
                        const bool reset_during_retire =
                            retire_reset_epoch != node.last_reset_epoch;
                        if (reset_during_retire) {
                            std::fill_n(buf, kLookahead, Frame{});
                            node.lookahead.fill({});
                            node.last_reset_epoch = retire_reset_epoch;
                        }
#ifdef SLASH_AUDIO_TEST_HOOKS
                        if (g_server_after_retire_hook != nullptr) {
                            g_server_after_retire_hook(g_server_after_retire_ctx);
                        }
#endif
                        const int valid_new = std::max(mixed, 0);
                        constexpr float kFadeoutBase = 0.94F;
                        float fadeout = 1;
                        for (int idx = kLookahead + valid_new; idx < kLookahead + kBufferSize;
                             ++idx) {
                            fadeout *= kFadeoutBase;
                            buf[idx] = buf[idx] * fadeout;
                        }
                        if (!reset_during_retire && !superseded && node.state == State::Playing &&
                            kLookahead + valid_new > kBufferSize) {
                            std::copy(buf + kBufferSize, buf + kBufferSize + kLookahead,
                                      node.lookahead.begin());
                            node.draining_tail = true;
                        } else {
                            node.lookahead.fill({});
                            node.failed = node.playback != nullptr && node.playback->has_error();
                            node.natural_finish =
                                !node.failed &&
                                (node.state == State::Playing ||
                                 node.state == State::FadeOutToPause) &&
                                !node.stop_requested.load(std::memory_order_acquire);
                            node.finish_position =
                                node.playback != nullptr ? node.playback->position() : 0.0;
                            node.state = State::AwaitingDeletion;
                        }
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
                if (dead->slot < Server::kMaxVoices) {
                    const bool completed = !dead->failed && dead->natural_finish &&
                                           !dead->stop_requested.load(std::memory_order_acquire);
                    const double final_pos = node_position(*dead);
                    store_voice_status(voice_status[dead->slot],
                                       real_time_mode ? Server::VoiceState::Retiring
                                                      : Server::VoiceState::Finished,
                                       final_pos, completed, dead->failed);
                }
                if (real_time_mode) {
                    emit_voice_event({.kind = EventKind::RetireVoice, .ptr = dead});
                } else {
                    retire_node_main(dead, true);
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
                        if (!real_time_mode && listener) {
                            listener(i, k, {});
                        }
                        continue;
                    }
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
            if (real_time_mode && bus.history_ring != nullptr) {
                bus.history_ring->push_block(bus.channels);
            }
        }
        mix_frames += kBufferSize;
        to_mix = kBufferSize;
    }

    void update_bus_effects(Bus& bus, const BusSettings& settings, int ch_count) {
        bus.effects.clear();
        bus.channels.clear();
        bus.channels.resize(static_cast<std::size_t>(ch_count));
        const auto ring_blocks =
            history_seconds > 0.0
                ? std::max<std::size_t>(
                      static_cast<std::size_t>(std::ceil((history_seconds * rate_) / kBufferSize)) +
                          2U,
                      8U)
                : std::size_t{0};
        if (ring_blocks > 0) {
            bus.history_ring = std::make_unique<BusHistoryRing>(ring_blocks, ch_count);
        } else {
            bus.history_ring.reset();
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

    std::unique_ptr<LayoutState> build_layout(const BusLayout& layout_in, SpeakerMode mode) {
        const int ch_count = audio::channel_count(mode);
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
        state->speakers = mode;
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

    struct BusFieldRevisions {
        std::uint64_t volume_db = 0;
        std::uint64_t mute = 0;
        std::uint64_t solo = 0;
        std::uint64_t bypass_effects = 0;
        std::vector<std::uint64_t> effects_enabled;
    };

    void reset_bus_revisions(const BusLayout& layout) {
        ++layout_generation;
        bus_revisions.clear();
        bus_revisions.resize(layout.buses.size());
        for (std::size_t i = 0; i < layout.buses.size(); ++i) {
            bus_revisions[i].effects_enabled.assign(layout.buses[i].effects.size(), 0U);
        }
    }

    static constexpr std::uint16_t kInvalidSlot = 0xFFFFU;

    int rate_;
    int channels;
    SpeakerMode main_speakers = SpeakerMode::Stereo;
    double history_seconds = 0.0;
    LayoutState* active_layout = nullptr;
    LayoutState* main_layout = nullptr;
    const BusLayout* building_layout = nullptr;
    std::uint64_t layout_generation = 0;
    std::vector<BusFieldRevisions> bus_revisions;
    std::vector<std::string> target_names;
    std::vector<Node*> playbacks;
    std::vector<Event> pending_retire_voices;
    std::vector<Event> pending_retire_layouts;
    std::vector<std::uint16_t> free_slots;
    std::array<VoiceShadow, Server::kMaxVoices> voice_shadows{};
    std::array<VoiceStatus, Server::kMaxVoices> voice_status{};
    static constexpr std::size_t kMaxCompletedVoices = 512;
    std::unordered_map<PlaybackId, PendingClipEntry> pending_clip_changes;
    std::unordered_set<PlaybackId> retained_ids;
    std::list<PlaybackId> pending_clip_order;
    std::unordered_map<PlaybackId, double> completed_voices;
    std::list<PlaybackId> completed_order;
    std::unordered_map<PlaybackId, std::string> failed_voices;
    std::list<PlaybackId> failed_order;
    std::unordered_set<PlaybackId> tracked_completion_ids;
    std::unordered_map<PlaybackId, double> tracked_completed_voices;
    std::unordered_map<PlaybackId, std::string> tracked_failed_voices;
    std::size_t rt_pending_clip_count = 0;
    SpscRing<Command> command_queue{kCommandQueueSize};
    SpscRing<Event> event_queue{kEventQueueSize};
    std::vector<Frame> mix_buffer = std::vector<Frame>(kBufferSize + kLookahead);
    std::array<std::vector<Frame>, kMaxChannels> temp_buffer{
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize),
        std::vector<Frame>(kBufferSize), std::vector<Frame>(kBufferSize)};
    int to_mix = 0;
    std::uint64_t mix_frames = 0;
    std::uint64_t channel_disable_frames;
    float channel_disable_threshold = db_to_linear(kChannelDisableThresholdDb);
    PlaybackId next_id = 1;
    std::size_t in_flight_layouts = 0;
    std::atomic<std::size_t> active_voice_count{0};
    std::atomic<std::size_t> retired_voices{0};
    std::atomic<std::size_t> retired_layouts{0};
    mutable std::atomic<std::uint64_t> find_bus_calls{0};
    std::shared_ptr<StreamDecoderPool> stream_pool = std::make_shared<StreamDecoderPool>();
};

Server::Server(int mix_rate, SpeakerMode speakers)
    : impl_(std::make_unique<Impl>(mix_rate, audio::channel_count(speakers))), mix_rate_(mix_rate),
      speakers_(speakers) {
    impl_->main_speakers = speakers;
    const int buf_len = input_buffer_length_frames();
    if (buf_len > 0) {
        input_.logical_capacity = static_cast<std::size_t>(buf_len);
        input_.capacity = detail::try_next_power_of_two(input_.logical_capacity).value_or(0);
        input_.mask = input_.capacity > 0 ? input_.capacity - 1 : 0;
        if (input_.capacity > 0) {
            input_.slots = std::make_unique<InputSlot[]>(input_.capacity);
        }
    }
    static_cast<void>(set_layout(default_bus_layout()));
}

bool Server::set_real_time_impl(bool enabled) {
    const bool prev = real_time_.load(std::memory_order_acquire);
    if (enabled == prev) {
        return true;
    }
    if (enabled) {
        if (impl_->playbacks.size() > kMaxVoices) {
            return false;
        }
        for (Impl::Node* node : impl_->playbacks) {
            if (node->slot >= Server::kMaxVoices) {
                const std::uint16_t slot = impl_->alloc_slot();
                if (slot == Impl::kInvalidSlot) {
                    return false;
                }
                node->slot = slot;
                impl_->voice_shadows[slot] = {.id = node->id,
                                              .playback = node->playback.get(),
                                              .node = node,
                                              .category = node->category};
            }
            node->pitch_mailbox.store(node->pitch_scale, std::memory_order_relaxed);
            node->playback->set_stream_async(true);
            impl_->update_voice_status(*node);
        }
        if (impl_->active_layout != nullptr) {
            for (const auto& bus : impl_->active_layout->buses) {
                if (bus->history_ring != nullptr) {
                    bus->history_ring->reset_quiescent();
                }
            }
        }
        real_time_.store(true, std::memory_order_release);
        impl_->stream_pool->start();
        return true;
    }
    impl_->stream_pool->shutdown();
    impl_->to_mix = 0;
    impl_->drain_commands(std::numeric_limits<std::size_t>::max(), true);
    for (const Impl::Event& ev : impl_->pending_retire_voices) {
        impl_->retire_node_main(static_cast<Impl::Node*>(ev.ptr));
    }
    impl_->pending_retire_voices.clear();
    for (const Impl::Event& ev : impl_->pending_retire_layouts) {
        impl_->retire_layout_main(static_cast<Impl::LayoutState*>(ev.ptr));
    }
    impl_->pending_retire_layouts.clear();
    pump_events();
    for (auto it = impl_->playbacks.begin(); it != impl_->playbacks.end();) {
        Impl::Node* node = *it;
        impl_->poll_voice_mailboxes(*node);
        if (node->state == Impl::State::AwaitingDeletion ||
            node->state == Impl::State::FadeOutToDeletion) {
            it = impl_->playbacks.erase(it);
            impl_->active_voice_count.store(impl_->playbacks.size(), std::memory_order_release);
            impl_->retire_node_main(node);
            continue;
        }
        node->playback->set_stream_async(false);
        ++it;
    }
    impl_->main_layout = impl_->active_layout;
    real_time_.store(false, std::memory_order_release);
    return true;
}

bool Server::set_real_time(bool enabled) {
    if (rt_consumer_token_.load(std::memory_order_acquire) != 0) {
        return false;
    }
    return set_real_time_impl(enabled);
}

std::uint64_t Server::bind_consumer() {
    if (real_time_.load(std::memory_order_acquire)) {
        return 0;
    }
    std::uint64_t token = g_next_consumer_token.fetch_add(1U, std::memory_order_relaxed);
    if (token == 0U) {
        token = g_next_consumer_token.fetch_add(1U, std::memory_order_relaxed);
    }
    std::uint64_t expected = 0U;
    if (!rt_consumer_token_.compare_exchange_strong(expected, token, std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) {
        return 0;
    }
    if (real_time_.load(std::memory_order_acquire) || !set_real_time_impl(true)) {
        rt_consumer_token_.store(0U, std::memory_order_release);
        return 0;
    }
    return token;
}

bool Server::unbind_consumer(std::uint64_t token) {
    if (token == 0U || rt_consumer_token_.load(std::memory_order_acquire) != token) {
        return false;
    }
    static_cast<void>(set_real_time_impl(false));
    rt_consumer_token_.store(0U, std::memory_order_release);
    return true;
}

bool Server::set_history_seconds(double seconds) {
    const double clamped = std::max(seconds, 0.0);
    if (clamped == impl_->history_seconds) {
        return true;
    }
    const double prev = impl_->history_seconds;
    impl_->history_seconds = clamped;
    if (!set_layout(layout_)) {
        impl_->history_seconds = prev;
        return false;
    }
    return true;
}

void Server::pump_events() {
    Impl::Event ev;
    while (impl_->event_queue.try_pop(ev)) {
        switch (ev.kind) {
        case Impl::EventKind::RetireVoice:
            impl_->retire_node_main(static_cast<Impl::Node*>(ev.ptr));
            break;
        case Impl::EventKind::RetireLayout:
            impl_->retire_layout_main(static_cast<Impl::LayoutState*>(ev.ptr));
            break;
        }
    }
    if (impl_->main_layout != nullptr) {
        for (RecordInstance* record : impl_->main_layout->record_instances) {
            record->drain();
        }
    }
}

void Server::pump_streams() {
    if (impl_ != nullptr && impl_->stream_pool != nullptr && !impl_->stream_pool->running()) {
        impl_->stream_pool->pump_all();
    }
}

std::shared_ptr<StreamDecoderPool> Server::stream_decoder_pool() const noexcept {
    return impl_ != nullptr ? impl_->stream_pool : nullptr;
}

Server::HistoryBlockResult Server::drain_bus_history_block(int bus, std::span<Frame> out) {
    if (impl_->main_layout == nullptr || bus < 0 ||
        static_cast<std::size_t>(bus) >= impl_->main_layout->buses.size()) {
        return {};
    }
    auto& ring = impl_->main_layout->buses[static_cast<std::size_t>(bus)]->history_ring;
    return ring != nullptr ? ring->pop_block(out) : HistoryBlockResult{};
}

std::size_t Server::retired_voice_count() const noexcept {
    return impl_->retired_voices.load(std::memory_order_relaxed);
}

std::size_t Server::retired_layout_count() const noexcept {
    return impl_->retired_layouts.load(std::memory_order_relaxed);
}

std::size_t Server::in_flight_layout_count() const noexcept {
    return impl_->in_flight_layouts;
}

std::size_t Server::streaming_buffer_bytes() const noexcept {
    if (impl_ == nullptr) {
        return 0;
    }
    std::size_t total = 0;
    if (real_time()) {
        for (const auto& shadow : impl_->voice_shadows) {
            if (shadow.id != 0 && shadow.playback != nullptr) {
                total += shadow.playback->buffer_bytes();
            }
        }
        return total;
    }
    for (const Impl::Node* node : impl_->playbacks) {
        if (node != nullptr && node->playback != nullptr) {
            total += node->playback->buffer_bytes();
        }
    }
    return total;
}

std::size_t Server::streaming_voice_count() const noexcept {
    if (impl_ == nullptr) {
        return 0;
    }
    std::size_t count = 0;
    if (real_time()) {
        for (const auto& shadow : impl_->voice_shadows) {
            if (shadow.id != 0 && shadow.playback != nullptr &&
                shadow.playback->buffer_bytes() > 0) {
                ++count;
            }
        }
        return count;
    }
    for (const Impl::Node* node : impl_->playbacks) {
        if (node != nullptr && node->playback != nullptr && node->playback->buffer_bytes() > 0) {
            ++count;
        }
    }
    return count;
}

std::size_t Server::voice_buffer_bytes(PlaybackId id) const noexcept {
    if (impl_ == nullptr || id == 0U) {
        return 0;
    }
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot || impl_->voice_shadows[slot].playback == nullptr) {
            return 0;
        }
        return impl_->voice_shadows[slot].playback->buffer_bytes();
    }
    const Impl::Node* node = impl_->find(id);
    return (node != nullptr && node->playback != nullptr) ? node->playback->buffer_bytes() : 0;
}

Server::StreamingMemorySnapshot Server::streaming_memory_snapshot() const noexcept {
    StreamingMemorySnapshot snap;
    if (impl_ == nullptr) {
        return snap;
    }
    const auto accumulate = [&](const Playback* pb, VoiceCategory cat) noexcept {
        if (pb == nullptr) {
            return;
        }
        const std::size_t bytes = pb->buffer_bytes();
        if (bytes == 0) {
            return;
        }
        if (cat == VoiceCategory::Video) {
            snap.video_bytes += bytes;
            ++snap.video_voices;
        } else {
            snap.other_bytes += bytes;
            ++snap.other_voices;
        }
    };
    if (real_time()) {
        for (const auto& shadow : impl_->voice_shadows) {
            if (shadow.id != 0) {
                accumulate(shadow.playback, shadow.category);
            }
        }
        return snap;
    }
    for (const Impl::Node* node : impl_->playbacks) {
        if (node != nullptr) {
            accumulate(node->playback.get(), node->category);
        }
    }
    return snap;
}

bool Server::set_speaker_mode(SpeakerMode speakers) {
    if (speakers == speaker_mode()) {
        return true;
    }
    const int new_channels = audio::channel_count(speakers);
    if (real_time()) {
        if (impl_->in_flight_layouts >= kMaxInFlightLayouts) {
            return false;
        }
        std::unique_ptr<Impl::LayoutState> next = impl_->build_layout(layout_, speakers);
        Impl::LayoutState* raw = next.release();
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::SwapLayout, .ptr = raw})) {
            Impl::destroy_layout(raw);
            return false;
        }
        ++impl_->in_flight_layouts;
        impl_->main_layout = raw;
        impl_->main_speakers = speakers;
        speakers_.store(speakers, std::memory_order_release);
        return true;
    }
    speakers_.store(speakers, std::memory_order_release);
    impl_->main_speakers = speakers;
    impl_->channels = new_channels;
    std::unique_ptr<Impl::LayoutState> next = impl_->build_layout(layout_, speakers);
    Impl::LayoutState* old = impl_->active_layout;
    impl_->active_layout = next.release();
    impl_->main_layout = impl_->active_layout;
    Impl::destroy_layout(old);
    for (Impl::Node* node : impl_->playbacks) {
        Impl::remap_node_buses(*node, *impl_->active_layout);
    }
    return true;
}

Server::~Server() {
    rt_consumer_token_.store(0U, std::memory_order_release);
    if (impl_ != nullptr && impl_->stream_pool != nullptr) {
        impl_->stream_pool->shutdown();
    }
    impl_.reset();
}

bool Server::set_layout(const BusLayout& layout) {
    BusLayout next_layout = layout.buses.empty() ? default_bus_layout() : layout;
    next_layout.buses.front().name = "Master";
    if (real_time()) {
        if (impl_->in_flight_layouts >= kMaxInFlightLayouts) {
            return false;
        }
        std::unique_ptr<Impl::LayoutState> built =
            impl_->build_layout(next_layout, impl_->main_speakers);
        Impl::LayoutState* raw = built.release();
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::SwapLayout, .ptr = raw})) {
            Impl::destroy_layout(raw);
            return false;
        }
        ++impl_->in_flight_layouts;
        layout_ = std::move(next_layout);
        impl_->reset_bus_revisions(layout_);
        impl_->main_layout = raw;
        return true;
    }
    std::unique_ptr<Impl::LayoutState> built =
        impl_->build_layout(next_layout, impl_->main_speakers);
    layout_ = std::move(next_layout);
    impl_->reset_bus_revisions(layout_);
    Impl::LayoutState* old = impl_->active_layout;
    impl_->active_layout = built.release();
    impl_->main_layout = impl_->active_layout;
    Impl::destroy_layout(old);
    for (Impl::Node* node : impl_->playbacks) {
        Impl::remap_node_buses(*node, *impl_->active_layout);
    }
    return true;
}

std::uint64_t Server::layout_generation() const noexcept {
    return impl_->layout_generation;
}

std::uint64_t Server::bus_field_revision(int bus, BusField field, int effect) const {
    if (bus < 0 || static_cast<std::size_t>(bus) >= impl_->bus_revisions.size()) {
        return 0U;
    }
    const Impl::BusFieldRevisions& revs = impl_->bus_revisions[static_cast<std::size_t>(bus)];
    switch (field) {
    case BusField::VolumeDb:
        return revs.volume_db;
    case BusField::Mute:
        return revs.mute;
    case BusField::Solo:
        return revs.solo;
    case BusField::BypassEffects:
        return revs.bypass_effects;
    case BusField::EffectEnabled:
        if (effect < 0 || static_cast<std::size_t>(effect) >= revs.effects_enabled.size()) {
            return 0U;
        }
        return revs.effects_enabled[static_cast<std::size_t>(effect)];
    }
    return 0U;
}

int Server::bus_index(std::string_view name) const {
    for (std::size_t i = 0; i < layout_.buses.size(); ++i) {
        if (layout_.buses[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool Server::set_bus_volume_db(int bus, float volume_db) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return false;
    }
    const auto bi = static_cast<std::size_t>(bus);
    if (real_time()) {
        if (!impl_->command_queue.try_push(
                {.kind = Impl::CommandKind::SetBusVolumeDb, .index = bus, .value_a = volume_db})) {
            return false;
        }
        layout_.buses[bi].volume_db = volume_db;
        ++impl_->bus_revisions[bi].volume_db;
        return true;
    }
    layout_.buses[bi].volume_db = volume_db;
    impl_->active_layout->buses[bi]->volume_db = volume_db;
    ++impl_->bus_revisions[bi].volume_db;
    return true;
}

bool Server::set_bus_mute(int bus, bool mute) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return false;
    }
    const auto bi = static_cast<std::size_t>(bus);
    if (real_time()) {
        if (!impl_->command_queue.try_push(
                {.kind = Impl::CommandKind::SetBusMute, .flag = mute, .index = bus})) {
            return false;
        }
        layout_.buses[bi].mute = mute;
        ++impl_->bus_revisions[bi].mute;
        return true;
    }
    layout_.buses[bi].mute = mute;
    impl_->active_layout->buses[bi]->mute = mute;
    ++impl_->bus_revisions[bi].mute;
    return true;
}

bool Server::set_bus_solo(int bus, bool solo) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return false;
    }
    const auto bi = static_cast<std::size_t>(bus);
    if (real_time()) {
        if (!impl_->command_queue.try_push(
                {.kind = Impl::CommandKind::SetBusSolo, .flag = solo, .index = bus})) {
            return false;
        }
        layout_.buses[bi].solo = solo;
        ++impl_->bus_revisions[bi].solo;
        return true;
    }
    layout_.buses[bi].solo = solo;
    impl_->active_layout->buses[bi]->solo = solo;
    ++impl_->bus_revisions[bi].solo;
    return true;
}

bool Server::set_bus_bypass_effects(int bus, bool bypass) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return false;
    }
    const auto bi = static_cast<std::size_t>(bus);
    if (real_time()) {
        if (!impl_->command_queue.try_push(
                {.kind = Impl::CommandKind::SetBusBypass, .flag = bypass, .index = bus})) {
            return false;
        }
        layout_.buses[bi].bypass_effects = bypass;
        ++impl_->bus_revisions[bi].bypass_effects;
        return true;
    }
    layout_.buses[bi].bypass_effects = bypass;
    impl_->active_layout->buses[bi]->bypass = bypass;
    ++impl_->bus_revisions[bi].bypass_effects;
    return true;
}

bool Server::set_bus_effect_enabled(int bus, int effect, bool enabled) {
    if (bus < 0 || bus >= static_cast<int>(layout_.buses.size())) {
        return false;
    }
    const auto bi = static_cast<std::size_t>(bus);
    BusSettings& settings = layout_.buses[bi];
    if (effect < 0 || effect >= static_cast<int>(settings.effects.size())) {
        return false;
    }
    const auto ei = static_cast<std::size_t>(effect);
    if (real_time()) {
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::SetBusEffectEnabled,
                                            .flag = enabled,
                                            .index = bus,
                                            .sub_index = effect})) {
            return false;
        }
        settings.effects[ei].enabled = enabled;
        ++impl_->bus_revisions[bi].effects_enabled[ei];
        return true;
    }
    settings.effects[ei].enabled = enabled;
    impl_->active_layout->buses[bi]->effects[ei].enabled = enabled;
    ++impl_->bus_revisions[bi].effects_enabled[ei];
    return true;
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
                                 bool paused, VoiceCategory category) {
    const bool rt = real_time();
    std::uint16_t slot = Impl::kInvalidSlot;
    if (rt) {
        slot = impl_->alloc_slot();
        if (slot == Impl::kInvalidSlot) {
            return 0;
        }
    }
    PlaybackId id = 0;
    for (;;) {
        id = impl_->next_id++;
        if (id == 0U) {
            continue;
        }
        const bool in_use =
            (rt ? impl_->find_shadow_slot(id) != Impl::kInvalidSlot : impl_->find(id) != nullptr) ||
            impl_->pending_clip_changes.contains(id) || impl_->retained_ids.contains(id) ||
            impl_->completed_voices.contains(id) || impl_->failed_voices.contains(id) ||
            impl_->tracked_completion_ids.contains(id) ||
            impl_->tracked_completed_voices.contains(id) ||
            impl_->tracked_failed_voices.contains(id);
        if (!in_use) {
            break;
        }
    }
    auto node = std::make_unique<Impl::Node>();
    node->id = id;
    node->slot = slot;
    node->category = category;
    node->state = paused ? Impl::State::Paused : Impl::State::Playing;
    node->playback = std::move(playback);
    node->playback->attach(*this);
    node->playback->start(from_seconds);
    node->last_reset_epoch = node->playback->reset_epoch();
    const int bidx = Impl::find_bus_in_layout(layout_, bus);
    node->buses.count = 1;
    node->buses.items[0] = {impl_->intern_bus_name(bus), bidx, volume};
    node->pitch_scale = pitch_scale;
    node->pitch_mailbox.store(pitch_scale, std::memory_order_relaxed);
    if (rt) {
        Impl::Node* raw = node.release();
        const bool start_failed = raw->playback != nullptr && raw->playback->has_error();
        impl_->voice_shadows[slot] = {
            .id = id, .playback = raw->playback.get(), .node = raw, .category = category};
        Impl::store_voice_status(impl_->voice_status[slot],
                                 paused ? VoiceState::Paused : VoiceState::Active,
                                 raw->playback->position(), false, start_failed);
        if (!impl_->command_queue.try_push({.kind = Impl::CommandKind::AddVoice, .ptr = raw})) {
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

bool Server::set_channel_disable(float threshold_db, double seconds) {
    const float thresh = db_to_linear(threshold_db);
    const auto frames = static_cast<std::uint64_t>(std::max(seconds, 0.0) * impl_->mix_rate());
    if (real_time()) {
        return impl_->command_queue.try_push(
            {.kind = Impl::CommandKind::SetChannelDisable, .value_a = thresh, .frames = frames});
    }
    impl_->channel_disable_threshold = thresh;
    impl_->channel_disable_frames = frames;
    return true;
}

bool Server::stop(PlaybackId id) {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot || impl_->voice_shadows[slot].node == nullptr) {
            return false;
        }
        impl_->voice_shadows[slot].node->stop_requested.store(true, std::memory_order_release);
        return true;
    }
    Impl::Node* node = impl_->find(id);
    if (node == nullptr) {
        return false;
    }
    if (!node->playback->is_playing() && !node->draining_tail) {
        node->playback->stop();
    }
    if (node->state != Impl::State::AwaitingDeletion) {
        node->state = Impl::State::FadeOutToDeletion;
    }
    return true;
}

bool Server::set_paused(PlaybackId id, bool paused) {
#ifdef SLASH_AUDIO_TEST_HOOKS
    if (g_server_pause_hook != nullptr) {
        g_server_pause_hook(g_server_pause_ctx, id, paused);
    }
#endif
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot || impl_->voice_shadows[slot].node == nullptr) {
            return false;
        }
        impl_->voice_shadows[slot].node->pause_mailbox.store(
            paused ? std::uint8_t{2} : std::uint8_t{1}, std::memory_order_release);
        return true;
    }
    Impl::Node* node = impl_->find(id);
    if (node == nullptr) {
        return false;
    }
    const Impl::State old = node->state;
    if (!paused && old == Impl::State::Playing) {
        return true;
    }
    if (paused && (old == Impl::State::Paused || old == Impl::State::FadeOutToPause)) {
        return true;
    }
    if (old == Impl::State::FadeOutToDeletion || old == Impl::State::AwaitingDeletion) {
        return false;
    }
    node->state = paused ? Impl::State::FadeOutToPause : Impl::State::Playing;
    impl_->update_voice_status(*node);
    return true;
}

void Server::set_bus_exclusive(PlaybackId id, const std::string& bus, const Volumes& volume) {
    const int bidx = Impl::find_bus_in_layout(layout_, bus);
    Impl::FixedBusList list{};
    list.count = 1;
    list.items[0] = {impl_->intern_bus_name(bus), bidx, volume};
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            Impl::store_buses_mailbox(*impl_->voice_shadows[slot].node, list);
        }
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
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            Impl::store_buses_mailbox(*impl_->voice_shadows[slot].node, list);
        }
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->buses = list;
    }
}

void Server::set_highshelf(PlaybackId id, float linear_gain, float cutoff_hz) {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            Impl::store_highshelf_mailbox(*impl_->voice_shadows[slot].node, linear_gain, cutoff_hz);
        }
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->highshelf_gain = linear_gain;
        node->attenuation_cutoff_hz = cutoff_hz;
    }
}

void Server::set_pitch_scale(PlaybackId id, float pitch_scale) {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            impl_->voice_shadows[slot].node->pitch_mailbox.store(pitch_scale,
                                                                 std::memory_order_relaxed);
        }
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->pitch_scale = pitch_scale;
        node->pitch_mailbox.store(pitch_scale, std::memory_order_relaxed);
    }
}

Server::VoiceSnapshot Server::voice_snapshot(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot) {
            VoiceSnapshot snap{};
            const Impl::VoiceReadStatus status =
                Impl::load_voice_status(impl_->voice_status[slot], snap);
            if (status == Impl::VoiceReadStatus::Ok) {
                return snap;
            }
            if (status == Impl::VoiceReadStatus::Busy) {
                return {.state = VoiceState::Busy, .position = 0.0, .completed = false};
            }
        }
        const auto tfail = impl_->tracked_failed_voices.find(id);
        if (tfail != impl_->tracked_failed_voices.end()) {
            return {
                .state = VoiceState::Finished, .position = 0.0, .completed = false, .failed = true};
        }
        const auto fail = impl_->failed_voices.find(id);
        if (fail != impl_->failed_voices.end()) {
            return {
                .state = VoiceState::Finished, .position = 0.0, .completed = false, .failed = true};
        }
        const auto tracked = impl_->tracked_completed_voices.find(id);
        if (tracked != impl_->tracked_completed_voices.end()) {
            return {.state = VoiceState::Finished, .position = tracked->second, .completed = true};
        }
        const auto done = impl_->completed_voices.find(id);
        if (done != impl_->completed_voices.end()) {
            return {.state = VoiceState::Finished, .position = done->second, .completed = true};
        }
        return {};
    }
    const Impl::Node* node = impl_->find(id);
    if (node != nullptr) {
        const bool failed =
            node->failed || (node->playback != nullptr && node->playback->has_error());
        const bool completed = !failed && node->natural_finish &&
                               !node->stop_requested.load(std::memory_order_acquire);
        const double pos = Impl::node_position(*node);
        return {.state = Impl::map_node_state(node->state),
                .position = pos,
                .completed = completed,
                .failed = failed};
    }
    const auto tfail = impl_->tracked_failed_voices.find(id);
    if (tfail != impl_->tracked_failed_voices.end()) {
        return {.state = VoiceState::Finished, .position = 0.0, .completed = false, .failed = true};
    }
    const auto fail = impl_->failed_voices.find(id);
    if (fail != impl_->failed_voices.end()) {
        return {.state = VoiceState::Finished, .position = 0.0, .completed = false, .failed = true};
    }
    const auto tracked = impl_->tracked_completed_voices.find(id);
    if (tracked != impl_->tracked_completed_voices.end()) {
        return {.state = VoiceState::Finished, .position = tracked->second, .completed = true};
    }
    const auto done = impl_->completed_voices.find(id);
    if (done != impl_->completed_voices.end()) {
        return {.state = VoiceState::Finished, .position = done->second, .completed = true};
    }
    return {};
}

std::string Server::voice_error(PlaybackId id) const {
    if (id == 0U) {
        return {};
    }
    if (const auto tfail = impl_->tracked_failed_voices.find(id);
        tfail != impl_->tracked_failed_voices.end()) {
        return tfail->second;
    }
    if (const auto fail = impl_->failed_voices.find(id); fail != impl_->failed_voices.end()) {
        return fail->second;
    }
    if (const Playback* pb = playback(id); pb != nullptr && pb->has_error()) {
        return pb->error_message();
    }
    return {};
}

void Server::track_completion(PlaybackId id) {
    if (id == 0U) {
        return;
    }
    if (const auto done = impl_->completed_voices.find(id); done != impl_->completed_voices.end()) {
        impl_->tracked_completion_ids.insert(id);
        impl_->tracked_completed_voices[id] = done->second;
        impl_->completed_voices.erase(done);
        impl_->completed_order.remove(id);
        return;
    }
    impl_->tracked_completion_ids.insert(id);
}

void Server::clear_completed(PlaybackId id) {
    impl_->erase_completed(id);
}

Server::VoiceState Server::voice_state(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return VoiceState::Inactive;
        }
        return static_cast<VoiceState>(
            impl_->voice_status[slot].state.load(std::memory_order_acquire));
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? Impl::map_node_state(node->state) : VoiceState::Inactive;
}

bool Server::is_active(PlaybackId id) const {
    return voice_state(id) == VoiceState::Active;
}

bool Server::is_paused(PlaybackId id) const {
    return voice_state(id) == VoiceState::Paused;
}

double Server::position(PlaybackId id) const {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return 0.0;
        }
        VoiceSnapshot snap{};
        if (Impl::load_voice_status(impl_->voice_status[slot], snap) == Impl::VoiceReadStatus::Ok) {
            return snap.position;
        }
        return impl_->voice_status[slot].position.load(std::memory_order_relaxed);
    }
    const Impl::Node* node = impl_->find(id);
    return node != nullptr ? node->playback->position() : 0.0;
}

void Server::take_clip_changes(PlaybackId id, std::vector<ClipChange>& changes) {
    const auto found = impl_->pending_clip_changes.find(id);
    if (found != impl_->pending_clip_changes.end()) {
        for (ClipChange& change : found->second.changes) {
            changes.push_back(std::move(change));
        }
        if (!found->second.sync_owned && impl_->rt_pending_clip_count > 0) {
            --impl_->rt_pending_clip_count;
        }
        impl_->pending_clip_order.erase(found->second.order_it);
        impl_->pending_clip_changes.erase(found);
    }
    if (Playback* pb = playback(id); pb != nullptr) {
        pb->take_clip_changes(changes);
    }
}

void Server::retain_clip_changes(PlaybackId id) {
    if (id == 0) {
        return;
    }
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            impl_->retained_ids.insert(id);
            impl_->voice_shadows[slot].node->retain_clips.store(true, std::memory_order_release);
        }
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        impl_->retained_ids.insert(id);
        node->retain_clips.store(true, std::memory_order_release);
    }
}

void Server::release_retained_id(PlaybackId id) {
    if (id == 0) {
        return;
    }
    impl_->retained_ids.erase(id);
    impl_->erase_completed(id);
}

void Server::discard_clip_changes(PlaybackId id) {
    if (id == 0) {
        return;
    }
    impl_->retained_ids.erase(id);
    const auto found = impl_->pending_clip_changes.find(id);
    if (found != impl_->pending_clip_changes.end()) {
        if (!found->second.sync_owned && impl_->rt_pending_clip_count > 0) {
            --impl_->rt_pending_clip_count;
        }
        impl_->pending_clip_order.erase(found->second.order_it);
        impl_->pending_clip_changes.erase(found);
    }
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot != Impl::kInvalidSlot && impl_->voice_shadows[slot].node != nullptr) {
            impl_->voice_shadows[slot].node->discard_clips.store(true, std::memory_order_release);
        }
        return;
    }
    if (Impl::Node* node = impl_->find(id); node != nullptr) {
        node->discard_clips.store(true, std::memory_order_release);
    }
}

Playback* Server::playback(PlaybackId id) {
    if (real_time()) {
        const std::uint16_t slot = impl_->find_shadow_slot(id);
        if (slot == Impl::kInvalidSlot) {
            return nullptr;
        }
        const auto st = static_cast<VoiceState>(
            impl_->voice_status[slot].state.load(std::memory_order_acquire));
        if (st == VoiceState::Inactive || st == VoiceState::Retiring ||
            st == VoiceState::Finished) {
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
        const auto st = static_cast<VoiceState>(
            impl_->voice_status[slot].state.load(std::memory_order_acquire));
        if (st == VoiceState::Inactive || st == VoiceState::Retiring ||
            st == VoiceState::Finished) {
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
#ifdef SLASH_AUDIO_TEST_HOOKS
    if (g_server_input_release_hook != nullptr) {
        g_server_input_release_hook(g_server_input_release_ctx);
    }
#endif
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
    if (real_time()) {
        return;
    }
    mix_internal(out, true, false);
}

void Server::mix_realtime(std::span<Frame> out) {
    if (!real_time() || rt_consumer_token_.load(std::memory_order_acquire) != 0U) {
        std::ranges::fill(out, Frame{});
        return;
    }
    mix_internal(out, false, true);
}

Server::MixResult Server::mix_realtime_chunk_impl(std::span<Frame> out, int max_frames) {
    if (!real_time() || max_frames == 0) {
        return {.frames = 0, .speakers = speakers_.load(std::memory_order_acquire)};
    }
    if (impl_->to_mix == 0) {
        impl_->begin_realtime_step(bus_listener_);
    }
    const SpeakerMode active_speakers =
        impl_->active_layout != nullptr ? impl_->active_layout->speakers : SpeakerMode::Stereo;
    const auto cs = static_cast<std::size_t>(audio::channel_count(active_speakers));
    if (cs == 0 || out.size() < cs) {
        return {.frames = 0, .speakers = active_speakers};
    }
    const std::size_t buf_cap = out.size() / cs;
    const std::size_t req_cap =
        max_frames > 0 ? std::min(buf_cap, static_cast<std::size_t>(max_frames)) : buf_cap;
    const auto to_copy = std::min<std::size_t>(static_cast<std::size_t>(impl_->to_mix), req_cap);
    const Impl::Bus& master = *impl_->active_layout->buses.front();
    const std::size_t from = kBufferSize - static_cast<std::size_t>(impl_->to_mix);
    for (std::size_t k = 0; k < cs; ++k) {
        const Impl::Channel& channel = master.channels[k];
        for (std::size_t j = 0; j < to_copy; ++j) {
            Frame& dest = out[(j * cs) + k];
            if (channel.active) {
                const Frame& frame = channel.buffer[from + j];
                dest = {std::clamp(frame.left, -1.0F, 1.0F), std::clamp(frame.right, -1.0F, 1.0F)};
            } else {
                dest = {};
            }
        }
    }
    impl_->to_mix -= static_cast<int>(to_copy);
    mixed_frames_.fetch_add(to_copy, std::memory_order_relaxed);
    return {.frames = to_copy, .speakers = active_speakers};
}

Server::MixResult Server::mix_realtime_chunk(std::span<Frame> out, int max_frames) {
    if (rt_consumer_token_.load(std::memory_order_acquire) != 0U) {
        return {.frames = 0, .speakers = speakers_.load(std::memory_order_acquire)};
    }
    return mix_realtime_chunk_impl(out, max_frames);
}

Server::MixResult Server::mix_realtime_chunk(std::uint64_t token, std::span<Frame> out,
                                             int max_frames) {
    if (token == 0U || rt_consumer_token_.load(std::memory_order_acquire) != token) {
        return {.frames = 0, .speakers = speakers_.load(std::memory_order_acquire)};
    }
    return mix_realtime_chunk_impl(out, max_frames);
}

void Server::mix_internal(std::span<Frame> out, bool drain_records, bool real_time_mode) {
    if (out.empty()) {
        return;
    }
    if (real_time_mode && impl_->to_mix == 0) {
        impl_->begin_realtime_step(bus_listener_);
    }
    const auto cs = static_cast<std::size_t>(impl_->channels);
    const std::size_t frames = cs > 0 ? out.size() / cs : 0;
    std::size_t done = 0;
    while (done < frames) {
        if (impl_->to_mix == 0) {
            if (real_time_mode) {
                impl_->begin_realtime_step(bus_listener_);
            } else {
                impl_->mix_step(bus_listener_, false);
                if (drain_records) {
                    impl_->drain_records_if_half_full();
                }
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
struct ServerTestHooksAccess {
    static void set_next_id(Server& server, Server::PlaybackId next_id) noexcept {
        server.impl_->next_id = next_id;
    }
    static std::size_t pending_clip_order_size(const Server& server) noexcept {
        return server.impl_->pending_clip_order.size();
    }
    static Server::PlaybackId latest_video_voice_id(const Server& server) noexcept {
        if (server.impl_ == nullptr) {
            return 0;
        }
        Server::PlaybackId best = 0;
        if (server.real_time()) {
            for (const auto& shadow : server.impl_->voice_shadows) {
                if (shadow.id != 0 && shadow.category == Server::VoiceCategory::Video &&
                    shadow.id > best) {
                    best = shadow.id;
                }
            }
            return best;
        }
        for (const Server::Impl::Node* node : server.impl_->playbacks) {
            if (node != nullptr && node->category == Server::VoiceCategory::Video &&
                node->id > best) {
                best = node->id;
            }
        }
        return best;
    }
    static void set_voice_status_seq(Server& server, Server::PlaybackId id,
                                     std::uint64_t seq) noexcept {
        const std::uint16_t slot = server.impl_->find_shadow_slot(id);
        if (slot != Server::Impl::kInvalidSlot) {
            server.impl_->voice_status[slot].seq.store(seq, std::memory_order_release);
        }
    }
    static std::uint64_t voice_status_seq(const Server& server, Server::PlaybackId id) noexcept {
        const std::uint16_t slot = server.impl_->find_shadow_slot(id);
        if (slot != Server::Impl::kInvalidSlot) {
            return server.impl_->voice_status[slot].seq.load(std::memory_order_acquire);
        }
        return 0U;
    }
    static void set_stream_pool_running(Server& server, bool value) noexcept {
        if (server.impl_ != nullptr && server.impl_->stream_pool != nullptr) {
            server.impl_->stream_pool->set_paused_for_testing(!value);
        }
    }
};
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
void set_server_natural_complete_hook_for_testing(void (*fn)(void*, Server::PlaybackId),
                                                  void* ctx) noexcept {
    g_server_natural_complete_hook = fn;
    g_server_natural_complete_ctx = ctx;
}
void set_server_input_active_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_input_active_hook = fn;
    g_server_input_active_ctx = ctx;
}
void set_server_layout_destroy_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_layout_destroy_hook = fn;
    g_server_layout_destroy_ctx = ctx;
}
void set_server_input_release_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_input_release_hook = fn;
    g_server_input_release_ctx = ctx;
}
void set_server_history_read_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_server_history_read_hook = fn;
    g_server_history_read_ctx = ctx;
}
void set_server_pause_hook_for_testing(void (*fn)(void*, std::uint32_t, bool), void* ctx) noexcept {
    g_server_pause_hook = fn;
    g_server_pause_ctx = ctx;
}
void set_server_next_id_for_testing(Server& server, std::uint32_t next_id) noexcept {
    ServerTestHooksAccess::set_next_id(server, next_id);
}
void set_server_voice_status_seq_for_testing(Server& server, Server::PlaybackId id,
                                             std::uint64_t seq) noexcept {
    ServerTestHooksAccess::set_voice_status_seq(server, id, seq);
}
std::uint64_t server_voice_status_seq_for_testing(const Server& server,
                                                  Server::PlaybackId id) noexcept {
    return ServerTestHooksAccess::voice_status_seq(server, id);
}
void set_stream_pool_running_for_testing(Server& server, bool value) noexcept {
    ServerTestHooksAccess::set_stream_pool_running(server, value);
}
std::size_t server_pending_clip_order_size_for_testing(const Server& server) noexcept {
    return ServerTestHooksAccess::pending_clip_order_size(server);
}
Server::PlaybackId latest_video_voice_id_for_testing(const Server& server) noexcept {
    return ServerTestHooksAccess::latest_video_voice_id(server);
}
}
#endif

}
