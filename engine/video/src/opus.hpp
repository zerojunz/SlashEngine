#pragma once

#include "slash/core/result.hpp"
#include "slash/video/video.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace slash::video::detail {

[[nodiscard]] std::span<const int> wav_from_vorbis(int channels);

class OpusDecoderState {
public:
    [[nodiscard]] static Result<std::unique_ptr<OpusDecoderState>>
    open(std::span<const std::uint8_t> head);
    ~OpusDecoderState();
    OpusDecoderState(const OpusDecoderState&) = delete;
    OpusDecoderState& operator=(const OpusDecoderState&) = delete;

    [[nodiscard]] int channels() const noexcept;
    [[nodiscard]] int pre_skip() const noexcept;
    [[nodiscard]] bool reorder() const noexcept;
    [[nodiscard]] std::size_t buffer_bytes() const noexcept;

    void reset() noexcept;
    Result<std::size_t> decode_packet(std::span<const std::uint8_t> packet,
                                      std::int64_t discard_padding, std::size_t& skip_samples,
                                      std::vector<float>& out, std::size_t packet_index = 0);

private:
    struct Impl;
    explicit OpusDecoderState(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

Result<std::vector<float>> decode_opus(const VideoFile& video, const AudioTrack& track);

[[nodiscard]] int opus_packet_samples(std::span<const std::uint8_t> packet) noexcept;
[[nodiscard]] int opus_header_samples(std::span<const std::uint8_t> header) noexcept;

}
