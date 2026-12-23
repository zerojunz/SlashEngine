#include "slash/video/video.hpp"

#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace slash::video {
namespace {

constexpr std::size_t kNoFrame = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kDecodeRingCapacity = 4;
constexpr auto kColdStartWait = std::chrono::milliseconds(50);

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
constexpr bool kCanUseThreads = false;
#else
constexpr bool kCanUseThreads = true;
#endif

std::string key_of(const world::World& world, entt::entity entity) {
    const std::string_view id = world.id_of(entity);
    return id.empty() ? "#" + std::to_string(entt::to_integral(entity)) : std::string(id);
}

class DecodeWorker {
public:
    DecodeWorker() : thread_([this] { loop(); }) {}

    ~DecodeWorker() { stop(); }

    DecodeWorker(const DecodeWorker&) = delete;
    DecodeWorker& operator=(const DecodeWorker&) = delete;

    void stop() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) {
                return;
            }
            stopping_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void publish(const std::shared_ptr<const VideoFile>& file, std::uint64_t file_version,
                 std::size_t target, bool playing) {
        bool wake = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            const bool file_changed = file_version != file_version_ || file != file_;
            if (file_changed) {
                file_ = file;
                file_version_ = file_version;
                ++seek_gen_;
                target_frame_ = target;
                decode_cursor_ = target;
                clear_ring_locked();
                error_frame_ = kNoFrame;
                wake = true;
            } else if (target != target_frame_) {
                const bool in_ring =
                    count_ > 0 && target >= ring_[head_].frame &&
                    target <= ring_[(head_ + count_ - 1) % kDecodeRingCapacity].frame;
                const bool near_ahead =
                    target >= decode_cursor_ && target < decode_cursor_ + kDecodeRingCapacity;
                if (!in_ring && !near_ahead) {
                    ++seek_gen_;
                    decode_cursor_ = target;
                    clear_ring_locked();
                    error_frame_ = kNoFrame;
                } else {
                    while (count_ > 0 && ring_[head_].frame < target) {
                        pop_head_locked();
                    }
                }
                target_frame_ = target;
                wake = true;
            }
            if (playing_ != playing) {
                playing_ = playing;
                wake = true;
            }
        }
        if (wake) {
            cv_.notify_all();
        }
    }

    enum class TakeStatus : std::uint8_t { Ready, Pending, Error };

    TakeStatus take(std::size_t target, std::uint64_t file_version, render::Image& out,
                    std::string& error, bool wait_cold) {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto inspect = [&]() -> TakeStatus {
            while (count_ > 0 &&
                   (ring_[head_].file_version != file_version ||
                    ring_[head_].seek_gen != seek_gen_ || ring_[head_].frame < target)) {
                pop_head_locked();
            }
            if (count_ > 0 && ring_[head_].frame == target) {
                Slot& slot = ring_[head_];
                if (!slot.error.empty()) {
                    error = slot.error;
                    pop_head_locked();
                    return TakeStatus::Error;
                }
                std::swap(out, slot.image);
                error.clear();
                pop_head_locked();
                cv_.notify_all();
                return TakeStatus::Ready;
            }
            if (error_frame_ == target && !last_error_.empty()) {
                error = last_error_;
                return TakeStatus::Error;
            }
            return TakeStatus::Pending;
        };

        TakeStatus status = inspect();
        if (status == TakeStatus::Pending && wait_cold) {
            cv_.wait_for(lock, kColdStartWait, [&] {
                if (stopping_) {
                    return true;
                }
                status = inspect();
                return status != TakeStatus::Pending;
            });
            if (status == TakeStatus::Pending) {
                status = inspect();
            }
        }
        return status;
    }

    [[nodiscard]] std::uint64_t ring_bytes() const noexcept {
        return ring_bytes_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::size_t ring_frames() const noexcept {
        return ring_frames_.load(std::memory_order_relaxed);
    }

private:
    struct Slot {
        std::size_t frame = kNoFrame;
        std::uint64_t seek_gen = 0;
        std::uint64_t file_version = 0;
        render::Image image;
        std::string error;
    };

    void update_metrics_locked() noexcept {
        std::uint64_t bytes = 0;
        for (std::size_t i = 0; i < count_; ++i) {
            const std::size_t idx = (head_ + i) % kDecodeRingCapacity;
            bytes += ring_[idx].image.pixels.capacity();
        }
        ring_bytes_.store(bytes, std::memory_order_relaxed);
        ring_frames_.store(count_, std::memory_order_relaxed);
    }

    void pop_head_locked() noexcept {
        if (count_ == 0) {
            return;
        }
        ring_[head_].frame = kNoFrame;
        ring_[head_].error.clear();
        head_ = (head_ + 1) % kDecodeRingCapacity;
        --count_;
        update_metrics_locked();
    }

    void clear_ring_locked() noexcept {
        for (Slot& slot : ring_) {
            slot.frame = kNoFrame;
            slot.error.clear();
        }
        head_ = 0;
        count_ = 0;
        update_metrics_locked();
    }

    void loop() {
        Decoder decoder(0);
        render::Image scratch;
        for (;;) {
            std::shared_ptr<const VideoFile> file;
            std::uint64_t file_version = 0;
            std::uint64_t gen = 0;
            std::size_t frame = kNoFrame;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] {
                    if (stopping_) {
                        return true;
                    }
                    if (!file_ || file_->frames.empty()) {
                        return false;
                    }
                    const std::size_t max_ahead = playing_ ? kDecodeRingCapacity : 1;
                    const std::size_t end =
                        std::min(file_->frames.size(), target_frame_ + max_ahead);
                    return count_ < max_ahead && decode_cursor_ < end &&
                           error_frame_ != decode_cursor_;
                });
                if (stopping_) {
                    return;
                }
                file = file_;
                file_version = file_version_;
                gen = seek_gen_;
                frame = decode_cursor_;
            }

            std::string error;
            if (auto decoded = decoder.decode(*file, frame, scratch); !decoded) {
                error = decoded.error().message;
            }

            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_) {
                    return;
                }
                if (gen != seek_gen_ || file_version != file_version_ || file != file_) {
                    continue;
                }
                if (!error.empty()) {
                    error_frame_ = frame;
                    last_error_ = error;
                }
                if (count_ < kDecodeRingCapacity) {
                    const std::size_t tail = (head_ + count_) % kDecodeRingCapacity;
                    Slot& slot = ring_[tail];
                    slot.frame = frame;
                    slot.seek_gen = gen;
                    slot.file_version = file_version;
                    slot.error = std::move(error);
                    if (slot.error.empty()) {
                        std::swap(slot.image, scratch);
                    }
                    ++count_;
                    ++decode_cursor_;
                    update_metrics_locked();
                }
            }
            cv_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
    std::shared_ptr<const VideoFile> file_;
    std::uint64_t file_version_ = 0;
    std::uint64_t seek_gen_ = 0;
    std::size_t target_frame_ = 0;
    std::size_t decode_cursor_ = 0;
    bool playing_ = false;
    std::size_t error_frame_ = kNoFrame;
    std::string last_error_;
    std::array<Slot, kDecodeRingCapacity> ring_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    std::atomic<std::uint64_t> ring_bytes_{0};
    std::atomic<std::size_t> ring_frames_{0};
    std::thread thread_;
};

