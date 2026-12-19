// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/audio/audio.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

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
    std::vector<Frame> magnitudes_;
};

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
    [[nodiscard]] std::int64_t discarded_frames() const noexcept { return discarded_; }
    [[nodiscard]] std::int64_t pushed_frames() const noexcept { return pushed_; }

private:
    [[nodiscard]] int space_left() const;

    std::vector<Frame> buffer_;
    int read_ = 0;
    int write_ = 0;
    std::int64_t discarded_ = 0;
    std::int64_t pushed_ = 0;
};

class RecordInstance final : public EffectInstance {
public:
    enum class Format : std::uint8_t { Bits8, Bits16 };

    RecordInstance(Format format, int mix_rate) : format_(format), mix_rate_(mix_rate) {}

    void process(const Frame* src, Frame* dst, int frames) override;
    [[nodiscard]] bool process_silence() const override { return true; }

    void set_recording_active(bool record);
    [[nodiscard]] bool is_recording_active() const noexcept { return recording_; }
    [[nodiscard]] Format format() const noexcept { return format_; }
    [[nodiscard]] std::span<const Frame> frames() const noexcept { return frames_; }
    [[nodiscard]] Sound recording() const;

private:
    Format format_;
    int mix_rate_;
    bool recording_ = false;
    std::vector<Frame> frames_;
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
