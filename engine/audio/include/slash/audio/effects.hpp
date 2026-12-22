// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace slash::audio {

class MixContext {
public:
    MixContext() = default;
    virtual ~MixContext() = default;
    MixContext(const MixContext&) = delete;
    MixContext& operator=(const MixContext&) = delete;
    MixContext(MixContext&&) = delete;
    MixContext& operator=(MixContext&&) = delete;

    [[nodiscard]] virtual int mix_rate() const = 0;
    [[nodiscard]] virtual Frame* bus_buffer(std::string_view bus, int channel) = 0;
    [[nodiscard]] virtual Frame* bus_buffer_at(int bus_index, int channel) {
        (void)bus_index;
        (void)channel;
        return nullptr;
    }
    [[nodiscard]] virtual int bus_index(std::string_view bus) const {
        (void)bus;
        return -1;
    }
};

class EffectInstance {
public:
    EffectInstance() = default;
    virtual ~EffectInstance() = default;
    EffectInstance(const EffectInstance&) = delete;
    EffectInstance& operator=(const EffectInstance&) = delete;
    EffectInstance(EffectInstance&&) = delete;
    EffectInstance& operator=(EffectInstance&&) = delete;

    virtual void process(const Frame* src, Frame* dst, int frames) = 0;
    [[nodiscard]] virtual bool process_silence() const { return false; }
    virtual void resolve_buses(const MixContext& /*context*/) {}
};

class SpectrumAnalyzerInstance final : public EffectInstance {
public:
    enum class MagnitudeMode : std::uint8_t { Average, Max };

    SpectrumAnalyzerInstance(int fft_size, int mix_rate);

    void process(const Frame* src, Frame* dst, int frames) override;

    [[nodiscard]] Frame
    magnitude_for_frequency_range(float from_hz, float to_hz,
                                  MagnitudeMode mode = MagnitudeMode::Max) const;

private:
    int fft_size_;
    float mix_rate_;
    std::vector<float> temporal_fft_;
    int temporal_fft_pos_ = 0;
    std::array<std::vector<Frame>, 3> magnitudes_;
    std::size_t write_slot_ = 2;
    mutable std::size_t read_slot_ = 0;
    mutable std::atomic<std::size_t> shared_slot_{std::size_t{1} << 1U};
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class CaptureInstance final : public EffectInstance {
public:
    CaptureInstance(float buffer_length_seconds, int mix_rate);

    void process(const Frame* src, Frame* dst, int frames) override;
    [[nodiscard]] bool process_silence() const override { return true; }

    [[nodiscard]] bool can_get_buffer(int frames) const;
    [[nodiscard]] std::vector<Frame> get_buffer(int frames);
    void clear_buffer();
    [[nodiscard]] int frames_available() const;
    [[nodiscard]] int buffer_length_frames() const;
    [[nodiscard]] std::int64_t discarded_frames() const noexcept {
        return discarded_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::int64_t pushed_frames() const noexcept {
        return pushed_.load(std::memory_order_relaxed);
    }

private:
    [[nodiscard]] int space_left() const;

    std::vector<Frame> buffer_;
    alignas(64) std::atomic<int> read_{0};
    alignas(64) std::atomic<int> write_{0};
    std::atomic<std::int64_t> discarded_{0};
    std::atomic<std::int64_t> pushed_{0};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class RecordInstance final : public EffectInstance {
public:
    enum class Format : std::uint8_t { Bits8, Bits16 };
    static constexpr std::size_t kRingFrames = 262144;
    static constexpr std::size_t kChunkFrames = 512;

    RecordInstance(Format format, int mix_rate) : format_(format), mix_rate_(mix_rate) {
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    }

    void process(const Frame* src, Frame* dst, int frames) override;
    [[nodiscard]] bool process_silence() const override { return true; }

    void set_recording_active(bool record);
    [[nodiscard]] bool is_recording_active() const noexcept {
        return (control_.load(std::memory_order_acquire) & 1U) != 0U;
    }
    [[nodiscard]] Format format() const noexcept { return format_; }
    void drain() const;
    [[nodiscard]] std::size_t ring_available_read() const noexcept;
    [[nodiscard]] std::uint64_t dropped_frames() const noexcept;
    [[nodiscard]] std::span<const Frame> frames() const;
    [[nodiscard]] Sound recording() const;

private:
    friend struct AudioRtTestAccess;

    struct TakeSlot {
        SpscRing<Frame> ring{kRingFrames};
        std::atomic<std::uint64_t> dropped{0};
    };

    template <typename OnAdmitted, typename BeforePush>
    void process_impl(const Frame* src, Frame* dst, int frames, OnAdmitted&& on_admitted,
                      BeforePush&& before_push) noexcept {
        std::copy_n(src, frames, dst);
        if (frames <= 0) {
            return;
        }
        std::uint64_t cur = control_.load(std::memory_order_acquire);
        if ((cur & 1U) == 0U) {
            return;
        }
        producer_guard_.store(cur, std::memory_order_seq_cst);
        const std::uint64_t check = control_.load(std::memory_order_seq_cst);
        if (check != cur) {
            if ((check & 1U) == 0U) {
                producer_guard_.store(0, std::memory_order_release);
                return;
            }
            cur = check;
            producer_guard_.store(cur, std::memory_order_seq_cst);
            if (control_.load(std::memory_order_seq_cst) != cur) {
                producer_guard_.store(0, std::memory_order_release);
                return;
            }
        }
        on_admitted();
        TakeSlot& slot = slots_[(cur & 2U) != 0U ? 1U : 0U];
        const auto total = static_cast<std::size_t>(frames);
        std::size_t offset = 0;
        while (offset < total) {
            if (control_.load(std::memory_order_relaxed) != cur) {
                break;
            }
            before_push(offset);
            const std::size_t chunk = std::min(total - offset, kChunkFrames);
            const std::size_t pushed = slot.ring.push(std::span<const Frame>(src + offset, chunk));
            if (pushed < chunk) {
                const auto missed = static_cast<std::uint64_t>(total - offset - pushed);
                slot.dropped.fetch_add(missed, std::memory_order_relaxed);
                break;
            }
            offset += chunk;
        }
        producer_guard_.store(0, std::memory_order_release);
    }

    Format format_;
    int mix_rate_;
    std::atomic<std::uint64_t> control_{0};
    std::atomic<std::uint64_t> producer_guard_{0};
    std::uint8_t active_slot_ = 0;
    mutable std::uint64_t take_dropped_ = 0;
    mutable bool sealed_ = true;
    mutable std::array<TakeSlot, 2> slots_{};
    mutable std::vector<Frame> frames_;
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

[[nodiscard]] std::vector<std::string_view> effect_types();

[[nodiscard]] json::Value effect_schema();

[[nodiscard]] Result<std::unique_ptr<EffectInstance>>
make_effect(const EffectSlot& slot, MixContext& context, int channel = 0);

[[nodiscard]] SpectrumAnalyzerInstance* spectrum_analyzer(Server& server, int bus, int effect,
                                                          int channel = 0);
[[nodiscard]] CaptureInstance* capture_effect(Server& server, int bus, int effect, int channel = 0);
[[nodiscard]] RecordInstance* record_effect(Server& server, int bus, int effect, int channel = 0);

}