struct Player {
    std::string stream;
    asset::Handle<VideoFile> handle;
    std::shared_ptr<const VideoFile> file;
    std::uint64_t file_version = 0;
    Decoder decoder;
    std::unique_ptr<DecodeWorker> worker;
    render::Image image;
    std::size_t frame = kNoFrame;
    std::uint64_t version = 0;
    std::uint64_t seek_serial = 0;
    double last_written_position = 0.0;
    bool have_position = false;
    std::string error;
    bool seen = false;
    bool was_playing = false;
    bool fresh = false;
};

struct VideoSystem {
    asset::Assets* assets = nullptr;
    bool real_time = false;
    AudioClockFn audio_clock;
    std::map<std::string, Player, std::less<>> players;

    ~VideoSystem() { stop_all_workers(); }

    void stop_all_workers() {
        for (auto& [key, player] : players) {
            player.worker.reset();
        }
    }

    void open(Player& player, const std::string& stream) const {
        player.stream = stream;
        player.handle = {};
        player.file.reset();
        player.file_version = 0;
        player.frame = kNoFrame;
        player.worker.reset();
        player.error.clear();
        ++player.seek_serial;
        if (stream.empty()) {
            return;
        }
        auto loaded = assets->load<VideoFile>(stream);
        if (!loaded) {
            player.error = loaded.error().message;
            return;
        }
        player.handle = std::move(loaded).value();
    }

