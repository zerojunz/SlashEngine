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

class RecordInstance final : public EffectInstance {
public:
    enum class Format : std::uint8_t { Bits8, Bits16 };
    static constexpr std::size_t kRingFrames = 262144;

    RecordInstance(Format format, int mix_rate) : format_(format), mix_rate_(mix_rate) {}

    void process(const Frame* src, Frame* dst, int frames) override;
    [[nodiscard]] bool process_silence() const override { return true; }

    void set_recording_active(bool record);
    [[nodiscard]] bool is_recording_active() const noexcept {
        return recording_.load(std::memory_order_acquire);
    }
    [[nodiscard]] Format format() const noexcept { return format_; }
    void drain() const;
    [[nodiscard]] std::uint64_t dropped_frames() const noexcept {
        return dropped_frames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::span<const Frame> frames() const;
    [[nodiscard]] Sound recording() const;

private:
    Format format_;
    int mix_rate_;
    std::atomic<bool> recording_{false};
    std::atomic<std::uint64_t> dropped_frames_{0};
    mutable SpscRing<Frame> ring_{kRingFrames};
    mutable std::vector<Frame> frames_;
};

[[nodiscard]] std::vector<std::string_view> effect_types();

[[nodiscard]] json::Value effect_schema();

[[nodiscard]] Result<std::unique_ptr<EffectInstance>>
make_effect(const EffectSlot& slot, MixContext& context, int channel = 0);

[[nodiscard]] SpectrumAnalyzerInstance* spectrum_analyzer(Server& server, int bus, int effect,
                                                          int channel = 0);
[[nodiscard]] CaptureInstance* capture_effect(Server& server, int bus, int effect, int channel = 0);
[[nodiscard]] RecordInstance* record_effect(Server& server, int bus, int effect, int channel = 0);

}
