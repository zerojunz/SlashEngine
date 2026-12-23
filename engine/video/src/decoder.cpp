#include "slash/video/video.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dav1d/dav1d.h>
#include <string>
#include <thread>

namespace slash::video {
namespace {

int resolve_threads(int requested) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    (void)requested;
    return 1;
#else
    if (requested == 1) {
        return 1;
    }
    if (requested <= 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        return std::clamp<int>(hw == 0 ? 1 : static_cast<int>(hw), 1, 4);
    }
    return std::clamp(requested, 1, 8);
#endif
}

Matrix matrix_of(const Dav1dSequenceHeader& header) {
    switch (header.mtrx) {
    case DAV1D_MC_IDENTITY:
        return Matrix::Identity;
    case DAV1D_MC_BT470BG:
    case DAV1D_MC_BT601:
    case DAV1D_MC_FCC:
    case DAV1D_MC_SMPTE240:
        return Matrix::Bt601;
    case DAV1D_MC_BT2020_NCL:
    case DAV1D_MC_BT2020_CL:
        return Matrix::Bt2020;
    default:
        return Matrix::Bt709;
    }
}

void picture_to_rgba(const Dav1dPicture& picture, render::Image& out) {
    YuvPicture yuv;
    yuv.width = static_cast<std::uint32_t>(picture.p.w);
    yuv.height = static_cast<std::uint32_t>(picture.p.h);
    yuv.bits = picture.p.bpc;
    yuv.monochrome = picture.p.layout == DAV1D_PIXEL_LAYOUT_I400;
    yuv.ss_x =
        picture.p.layout == DAV1D_PIXEL_LAYOUT_I420 || picture.p.layout == DAV1D_PIXEL_LAYOUT_I422;
    yuv.ss_y = picture.p.layout == DAV1D_PIXEL_LAYOUT_I420;
    yuv.full_range = picture.seq_hdr->color_range != 0;
    yuv.matrix = matrix_of(*picture.seq_hdr);
    for (int plane = 0; plane < 3; ++plane) {
        yuv.planes[plane] = picture.data[plane];
    }
    yuv.strides[0] = picture.stride[0];
    yuv.strides[1] = picture.stride[1];
    to_rgba(yuv, out);
}

Error dav1d_error(std::string_view what, int code) {
    return make_error(ErrorCode::InvalidArgument,
                      std::string(what) + " (dav1d error " + std::to_string(-code) + ")");
}

}

bool simd_enabled() {
#if (defined(__aarch64__) || defined(_M_ARM64) || defined(__arm64__)) &&                           \
    defined(SLASH_DAV1D_ASM_ARM64)
    return true;
#elif (defined(__x86_64__) || defined(_M_X64)) && defined(SLASH_DAV1D_ASM_X86_64)
    return true;
#else
    return false;
#endif
}

struct Decoder::State {
    Dav1dContext* context = nullptr;
    int threads = 1;
    const VideoFile* video = nullptr;
    std::optional<std::size_t> last_sent;
    std::optional<std::size_t> decoded;
    bool need_config = false;
    std::uint64_t context_opens = 0;
    std::uint64_t flushes = 0;