    void run(world::World& world, double tick_seconds) {
        auto& ecs = world.ecs();
        std::set<std::string, std::less<>> seen;
        std::vector<std::string> finished;
        const bool use_workers = real_time && kCanUseThreads;
        for (const entt::entity entity : ecs.view<world::Video>()) {
            auto& component = ecs.get<world::Video>(entity);
            const std::string key = key_of(world, entity);
            Player& player = players[key];
            seen.insert(key);
            if (!player.seen || player.stream != component.stream) {
                open(player, component.stream);
            }
            if (player.handle && player.handle.version() != player.file_version) {
                player.file = player.handle.share();
                player.file_version = player.handle.version();
                player.frame = kNoFrame;
                player.error.clear();
                ++player.seek_serial;
            }
            bool user_seeked = false;
            if (!player.seen) {
                player.seen = true;
                if (component.autoplay) {
                    component.playing = true;
                    component.stream_position = 0.0;
                    user_seeked = true;
                }
            } else if (player.have_position &&
                       std::abs(component.stream_position - player.last_written_position) > 1e-6) {
                user_seeked = true;
                ++player.seek_serial;
            }
            if (component.playing && !player.was_playing) {
                player.fresh = true;
            }
            if (component.playing && !component.paused && player.file) {
                bool slaved = false;
                if (real_time && !user_seeked && audio_clock) {
                    const AudioClock clock = audio_clock(key);
                    if (clock.active && !clock.paused) {
                        component.stream_position = std::max(clock.position, 0.0);
                        player.fresh = false;
                        slaved = true;
                    }
                }
                if (!slaved) {
                    if (!player.fresh) {
                        component.stream_position += tick_seconds * component.speed_scale;
                    }
                    player.fresh = false;
                }
                const double length = player.file->length();
                if (component.stream_position >= length) {
                    if (component.loop) {
                        component.stream_position = 0.0;
                        player.fresh = true;
                        ++player.seek_serial;
                    } else {
                        component.playing = false;
                        component.stream_position = length;
                        finished.push_back(key);
                    }
                }
            }
            player.last_written_position = component.stream_position;
            player.have_position = true;
            player.was_playing = component.playing;
            if (player.file) {
                const std::size_t index =
                    player.file->frame_at(std::max(component.stream_position, 0.0));
                if (use_workers) {
                    if (!player.worker) {
                        player.worker = std::make_unique<DecodeWorker>();
                    }
                    const bool active_play = component.playing && !component.paused;
                    player.worker->publish(player.file, player.file_version, index, active_play);
                    if (index != player.frame) {
                        const bool cold_start = player.frame == kNoFrame;
                        std::string error;
                        const DecodeWorker::TakeStatus status = player.worker->take(
                            index, player.file_version, player.image, error, cold_start);
                        if (status == DecodeWorker::TakeStatus::Ready) {
                            player.frame = index;
                            ++player.version;
                            player.error.clear();
                        } else if (status == DecodeWorker::TakeStatus::Error) {
                            player.error = std::move(error);
                        }
                    }
                } else {
                    player.worker.reset();
                    if (index != player.frame) {
                        if (auto decoded = player.decoder.decode(*player.file, index, player.image);
                            !decoded) {
                            player.error = decoded.error().message;
                        } else {
                            player.frame = index;
                            ++player.version;
                            player.error.clear();
                        }
                    }
                }
            } else {
                player.worker.reset();
            }
        }
        std::erase_if(players, [&](const auto& entry) { return !seen.contains(entry.first); });
        for (const std::string& id : finished) {
            world.emit("finished", id, {});
        }
    }

