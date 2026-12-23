#include "demux_internal.hpp"

#include "slash/video/video.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dav1d/dav1d.h>
#include <string>
#include <thread>

namespace slash::video {

std::uint64_t next_video_identity() noexcept {
    static std::atomic<std::uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

namespace {

#ifdef SLASH_VIDEO_TEST_HOOKS
thread_local void (*g_after_send_packet_hook)(void*, std::size_t) = nullptr;
thread_local void* g_after_send_packet_ctx = nullptr;
#endif

struct DataGuard {
    Dav1dData data{};
    DataGuard() = default;
    DataGuard(const DataGuard&) = delete;
    DataGuard& operator=(const DataGuard&) = delete;
    ~DataGuard() {
        if (data.data != nullptr || data.ref != nullptr || data.sz != 0) {
            dav1d_data_unref(&data);
        }
    }
};

struct PictureGuard {
    Dav1dPicture pic{};
    bool active = false;
    PictureGuard() = default;
    PictureGuard(const PictureGuard&) = delete;
    PictureGuard& operator=(const PictureGuard&) = delete;
    ~PictureGuard() { reset(); }
    void reset() noexcept {
        if (active) {
            dav1d_picture_unref(&pic);
            active = false;
        }
    }
    void set(const Dav1dPicture& next) noexcept {
        reset();
        pic = next;
        active = true;
    }
};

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
    std::uint64_t source_id = 0;
    bool has_config = false;
    bool has_sent = false;
    std::optional<std::size_t> last_sent;
    std::optional<std::size_t> decoded;
    bool need_config = false;
    std::uint64_t context_opens = 0;
    std::uint64_t flushes = 0;
    std::unique_ptr<DemuxStream> demux;
    std::uint64_t demux_source_id = 0;
    std::optional<std::size_t> demux_next_frame;
    DemuxPacket packet;
    std::uint64_t last_buffer_bytes = 0;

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
        source_id = 0;
        has_config = false;
        has_sent = false;
        last_sent.reset();
        decoded.reset();
        need_config = false;
        return {};
    }

    void flush_for(const VideoFile& file) {
        if (context != nullptr && has_sent) {
            dav1d_flush(context);
            ++flushes;
        }
        source_id = file.identity;
        has_config = !file.config.empty();
        has_sent = false;
        last_sent.reset();
        decoded.reset();
        need_config = has_config;
    }

    void reset_state() {
        if (context != nullptr && has_sent) {
            dav1d_flush(context);
            ++flushes;
        }
        has_sent = false;
        last_sent.reset();
        decoded.reset();
        need_config = has_config;
    }

    Result<bool> take_picture(std::size_t target, PictureGuard& target_pic) {
        PictureGuard incoming;
        const int got = dav1d_get_picture(context, &incoming.pic);
        if (got == DAV1D_ERR(EAGAIN)) {
            return false;
        }
        if (got < 0) {
            reset_state();
            return dav1d_error("frame " + std::to_string(target) + " didn't decode", got);
        }
        incoming.active = true;
        const auto timestamp = incoming.pic.m.timestamp;
        if (timestamp == static_cast<std::int64_t>(target)) {
            target_pic.set(incoming.pic);
            incoming.active = false;
            return true;
        }
        if (timestamp > static_cast<std::int64_t>(target)) {
            reset_state();
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(target) + " skipped past target");
        }
        return true;
    }