    explicit State(int requested_threads) : threads(resolve_threads(requested_threads)) {}
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        if (context != nullptr) {
            dav1d_close(&context);
        }
    }

    Result<void> open() {
        if (context != nullptr) {
            dav1d_close(&context);
            context = nullptr;
        }
        Dav1dSettings settings;
        dav1d_default_settings(&settings);
        settings.n_threads = threads;
        settings.max_frame_delay = threads > 1 ? 0 : 1;
        if (const int opened = dav1d_open(&context, &settings); opened < 0) {
            context = nullptr;
            return dav1d_error("dav1d didn't start", opened);
        }
        ++context_opens;
        video = nullptr;
        last_sent.reset();
        decoded.reset();
        need_config = false;
        return {};
    }

    void flush_for(const VideoFile& file) {
        if (context != nullptr) {
            dav1d_flush(context);
            ++flushes;
        }
        video = &file;
        last_sent.reset();
        decoded.reset();
        need_config = !file.config.empty();
    }

    void reset_state() {
        if (context != nullptr) {
            dav1d_flush(context);
            ++flushes;
        }
        last_sent.reset();
        decoded.reset();
        need_config = video != nullptr && !video->config.empty();
    }

    Result<bool> take_picture(std::size_t target, Dav1dPicture& target_pic, bool& got_target) {
        Dav1dPicture picture{};
        const int got = dav1d_get_picture(context, &picture);
        if (got == DAV1D_ERR(EAGAIN)) {
            return false;
        }
        if (got < 0) {
            reset_state();
            return dav1d_error("frame " + std::to_string(target) + " didn't decode", got);
        }
        const auto timestamp = picture.m.timestamp;
        if (timestamp == static_cast<std::int64_t>(target)) {
            if (got_target) {
                dav1d_picture_unref(&target_pic);
            }
            target_pic = picture;
            got_target = true;
            return true;
        }
        dav1d_picture_unref(&picture);
        if (timestamp > static_cast<std::int64_t>(target)) {
            reset_state();
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(target) + " skipped past target");
        }
        return true;
    }

    Result<void> send_frame(const VideoFile& file, std::size_t index, std::size_t target,
                            Dav1dPicture& target_pic, bool& got_target) {
        const VideoFile::Frame& frame = file.frames[index];
        const std::size_t config = need_config ? file.config.size() : 0;
        Dav1dData data{};
        std::uint8_t* bytes = dav1d_data_create(&data, config + frame.size);
        if (bytes == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "out of memory for a video frame");
        }
        if (config > 0) {
            std::memcpy(bytes, file.config.data(), config);
            need_config = false;
        }
        std::memcpy(bytes + config, file.data.data() + frame.offset, frame.size);
        data.m.timestamp = static_cast<std::int64_t>(index);
        constexpr int kMaxEmptyRetries = 64;
        int empty_retries = 0;
        while (data.sz > 0) {
            const int sent = dav1d_send_data(context, &data);
            if (sent == DAV1D_ERR(EAGAIN)) {
                auto drained = take_picture(target, target_pic, got_target);
                if (!drained) {
                    dav1d_data_unref(&data);
                    return drained.error();
                }
                if (got_target) {
                    dav1d_data_unref(&data);
                    return {};
                }
                if (!drained.value()) {
                    if (++empty_retries >= kMaxEmptyRetries) {
                        dav1d_data_unref(&data);
                        reset_state();
                        return make_error(ErrorCode::InvalidArgument,
                                          "frame " + std::to_string(index) + " stalled decoder");
                    }
                } else {
                    empty_retries = 0;
                }
            } else if (sent < 0) {
                dav1d_data_unref(&data);
                reset_state();
                return dav1d_error("frame " + std::to_string(index) + " didn't decode", sent);
            }
        }
        last_sent = index;
        auto drained = take_picture(target, target_pic, got_target);
        if (!drained) {
            return drained.error();
        }
        return {};
    }
};

Decoder::Decoder(int threads) : state_(std::make_unique<State>(threads)) {}

Decoder::~Decoder() = default;

std::optional<std::size_t> Decoder::decoded() const {
    return state_->decoded;
}

int Decoder::threads() const {
    return state_->threads;
}

std::uint64_t Decoder::context_opens() const {
    return state_->context_opens;
}

std::uint64_t Decoder::flushes() const {
    return state_->flushes;
}

Result<void> Decoder::decode(const VideoFile& video, std::size_t index, render::Image& out) {
    if (index >= video.frames.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "the video has " + std::to_string(video.frames.size()) + " frames, not " +
                              std::to_string(index + 1));
    }
    State& state = *state_;
    std::size_t key_start = index;
    while (key_start > 0 && !video.frames[key_start].key) {
        --key_start;
    }
    if (state.context == nullptr) {
        if (auto opened = state.open(); !opened) {
            return opened.error();
        }
        state.video = &video;
        state.need_config = !video.config.empty();
    }
    const bool same_video = state.video == &video;
    const bool can_continue = same_video && state.decoded && state.last_sent &&
                              *state.decoded < index && *state.decoded >= key_start &&
                              *state.last_sent >= key_start;
    std::size_t send_cursor = key_start;
    if (can_continue) {
        send_cursor = *state.last_sent + 1;
    } else {
        if (same_video || state.decoded || state.last_sent || state.video != nullptr) {
            state.flush_for(video);
        } else {
            state.video = &video;
            state.need_config = !video.config.empty();
        }
    }

    Dav1dPicture target_pic{};
    bool got_target = false;
    for (std::size_t i = send_cursor; i < video.frames.size() && !got_target; ++i) {
        if (auto sent = state.send_frame(video, i, index, target_pic, got_target); !sent) {
            if (got_target) {
                dav1d_picture_unref(&target_pic);
            }
            return sent.error();
        }
    }
    while (!got_target) {
        auto drained = state.take_picture(index, target_pic, got_target);
        if (!drained) {
            if (got_target) {
                dav1d_picture_unref(&target_pic);
            }
            return drained.error();
        }
        if (!drained.value()) {
            break;
        }
    }
    if (!got_target) {
        state.reset_state();
        return make_error(ErrorCode::InvalidArgument,
                          "frame " + std::to_string(index) + " showed no picture");
    }
    state.decoded = index;
    picture_to_rgba(target_pic, out);
    dav1d_picture_unref(&target_pic);
    return {};
}

}