    [[nodiscard]] world::MemoryPart memory() const {
        world::MemoryPart part{"video", 0, {}, {}};
        std::uint64_t decoded = 0;
        std::uint64_t queued = 0;
        for (const auto& [key, player] : players) {
            part.bytes += world::kMapNodeBytes<decltype(players)> + json::heap_bytes(key) +
                          json::heap_bytes(player.stream) + player.image.pixels.capacity();
            if (player.worker) {
                part.bytes += player.worker->ring_bytes();
                queued += player.worker->ring_frames();
            }
            decoded += player.frame != kNoFrame ? 1 : 0;
        }
        part.counts = {{"players", players.size()}, {"decoded", decoded}, {"queued", queued}};
        return part;
    }
};

VideoSystem* mutable_system_of(world::World& world) {
    auto* system = world.ecs().ctx().find<std::shared_ptr<VideoSystem>>();
    return system != nullptr ? system->get() : nullptr;
}

const VideoSystem* system_of(const world::World& world) {
    const auto* system = world.ecs().ctx().find<std::shared_ptr<VideoSystem>>();
    return system != nullptr ? system->get() : nullptr;
}

}

void add_asset_types(asset::Assets& assets) {
    assets.add_type<VideoFile>(
        "video", {".ivf", ".webm", ".mkv"},
        [](std::string_view text, std::string_view path) {
            const std::span<const std::uint8_t> bytes{
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
            return path.ends_with(".ivf") ? read_ivf(bytes) : read_matroska(bytes);
        },
        [](const VideoFile& video) {
            return sizeof(VideoFile) + video.data.capacity() +
                   (video.frames.capacity() * sizeof(VideoFile::Frame));
        });
}

void install(world::World& world, asset::Assets& assets) {
    add_asset_types(assets);
    if (world.ecs().ctx().contains<std::shared_ptr<VideoSystem>>()) {
        return;
    }
    auto system = std::make_shared<VideoSystem>();
    system->assets = &assets;
    world.ecs().ctx().emplace<std::shared_ptr<VideoSystem>>(system);
    world.add_reset([system](world::World& /*world*/) { system->players.clear(); });
    world.add_memory_source("video",
                            [system](const world::World& /*world*/) { return system->memory(); });
    world.add_system(
        "video", [system](world::World& w, double tick_seconds) { system->run(w, tick_seconds); },
        {.doc = "Plays each Video and decodes the frame it shows.", .priority = 1140});
}

void set_real_time(world::World& world, bool enabled) {
    VideoSystem* system = mutable_system_of(world);
    if (system == nullptr) {
        return;
    }
    const bool effective = enabled && kCanUseThreads;
    if (system->real_time == effective) {
        if (!effective) {
            system->stop_all_workers();
        }
        return;
    }
    system->real_time = effective;
    if (!effective) {
        system->stop_all_workers();
    }
}

bool real_time(const world::World& world) {
    const VideoSystem* system = system_of(world);
    return system != nullptr && system->real_time;
}

void set_audio_clock(world::World& world, AudioClockFn fn) {
    if (VideoSystem* system = mutable_system_of(world); system != nullptr) {
        system->audio_clock = std::move(fn);
    }
}

Shown shown(const world::World& world, std::string_view entity) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return {};
    }
    const auto found = system->players.find(entity);
    if (found == system->players.end()) {
        const entt::entity id = world.find(entity);
        Shown none;
        none.player = world.valid(id) && world.ecs().all_of<world::Video>(id);
        return none;
    }
    const Player& player = found->second;
    return {.image = player.frame != kNoFrame ? &player.image : nullptr,
            .version = player.version,
            .frame = player.frame != kNoFrame ? player.frame : 0,
            .error = player.error,
            .player = true};
}

double stream_length(const world::World& world, std::string_view entity) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return 0.0;
    }
    const auto found = system->players.find(entity);
    return found != system->players.end() && found->second.file ? found->second.file->length()
                                                                : 0.0;
}

Playing playing(const world::World& world, std::string_view entity) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return {};
    }
    const auto found = system->players.find(entity);
    if (found == system->players.end()) {
        return {};
    }
    return {.file = found->second.file,
            .version = found->second.file_version,
            .seek_serial = found->second.seek_serial};
}

}