    Result<void> send_bytes(const VideoFile& file, std::span<const std::uint8_t> payload,
                            std::size_t packet_index, std::size_t target,
                            PictureGuard& target_pic) {
        if (payload.empty()) {
            reset_state();
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(packet_index) + " is empty");
        }
        const std::size_t config = need_config ? file.config.size() : 0;
        const std::size_t total = config + payload.size();
        DataGuard guard;
        std::uint8_t* bytes = dav1d_data_create(&guard.data, total);
        if (bytes == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "out of memory for a video frame");
        }
        if (config > 0) {
            std::memcpy(bytes, file.config.data(), config);
            need_config = false;
        }
        std::memcpy(bytes + config, payload.data(), payload.size());
        guard.data.m.timestamp = static_cast<std::int64_t>(packet_index);
        constexpr int kMaxEmptyRetries = 64;
        int empty_retries = 0;
        while (guard.data.sz > 0) {
            const int sent = dav1d_send_data(context, &guard.data);
            if (sent == DAV1D_ERR(EAGAIN)) {
                auto drained = take_picture(target, target_pic);
                if (!drained) {
                    return drained.error();
                }
                if (target_pic.active) {
                    return {};
                }
                if (!drained.value()) {
                    if (++empty_retries >= kMaxEmptyRetries) {
                        reset_state();
                        return make_error(ErrorCode::InvalidArgument,
                                          "frame " + std::to_string(packet_index) +
                                              " stalled decoder");
                    }
                } else {
                    empty_retries = 0;
                }
            } else if (sent < 0) {
                reset_state();
                return dav1d_error("frame " + std::to_string(packet_index) + " didn't decode",
                                   sent);
            }
        }
        has_sent = true;
        last_sent = packet_index;
        auto drained = take_picture(target, target_pic);
        if (!drained) {
            return drained.error();
        }
        return {};
    }

    Result<void> send_frame(const VideoFile& file, std::size_t index, std::size_t target,
                            PictureGuard& target_pic) {
        const VideoFile::Frame& frame = file.frames[index];
        if (frame.offset > file.data.size() || frame.size > file.data.size() - frame.offset) {
            reset_state();
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(index) + " extends past video data");
        }
        return send_bytes(
            file, std::span<const std::uint8_t>(file.data.data() + frame.offset, frame.size), index,
            target, target_pic);
    }

    void update_buffer_bytes() noexcept {
        last_buffer_bytes = packet.data.capacity() + (demux ? demux->index_bytes() : 0);
    }

    void release_demux() noexcept {
        demux.reset();
        demux_source_id = 0;
        demux_next_frame = std::nullopt;
        std::vector<std::uint8_t>().swap(packet.data);
        update_buffer_bytes();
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

std::size_t Decoder::buffer_bytes() const noexcept {
    return static_cast<std::size_t>(state_->last_buffer_bytes);
}

Result<void> Decoder::decode(const VideoFile& video, std::size_t index, render::Image& out,
                             DecodeCancel cancel) {
    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    State& state = *state_;
    std::size_t key_start = 0;
    if (video.is_streamed()) {
        auto key_res = detail::resolve_video_key_start(video, index, cancel);
        if (!key_res) {
            return key_res.error();
        }
        key_start = key_res.value();
    } else {
        const std::size_t count = video.total_frames();
        if (index >= count) {
            return make_error(ErrorCode::InvalidArgument, "the video has " + std::to_string(count) +
                                                              " frames, not " +
                                                              std::to_string(index + 1));
        }
        key_start = index;
        while (key_start > 0 && !video.is_key_frame_at(key_start)) {
            --key_start;
        }
    }
    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    if (state.context == nullptr) {
        if (auto opened = state.open(); !opened) {
            return opened.error();
        }
        state.source_id = video.identity;
        state.has_config = !video.config.empty();
        state.need_config = state.has_config;
    }
    const bool same_video = state.source_id == video.identity;
    const bool in_pipeline = same_video && state.has_sent && state.decoded && state.last_sent &&
                             *state.decoded < index &&
                             (*state.decoded >= key_start || *state.last_sent >= key_start ||
                              *state.last_sent + 1 == key_start);
    std::size_t send_cursor = key_start;
    if (in_pipeline) {
        send_cursor = *state.last_sent + 1;
    } else if (state.has_sent) {
        state.flush_for(video);
    } else {
        state.source_id = video.identity;
        state.has_config = !video.config.empty();
        state.need_config = state.has_config;
    }

    PictureGuard target_pic;
    while (in_pipeline && !target_pic.active) {
        if (cancel.cancelled()) {
            state.reset_state();
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        auto drained = state.take_picture(index, target_pic);
        if (!drained) {
            return drained.error();
        }
        if (!drained.value()) {
            break;
        }
    }
    if (video.is_streamed()) {
        if (!state.demux || state.demux_source_id != video.identity) {
            auto opened = detail::open_demux_stream(video, cancel);
            if (!opened) {
                return opened.error();
            }
            state.demux = std::move(opened).value();
            state.demux_source_id = video.identity;
            state.demux_next_frame = 0;
            state.update_buffer_bytes();
        }
        if (!state.demux_next_frame.has_value() || *state.demux_next_frame != send_cursor) {
            if (auto sought = detail::demux_seek_video_frame(*state.demux, send_cursor, cancel);
                !sought) {
                state.reset_state();
                state.demux_next_frame = std::nullopt;
                return sought.error();
            }
            state.demux_next_frame = std::nullopt;
        }
        while (!target_pic.active) {
            if (cancel.cancelled()) {
                state.reset_state();
                state.demux_next_frame = std::nullopt;
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            auto has_pkt = detail::demux_read_next_packet(
                *state.demux, state.packet, PacketFilter::VideoOnly, std::nullopt, cancel);
            if (!has_pkt) {
                state.reset_state();
                state.demux_next_frame = std::nullopt;
                return has_pkt.error();
            }
            if (!has_pkt.value()) {
                state.demux_next_frame = std::nullopt;
                break;
            }
            state.update_buffer_bytes();
            const std::size_t packet_index = state.packet.video_frame_index;
            state.demux_next_frame = packet_index + 1;
            if (packet_index < send_cursor) {
                continue;
            }
            if (auto sent =
                    state.send_bytes(video, state.packet.data, packet_index, index, target_pic);
                !sent) {
                state.demux_next_frame = std::nullopt;
                return sent.error();
            }
#ifdef SLASH_VIDEO_TEST_HOOKS
            if (g_after_send_packet_hook != nullptr) {
                g_after_send_packet_hook(g_after_send_packet_ctx, packet_index);
            }
#endif
        }
    } else {
        if (state.demux) {
            state.release_demux();
        }
        for (std::size_t i = send_cursor; i < video.frames.size() && !target_pic.active; ++i) {
            if (cancel.cancelled()) {
                state.reset_state();
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (auto sent = state.send_frame(video, i, index, target_pic); !sent) {
                return sent.error();
            }
#ifdef SLASH_VIDEO_TEST_HOOKS
            if (g_after_send_packet_hook != nullptr) {
                g_after_send_packet_hook(g_after_send_packet_ctx, i);
            }
#endif
        }
    }
    while (!target_pic.active) {
        if (cancel.cancelled()) {
            state.reset_state();
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        auto drained = state.take_picture(index, target_pic);
        if (!drained) {
            return drained.error();
        }
        if (!drained.value()) {
            break;
        }
    }
    if (!target_pic.active) {
        state.reset_state();
        return make_error(ErrorCode::InvalidArgument,
                          "frame " + std::to_string(index) + " showed no picture");
    }
    state.decoded = index;
    picture_to_rgba(target_pic.pic, out);
    return {};
}

#ifdef SLASH_VIDEO_TEST_HOOKS
namespace detail {
void set_after_send_packet_hook_for_testing(void (*fn)(void*, std::size_t), void* ctx) noexcept {
    g_after_send_packet_hook = fn;
    g_after_send_packet_ctx = ctx;
}
}
#endif

}
