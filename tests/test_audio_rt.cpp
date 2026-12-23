#include "slash/asset/assets.hpp"
#include "slash/audio/analysis.hpp"
#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/soundtrack/render.hpp"
#include "slash/video/video.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_hints.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace audio = slash::audio;
namespace json = slash::json;
using audio::Frame;

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define SLASH_TEST_COUNT_ALLOCS 1
#endif
#else
#define SLASH_TEST_COUNT_ALLOCS 1
#endif
#endif

#ifdef SLASH_TEST_COUNT_ALLOCS
namespace {
thread_local bool g_count_allocs = false;
thread_local std::size_t g_alloc_count = 0;
thread_local std::size_t g_free_count = 0;

struct AllocScope {
    AllocScope()
        : prev_active_(g_count_allocs), prev_allocs_(g_alloc_count), prev_frees_(g_free_count) {
        g_alloc_count = 0;
        g_free_count = 0;
        g_count_allocs = true;
    }
    ~AllocScope() {
        g_count_allocs = prev_active_;
        g_alloc_count = prev_allocs_;
        g_free_count = prev_frees_;
    }
    AllocScope(const AllocScope&) = delete;
    AllocScope& operator=(const AllocScope&) = delete;
    AllocScope(AllocScope&&) = delete;
    AllocScope& operator=(AllocScope&&) = delete;

    [[nodiscard]] std::size_t allocs() const { return g_alloc_count; }
    [[nodiscard]] std::size_t frees() const { return g_free_count; }

private:
    bool prev_active_;
    std::size_t prev_allocs_;
    std::size_t prev_frees_;
};

#if defined(__GNUC__) || defined(__clang__)
#define SLASH_TEST_NOINLINE __attribute__((noinline))
#else
#define SLASH_TEST_NOINLINE
#endif

SLASH_TEST_NOINLINE void* alloc_raw(std::size_t size) noexcept {
    return std::malloc(size == 0 ? 1 : size);
}

SLASH_TEST_NOINLINE void free_raw(void* ptr) noexcept {
    std::free(ptr);
}

SLASH_TEST_NOINLINE void* alloc_aligned(std::size_t size, std::size_t alignment) noexcept {
    const std::size_t actual_size = size == 0 ? 1 : size;
    const std::size_t actual_align = std::max(alignment, sizeof(void*));
#ifdef _WIN32
    return _aligned_malloc(actual_size, actual_align);
#else
    void* ptr = nullptr;
    if (posix_memalign(&ptr, actual_align, actual_size) != 0) {
        return nullptr;
    }
    return ptr;
#endif
}

SLASH_TEST_NOINLINE void free_aligned(void* ptr) noexcept {
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

void touch_ptr(void* ptr) {
    volatile auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    (void)addr;
}
}

SLASH_TEST_NOINLINE void* operator new(std::size_t size) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_raw(size)) {
        return ptr;
    }
    std::abort();
}

SLASH_TEST_NOINLINE void* operator new[](std::size_t size) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_raw(size)) {
        return ptr;
    }
    std::abort();
}

SLASH_TEST_NOINLINE void* operator new(std::size_t size, std::align_val_t alignment) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_aligned(size, static_cast<std::size_t>(alignment))) {
        return ptr;
    }
    std::abort();
}

SLASH_TEST_NOINLINE void* operator new[](std::size_t size, std::align_val_t alignment) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_aligned(size, static_cast<std::size_t>(alignment))) {
        return ptr;
    }
    std::abort();
}

SLASH_TEST_NOINLINE void operator delete(void* ptr) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_raw(ptr);
}

SLASH_TEST_NOINLINE void operator delete[](void* ptr) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_raw(ptr);
}

SLASH_TEST_NOINLINE void operator delete(void* ptr, std::size_t /*size*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_raw(ptr);
}

SLASH_TEST_NOINLINE void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_raw(ptr);
}

SLASH_TEST_NOINLINE void operator delete(void* ptr, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

SLASH_TEST_NOINLINE void operator delete[](void* ptr, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

SLASH_TEST_NOINLINE void operator delete(void* ptr, std::size_t /*size*/,
                                         std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

SLASH_TEST_NOINLINE void operator delete[](void* ptr, std::size_t /*size*/,
                                           std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}
#endif

namespace slash::audio {
struct AudioRtTestAccess {
    static constexpr std::uint64_t kInputGenMask = (std::uint64_t{1} << 46U) - 1U;
    static constexpr unsigned kInputGenShift = 18U;
    static constexpr unsigned kInputUsersShift = 2U;
    static constexpr std::uint64_t kInputGameBit = std::uint64_t{1} << 1U;
    static constexpr std::uint64_t kInputEnabledBit = std::uint64_t{1} << 0U;

    static void seed_input_state(Server& server, std::uint64_t gen, std::uint64_t users, bool game,
                                 bool enabled) {
        const std::uint64_t packed = ((gen & kInputGenMask) << kInputGenShift) |
                                     (users << kInputUsersShift) |
                                     (game ? kInputGameBit : std::uint64_t{0}) |
                                     (enabled ? kInputEnabledBit : std::uint64_t{0});
        server.input_.state.store(packed, std::memory_order_release);
    }

    static void seed_input_cursors(Server& server, std::uint64_t epoch, std::uint64_t base,
                                   std::uint64_t head_cursor, std::uint64_t read_cursor) {
        server.input_.head_epoch.store(epoch, std::memory_order_relaxed);
        server.input_.head_base.store(base, std::memory_order_relaxed);
        server.input_.head_cursor.store(head_cursor, std::memory_order_relaxed);
        server.input_.head_min_seq.store(0, std::memory_order_release);
        server.input_.head_seq.store(2, std::memory_order_release);
        server.input_.read_epoch.store(epoch, std::memory_order_relaxed);
        server.input_.read_cursor.store(read_cursor, std::memory_order_relaxed);
        server.input_.read_min_seq.store(0, std::memory_order_release);
        server.input_.read_seq.store(2, std::memory_order_release);
    }

    static void set_input_head_seq(Server& server, std::uint64_t seq) {
        server.input_.head_seq.store(seq, std::memory_order_release);
    }

    static std::uint64_t input_state_raw(const Server& server) {
        return server.input_.state.load(std::memory_order_acquire);
    }

    static std::uint64_t input_capacity(const Server& server) { return server.input_.capacity; }

    static std::unique_lock<std::mutex> lock_input_lifecycle(Server& server) {
        return std::unique_lock<std::mutex>(server.input_.lifecycle_mutex_);
    }

    template <typename BeforeGuard, typename BeforeValidate, typename OnAdmitted,
              typename BeforePush>
    static void record_process_with_hooks(RecordInstance& record, const Frame* src, Frame* dst,
                                          int frames, BeforeGuard&& before_guard,
                                          BeforeValidate&& before_validate,
                                          OnAdmitted&& on_admitted, BeforePush&& before_push) {
        record.process_impl(src, dst, frames, std::forward<BeforeGuard>(before_guard),
                            std::forward<BeforeValidate>(before_validate),
                            std::forward<OnAdmitted>(on_admitted),
                            std::forward<BeforePush>(before_push));
    }

    template <typename OnAdmitted, typename BeforePush>
    static void record_process_with_hook(RecordInstance& record, const Frame* src, Frame* dst,
                                         int frames, OnAdmitted&& on_admitted,
                                         BeforePush&& before_push) {
        record.process_impl(
            src, dst, frames, [] {}, [] {}, std::forward<OnAdmitted>(on_admitted),
            std::forward<BeforePush>(before_push));
    }

    template <std::size_t Capacity>
    static void seed_event_ring_seq(LatestEventRing<Capacity>& ring, std::uint64_t seq) noexcept {
        ring.write_seq_.store(seq, std::memory_order_relaxed);
        ring.read_seq_ = seq;
    }

    template <std::size_t Capacity>
    static void seed_event_ring_slot_version(LatestEventRing<Capacity>& ring, std::size_t index,
                                             std::uint64_t version) noexcept {
        ring.slots_[index & (Capacity - 1)].version.store(version, std::memory_order_relaxed);
    }

    template <std::size_t Capacity>
    static std::uint64_t event_ring_slot_version(const LatestEventRing<Capacity>& ring,
                                                 std::size_t index) noexcept {
        return ring.slots_[index & (Capacity - 1)].version.load(std::memory_order_acquire);
    }

    static void seed_record_control(RecordInstance& record, std::uint64_t gen, std::uint8_t slot,
                                    bool active) {
        const std::uint64_t packed = (gen << 2U) |
                                     (slot != 0U ? std::uint64_t{2} : std::uint64_t{0}) |
                                     (active ? std::uint64_t{1} : std::uint64_t{0});
        record.control_.store(packed, std::memory_order_seq_cst);
        record.active_slot_ = slot;
        record.sealed_ = !active;
    }

    static std::uint64_t record_control(const RecordInstance& record) {
        return record.control_.load(std::memory_order_acquire);
    }
};
}

namespace {

constexpr int kRate = 48000;
constexpr auto kStressTimeout = std::chrono::seconds(10);

struct StressGuard {
    explicit StressGuard(std::chrono::seconds timeout = kStressTimeout)
        : deadline(std::chrono::steady_clock::now() + timeout) {}

    [[nodiscard]] bool keep_going() noexcept {
        if (cancel.load(std::memory_order_acquire)) {
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out_flag.store(true, std::memory_order_release);
            cancel.store(true, std::memory_order_release);
            return false;
        }
        return true;
    }

    void fail() noexcept {
        failed.store(true, std::memory_order_release);
        cancel.store(true, std::memory_order_release);
    }

    [[nodiscard]] bool timed_out() const noexcept {
        return timed_out_flag.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool ok() const noexcept {
        return !failed.load(std::memory_order_acquire) && !timed_out();
    }

    std::chrono::steady_clock::time_point deadline;
    std::atomic<bool> cancel{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> timed_out_flag{false};
};

struct TestMixContext final : audio::MixContext {
    [[nodiscard]] int mix_rate() const override { return kRate; }
    Frame* bus_buffer(std::string_view /*bus*/, int /*channel*/) override { return nullptr; }
};

struct LegacySidechainContext final : audio::MixContext {
    explicit LegacySidechainContext(std::string_view sidechain_name, float drive = 0.9F)
        : sidechain_name_(sidechain_name),
          drive_(static_cast<std::size_t>(audio::Server::kMixStep), Frame{drive, -drive}),
          silence_(static_cast<std::size_t>(audio::Server::kMixStep), Frame{}) {}

    [[nodiscard]] int mix_rate() const override { return kRate; }
    Frame* bus_buffer(std::string_view bus, int /*channel*/) override {
        return !sidechain_name_.empty() && bus == sidechain_name_ ? drive_.data() : silence_.data();
    }

private:
    std::string sidechain_name_;
    std::vector<Frame> drive_;
    std::vector<Frame> silence_;
};

json::Value parse_json(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

std::shared_ptr<const audio::Stream> make_tone_stream(int frames, float value, bool loop = true) {
    auto sound = std::make_shared<audio::Sound>();
    sound->format = audio::Sound::Format::Wav;
    sound->mix_rate = kRate;
    sound->channels = 2;
    sound->frames = frames;
    sound->samples.resize(static_cast<std::size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        sound->samples[static_cast<std::size_t>(i) * 2] = value;
        sound->samples[(static_cast<std::size_t>(i) * 2) + 1] = -value;
    }
    audio::StreamFile settings;
    settings.loop_mode = loop ? audio::LoopMode::Forward : audio::LoopMode::Disabled;
    settings.loop_end = frames;
    return audio::sound_stream(std::move(sound), settings);
}

std::shared_ptr<const audio::Stream> make_same_sign_stream(int frames, float value,
                                                           bool loop = false) {
    auto sound = std::make_shared<audio::Sound>();
    sound->format = audio::Sound::Format::Wav;
    sound->mix_rate = kRate;
    sound->channels = 2;
    sound->frames = frames;
    sound->samples.resize(static_cast<std::size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        sound->samples[static_cast<std::size_t>(i) * 2] = value;
        sound->samples[(static_cast<std::size_t>(i) * 2) + 1] = value;
    }
    audio::StreamFile settings;
    settings.loop_mode = loop ? audio::LoopMode::Forward : audio::LoopMode::Disabled;
    settings.loop_end = frames;
    return audio::sound_stream(std::move(sound), settings);
}

std::vector<Frame> mix_all(audio::Server& server, std::size_t frames, bool realtime = false) {
    std::vector<Frame> out(frames * static_cast<std::size_t>(server.channel_count()));
    if (realtime) {
        server.mix_realtime(out);
    } else {
        server.mix(out);
    }
    return out;
}

}

TEST_CASE("SpscRing rejects unrepresentable capacities and handles arithmetic limits") {
    constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
    constexpr std::size_t kHighBit = std::size_t{1}
                                     << (std::numeric_limits<std::size_t>::digits - 1);

    CHECK(audio::detail::try_next_power_of_two(0) == std::optional<std::size_t>{0});
    CHECK(audio::detail::try_next_power_of_two(1) == std::optional<std::size_t>{1});
    CHECK(audio::detail::try_next_power_of_two(5) == std::optional<std::size_t>{8});
    CHECK(audio::detail::try_next_power_of_two(8, 8) == std::optional<std::size_t>{8});
    CHECK_FALSE(audio::detail::try_next_power_of_two(9, 12).has_value());
    CHECK_FALSE(audio::detail::try_next_power_of_two(10, 8).has_value());
    CHECK(audio::detail::try_next_power_of_two(kHighBit) == std::optional<std::size_t>{kHighBit});
    CHECK_FALSE(audio::detail::try_next_power_of_two(kHighBit + 1).has_value());
    CHECK_FALSE(audio::detail::try_next_power_of_two(kMax).has_value());

    audio::SpscRing<int> oversized(kMax);
    CHECK(oversized.capacity() == 0);
    CHECK(oversized.empty());
    CHECK_FALSE(oversized.try_push(1));
    int out = 0;
    CHECK_FALSE(oversized.try_pop(out));

    audio::SpscRing<int> past_limit(kHighBit + 1);
    CHECK(past_limit.capacity() == 0);
    CHECK_FALSE(past_limit.try_push(1));
}

TEST_CASE("SpscRing handles capacity rounding, empty/full edges, wraparound, and reset") {
    audio::SpscRing<int> zero(0);
    CHECK(zero.capacity() == 0);
    CHECK(zero.available_read() == 0);
    CHECK(zero.available_write() == 0);
    CHECK(zero.empty());
    CHECK_FALSE(zero.try_push(1));
    int out = 0;
    CHECK_FALSE(zero.try_pop(out));

    audio::SpscRing<int> ring(5);
    REQUIRE(ring.capacity() == 8);
    CHECK(ring.empty());
    CHECK(ring.available_write() == 8);

    for (int i = 0; i < 8; ++i) {
        CHECK(ring.try_push(i + 10));
    }
    CHECK(ring.available_read() == 8);
    CHECK(ring.available_write() == 0);
    CHECK_FALSE(ring.try_push(999));

    for (int i = 0; i < 5; ++i) {
        REQUIRE(ring.try_pop(out));
        CHECK(out == i + 10);
    }
    CHECK(ring.available_read() == 3);
    CHECK(ring.available_write() == 5);

    std::array<int, 6> bulk_in{100, 101, 102, 103, 104, 105};
    CHECK(ring.push(bulk_in) == 5);
    CHECK(ring.available_read() == 8);

    std::array<int, 10> bulk_out{};
    CHECK(ring.pop(bulk_out) == 8);
    const std::array<int, 8> expected{15, 16, 17, 100, 101, 102, 103, 104};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(bulk_out[i] == expected[i]);
    }
    CHECK(ring.empty());

    CHECK(ring.try_push(42));
    ring.reset_quiescent();
    CHECK(ring.empty());
    CHECK(ring.available_write() == 8);
}

TEST_CASE("SpscRing preserves order and integrity across producer and consumer threads") {
    constexpr std::size_t kTotal = 100000;
    audio::SpscRing<std::uint64_t> ring(1024);
    StressGuard guard;
    std::atomic<std::size_t> popped{0};

    std::thread producer([&] {
        for (std::uint64_t i = 0; i < kTotal && guard.keep_going(); ++i) {
            while (!ring.try_push(i)) {
                if (!guard.keep_going()) {
                    guard.fail();
                    return;
                }
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        for (std::uint64_t i = 0; i < kTotal && guard.keep_going(); ++i) {
            std::uint64_t val = 0;
            while (!ring.try_pop(val)) {
                if (!guard.keep_going()) {
                    guard.fail();
                    return;
                }
                std::this_thread::yield();
            }
            if (val != i) {
                guard.fail();
                return;
            }
            popped.fetch_add(1, std::memory_order_relaxed);
        }
    });

    producer.join();
    consumer.join();
    CHECK(guard.ok());
    CHECK(popped.load() == kTotal);
    CHECK(ring.empty());
}

TEST_CASE("Server input unifies enable/active transitions, resets mic epochs, and wraps safely") {
    SUBCASE("concurrent enable/disable vs activate/acquire never leaves disabled game active") {
        audio::Server server(512);
        StressGuard guard;
        std::atomic<bool> done{false};
        std::atomic<int> cycles{0};
        std::atomic<int> activator_ops{0};

        std::thread disabler([&] {
            for (int i = 0; i < 500 && guard.keep_going(); ++i) {
                server.set_input_enabled(true);
                while (guard.keep_going() && i == 0 &&
                       activator_ops.load(std::memory_order_acquire) == 0) {
                    std::this_thread::yield();
                }
                std::this_thread::yield();
                server.set_input_enabled(false);
                if (!server.input_enabled()) {
                    const std::uint64_t raw = audio::AudioRtTestAccess::input_state_raw(server);
                    if ((raw & audio::AudioRtTestAccess::kInputGameBit) != 0U) {
                        guard.fail();
                        return;
                    }
                }
                cycles.fetch_add(1, std::memory_order_relaxed);
            }
            done.store(true, std::memory_order_release);
        });

        std::thread activator([&] {
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                if (server.set_input_active(true)) {
                    activator_ops.fetch_add(1, std::memory_order_release);
                    server.set_input_active(false);
                }
                if (server.acquire_input()) {
                    activator_ops.fetch_add(1, std::memory_order_release);
                    server.release_input();
                }
                std::this_thread::yield();
            }
        });

        disabler.join();
        activator.join();
        CHECK(guard.ok());
        CHECK(cycles.load() == 500);
        CHECK(activator_ops.load() > 0);
        CHECK_FALSE(server.input_enabled());
        CHECK_FALSE(server.input_active());
    }

    SUBCASE("ordinary stop preserves unread frames until reactivation or disable") {
        audio::Server server(512);
        server.set_input_enabled(true);
        REQUIRE(server.set_input_active(true));
        std::vector<Frame> batch(100);
        for (std::size_t i = 0; i < batch.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            batch[i] = {val, -val};
        }
        server.push_input(batch);
        const std::uint64_t gen_active = server.input_snapshot().generation;

        REQUIRE(server.set_input_active(false));
        CHECK(server.input_enabled());
        CHECK_FALSE(server.input_active());
        CHECK(server.input_recorded() == 100);
        CHECK(server.input_frames_available() == 100);
        CHECK(server.input_frame(0) == batch[0]);
        CHECK(server.input_frame(99) == batch[99]);
        CHECK(server.input_frame(100) == Frame{});
        const std::vector<Frame> drained = server.input_frames(100);
        REQUIRE(drained.size() == 100);
        for (std::size_t i = 0; i < drained.size(); ++i) {
            CHECK(drained[i] == batch[i]);
        }
        CHECK(server.input_frames_available() == 0);

        REQUIRE(server.acquire_input());
        const std::uint64_t gen_mic = server.input_snapshot().generation;
        CHECK(gen_mic != gen_active);
        CHECK(server.input_frame(0) == Frame{});
        CHECK(server.input_frame(99) == Frame{});
        server.push_input(batch);
        server.release_input();
        CHECK(server.input_enabled());
        CHECK_FALSE(server.input_active());
        CHECK(server.input_frames_available() == 100);
        CHECK(server.input_frame(0) == batch[0]);
        CHECK(server.input_frame(99) == batch[99]);
        CHECK(server.input_frame(100) == Frame{});
        const std::vector<Frame> drained_after_mic = server.input_frames(100);
        REQUIRE(drained_after_mic.size() == 100);
        for (std::size_t i = 0; i < drained_after_mic.size(); ++i) {
            CHECK(drained_after_mic[i] == batch[i]);
        }

        REQUIRE(server.set_input_active(true));
        const std::uint64_t gen_restarted = server.input_snapshot().generation;
        CHECK(gen_restarted != gen_mic);
        CHECK(server.input_frame(0) == Frame{});
        server.push_input(batch);
        server.set_input_enabled(false);
        CHECK(server.input_recorded() == 0);
        CHECK(server.input_frames_available() == 0);
        CHECK(server.input_frame(0) == Frame{});
        CHECK(server.input_frame(99) == Frame{});
        CHECK(server.input_frames(100).empty());
    }

    SUBCASE("busy head writer emits bounded silence without rewinding microphone cursor") {
        constexpr int kTestRate = 48000;
        audio::Server server(kTestRate);
        server.set_input_enabled(true);
        auto mic = audio::microphone_stream()->instantiate(kTestRate, 1);
        mic->attach(server);
        mic->start(0.0);
        REQUIRE(mic->is_playing());

        std::vector<Frame> seq_frames(4096);
        for (std::size_t i = 0; i < seq_frames.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            seq_frames[i] = {val, -val};
        }
        server.push_input(seq_frames);

        std::vector<Frame> out(256);
        REQUIRE(mic->mix(out.data(), 1.0F, 256) == 256);
        int last_val = 0;
        for (const Frame& f : out) {
            if (f.left > 0.0F) {
                last_val = static_cast<int>(std::lround(f.left));
            }
        }
        REQUIRE(last_val > 100);

        audio::AudioRtTestAccess::set_input_head_seq(server, 3);
        const auto busy_snap = server.input_snapshot();
        CHECK(busy_snap.status == audio::Server::InputSnapshotStatus::Busy);
        std::fill(out.begin(), out.end(), Frame{999.0F, -999.0F});
        REQUIRE(mic->mix(out.data(), 1.0F, 256) == 256);
        for (const Frame& f : out) {
            CHECK(f == Frame{});
        }

        audio::AudioRtTestAccess::set_input_head_seq(server, 4);
        REQUIRE(mic->mix(out.data(), 1.0F, 256) == 256);
        for (int i = 0; i < 256; ++i) {
            const float expected = static_cast<float>(last_val + 1 + i);
            CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
        mic->stop();
    }

    SUBCASE("active microphone advances phase for unpublished and sub-delay heads") {
        constexpr int kTestRate = 48000;
        for (const int initial_push : {0, 10}) {
            audio::Server server(kTestRate);
            server.set_input_enabled(true);
            auto mic = audio::microphone_stream()->instantiate(kTestRate, 1);
            mic->attach(server);
            mic->start(0.0);
            REQUIRE(mic->is_playing());

            if (initial_push > 0) {
                std::vector<Frame> pre(static_cast<std::size_t>(initial_push), Frame{0.5F, -0.5F});
                server.push_input(pre);
            }

            std::vector<Frame> head(17, Frame{9.0F, -9.0F});
            REQUIRE(mic->mix(head.data(), 1.0F, 17) == 17);
            for (const Frame& f : head) {
                CHECK(f == Frame{});
            }

            std::vector<Frame> seq(4096);
            for (std::size_t i = 0; i < seq.size(); ++i) {
                const float val = static_cast<float>(initial_push + static_cast<int>(i) + 1);
                seq[i] = {val, -val};
            }
            server.push_input(seq);

            const int delay = 50 * kTestRate / 1000;
            const int expected_first = initial_push + static_cast<int>(seq.size()) - delay + 1;
            std::vector<Frame> out(256, Frame{9.0F, -9.0F});
            REQUIRE(mic->mix(out.data(), 1.0F, 256) == 256);
            for (int i = 0; i < 113; ++i) {
                CHECK(out[static_cast<std::size_t>(i)] == Frame{});
            }
            for (int i = 113; i < 256; ++i) {
                const float expected = static_cast<float>(expected_first + (i - 113));
                CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
            }
            mic->stop();
        }
    }

    SUBCASE("active microphone resets phase on generation change before first refill") {
        constexpr int kTestRate = 48000;
        audio::Server server(kTestRate);
        server.set_input_enabled(true);
        auto mic = audio::microphone_stream()->instantiate(kTestRate, 1);
        mic->attach(server);
        mic->start(0.0);
        REQUIRE(mic->is_playing());
        const std::uint64_t gen_a = server.input_snapshot().generation;

        std::vector<Frame> head(17, Frame{9.0F, -9.0F});
        REQUIRE(mic->mix(head.data(), 1.0F, 17) == 17);
        for (const Frame& f : head) {
            CHECK(f == Frame{});
        }

        server.set_input_enabled(false);
        server.set_input_enabled(true);
        const std::uint64_t gen_b = server.input_snapshot().generation;
        REQUIRE(gen_b != gen_a);

        std::vector<Frame> seq(4096);
        for (std::size_t i = 0; i < seq.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            seq[i] = {val, -val};
        }
        server.push_input(seq);

        const int delay = 50 * kTestRate / 1000;
        const int expected_first = static_cast<int>(seq.size()) - delay + 1;
        std::vector<Frame> out(256, Frame{9.0F, -9.0F});
        REQUIRE(mic->mix(out.data(), 1.0F, 256) == 256);
        for (int i = 0; i < 130; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 130; i < 256; ++i) {
            const float expected = static_cast<float>(expected_first + (i - 130));
            CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
        mic->stop();
    }

    SUBCASE("mid-refill microphone epoch change never leaks old cubic history") {
        constexpr int kTestRate = 48000;
        for (const bool reenable_inside_hook : {true, false}) {
            audio::Server server(kTestRate);
            server.set_input_enabled(true);
            auto mic = audio::microphone_stream()->instantiate(kTestRate, 1);
            mic->attach(server);
            mic->start(0.0);
            REQUIRE(mic->is_playing());

            std::vector<Frame> take_a(4096, Frame{0.8F, -0.8F});
            server.push_input(take_a);
            std::vector<Frame> out(128);
            REQUIRE(mic->mix(out.data(), 1.0F, 128) == 128);
            REQUIRE(mic->mix(out.data(), 1.0F, 128) == 128);
            REQUIRE(out.back().left == doctest::Approx(0.8F));

            struct HookCtx {
                audio::Server* server = nullptr;
                bool reenable = false;
                bool fired = false;
            } ctx{.server = &server, .reenable = reenable_inside_hook};

            struct MicHookGuard {
                ~MicHookGuard() noexcept {
                    audio::detail::set_microphone_refill_hook_for_testing(nullptr, nullptr);
                }
            };
            int mixed = 0;
            {
                MicHookGuard const hook_guard;
                audio::detail::set_microphone_refill_hook_for_testing(
                    [](void* raw) {
                        auto* c = static_cast<HookCtx*>(raw);
                        if (!c->fired) {
                            c->fired = true;
                            c->server->set_input_enabled(false);
                            if (c->reenable) {
                                c->server->set_input_enabled(true);
                                std::vector<Frame> silence_b(4096, Frame{});
                                c->server->push_input(silence_b);
                            }
                        }
                    },
                    &ctx);
                mixed = mic->mix(out.data(), 1.0F, 128);
            }
            REQUIRE(mixed == 128);
            REQUIRE(ctx.fired);

            if (!reenable_inside_hook) {
                server.set_input_enabled(true);
                std::vector<Frame> silence_b(4096, Frame{});
                server.push_input(silence_b);
            }

            std::fill(out.begin(), out.end(), Frame{1.0F, 1.0F});
            REQUIRE(mic->mix(out.data(), 1.0F, 128) == 128);
            for (int i = 0; i < 128; ++i) {
                CHECK(out[static_cast<std::size_t>(i)] == Frame{});
            }
            mic->stop();
        }
    }

    SUBCASE("failed disabled microphone leaves bus silent and does not bleed previous voice") {
        audio::Server server(kRate);
        auto layout = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [
                {"name": "Master"},
                {"name": "ToneBus", "send": "Master"},
                {"name": "MicBus", "send": "Master"}
            ]
        })"));
        REQUIRE(layout.ok());
        server.set_layout(layout.value());

        const int tone_bus = server.bus_index("ToneBus");
        const int mic_bus = server.bus_index("MicBus");
        float max_mic_bus = 0.0F;
        float max_tone_bus = 0.0F;
        server.set_bus_listener([&](int bus, int /*channel*/, std::span<const Frame> frames) {
            for (const Frame& f : frames) {
                const float mag = std::max(std::abs(f.left), std::abs(f.right));
                if (bus == mic_bus) {
                    max_mic_bus = std::max(max_mic_bus, mag);
                } else if (bus == tone_bus) {
                    max_tone_bus = std::max(max_tone_bus, mag);
                }
            }
        });

        server.start(make_tone_stream(2048, 0.75F, true)->instantiate(kRate, 1), "ToneBus",
                     {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        server.start(audio::microphone_stream()->instantiate(kRate, 2), "MicBus",
                     {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        static_cast<void>(mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep)));
        CHECK(max_tone_bus == doctest::Approx(0.75F));
        CHECK(max_mic_bus == 0.0F);
    }

    SUBCASE("attached MicrophonePlayback drops pre-disable audio and cached resample block") {
        constexpr int kTestRate = 48000;
        audio::Server server(kTestRate);
        server.set_input_enabled(true);
        auto mic = audio::microphone_stream()->instantiate(kTestRate, 1);
        mic->attach(server);
        mic->start(0.0);
        REQUIRE(mic->is_playing());
        const std::uint64_t gen_before = server.input_snapshot().generation;
        REQUIRE(gen_before >= 1U);

        std::vector<Frame> pre_disable(4096, Frame{0.75F, -0.75F});
        server.push_input(pre_disable);
        std::vector<Frame> out(512);
        REQUIRE(mic->mix(out.data(), 1.0F, static_cast<int>(out.size())) ==
                static_cast<int>(out.size()));
        bool saw_pre_disable = false;
        for (const Frame& f : out) {
            if (f.left > 0.5F) {
                saw_pre_disable = true;
                break;
            }
        }
        CHECK(saw_pre_disable);

        server.set_input_enabled(false);
        CHECK_FALSE(server.input_active());
        const std::uint64_t gen_disabled = server.input_snapshot().generation;
        CHECK(gen_disabled != gen_before);
        std::fill(out.begin(), out.end(), Frame{1.0F, 1.0F});
        REQUIRE(mic->mix(out.data(), 1.0F, static_cast<int>(out.size())) ==
                static_cast<int>(out.size()));
        for (const Frame& f : out) {
            CHECK(f == Frame{});
        }

        server.set_input_enabled(true);
        CHECK(server.input_active());
        const std::uint64_t gen_after = server.input_snapshot().generation;
        CHECK(gen_after != gen_before);
        CHECK(gen_after != gen_disabled);
        CHECK(server.input_recorded() == 0);
        CHECK(server.input_frames_available() == 0);

        REQUIRE(mic->mix(out.data(), 1.0F, static_cast<int>(out.size())) ==
                static_cast<int>(out.size()));
        for (const Frame& f : out) {
            CHECK(f == Frame{});
        }

        std::vector<Frame> resumed(4096, Frame{0.25F, -0.25F});
        server.push_input(resumed);
        REQUIRE(mic->mix(out.data(), 1.0F, static_cast<int>(out.size())) ==
                static_cast<int>(out.size()));
        for (const Frame& f : out) {
            CHECK(f.left < 0.5F);
        }
        bool saw_resumed = false;
        for (const Frame& f : out) {
            if (f.left > 0.1F && f.left < 0.4F) {
                saw_resumed = true;
                break;
            }
        }
        CHECK(saw_resumed);
        mic->stop();
    }

    SUBCASE("epoch rollover skips zero and cursor rollover wraps across UINT64_MAX") {
        audio::Server server(512);
        const std::uint64_t max_gen = audio::AudioRtTestAccess::kInputGenMask;
        audio::AudioRtTestAccess::seed_input_state(server, 1U, 0U, true, true);
        std::vector<Frame> stale_gen1(50, Frame{42.0F, -42.0F});
        server.push_input(stale_gen1);
        REQUIRE(server.input_recorded() == 50);

        audio::AudioRtTestAccess::seed_input_state(server, max_gen, 0, false, true);
        REQUIRE(server.set_input_active(true));
        const std::uint64_t wrapped_gen = server.input_snapshot().generation;
        CHECK(wrapped_gen == 1U);
        CHECK(server.input_snapshot().status == audio::Server::InputSnapshotStatus::Empty);
        CHECK(server.input_recorded() == 0);
        CHECK(server.input_frames_available() == 0);
        CHECK(server.input_frame(49) == Frame{});
        CHECK(server.input_frames(1).empty());

        std::vector<Frame> fresh_after_wrap(10);
        for (std::size_t i = 0; i < fresh_after_wrap.size(); ++i) {
            const float v = static_cast<float>(901 + i);
            fresh_after_wrap[i] = {v, -v};
        }
        server.push_input(fresh_after_wrap);
        CHECK(server.input_recorded() == 10);
        CHECK(server.input_frame(0) == fresh_after_wrap[0]);
        const auto fresh_bulk = server.input_frames(10);
        REQUIRE(fresh_bulk.size() == 10);
        for (std::size_t i = 0; i < 10; ++i) {
            CHECK(fresh_bulk[i] == fresh_after_wrap[i]);
        }

        constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
        const std::uint64_t start_cursor = kMax - 100U;
        audio::AudioRtTestAccess::seed_input_cursors(server, wrapped_gen, start_cursor,
                                                     start_cursor, start_cursor);
        std::vector<Frame> batch(200);
        for (std::size_t i = 0; i < batch.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            batch[i] = {val, -val};
        }
        server.push_input(batch);
        CHECK(server.input_recorded() == 200);
        CHECK(server.input_frames_available() == 200);

        const std::vector<Frame> got = server.input_frames(200);
        REQUIRE(got.size() == 200);
        for (std::size_t i = 0; i < got.size(); ++i) {
            CHECK(got[i] == batch[i]);
        }
        CHECK(server.input_frames_available() == 0);

        const Frame across = server.input_frame(static_cast<std::uint64_t>(start_cursor + 150U));
        CHECK(across == batch[150]);

        audio::Server mic_server(512);
        audio::AudioRtTestAccess::seed_input_state(mic_server, 1U, 0U, true, true);
        const std::uint64_t mic_gen = mic_server.input_snapshot().generation;
        audio::AudioRtTestAccess::seed_input_cursors(mic_server, mic_gen, start_cursor,
                                                     start_cursor, start_cursor);
        std::vector<Frame> pre_wrap(80);
        for (std::size_t i = 0; i < pre_wrap.size(); ++i) {
            const float val = static_cast<float>(100 + i);
            pre_wrap[i] = {val, -val};
        }
        mic_server.push_input(pre_wrap);
        auto mic = audio::microphone_stream()->instantiate(512, 1);
        mic->attach(mic_server);
        mic->start(0.0);
        REQUIRE(mic->is_playing());
        std::vector<Frame> post_wrap(120);
        for (std::size_t i = 0; i < post_wrap.size(); ++i) {
            const float val = static_cast<float>(180 + i);
            post_wrap[i] = {val, -val};
        }
        mic_server.push_input(post_wrap);
        std::vector<Frame> mic_out1(128);
        std::vector<Frame> mic_out2(128);
        REQUIRE(mic->mix(mic_out1.data(), 1.0F, 128) == 128);
        REQUIRE(mic->mix(mic_out2.data(), 1.0F, 128) == 128);
        CHECK(mic_out1[0] == Frame{});
        CHECK(mic_out1[1] == Frame{});
        for (int i = 0; i < 25; ++i) {
            const float expected = static_cast<float>(155 + i);
            CHECK(mic_out1[static_cast<std::size_t>(2 + i)] == Frame{expected, -expected});
        }
        for (int i = 27; i < 128; ++i) {
            CHECK(mic_out1[static_cast<std::size_t>(i)] == Frame{});
        }
        CHECK(mic_out2[0] == Frame{});
        CHECK(mic_out2[1] == Frame{});
        for (int i = 0; i < 120; ++i) {
            const float expected = static_cast<float>(180 + i);
            CHECK(mic_out2[static_cast<std::size_t>(2 + i)] == Frame{expected, -expected});
        }
        for (int i = 122; i < 128; ++i) {
            CHECK(mic_out2[static_cast<std::size_t>(i)] == Frame{});
        }
        mic->stop();
    }

    SUBCASE("serialized input wrap rejects partially drained old cursor and losing controller") {
        audio::Server server(512);
        const std::uint64_t max_gen = audio::AudioRtTestAccess::kInputGenMask;

        audio::AudioRtTestAccess::seed_input_state(server, 1U, 0U, true, true);
        std::vector<Frame> stale(10);
        for (std::size_t i = 0; i < stale.size(); ++i) {
            const float v = static_cast<float>(100 + i);
            stale[i] = {v, -v};
        }
        server.push_input(stale);
        REQUIRE(server.input_frames(4).size() == 4);
        REQUIRE(server.input_frames_available() == 6);

        audio::AudioRtTestAccess::seed_input_state(server, max_gen, 0U, false, true);
        REQUIRE(server.set_input_active(true));
        CHECK(server.input_snapshot().generation == 1U);
        CHECK(server.input_snapshot().status == audio::Server::InputSnapshotStatus::Empty);
        CHECK(server.input_recorded() == 0);
        CHECK(server.input_frames_available() == 0);
        CHECK(server.input_frame(9) == Frame{});
        CHECK(server.input_frames(1).empty());

        std::vector<Frame> fresh(10);
        for (std::size_t i = 0; i < fresh.size(); ++i) {
            const float v = static_cast<float>(501 + i);
            fresh[i] = {v, -v};
        }
        server.push_input(fresh);
        CHECK(server.input_recorded() == 10);
        CHECK(server.input_frames_available() == 10);
        const auto head3 = server.input_frames(3);
        REQUIRE(head3.size() == 3);
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(head3[i] == fresh[i]);
        }
        CHECK(server.input_frames_available() == 7);
        const auto tail7 = server.input_frames(7);
        REQUIRE(tail7.size() == 7);
        for (std::size_t i = 0; i < 7; ++i) {
            CHECK(tail7[i] == fresh[3 + i]);
        }

        for (int iter = 0; iter < 64; ++iter) {
            audio::AudioRtTestAccess::seed_input_state(server, 1U, 0U, true, true);
            server.push_input(stale);
            REQUIRE(server.input_frames(4).size() == 4);
            audio::AudioRtTestAccess::seed_input_state(server, max_gen, 0U, false, true);

            std::atomic<bool> go{false};
            bool acq_ok = false;
            bool act_ok = false;
            std::thread t_acq([&] {
                while (!go.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                acq_ok = server.acquire_input();
            });
            std::thread t_act([&] {
                while (!go.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                act_ok = server.set_input_active(true);
            });
            go.store(true, std::memory_order_release);
            t_acq.join();
            t_act.join();

            REQUIRE(acq_ok);
            REQUIRE(act_ok);
            CHECK(server.input_snapshot().generation == 1U);
            CHECK(server.input_snapshot().status == audio::Server::InputSnapshotStatus::Empty);
            CHECK(server.input_recorded() == 0);
            CHECK(server.input_frames_available() == 0);
            server.push_input(fresh);
            CHECK(server.input_recorded() == 10);
            CHECK(server.input_frames_available() == 10);
            const auto first4 = server.input_frames(4);
            REQUIRE(first4.size() == 4);
            CHECK(server.input_frames_available() == 6);
            const auto rest6 = server.input_frames(6);
            REQUIRE(rest6.size() == 6);
            for (std::size_t i = 0; i < 6; ++i) {
                CHECK(rest6[i] == fresh[4 + i]);
            }
            server.release_input();
            REQUIRE(server.set_input_active(false));
        }

        audio::AudioRtTestAccess::seed_input_state(server, 1U, 0U, true, true);
        server.push_input(stale);
        REQUIRE(server.input_frames(4).size() == 4);
        audio::AudioRtTestAccess::seed_input_state(server, max_gen, 0U, false, true);

        struct WrapBarrier {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } wrap_barrier;

        struct InputActiveHookGuard {
            ~InputActiveHookGuard() noexcept {
                audio::detail::set_server_input_active_hook_for_testing(nullptr, nullptr);
            }
        };

        bool barrier_act_ok = false;
        std::thread t_loser([&] {
            InputActiveHookGuard const hook_guard;
            audio::detail::set_server_input_active_hook_for_testing(
                [](void* ctx) {
                    auto* b = static_cast<WrapBarrier*>(ctx);
                    if (b->armed.exchange(false, std::memory_order_acq_rel)) {
                        b->paused.store(true, std::memory_order_release);
                        while (!b->resume.load(std::memory_order_acquire) &&
                               b->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &wrap_barrier);
            barrier_act_ok = server.set_input_active(true);
        });

        while (!wrap_barrier.paused.load(std::memory_order_acquire) &&
               wrap_barrier.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool loser_paused = wrap_barrier.guard.ok();
        bool winner_acq_ok = false;
        std::vector<Frame> pre_drain;
        if (loser_paused) {
            winner_acq_ok = server.acquire_input();
            if (winner_acq_ok) {
                server.push_input(fresh);
                pre_drain = server.input_frames(4);
            }
        }
        wrap_barrier.resume.store(true, std::memory_order_release);
        t_loser.join();

        REQUIRE(loser_paused);
        REQUIRE(wrap_barrier.guard.ok());
        REQUIRE(winner_acq_ok);
        REQUIRE(barrier_act_ok);
        REQUIRE(pre_drain.size() == 4);
        CHECK(server.input_snapshot().generation == 1U);
        CHECK(server.input_recorded() == 10);
        CHECK(server.input_frames_available() == 6);
        const auto post_rest = server.input_frames(6);
        REQUIRE(post_rest.size() == 6);
        for (std::size_t i = 0; i < 6; ++i) {
            CHECK(post_rest[i] == fresh[4 + i]);
        }
        server.release_input();
        REQUIRE(server.set_input_active(false));
    }

    SUBCASE("stopped active microphone retires in mix_realtime without locking lifecycle mutex") {
        audio::Server server(kRate);
        server.set_input_enabled(true);
        REQUIRE(server.set_real_time(true));
        const auto mic_id = server.start(audio::microphone_stream()->instantiate(kRate, 1),
                                         "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        REQUIRE(server.input_active());
        server.stop(mic_id);

        std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep));
        StressGuard guard;
        std::atomic<bool> finished{false};
        {
            auto held = audio::AudioRtTestAccess::lock_input_lifecycle(server);
            std::thread mixer([&] {
                server.mix_realtime(step);
                finished.store(true, std::memory_order_release);
            });
            while (!finished.load(std::memory_order_acquire) && guard.keep_going()) {
                std::this_thread::yield();
            }
            held.unlock();
            mixer.join();
        }
        REQUIRE(guard.ok());
        REQUIRE(finished.load());
        CHECK(server.playback_count() == 0);
        CHECK(server.input_active());
        server.pump_events();
        CHECK(!server.input_active());

        StressGuard stress_guard;
        std::atomic<bool> stop_ctrl{false};
        std::thread ctrl([&] {
            while (!stop_ctrl.load(std::memory_order_acquire) && stress_guard.keep_going()) {
                server.set_input_active(true);
                server.set_input_active(false);
                server.set_input_enabled(false);
                server.set_input_enabled(true);
                std::this_thread::yield();
            }
        });
        bool all_retired = true;
        for (int i = 0; i < 32 && stress_guard.keep_going(); ++i) {
            const auto id = server.start(audio::microphone_stream()->instantiate(kRate, 1),
                                         "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
            server.stop(id);
            server.mix_realtime(step);
            if (server.playback_count() != 0) {
                all_retired = false;
            }
        }
        stop_ctrl.store(true, std::memory_order_release);
        ctrl.join();
        server.pump_events();
        REQUIRE(stress_guard.ok());
        CHECK(all_retired);
    }

    SUBCASE("bulk reader clamps lag properly with old base near half-range") {
        audio::Server server(512);
        server.set_input_enabled(true);
        REQUIRE(server.set_input_active(true));
        const std::uint64_t gen = server.input_snapshot().generation;
        constexpr std::uint64_t kHalfRange = std::uint64_t{1} << 63U;
        const std::uint64_t head_start = kHalfRange + 488U;
        audio::AudioRtTestAccess::seed_input_cursors(server, gen, 0U, head_start, head_start - 88U);
        std::vector<Frame> newest(512);
        for (std::size_t i = 0; i < newest.size(); ++i) {
            const float val = static_cast<float>(i + 10);
            newest[i] = {val, -val};
        }
        server.push_input(newest);
        const std::vector<Frame> got = server.input_frames(512);
        REQUIRE(got.size() == 512);
        for (std::size_t i = 0; i < got.size(); ++i) {
            CHECK(got[i] == newest[i]);
        }
    }

    SUBCASE("bulk reader verifies single generation and consecutive indices per batch") {
        constexpr int kSmallRate = 512;
        audio::Server server(kSmallRate);
        server.set_input_enabled(true);
        REQUIRE(server.set_input_active(true));

        StressGuard guard;
        std::atomic<bool> done{false};
        std::atomic<std::uint64_t> mic_samples_checked{0};
        std::atomic<std::uint64_t> bulk_batches_checked{0};
        std::atomic<int> takes_observed{0};

        std::thread producer([&] {
            for (int take = 0; take < 4 && guard.keep_going(); ++take) {
                if (take > 0) {
                    if (!server.set_input_active(false) || !server.set_input_active(true)) {
                        guard.fail();
                        return;
                    }
                }
                const std::uint64_t gen = server.input_snapshot().generation;
                std::uint64_t seq = 0;
                constexpr std::size_t kChunk = 128;
                std::vector<Frame> batch(kChunk);
                for (int wrap = 0; wrap < 32 && guard.keep_going(); ++wrap) {
                    for (std::size_t i = 0; i < kChunk; ++i) {
                        batch[i] = {static_cast<float>(gen), static_cast<float>(seq + i + 1)};
                    }
                    server.push_input(batch);
                    seq += kChunk;
                    if (wrap % 4 == 0) {
                        std::this_thread::yield();
                    }
                }
                while (guard.keep_going() &&
                       takes_observed.load(std::memory_order_acquire) <= take) {
                    std::this_thread::yield();
                }
            }
            while (guard.keep_going() &&
                   bulk_batches_checked.load(std::memory_order_acquire) == 0) {
                std::this_thread::yield();
            }
            done.store(true, std::memory_order_release);
        });

        std::thread stalled_mic([&] {
            const auto cap = static_cast<std::uint64_t>(server.input_buffer_length_frames());
            std::uint64_t last_gen = 0;
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                const auto snap = server.input_snapshot();
                if (snap.active && snap.recorded > 0) {
                    const std::uint64_t start = snap.recorded > cap ? snap.recorded - cap : 0;
                    std::uint64_t checked_here = 0;
                    for (std::uint64_t idx = start; idx < snap.recorded && guard.keep_going();
                         ++idx) {
                        Frame f{};
                        if (server.try_read_input_frame(snap.generation, idx, f)) {
                            if (f.left != static_cast<float>(snap.generation) ||
                                f.right != static_cast<float>(idx + 1)) {
                                guard.fail();
                                return;
                            }
                            ++checked_here;
                        }
                    }
                    if (checked_here > 0) {
                        mic_samples_checked.fetch_add(checked_here, std::memory_order_relaxed);
                        if (snap.generation != last_gen) {
                            last_gen = snap.generation;
                            takes_observed.fetch_add(1, std::memory_order_release);
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });

        std::thread bulk_reader([&] {
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                const int avail = server.input_frames_available();
                if (avail > 0) {
                    const int ask = std::min(avail, 64);
                    const std::vector<Frame> got = server.input_frames(ask);
                    if (!got.empty()) {
                        const float gen = got.front().left;
                        const float start_seq = got.front().right;
                        if (!std::isfinite(gen) || gen < 1.0F || !std::isfinite(start_seq) ||
                            start_seq < 1.0F) {
                            guard.fail();
                            return;
                        }
                        for (std::size_t i = 1; i < got.size(); ++i) {
                            if (got[i].left != gen ||
                                got[i].right != start_seq + static_cast<float>(i)) {
                                guard.fail();
                                return;
                            }
                        }
                        bulk_batches_checked.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                std::this_thread::yield();
            }
        });

        producer.join();
        stalled_mic.join();
        bulk_reader.join();

        CHECK(guard.ok());
        CHECK(takes_observed.load() == 4);
        CHECK(mic_samples_checked.load() > 0);
        CHECK(bulk_batches_checked.load() > 0);
    }
}

TEST_CASE("Server bus targets preserve distinct logical names across layout changes") {
    constexpr std::size_t kStep = static_cast<std::size_t>(audio::Server::kMixStep);
    const auto steady = make_tone_stream(static_cast<int>(kStep) * 16, 1.0F, true);

    SUBCASE("removing FX keeps Master 0.25 + FX 0.5 at 0.75") {
        audio::Server server(kRate);
        auto with_fx = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [{"name": "Master"}, {"name": "FX", "send": "Master"}]
        })"));
        REQUIRE(with_fx.ok());
        server.set_layout(with_fx.value());

        const auto id =
            server.start(steady->instantiate(kRate, 1), "Master", {Frame{0.25F, 0.25F}}, 0.0, 1.0F);
        server.set_bus_volumes(id,
                               {{"Master", {Frame{0.25F, 0.25F}}}, {"FX", {Frame{0.5F, 0.5F}}}});
        const auto step1 = mix_all(server, kStep);
        CHECK(step1.back().left == doctest::Approx(0.75F));

        auto without_fx = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [{"name": "Master"}]
        })"));
        REQUIRE(without_fx.ok());
        server.set_layout(without_fx.value());

        const auto step2 = mix_all(server, kStep);
        for (std::size_t i = 0; i < step2.size(); ++i) {
            CHECK(step2[i].left == doctest::Approx(0.75F).epsilon(0.0001));
        }
    }

    SUBCASE("adding previously absent FX causes no spurious Master fade") {
        audio::Server server(kRate);
        auto without_fx = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [{"name": "Master"}]
        })"));
        REQUIRE(without_fx.ok());
        server.set_layout(without_fx.value());

        const auto id =
            server.start(steady->instantiate(kRate, 1), "Master", {Frame{0.25F, 0.25F}}, 0.0, 1.0F);
        server.set_bus_volumes(id,
                               {{"Master", {Frame{0.25F, 0.25F}}}, {"FX", {Frame{0.5F, 0.5F}}}});
        const auto step1 = mix_all(server, kStep);
        CHECK(step1.back().left == doctest::Approx(0.75F));

        auto with_fx = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [{"name": "Master"}, {"name": "FX", "send": "Master"}]
        })"));
        REQUIRE(with_fx.ok());
        server.set_layout(with_fx.value());

        const auto step2 = mix_all(server, kStep);
        for (std::size_t i = 0; i < step2.size(); ++i) {
            CHECK(step2[i].left == doctest::Approx(0.75F).epsilon(0.0001));
        }
    }

    SUBCASE("reordering buses and two distinct missing names do not conflate") {
        audio::Server server(kRate);
        auto layout_a = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [
                {"name": "Master"},
                {"name": "Music", "send": "Master"},
                {"name": "SFX", "send": "Master"}
            ]
        })"));
        REQUIRE(layout_a.ok());
        server.set_layout(layout_a.value());

        const auto id =
            server.start(steady->instantiate(kRate, 1), "Music", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        server.set_bus_volumes(id, {
                                       {"MissingA", {Frame{0.2F, 0.2F}}},
                                       {"MissingB", {Frame{0.4F, 0.4F}}},
                                       {"Music", {Frame{0.1F, 0.1F}}},
                                   });
        const auto step1 = mix_all(server, kStep);
        CHECK(step1.back().left == doctest::Approx(0.7F));

        auto layout_b = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [
                {"name": "Master"},
                {"name": "SFX", "send": "Master"},
                {"name": "Music", "send": "Master"},
                {"name": "MissingA", "send": "Master"}
            ]
        })"));
        REQUIRE(layout_b.ok());
        server.set_layout(layout_b.value());

        const auto step2 = mix_all(server, kStep);
        for (std::size_t i = 0; i < step2.size(); ++i) {
            CHECK(step2[i].left == doctest::Approx(0.7F).epsilon(0.0001));
        }
    }
}

TEST_CASE("CaptureInstance is race-free with concurrent reads and clear_buffer") {
    audio::CaptureInstance capture(0.25F, kRate);
    constexpr int kChunk = 256;
    constexpr int kBatches = 400;
    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<std::int64_t> consumed{0};
    std::atomic<std::int64_t> consumed_before_clear{0};
    std::atomic<std::int64_t> consumed_after_clear{0};
    std::atomic<bool> clear_ack{false};
    std::atomic<bool> producer_after_clear{false};
    std::atomic<int> clears{0};

    std::thread producer([&] {
        const std::vector<Frame> src(kChunk, Frame{0.25F, -0.25F});
        std::vector<Frame> dst(kChunk);
        for (int b = 0; b < kBatches && guard.keep_going(); ++b) {
            if (b == kBatches / 2) {
                while (guard.keep_going() && !clear_ack.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }
            const bool post_clear = clear_ack.load(std::memory_order_acquire);
            capture.process(src.data(), dst.data(), kChunk);
            if (post_clear) {
                producer_after_clear.store(true, std::memory_order_release);
            }
            if (b == 0) {
                while (guard.keep_going() &&
                       consumed_before_clear.load(std::memory_order_acquire) == 0) {
                    std::this_thread::yield();
                }
            }
            if (b % 8 == 0) {
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        int iter = 0;
        while (guard.keep_going() &&
               (!done.load(std::memory_order_acquire) || capture.frames_available() > 0)) {
            const bool cleared_once = clear_ack.load(std::memory_order_acquire);
            const bool may_clear =
                cleared_once ? (consumed_after_clear.load(std::memory_order_acquire) > 0)
                             : (consumed_before_clear.load(std::memory_order_acquire) > 0);
            if (may_clear && iter % 13 == 0) {
                capture.clear_buffer();
                clears.fetch_add(1, std::memory_order_relaxed);
                clear_ack.store(true, std::memory_order_release);
            } else if (capture.can_get_buffer(128)) {
                const auto got = capture.get_buffer(128);
                const auto count = static_cast<std::int64_t>(got.size());
                consumed.fetch_add(count, std::memory_order_relaxed);
                if (!clear_ack.load(std::memory_order_acquire)) {
                    consumed_before_clear.fetch_add(count, std::memory_order_release);
                } else {
                    consumed_after_clear.fetch_add(count, std::memory_order_release);
                }
                for (const Frame& f : got) {
                    if (f.left != 0.25F || f.right != -0.25F) {
                        guard.fail();
                        return;
                    }
                }
            } else {
                std::this_thread::yield();
            }
            ++iter;
        }
    });

    producer.join();
    consumer.join();
    CHECK(guard.ok());
    CHECK(capture.pushed_frames() + capture.discarded_frames() == kChunk * kBatches);
    CHECK(consumed.load() <= capture.pushed_frames());
    CHECK(consumed_before_clear.load() > 0);
    CHECK(producer_after_clear.load());
    CHECK(consumed_after_clear.load() > 0);
    CHECK(clears.load() > 0);
}

TEST_CASE("RecordInstance isolates 2 slots across late producers and past 24-bit generations") {
    TestMixContext context;
    audio::EffectSlot slot;
    slot.type = "record";
    auto made = audio::make_effect(slot, context);
    REQUIRE(made.ok());
    auto& record = static_cast<audio::RecordInstance&>(*made.value());

    SUBCASE("stop without restart seals recording and drops") {
        const std::vector<Frame> old_block(512, Frame{0.11F, -0.11F});
        std::vector<Frame> dst(512);
        record.set_recording_active(true);
        record.process(old_block.data(), dst.data(), 512);
        record.set_recording_active(false);
        const std::size_t after_stop = record.frames().size();
        const std::uint64_t drops_after_stop = record.dropped_frames();
        REQUIRE(after_stop == 512);

        record.process(old_block.data(), dst.data(), 512);
        CHECK(record.frames().size() == after_stop);
        CHECK(record.dropped_frames() == drops_after_stop);
    }

    SUBCASE("late producer paused after admission cannot steal capacity from fresh takes") {
        constexpr std::size_t kFull = audio::RecordInstance::kRingFrames;
        std::vector<Frame> old_src(kFull, Frame{1.0F, -1.0F});
        std::vector<Frame> old_dst(kFull);
        std::vector<Frame> take2_src(kFull);
        std::vector<Frame> take2_dst(kFull);
        for (std::size_t i = 0; i < kFull; ++i) {
            const float val = static_cast<float>(i + 1);
            take2_src[i] = {val, -val};
        }

        record.set_recording_active(true);
        StressGuard guard;
        std::atomic<bool> paused_in_push{false};
        std::atomic<bool> resume_old{false};
        std::thread late_producer([&] {
            audio::AudioRtTestAccess::record_process_with_hook(
                record, old_src.data(), old_dst.data(), static_cast<int>(kFull), [] {},
                [&](std::size_t offset) {
                    if (offset == 0) {
                        paused_in_push.store(true, std::memory_order_release);
                        while (!resume_old.load(std::memory_order_acquire) && guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                });
        });

        while (!paused_in_push.load(std::memory_order_acquire) && guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = guard.ok();
        if (!paused_ok) {
            resume_old.store(true, std::memory_order_release);
            late_producer.join();
            REQUIRE(paused_ok);
        }

        record.set_recording_active(false);
        record.set_recording_active(true);
        record.set_recording_active(false);
        record.set_recording_active(true);

        resume_old.store(true, std::memory_order_release);
        late_producer.join();
        REQUIRE(guard.ok());

        record.process(take2_src.data(), take2_dst.data(), static_cast<int>(kFull));
        record.set_recording_active(false);
        const auto captured = record.frames();
        REQUIRE(captured.size() == kFull);
        CHECK(record.dropped_frames() == 0);
        for (std::size_t i = 0; i < kFull; ++i) {
            if (captured[i] != take2_src[i]) {
                CHECK(captured[i] == take2_src[i]);
                break;
            }
        }
    }

    SUBCASE("producer paused before validation cannot adopt a subsequent take") {
        constexpr std::size_t kFull = audio::RecordInstance::kRingFrames;
        std::vector<Frame> old_src(kFull, Frame{-9.0F, 9.0F});
        std::vector<Frame> old_dst(kFull);
        std::vector<Frame> fresh_src(kFull);
        std::vector<Frame> fresh_dst(kFull);
        for (std::size_t i = 0; i < kFull; ++i) {
            const float val = static_cast<float>(i + 1);
            fresh_src[i] = {val, -val};
        }

        for (const bool pause_before_guard : {true, false}) {
            record.set_recording_active(true);
            StressGuard guard;
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
            std::thread old_producer([&] {
                audio::AudioRtTestAccess::record_process_with_hooks(
                    record, old_src.data(), old_dst.data(), static_cast<int>(kFull),
                    [&] {
                        if (pause_before_guard) {
                            paused.store(true, std::memory_order_release);
                            while (!resume.load(std::memory_order_acquire) && guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    [&] {
                        if (!pause_before_guard) {
                            paused.store(true, std::memory_order_release);
                            while (!resume.load(std::memory_order_acquire) && guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    [] {}, [](std::size_t) {});
            });

            while (!paused.load(std::memory_order_acquire) && guard.keep_going()) {
                std::this_thread::yield();
            }
            const bool paused_ok = guard.ok();
            if (!paused_ok) {
                resume.store(true, std::memory_order_release);
                old_producer.join();
                REQUIRE(paused_ok);
            }

            record.set_recording_active(false);
            const std::uint64_t drops_after_stop = record.dropped_frames();
            record.set_recording_active(true);

            resume.store(true, std::memory_order_release);
            old_producer.join();
            REQUIRE(guard.ok());
            CHECK(drops_after_stop == 0);

            record.process(fresh_src.data(), fresh_dst.data(), static_cast<int>(kFull));
            CHECK(record.dropped_frames() == 0);
            record.set_recording_active(false);
            const auto captured = record.frames();
            REQUIRE(captured.size() == kFull);
            CHECK(record.dropped_frames() == 0);
            for (std::size_t i = 0; i < kFull; ++i) {
                if (captured[i] != fresh_src[i]) {
                    CHECK(captured[i] == fresh_src[i]);
                    break;
                }
            }
        }
    }

    SUBCASE("drop reporting and full retained prefix remain exact past 24-bit generations") {
        constexpr std::uint64_t kPast24Bit = (std::uint64_t{1} << 24U) + 17U;
        audio::AudioRtTestAccess::seed_record_control(record, kPast24Bit, 0, false);
        record.set_recording_active(true);
        constexpr std::size_t kExtra = 1024;
        constexpr std::size_t kTotal = audio::RecordInstance::kRingFrames + kExtra;
        std::vector<Frame> src(kTotal);
        std::vector<Frame> dst(kTotal);
        for (std::size_t i = 0; i < kTotal; ++i) {
            const float val = static_cast<float>(i + 1);
            src[i] = {val, -val};
        }
        record.process(src.data(), dst.data(), static_cast<int>(kTotal));
        CHECK(record.dropped_frames() == kExtra);
        const auto active_prefix = record.frames();
        REQUIRE(active_prefix.size() == audio::RecordInstance::kRingFrames);
        for (std::size_t i = 0; i < audio::RecordInstance::kRingFrames; ++i) {
            if (active_prefix[i] != src[i]) {
                CHECK(active_prefix[i] == src[i]);
                break;
            }
        }
        record.set_recording_active(false);
        const auto final_prefix = record.frames();
        REQUIRE(final_prefix.size() == audio::RecordInstance::kRingFrames);
        for (std::size_t i = 0; i < audio::RecordInstance::kRingFrames; ++i) {
            if (final_prefix[i] != src[i]) {
                CHECK(final_prefix[i] == src[i]);
                break;
            }
        }
        CHECK(record.dropped_frames() == kExtra);
    }

    SUBCASE("concurrent takes with unique markers never leak across takes") {
        StressGuard guard;
        std::atomic<bool> stop_producer{false};
        std::atomic<float> active_marker{0.0F};
        std::atomic<float> seen_marker{0.0F};

        std::thread producer([&] {
            std::vector<Frame> dst(256);
            std::vector<Frame> block(256);
            while (guard.keep_going() && !stop_producer.load(std::memory_order_acquire)) {
                const float marker = active_marker.load(std::memory_order_acquire);
                std::fill(block.begin(), block.end(), Frame{marker, -marker});
                seen_marker.store(marker, std::memory_order_release);
                record.process(block.data(), dst.data(), static_cast<int>(block.size()));
                std::this_thread::yield();
            }
        });

        int non_empty_takes = 0;
        for (int take = 1; take <= 8 && guard.keep_going(); ++take) {
            const float marker = static_cast<float>(take * 10);
            active_marker.store(marker, std::memory_order_release);
            while (guard.keep_going() && seen_marker.load(std::memory_order_acquire) != marker) {
                std::this_thread::yield();
            }
            record.set_recording_active(true);
            while (guard.keep_going() && record.ring_available_read() == 0) {
                std::this_thread::yield();
            }
            record.set_recording_active(false);
            const auto captured = record.frames();
            if (!captured.empty()) {
                ++non_empty_takes;
            }
            for (const Frame& f : captured) {
                if (f.left != -f.right || f.left != marker) {
                    guard.fail();
                    break;
                }
            }
        }
        stop_producer.store(true, std::memory_order_release);
        producer.join();
        CHECK(guard.ok());
        CHECK(non_empty_takes == 8);
    }

    SUBCASE("zero heap allocations in RecordInstance::process") {
        const std::vector<Frame> block(512, Frame{0.5F, -0.25F});
        std::vector<Frame> dst(512);
        record.set_recording_active(true);
#ifdef SLASH_TEST_COUNT_ALLOCS
        std::size_t allocs = 0;
        std::size_t frees = 0;
        {
            AllocScope scope;
            for (int i = 0; i < 8; ++i) {
                record.process(block.data(), dst.data(), 512);
            }
            allocs = scope.allocs();
            frees = scope.frees();
        }
        CHECK(allocs == 0);
        CHECK(frees == 0);
#else
        for (int i = 0; i < 8; ++i) {
            record.process(block.data(), dst.data(), 512);
        }
#endif
        record.set_recording_active(false);
        REQUIRE(record.frames().size() == 4096);
        CHECK(record.frames()[0] == Frame{0.5F, -0.25F});
        CHECK(record.frames()[4095] == Frame{0.5F, -0.25F});
        CHECK(record.dropped_frames() == 0);
    }
}

TEST_CASE("Long synchronous Server::mix recordings retain all frames without drops") {
    constexpr std::size_t kSteps = 513;
    constexpr std::size_t kTotalFrames = kSteps * static_cast<std::size_t>(audio::Server::kMixStep);
    REQUIRE(kTotalFrames > audio::RecordInstance::kRingFrames);

    auto make_server = [] {
        auto server = std::make_unique<audio::Server>(kRate);
        auto layout = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [{"name": "Master", "effects": [{"type": "record"}]}]
        })"));
        REQUIRE(layout.ok());
        server->set_layout(layout.value());
        server->start(make_tone_stream(2048, 0.25F, true)->instantiate(kRate, 1), "Master",
                      {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        return server;
    };

    SUBCASE("single long synchronous render") {
        auto server = make_server();
        auto* rec = audio::record_effect(*server, 0, 0);
        rec->set_recording_active(true);
        static_cast<void>(mix_all(*server, kTotalFrames, false));
        rec->set_recording_active(false);
        CHECK(rec->frames().size() == kTotalFrames);
        CHECK(rec->dropped_frames() == 0);
    }

    SUBCASE("repeated synchronous mix calls without external drain") {
        auto server = make_server();
        auto* rec = audio::record_effect(*server, 0, 0);
        rec->set_recording_active(true);
        for (std::size_t i = 0; i < kSteps; ++i) {
            static_cast<void>(
                mix_all(*server, static_cast<std::size_t>(audio::Server::kMixStep), false));
        }
        rec->set_recording_active(false);
        CHECK(rec->frames().size() == kTotalFrames);
        CHECK(rec->dropped_frames() == 0);
    }

    SUBCASE("realtime mix fills ring, allocates zero memory through overflow, and counts drops") {
        auto server = make_server();
        REQUIRE(server->set_real_time(true));
        auto* rec = audio::record_effect(*server, 0, 0);
        std::vector<Frame> out(kTotalFrames * static_cast<std::size_t>(server->channel_count()));
        rec->set_recording_active(true);
#ifdef SLASH_TEST_COUNT_ALLOCS
        std::size_t allocs = 0;
        std::size_t frees = 0;
        {
            AllocScope scope;
            server->mix_realtime(out);
            allocs = scope.allocs();
            frees = scope.frees();
        }
        CHECK(allocs == 0);
        CHECK(frees == 0);
#else
        server->mix_realtime(out);
#endif
        rec->set_recording_active(false);
        CHECK(rec->frames().size() == audio::RecordInstance::kRingFrames);
        CHECK(rec->dropped_frames() == kTotalFrames - audio::RecordInstance::kRingFrames);
    }
}

TEST_CASE("SpectrumAnalyzerInstance triple buffering publishes distinct spectra") {
    audio::SpectrumAnalyzerInstance analyzer(256, kRate);
    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<int> distinct_spectra{0};
    std::atomic<int> current_step{0};

    std::thread producer([&] {
        std::vector<Frame> src(512);
        std::vector<Frame> dst(512);
        for (int step = 1; step <= 20 && guard.keep_going(); ++step) {
            const float amp = 0.05F * static_cast<float>(step);
            std::fill(src.begin(), src.end(), Frame{amp, amp});
            current_step.store(step, std::memory_order_release);
            analyzer.process(src.data(), dst.data(), static_cast<int>(src.size()));
            while (guard.keep_going() && distinct_spectra.load(std::memory_order_acquire) < step &&
                   step <= 5) {
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        float last_mag = -1.0F;
        while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
            const Frame mag = analyzer.magnitude_for_frequency_range(0.0F, 500.0F);
            if (!std::isfinite(mag.left) || !std::isfinite(mag.right)) {
                guard.fail();
                return;
            }
            if (mag.left > 0.01F && std::abs(mag.left - last_mag) > 0.005F) {
                last_mag = mag.left;
                distinct_spectra.fetch_add(1, std::memory_order_release);
            }
            std::this_thread::yield();
        }
    });

    producer.join();
    consumer.join();
    CHECK(guard.ok());
    CHECK(distinct_spectra.load() >= 5);
}

TEST_CASE("GeneratorPlayback isolates 2 slots across clear, stop, and restart") {
    SUBCASE("aligned and non-aligned stop -> clear -> push B -> start yield zero stale A") {
        for (const int stop_offset : {128, 17, 145}) {
            audio::StreamFile settings;
            settings.mix_rate = static_cast<float>(kRate);
            settings.buffer_length = 0.25F;
            auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);

            const std::vector<Frame> take_a(512, Frame{0.75F, -0.75F});
            const std::vector<Frame> take_b(512, Frame{0.25F, -0.25F});
            std::vector<Frame> out(512);

            playback->start(0.0);
            REQUIRE(gen->push_buffer(take_a));
            REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
            REQUIRE(playback->mix(out.data(), 1.0F, stop_offset) == stop_offset);

            playback->stop();
            gen->clear_buffer();
            REQUIRE(gen->push_buffer(take_b));
            playback->start(0.0);

            std::fill(out.begin(), out.end(), Frame{});
            REQUIRE(playback->mix(out.data(), 1.0F, 512) == 512);
            for (int i = 0; i < 130; ++i) {
                CHECK(out[static_cast<std::size_t>(i)] == Frame{});
            }
            for (int i = 130; i < 512; ++i) {
                CHECK(out[static_cast<std::size_t>(i)].left == doctest::Approx(0.25F));
                CHECK(out[static_cast<std::size_t>(i)].right == doctest::Approx(-0.25F));
            }
        }
    }

    SUBCASE("stopped mix after clear never consumes restart latency") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);

        const std::vector<Frame> take_a(512, Frame{0.75F, -0.75F});
        const std::vector<Frame> take_b(512, Frame{0.25F, -0.25F});
        std::vector<Frame> out(512);

        playback->start(0.0);
        REQUIRE(gen->push_buffer(take_a));
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);

        playback->stop();
        gen->clear_buffer();
        std::fill(out.begin(), out.end(), Frame{1.0F, 1.0F});
        CHECK(playback->mix(out.data(), 1.0F, 17) == 17);
        for (int i = 0; i < 17; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }
        CHECK(playback->mix(out.data(), 1.0F, 256) == 128);

        REQUIRE(gen->push_buffer(take_b));
        playback->start(0.0);
        std::fill(out.begin(), out.end(), Frame{});
        REQUIRE(playback->mix(out.data(), 1.0F, 512) == 512);
        for (int i = 0; i < 130; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 130; i < 512; ++i) {
            CHECK(out[static_cast<std::size_t>(i)].left == doctest::Approx(0.25F));
            CHECK(out[static_cast<std::size_t>(i)].right == doctest::Approx(-0.25F));
        }
    }

    SUBCASE("restart without clear preserves staged frames and phase") {
        for (const int extra_push : {0, 17}) {
            audio::StreamFile settings;
            settings.mix_rate = static_cast<float>(kRate);
            settings.buffer_length = 0.25F;
            auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);

            const std::size_t count = static_cast<std::size_t>(128 + extra_push);
            std::vector<Frame> seq(count);
            for (std::size_t i = 0; i < count; ++i) {
                const float val = static_cast<float>(i + 1);
                seq[i] = {val, -val};
            }
            std::vector<Frame> out(128);

            playback->start(0.0);
            REQUIRE(gen->push_buffer(seq));
            REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
            if (extra_push > 0) {
                REQUIRE(playback->mix(out.data(), 1.0F, extra_push) == extra_push);
            }
            playback->stop();
            playback->start(0.0);
            std::fill(out.begin(), out.end(), Frame{});
            REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
            if (extra_push == 0) {
                CHECK(out[0] == Frame{});
                CHECK(out[1] == Frame{});
                for (int i = 2; i < 128; ++i) {
                    const float expected = static_cast<float>(i - 1);
                    CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
                }
            } else {
                const float expected = static_cast<float>(extra_push - 1);
                CHECK(out[0] == Frame{expected, -expected});
            }
        }
    }

    SUBCASE("restart without clear before first refill resets phase at offsets 1, 17, and 127") {
        for (const int offset : {1, 17, 127}) {
            audio::StreamFile settings;
            settings.mix_rate = static_cast<float>(kRate);
            settings.buffer_length = 0.25F;
            auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);

            std::vector<Frame> seq(128);
            for (std::size_t i = 0; i < seq.size(); ++i) {
                const float val = static_cast<float>(i + 1);
                seq[i] = {val, -val};
            }
            std::vector<Frame> out(256);

            playback->start(0.0);
            REQUIRE(gen->push_buffer(seq));
            REQUIRE(playback->mix(out.data(), 1.0F, offset) == offset);
            CHECK(playback->position() == 0.0);

            playback->stop();
            playback->start(0.0);
            std::fill(out.begin(), out.end(), Frame{9.0F, -9.0F});
            REQUIRE(playback->mix(out.data(), 1.0F, 256) == 256);
            for (int i = 0; i < 130; ++i) {
                CHECK(out[static_cast<std::size_t>(i)] == Frame{});
            }
            for (int i = 130; i < 256; ++i) {
                const float expected = static_cast<float>(i - 130 + 1);
                CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
            }
        }
    }

    SUBCASE("active start after push before first mix eagerly pulls markers like baseline") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);

        std::vector<Frame> seq(128);
        for (std::size_t i = 0; i < seq.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            seq[i] = {val, -val};
        }
        std::vector<Frame> out(128, Frame{9.0F, -9.0F});

        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));
        playback->start(0.0);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[0] == Frame{});
        CHECK(out[1] == Frame{});
        for (int i = 2; i < 128; ++i) {
            const float expected = static_cast<float>(i - 1);
            CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
        CHECK(gen->skips() == 1);
        const auto expected_pos =
            static_cast<double>(static_cast<float>(128) / static_cast<float>(kRate));
        CHECK(std::bit_cast<std::uint64_t>(playback->position()) ==
              std::bit_cast<std::uint64_t>(expected_pos));
    }

    SUBCASE("skips and position match baseline across empty mix, clear, and start") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);

        std::vector<Frame> out(128);
        double expected_pos = 0.0;
        const auto step_delta =
            static_cast<double>(static_cast<float>(128) / static_cast<float>(kRate));
        playback->start(0.0);
        for (int n = 1; n <= 3; ++n) {
            REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
            expected_pos += step_delta;
            CHECK(gen->skips() == n);
            CHECK(std::bit_cast<std::uint64_t>(playback->position()) ==
                  std::bit_cast<std::uint64_t>(expected_pos));
        }

        playback->stop();
        gen->clear_buffer();
        CHECK(gen->skips() == 3);
        CHECK(playback->position() == 0.0);

        playback->start(0.0);
        CHECK(gen->skips() == 0);
        CHECK(playback->position() == 0.0);
    }

    SUBCASE("full-ring barrier at read boundary protects slot during clear and B refill") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.05F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        const int cap = gen->frames_available();
        REQUIRE(cap >= 512);

        const std::vector<Frame> take_a(static_cast<std::size_t>(cap), Frame{0.75F, -0.75F});
        std::vector<Frame> take_b(static_cast<std::size_t>(cap));
        for (std::size_t i = 0; i < take_b.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            take_b[i] = {val, -val};
        }
        REQUIRE(gen->push_buffer(take_a));
        playback->start(0.0);

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
            std::atomic<std::size_t> seen_avail{0};
        } hook;

        struct GenMixHookGuard {
            ~GenMixHookGuard() noexcept {
                audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> first_out(256);
        int first_mixed = 0;
        std::thread mixer([&] {
            GenMixHookGuard const hook_guard;
            audio::detail::set_generator_mix_hook_for_testing(
                [](void* ctx, std::size_t avail) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->seen_avail.store(avail, std::memory_order_release);
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            first_mixed = playback->mix(first_out.data(), 1.0F, 256);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        int avail_after_clear = -1;
        bool pushed_b = false;
        int avail_after_push = -1;
        if (paused_ok) {
            playback->stop();
            gen->clear_buffer();
            avail_after_clear = gen->frames_available();
            pushed_b = gen->push_buffer(take_b);
            avail_after_push = gen->frames_available();
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        CHECK(hook.seen_avail.load() == static_cast<std::size_t>(cap));
        REQUIRE(avail_after_clear == cap);
        REQUIRE(pushed_b);
        CHECK(avail_after_push == 0);
        CHECK(gen->frames_available() == 0);
        CHECK(first_mixed == 256);

        playback->start(0.0);
        const int total_out = 130 + cap;
        std::vector<Frame> out(static_cast<std::size_t>(total_out));
        REQUIRE(playback->mix(out.data(), 1.0F, total_out) == total_out);
        for (int i = 0; i < 130; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 0; i < cap; ++i) {
            const float expected = static_cast<float>(i + 1);
            CHECK(out[static_cast<std::size_t>(130 + i)] == Frame{expected, -expected});
        }
    }

    SUBCASE("mid-512-frame stop, clear, refill, and start keeps Server voice alive with zero A") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(512, Frame{0.75F, -0.75F});
        const std::vector<Frame> take_b(1024, Frame{0.25F, -0.25F});
        REQUIRE(gen->push_buffer(take_a));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct GenMixHookGuard {
            ~GenMixHookGuard() noexcept {
                audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            GenMixHookGuard const hook_guard;
            audio::detail::set_generator_mix_hook_for_testing(
                [](void* ctx, std::size_t /*avail*/) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        auto* pb = paused_ok ? server.playback(id) : nullptr;
        bool pushed_b = false;
        if (pb != nullptr) {
            pb->stop();
            gen->clear_buffer();
            pushed_b = gen->push_buffer(take_b);
            pb->start(0.0);
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(pb != nullptr);
        REQUIRE(pushed_b);
        REQUIRE(hook.guard.ok());
        REQUIRE(server.is_active(id));

        const auto step2 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step2.size() == 512);
        for (int i = 0; i < 194; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 194; i < 512; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)].left == doctest::Approx(0.25F));
            CHECK(step2[static_cast<std::size_t>(i)].right == doctest::Approx(-0.25F));
        }
    }

    SUBCASE("Server voice survives stop, clear, refill, and start at pre-validation boundary") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(512, Frame{0.75F, -0.75F});
        const std::vector<Frame> take_b(1024, Frame{0.25F, -0.25F});
        REQUIRE(gen->push_buffer(take_a));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> hit_stage1{false};
            std::atomic<bool> resume_stage1{false};
            std::atomic<bool> hit_stage2{false};
            std::atomic<bool> resume_stage2{false};
        } hook;

        struct GenStageHookGuard {
            ~GenStageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            GenStageHookGuard const hook_guard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (stage == 1 && !s->hit_stage1.exchange(true, std::memory_order_acq_rel)) {
                        while (!s->resume_stage1.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    } else if (stage == 2 &&
                               !s->hit_stage2.exchange(true, std::memory_order_acq_rel)) {
                        while (!s->resume_stage2.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });

        while (!hook.hit_stage1.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool s1_ok = hook.guard.ok();
        auto* pb = s1_ok ? server.playback(id) : nullptr;
        if (pb != nullptr) {
            pb->stop();
        }
        hook.resume_stage1.store(true, std::memory_order_release);

        while (s1_ok && !hook.hit_stage2.load(std::memory_order_acquire) &&
               hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool s2_ok = hook.guard.ok() && hook.hit_stage2.load(std::memory_order_acquire);
        bool pushed_b = false;
        if (s2_ok && pb != nullptr) {
            gen->clear_buffer();
            pushed_b = gen->push_buffer(take_b);
            pb->start(0.0);
        }
        hook.resume_stage2.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(s1_ok);
        REQUIRE(s2_ok);
        REQUIRE(pb != nullptr);
        REQUIRE(pushed_b);
        REQUIRE(hook.guard.ok());
        REQUIRE(server.is_active(id));

        const auto step2 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step2.size() == 512);
        for (int i = 0; i < 194; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 194; i < 512; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)].left == doctest::Approx(0.25F));
            CHECK(step2[static_cast<std::size_t>(i)].right == doctest::Approx(-0.25F));
        }
    }

    SUBCASE("stage-1-only restart preserves full indexed B sequence with zero lost frames") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(1024, Frame{0.75F, -0.75F});
        std::vector<Frame> take_b(1536);
        for (std::size_t i = 0; i < take_b.size(); ++i) {
            const float val = static_cast<float>(i + 1) / 2048.0F;
            take_b[i] = {val, -val};
        }
        REQUIRE(gen->push_buffer(take_a));
        const auto warm = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(warm.size() == 512);
        CHECK(warm.back().left == doctest::Approx(0.75F));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> hit_stage1{false};
            std::atomic<bool> resume_stage1{false};
        } hook;

        struct GenStageHookGuard {
            ~GenStageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            GenStageHookGuard const hook_guard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (stage == 1 && s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->hit_stage1.store(true, std::memory_order_release);
                        while (!s->resume_stage1.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });

        while (!hook.hit_stage1.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool s1_ok = hook.guard.ok();
        auto* pb = s1_ok ? server.playback(id) : nullptr;
        bool pushed_b = false;
        if (pb != nullptr) {
            pb->stop();
            gen->clear_buffer();
            pushed_b = gen->push_buffer(take_b);
            pb->start(0.0);
        }
        hook.resume_stage1.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(s1_ok);
        REQUIRE(pb != nullptr);
        REQUIRE(pushed_b);
        REQUIRE(hook.guard.ok());
        REQUIRE(server.is_active(id));

        for (int i = 0; i < 512; ++i) {
            CHECK(step1[static_cast<std::size_t>(i)] == Frame{});
        }
        const auto step2 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step2.size() == 512);
        for (int i = 0; i < 194; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 194; i < 512; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(i - 194)]);
        }
        const auto step3 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step3.size() == 512);
        for (int i = 0; i < 512; ++i) {
            CHECK(step3[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(318 + i)]);
        }
    }

    SUBCASE("Server voice survives restart while paused before atomic retirement CAS") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(1024, Frame{0.75F, -0.75F});
        std::vector<Frame> take_b(1536);
        for (std::size_t i = 0; i < take_b.size(); ++i) {
            const float val = static_cast<float>(i + 1) / 2048.0F;
            take_b[i] = {val, -val};
        }
        REQUIRE(gen->push_buffer(take_a));
        const auto warm = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(warm.size() == 512);
        CHECK(warm.back().left == doctest::Approx(0.75F));
        server.playback(id)->stop();

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct ServerRetireHookGuard {
            ~ServerRetireHookGuard() noexcept {
                audio::detail::set_server_before_retire_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            ServerRetireHookGuard const hook_guard;
            audio::detail::set_server_before_retire_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        auto* pb = paused_ok ? server.playback(id) : nullptr;
        bool pushed_b = false;
        if (pb != nullptr) {
            gen->clear_buffer();
            pushed_b = gen->push_buffer(take_b);
            pb->start(0.0);
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(pb != nullptr);
        REQUIRE(pushed_b);
        REQUIRE(hook.guard.ok());
        REQUIRE(server.is_active(id));

        const auto step2 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step2.size() == 512);
        for (int i = 0; i < 194; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 194; i < 512; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(i - 194)]);
        }
        const auto step3 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step3.size() == 512);
        for (int i = 0; i < 512; ++i) {
            CHECK(step3[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(318 + i)]);
        }

        server.playback(id)->stop();
        static_cast<void>(mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep)));
        CHECK(server.playback_count() == 0);
    }

    SUBCASE("earlier admission window between entry epoch and mix preserves full B sequence") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(1024, Frame{0.75F, -0.75F});
        std::vector<Frame> take_b(1536);
        for (std::size_t i = 0; i < take_b.size(); ++i) {
            const float val = static_cast<float>(i + 1) / 2048.0F;
            take_b[i] = {val, -val};
        }
        REQUIRE(gen->push_buffer(take_a));
        const auto warm = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(warm.size() == 512);
        CHECK(warm.back().left == doctest::Approx(0.75F));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct BeforeMixHookGuard {
            ~BeforeMixHookGuard() noexcept {
                audio::detail::set_server_before_mix_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            BeforeMixHookGuard const hook_guard;
            audio::detail::set_server_before_mix_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        auto* pb = paused_ok ? server.playback(id) : nullptr;
        bool pushed_b = false;
        if (pb != nullptr) {
            pb->stop();
            gen->clear_buffer();
            pushed_b = gen->push_buffer(take_b);
            pb->start(0.0);
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(pb != nullptr);
        REQUIRE(pushed_b);
        REQUIRE(hook.guard.ok());
        REQUIRE(server.is_active(id));

        for (int i = 0; i < 194; ++i) {
            CHECK(step1[static_cast<std::size_t>(i)] == Frame{});
        }
        for (int i = 194; i < 512; ++i) {
            CHECK(step1[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(i - 194)]);
        }
        const auto step2 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step2.size() == 512);
        for (int i = 0; i < 512; ++i) {
            CHECK(step2[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(318 + i)]);
        }
        const auto step3 = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
        REQUIRE(step3.size() == 512);
        for (int i = 0; i < 512; ++i) {
            CHECK(step3[static_cast<std::size_t>(i)] == take_b[static_cast<std::size_t>(830 + i)]);
        }
    }

    SUBCASE("Server retirement winning CAS is terminal while standalone handle stays restartable") {
        audio::Server server(kRate);
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1),
                                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        auto* gen = server.playback(id)->generator();
        REQUIRE(gen != nullptr);
        const std::vector<Frame> take_a(512, Frame{0.75F, -0.75F});
        const std::vector<Frame> take_b(512, Frame{0.25F, -0.25F});
        REQUIRE(gen->push_buffer(take_a));
        server.playback(id)->stop();

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct AfterRetireHookGuard {
            ~AfterRetireHookGuard() noexcept {
                audio::detail::set_server_after_retire_hook_for_testing(nullptr, nullptr);
            }
        };

        struct ResumeGuard {
            std::atomic<bool>& flag;
            ~ResumeGuard() noexcept { flag.store(true, std::memory_order_release); }
        };
        struct JoinGuard {
            std::thread& t;
            ~JoinGuard() noexcept {
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::vector<Frame> step1(static_cast<std::size_t>(audio::Server::kMixStep));
        std::thread mixer([&] {
            AfterRetireHookGuard const hook_guard;
            audio::detail::set_server_after_retire_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            server.mix(step1);
        });
        JoinGuard const join_guard{mixer};
        ResumeGuard const resume_guard{hook.resume};

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.paused.load(std::memory_order_acquire);
        auto* pb = paused_ok ? server.playback(id) : nullptr;
        bool playing_after_resurrect = true;
        if (pb != nullptr) {
            gen->clear_buffer();
            static_cast<void>(gen->push_buffer(take_b));
            pb->start(0.0);
            playing_after_resurrect = pb->is_playing();
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(pb != nullptr);
        CHECK(!playing_after_resurrect);
        CHECK(!server.is_active(id));
        CHECK(server.playback_count() == 0);

        auto standalone = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* sgen = standalone->generator();
        REQUIRE(sgen != nullptr);
        standalone->start(0.0);
        standalone->stop();
        std::vector<Frame> out(128);
        REQUIRE(standalone->mix(out.data(), 1.0F, 128) == 128);
        REQUIRE(standalone->try_retire_on_short_mix());
        sgen->clear_buffer();
        REQUIRE(sgen->push_buffer(take_b));
        standalone->start(0.0);
        CHECK(standalone->is_playing());
        REQUIRE(standalone->mix(out.data(), 1.0F, 128) == 128);
    }

    SUBCASE(
        "stage-4 pause on first refill with indexed audio and no clear preserves all 128 markers") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        std::vector<Frame> seq(128);
        for (std::size_t i = 0; i < seq.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            seq[i] = {val, -val};
        }
        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct GenStageHookGuard {
            ~GenStageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> out1(128);
        std::thread mixer([&] {
            GenStageHookGuard const hook_guard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (stage == 4 && s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out1.data(), 1.0F, 128));
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        double pos_during_pause = -1.0;
        if (paused_ok) {
            pos_during_pause = playback->position();
            playback->stop();
            playback->start(0.0);
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        CHECK(pos_during_pause == 0.0);

        std::vector<Frame> out2(130, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 130) == 130);
        CHECK(out2[0] == Frame{});
        CHECK(out2[1] == Frame{});
        for (int i = 2; i < 130; ++i) {
            const float expected = static_cast<float>(i - 1);
            CHECK(out2[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
    }

    SUBCASE(
        "busy position writer during second refill restart without clear preserves second block") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        std::vector<Frame> seq(256);
        for (std::size_t i = 0; i < seq.size(); ++i) {
            const float val = static_cast<float>(i + 1);
            seq[i] = {val, -val};
        }
        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));
        std::vector<Frame> out1(128);
        REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
        REQUIRE(playback->position() > 0.0);

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct GenStageHookGuard {
            ~GenStageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> out2(128);
        std::thread mixer([&] {
            GenStageHookGuard const hook_guard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (stage == 5 && s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out2.data(), 1.0F, 128));
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        double busy_pos = -1.0;
        if (paused_ok) {
            busy_pos = playback->position();
            playback->stop();
            playback->start(0.0);
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        CHECK(busy_pos == 0.0);

        std::vector<Frame> out3(130, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out3.data(), 1.0F, 130) == 130);
        for (int i = 0; i < 130; ++i) {
            const float expected = static_cast<float>(127 + i);
            CHECK(out3[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
    }

    SUBCASE("stale mixer finishing after clear and start cannot clobber skips or position") {
        for (const int target_stage : {3, 4}) {
            audio::StreamFile settings;
            settings.mix_rate = static_cast<float>(kRate);
            settings.buffer_length = 0.25F;
            auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            playback->start(0.0);

            struct HookState {
                StressGuard guard;
                int target = 3;
                std::atomic<bool> armed{true};
                std::atomic<bool> paused{false};
                std::atomic<bool> resume{false};
            } hook;
            hook.target = target_stage;

            struct GenStageHookGuard {
                ~GenStageHookGuard() noexcept {
                    audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
                }
            };

            std::vector<Frame> out(256);
            std::thread mixer([&] {
                GenStageHookGuard const hook_guard;
                audio::detail::set_generator_stage_hook_for_testing(
                    [](void* ctx, int stage) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (stage == s->target &&
                            s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            });

            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            const bool paused_ok = hook.guard.ok();
            int skips_before_resume = -1;
            double pos_before_resume = -1.0;
            if (paused_ok) {
                playback->stop();
                gen->clear_buffer();
                playback->start(0.0);
                skips_before_resume = gen->skips();
                pos_before_resume = playback->position();
            }
            hook.resume.store(true, std::memory_order_release);
            mixer.join();

            REQUIRE(paused_ok);
            REQUIRE(hook.guard.ok());
            CHECK(skips_before_resume == 0);
            CHECK(pos_before_resume == 0.0);
            CHECK(gen->skips() == 0);
            CHECK(playback->position() == 0.0);
        }
    }

    SUBCASE("concurrent lifecycle stress confirms consumer observes A then only B") {
        audio::StreamFile settings;
        settings.mix_rate = static_cast<float>(kRate);
        settings.buffer_length = 0.25F;
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);

        StressGuard guard;
        std::atomic<bool> saw_a{false};
        std::atomic<bool> start_issued{false};
        std::atomic<bool> consumer_ack{false};
        std::atomic<bool> saw_b{false};
        std::atomic<bool> done{false};

        std::thread consumer([&] {
            std::vector<Frame> out(512);
            bool post_start_checked = false;
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                const bool issued_before_mix = start_issued.load(std::memory_order_acquire);
                const int mixed = playback->mix(out.data(), 1.0F, static_cast<int>(out.size()));
                if (issued_before_mix) {
                    if (mixed != 512) {
                        guard.fail();
                        return;
                    }
                    post_start_checked = true;
                    consumer_ack.store(true, std::memory_order_release);
                }
                for (int i = 0; i < mixed; ++i) {
                    const Frame f = out[static_cast<std::size_t>(i)];
                    if (!std::isfinite(f.left) || !std::isfinite(f.right) ||
                        std::abs(f.left + f.right) > 0.001F) {
                        guard.fail();
                        return;
                    }
                    if (!issued_before_mix && f.left > 0.2F && f.left < 0.35F) {
                        saw_a.store(true, std::memory_order_release);
                    }
                    if (post_start_checked) {
                        if (f.left > 0.1F && f.left < 0.4F) {
                            guard.fail();
                            return;
                        }
                        if (f.left > 0.5F) {
                            saw_b.store(true, std::memory_order_release);
                        }
                    }
                }
                std::this_thread::yield();
            }
        });

        const std::vector<Frame> take_a(256, Frame{0.25F, -0.25F});
        while (guard.keep_going() && !saw_a.load(std::memory_order_acquire)) {
            static_cast<void>(gen->push_buffer(take_a));
            std::this_thread::yield();
        }
        const bool saw_a_ok = guard.ok();
        bool pushed_initial_b = false;
        if (saw_a_ok) {
            playback->stop();
            gen->clear_buffer();
            const std::vector<Frame> take_b(1024, Frame{0.6F, -0.6F});
            pushed_initial_b = gen->push_buffer(take_b);
            playback->start(0.0);
            start_issued.store(true, std::memory_order_release);

            const std::vector<Frame> refill_b(512, Frame{0.6F, -0.6F});
            while (guard.keep_going() && (!consumer_ack.load(std::memory_order_acquire) ||
                                          !saw_b.load(std::memory_order_acquire))) {
                static_cast<void>(gen->push_buffer(refill_b));
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_release);
        consumer.join();

        REQUIRE(saw_a_ok);
        REQUIRE(pushed_initial_b);
        CHECK(guard.ok());
        CHECK(saw_a.load());
        CHECK(consumer_ack.load());
        CHECK(saw_b.load());
    }

    SUBCASE("PcmPlayback and SoundGraph preserve synchronous restart parity") {
        for (const int length : {128, 100}) {
            auto stream = make_same_sign_stream(length, 0.5F, false);
            auto playback = stream->instantiate(kRate, 1);
            playback->start(0.0);
            std::vector<Frame> out(128);
            static_cast<void>(playback->mix(out.data(), 1.0F, 128));
            static_cast<void>(playback->mix(out.data(), 1.0F, 128));
            playback->start(0.0);
            std::vector<Frame> fresh_out(64);
            auto fresh_pb = stream->instantiate(kRate, 1);
            fresh_pb->start(0.0);
            const int restarted_mixed = playback->mix(out.data(), 1.0F, 64);
            const int fresh_mixed = fresh_pb->mix(fresh_out.data(), 1.0F, 64);
            CAPTURE(length);
            CHECK(restarted_mixed == fresh_mixed);
            CHECK(restarted_mixed == 64);
            for (int i = 0; i < 64; ++i) {
                CHECK(out[static_cast<std::size_t>(i)] == fresh_out[static_cast<std::size_t>(i)]);
            }
        }

        auto stream_1 = make_same_sign_stream(1, 0.5F, false);
        auto pb_1 = stream_1->instantiate(kRate, 1);
        pb_1->start(0.0);
        std::vector<Frame> out_1(128);
        CHECK(pb_1->mix(out_1.data(), 1.0F, 128) == 3);
        CHECK(out_1[2].left == doctest::Approx(0.5F).epsilon(1e-4));

        auto stream_228 = make_same_sign_stream(228, 0.5F, false);
        auto pb_228 = stream_228->instantiate(kRate, 1);
        pb_228->start(0.0);
        std::vector<Frame> out_228(128);
        CHECK(pb_228->mix(out_228.data(), 1.0F, 128) == 128);
        pb_228->start(0.0);
        auto fresh_228 = stream_228->instantiate(kRate, 1);
        fresh_228->start(0.0);
        std::vector<Frame> fresh_out_228(128);
        CHECK(pb_228->mix(out_228.data(), 1.0F, 128) == 128);
        CHECK(fresh_228->mix(fresh_out_228.data(), 1.0F, 128) == 128);
        for (int i = 0; i < 128; ++i) {
            CHECK(out_228[static_cast<std::size_t>(i)] ==
                  fresh_out_228[static_cast<std::size_t>(i)]);
        }

        const auto graph_json = parse_json(R"({
            "length": 0,
            "nodes": {
                "wave": {"type": "wave", "stream": "tone.wav", "loop": false}
            },
            "output": "wave"
        })");
        REQUIRE(audio::validate_sound_graph(graph_json, "/graph").empty());
        auto graph = std::make_shared<audio::SoundGraph>(audio::parse_sound_graph(graph_json));
        auto gstream = audio::graph_stream(graph, {make_same_sign_stream(128, 0.5F, false)});
        auto gpb = gstream->instantiate(kRate, 1);
        gpb->start(0.0);
        std::vector<Frame> out(128);
        static_cast<void>(gpb->mix(out.data(), 1.0F, 128));
        static_cast<void>(gpb->mix(out.data(), 1.0F, 128));
        gpb->start(0.0);
        auto gfresh = gstream->instantiate(kRate, 1);
        gfresh->start(0.0);
        std::vector<Frame> gfresh_out(64);
        std::fill(out.begin(), out.end(), Frame{});
        static_cast<void>(gpb->mix(out.data(), 1.0F, 64));
        static_cast<void>(gfresh->mix(gfresh_out.data(), 1.0F, 64));
        bool any_nonzero = false;
        for (int i = 0; i < 64; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == gfresh_out[static_cast<std::size_t>(i)]);
            if (std::fabs(out[static_cast<std::size_t>(i)].left) > 1e-4F) {
                any_nonzero = true;
            }
        }
        CHECK(any_nonzero);
    }
}

TEST_CASE("LatestEventRing commits atomic snapshots under forced overlap and near wrap") {
    SUBCASE("busy unpublished slot defers drain without advancing watermark") {
        audio::LatestEventRing<64> ring;
        for (std::uint64_t i = 1; i <= 64; ++i) {
            ring.push(i, i * 10);
        }
        StressGuard guard;
        std::atomic<bool> in_busy{false};
        std::atomic<bool> finish_busy{false};
        std::thread writer([&] {
            ring.push_with_hook(65, 650, [&] {
                in_busy.store(true, std::memory_order_release);
                while (!finish_busy.load(std::memory_order_acquire) && guard.keep_going()) {
                    std::this_thread::yield();
                }
            });
        });

        while (!in_busy.load(std::memory_order_acquire) && guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool busy_ok = guard.ok();
        if (!busy_ok) {
            finish_busy.store(true, std::memory_order_release);
            writer.join();
            REQUIRE(busy_ok);
        }

        std::vector<std::pair<std::uint64_t, std::uint64_t>> got;
        const bool ok_while_busy = ring.try_drain(
            [&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); }, 2);
        const bool busy_got_empty = got.empty();

        finish_busy.store(true, std::memory_order_release);
        writer.join();
        REQUIRE(guard.ok());
        CHECK_FALSE(ok_while_busy);
        CHECK(busy_got_empty);

        REQUIRE(
            ring.try_drain([&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); }));
        REQUIRE(got.size() == 64);
        CHECK(got[0].first == 2);
        CHECK(got[63].first == 65);
    }

    SUBCASE("mid-read overwrite retries cleanly without silently skipping event 2") {
        audio::LatestEventRing<64> ring;
        for (std::uint64_t i = 1; i <= 64; ++i) {
            ring.push(i, i * 100);
        }
        bool injected = false;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> got;
        const bool drained = ring.try_drain_with_hook(
            [&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); },
            [&] {
                if (!injected) {
                    injected = true;
                    ring.push(65, 6500);
                    ring.push(66, 6600);
                }
            });
        REQUIRE(drained);
        REQUIRE(got.size() == 64);
        for (std::size_t i = 0; i < 64; ++i) {
            CHECK(got[i].first == i + 3);
            CHECK(got[i].second == (i + 3) * 100);
        }
    }

    SUBCASE("sequence wrap at UINT64_MAX and even version sentinel skip work cleanly") {
        constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
        audio::LatestEventRing<64> ring;
        audio::AudioRtTestAccess::seed_event_ring_seq(ring, kMax - 64);
        for (std::uint64_t i = 1; i <= 64; ++i) {
            ring.push(i, i + 1000);
        }
        std::vector<std::pair<std::uint64_t, std::uint64_t>> got;
        REQUIRE(
            ring.try_drain([&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); }));
        REQUIRE(got.size() == 64);
        for (std::size_t i = 0; i < 64; ++i) {
            CHECK(got[i].first == i + 1);
            CHECK(got[i].second == i + 1001);
        }

        audio::AudioRtTestAccess::seed_event_ring_seq(ring, kMax - 3);
        for (std::uint64_t i = 1; i <= 8; ++i) {
            ring.push(i * 10, i * 20);
        }
        got.clear();
        REQUIRE(
            ring.try_drain([&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); }));
        REQUIRE(got.size() == 8);
        for (std::size_t i = 0; i < 8; ++i) {
            CHECK(got[i].first == (i + 1) * 10);
            CHECK(got[i].second == (i + 1) * 20);
        }

        audio::LatestEventRing<64> version_ring;
        audio::AudioRtTestAccess::seed_event_ring_seq(version_ring, 0);
        audio::AudioRtTestAccess::seed_event_ring_slot_version(version_ring, 1, kMax - 1U);
        version_ring.push(777, 888);
        CHECK(audio::AudioRtTestAccess::event_ring_slot_version(version_ring, 1) == 2U);
        got.clear();
        REQUIRE(version_ring.try_drain(
            [&](std::uint64_t w0, std::uint64_t w1) { got.emplace_back(w0, w1); }));
        REQUIRE(got.size() == 1);
        CHECK(got[0].first == 777);
        CHECK(got[0].second == 888);
    }
}

TEST_CASE("PlaylistPlayback and InteractivePlayback retain all 64 clip changes and fields") {
    auto make_clip = [](int frames, float val) { return make_tone_stream(frames, val, false); };

    SUBCASE("PlaylistPlayback 65 and 129 changes verify all 64 retained entries") {
        for (const int target_changes : {65, 129}) {
            audio::StreamFile cfg;
            cfg.kind = audio::StreamFile::Kind::Playlist;
            cfg.loop = true;
            cfg.streams = {{"clip_zero_exceeding_small_string_storage_len"},
                           {"clip_one_exceeding_small_string_storage_len"}};
            auto playback =
                audio::playlist_stream({make_clip(256, 0.2F), make_clip(256, 0.4F)}, cfg)
                    ->instantiate(kRate, 7);
            playback->start(0.0);
            std::vector<Frame> out(256);
            for (int i = 1; i < target_changes; ++i) {
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            }
            std::vector<audio::ClipChange> changes;
            playback->take_clip_changes(changes);
            REQUIRE(changes.size() == 64);
            const int first_event_num = target_changes - 63;
            for (std::size_t i = 0; i < 64; ++i) {
                const int event_num = first_event_num + static_cast<int>(i);
                const std::string_view expected_clip =
                    (event_num % 2 == 1) ? cfg.streams[0].stream : cfg.streams[1].stream;
                const std::string_view expected_from =
                    (event_num % 2 == 1) ? cfg.streams[1].stream : cfg.streams[0].stream;
                CHECK(changes[i].clip == expected_clip);
                CHECK(changes[i].from == expected_from);
                CHECK(changes[i].automatic);
            }
            changes.clear();
            playback->take_clip_changes(changes);
            CHECK(changes.empty());
        }
    }

    SUBCASE("InteractivePlayback 65 and 129 changes verify all 64 entries and wait times") {
        for (const int target_changes : {65, 129}) {
            audio::StreamFile cfg;
            cfg.kind = audio::StreamFile::Kind::Interactive;
            cfg.initial_clip = 0;
            cfg.clips = {
                {.name = "interactive_clip_zero_exceeding_small_string_storage", .stream = "a"},
                {.name = "interactive_clip_one_exceeding_small_string_storage", .stream = "b"},
            };
            audio::StreamFile::Transition transition;
            transition.from_clip = -1;
            transition.to_clip = -1;
            transition.from_time = audio::TransitionFrom::Immediate;
            transition.fade_mode = audio::FadeMode::Disabled;
            cfg.transitions = {transition};
            auto playback =
                audio::interactive_stream(
                    {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
                    ->instantiate(kRate, 3);
            playback->start(0.0);
            std::vector<Frame> out(256);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            for (int i = 1; i < target_changes; ++i) {
                const std::string& next = cfg.clips[static_cast<std::size_t>(i % 2)].name;
                playback->set_parameter("switch_to_clip", json::Value(next));
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            }
            std::vector<audio::ClipChange> changes;
            playback->take_clip_changes(changes);
            REQUIRE(changes.size() == 64);
            const int first_event_idx = target_changes - 64;
            for (std::size_t i = 0; i < 64; ++i) {
                const int event_idx = first_event_idx + static_cast<int>(i);
                const std::string_view expected_clip =
                    cfg.clips[static_cast<std::size_t>(event_idx % 2)].name;
                const std::string_view expected_from =
                    cfg.clips[static_cast<std::size_t>((event_idx - 1) % 2)].name;
                CHECK(changes[i].clip == expected_clip);
                CHECK(changes[i].from == expected_from);
                CHECK(changes[i].transition == 0);
                CHECK_FALSE(changes[i].automatic);
                CHECK(changes[i].waited == doctest::Approx(0.0));
            }
            changes.clear();
            playback->take_clip_changes(changes);
            CHECK(changes.empty());
        }
    }

    SUBCASE("PlaylistPlayback concurrent mix and drain preserve valid entries") {
        audio::StreamFile cfg;
        cfg.kind = audio::StreamFile::Kind::Playlist;
        cfg.loop = true;
        cfg.streams = {{"concurrent_playlist_zero_exceeding_small_string_storage"},
                       {"concurrent_playlist_one_exceeding_small_string_storage"}};
        auto playback = audio::playlist_stream({make_clip(256, 0.2F), make_clip(256, 0.4F)}, cfg)
                            ->instantiate(kRate, 9);
        playback->start(0.0);
        std::vector<audio::ClipChange> initial_changes;
        playback->take_clip_changes(initial_changes);
        REQUIRE(initial_changes.size() == 1);
        CHECK(initial_changes[0].from.empty());

        StressGuard guard;
        std::atomic<bool> done{false};
        std::atomic<std::size_t> drained{0};
        std::atomic<bool> mid_run_drained{false};

        std::thread mixer([&] {
            std::vector<Frame> out(256);
            for (int i = 0; i < 200 && guard.keep_going(); ++i) {
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                if (i == 100) {
                    while (guard.keep_going() && !mid_run_drained.load(std::memory_order_acquire)) {
                        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                        std::this_thread::yield();
                    }
                }
                if (i % 8 == 0) {
                    std::this_thread::yield();
                }
            }
            done.store(true, std::memory_order_release);
        });

        std::thread consumer([&] {
            auto validate_batch = [&](const std::vector<audio::ClipChange>& batch) {
                for (const audio::ClipChange& c : batch) {
                    if (c.clip != cfg.streams[0].stream && c.clip != cfg.streams[1].stream) {
                        guard.fail();
                        return false;
                    }
                    if (c.from.empty() ||
                        (c.from != cfg.streams[0].stream && c.from != cfg.streams[1].stream)) {
                        guard.fail();
                        return false;
                    }
                }
                return true;
            };
            std::vector<audio::ClipChange> changes;
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                changes.clear();
                playback->take_clip_changes(changes);
                if (!validate_batch(changes)) {
                    return;
                }
                if (!changes.empty()) {
                    mid_run_drained.store(true, std::memory_order_release);
                }
                drained.fetch_add(changes.size(), std::memory_order_relaxed);
                std::this_thread::yield();
            }
            changes.clear();
            playback->take_clip_changes(changes);
            if (!validate_batch(changes)) {
                return;
            }
            drained.fetch_add(changes.size(), std::memory_order_relaxed);
        });

        mixer.join();
        consumer.join();
        CHECK(guard.ok());
        CHECK(mid_run_drained.load());
        CHECK(drained.load() >= 1);
    }

    SUBCASE("InteractivePlayback free-running concurrent switch, query, and drain") {
        audio::StreamFile cfg;
        cfg.kind = audio::StreamFile::Kind::Interactive;
        cfg.initial_clip = 0;
        cfg.clips = {
            {.name = "free_clip_zero_exceeding_small_string_storage_len", .stream = "a"},
            {.name = "free_clip_one_exceeding_small_string_storage_len", .stream = "b"},
        };
        audio::StreamFile::Transition transition;
        transition.from_clip = -1;
        transition.to_clip = -1;
        transition.from_time = audio::TransitionFrom::Immediate;
        transition.fade_mode = audio::FadeMode::Disabled;
        cfg.transitions = {transition};
        auto playback =
            audio::interactive_stream(
                {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
                ->instantiate(kRate, 11);
        playback->start(0.0);

        StressGuard guard;
        std::atomic<bool> done{false};
        std::atomic<std::size_t> drained{0};
        std::atomic<bool> mid_run_drained{false};
        std::atomic<bool> saw_noninitial_target{false};

        std::thread mixer([&] {
            std::vector<Frame> out(256);
            for (int i = 0; i < 400 && guard.keep_going(); ++i) {
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                if (i == 200) {
                    while (guard.keep_going() &&
                           (!mid_run_drained.load(std::memory_order_acquire) ||
                            !saw_noninitial_target.load(std::memory_order_acquire))) {
                        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                        std::this_thread::yield();
                    }
                }
                if (i % 10 == 0) {
                    std::this_thread::yield();
                }
            }
            done.store(true, std::memory_order_release);
        });

        std::thread controller([&] {
            std::vector<audio::ClipChange> changes;
            int step = 1;
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                const std::string& target = cfg.clips[static_cast<std::size_t>(step % 2)].name;
                playback->set_parameter("switch_to_clip", json::Value(target));
                const json::Value param = playback->parameter("switch_to_clip");
                if (!param.is_string() ||
                    (param.as_string() != cfg.clips[0].name &&
                     param.as_string() != cfg.clips[1].name && !param.as_string().empty())) {
                    guard.fail();
                    return;
                }
                const std::string_view cur = playback->clip();
                if (!cur.empty() && cur != cfg.clips[0].name && cur != cfg.clips[1].name) {
                    guard.fail();
                    return;
                }
                if (cur == cfg.clips[1].name) {
                    saw_noninitial_target.store(true, std::memory_order_release);
                }
                changes.clear();
                playback->take_clip_changes(changes);
                for (const audio::ClipChange& c : changes) {
                    if (c.clip != cfg.clips[0].name && c.clip != cfg.clips[1].name) {
                        guard.fail();
                        return;
                    }
                    if (c.clip == cfg.clips[1].name) {
                        saw_noninitial_target.store(true, std::memory_order_release);
                    }
                }
                if (!changes.empty()) {
                    mid_run_drained.store(true, std::memory_order_release);
                }
                drained.fetch_add(changes.size(), std::memory_order_relaxed);
                ++step;
                std::this_thread::yield();
            }
            changes.clear();
            playback->take_clip_changes(changes);
            for (const audio::ClipChange& c : changes) {
                if (c.clip != cfg.clips[0].name && c.clip != cfg.clips[1].name) {
                    guard.fail();
                    return;
                }
            }
            drained.fetch_add(changes.size(), std::memory_order_relaxed);
        });

        mixer.join();
        controller.join();
        CHECK(guard.ok());
        CHECK(mid_run_drained.load());
        CHECK(saw_noninitial_target.load());
        CHECK(drained.load() >= 1);
    }

    SUBCASE("InteractivePlayback concurrent drain preserves filler, auto-advance, and waits") {
        audio::StreamFile cfg;
        cfg.kind = audio::StreamFile::Kind::Interactive;
        cfg.initial_clip = 0;
        cfg.clips = {
            {.name = "conc_intro_exceeding_small_string_storage_len", .stream = "a"},
            {.name = "conc_filler_exceeding_small_string_storage_len", .stream = "f"},
            {.name = "conc_main_exceeding_small_string_storage_len", .stream = "m"},
            {.name = "conc_auto_exceeding_small_string_storage_len",
             .stream = "u",
             .auto_advance = audio::AutoAdvance::Enabled,
             .next_clip = 4},
            {.name = "conc_outro_exceeding_small_string_storage_len", .stream = "o"},
        };
        audio::StreamFile::Transition to_main;
        to_main.from_clip = 0;
        to_main.to_clip = 2;
        to_main.from_time = audio::TransitionFrom::End;
        to_main.fade_mode = audio::FadeMode::Disabled;
        to_main.filler_clip = 1;
        audio::StreamFile::Transition to_auto;
        to_auto.from_clip = 2;
        to_auto.to_clip = 3;
        to_auto.from_time = audio::TransitionFrom::Immediate;
        to_auto.fade_mode = audio::FadeMode::Disabled;
        cfg.transitions = {to_main, to_auto};

        auto playback = audio::interactive_stream(
                            {make_tone_stream(256, 0.1F, false), make_tone_stream(256, 0.2F, false),
                             make_tone_stream(512, 0.3F, false), make_tone_stream(256, 0.4F, false),
                             make_tone_stream(256, 0.5F, false)},
                            cfg)
                            ->instantiate(kRate, 17);
        playback->start(0.0);

        StressGuard guard;
        std::atomic<bool> done{false};
        std::atomic<bool> saw_filler{false};
        std::atomic<bool> saw_filler_or_main{false};
        std::atomic<bool> saw_auto{false};
        std::atomic<double> filler_wait{0.0};
        std::atomic<double> main_wait{0.0};

        std::thread mixer([&] {
            std::vector<Frame> out(64);
            static_cast<void>(playback->mix(out.data(), 1.0F, 64));
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));
            bool requested_auto = false;
            for (int i = 0; i < 60 && playback->is_playing() && guard.keep_going(); ++i) {
                if (!requested_auto && playback->clip() == cfg.clips[2].name) {
                    while (guard.keep_going() &&
                           !saw_filler_or_main.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                    if (!guard.keep_going()) {
                        break;
                    }
                    requested_auto = true;
                    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[3].name));
                }
                static_cast<void>(playback->mix(out.data(), 1.0F, 64));
                std::this_thread::yield();
            }
            done.store(true, std::memory_order_release);
        });

        std::thread consumer([&] {
            auto record = [&](const std::vector<audio::ClipChange>& batch) {
                for (const audio::ClipChange& c : batch) {
                    if (c.clip == cfg.clips[1].name) {
                        saw_filler.store(c.filler, std::memory_order_release);
                        filler_wait.store(c.waited, std::memory_order_release);
                        saw_filler_or_main.store(true, std::memory_order_release);
                    } else if (c.clip == cfg.clips[2].name) {
                        main_wait.store(c.waited, std::memory_order_release);
                        saw_filler_or_main.store(true, std::memory_order_release);
                    } else if (c.clip == cfg.clips[4].name) {
                        saw_auto.store(c.automatic, std::memory_order_release);
                    }
                }
            };
            std::vector<audio::ClipChange> changes;
            while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
                changes.clear();
                playback->take_clip_changes(changes);
                record(changes);
                std::this_thread::yield();
            }
            changes.clear();
            playback->take_clip_changes(changes);
            record(changes);
        });

        mixer.join();
        consumer.join();
        CHECK(guard.ok());
        CHECK(saw_filler_or_main.load());
        CHECK(saw_filler.load());
        CHECK(saw_auto.load());
        CHECK(filler_wait.load() > 0.0);
        CHECK(main_wait.load() > filler_wait.load());
    }

    SUBCASE("InteractivePlayback 64-entry event ring wraps with distinguishable nonzero waits") {
        audio::StreamFile cfg;
        cfg.kind = audio::StreamFile::Kind::Interactive;
        cfg.initial_clip = 0;
        cfg.clips = {
            {.name = "wrap_clip_zero_exceeding_small_string_storage_len", .stream = "a"},
            {.name = "wrap_clip_one_exceeding_small_string_storage_len", .stream = "b"},
        };
        audio::StreamFile::Transition to_other;
        to_other.from_clip = -1;
        to_other.to_clip = -1;
        to_other.from_time = audio::TransitionFrom::End;
        to_other.fade_mode = audio::FadeMode::Disabled;
        cfg.transitions = {to_other};

        auto playback =
            audio::interactive_stream(
                {make_tone_stream(512, 0.2F, true), make_tone_stream(512, 0.4F, true)}, cfg)
                ->instantiate(kRate, 23);
        playback->start(0.0);
        std::vector<Frame> out(512);
        constexpr int kTransitions = 70;
        std::vector<std::string> expected_clip;
        std::vector<std::string> expected_from;
        std::vector<double> expected_wait;
        int cur_pos = 0;
        for (int k = 1; k <= kTransitions; ++k) {
            const int cur = (k - 1) % 2;
            const int target = k % 2;
            const int ask_pos = 16 + ((k % 3) * 128);
            const int advance = std::max(0, ask_pos - cur_pos);
            if (advance > 0) {
                static_cast<void>(playback->mix(out.data(), 1.0F, advance));
                cur_pos += advance;
            }
            playback->set_parameter("switch_to_clip",
                                    json::Value(cfg.clips[static_cast<std::size_t>(target)].name));
            int waited_frames = 0;
            int post_frames = 0;
            for (int step = 0; step < 520; ++step) {
                static_cast<void>(playback->mix(out.data(), 1.0F, 1));
                ++waited_frames;
                if (playback->clip() == cfg.clips[static_cast<std::size_t>(target)].name) {
                    post_frames = 1;
                    break;
                }
            }
            REQUIRE(playback->clip() == cfg.clips[static_cast<std::size_t>(target)].name);
            cur_pos = post_frames;
            expected_clip.push_back(cfg.clips[static_cast<std::size_t>(target)].name);
            expected_from.push_back(cfg.clips[static_cast<std::size_t>(cur)].name);
            expected_wait.push_back(static_cast<double>(waited_frames) /
                                    static_cast<double>(kRate));
        }

        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        REQUIRE(changes.size() == 64);
        const std::size_t start_idx = static_cast<std::size_t>(kTransitions - 64);
        for (std::size_t i = 0; i < 64; ++i) {
            CHECK(changes[i].clip == expected_clip[start_idx + i]);
            CHECK(changes[i].from == expected_from[start_idx + i]);
            CHECK(changes[i].waited > 0.0);
            CHECK(std::abs(changes[i].waited - expected_wait[start_idx + i]) <= (2.0 / kRate));
        }
        CHECK(std::abs(changes[0].waited - changes[1].waited) > (100.0 / kRate));
        CHECK(std::abs(changes[1].waited - changes[2].waited) > (100.0 / kRate));
        CHECK(std::abs(changes[0].waited - changes[2].waited) > (100.0 / kRate));
    }

    SUBCASE("InteractivePlayback retains filler, auto-advance, and distinct nonzero waits") {
        audio::StreamFile cfg;
        cfg.kind = audio::StreamFile::Kind::Interactive;
        cfg.initial_clip = 0;
        cfg.clips = {
            {.name = "clip_intro_exceeding_small_string_storage", .stream = "a"},
            {.name = "clip_filler_exceeding_small_string_storage", .stream = "f"},
            {.name = "clip_main_exceeding_small_string_storage", .stream = "m"},
            {.name = "clip_auto_exceeding_small_string_storage",
             .stream = "u",
             .auto_advance = audio::AutoAdvance::Enabled,
             .next_clip = 4},
            {.name = "clip_outro_exceeding_small_string_storage", .stream = "o"},
        };
        audio::StreamFile::Transition to_main;
        to_main.from_clip = 0;
        to_main.to_clip = 2;
        to_main.from_time = audio::TransitionFrom::End;
        to_main.fade_mode = audio::FadeMode::Disabled;
        to_main.filler_clip = 1;
        audio::StreamFile::Transition to_auto;
        to_auto.from_clip = 2;
        to_auto.to_clip = 3;
        to_auto.from_time = audio::TransitionFrom::Immediate;
        to_auto.fade_mode = audio::FadeMode::Disabled;
        cfg.transitions = {to_main, to_auto};

        auto playback = audio::interactive_stream(
                            {make_tone_stream(256, 0.1F, false), make_tone_stream(256, 0.2F, false),
                             make_tone_stream(512, 0.3F, false), make_tone_stream(256, 0.4F, false),
                             make_tone_stream(256, 0.5F, false)},
                            cfg)
                            ->instantiate(kRate, 13);
        playback->start(0.0);
        std::vector<Frame> out(64);
        static_cast<void>(playback->mix(out.data(), 1.0F, 64));
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));

        bool requested_auto = false;
        for (int i = 0; i < 60 && playback->is_playing(); ++i) {
            if (!requested_auto && playback->clip() == cfg.clips[2].name) {
                requested_auto = true;
                playback->set_parameter("switch_to_clip", json::Value(cfg.clips[3].name));
            }
            static_cast<void>(playback->mix(out.data(), 1.0F, 64));
        }
        CHECK_FALSE(playback->is_playing());
        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        bool saw_filler = false;
        bool saw_auto = false;
        double filler_wait = 0.0;
        double main_wait = 0.0;
        for (const audio::ClipChange& c : changes) {
            if (c.clip == cfg.clips[1].name) {
                saw_filler = c.filler;
                filler_wait = c.waited;
            }
            if (c.clip == cfg.clips[2].name) {
                main_wait = c.waited;
            }
            if (c.clip == cfg.clips[4].name) {
                saw_auto = c.automatic;
            }
        }
        CHECK(saw_filler);
        CHECK(saw_auto);
        CHECK(filler_wait > 0.0);
        CHECK(main_wait > filler_wait);

        changes.clear();
        playback->take_clip_changes(changes);
        CHECK(changes.empty());
    }
}

TEST_CASE("InteractivePlayback preserves synchronous clear and stop/restart switch semantics") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "sync_clip_alpha_exceeding_small_string_storage", .stream = "a"},
        {.name = "sync_clip_beta_exceeding_small_string_storage", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    cfg.transitions = {transition};
    auto playback =
        audio::interactive_stream(
            {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
            ->instantiate(kRate, 5);
    playback->start(0.0);
    std::vector<Frame> out(256);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    REQUIRE(playback->clip() == cfg.clips[0].name);

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
    CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[1].name);
    playback->set_parameter("switch_to_clip", json::Value(""));
    CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[0].name);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[0].name);

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
    playback->stop();
    playback->start(0.0);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[1].name);

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
    CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[1].name);
    playback->stop();
    playback->start(0.0);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[0].name);

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    REQUIRE(playback->clip() == cfg.clips[1].name);
    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
    CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[0].name);
    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
    CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[1].name);
    playback->stop();
    playback->start(0.0);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[0].name);
}

TEST_CASE("InteractivePlayback never loses A -> B -> A return switch at exchange barrier") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "barrier_clip_alpha_exceeding_small_string_storage", .stream = "a"},
        {.name = "barrier_clip_beta_exceeding_small_string_storage", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    cfg.transitions = {transition};
    auto playback =
        audio::interactive_stream(
            {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
            ->instantiate(kRate, 3);
    playback->start(0.0);

    std::vector<Frame> out(256);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    REQUIRE(playback->clip() == cfg.clips[0].name);

    struct HookState {
        StressGuard guard;
        std::atomic<bool> paused{false};
        std::atomic<bool> resume{false};
        std::atomic<bool> armed{true};
    } hook_state;

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

    struct ExchangeHookGuard {
        ~ExchangeHookGuard() noexcept {
            audio::detail::set_interactive_exchange_hook_for_testing(nullptr, nullptr);
        }
    };

    std::thread mixer([&] {
        ExchangeHookGuard const hook_guard;
        audio::detail::set_interactive_exchange_hook_for_testing(
            [](void* ctx) {
                auto* s = static_cast<HookState*>(ctx);
                if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                    s->paused.store(true, std::memory_order_release);
                    while (!s->resume.load(std::memory_order_acquire) && s->guard.keep_going()) {
                        std::this_thread::yield();
                    }
                }
            },
            &hook_state);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    });

    while (!hook_state.paused.load(std::memory_order_acquire) && hook_state.guard.keep_going()) {
        std::this_thread::yield();
    }
    const bool paused_ok = hook_state.guard.ok();
    std::string param_during_pause;
    if (paused_ok) {
        param_during_pause = playback->parameter("switch_to_clip").as_string();
        playback->set_parameter("switch_to_clip", json::Value(""));
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
    }
    hook_state.resume.store(true, std::memory_order_release);
    mixer.join();

    REQUIRE(paused_ok);
    REQUIRE(hook_state.guard.ok());
    CHECK(param_during_pause == cfg.clips[1].name);

    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[0].name);
    std::vector<audio::ClipChange> changes;
    playback->take_clip_changes(changes);
    REQUIRE(changes.size() >= 3);
    CHECK(changes[changes.size() - 2].clip == cfg.clips[1].name);
    CHECK(changes.back().clip == cfg.clips[0].name);
}

TEST_CASE("InteractivePlayback repeated A request at exchange barrier never cancels A") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "repeat_clip_alpha_exceeding_small_string_storage", .stream = "a"},
        {.name = "repeat_clip_beta_exceeding_small_string_storage", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    cfg.transitions = {transition};
    auto playback =
        audio::interactive_stream(
            {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
            ->instantiate(kRate, 3);
    playback->start(0.0);

    std::vector<Frame> out(256);
    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    REQUIRE(playback->clip() == cfg.clips[0].name);

    struct HookState {
        StressGuard guard;
        std::atomic<bool> paused{false};
        std::atomic<bool> resume{false};
        std::atomic<bool> armed{true};
    } hook_state;

    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

    struct ExchangeHookGuard {
        ~ExchangeHookGuard() noexcept {
            audio::detail::set_interactive_exchange_hook_for_testing(nullptr, nullptr);
        }
    };

    std::thread mixer([&] {
        ExchangeHookGuard const hook_guard;
        audio::detail::set_interactive_exchange_hook_for_testing(
            [](void* ctx) {
                auto* s = static_cast<HookState*>(ctx);
                if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                    s->paused.store(true, std::memory_order_release);
                    while (!s->resume.load(std::memory_order_acquire) && s->guard.keep_going()) {
                        std::this_thread::yield();
                    }
                }
            },
            &hook_state);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    });

    while (!hook_state.paused.load(std::memory_order_acquire) && hook_state.guard.keep_going()) {
        std::this_thread::yield();
    }
    const bool paused_ok = hook_state.guard.ok();
    if (paused_ok) {
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
    }
    hook_state.resume.store(true, std::memory_order_release);
    mixer.join();

    REQUIRE(paused_ok);
    REQUIRE(hook_state.guard.ok());

    static_cast<void>(playback->mix(out.data(), 1.0F, 256));
    CHECK(playback->clip() == cfg.clips[0].name);
    std::vector<audio::ClipChange> changes;
    playback->take_clip_changes(changes);
    REQUIRE(changes.size() >= 3);
    CHECK(changes[changes.size() - 2].clip == cfg.clips[1].name);
    CHECK(changes.back().clip == cfg.clips[0].name);
}

TEST_CASE("InteractivePlayback request A survives B completion between controller loads") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "sched1_clip_alpha_exceeding_small_string_storage", .stream = "a"},
        {.name = "sched1_clip_beta_exceeding_small_string_storage", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    cfg.transitions = {transition};

    struct CtrlHookGuard {
        ~CtrlHookGuard() noexcept {
            audio::detail::set_interactive_ctrl_hook_for_testing(nullptr, nullptr);
        }
    };
    struct ExchangeHookGuard {
        ~ExchangeHookGuard() noexcept {
            audio::detail::set_interactive_exchange_hook_for_testing(nullptr, nullptr);
        }
    };

    SUBCASE("unclaimed B completes while controller is paused after reading mail and heading") {
        auto playback =
            audio::interactive_stream(
                {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
                ->instantiate(kRate, 3);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        const json::Value target_a(cfg.clips[0].name);
        std::thread ctrl([&] {
            CtrlHookGuard const hook_guard;
            audio::detail::set_interactive_ctrl_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            playback->set_parameter("switch_to_clip", target_a);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        if (paused_ok) {
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        }
        hook.resume.store(true, std::memory_order_release);
        ctrl.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        REQUIRE(playback->clip() == cfg.clips[1].name);

        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        CHECK(playback->clip() == cfg.clips[0].name);
    }

    SUBCASE("in-flight B completes while controller is paused after seeing in_flight") {
        auto playback =
            audio::interactive_stream(
                {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)}, cfg)
                ->instantiate(kRate, 3);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

        struct ExchangeState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } ex_hook;

        struct CtrlState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } ctrl_hook;

        std::thread mixer([&] {
            ExchangeHookGuard const hook_guard;
            audio::detail::set_interactive_exchange_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<ExchangeState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &ex_hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });

        while (!ex_hook.paused.load(std::memory_order_acquire) && ex_hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool ex_paused = ex_hook.guard.ok();

        const json::Value target_a(cfg.clips[0].name);
        std::thread ctrl;
        if (ex_paused) {
            ctrl = std::thread([&] {
                CtrlHookGuard const hook_guard;
                audio::detail::set_interactive_ctrl_hook_for_testing(
                    [](void* ctx) {
                        auto* s = static_cast<CtrlState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &ctrl_hook);
                playback->set_parameter("switch_to_clip", target_a);
            });
            while (!ctrl_hook.paused.load(std::memory_order_acquire) &&
                   ctrl_hook.guard.keep_going()) {
                std::this_thread::yield();
            }
        }
        const bool ctrl_paused = ex_paused && ctrl_hook.guard.ok();
        ex_hook.resume.store(true, std::memory_order_release);
        mixer.join();
        ctrl_hook.resume.store(true, std::memory_order_release);
        if (ctrl.joinable()) {
            ctrl.join();
        }

        REQUIRE(ex_paused);
        REQUIRE(ctrl_paused);
        REQUIRE(ex_hook.guard.ok());
        REQUIRE(ctrl_hook.guard.ok());
        REQUIRE(playback->clip() == cfg.clips[1].name);

        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        CHECK(playback->clip() == cfg.clips[0].name);
    }
}

TEST_CASE("Compressor supports standalone string contexts and Server rebind paths") {
    SUBCASE("standalone string-only MixContext retains full sidechain ducking") {
        const std::vector<Frame> below_threshold(audio::Server::kMixStep, Frame{0.05F, -0.05F});
        std::vector<Frame> out(audio::Server::kMixStep);

        LegacySidechainContext driven_context("Voice", 0.9F);
        audio::EffectSlot slot;
        slot.type = "compressor";
        slot.params = parse_json(R"({"threshold": -20, "ratio": 8, "sidechain": "Voice"})");
        auto driven = audio::make_effect(slot, driven_context, 0);
        REQUIRE(driven.ok());
        driven.value()->process(below_threshold.data(), out.data(), audio::Server::kMixStep);
        CHECK(std::abs(out.back().left) < 0.02F);

        LegacySidechainContext silent_context("Voice", 0.0F);
        auto silent = audio::make_effect(slot, silent_context, 0);
        REQUIRE(silent.ok());
        silent.value()->process(below_threshold.data(), out.data(), audio::Server::kMixStep);
        CHECK(std::abs(out.back().left) == doctest::Approx(0.05F).epsilon(0.001));

        LegacySidechainContext unbound_context("", 0.9F);
        audio::EffectSlot unbound_slot;
        unbound_slot.type = "compressor";
        unbound_slot.params = parse_json(R"({"threshold": -20, "ratio": 8})");
        auto unbound = audio::make_effect(unbound_slot, unbound_context, 0);
        REQUIRE(unbound.ok());
        unbound.value()->process(below_threshold.data(), out.data(), audio::Server::kMixStep);
        CHECK(std::abs(out.back().left) == doctest::Approx(0.05F).epsilon(0.001));
    }

    SUBCASE("Server sidechain performs zero lookups and survives reorder and speaker change") {
        audio::Server ducking(kRate, audio::SpeakerMode::Surround51);
        auto buses = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [
                {"name": "Master"},
                {"name": "Music", "effects": [{"type": "compressor", "threshold": -20, "sidechain": "Voice"}]},
                {"name": "Voice"}
            ]
        })"));
        REQUIRE(buses.ok());
        ducking.set_layout(buses.value());
        ducking.start(make_tone_stream(kRate, 0.25F, true)->instantiate(kRate, 0), "Music",
                      {Frame{1.0F, 1.0F}, Frame{}, Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        ducking.start(make_tone_stream(kRate, 0.5F, true)->instantiate(kRate, 0), "Voice",
                      {Frame{}, Frame{}, Frame{1.0F, 1.0F}}, 0.0, 1.0F);

        static_cast<void>(mix_all(ducking, static_cast<std::size_t>(audio::Server::kMixStep)));
        const std::uint64_t before_lookups = ducking.bus_name_lookups();
        static_cast<void>(mix_all(ducking, 4096));
        CHECK(ducking.bus_name_lookups() == before_lookups);

        int music = ducking.bus_index("Music");
        CHECK(ducking.bus_peak_db(music, 0).left ==
              doctest::Approx(audio::linear_to_db(0.25F)).epsilon(0.001));
        CHECK(ducking.bus_peak_db(music, 2).left < audio::linear_to_db(0.05F));

        auto reordered = audio::parse_bus_layout(parse_json(R"({
            "format": 1,
            "buses": [
                {"name": "Master"},
                {"name": "Voice"},
                {"name": "Music", "effects": [{"type": "compressor", "threshold": -20, "sidechain": "Voice"}]}
            ]
        })"));
        REQUIRE(reordered.ok());
        ducking.set_layout(reordered.value());
        static_cast<void>(mix_all(ducking, 4096));
        music = ducking.bus_index("Music");
        CHECK(ducking.bus_peak_db(music, 2).left < audio::linear_to_db(0.05F));

        ducking.set_speaker_mode(audio::SpeakerMode::Surround71);
        static_cast<void>(mix_all(ducking, 4096));
        CHECK(ducking.bus_peak_db(music, 2).left < audio::linear_to_db(0.05F));
    }
}

#ifdef SLASH_TEST_COUNT_ALLOCS
TEST_CASE("Allocation hooks intercept direct scalar, array, aligned, and aligned array calls") {
    std::size_t scalar_a = 0;
    std::size_t scalar_f = 0;
    {
        AllocScope scope;
        void* p = ::operator new(sizeof(int));
        touch_ptr(p);
        ::operator delete(p);
        scalar_a = scope.allocs();
        scalar_f = scope.frees();
    }
    CHECK(scalar_a >= 1);
    CHECK(scalar_f >= 1);

    std::size_t array_a = 0;
    std::size_t array_f = 0;
    {
        AllocScope scope;
        void* p = ::operator new[](16 * sizeof(int));
        touch_ptr(p);
        ::operator delete[](p);
        array_a = scope.allocs();
        array_f = scope.frees();
    }
    CHECK(array_a >= 1);
    CHECK(array_f >= 1);

    std::size_t align_a = 0;
    std::size_t align_f = 0;
    {
        AllocScope scope;
        void* p = ::operator new(128, std::align_val_t{64});
        touch_ptr(p);
        ::operator delete(p, std::align_val_t{64});
        align_a = scope.allocs();
        align_f = scope.frees();
    }
    CHECK(align_a >= 1);
    CHECK(align_f >= 1);

    std::size_t align_array_a = 0;
    std::size_t align_array_f = 0;
    {
        AllocScope scope;
        void* p = ::operator new[](256, std::align_val_t{64});
        touch_ptr(p);
        ::operator delete[](p, std::align_val_t{64});
        align_array_a = scope.allocs();
        align_array_f = scope.frees();
    }
    CHECK(align_array_a >= 1);
    CHECK(align_array_f >= 1);
}
#endif

TEST_CASE("Server::mix, InteractivePlayback, and GraphPlayback perform zero allocations") {
    const std::string sfx_bus = "sound_effects_bus_name_exceeding_small_string_storage";
    const std::string music_bus = "background_music_bus_name_exceeding_small_string_storage";

    audio::Server server(kRate);
    auto layout = audio::parse_bus_layout(parse_json(R"({
        "format": 1,
        "buses": [
            {
                "name": "Master",
                "effects": [
                    {"type": "reverb"},
                    {"type": "delay"},
                    {"type": "capture"},
                    {"type": "record"},
                    {"type": "spectrum_analyzer"}
                ]
            },
            {"name": "sound_effects_bus_name_exceeding_small_string_storage", "send": "Master"},
            {"name": "background_music_bus_name_exceeding_small_string_storage", "send": "Master"}
        ]
    })"));
    REQUIRE(layout.ok());
    server.set_layout(layout.value());

    audio::record_effect(server, 0, 3)->set_recording_active(true);

    const auto tone = make_tone_stream(8192, 0.2F, true);
    const auto voice =
        server.start(tone->instantiate(kRate, 1), sfx_bus, {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
    server.set_bus_volumes(voice,
                           {{sfx_bus, {Frame{0.5F, 0.5F}}}, {music_bus, {Frame{0.25F, 0.25F}}}});

    audio::StreamFile gen_cfg;
    gen_cfg.mix_rate = static_cast<float>(kRate);
    gen_cfg.buffer_length = 0.5F;
    const auto gen_id = server.start(audio::generator_stream(gen_cfg)->instantiate(kRate, 2),
                                     "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
    auto* gen = server.playback(gen_id)->generator();
    REQUIRE(gen != nullptr);
    const std::vector<Frame> gen_frames(4096, Frame{0.1F, -0.1F});
    CHECK(gen->push_buffer(gen_frames));

    audio::StreamFile playlist_cfg;
    playlist_cfg.kind = audio::StreamFile::Kind::Playlist;
    playlist_cfg.loop = true;
    playlist_cfg.streams = {{"playlist_clip_zero_exceeding_small_string_storage"},
                            {"playlist_clip_one_exceeding_small_string_storage"}};
    const auto playlist_id =
        server.start(audio::playlist_stream(
                         {make_tone_stream(1024, 0.1F, false), make_tone_stream(1024, 0.2F, false)},
                         playlist_cfg)
                         ->instantiate(kRate, 4),
                     music_bus, {Frame{0.15F, 0.15F}}, 0.0, 1.0F);

    audio::StreamFile interactive_cfg;
    interactive_cfg.kind = audio::StreamFile::Kind::Interactive;
    interactive_cfg.initial_clip = 0;
    interactive_cfg.clips = {
        {.name = "alloc_interactive_clip_zero_exceeding_small_string_storage", .stream = "a"},
        {.name = "alloc_interactive_clip_one_exceeding_small_string_storage", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Cross;
    transition.fade_beats = 0.05F;
    interactive_cfg.transitions = {transition};
    auto interactive = audio::interactive_stream(
                           {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.2F, true)},
                           interactive_cfg)
                           ->instantiate(kRate, 5);
    interactive->start(0.0);
    const json::Value switch_to_one(interactive_cfg.clips[1].name);

    const auto graph_json = parse_json(R"({
        "length": 0,
        "nodes": {
            "wave": {"type": "wave", "stream": "tone.wav", "loop": true}
        },
        "output": "wave"
    })");
    REQUIRE(audio::validate_sound_graph(graph_json, "/graph").empty());
    auto graph = std::make_shared<audio::SoundGraph>(audio::parse_sound_graph(graph_json));
    const auto graph_id = server.start(audio::graph_stream(graph, {tone})->instantiate(kRate, 3),
                                       music_bus, {Frame{0.2F, 0.2F}}, 0.0, 1.0F);

    std::vector<Frame> out(audio::Server::kMixStep);
    std::vector<Frame> interactive_out(256);

#ifdef SLASH_TEST_COUNT_ALLOCS
    std::size_t first_allocs = 0;
    std::size_t first_frees = 0;
    {
        AllocScope scope;
        server.mix(out);
        first_allocs = scope.allocs();
        first_frees = scope.frees();
    }
    CHECK(first_allocs == 0);
    CHECK(first_frees == 0);

    std::size_t steady_allocs = 0;
    std::size_t steady_frees = 0;
    {
        AllocScope scope;
        for (int i = 0; i < 6; ++i) {
            server.mix(out);
        }
        steady_allocs = scope.allocs();
        steady_frees = scope.frees();
    }
    CHECK(steady_allocs == 0);
    CHECK(steady_frees == 0);

    std::size_t inter_allocs = 0;
    std::size_t inter_frees = 0;
    {
        AllocScope scope;
        interactive->set_parameter("switch_to_clip", switch_to_one);
        for (int i = 0; i < 4; ++i) {
            static_cast<void>(interactive->mix(interactive_out.data(), 1.0F, 256));
        }
        inter_allocs = scope.allocs();
        inter_frees = scope.frees();
    }
    CHECK(inter_allocs == 0);
    CHECK(inter_frees == 0);
#else
    for (int i = 0; i < 7; ++i) {
        server.mix(out);
    }
    interactive->set_parameter("switch_to_clip", switch_to_one);
    for (int i = 0; i < 4; ++i) {
        static_cast<void>(interactive->mix(interactive_out.data(), 1.0F, 256));
    }
#endif

    CHECK(server.is_active(voice));
    CHECK(server.is_active(gen_id));
    CHECK(server.is_active(playlist_id));
    CHECK(server.is_active(graph_id));
    CHECK(interactive->clip() == interactive_cfg.clips[1].name);
    bool any_nonzero = false;
    for (const Frame& f : out) {
        if (std::abs(f.left) > 1e-4F || std::abs(f.right) > 1e-4F) {
            any_nonzero = true;
            break;
        }
    }
    CHECK(any_nonzero);

    audio::record_effect(server, 0, 3)->set_recording_active(false);
    CHECK(audio::record_effect(server, 0, 3)->frames().size() ==
          static_cast<std::size_t>(audio::Server::kMixStep) * 7);
}

TEST_CASE("Server short-result retirement after clear zeroes copied lookahead prefix") {
    audio::Server server(kRate);
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;
    const auto id = server.start(audio::generator_stream(settings)->instantiate(kRate, 1), "Master",
                                 {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
    auto* gen = server.playback(id)->generator();
    REQUIRE(gen != nullptr);
    const std::vector<Frame> take_a(1024, Frame{0.75F, -0.75F});
    REQUIRE(gen->push_buffer(take_a));
    const auto warm = mix_all(server, static_cast<std::size_t>(audio::Server::kMixStep));
    REQUIRE(warm.size() == 512);
    CHECK(warm.back().left == doctest::Approx(0.75F));

    struct HookState {
        StressGuard guard;
        std::atomic<bool> armed{true};
        std::atomic<bool> paused{false};
        std::atomic<bool> resume{false};
    } hook;

    struct BeforeMixHookGuard {
        ~BeforeMixHookGuard() noexcept {
            audio::detail::set_server_before_mix_hook_for_testing(nullptr, nullptr);
        }
    };

    struct ResumeGuard {
        std::atomic<bool>& flag;
        ~ResumeGuard() noexcept { flag.store(true, std::memory_order_release); }
    };
    struct JoinGuard {
        std::thread& t;
        ~JoinGuard() noexcept {
            if (t.joinable()) {
                t.join();
            }
        }
    };

    std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep));
    std::thread mixer([&] {
        BeforeMixHookGuard const hook_guard;
        audio::detail::set_server_before_mix_hook_for_testing(
            [](void* ctx) {
                auto* s = static_cast<HookState*>(ctx);
                if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                    s->paused.store(true, std::memory_order_release);
                    while (!s->resume.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                }
            },
            &hook);
        server.mix(step);
    });
    JoinGuard const join_guard{mixer};
    ResumeGuard const resume_guard{hook.resume};

    while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
        std::this_thread::yield();
    }
    const bool paused_ok = hook.paused.load(std::memory_order_acquire);
    if (paused_ok) {
        server.playback(id)->stop();
        gen->clear_buffer();
    }
    hook.resume.store(true, std::memory_order_release);
    mixer.join();

    REQUIRE(paused_ok);
    CHECK(server.playback_count() == 0);
    for (int i = 0; i < 64; ++i) {
        CHECK(step[static_cast<std::size_t>(i)] == Frame{});
    }
}

TEST_CASE("Server mix_realtime defers destruction of borrowed handle until pump_events") {
    std::atomic<bool> destroyed{false};
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;

    struct WitnessPlayback final : audio::Playback {
        WitnessPlayback(std::unique_ptr<audio::Playback> inner_in,
                        std::atomic<bool>& destroyed_flag)
            : inner(std::move(inner_in)), destroyed(destroyed_flag) {}
        ~WitnessPlayback() override { destroyed.store(true, std::memory_order_release); }
        WitnessPlayback(const WitnessPlayback&) = delete;
        WitnessPlayback& operator=(const WitnessPlayback&) = delete;
        WitnessPlayback(WitnessPlayback&&) = delete;
        WitnessPlayback& operator=(WitnessPlayback&&) = delete;

        void attach(audio::Server& srv) override { inner->attach(srv); }
        void start(double from_seconds) override { inner->start(from_seconds); }
        void stop() override { inner->stop(); }
        [[nodiscard]] bool is_playing() const override { return inner->is_playing(); }
        [[nodiscard]] double position() const override { return inner->position(); }
        int mix(Frame* buffer, float rate_scale, int frames) override {
            return inner->mix(buffer, rate_scale, frames);
        }
        [[nodiscard]] audio::GeneratorPlayback* generator() override { return inner->generator(); }
        [[nodiscard]] const audio::GeneratorPlayback* generator() const override {
            return inner->generator();
        }
        [[nodiscard]] std::uint64_t reset_epoch() const override { return inner->reset_epoch(); }
        [[nodiscard]] std::uint64_t produced_epoch() const override {
            return inner->produced_epoch();
        }
        [[nodiscard]] bool try_retire_on_short_mix() override {
            return inner->try_retire_on_short_mix();
        }

        std::unique_ptr<audio::Playback> inner;
        std::atomic<bool>& destroyed;
    };

    const auto id =
        server.start(std::make_unique<WitnessPlayback>(
                         audio::generator_stream(settings)->instantiate(kRate, 1), destroyed),
                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
    REQUIRE(id != 0);
    auto* pb = server.playback(id);
    REQUIRE(pb != nullptr);
    pb->stop();

    struct JoinGuard {
        std::thread& t;
        ~JoinGuard() noexcept {
            if (t.joinable()) {
                t.join();
            }
        }
    };

#ifdef SLASH_TEST_COUNT_ALLOCS
    std::atomic<std::size_t> rt_allocs{0};
    std::atomic<std::size_t> rt_frees{0};
#endif
    std::thread mixer([&] {
        std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep));
#ifdef SLASH_TEST_COUNT_ALLOCS
        AllocScope scope;
        server.mix_realtime(step);
        rt_allocs.store(scope.allocs(), std::memory_order_relaxed);
        rt_frees.store(scope.frees(), std::memory_order_relaxed);
#else
        server.mix_realtime(step);
#endif
    });
    {
        JoinGuard const join_guard{mixer};
        mixer.join();
    }

    CHECK(server.playback_count() == 0);
    CHECK(server.retired_voice_count() == 0);
    CHECK(!destroyed.load(std::memory_order_acquire));
    pb->start(0.0);
    CHECK(!destroyed.load(std::memory_order_acquire));
#ifdef SLASH_TEST_COUNT_ALLOCS
    CHECK(rt_allocs.load() == 0);
    CHECK(rt_frees.load() == 0);
#endif
    server.pump_events();
    CHECK(destroyed.load(std::memory_order_acquire));
    CHECK(server.retired_voice_count() == 1);
    REQUIRE(server.set_real_time(false));

    SUBCASE("synchronous speaker rebuild destroys old layout immediately") {
        std::atomic<int> destroyed_layouts{0};
        struct LayoutHookGuard {
            ~LayoutHookGuard() noexcept {
                audio::detail::set_server_layout_destroy_hook_for_testing(nullptr, nullptr);
            }
        } const hook_guard;
        audio::detail::set_server_layout_destroy_hook_for_testing(
            [](void* ctx) {
                static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed);
            },
            &destroyed_layouts);
        audio::Server sync_srv(kRate, audio::SpeakerMode::Stereo);
        REQUIRE(sync_srv.set_speaker_mode(audio::SpeakerMode::Surround51));
        CHECK(destroyed_layouts.load() >= 1);
    }
}

TEST_CASE("InteractivePlayback never exposes speculative hint as confirmed switch query") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "spec_clip_alpha_exceeding_small_string_storage", .stream = "a"},
        {.name = "spec_clip_beta_exceeding_small_string_storage", .stream = "b"},
        {.name = "spec_clip_gamma_exceeding_small_string_storage", .stream = "c"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = -1;
    transition.to_clip = -1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    cfg.transitions = {transition};

    struct BeforeExGuard {
        ~BeforeExGuard() noexcept {
            audio::detail::set_interactive_before_exchange_hook_for_testing(nullptr, nullptr);
        }
    };
    struct BeforePubGuard {
        ~BeforePubGuard() noexcept {
            audio::detail::set_interactive_before_publish_claim_hook_for_testing(nullptr, nullptr);
        }
    };
    struct ExGuard {
        ~ExGuard() noexcept {
            audio::detail::set_interactive_exchange_hook_for_testing(nullptr, nullptr);
        }
    };
    struct BetweenGuard {
        ~BetweenGuard() noexcept {
            audio::detail::set_interactive_between_loads_hook_for_testing(nullptr, nullptr);
        }
    };

    SUBCASE("cancelled request before exchange queries A and stays on A") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 7);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        std::thread mixer([&] {
            BeforeExGuard const hook_guard;
            audio::detail::set_interactive_before_exchange_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        std::string queried;
        if (paused_ok) {
            playback->set_parameter("switch_to_clip", json::Value(""));
            queried = playback->parameter("switch_to_clip").as_string();
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        CHECK(queried == cfg.clips[0].name);
        CHECK(playback->clip() == cfg.clips[0].name);
        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        REQUIRE(changes.size() == 1);
        CHECK(changes[0].clip == cfg.clips[0].name);
    }

    SUBCASE("replacement B->C before exchange never exposes speculative B") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 7);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed_ex{true};
            std::atomic<bool> paused_ex{false};
            std::atomic<bool> resume_ex{false};
            std::atomic<bool> armed_pub{true};
            std::atomic<bool> paused_pub{false};
            std::atomic<bool> resume_pub{false};
            std::atomic<bool> armed_after{true};
            std::atomic<bool> paused_after{false};
            std::atomic<bool> resume_after{false};
        } hook;

        std::thread mixer([&] {
            BeforeExGuard const g1;
            BeforePubGuard const g2;
            ExGuard const g3;
            audio::detail::set_interactive_before_exchange_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed_ex.exchange(false, std::memory_order_acq_rel)) {
                        s->paused_ex.store(true, std::memory_order_release);
                        while (!s->resume_ex.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            audio::detail::set_interactive_before_publish_claim_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed_pub.exchange(false, std::memory_order_acq_rel)) {
                        s->paused_pub.store(true, std::memory_order_release);
                        while (!s->resume_pub.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            audio::detail::set_interactive_exchange_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed_after.exchange(false, std::memory_order_acq_rel)) {
                        s->paused_after.store(true, std::memory_order_release);
                        while (!s->resume_after.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });

        while (!hook.paused_ex.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool ok_ex = hook.guard.ok();
        if (ok_ex) {
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));
        }
        hook.resume_ex.store(true, std::memory_order_release);

        while (ok_ex && !hook.paused_pub.load(std::memory_order_acquire) &&
               hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool ok_pub = ok_ex && hook.guard.ok();
        std::string before_pub_query;
        if (ok_pub) {
            before_pub_query = playback->parameter("switch_to_clip").as_string();
        }
        hook.resume_pub.store(true, std::memory_order_release);

        while (ok_pub && !hook.paused_after.load(std::memory_order_acquire) &&
               hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool ok_after = ok_pub && hook.guard.ok();
        std::string after_pub_query;
        if (ok_after) {
            after_pub_query = playback->parameter("switch_to_clip").as_string();
        }
        hook.resume_after.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(ok_ex);
        REQUIRE(ok_pub);
        REQUIRE(ok_after);
        REQUIRE(hook.guard.ok());
        CHECK(before_pub_query == cfg.clips[2].name);
        CHECK(after_pub_query == cfg.clips[2].name);
        CHECK(playback->clip() == cfg.clips[2].name);
        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        REQUIRE(changes.size() == 2);
        CHECK(changes[1].clip == cfg.clips[2].name);
    }

    SUBCASE("posting and cancelling successor B after claim C never hides C") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 7);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct ResumeGuard {
            std::atomic<bool>& flag;
            ~ResumeGuard() noexcept { flag.store(true, std::memory_order_release); }
        };
        struct JoinGuard {
            std::thread& t;
            ~JoinGuard() noexcept {
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::thread mixer([&] {
            BeforePubGuard const hook_guard;
            audio::detail::set_interactive_before_publish_claim_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });
        JoinGuard const join_guard{mixer};
        ResumeGuard const resume_guard{hook.resume};

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.paused.load(std::memory_order_acquire);
        std::string queried_after_cancel;
        if (paused_ok) {
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
            CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[1].name);
            playback->set_parameter("switch_to_clip", json::Value(""));
            queried_after_cancel = playback->parameter("switch_to_clip").as_string();
        }
        hook.resume.store(true, std::memory_order_release);
        mixer.join();

        REQUIRE(paused_ok);
        CHECK(queried_after_cancel == cfg.clips[2].name);
        CHECK(playback->clip() == cfg.clips[2].name);
        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        REQUIRE(changes.size() == 2);
        CHECK(changes[1].clip == cfg.clips[2].name);
    }

    SUBCASE("posting and cancelling B at post-queue hook never hides C or resurrects B") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 7);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));

        struct PostQueueGuard {
            ~PostQueueGuard() noexcept {
                audio::detail::set_interactive_post_queue_hook_for_testing(nullptr, nullptr);
            }
        };
        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct ResumeGuard {
            std::atomic<bool>& flag;
            ~ResumeGuard() noexcept { flag.store(true, std::memory_order_release); }
        };
        struct JoinGuard {
            std::thread& t;
            ~JoinGuard() noexcept {
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::thread mixer([&] {
            PostQueueGuard const hook_guard;
            audio::detail::set_interactive_post_queue_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });
        std::string after_post;
        std::string after_cancel;
        {
            JoinGuard const jguard{mixer};
            ResumeGuard const rguard{hook.resume};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
            after_post = playback->parameter("switch_to_clip").as_string();
            playback->set_parameter("switch_to_clip", json::Value(""));
            after_cancel = playback->parameter("switch_to_clip").as_string();
        }
        REQUIRE(hook.guard.ok());
        CHECK(after_post == cfg.clips[1].name);
        CHECK(after_cancel == cfg.clips[2].name);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        CHECK(playback->clip() == cfg.clips[2].name);
        CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[2].name);
        std::vector<audio::ClipChange> changes;
        playback->take_clip_changes(changes);
        REQUIRE(changes.size() == 2);
        CHECK(changes[0].clip == cfg.clips[0].name);
        CHECK(changes[1].clip == cfg.clips[2].name);
    }

    SUBCASE("return to A, clear, and replace C at pre-claim CAS barrier never queue stale B") {
        struct BeforeClaimGuard {
            ~BeforeClaimGuard() noexcept {
                audio::detail::set_interactive_before_claim_cas_hook_for_testing(nullptr, nullptr);
            }
        };
        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        for (int mode = 0; mode < 3; ++mode) {
            auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                       make_tone_stream(4096, 0.2F, true),
                                                       make_tone_stream(4096, 0.3F, true)},
                                                      cfg)
                                ->instantiate(kRate, 11);
            playback->start(0.0);
            std::vector<Frame> out(256);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            REQUIRE(playback->clip() == cfg.clips[0].name);
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

            HookState hook;
            std::thread mixer([&] {
                BeforeClaimGuard const hguard;
                audio::detail::set_interactive_before_claim_cas_hook_for_testing(
                    [](void* ctx) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            });
            std::string queried;
            {
                ResumeJoin const rj{hook.resume, mixer};
                while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                    std::this_thread::yield();
                }
                REQUIRE(hook.paused.load(std::memory_order_acquire));
                if (mode == 0) {
                    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
                } else if (mode == 1) {
                    playback->set_parameter("switch_to_clip", json::Value(""));
                } else {
                    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));
                }
                queried = playback->parameter("switch_to_clip").as_string();
            }
            REQUIRE(hook.guard.ok());
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            std::vector<audio::ClipChange> changes;
            playback->take_clip_changes(changes);
            if (mode == 0 || mode == 1) {
                CHECK(queried == cfg.clips[0].name);
                CHECK(playback->clip() == cfg.clips[0].name);
                CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[0].name);
                REQUIRE(changes.size() == 1);
                CHECK(changes[0].clip == cfg.clips[0].name);
            } else {
                CHECK(queried == cfg.clips[2].name);
                CHECK(playback->clip() == cfg.clips[2].name);
                CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[2].name);
                REQUIRE(changes.size() == 2);
                CHECK(changes[0].clip == cfg.clips[0].name);
                CHECK(changes[1].clip == cfg.clips[2].name);
            }
        }
    }

    SUBCASE("query revalidates claimed C when C finishes and pending B applies mid-query") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 13);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));

        struct PostQueueGuard {
            ~PostQueueGuard() noexcept {
                audio::detail::set_interactive_post_queue_hook_for_testing(nullptr, nullptr);
            }
        };
        struct QueryHookGuard {
            ~QueryHookGuard() noexcept {
                audio::detail::set_interactive_query_hook_for_testing(nullptr, nullptr);
            }
        };
        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        HookState mix_hook;
        std::thread mixer([&] {
            PostQueueGuard const hguard;
            audio::detail::set_interactive_post_queue_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &mix_hook);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        });

        HookState q_hook;
        std::string q_result;
        std::thread query_thread;
        {
            ResumeJoin const mix_rj{mix_hook.resume, mixer};
            while (!mix_hook.paused.load(std::memory_order_acquire) &&
                   mix_hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(mix_hook.paused.load(std::memory_order_acquire));
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

            query_thread = std::thread([&] {
                QueryHookGuard const qguard;
                audio::detail::set_interactive_query_hook_for_testing(
                    [](void* ctx) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &q_hook);
                q_result = playback->parameter("switch_to_clip").as_string();
            });
            ResumeJoin const q_rj{q_hook.resume, query_thread};
            while (!q_hook.paused.load(std::memory_order_acquire) && q_hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(q_hook.paused.load(std::memory_order_acquire));
            mix_hook.resume.store(true, std::memory_order_release);
            if (mixer.joinable()) {
                mixer.join();
            }
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            REQUIRE(playback->clip() == cfg.clips[1].name);
        }
        REQUIRE(mix_hook.guard.ok());
        REQUIRE(q_hook.guard.ok());
        CHECK(q_result == cfg.clips[1].name);
    }

    SUBCASE("direct between-loads hook protects return switch A while B completes") {
        auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                   make_tone_stream(4096, 0.2F, true),
                                                   make_tone_stream(4096, 0.3F, true)},
                                                  cfg)
                            ->instantiate(kRate, 7);
        playback->start(0.0);
        std::vector<Frame> out(256);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        REQUIRE(playback->clip() == cfg.clips[0].name);
        playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        const json::Value target_a(cfg.clips[0].name);
        std::thread ctrl([&] {
            BetweenGuard const hook_guard;
            audio::detail::set_interactive_between_loads_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            playback->set_parameter("switch_to_clip", target_a);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        if (paused_ok) {
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        }
        hook.resume.store(true, std::memory_order_release);
        ctrl.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        REQUIRE(playback->clip() == cfg.clips[1].name);
        static_cast<void>(playback->mix(out.data(), 1.0F, 256));
        CHECK(playback->clip() == cfg.clips[0].name);
    }

    SUBCASE("after winning claim CAS, B then A and B then clear preserve committed C") {
        struct AfterClaimGuard {
            ~AfterClaimGuard() noexcept {
                audio::detail::set_interactive_after_claim_cas_hook_for_testing(nullptr, nullptr);
            }
        };
        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        for (int mode = 0; mode < 2; ++mode) {
            auto playback = audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                                       make_tone_stream(4096, 0.2F, true),
                                                       make_tone_stream(4096, 0.3F, true)},
                                                      cfg)
                                ->instantiate(kRate, static_cast<std::uint32_t>(17 + mode));
            playback->start(0.0);
            std::vector<Frame> out(256);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            REQUIRE(playback->clip() == cfg.clips[0].name);
            playback->set_parameter("switch_to_clip", json::Value(cfg.clips[2].name));

            HookState hook;
            std::thread mixer([&] {
                AfterClaimGuard const hguard;
                audio::detail::set_interactive_after_claim_cas_hook_for_testing(
                    [](void* ctx) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            });

            std::string after_b;
            std::string after_final;
            {
                ResumeJoin const rj{hook.resume, mixer};
                while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                    std::this_thread::yield();
                }
                REQUIRE(hook.paused.load(std::memory_order_acquire));
                playback->set_parameter("switch_to_clip", json::Value(cfg.clips[1].name));
                after_b = playback->parameter("switch_to_clip").as_string();
                if (mode == 0) {
                    playback->set_parameter("switch_to_clip", json::Value(cfg.clips[0].name));
                } else {
                    playback->set_parameter("switch_to_clip", json::Value(""));
                }
                after_final = playback->parameter("switch_to_clip").as_string();
            }
            REQUIRE(hook.guard.ok());
            CHECK(after_b == cfg.clips[1].name);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            std::vector<audio::ClipChange> changes;
            playback->take_clip_changes(changes);
            if (mode == 0) {
                CHECK(after_final == cfg.clips[0].name);
                CHECK(playback->clip() == cfg.clips[0].name);
                CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[0].name);
                REQUIRE(changes.size() == 3);
                CHECK(changes[0].clip == cfg.clips[0].name);
                CHECK(changes[1].clip == cfg.clips[2].name);
                CHECK(changes[2].clip == cfg.clips[0].name);
            } else {
                CHECK(after_final == cfg.clips[2].name);
                CHECK(playback->clip() == cfg.clips[2].name);
                CHECK(playback->parameter("switch_to_clip").as_string() == cfg.clips[2].name);
                REQUIRE(changes.size() == 2);
                CHECK(changes[0].clip == cfg.clips[0].name);
                CHECK(changes[1].clip == cfg.clips[2].name);
            }
        }
    }

    SUBCASE("wait-free claim clear under empty-write storm never hides auto-advance or pending") {
        audio::StreamFile auto_cfg;
        auto_cfg.kind = audio::StreamFile::Kind::Interactive;
        auto_cfg.initial_clip = 0;
        auto_cfg.clips = {
            {.name = "A", .stream = ""},
            {.name = "B", .stream = ""},
            {.name = "C",
             .stream = "",
             .auto_advance = audio::AutoAdvance::Enabled,
             .next_clip = 1},
        };
        auto_cfg.transitions = {
            {.from_clip = -1,
             .to_clip = -1,
             .from_time = audio::TransitionFrom::Immediate,
             .to_time = audio::TransitionTo::Start,
             .fade_mode = audio::FadeMode::Disabled,
             .fade_beats = 0.0F},
        };

        struct PostQueueGuard {
            ~PostQueueGuard() noexcept {
                audio::detail::set_interactive_post_queue_hook_for_testing(nullptr, nullptr);
            }
        };
        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
            std::atomic<bool> mixer_done{false};
        };
        struct JoinGuard {
            std::atomic<bool>& flag;
            std::thread& t;
            ~JoinGuard() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        for (int with_successor = 0; with_successor < 2; ++with_successor) {
            auto playback =
                audio::interactive_stream({make_tone_stream(4096, 0.1F, true),
                                           make_tone_stream(4096, 0.2F, true),
                                           make_tone_stream(4096, 0.3F, true)},
                                          auto_cfg)
                    ->instantiate(kRate, static_cast<std::uint32_t>(31 + with_successor));
            playback->start(0.0);
            std::vector<Frame> out(256);
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            REQUIRE(playback->clip() == "A");
            playback->set_parameter("switch_to_clip", json::Value("C"));

            HookState hook;
            std::thread mixer([&] {
                PostQueueGuard const hguard;
                audio::detail::set_interactive_post_queue_hook_for_testing(
                    [](void* ctx) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                hook.mixer_done.store(true, std::memory_order_release);
            });

            std::string after_pull;
            {
                JoinGuard const rj{hook.resume, mixer};
                while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                    std::this_thread::yield();
                }
                REQUIRE(hook.paused.load(std::memory_order_acquire));
                if (with_successor == 0) {
                    std::atomic<bool> stop_storm{false};
                    std::thread storm([&] {
                        while (!stop_storm.load(std::memory_order_acquire) &&
                               hook.guard.keep_going()) {
                            playback->set_parameter("switch_to_clip", json::Value(""));
                        }
                    });
                    for (int i = 0; i < 16; ++i) {
                        playback->set_parameter("switch_to_clip", json::Value(""));
                    }
                    hook.resume.store(true, std::memory_order_release);
                    while (!hook.mixer_done.load(std::memory_order_acquire) &&
                           hook.guard.keep_going()) {
                        std::this_thread::yield();
                    }
                    stop_storm.store(true, std::memory_order_release);
                    storm.join();
                } else {
                    for (int i = 0; i < 16; ++i) {
                        playback->set_parameter("switch_to_clip", json::Value(""));
                    }
                    playback->set_parameter("switch_to_clip", json::Value("A"));
                    hook.resume.store(true, std::memory_order_release);
                    while (!hook.mixer_done.load(std::memory_order_acquire) &&
                           hook.guard.keep_going()) {
                        std::this_thread::yield();
                    }
                }
            }
            REQUIRE(hook.guard.ok());
            after_pull = playback->parameter("switch_to_clip").as_string();
            if (with_successor == 0) {
                CHECK(after_pull == "B");
            } else {
                CHECK(after_pull == "A");
                static_cast<void>(playback->mix(out.data(), 1.0F, 256));
                CHECK(playback->clip() == "A");
                CHECK(playback->parameter("switch_to_clip").as_string() == "A");
            }
        }
    }
}

TEST_CASE("GeneratorPlayback active-restart parity and admission-bound counter epochs") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;

    std::vector<Frame> seq(128);
    for (std::size_t i = 0; i < seq.size(); ++i) {
        const float val = static_cast<float>(i + 1);
        seq[i] = {val, -val};
    }

    SUBCASE("start, start, push 128 emits silence, 0 skips, first marker at 130") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));

        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
        CHECK(gen->skips() == 0);
        for (int i = 0; i < 128; ++i) {
            CHECK(out1[static_cast<std::size_t>(i)] == Frame{});
        }
        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(out2[0] == Frame{});
        CHECK(out2[1] == Frame{});
        for (int i = 2; i < 128; ++i) {
            const float expected = static_cast<float>(i - 1);
            CHECK(out2[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
    }

    SUBCASE("clear while stopped, start, push 128, start primes marker 1 at index 2 with 1 skip") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        gen->clear_buffer();
        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));
        playback->start(0.0);

        std::vector<Frame> out(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(gen->skips() == 1);
        CHECK(out[0] == Frame{});
        CHECK(out[1] == Frame{});
        for (int i = 2; i < 128; ++i) {
            const float expected = static_cast<float>(i - 1);
            CHECK(out[static_cast<std::size_t>(i)] == Frame{expected, -expected});
        }
    }

    SUBCASE("controller paused before start CAS leaves position and skips reset after mix") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        REQUIRE(gen->push_buffer(seq));

        struct HookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;

        struct StartHookGuard {
            ~StartHookGuard() noexcept {
                audio::detail::set_generator_start_hook_for_testing(nullptr, nullptr);
            }
        };

        std::thread ctrl([&] {
            StartHookGuard const hook_guard;
            audio::detail::set_generator_start_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<HookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            playback->start(0.0);
        });

        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        const bool paused_ok = hook.guard.ok();
        std::vector<Frame> out(128);
        if (paused_ok) {
            static_cast<void>(playback->mix(out.data(), 1.0F, 128));
        }
        hook.resume.store(true, std::memory_order_release);
        ctrl.join();

        REQUIRE(paused_ok);
        REQUIRE(hook.guard.ok());
        CHECK(playback->position() == 0.0);
        CHECK(gen->skips() == 0);
    }
}

TEST_CASE("Server real-time mode zero alloc/free and history drain") {
    audio::Server server(kRate);
    audio::BusLayout layout = audio::default_bus_layout();
    audio::BusSettings sfx;
    sfx.name = "SFX";
    sfx.send = "Master";
    sfx.effects.push_back({"capture", parse_json(R"({"buffer_length": 0.25})")});
    sfx.effects.push_back({"spectrum_analyzer", parse_json(R"({"fft_size": 256})")});
    layout.buses.push_back(sfx);
    layout.buses.front().effects.push_back({"record", parse_json(R"({"format": "16bit"})")});
    server.set_layout(layout);
    server.set_history_seconds(0.25);
    server.set_real_time(true);
    server.set_input_enabled(true);

    const auto tone = make_tone_stream(4096, 0.25F, true);
    const auto v1 =
        server.start(tone->instantiate(kRate, 1), "SFX", {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
    const auto mic = server.start(audio::microphone_stream()->instantiate(kRate, 2), "Master",
                                  {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
    server.stop(mic);
    audio::record_effect(server, 0, 0)->set_recording_active(true);

    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::size_t rt_allocs = 0;
    std::size_t rt_frees = 0;
    {
        AllocScope scope;
        for (int i = 0; i < 4; ++i) {
            server.mix_realtime(out);
        }
        rt_allocs = scope.allocs();
        rt_frees = scope.frees();
    }
    CHECK(rt_allocs == 0);
    CHECK(rt_frees == 0);
#else
    for (int i = 0; i < 4; ++i) {
        server.mix_realtime(out);
    }
#endif
    CHECK(server.is_active(v1));
    CHECK(!server.is_active(mic));
    CHECK(server.mixed_frames() == static_cast<std::uint64_t>(audio::Server::kMixStep) * 4);
    CHECK(server.bus_peak_db(0).left > -100.0F);

    std::vector<Frame> hist(static_cast<std::size_t>(audio::Server::kMixStep) *
                            static_cast<std::size_t>(audio::kMaxChannels));
    std::size_t drained = 0;
    for (;;) {
        const auto res = server.drain_bus_history_block(0, hist);
        if (res.frames == 0) {
            break;
        }
        drained += res.frames;
    }
    CHECK(drained == static_cast<std::size_t>(audio::Server::kMixStep) * 4);

    server.pump_events();
    CHECK(server.retired_voice_count() >= 1);
    CHECK(audio::record_effect(server, 0, 0)->frames().size() ==
          static_cast<std::size_t>(audio::Server::kMixStep) * 4);

    server.set_layout(audio::default_bus_layout());
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::size_t swap_allocs = 0;
    std::size_t swap_frees = 0;
    {
        AllocScope scope;
        server.mix_realtime(out);
        swap_allocs = scope.allocs();
        swap_frees = scope.frees();
    }
    CHECK(swap_allocs == 0);
    CHECK(swap_frees == 0);
#else
    server.mix_realtime(out);
#endif
    server.set_real_time(false);
}

TEST_CASE("Server real-time multi-threaded TSan stress test and clean shutdown ordering") {
    audio::Server server(kRate);
    audio::BusLayout layout_a = audio::default_bus_layout();
    audio::BusSettings sfx;
    sfx.name = "SFX";
    sfx.send = "Master";
    sfx.effects.push_back({"capture", parse_json(R"({"buffer_length": 0.25})")});
    sfx.effects.push_back({"spectrum_analyzer", parse_json(R"({"fft_size": 256})")});
    layout_a.buses.push_back(sfx);
    layout_a.buses.front().effects.push_back({"record", parse_json(R"({"format": "16bit"})")});
    audio::BusSettings music;
    music.name = "Music";
    music.send = "Master";
    music.effects.push_back(
        {"compressor", parse_json(R"({"threshold": -20, "ratio": 4, "sidechain": "SFX"})")});
    layout_a.buses.push_back(music);

    audio::BusLayout layout_b = layout_a;
    audio::BusSettings extra;
    extra.name = "Ambience";
    extra.send = "Master";
    layout_b.buses.push_back(extra);

    server.set_layout(layout_a);
    server.set_history_seconds(0.25);
    server.set_input_enabled(true);
    server.set_real_time(true);

    const auto tone = make_tone_stream(4096, 0.2F, true);
    audio::StreamFile gen_cfg;
    gen_cfg.mix_rate = static_cast<float>(kRate);
    gen_cfg.buffer_length = 0.25F;
    const auto gen_stream = audio::generator_stream(gen_cfg);
    const auto mic_stream = audio::microphone_stream();

    std::atomic<bool> stop{false};
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::atomic<std::size_t> rt_allocs{0};
    std::atomic<std::size_t> rt_frees{0};
#endif
    std::atomic<std::uint64_t> steps{0};
    std::atomic<std::uint64_t> total_chunk_frames{0};
    std::atomic<std::uint64_t> phase_gen{0};
    std::atomic<std::uint64_t> acked_gen{0};
    std::atomic<bool> saw_zero_pull{false};

    struct StopJoinGuard {
        std::atomic<bool>& stop_flag;
        std::thread& t;
        ~StopJoinGuard() noexcept {
            stop_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };

    std::thread audio_thread([&] {
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep) *
                               static_cast<std::size_t>(audio::kMaxChannels));
        while (!stop.load(std::memory_order_acquire)) {
            const std::uint64_t started_gen = phase_gen.load(std::memory_order_acquire);
#ifdef SLASH_TEST_COUNT_ALLOCS
            AllocScope scope;
            const auto res = server.mix_realtime_chunk(out, audio::Server::kMixStep);
            rt_allocs.fetch_add(scope.allocs(), std::memory_order_relaxed);
            rt_frees.fetch_add(scope.frees(), std::memory_order_relaxed);
#else
            const auto res = server.mix_realtime_chunk(out, audio::Server::kMixStep);
#endif
            if (res.frames > 0) {
                total_chunk_frames.fetch_add(res.frames, std::memory_order_relaxed);
                steps.fetch_add(1, std::memory_order_release);
                std::uint64_t cur_ack = acked_gen.load(std::memory_order_relaxed);
                while (started_gen > cur_ack && !acked_gen.compare_exchange_weak(
                                                    cur_ack, started_gen, std::memory_order_release,
                                                    std::memory_order_relaxed)) {
                }
            } else {
                saw_zero_pull.store(true, std::memory_order_relaxed);
            }
            std::this_thread::yield();
        }
    });
    StopJoinGuard const thread_guard{stop, audio_thread};

    StressGuard guard;
    std::vector<Frame> input_chunk(128, Frame{0.1F, -0.1F});
    std::vector<Frame> hist_chunk(static_cast<std::size_t>(audio::Server::kMixStep) *
                                  static_cast<std::size_t>(audio::kMaxChannels));
    std::size_t accepted_voices = 0;
    std::size_t accepted_layouts = 0;
    std::size_t accepted_speakers = 0;
    for (int i = 0; i < 60 && guard.keep_going(); ++i) {
        server.pump_events();
        const auto v = server.start(tone->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                                    "SFX", {Frame{0.3F, 0.3F}}, 0.0, 1.0F);
        const auto g =
            server.start(gen_stream->instantiate(kRate, static_cast<std::uint32_t>(i + 100)),
                         "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        const auto m =
            server.start(mic_stream->instantiate(kRate, static_cast<std::uint32_t>(i + 200)),
                         "Master", {Frame{0.1F, 0.1F}}, 0.0, 1.0F);
        REQUIRE(v != 0);
        REQUIRE(g != 0);
        REQUIRE(m != 0);
        accepted_voices += 3;
        if (auto* pb = server.playback(g); pb != nullptr) {
            if (auto* gen = pb->generator(); gen != nullptr) {
                static_cast<void>(gen->push_buffer(input_chunk));
            }
        }
        server.push_input(input_chunk);
        server.set_bus_volumes(v,
                               {{"SFX", {Frame{0.25F, 0.25F}}}, {"Music", {Frame{0.15F, 0.15F}}}});
        server.set_highshelf(v, 0.5F, 2000.0F);
        server.set_pitch_scale(v, 1.05F);
        static_cast<void>(server.set_bus_volume_db(0, -1.0F));
        static_cast<void>(server.set_bus_mute(1, (i % 5) == 0));
        static_cast<void>(server.set_bus_solo(1, (i % 7) == 0));
        static_cast<void>(server.set_bus_bypass_effects(1, (i % 11) == 0));
        if ((i % 10) == 0 && server.set_layout((i / 10) % 2 == 0 ? layout_b : layout_a)) {
            ++accepted_layouts;
        }
        if ((i % 15) == 0 &&
            server.set_speaker_mode((i / 15) % 2 == 0 ? audio::SpeakerMode::Surround51
                                                      : audio::SpeakerMode::Stereo)) {
            ++accepted_speakers;
        }
        if (auto* cap = audio::capture_effect(server, 1, 0); cap != nullptr) {
            static_cast<void>(cap->get_buffer(64));
        }
        if (auto* spec = audio::spectrum_analyzer(server, 1, 1); spec != nullptr) {
            static_cast<void>(spec->magnitude_for_frequency_range(100.0F, 1000.0F));
        }
        if (auto* rec = audio::record_effect(server, 0, 0); rec != nullptr) {
            rec->set_recording_active((i % 4) != 0);
        }
        static_cast<void>(server.bus_peak_db(0));
        static_cast<void>(server.mixed_frames());
        static_cast<void>(server.voice_state(v));
        static_cast<void>(server.position(v));
        static_cast<void>(server.drain_bus_history_block(0, hist_chunk));
        if ((i % 10) == 9) {
            const std::uint64_t target_gen = phase_gen.fetch_add(1, std::memory_order_release) + 1;
            while (acked_gen.load(std::memory_order_acquire) < target_gen && guard.keep_going()) {
                std::this_thread::yield();
            }
            CHECK(acked_gen.load(std::memory_order_acquire) >= target_gen);
        }
        CHECK(server.stop(v));
        CHECK(server.stop(g));
        CHECK(server.stop(m));
    }

    stop.store(true, std::memory_order_release);
    audio_thread.join();
    REQUIRE(guard.ok());
    CHECK(!saw_zero_pull.load());
    CHECK(server.mixed_frames() > 0);
    CHECK(total_chunk_frames.load() == server.mixed_frames());
    CHECK(acked_gen.load() >= 6);
    REQUIRE(server.set_real_time(false));
    server.pump_events();

    CHECK(steps.load() >= 6);
    CHECK(accepted_voices == 180);
    CHECK(accepted_layouts > 0);
    CHECK(accepted_speakers > 0);
    CHECK(server.retired_voice_count() == accepted_voices);
    CHECK(server.retired_layout_count() >= accepted_layouts);
    CHECK(server.in_flight_layout_count() == 0);
    CHECK(server.playback_count() == 0);
#ifdef SLASH_TEST_COUNT_ALLOCS
    CHECK(rt_allocs.load() == 0);
    CHECK(rt_frees.load() == 0);
#endif
}

TEST_CASE("Server destructor destroys each layout once and releases mic input while alive") {
    struct HookCounters {
        std::atomic<int> layouts_destroyed{0};
        std::atomic<int> input_releases{0};
    } counters;

    struct HookGuard {
        ~HookGuard() noexcept {
            audio::detail::set_server_layout_destroy_hook_for_testing(nullptr, nullptr);
            audio::detail::set_server_input_release_hook_for_testing(nullptr, nullptr);
        }
    } const guard;

    audio::detail::set_server_layout_destroy_hook_for_testing(
        [](void* ctx) {
            static_cast<HookCounters*>(ctx)->layouts_destroyed.fetch_add(1,
                                                                         std::memory_order_relaxed);
        },
        &counters);
    audio::detail::set_server_input_release_hook_for_testing(
        [](void* ctx) {
            static_cast<HookCounters*>(ctx)->input_releases.fetch_add(1, std::memory_order_relaxed);
        },
        &counters);

    {
        audio::Server server(kRate);
        server.set_input_enabled(true);
        REQUIRE(server.set_real_time(true));
        REQUIRE(server.set_layout(audio::default_bus_layout()));
        REQUIRE(server.set_layout(audio::default_bus_layout()));
        REQUIRE(server.set_speaker_mode(audio::SpeakerMode::Surround51));

        const auto mic_stream = audio::microphone_stream();
        const auto m_active = server.start(mic_stream->instantiate(kRate, 1), "Master",
                                           {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        REQUIRE(m_active != 0);
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep) * 3);
        server.mix_realtime(out);

        const auto m_retired = server.start(mic_stream->instantiate(kRate, 2), "Master",
                                            {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        REQUIRE(m_retired != 0);
        server.stop(m_retired);
        server.mix_realtime(out);

        const auto m_queued = server.start(mic_stream->instantiate(kRate, 3), "Master",
                                           {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        REQUIRE(m_queued != 0);
        REQUIRE(server.set_layout(audio::default_bus_layout()));
    }
    CHECK(counters.layouts_destroyed.load() == 5);
    CHECK(counters.input_releases.load() == 3);
}

TEST_CASE("GeneratorPlayback exact prime_frames boundary and pre-mix capacity") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.005F;

    SUBCASE("partial prime 1 A + 127 B consumes only A at active start") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        REQUIRE(gen->push_frame({0.75F, -0.75F}));
        playback->start(0.0);
        std::vector<Frame> b_frames(127, Frame{0.25F, -0.25F});
        REQUIRE(gen->push_buffer(b_frames));

        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
        CHECK(gen->skips() == 1);
        CHECK(out1[0] == Frame{});
        CHECK(out1[1] == Frame{});
        CHECK(out1[2] == Frame{0.75F, -0.75F});
        for (int i = 3; i < 128; ++i) {
            CHECK(out1[static_cast<std::size_t>(i)] == Frame{});
        }
        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(out2[0] == Frame{});
        CHECK(out2[1] == Frame{});
        CHECK(out2[2] == Frame{0.25F, -0.25F});
    }

    SUBCASE("full prime frees 128 writable slots immediately before mix") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 2);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap = gen->frames_available();
        REQUIRE(cap >= 128);
        std::vector<Frame> fill(static_cast<std::size_t>(cap), Frame{0.5F, -0.5F});
        REQUIRE(gen->push_buffer(fill));
        CHECK(gen->frames_available() == 0);
        playback->start(0.0);
        CHECK(gen->frames_available() == 128);
        std::vector<Frame> extra(128, Frame{0.1F, -0.1F});
        CHECK(gen->push_buffer(extra));
        std::vector<Frame> out(128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[2] == Frame{0.5F, -0.5F});
    }

    SUBCASE("repeated active starts consume A then B with 1 skip and free both chunks") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 3);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap0 = gen->frames_available();
        std::vector<Frame> a_frames(128, Frame{0.6F, -0.6F});
        std::vector<Frame> b_frames(128, Frame{0.2F, -0.2F});
        REQUIRE(gen->push_buffer(a_frames));
        playback->start(0.0);
        CHECK(gen->frames_available() == cap0);
        REQUIRE(gen->push_buffer(b_frames));
        playback->start(0.0);
        CHECK(gen->frames_available() == cap0);

        std::vector<Frame> out(128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[2] == Frame{0.2F, -0.2F});
        CHECK(gen->skips() == 1);
    }

    SUBCASE("active start after normal refill preserves staged block and capacity") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 4);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap = gen->frames_available();
        REQUIRE(cap >= 128);
        std::vector<Frame> fill(static_cast<std::size_t>(cap), Frame{0.4F, -0.4F});
        REQUIRE(gen->push_buffer(fill));
        CHECK(gen->frames_available() == 0);

        std::vector<Frame> out(128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(gen->frames_available() == 128);
        std::vector<Frame> refill(128, Frame{0.8F, -0.8F});
        REQUIRE(gen->push_buffer(refill));
        CHECK(gen->frames_available() == 0);

        playback->start(0.0);
        CHECK(gen->frames_available() == 0);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[2] == Frame{0.4F, -0.4F});
    }

    SUBCASE("no double-count between priming pop and staged flag") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 5);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap = gen->frames_available();
        std::vector<Frame> a_frames(128, Frame{0.3F, -0.3F});
        REQUIRE(gen->push_buffer(a_frames));
        playback->start(0.0);
        CHECK(gen->frames_available() == cap);

        std::vector<Frame> out(64);
        REQUIRE(playback->mix(out.data(), 1.0F, 64) == 64);
        CHECK(gen->frames_available() == cap);
        std::vector<Frame> b_frames(128, Frame{0.5F, -0.5F});
        REQUIRE(gen->push_buffer(b_frames));
        CHECK(gen->frames_available() == cap - 128);
    }

    SUBCASE("partial active starts keep exact last prime range including empty") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 6);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        REQUIRE(gen->push_frame({0.75F, -0.75F}));
        playback->start(0.0);
        REQUIRE(gen->push_frame({0.25F, -0.25F}));
        playback->start(0.0);

        std::vector<Frame> out(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[0] == Frame{});
        CHECK(out[1] == Frame{});
        CHECK(out[2] == Frame{0.25F, -0.25F});
        for (int i = 3; i < 128; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }

        auto playback_empty = audio::generator_stream(settings)->instantiate(kRate, 7);
        auto* gen_empty = playback_empty->generator();
        REQUIRE(gen_empty != nullptr);
        playback_empty->start(0.0);
        REQUIRE(gen_empty->push_frame({0.75F, -0.75F}));
        playback_empty->start(0.0);
        playback_empty->start(0.0);
        std::vector<Frame> out_empty(128, Frame{9.0F, -9.0F});
        REQUIRE(playback_empty->mix(out_empty.data(), 1.0F, 128) == 128);
        for (int i = 0; i < 128; ++i) {
            CHECK(out_empty[static_cast<std::size_t>(i)] == Frame{});
        }
    }

    SUBCASE("two consecutive active starts after normal refill prime B") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        auto playback = audio::generator_stream(wide_settings)->instantiate(kRate, 8);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        std::vector<Frame> a_frames(128, Frame{0.4F, -0.4F});
        std::vector<Frame> b_frames(128, Frame{0.9F, -0.9F});
        REQUIRE(gen->push_buffer(a_frames));
        REQUIRE(gen->push_buffer(b_frames));

        std::vector<Frame> out(128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        const int cap_after_refill = gen->frames_available();
        playback->start(0.0);
        CHECK(gen->frames_available() == cap_after_refill);
        playback->start(0.0);
        CHECK(gen->frames_available() == cap_after_refill + 128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[2] == Frame{0.9F, -0.9F});

        auto empty_pb = audio::generator_stream(wide_settings)->instantiate(kRate, 80);
        auto* empty_gen = empty_pb->generator();
        REQUIRE(empty_gen != nullptr);
        empty_pb->start(0.0);
        REQUIRE(empty_gen->push_buffer(a_frames));
        std::vector<Frame> empty_out(128, Frame{9.0F, -9.0F});
        REQUIRE(empty_pb->mix(empty_out.data(), 1.0F, 128) == 128);
        empty_pb->start(0.0);
        empty_pb->start(0.0);
        std::fill(empty_out.begin(), empty_out.end(), Frame{9.0F, -9.0F});
        REQUIRE(empty_pb->mix(empty_out.data(), 1.0F, 128) == 128);
        for (int i = 0; i < 128; ++i) {
            CHECK(empty_out[static_cast<std::size_t>(i)] == Frame{});
        }
    }

    SUBCASE("real pause barrier between refill pop and staged token store") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        auto playback = audio::generator_stream(wide_settings)->instantiate(kRate, 9);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        std::vector<Frame> a_frames(128, Frame{0.3F, -0.3F});
        std::vector<Frame> b_frames(128, Frame{0.8F, -0.8F});
        REQUIRE(gen->push_buffer(a_frames));
        REQUIRE(gen->push_buffer(b_frames));

        struct StageHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct StageHookGuard {
            ~StageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeGuard {
            std::atomic<bool>& flag;
            ~ResumeGuard() noexcept { flag.store(true, std::memory_order_release); }
        };
        struct JoinGuard {
            std::thread& t;
            ~JoinGuard() noexcept {
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::vector<Frame> out1(128);
        int mixed_ret = 0;
        std::thread mixer([&] {
            StageHookGuard const hguard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    if (stage != 6) {
                        return;
                    }
                    auto* s = static_cast<StageHookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            mixed_ret = playback->mix(out1.data(), 1.0F, 128);
        });
        int cap_after_active_start = 0;
        {
            JoinGuard const jguard{mixer};
            ResumeGuard const rguard{hook.resume};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            const int cap_before_start = gen->frames_available();
            playback->start(0.0);
            cap_after_active_start = gen->frames_available();
            CHECK(cap_after_active_start == cap_before_start + 128);
        }
        REQUIRE(mixed_ret == 128);
        REQUIRE(hook.guard.ok());
        std::vector<Frame> out2(128);
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(out2[2] == Frame{0.8F, -0.8F});
        CHECK(gen->frames_available() == cap_after_active_start);
    }

    SUBCASE("pre-pop barrier preserves staged A and never primes later B or silence") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        struct MixHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        };
        struct MixHookGuard {
            ~MixHookGuard() noexcept {
                audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        for (int push_b = 0; push_b < 2; ++push_b) {
            auto playback = audio::generator_stream(wide_settings)
                                ->instantiate(kRate, static_cast<std::uint32_t>(10 + push_b));
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            playback->start(0.0);
            const int full_cap = gen->frames_available();
            std::vector<Frame> a_frames(128, Frame{0.45F, -0.45F});
            REQUIRE(gen->push_buffer(a_frames));

            MixHookState hook;
            std::vector<Frame> out1(128);
            int mixed_ret = 0;
            std::thread mixer([&] {
                MixHookGuard const hguard;
                audio::detail::set_generator_mix_hook_for_testing(
                    [](void* ctx, std::size_t) {
                        auto* s = static_cast<MixHookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                mixed_ret = playback->mix(out1.data(), 1.0F, 128);
            });
            {
                ResumeJoin const rj{hook.resume, mixer};
                while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                    std::this_thread::yield();
                }
                REQUIRE(hook.paused.load(std::memory_order_acquire));
                playback->start(0.0);
            }
            REQUIRE(mixed_ret == 128);
            REQUIRE(hook.guard.ok());
            if (push_b != 0) {
                std::vector<Frame> b_frames(128, Frame{0.85F, -0.85F});
                REQUIRE(gen->push_buffer(b_frames));
            }
            std::vector<Frame> out2(128);
            REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
            CHECK(out2[2] == Frame{0.45F, -0.45F});
            if (push_b != 0) {
                CHECK(gen->skips() == 0);
                CHECK(gen->frames_available() == full_cap);
                std::vector<Frame> out3(128);
                REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
                CHECK(out3[2] == Frame{0.85F, -0.85F});
            } else {
                CHECK(gen->skips() == 1);
                CHECK(gen->frames_available() == full_cap);
            }
        }
    }

    SUBCASE("stop before deferred prime preserves consumption boundary until clear_buffer") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 12);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        std::vector<Frame> a_frames(128, Frame{0.65F, -0.65F});
        REQUIRE(gen->push_buffer(a_frames));
        playback->start(0.0);
        playback->stop();
        playback->start(0.0);

        std::vector<Frame> out(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[0] == Frame{});
        CHECK(out[1] == Frame{});
        CHECK(out[2] == Frame{0.65F, -0.65F});
        CHECK(gen->skips() == 1);

        playback->start(0.0);
        REQUIRE(gen->push_buffer(a_frames));
        playback->start(0.0);
        playback->stop();
        gen->clear_buffer();
        playback->start(0.0);
        std::fill(out.begin(), out.end(), Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        for (int i = 0; i < 128; ++i) {
            CHECK(out[static_cast<std::size_t>(i)] == Frame{});
        }
    }

    SUBCASE("six consecutive push 128 active starts without pull reclaim full capacity") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 13);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap0 = gen->frames_available();
        REQUIRE(cap0 == 255);
        for (int i = 1; i <= 6; ++i) {
            const float v = static_cast<float>(i) * 0.1F;
            std::vector<Frame> chunk(128, Frame{v, -v});
            REQUIRE(gen->push_buffer(chunk));
            playback->start(0.0);
            CHECK(gen->frames_available() == cap0);
        }
        std::vector<Frame> out(128);
        REQUIRE(playback->mix(out.data(), 1.0F, 128) == 128);
        CHECK(out[0] == Frame{});
        CHECK(out[1] == Frame{});
        CHECK(out[2].left == doctest::Approx(0.6F));
        CHECK(out[2].right == doctest::Approx(-0.6F));
        CHECK(gen->skips() == 1);
    }

    SUBCASE("mixer entry during compaction emits bounded silence without duplicating C") {
        auto playback = audio::generator_stream(settings)->instantiate(kRate, 14);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap0 = gen->frames_available();
        REQUIRE(cap0 == 255);
        std::vector<Frame> a_frames(128, Frame{0.1F, -0.1F});
        std::vector<Frame> b_frames(128, Frame{0.2F, -0.2F});
        std::vector<Frame> c_frames(128, Frame{0.3F, -0.3F});
        REQUIRE(gen->push_buffer(a_frames));
        playback->start(0.0);
        REQUIRE(gen->push_buffer(b_frames));
        playback->start(0.0);
        REQUIRE(gen->push_buffer(c_frames));

        struct StageHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct StageHookGuard {
            ~StageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::thread starter([&] {
            StageHookGuard const hguard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    if (stage != 7) {
                        return;
                    }
                    auto* s = static_cast<StageHookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            playback->start(0.0);
        });

        std::vector<Frame> during_compact(256, Frame{9.0F, -9.0F});
        int during_ret = 0;
        int skips_during = -1;
        double pos_during = -1.0;
        int avail_during = -1;
        {
            ResumeJoin const rj{hook.resume, starter};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            during_ret = playback->mix(during_compact.data(), 1.0F, 256);
            skips_during = gen->skips();
            pos_during = playback->position();
            avail_during = gen->frames_available();
        }
        REQUIRE(hook.guard.ok());
        CHECK(during_ret == 256);
        for (int i = 0; i < 256; ++i) {
            CHECK(during_compact[static_cast<std::size_t>(i)] == Frame{});
        }
        CHECK(skips_during == 0);
        CHECK(pos_during == doctest::Approx(0.0));
        CHECK(avail_during == cap0 - 128);

        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
        CHECK(out1[0] == Frame{});
        CHECK(out1[1] == Frame{});
        for (int i = 2; i < 128; ++i) {
            CHECK(out1[static_cast<std::size_t>(i)].left == doctest::Approx(0.3F));
            CHECK(out1[static_cast<std::size_t>(i)].right == doctest::Approx(-0.3F));
        }
        CHECK(gen->skips() == 1);
        CHECK(playback->position() > 0.0);
        CHECK(gen->frames_available() == cap0);

        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(out2[0].left == doctest::Approx(0.3F));
        CHECK(out2[0].right == doctest::Approx(-0.3F));
        CHECK(out2[1].left == doctest::Approx(0.3F));
        CHECK(out2[1].right == doctest::Approx(-0.3F));
        for (int i = 2; i < 128; ++i) {
            CHECK(out2[static_cast<std::size_t>(i)] == Frame{});
        }
    }

    SUBCASE("partial pre-pop reservation preserves 1 A and leaves 127 B for next refill") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        struct MixHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        };
        struct MixHookGuard {
            ~MixHookGuard() noexcept {
                audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        for (int push_before_resume = 0; push_before_resume < 2; ++push_before_resume) {
            auto playback =
                audio::generator_stream(wide_settings)
                    ->instantiate(kRate, static_cast<std::uint32_t>(15 + push_before_resume));
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            playback->start(0.0);
            REQUIRE(gen->push_frame({0.75F, -0.75F}));

            MixHookState hook;
            std::vector<Frame> out1(128);
            int mixed_ret = 0;
            std::thread mixer([&] {
                MixHookGuard const hguard;
                audio::detail::set_generator_mix_hook_for_testing(
                    [](void* ctx, std::size_t) {
                        auto* s = static_cast<MixHookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
                mixed_ret = playback->mix(out1.data(), 1.0F, 128);
            });
            std::vector<Frame> b_frames(127, Frame{0.25F, -0.25F});
            {
                ResumeJoin const rj{hook.resume, mixer};
                while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                    std::this_thread::yield();
                }
                REQUIRE(hook.paused.load(std::memory_order_acquire));
                playback->start(0.0);
                if (push_before_resume != 0) {
                    REQUIRE(gen->push_buffer(b_frames));
                }
            }
            REQUIRE(mixed_ret == 128);
            REQUIRE(hook.guard.ok());
            if (push_before_resume == 0) {
                REQUIRE(gen->push_buffer(b_frames));
            }
            std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
            REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
            CHECK(out2[0] == Frame{});
            CHECK(out2[1] == Frame{});
            CHECK(out2[2] == Frame{0.75F, -0.75F});
            for (int i = 3; i < 128; ++i) {
                CHECK(out2[static_cast<std::size_t>(i)] == Frame{});
            }
            std::vector<Frame> out3(128, Frame{9.0F, -9.0F});
            REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
            CHECK(out3[0] == Frame{});
            CHECK(out3[1] == Frame{});
            CHECK(out3[2] == Frame{0.25F, -0.25F});
        }
    }

    SUBCASE("serial [0,1) then [1,1) discards A once with and without later B") {
        std::vector<Frame> b_frames(128);
        for (std::size_t i = 0; i < b_frames.size(); ++i) {
            const float v = static_cast<float>(i + 1) * 0.005F;
            b_frames[i] = {v, -v};
        }

        for (int with_b = 0; with_b < 2; ++with_b) {
            auto playback = audio::generator_stream(settings)->instantiate(
                kRate, static_cast<std::uint32_t>(41 + with_b));
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            const int full_cap = gen->frames_available();
            playback->start(0.0);
            REQUIRE(gen->push_frame({0.75F, -0.75F}));
            playback->start(0.0);
            playback->start(0.0);
            if (with_b != 0) {
                REQUIRE(gen->push_buffer(b_frames));
            }

            std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
            REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
            for (int i = 0; i < 128; ++i) {
                CHECK(out1[static_cast<std::size_t>(i)] == Frame{});
            }
            CHECK(gen->frames_available() == full_cap);
            CHECK(gen->skips() == (with_b == 0 ? 1 : 0));

            std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
            REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
            if (with_b == 0) {
                for (int i = 0; i < 128; ++i) {
                    CHECK(out2[static_cast<std::size_t>(i)] == Frame{});
                }
            } else {
                CHECK(out2[0] == Frame{});
                CHECK(out2[1] == Frame{});
                for (int i = 0; i < 126; ++i) {
                    CHECK(out2[static_cast<std::size_t>(i + 2)] ==
                          b_frames[static_cast<std::size_t>(i)]);
                }
                std::vector<Frame> out3(128, Frame{9.0F, -9.0F});
                REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
                CHECK(out3[0] == b_frames[126]);
                CHECK(out3[1] == b_frames[127]);
                for (int i = 2; i < 128; ++i) {
                    CHECK(out3[static_cast<std::size_t>(i)] == Frame{});
                }
            }
        }
    }

    SUBCASE("paused empty refill with active [0,0) start preserves all 128 B frames") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        auto playback = audio::generator_stream(wide_settings)->instantiate(kRate, 43);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        const int full_cap = gen->frames_available();
        playback->start(0.0);

        std::vector<Frame> b_frames(128);
        for (std::size_t i = 0; i < b_frames.size(); ++i) {
            const float v = static_cast<float>(i + 1) * 0.005F;
            b_frames[i] = {v, -v};
        }

        struct MixHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct MixHookGuard {
            ~MixHookGuard() noexcept {
                audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        int mixed_ret = 0;
        std::thread mixer([&] {
            MixHookGuard const hguard;
            audio::detail::set_generator_mix_hook_for_testing(
                [](void* ctx, std::size_t) {
                    auto* s = static_cast<MixHookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            mixed_ret = playback->mix(out1.data(), 1.0F, 128);
        });
        {
            ResumeJoin const rj{hook.resume, mixer};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            playback->start(0.0);
            REQUIRE(gen->push_buffer(b_frames));
        }
        REQUIRE(mixed_ret == 128);
        REQUIRE(hook.guard.ok());
        CHECK(gen->skips() == 0);
        CHECK(gen->frames_available() == full_cap - 128);
        for (int i = 0; i < 128; ++i) {
            CHECK(out1[static_cast<std::size_t>(i)] == Frame{});
        }

        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(gen->skips() == 0);
        CHECK(gen->frames_available() == full_cap);
        for (int i = 0; i < 128; ++i) {
            CHECK(out2[static_cast<std::size_t>(i)] == Frame{});
        }

        std::vector<Frame> out3(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
        CHECK(out3[0] == Frame{});
        CHECK(out3[1] == Frame{});
        for (int i = 0; i < 126; ++i) {
            CHECK(out3[static_cast<std::size_t>(i + 2)] == b_frames[static_cast<std::size_t>(i)]);
        }
        std::vector<Frame> out4(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out4.data(), 1.0F, 128) == 128);
        CHECK(out4[0] == b_frames[126]);
        CHECK(out4[1] == b_frames[127]);
        for (int i = 2; i < 128; ++i) {
            CHECK(out4[static_cast<std::size_t>(i)] == Frame{});
        }
    }

    SUBCASE("paused after max_cursor limit computation preserves 1 A and all 127 B frames") {
        audio::StreamFile wide_settings = settings;
        wide_settings.buffer_length = 0.02F;
        auto playback = audio::generator_stream(wide_settings)->instantiate(kRate, 44);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        const int full_cap = gen->frames_available();
        playback->start(0.0);
        REQUIRE(gen->push_frame({0.75F, -0.75F}));

        std::vector<Frame> b_frames(127);
        for (std::size_t i = 0; i < b_frames.size(); ++i) {
            const float v = static_cast<float>(i + 1) * 0.005F;
            b_frames[i] = {v, -v};
        }

        struct StageHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } hook;
        struct StageHookGuard {
            ~StageHookGuard() noexcept {
                audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
            }
        };
        struct ResumeJoin {
            std::atomic<bool>& flag;
            std::thread& t;
            ~ResumeJoin() noexcept {
                flag.store(true, std::memory_order_release);
                if (t.joinable()) {
                    t.join();
                }
            }
        };

        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        int mixed_ret = 0;
        std::thread mixer([&] {
            StageHookGuard const hguard;
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* ctx, int stage) {
                    if (stage != 8) {
                        return;
                    }
                    auto* s = static_cast<StageHookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &hook);
            mixed_ret = playback->mix(out1.data(), 1.0F, 128);
        });
        {
            ResumeJoin const rj{hook.resume, mixer};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            playback->start(0.0);
            REQUIRE(gen->push_buffer(b_frames));
        }
        REQUIRE(mixed_ret == 128);
        REQUIRE(hook.guard.ok());
        CHECK(gen->frames_available() == full_cap - 127);

        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(gen->frames_available() == full_cap);
        CHECK(gen->skips() == 1);
        CHECK(out2[0] == Frame{});
        CHECK(out2[1] == Frame{});
        CHECK(out2[2] == Frame{0.75F, -0.75F});
        for (int i = 3; i < 128; ++i) {
            CHECK(out2[static_cast<std::size_t>(i)] == Frame{});
        }

        std::vector<Frame> out3(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
        CHECK(out3[0] == Frame{});
        CHECK(out3[1] == Frame{});
        for (int i = 0; i < 126; ++i) {
            CHECK(out3[static_cast<std::size_t>(i + 2)] == b_frames[static_cast<std::size_t>(i)]);
        }

        std::vector<Frame> out4(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out4.data(), 1.0F, 128) == 128);
        CHECK(out4[0] == b_frames[126]);
        for (int i = 1; i < 128; ++i) {
            CHECK(out4[static_cast<std::size_t>(i)] == Frame{});
        }
    }
}

TEST_CASE("OutputBinding coordinates world reset and mix-rate change with blocked consumer") {
    slash::world::ComponentRegistry components;
    slash::world::World world(components);
    slash::asset::Assets assets{slash::asset::FileSource{}};
    audio::Settings cfg;
    cfg.mix_rate = 44100;
    audio::install(world, assets, cfg);

    struct Consumer {
        std::atomic<bool> stop{false};
        std::atomic<int> attaches{0};
        std::atomic<int> detaches{0};
        std::atomic<int> last_rate{0};
        std::atomic<bool> pulled{false};
        audio::Server* attached_server = nullptr;
        std::uint64_t token = 0;
        std::thread thread;

        ~Consumer() noexcept { detach(); }

        void detach() {
            if (thread.joinable()) {
                stop.store(true, std::memory_order_release);
                thread.join();
                if (attached_server != nullptr && token != 0) {
                    CHECK(attached_server->unbind_consumer(token));
                }
                attached_server = nullptr;
                token = 0;
                detaches.fetch_add(1, std::memory_order_relaxed);
            }
        }
        void attach(audio::Server& srv) {
            const std::uint64_t tok = srv.bind_consumer();
            REQUIRE(tok != 0);
            attached_server = &srv;
            token = tok;
            attaches.fetch_add(1, std::memory_order_relaxed);
            last_rate.store(srv.mix_rate(), std::memory_order_relaxed);
            stop.store(false, std::memory_order_release);
            pulled.store(false, std::memory_order_release);
            thread = std::thread([this, &srv, tok] {
                std::vector<Frame> buf(static_cast<std::size_t>(audio::Server::kMixStep) *
                                       static_cast<std::size_t>(audio::kMaxChannels));
                while (!stop.load(std::memory_order_acquire)) {
                    static_cast<void>(srv.mix_realtime_chunk(tok, buf, audio::Server::kMixStep));
                    pulled.store(true, std::memory_order_release);
                    std::this_thread::yield();
                }
            });
        }
    } consumer;

    audio::set_output_binding(world,
                              {.before_replace = [&] { consumer.detach(); },
                               .after_replace = [&](audio::Server& srv) { consumer.attach(srv); }});
    consumer.attach(*audio::server(world));
    StressGuard guard;
    while (!consumer.pulled.load(std::memory_order_acquire) && guard.keep_going()) {
        std::this_thread::yield();
    }
    REQUIRE(guard.ok());
    CHECK(audio::server(world)->consumer_bound());
    CHECK(audio::server(world)->bind_consumer() == 0);
    CHECK(!audio::server(world)->unbind_consumer(consumer.token + 1));

    std::vector<Frame> intruder(static_cast<std::size_t>(audio::Server::kMixStep) *
                                    static_cast<std::size_t>(audio::kMaxChannels),
                                Frame{1.0F, 1.0F});
    CHECK(audio::server(world)->mix_realtime_chunk(intruder, 64).frames == 0);
    audio::server(world)->mix_realtime(intruder);
    CHECK(intruder[0] == Frame{});

    world.reset_state();
    while (!consumer.pulled.load(std::memory_order_acquire) && guard.keep_going()) {
        std::this_thread::yield();
    }
    REQUIRE(guard.ok());
    CHECK(consumer.attaches.load() == 2);
    CHECK(consumer.detaches.load() == 1);
    CHECK(consumer.last_rate.load() == 44100);

    cfg.mix_rate = 48000;
    audio::set_settings(world, cfg);
    while (!consumer.pulled.load(std::memory_order_acquire) && guard.keep_going()) {
        std::this_thread::yield();
    }
    REQUIRE(guard.ok());
    CHECK(consumer.attaches.load() == 3);
    CHECK(consumer.detaches.load() == 2);
    CHECK(consumer.last_rate.load() == 48000);
    CHECK(audio::server(world)->mix_rate() == 48000);

    cfg.output_latency = 40.0F;
    audio::set_settings(world, cfg);
    while (!consumer.pulled.load(std::memory_order_acquire) && guard.keep_going()) {
        std::this_thread::yield();
    }
    REQUIRE(guard.ok());
    CHECK(consumer.attaches.load() == 4);
    CHECK(consumer.detaches.load() == 3);

    audio::set_output_binding(world, {});
    consumer.detach();
    CHECK(!audio::server(world)->consumer_bound());
}

TEST_CASE("Polyphonic parent stop/start while child mix is blocked and nested playlist queries") {
    struct BlockingStream final : audio::Stream {
        struct BlockPlayback final : audio::Playback {
            BlockPlayback(std::atomic<bool>& entered_in, std::atomic<bool>& release_in,
                          std::atomic<int>& destroyed_in, std::atomic<bool>& bad_thread_in,
                          std::thread::id main_id_in)
                : entered(entered_in), release(release_in), destroyed(destroyed_in),
                  bad_thread(bad_thread_in), main_id(main_id_in) {}
            ~BlockPlayback() override {
                destroyed.fetch_add(1, std::memory_order_relaxed);
                if (std::this_thread::get_id() != main_id) {
                    bad_thread.store(true, std::memory_order_release);
                }
            }
            void start(double) override { playing = true; }
            void stop() override { playing = false; }
            [[nodiscard]] bool is_playing() const override { return playing; }
            [[nodiscard]] double position() const override { return 0.0; }
            int mix(Frame* buffer, float, int frames) override {
                if (first.exchange(false, std::memory_order_acq_rel)) {
                    entered.store(true, std::memory_order_release);
                    while (!release.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                }
                std::fill_n(buffer, frames, Frame{0.2F, 0.2F});
                return frames;
            }
            std::atomic<bool>& entered;
            std::atomic<bool>& release;
            std::atomic<int>& destroyed;
            std::atomic<bool>& bad_thread;
            std::thread::id main_id;
            std::atomic<bool> first{true};
            bool playing = false;
        };

        BlockingStream(std::atomic<bool>& entered_in, std::atomic<bool>& release_in,
                       std::atomic<int>& destroyed_in, std::atomic<bool>& bad_thread_in,
                       std::thread::id main_id_in)
            : entered(entered_in), release(release_in), destroyed(destroyed_in),
              bad_thread(bad_thread_in), main_id(main_id_in) {}
        [[nodiscard]] std::unique_ptr<audio::Playback> instantiate(int,
                                                                   std::uint32_t) const override {
            return std::make_unique<BlockPlayback>(entered, release, destroyed, bad_thread,
                                                   main_id);
        }
        [[nodiscard]] double length() const override { return 1.0; }
        std::atomic<bool>& entered;
        std::atomic<bool>& release;
        std::atomic<int>& destroyed;
        std::atomic<bool>& bad_thread;
        std::thread::id main_id;
    };

    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    std::atomic<int> destroyed{0};
    std::atomic<bool> bad_thread{false};
    const std::thread::id main_id = std::this_thread::get_id();

    audio::StreamFile poly_cfg;
    poly_cfg.kind = audio::StreamFile::Kind::Polyphonic;
    poly_cfg.polyphony = 1;
    auto poly = audio::polyphonic_stream(poly_cfg)->instantiate(kRate, 1);
    auto* pp = poly->polyphonic();
    REQUIRE(pp != nullptr);
    poly->start(0.0);

    const auto blocker =
        std::make_shared<BlockingStream>(entered, release, destroyed, bad_thread, main_id);
    const auto stale_id = pp->play_stream(blocker, 0.0, 0.0F, 1.0F);
    REQUIRE(stale_id != audio::PolyphonicPlayback::kInvalidId);

    struct ResumeJoin {
        std::atomic<bool>& release_flag;
        std::thread& t;
        ~ResumeJoin() noexcept {
            release_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };

    std::thread mixer([&] {
        std::vector<Frame> buf(256);
        static_cast<void>(poly->mix(buf.data(), 1.0F, 256));
    });
    {
        ResumeJoin const guard{release, mixer};
        StressGuard timeout;
        while (!entered.load(std::memory_order_acquire) && timeout.keep_going()) {
            std::this_thread::yield();
        }
        REQUIRE(entered.load(std::memory_order_acquire));

        poly->stop();
        poly->start(0.0);
        CHECK(!pp->is_stream_playing(stale_id));
        CHECK(pp->streams_playing() == 0);
        pp->set_stream_volume(stale_id, -12.0F);
        pp->set_stream_pitch_scale(stale_id, 2.0F);
        pp->stop_stream(stale_id);
        CHECK(pp->play_stream(make_tone_stream(128, 0.1F, false), 0.0, 0.0F, 1.0F) ==
              audio::PolyphonicPlayback::kInvalidId);
        CHECK(destroyed.load() == 0);
    }

    std::vector<Frame> buf(256);
    static_cast<void>(poly->mix(buf.data(), 1.0F, 256));
    const auto fresh_id = pp->play_stream(make_tone_stream(128, 0.1F, false), 0.0, 0.0F, 1.0F);
    CHECK(fresh_id != audio::PolyphonicPlayback::kInvalidId);
    CHECK(destroyed.load() == 1);
    CHECK(!bad_thread.load());

    audio::StreamFile pl_cfg;
    pl_cfg.kind = audio::StreamFile::Kind::Playlist;
    pl_cfg.loop = true;
    pl_cfg.shuffle = true;
    const auto pl = audio::playlist_stream({make_tone_stream(128, 0.2F, false),
                                            make_tone_stream(128, 0.3F, false),
                                            make_tone_stream(128, 0.4F, false)},
                                           pl_cfg);
    auto sync_pl = audio::synchronized_stream({pl}, {})->instantiate(kRate, 2);
    sync_pl->start(0.0);
    std::atomic<bool> stop_pl{false};
    std::atomic<int> pl_mixed_blocks{0};
    struct StopJoinGuard {
        std::atomic<bool>& stop_flag;
        std::thread& t;
        ~StopJoinGuard() noexcept {
            stop_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };
    StressGuard pl_guard;
    {
        std::thread pl_mixer([&] {
            std::vector<Frame> pbuf(256);
            while (!stop_pl.load(std::memory_order_acquire)) {
                static_cast<void>(sync_pl->mix(pbuf.data(), 1.0F, 256));
                pl_mixed_blocks.fetch_add(1, std::memory_order_release);
                std::this_thread::yield();
            }
        });
        StopJoinGuard const pl_sj{stop_pl, pl_mixer};
        while (pl_mixed_blocks.load(std::memory_order_acquire) < 1 && pl_guard.keep_going()) {
            std::this_thread::yield();
        }
        for (int i = 0; i < 120; ++i) {
            static_cast<void>(sync_pl->position());
            static_cast<void>(sync_pl->loop_count());
            static_cast<void>(sync_pl->is_playing());
            static_cast<void>(sync_pl->is_ready());
            static_cast<void>(sync_pl->is_failed());
            static_cast<void>(pl->length());
            std::this_thread::yield();
        }
        while (pl_mixed_blocks.load(std::memory_order_acquire) < 8 && pl_guard.keep_going()) {
            std::this_thread::yield();
        }
    }
    REQUIRE(pl_guard.ok());
    CHECK(pl_mixed_blocks.load() >= 8);

    SUBCASE("post-restart E+1 child survives before-dequeue gap and retires once on stop") {
        std::atomic<int> c3_destroyed{0};
        std::atomic<bool> c3_bad_thread{false};
        const std::thread::id c3_main = std::this_thread::get_id();
        audio::StreamFile c3_cfg;
        c3_cfg.kind = audio::StreamFile::Kind::Polyphonic;
        c3_cfg.polyphony = 2;
        auto c3_poly = audio::polyphonic_stream(c3_cfg)->instantiate(kRate, 9);
        auto* c3_pp = c3_poly->polyphonic();
        REQUIRE(c3_pp != nullptr);
        c3_poly->start(0.0);
        struct TaggedChild final : audio::Stream {
            struct Pb final : audio::Playback {
                Pb(std::atomic<int>& d, std::atomic<bool>& bt, std::thread::id m)
                    : destroyed(d), bad_thread(bt), main_id(m) {}
                ~Pb() override {
                    destroyed.fetch_add(1, std::memory_order_relaxed);
                    if (std::this_thread::get_id() != main_id) {
                        bad_thread.store(true, std::memory_order_release);
                    }
                }
                void start(double) override { playing = true; }
                void stop() override { playing = false; }
                [[nodiscard]] bool is_playing() const override { return playing; }
                [[nodiscard]] double position() const override { return 0.0; }
                int mix(Frame* buffer, float, int frames) override {
                    std::fill_n(buffer, frames, Frame{0.6F, -0.6F});
                    return frames;
                }
                std::atomic<int>& destroyed;
                std::atomic<bool>& bad_thread;
                std::thread::id main_id;
                bool playing = false;
            };
            TaggedChild(std::atomic<int>& d, std::atomic<bool>& bt, std::thread::id m)
                : destroyed(d), bad_thread(bt), main_id(m) {}
            [[nodiscard]] std::unique_ptr<audio::Playback>
            instantiate(int, std::uint32_t) const override {
                return std::make_unique<Pb>(destroyed, bad_thread, main_id);
            }
            [[nodiscard]] double length() const override { return 10.0; }
            std::atomic<int>& destroyed;
            std::atomic<bool>& bad_thread;
            std::thread::id main_id;
        };

        struct PolyHookState {
            StressGuard guard;
            std::atomic<bool> armed{true};
            std::atomic<bool> paused{false};
            std::atomic<bool> resume{false};
        } phook;
        struct PolyHookGuard {
            ~PolyHookGuard() noexcept {
                audio::detail::set_poly_before_dequeue_hook_for_testing(nullptr, nullptr);
            }
        };

        std::vector<Frame> c3_buf(256);
        std::thread c3_mixer([&] {
            PolyHookGuard const hguard;
            audio::detail::set_poly_before_dequeue_hook_for_testing(
                [](void* ctx) {
                    auto* s = static_cast<PolyHookState*>(ctx);
                    if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                        s->paused.store(true, std::memory_order_release);
                        while (!s->resume.load(std::memory_order_acquire) &&
                               s->guard.keep_going()) {
                            std::this_thread::yield();
                        }
                    }
                },
                &phook);
            static_cast<void>(c3_poly->mix(c3_buf.data(), 1.0F, 256));
        });
        audio::PolyphonicPlayback::StreamId c3_fresh_id = audio::PolyphonicPlayback::kInvalidId;
        const auto fresh_stream =
            std::make_shared<TaggedChild>(c3_destroyed, c3_bad_thread, c3_main);
        {
            ResumeJoin const rguard{phook.resume, c3_mixer};
            while (!phook.paused.load(std::memory_order_acquire) && phook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(phook.paused.load(std::memory_order_acquire));
            c3_poly->stop();
            c3_poly->start(0.0);
            c3_fresh_id = c3_pp->play_stream(fresh_stream, 0.0, 0.0F, 1.0F);
            REQUIRE(c3_fresh_id != audio::PolyphonicPlayback::kInvalidId);
        }
        REQUIRE(phook.guard.ok());
        for (int b = 0; b < 4; ++b) {
            std::fill(c3_buf.begin(), c3_buf.end(), Frame{});
            static_cast<void>(c3_poly->mix(c3_buf.data(), 1.0F, 256));
            CHECK(c3_pp->is_stream_playing(c3_fresh_id));
            CHECK(c3_buf[0].left > 0.5F);
            CHECK(c3_destroyed.load() == 0);
        }
        c3_poly->stop();
        static_cast<void>(c3_poly->mix(c3_buf.data(), 1.0F, 256));
        CHECK(!c3_pp->is_stream_playing(c3_fresh_id));
        CHECK(c3_pp->streams_playing() == 0);
        c3_poly.reset();
        CHECK(c3_destroyed.load() == 1);
        CHECK(!c3_bad_thread.load());
    }
}

TEST_CASE("Polyphonic, Synchronized, GraphPlayback, and PCM position concurrent with RT mix") {
    audio::StreamFile poly_cfg;
    poly_cfg.kind = audio::StreamFile::Kind::Polyphonic;
    poly_cfg.polyphony = 4;
    auto poly = audio::polyphonic_stream(poly_cfg)->instantiate(kRate, 1);
    auto* pp = poly->polyphonic();
    REQUIRE(pp != nullptr);
    poly->start(0.0);

    const auto short_tone = make_tone_stream(128, 0.4F, false);
    const auto long_tone = make_tone_stream(4096, 0.3F, true);
    auto sync_pb = audio::synchronized_stream({long_tone, long_tone}, {})->instantiate(kRate, 2);
    sync_pb->start(0.0);
    auto pcm_pb = long_tone->instantiate(kRate, 3);
    pcm_pb->start(0.0);

    audio::SoundGraph graph;
    graph.inputs = {"gain"};
    graph.defaults = {0.5F};
    graph.left = {.input = 0};
    graph.right = {.input = 0};
    auto graph_pb =
        audio::graph_stream(std::make_shared<audio::SoundGraph>(graph), {})->instantiate(kRate, 4);
    graph_pb->start(0.0);

    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> mixes{0};
    std::thread mixer([&] {
        std::vector<Frame> buf(256);
        while (!stop.load(std::memory_order_acquire)) {
            static_cast<void>(poly->mix(buf.data(), 1.0F, 256));
            static_cast<void>(sync_pb->mix(buf.data(), 1.0F, 256));
            static_cast<void>(graph_pb->mix(buf.data(), 1.0F, 256));
            static_cast<void>(pcm_pb->mix(buf.data(), 1.0F, 256));
            mixes.fetch_add(1, std::memory_order_release);
            std::this_thread::yield();
        }
    });

    struct StopJoinGuard {
        std::atomic<bool>& stop_flag;
        std::thread& t;
        ~StopJoinGuard() noexcept {
            stop_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };
    StopJoinGuard const thread_guard{stop, mixer};

    StressGuard guard;
    int started = 0;
    for (int i = 0; i < 40 && guard.keep_going(); ++i) {
        auto id = pp->play_stream(short_tone, 0.0, -3.0F, 1.0F);
        while (id == audio::PolyphonicPlayback::kInvalidId && started <= 4 && guard.keep_going()) {
            const std::uint64_t next_mix = mixes.load(std::memory_order_acquire) + 1;
            while (mixes.load(std::memory_order_acquire) < next_mix && guard.keep_going()) {
                std::this_thread::yield();
            }
            id = pp->play_stream(short_tone, 0.0, -3.0F, 1.0F);
        }
        if (id != audio::PolyphonicPlayback::kInvalidId) {
            ++started;
            pp->set_stream_volume(id, -6.0F);
            pp->set_stream_pitch_scale(id, 1.1F);
            static_cast<void>(pp->is_stream_playing(id));
        }
        sync_pb->set_parameter("stream_0_volume_db", json::Value(i % 2 == 0 ? -3.0 : -12.0));
        graph_pb->set_parameter("gain", json::Value(i % 2 == 0 ? 0.25 : 0.75));
        static_cast<void>(pcm_pb->position());
        static_cast<void>(pp->streams_playing());
        std::this_thread::yield();
    }

    stop.store(true, std::memory_order_release);
    mixer.join();
    REQUIRE(guard.ok());
    CHECK(started > 4);
    CHECK(mixes.load() > 0);
    poly->stop();
    CHECK(pp->streams_playing() == 0);
}

TEST_CASE("Server lossless retirement under saturation and bounded command drain") {
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));

    std::size_t accepted_layouts = 0;
    for (std::size_t i = 0; i < audio::Server::kMaxInFlightLayouts + 20; ++i) {
        if (server.set_layout(audio::default_bus_layout())) {
            ++accepted_layouts;
        }
    }
    CHECK(accepted_layouts == audio::Server::kMaxInFlightLayouts);
    CHECK(server.in_flight_layout_count() == audio::Server::kMaxInFlightLayouts);

    const auto tone = make_tone_stream(4096, 0.2F, true);
    const auto added_then_stopped =
        server.start(tone->instantiate(kRate, 1), "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
    REQUIRE(added_then_stopped != 0);
    CHECK(server.stop(added_then_stopped));

    REQUIRE(server.set_real_time(false));
    CHECK(server.in_flight_layout_count() == 0);
    CHECK(server.playback_count() == 0);
    CHECK(server.retired_layout_count() == accepted_layouts);
    CHECK(server.retired_voice_count() == 1);

    REQUIRE(server.set_real_time(true));
    for (int i = 0; i < 400; ++i) {
        static_cast<void>(server.set_bus_volume_db(0, -static_cast<float>(i % 6)));
    }
    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    const auto chunk = server.mix_realtime_chunk(out);
    CHECK(chunk.frames == static_cast<std::size_t>(audio::Server::kMixStep));
    REQUIRE(server.set_real_time(false));
}

TEST_CASE("Server terminal stop and parameter mailboxes survive command pressure") {
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));
    const auto tone = make_tone_stream(4096, 0.5F, true);
    const auto id =
        server.start(tone->instantiate(kRate, 1), "Master", {Frame{0.5F, 0.5F}}, 0.0, 1.0F, true);
    REQUIRE(id != 0);
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Paused);

    for (int i = 0; i < 5000; ++i) {
        server.set_pitch_scale(id, 1.0F + (static_cast<float>(i % 10) * 0.01F));
        server.set_highshelf(id, 0.5F, 2000.0F);
        server.set_bus_volumes(id, {{"Master", {Frame{0.4F, 0.4F}}}});
    }
    REQUIRE(server.set_paused(id, false));
    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    server.mix_realtime(out);
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Active);

    REQUIRE(server.stop(id));
    server.mix_realtime(out);
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Retiring);
    server.pump_events();
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Inactive);
    CHECK(server.playback_count() == 0);
    REQUIRE(server.set_real_time(false));

    SUBCASE("real CommandQueue saturation, pitch sync handoff, and next_id wrap skip 0") {
        audio::Server sat(kRate);
        REQUIRE(sat.set_real_time(true));
        std::size_t pushed = 0;
        for (int i = 0; i < 5000; ++i) {
            if (sat.set_bus_volume_db(0, -static_cast<float>(i % 6))) {
                ++pushed;
            }
        }
        CHECK(pushed < 5000);
        CHECK(!sat.set_history_seconds(0.5));
        REQUIRE(sat.set_real_time(false));
        CHECK(sat.set_history_seconds(0.5));

        const auto p_id =
            sat.start(tone->instantiate(kRate, 2), "Master", {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
        sat.set_pitch_scale(p_id, 2.0F);
        REQUIRE(sat.set_real_time(true));
        std::vector<Frame> sbuf(static_cast<std::size_t>(audio::Server::kMixStep));
        sat.mix_realtime(sbuf);
        CHECK(sat.position(p_id) > (static_cast<double>(audio::Server::kMixStep) / kRate) * 1.5);
        REQUIRE(sat.set_real_time(false));

        audio::detail::set_server_next_id_for_testing(sat, 0xFFFFFFFFU);
        const auto w1 =
            sat.start(tone->instantiate(kRate, 3), "Master", {Frame{0.1F, 0.1F}}, 0.0, 1.0F, true);
        const auto w2 =
            sat.start(tone->instantiate(kRate, 4), "Master", {Frame{0.1F, 0.1F}}, 0.0, 1.0F, true);
        CHECK(w1 == 0xFFFFFFFFU);
        CHECK(w2 != 0);
        CHECK(w2 != w1);
    }

    SUBCASE("monophonic replay preserves existing live voice at RT voice limit") {
        audio::Server srv(kRate);
        REQUIRE(srv.set_real_time(true));
        const auto filler = make_tone_stream(4096, 0.1F, true);
        const auto keep =
            srv.start(filler->instantiate(kRate, 1), "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
        REQUIRE(keep != 0);
        for (std::size_t i = 1; i < audio::Server::kMaxVoices; ++i) {
            REQUIRE(srv.start(filler->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                              "Master", {Frame{0.01F, 0.01F}}, 0.0, 1.0F, true) != 0);
        }
        CHECK(srv.start(filler->instantiate(kRate, 9999), "Master", {Frame{0.5F, 0.5F}}, 0.0,
                        1.0F) == 0);
        CHECK(srv.voice_state(keep) == audio::Server::VoiceState::Active);
        REQUIRE(srv.set_real_time(false));
    }
}

TEST_CASE("Server preserves playlist clip changes when voice completes between pumps") {
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));

    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Playlist;
    cfg.loop = false;
    cfg.fade_time = 0.0F;
    cfg.streams = {{.stream = "c1"}, {.stream = "c2"}, {.stream = "c3"}};
    const auto short_clip = make_tone_stream(128, 0.2F, false);
    const auto playlist = audio::playlist_stream({short_clip, short_clip, short_clip}, cfg);
    const auto id =
        server.start(playlist->instantiate(kRate, 1), "Master", {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
    REQUIRE(id != 0);

    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    for (int i = 0; i < 6; ++i) {
        server.mix_realtime(out);
    }
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Retiring);
    server.pump_events();
    CHECK(server.playback(id) == nullptr);

    std::vector<audio::ClipChange> changes;
    server.take_clip_changes(id, changes);
    REQUIRE(changes.size() == 3);
    CHECK(changes[0].clip == "c1");
    CHECK(changes[1].clip == "c2");
    CHECK(changes[2].clip == "c3");
    CHECK(audio::detail::server_pending_clip_order_size_for_testing(server) == 0);
    REQUIRE(server.set_real_time(false));

    SUBCASE("1025 simultaneous synchronous playlist completions are not evicted") {
        audio::Server sync_srv(kRate);
        std::vector<audio::Server::PlaybackId> ids;
        ids.reserve(1025);
        for (int i = 0; i < 1025; ++i) {
            ids.push_back(
                sync_srv.start(playlist->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                               "Master", {Frame{0.1F, 0.1F}}, 0.0, 1.0F));
        }
        for (int i = 0; i < 6; ++i) {
            sync_srv.mix(out);
        }
        std::vector<audio::ClipChange> first_changes;
        sync_srv.take_clip_changes(ids.front(), first_changes);
        CHECK(first_changes.size() == 3);
        for (std::size_t i = 1; i < ids.size(); ++i) {
            first_changes.clear();
            sync_srv.take_clip_changes(ids[i], first_changes);
        }
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(sync_srv) == 0);
    }
}

TEST_CASE("Speaker conversion and non-512 pulls handle mid-block mode transitions cleanly") {
    std::array<Frame, 2> src31{{Frame{0.1F, 0.2F}, Frame{0.3F, 0.4F}}};
    std::array<Frame, 3> dst31{};
    audio::detail::convert_speaker_frames_for_testing(src31, audio::SpeakerMode::Surround31, dst31,
                                                      audio::SpeakerMode::Surround31, 1);
    CHECK(dst31[0] == Frame{0.1F, 0.2F});
    CHECK(dst31[1] == Frame{0.3F, 0.4F});
    CHECK(dst31[2] == Frame{});

    std::array<Frame, 3> src51{{Frame{0.1F, 0.2F}, Frame{0.3F, 0.4F}, Frame{0.5F, 0.6F}}};
    std::array<Frame, 1> dst_stereo{};
    audio::detail::convert_speaker_frames_for_testing(src51, audio::SpeakerMode::Surround51,
                                                      dst_stereo, audio::SpeakerMode::Stereo, 1);
    CHECK(dst_stereo[0].left > 0.5F);
    CHECK(dst_stereo[0].right > 0.7F);

    std::array<Frame, 3> rear_only_51{{Frame{0.0F, 0.0F}, Frame{0.0F, 0.0F}, Frame{0.5F, 0.8F}}};
    std::array<Frame, 3> folded_31{};
    audio::detail::convert_speaker_frames_for_testing(rear_only_51, audio::SpeakerMode::Surround51,
                                                      folded_31, audio::SpeakerMode::Surround31, 1);
    CHECK(folded_31[0].left == doctest::Approx(0.5F * 0.70710678F));
    CHECK(folded_31[0].right == doctest::Approx(0.8F * 0.70710678F));
    CHECK(folded_31[1] == Frame{});
    CHECK(folded_31[2] == Frame{});

    audio::Server server(kRate, audio::SpeakerMode::Stereo);
    REQUIRE(server.set_real_time(true));
    std::vector<Frame> buf(static_cast<std::size_t>(audio::Server::kMixStep) *
                           static_cast<std::size_t>(audio::kMaxChannels));
    const auto exact = server.mix_realtime_chunk(buf, 100);
    CHECK(exact.frames == 100);
    CHECK(server.mixed_frames() == 100);
    CHECK(exact.speakers == audio::SpeakerMode::Stereo);

    const auto first = server.mix_realtime_chunk(std::span<Frame>(buf.data(), 200), 100);
    CHECK(first.frames == 100);
    CHECK(server.mixed_frames() == 200);

    REQUIRE(server.set_speaker_mode(audio::SpeakerMode::Surround51));
    const auto tail = server.mix_realtime_chunk(buf, audio::Server::kMixStep);
    CHECK(tail.frames == 312);
    CHECK(tail.speakers == audio::SpeakerMode::Stereo);

    const auto next = server.mix_realtime_chunk(buf, audio::Server::kMixStep);
    CHECK(next.frames == 512);
    CHECK(next.speakers == audio::SpeakerMode::Surround51);
    REQUIRE(server.set_real_time(false));

    SUBCASE("manual mix_realtime derives stride after boundary drain in both directions") {
        audio::Server m_srv(kRate, audio::SpeakerMode::Stereo);
        REQUIRE(m_srv.set_real_time(true));
        const auto m_tone = make_tone_stream(8192, 0.4F, true);
        const auto mid =
            m_srv.start(m_tone->instantiate(kRate, 5), "Master",
                        {Frame{1.0F, 1.0F}, Frame{0.5F, 0.5F}, Frame{0.25F, 0.25F}}, 0.0, 1.0F);
        REQUIRE(mid != 0);

        REQUIRE(m_srv.set_speaker_mode(audio::SpeakerMode::Surround51));
        std::vector<Frame> span51(static_cast<std::size_t>(audio::Server::kMixStep) * 3, Frame{});
        const std::uint64_t t0 = m_srv.mixed_frames();
        m_srv.mix_realtime(span51);
        CHECK(m_srv.mixed_frames() - t0 == static_cast<std::uint64_t>(audio::Server::kMixStep));
        float peak_ch0 = 0.0F;
        float peak_ch2 = 0.0F;
        for (std::size_t i = 0; i < static_cast<std::size_t>(audio::Server::kMixStep); ++i) {
            peak_ch0 = std::max(peak_ch0, std::abs(span51[i * 3].left));
            peak_ch2 = std::max(peak_ch2, std::abs(span51[(i * 3) + 2].left));
        }
        CHECK(peak_ch0 > 0.2F);
        CHECK(peak_ch2 > 0.05F);

        REQUIRE(m_srv.set_speaker_mode(audio::SpeakerMode::Stereo));
        std::vector<Frame> span20(static_cast<std::size_t>(audio::Server::kMixStep), Frame{});
        const std::uint64_t t1 = m_srv.mixed_frames();
        m_srv.mix_realtime(span20);
        CHECK(m_srv.mixed_frames() - t1 == static_cast<std::uint64_t>(audio::Server::kMixStep));
        float peak_stereo = 0.0F;
        for (const Frame& f : span20) {
            peak_stereo = std::max(peak_stereo, std::abs(f.left));
        }
        CHECK(peak_stereo > 0.2F);
        REQUIRE(m_srv.set_real_time(false));
    }
}

TEST_CASE("Server allows unlimited synchronous voices and rejects RT above limit") {
    audio::Server server(kRate);
    const auto tone = make_tone_stream(512, 0.1F, true);
    audio::Server::PlaybackId first_id = 0;
    for (std::size_t i = 0; i < audio::Server::kMaxVoices + 1; ++i) {
        const auto id = server.start(tone->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                                     "Master", {Frame{0.1F, 0.1F}}, 0.0, 1.0F, true);
        REQUIRE(id != 0);
        if (i == 0) {
            first_id = id;
        }
    }
    CHECK(server.playback_count() == audio::Server::kMaxVoices + 1);
    CHECK(!server.set_real_time(true));
    CHECK(!server.real_time());

    CHECK(server.stop(first_id));
    std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep));
    server.mix(step);
    CHECK(server.playback_count() == audio::Server::kMaxVoices);
    CHECK(server.set_real_time(true));
    CHECK(server.real_time());
    CHECK(server.set_real_time(false));
}

TEST_CASE("History sizing on auto-surround, RT-only ring, and exclusive consumer guards") {
    slash::world::ComponentRegistry components;
    slash::world::World world(components);
    slash::asset::Assets assets{slash::asset::FileSource{}};
    audio::Settings cfg;
    cfg.mix_rate = kRate;
    cfg.history_seconds = 0.25;
    audio::install(world, assets, cfg);
    auto* srv = audio::server(world);
    REQUIRE(srv != nullptr);
    REQUIRE(srv->set_speaker_mode(audio::SpeakerMode::Surround51));
    audio::set_sink(world, nullptr, audio::SpeakerMode::Surround51);
    const auto cap = audio::capture(world, "Master", 0.05, 1, true);
    REQUIRE(cap);
    CHECK(cap.value().channels == 3);

    audio::Server rt_srv(kRate);
    rt_srv.set_history_seconds(0.25);
    const auto loud = make_tone_stream(2048, 0.9F, true);
    const auto id =
        rt_srv.start(loud->instantiate(kRate, 1), "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
    REQUIRE(id != 0);
    std::vector<Frame> sync_buf(static_cast<std::size_t>(audio::Server::kMixStep));
    rt_srv.mix(sync_buf);
    const std::uint64_t tok = rt_srv.bind_consumer();
    REQUIRE(tok != 0);
    CHECK(rt_srv.bind_consumer() == 0);
    CHECK(!rt_srv.unbind_consumer(tok + 1));
    CHECK(!rt_srv.set_real_time(false));
    const std::uint64_t before = rt_srv.mixed_frames();
    rt_srv.mix(sync_buf);
    CHECK(rt_srv.mixed_frames() == before);

    std::vector<Frame> hist(static_cast<std::size_t>(audio::Server::kMixStep) *
                            static_cast<std::size_t>(audio::kMaxChannels));
    CHECK(rt_srv.drain_bus_history_block(0, hist).frames == 0);
    CHECK(rt_srv.unbind_consumer(tok));
    CHECK(!rt_srv.consumer_bound());
    CHECK(!rt_srv.real_time());
    std::vector<Frame> silence(static_cast<std::size_t>(audio::Server::kMixStep),
                               Frame{1.0F, 1.0F});
    const std::uint64_t after = rt_srv.mixed_frames();
    rt_srv.mix_realtime(silence);
    CHECK(rt_srv.mixed_frames() == after);
    CHECK(silence[0] == Frame{});

    SUBCASE("block-sequenced history retains newest window and flags gap") {
        audio::Server hist_srv(kRate, audio::SpeakerMode::Surround51);
        REQUIRE(hist_srv.set_history_seconds(0.1));
        REQUIRE(hist_srv.set_real_time(true));
        std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep) * 3);
        for (int i = 0; i < 32; ++i) {
            hist_srv.mix_realtime(step);
        }
        const auto loud_tone = make_tone_stream(4096, 0.75F, true);
        const auto lid =
            hist_srv.start(loud_tone->instantiate(kRate, 9), "Master",
                           {Frame{1.0F, 1.0F}, Frame{0.5F, 0.5F}, Frame{0.25F, 0.25F}}, 0.0, 1.0F);
        REQUIRE(lid != 0);
        for (int i = 0; i < 3; ++i) {
            hist_srv.mix_realtime(step);
        }
        std::vector<Frame> block(static_cast<std::size_t>(audio::Server::kMixStep) * 3);
        bool saw_gap = false;
        float max_ch0 = 0.0F;
        float max_ch2 = 0.0F;
        for (;;) {
            const auto res = hist_srv.drain_bus_history_block(0, block);
            saw_gap = saw_gap || res.gap;
            if (res.frames == 0) {
                break;
            }
            CHECK(res.channels == 3);
            for (std::size_t j = 0; j < res.frames; ++j) {
                max_ch0 = std::max(max_ch0, std::abs(block[j].left));
                max_ch2 = std::max(max_ch2, std::abs(block[(2 * res.frames) + j].left));
            }
        }
        CHECK(saw_gap);
        CHECK(max_ch0 > 0.5F);
        CHECK(max_ch2 > 0.1F);
        REQUIRE(hist_srv.set_real_time(false));
    }
}

TEST_CASE("Server bounded command drain consumes at most kMaxCommandsPerStep per step") {
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));
    const auto tone = make_tone_stream(4096, 0.5F, true);
    const auto vid =
        server.start(tone->instantiate(kRate, 1), "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
    REQUIRE(vid != 0);
    for (int i = 0; i < static_cast<int>(audio::Server::kMaxCommandsPerStep) - 1; ++i) {
        REQUIRE(server.set_bus_volume_db(0, 0.0F));
    }
    REQUIRE(server.set_bus_mute(0, true));

    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    const auto p1 = server.mix_realtime_chunk(out, 200);
    const auto p2 = server.mix_realtime_chunk(out, 312);
    CHECK(p1.frames == 200);
    CHECK(p2.frames == 312);
    float peak1 = 0.0F;
    for (const Frame& f : out) {
        peak1 = std::max(peak1, std::abs(f.left));
    }
    CHECK(peak1 > 0.1F);

    server.mix_realtime(out);
    float peak2 = 0.0F;
    for (const Frame& f : out) {
        peak2 = std::max(peak2, std::abs(f.left));
    }
    CHECK(peak2 == doctest::Approx(0.0F));
    REQUIRE(server.set_real_time(false));

    SUBCASE("full-span mix_realtime obeys single 256-command drain per step") {
        audio::Server full_srv(kRate);
        REQUIRE(full_srv.set_real_time(true));
        const auto fid =
            full_srv.start(tone->instantiate(kRate, 2), "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
        REQUIRE(fid != 0);
        for (int i = 0; i < static_cast<int>(audio::Server::kMaxCommandsPerStep) - 1; ++i) {
            REQUIRE(full_srv.set_bus_volume_db(0, 0.0F));
        }
        REQUIRE(full_srv.set_bus_mute(0, true));
        std::vector<Frame> fbuf(static_cast<std::size_t>(audio::Server::kMixStep) * 2);
        full_srv.mix_realtime(fbuf);
        float first_step_peak = 0.0F;
        float second_step_peak = 0.0F;
        for (std::size_t i = 0; i < static_cast<std::size_t>(audio::Server::kMixStep); ++i) {
            first_step_peak = std::max(first_step_peak, std::abs(fbuf[i].left));
            second_step_peak = std::max(
                second_step_peak,
                std::abs(fbuf[i + static_cast<std::size_t>(audio::Server::kMixStep)].left));
        }
        CHECK(first_step_peak > 0.1F);
        CHECK(second_step_peak == doctest::Approx(0.0F));
        REQUIRE(full_srv.set_real_time(false));
    }
}

TEST_CASE("Server exclusive token blocks intruder pulls and unbind while held inside mix") {
    std::atomic<int> destroyed{0};
    std::atomic<int> mixed_calls{0};
    audio::Server server(kRate);
    const std::uint64_t tok = server.bind_consumer();
    REQUIRE(tok != 0);

    struct WitnessStream final : audio::Playback {
        WitnessStream(std::atomic<bool>& entered_in, std::atomic<bool>& release_in,
                      std::atomic<int>& destroyed_in, std::atomic<int>& mixed_in)
            : entered(entered_in), release(release_in), destroyed(destroyed_in), mixed(mixed_in) {}
        ~WitnessStream() override { destroyed.fetch_add(1, std::memory_order_relaxed); }
        void start(double) override { playing = true; }
        void stop() override { playing = false; }
        [[nodiscard]] bool is_playing() const override { return playing; }
        [[nodiscard]] double position() const override { return 0.0; }
        int mix(Frame* buffer, float, int frames) override {
            if (mixed.fetch_add(1, std::memory_order_relaxed) == 0) {
                entered.store(true, std::memory_order_release);
                while (!release.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }
            std::fill_n(buffer, frames, Frame{0.25F, 0.25F});
            return frames;
        }
        std::atomic<bool>& entered;
        std::atomic<bool>& release;
        std::atomic<int>& destroyed;
        std::atomic<int>& mixed;
        bool playing = false;
    };

    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    const auto id =
        server.start(std::make_unique<WitnessStream>(entered, release, destroyed, mixed_calls),
                     "Master", {Frame{1.0F, 1.0F}}, 0.0, 1.0F);
    REQUIRE(id != 0);

    struct ResumeJoin {
        std::atomic<bool>& release_flag;
        std::thread& t;
        ~ResumeJoin() noexcept {
            release_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };

    std::vector<Frame> owner_buf(static_cast<std::size_t>(audio::Server::kMixStep));
    audio::Server::MixResult owner_res{};
    std::thread owner([&] { owner_res = server.mix_realtime_chunk(tok, owner_buf, 128); });
    {
        ResumeJoin const guard{release, owner};
        StressGuard timeout;
        while (!entered.load(std::memory_order_acquire) && timeout.keep_going()) {
            std::this_thread::yield();
        }
        REQUIRE(entered.load(std::memory_order_acquire));
        std::vector<Frame> intruder(static_cast<std::size_t>(audio::Server::kMixStep),
                                    Frame{1.0F, 1.0F});
        CHECK(server.bind_consumer() == 0);
        CHECK(!server.set_real_time(false));
        CHECK(!server.unbind_consumer(tok + 1));
        CHECK(server.mix_realtime_chunk(intruder, 128).frames == 0);
        server.mix_realtime(intruder);
        CHECK(intruder[0] == Frame{});
        CHECK(destroyed.load() == 0);
    }
    CHECK(owner_res.frames == 128);
    CHECK(mixed_calls.load() == 1);
    CHECK(server.unbind_consumer(tok));
    CHECK(destroyed.load() == 0);
    CHECK(server.stop(id));
    std::vector<Frame> drain(static_cast<std::size_t>(audio::Server::kMixStep));
    server.mix(drain);
    CHECK(destroyed.load() == 1);
}

TEST_CASE("SdlOutput dummy driver latency targets, scoped hints, WebAudio, and fault injection") {
    CHECK(audio::detail::sdl_hint_sample_frames_for_testing(44100, 15.0F, true) == 0);
    CHECK(audio::detail::sdl_hint_sample_frames_for_testing(44100, 15.0F, false) == 661);

    const char* prev_driver = std::getenv("SDL_AUDIO_DRIVER");
    const std::string saved_driver = prev_driver != nullptr ? prev_driver : "";
    const bool had_driver = prev_driver != nullptr;
#ifndef _WIN32
    setenv("SDL_AUDIO_DRIVER", "dummy", 1);
#endif
    struct EnvGuard {
        bool had = false;
        std::string saved;
        ~EnvGuard() noexcept {
#ifndef _WIN32
            if (had) {
                setenv("SDL_AUDIO_DRIVER", saved.c_str(), 1);
            } else {
                unsetenv("SDL_AUDIO_DRIVER");
            }
#endif
        }
    } const env_guard{had_driver, saved_driver};

    const char* prev_hint = SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
    const bool had_hint = prev_hint != nullptr;
    const std::string saved_hint = had_hint ? prev_hint : "";

    struct HintGuard {
        bool had = false;
        std::string saved;
        ~HintGuard() noexcept {
            audio::detail::set_sdl_fail_resume_for_testing(false);
            audio::detail::set_sdl_fail_put_for_testing(false);
            if (had) {
                static_cast<void>(SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, saved.c_str()));
            } else {
                static_cast<void>(SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES));
            }
        }
    } const hint_guard{had_hint, saved_hint};

    audio::Server probe_server(kRate);
    REQUIRE(probe_server.set_real_time(true));
    CHECK(!audio::SdlOutput::open(probe_server, 10.0F, audio::SpeakerMode::Stereo));
    REQUIRE(probe_server.set_real_time(false));

    auto probe_out = audio::detail::open_sdl_output_isolated_for_testing(
        probe_server, audio::SpeakerMode::Stereo);
    REQUIRE(probe_out);
    CHECK(probe_server.consumer_bound());
    CHECK(probe_server.real_time());
    CHECK(!audio::detail::open_sdl_output_isolated_for_testing(probe_server,
                                                               audio::SpeakerMode::Stereo));

    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
    SDL_AudioStream* probe = SDL_CreateAudioStream(&spec, &spec);
    REQUIRE(probe != nullptr);
    const std::uint64_t before_cb = probe_server.mixed_frames();
    audio::detail::invoke_sdl_audio_callback_for_testing(*probe_out.value(), probe, 800);
    CHECK(SDL_GetAudioStreamQueued(probe) == 800);
    CHECK(probe_server.mixed_frames() - before_cb == 100);

    audio::detail::set_sdl_fail_put_for_testing(true);
    audio::detail::invoke_sdl_audio_callback_for_testing(*probe_out.value(), probe, 800);
    audio::detail::set_sdl_fail_put_for_testing(false);
    CHECK(probe_out.value()->put_failures() == 1);
    SDL_DestroyAudioStream(probe);

    CHECK(!probe_out.value()->sink());
    std::vector<Frame> frames(64, Frame{0.25F, -0.25F});
    probe_out.value()->push(frames, audio::SpeakerMode::Surround31);
    probe_out.value().reset();
    CHECK(!probe_server.consumer_bound());
    CHECK(!probe_server.real_time());

    audio::Server live_server(kRate);
    static_cast<void>(SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1234"));
    auto out_low = audio::SdlOutput::open(live_server, 1.0F, audio::SpeakerMode::Stereo);
    if (!out_low) {
        CHECK(std::string(SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES)) == "1234");
        MESSAGE("SDL dummy audio device unavailable; skipping live callback progress check");
        return;
    }
    CHECK(std::string(SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES)) == "1234");
    CHECK(out_low.value()->is_open());
    CHECK(live_server.consumer_bound());
    CHECK(live_server.real_time());
    const int low_frames = out_low.value()->latency_frames();

    auto dup = audio::SdlOutput::open(live_server, 10.0F, audio::SpeakerMode::Stereo);
    CHECK(!dup);
    CHECK(live_server.consumer_bound());
    CHECK(live_server.real_time());

    StressGuard live_wait;
    while (live_server.mixed_frames() == 0 && live_wait.keep_going()) {
        std::this_thread::yield();
    }
    CHECK(live_server.mixed_frames() > 0);
    out_low.value().reset();
    CHECK(!live_server.consumer_bound());
    CHECK(!live_server.real_time());

    audio::detail::set_sdl_fail_resume_for_testing(true);
    auto fail_resume = audio::SdlOutput::open(live_server, 10.0F, audio::SpeakerMode::Stereo);
    audio::detail::set_sdl_fail_resume_for_testing(false);
    CHECK(!fail_resume);
    CHECK(!live_server.consumer_bound());
    CHECK(!live_server.real_time());
    CHECK(std::string(SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES)) == "1234");

    auto out_high = audio::SdlOutput::open(live_server, 500.0F, audio::SpeakerMode::Stereo);
    REQUIRE(out_high);
    CHECK(out_high.value()->latency_frames() > low_frames);
    out_high.value().reset();
}

TEST_CASE("Server atomic voice_state never reports Inactive during concurrent resume") {
    audio::Server server(kRate);
    REQUIRE(server.set_real_time(true));
    const auto tone = make_tone_stream(4096, 0.2F, true);
    const auto id =
        server.start(tone->instantiate(kRate, 1), "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F, true);
    REQUIRE(id != 0);
    REQUIRE(server.voice_state(id) == audio::Server::VoiceState::Paused);

    std::atomic<bool> stop{false};
    std::atomic<bool> saw_bad_state{false};
    std::thread reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            const auto st = server.voice_state(id);
            if (st != audio::Server::VoiceState::Paused &&
                st != audio::Server::VoiceState::Active) {
                saw_bad_state.store(true, std::memory_order_relaxed);
            }
            std::this_thread::yield();
        }
    });

    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    for (int i = 0; i < 20; ++i) {
        CHECK(server.set_paused(id, (i % 2) == 1));
        server.mix_realtime(out);
    }
    stop.store(true, std::memory_order_release);
    reader.join();
    CHECK(!saw_bad_state.load());
    CHECK(server.stop(id));
    server.mix_realtime(out);
    server.pump_events();
    CHECK(server.voice_state(id) == audio::Server::VoiceState::Inactive);
    REQUIRE(server.set_real_time(false));
}

TEST_CASE("BusHistoryRing atomic payload survives forced wrap during active read under TSan") {
    struct BlockMarkerStream final : audio::Stream {
        struct Pb final : audio::Playback {
            explicit Pb(std::atomic<int>& counter) : block_counter(counter) {}
            void start(double) override { playing = true; }
            void stop() override { playing = false; }
            [[nodiscard]] bool is_playing() const override { return playing; }
            [[nodiscard]] double position() const override { return 0.0; }
            int mix(Frame* buffer, float, int frames) override {
                const int b = block_counter.load(std::memory_order_relaxed);
                const float val = static_cast<float>(b % 1024) / 1024.0F;
                for (int i = 0; i < frames; ++i) {
                    buffer[i] = {val, -val};
                }
                return frames;
            }
            std::atomic<int>& block_counter;
            bool playing = false;
        };
        explicit BlockMarkerStream(std::atomic<int>& counter) : block_counter(counter) {}
        [[nodiscard]] std::unique_ptr<audio::Playback> instantiate(int,
                                                                   std::uint32_t) const override {
            return std::make_unique<Pb>(block_counter);
        }
        [[nodiscard]] double length() const override { return 100.0; }
        std::atomic<int>& block_counter;
    };

    audio::Server server(kRate, audio::SpeakerMode::Surround51);
    REQUIRE(server.set_history_seconds(0.05));
    REQUIRE(server.set_real_time(true));
    std::atomic<int> block_counter{0};
    std::atomic<int> mix_cmd{0};
    std::atomic<int> mix_done{0};
    std::atomic<bool> stop_mixer{false};
    std::vector<Frame> step(static_cast<std::size_t>(audio::Server::kMixStep) * 3);
    BlockMarkerStream marker_stream(block_counter);
    const auto id =
        server.start(marker_stream.instantiate(kRate, 1), "Master",
                     {Frame{1.0F, 1.0F}, Frame{0.5F, 0.5F}, Frame{0.25F, 0.25F}}, 0.0, 1.0F);
    REQUIRE(id != 0);

    StressGuard hist_guard;
    struct BeforeMixGuard {
        ~BeforeMixGuard() noexcept {
            audio::detail::set_server_before_mix_hook_for_testing(nullptr, nullptr);
        }
    };
    struct StopJoinGuard {
        std::atomic<bool>& stop_flag;
        std::thread& t;
        ~StopJoinGuard() noexcept {
            stop_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };
    std::thread mixer([&] {
        BeforeMixGuard const bmguard;
        audio::detail::set_server_before_mix_hook_for_testing(
            [](void* ctx) {
                static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed);
            },
            &block_counter);
        while (!stop_mixer.load(std::memory_order_acquire)) {
            const int cmd = mix_cmd.load(std::memory_order_acquire);
            if (cmd > 0) {
                if (mix_cmd.exchange(0, std::memory_order_acq_rel) == cmd) {
                    for (int i = 0; i < cmd; ++i) {
                        server.mix_realtime(step);
                    }
                    mix_done.fetch_add(1, std::memory_order_release);
                }
            } else if (cmd < 0) {
                server.mix_realtime(step);
                std::this_thread::yield();
            } else {
                std::this_thread::yield();
            }
        }
    });

    bool saw_gap = false;
    std::vector<int> recovered_markers;
    int overlap_blocks = 0;
    {
        StopJoinGuard const sj{stop_mixer, mixer};
        mix_cmd.store(4, std::memory_order_release);
        while (mix_done.load(std::memory_order_acquire) < 1 && hist_guard.keep_going()) {
            std::this_thread::yield();
        }
        REQUIRE(hist_guard.ok());

        struct HistHookState {
            StressGuard& guard;
            std::atomic<int>& cmd;
            std::atomic<int>& done;
            std::atomic<bool> armed{true};
        } hook{hist_guard, mix_cmd, mix_done};
        struct HistHookGuard {
            ~HistHookGuard() noexcept {
                audio::detail::set_server_history_read_hook_for_testing(nullptr, nullptr);
            }
        } const hguard;

        audio::detail::set_server_history_read_hook_for_testing(
            [](void* ctx) {
                auto* s = static_cast<HistHookState*>(ctx);
                if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                    s->cmd.store(16, std::memory_order_release);
                    while (s->done.load(std::memory_order_acquire) < 2 && s->guard.keep_going()) {
                        std::this_thread::yield();
                    }
                }
            },
            &hook);

        std::vector<Frame> block(static_cast<std::size_t>(audio::Server::kMixStep) * 3);
        for (;;) {
            const auto res = server.drain_bus_history_block(0, block);
            saw_gap = saw_gap || res.gap;
            if (res.frames == 0) {
                break;
            }
            REQUIRE(res.channels == 3);
            REQUIRE(res.frames == static_cast<std::size_t>(audio::Server::kMixStep));
            const float ch0_head = block[0].left;
            const float ch0_body = block[64].left;
            const int body_marker = static_cast<int>(std::lround(ch0_body * 1024.0F));
            const int head_marker = static_cast<int>(std::lround(ch0_head * 1024.0F));
            CHECK(head_marker == body_marker - 1);
            for (std::size_t j = 0; j < res.frames; ++j) {
                const float expected = j < 64 ? ch0_head : ch0_body;
                CHECK(block[j].left == doctest::Approx(expected));
                CHECK(block[j].right == doctest::Approx(-expected));
                CHECK(block[res.frames + j].left == doctest::Approx(expected * 0.5F));
                CHECK(block[(2 * res.frames) + j].left == doctest::Approx(expected * 0.25F));
            }
            recovered_markers.push_back(body_marker);
        }

        audio::detail::set_server_history_read_hook_for_testing(nullptr, nullptr);
        mix_cmd.store(-1, std::memory_order_release);
        while (overlap_blocks < 32 && hist_guard.keep_going()) {
            const auto res = server.drain_bus_history_block(0, block);
            if (res.frames == 0) {
                std::this_thread::yield();
                continue;
            }
            REQUIRE(res.channels == 3);
            const float ch0_head = block[0].left;
            const float ch0_body = block[64].left;
            for (std::size_t j = 0; j < res.frames; ++j) {
                const float expected = j < 64 ? ch0_head : ch0_body;
                CHECK(block[j].left == doctest::Approx(expected));
                CHECK(block[j].right == doctest::Approx(-expected));
                CHECK(block[res.frames + j].left == doctest::Approx(expected * 0.5F));
                CHECK(block[(2 * res.frames) + j].left == doctest::Approx(expected * 0.25F));
            }
            ++overlap_blocks;
        }
    }
    REQUIRE(hist_guard.ok());
    CHECK(saw_gap);
    CHECK(recovered_markers == std::vector<int>{13, 14, 15, 16, 17, 18, 19, 20});
    CHECK(overlap_blocks >= 32);
    REQUIRE(server.set_real_time(false));
}

TEST_CASE("Rejected pulls avoid active_layout race and tokens are unique across servers") {
    std::uint64_t tok_a = 0;
    {
        audio::Server server_a(kRate);
        tok_a = server_a.bind_consumer();
        REQUIRE(tok_a != 0);
        CHECK(server_a.unbind_consumer(tok_a));
    }
    audio::Server server_b(kRate);
    const std::uint64_t tok_b = server_b.bind_consumer();
    REQUIRE(tok_b != 0);
    CHECK(tok_a != tok_b);
    CHECK(!server_b.unbind_consumer(tok_a));
    std::vector<Frame> reject_buf(static_cast<std::size_t>(audio::Server::kMixStep) * 3,
                                  Frame{1.0F, 1.0F});
    CHECK(server_b.mix_realtime_chunk(tok_a, reject_buf, 128).frames == 0);
    CHECK(server_b.consumer_bound());

    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> worker_pulls{0};
    struct StopJoinGuard {
        std::atomic<bool>& stop_flag;
        std::thread& t;
        ~StopJoinGuard() noexcept {
            stop_flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };
    StressGuard t9_guard;
    {
        std::thread worker([&] {
            std::vector<Frame> buf(static_cast<std::size_t>(audio::Server::kMixStep) *
                                   static_cast<std::size_t>(audio::kMaxChannels));
            while (!stop.load(std::memory_order_acquire)) {
                const auto res = server_b.mix_realtime_chunk(tok_b, buf, audio::Server::kMixStep);
                if (res.frames > 0) {
                    worker_pulls.fetch_add(1, std::memory_order_release);
                }
                std::this_thread::yield();
            }
        });
        StopJoinGuard const sj{stop, worker};
        while (worker_pulls.load(std::memory_order_acquire) == 0 && t9_guard.keep_going()) {
            std::this_thread::yield();
        }
        for (int i = 0; i < 60; ++i) {
            if ((i % 3) == 0) {
                static_cast<void>(server_b.set_speaker_mode(
                    (i % 6) == 0 ? audio::SpeakerMode::Surround51 : audio::SpeakerMode::Stereo));
            }
            CHECK(server_b.mix_realtime_chunk(reject_buf, 128).frames == 0);
            CHECK(server_b.mix_realtime_chunk(tok_a, reject_buf, 128).frames == 0);
            server_b.pump_events();
        }
    }
    REQUIRE(t9_guard.ok());
    CHECK(worker_pulls.load() > 0);
    CHECK(server_b.unbind_consumer(tok_b));
}

TEST_CASE("Audio world tick handles request-first swap, per-field retry, and clip ownership") {
    struct InMemoryFiles {
        std::map<std::string, std::string, std::less<>> files;
        std::map<std::string, std::int64_t, std::less<>> edits;
        void write(const std::string& path, std::string text) {
            files[path] = std::move(text);
            ++edits[path];
        }
        slash::asset::FileSource source() {
            return {
                .read = [this](std::string_view path) -> slash::Result<std::string> {
                    const auto it = files.find(path);
                    if (it == files.end()) {
                        return slash::make_error(slash::ErrorCode::NotFound, "missing");
                    }
                    return it->second;
                },
                .stamp = [this](std::string_view path) -> std::optional<slash::asset::FileStamp> {
                    const auto it = files.find(path);
                    if (it == files.end()) {
                        return std::nullopt;
                    }
                    return slash::asset::FileStamp{.modified = edits.find(path)->second,
                                                   .size = it->second.size()};
                },
            };
        }
    };

    auto make_wav = [](float amp, std::size_t frames) {
        std::vector<Frame> samples(frames, Frame{amp, -amp});
        return audio::encode_wav(samples, kRate);
    };

    InMemoryFiles files;
    files.write("a.wav", make_wav(0.25F, static_cast<std::size_t>(kRate)));
    files.write("b.wav", make_wav(0.75F, static_cast<std::size_t>(kRate)));
    files.write("short.wav", make_wav(0.5F, 64));
    files.write("mono_pl.audio.json",
                R"({"format":1,"playlist":[{"stream":"short.wav"}],"loop":false,"fade_time":0})");
    files.write("poly_a.audio.json", R"({"format":1,"polyphonic":{"polyphony":4}})");
    files.write("poly_b.audio.json", R"({"format":1,"polyphonic":{"polyphony":4}})");

    SUBCASE("stream swap with explicit nonzero play starts B once at requested offset") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        const auto ent = world.create("swap_player").value();
        auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
        player.stream = "a.wav";
        player.playing = true;
        player.max_polyphony = 2;
        world.step(1.0 / 60.0);
        REQUIRE(player.playing);

        player.stream = "b.wav";
        audio::play(world, ent, 0.4);
        world.step(1.0 / 60.0);
        const auto info = audio::players(world);
        REQUIRE(info.size() == 1);
        CHECK(info[0].voices == 1);
        CHECK(info[0].position >= 0.4);
    }

    SUBCASE("saturated RT stream swap with explicit request preserves A") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        auto* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        REQUIRE(srv->set_real_time(true));
        const auto ent = world.create("sat_player").value();
        auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
        player.stream = "a.wav";
        player.playing = true;
        player.max_polyphony = 2;
        world.step(1.0 / 60.0);
        const auto tone = make_tone_stream(4096, 0.01F, true);
        for (std::size_t i = 1; i < audio::Server::kMaxVoices; ++i) {
            REQUIRE(srv->start(tone->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                               "Master", {Frame{0.01F, 0.01F}}, 0.0, 1.0F, true) != 0);
        }

        player.stream = "b.wav";
        audio::play(world, ent, 0.3);
        world.step(1.0 / 60.0);
        CHECK(audio::players(world)[0].voices == 1);
        CHECK(audio::players(world)[0].stream == "a.wav");
        REQUIRE(srv->set_real_time(false));
    }

    SUBCASE("play_stream during WAV->poly and polyA->polyB swaps admits new parent first") {
        for (int old_poly = 0; old_poly < 2; ++old_poly) {
            slash::asset::Assets assets{files.source()};
            slash::world::ComponentRegistry components;
            slash::world::World world(components);
            slash::world::register_builtin_components(components);
            audio::Settings cfg;
            cfg.mix_rate = kRate;
            audio::install(world, assets, cfg);
            const auto ent = world.create("swap_child_sync").value();
            auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
            player.stream = old_poly != 0 ? "poly_a.audio.json" : "a.wav";
            player.playing = true;
            player.max_polyphony = 2;
            world.step(1.0 / 60.0);
            auto* old_pb = audio::stream_playback(world, ent);
            REQUIRE(old_pb != nullptr);

            player.stream = "poly_b.audio.json";
            REQUIRE(audio::play_stream(world, ent, "b.wav", 0.0, 0.0F, 1.0F).ok());
            world.step(1.0 / 60.0);
            const auto info = audio::players(world);
            REQUIRE(info.size() == 1);
            CHECK(info[0].stream == "poly_b.audio.json");
            CHECK(info[0].voices == 1);
            REQUIRE(info[0].polyphonic.has_value());
            CHECK(info[0].polyphonic->playing == 1);
            CHECK(audio::stream_playback(world, ent) != old_pb);

            world.step(1.0 / 60.0);
            const auto info2 = audio::players(world);
            REQUIRE(info2.size() == 1);
            CHECK(info2[0].stream == "poly_b.audio.json");
            REQUIRE(info2[0].polyphonic.has_value());
            CHECK(info2[0].polyphonic->playing == 1);
        }

        for (int old_poly = 0; old_poly < 2; ++old_poly) {
            slash::asset::Assets assets{files.source()};
            slash::world::ComponentRegistry components;
            slash::world::World world(components);
            slash::world::register_builtin_components(components);
            audio::Settings cfg;
            cfg.mix_rate = kRate;
            audio::install(world, assets, cfg);
            auto* srv = audio::server(world);
            REQUIRE(srv != nullptr);
            REQUIRE(srv->set_real_time(true));
            const auto ent = world.create("swap_child_sat").value();
            auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
            player.stream = old_poly != 0 ? "poly_a.audio.json" : "a.wav";
            player.playing = true;
            player.max_polyphony = 2;
            world.step(1.0 / 60.0);
            const auto tone = make_tone_stream(4096, 0.01F, true);
            for (std::size_t i = 1; i < audio::Server::kMaxVoices; ++i) {
                REQUIRE(srv->start(tone->instantiate(kRate, static_cast<std::uint32_t>(i + 1)),
                                   "Master", {Frame{0.01F, 0.01F}}, 0.0, 1.0F, true) != 0);
            }

            player.stream = "poly_b.audio.json";
            REQUIRE(audio::play_stream(world, ent, "b.wav", 0.0, 0.0F, 1.0F).ok());
            world.step(1.0 / 60.0);
            const auto info = audio::players(world);
            REQUIRE(info.size() == 1);
            CHECK(info[0].stream == (old_poly != 0 ? "poly_a.audio.json" : "a.wav"));
            if (old_poly != 0) {
                REQUIRE(info[0].polyphonic.has_value());
                CHECK(info[0].polyphonic->playing == 0);
            }
            REQUIRE(srv->set_real_time(false));
        }
    }

    SUBCASE("restore retry only replays failed fields and does not overwrite accepted volume") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        auto* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        REQUIRE(srv->set_real_time(true));

        audio::Snapshot snap = audio::save(world);
        REQUIRE(!snap.buses.empty());
        const float initial_vol = srv->layout().buses[0].volume_db;
        snap.buses[0].volume_db = -6.0F;
        snap.buses[0].mute = true;
        for (int i = 0; i < 4096; ++i) {
            REQUIRE(srv->set_bus_solo(0, (i % 2) == 0));
        }
        audio::restore(world, snap);
        CHECK(srv->layout().buses[0].volume_db == doctest::Approx(initial_vol));
        CHECK(!srv->layout().buses[0].mute);
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
        for (int i = 0; i < 20; ++i) {
            srv->mix_realtime(out);
        }
        REQUIRE(srv->set_bus_volume_db(0, -1.5F));
        world.step(1.0 / 60.0);
        CHECK(srv->layout().buses[0].volume_db == doctest::Approx(-1.5F));
        CHECK(srv->layout().buses[0].mute);

        for (int i = 0; i < 20; ++i) {
            srv->mix_realtime(out);
        }
        audio::BusLayout alt = audio::default_bus_layout();
        alt.buses[0].mute = true;
        alt.buses[0].volume_db = -3.0F;
        const float before_restore2 = srv->layout().buses[0].volume_db;
        for (int i = 0; i < 4096; ++i) {
            REQUIRE(srv->set_bus_solo(0, (i % 2) == 0));
        }
        audio::Snapshot snap2 = audio::save(world);
        snap2.buses[0].volume_db = -12.0F;
        snap2.buses[0].mute = false;
        audio::restore(world, snap2);
        CHECK(srv->layout().buses[0].volume_db == doctest::Approx(before_restore2));
        CHECK(srv->layout().buses[0].mute);
        for (int i = 0; i < 20; ++i) {
            srv->mix_realtime(out);
        }
        REQUIRE(srv->set_layout(alt));
        world.step(1.0 / 60.0);
        CHECK(srv->layout().buses[0].volume_db == doctest::Approx(-3.0F));
        CHECK(srv->layout().buses[0].mute);
        REQUIRE(srv->set_real_time(false));
    }

    SUBCASE("repeated discarded synchronous monophonic plays keep pending clip metadata at zero") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        const auto ent = world.create("mono_player").value();
        auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
        player.stream = "mono_pl.audio.json";
        player.playing = true;
        for (int i = 0; i < 16; ++i) {
            audio::play(world, ent, 0.0);
            audio::play(world, ent, 0.0);
            world.step(1.0 / 60.0);
        }
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(*audio::server(world)) ==
              0);
    }

    SUBCASE("1025 RT playlist completions across two pumps deliver all clip changes") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        auto* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        REQUIRE(srv->set_real_time(true));

        std::size_t clip_events = 0;
        std::size_t finished_events = 0;
        world.set_event_listener([&](const slash::world::Event& ev) {
            if (ev.kind == "clip_changed") {
                ++clip_events;
            } else if (ev.kind == "finished") {
                ++finished_events;
            }
        });

        constexpr int kPlayers = 64;
        std::vector<entt::entity> ents;
        ents.reserve(kPlayers);
        for (int i = 0; i < kPlayers; ++i) {
            const auto e = world.create("p" + std::to_string(i)).value();
            auto& p = world.ecs().emplace<slash::world::SoundPlayer>(e);
            p.stream = "mono_pl.audio.json";
            p.playing = true;
            ents.push_back(e);
        }
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
        for (int round = 0; round < 17; ++round) {
            for (const entt::entity e : ents) {
                world.ecs().get<slash::world::SoundPlayer>(e).playing = true;
            }
            world.step(1.0 / 60.0);
            for (int m = 0; m < 4; ++m) {
                srv->mix_realtime(out);
            }
            world.step(1.0 / 60.0);
        }
        CHECK(finished_events >= static_cast<std::size_t>(kPlayers * 16));
        CHECK(clip_events >= static_cast<std::size_t>(kPlayers * 16));
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(*srv) == 0);

        const std::size_t clips_before = clip_events;
        const std::size_t finished_before = finished_events;
        audio::StreamFile raw_cfg;
        raw_cfg.kind = audio::StreamFile::Kind::Playlist;
        raw_cfg.loop = false;
        raw_cfg.fade_time = 0.0F;
        raw_cfg.streams = {{.stream = "r1"}};
        const auto raw_pl = audio::playlist_stream({make_tone_stream(64, 0.2F, false)}, raw_cfg);
        world.ecs().get<slash::world::SoundPlayer>(ents.front()).playing = true;
        world.step(1.0 / 60.0);
        for (int m = 0; m < 4; ++m) {
            srv->mix_realtime(out);
        }
        for (int i = 0; i < 1024; ++i) {
            const auto rid =
                srv->start(raw_pl->instantiate(kRate, static_cast<std::uint32_t>(i + 1)), "Master",
                           {Frame{0.1F, 0.1F}}, 0.0, 1.0F);
            REQUIRE(rid != 0);
            srv->mix_realtime(out);
            srv->mix_realtime(out);
            if ((i % 32) == 31) {
                srv->pump_events();
            }
        }
        world.step(1.0 / 60.0);
        CHECK(clip_events == clips_before + 2);
        CHECK(finished_events == finished_before + 1);
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(*srv) == 1024);
        REQUIRE(srv->set_real_time(false));
    }

    SUBCASE("single tick 1024+1 completions across two pumps preserve per-owner order") {
        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        cfg.enable_input = true;
        audio::install(world, assets, cfg);
        auto* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        REQUIRE(srv->set_real_time(true));

        std::map<std::string, std::vector<std::string>, std::less<>> per_owner;
        world.set_event_listener([&](const slash::world::Event& ev) {
            if (ev.kind == "clip_changed") {
                const auto* clip_val = ev.data.find("clip");
                const std::string clip_name =
                    (clip_val != nullptr && clip_val->is_string()) ? clip_val->as_string() : "";
                per_owner[ev.id].push_back("clip:" + clip_name);
            } else if (ev.kind == "finished") {
                per_owner[ev.id].push_back("finished");
            }
        });

        constexpr int kFirstBatch = 1024;
        for (int i = 0; i < kFirstBatch; ++i) {
            const auto e = world.create("owner_" + std::to_string(i)).value();
            auto& p = world.ecs().emplace<slash::world::SoundPlayer>(e);
            p.stream = "mono_pl.audio.json";
            p.playing = true;
        }
        world.step(1.0 / 60.0);
        REQUIRE(srv->set_input_active(true));
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
        for (int i = 0; i < 6; ++i) {
            srv->mix_realtime(out);
        }

        const auto last_e = world.create("owner_1024").value();
        auto& last_p = world.ecs().emplace<slash::world::SoundPlayer>(last_e);
        last_p.stream = "mono_pl.audio.json";
        last_p.playing = true;

        struct Pump2TriggerDevice final : audio::InputDevice {
            audio::Server& server;
            std::vector<Frame>& buf;
            bool armed = true;
            Pump2TriggerDevice(audio::Server& s, std::vector<Frame>& b) : server(s), buf(b) {}
            slash::Result<void> start(int) override { return {}; }
            void stop() override {}
            void read(std::span<Frame> frames) override {
                std::fill(frames.begin(), frames.end(), Frame{});
                if (armed) {
                    armed = false;
                    server.mix_realtime(buf);
                    server.mix_realtime(buf);
                }
            }
            [[nodiscard]] std::string name() const override { return "pump2_trigger"; }
        } trigger_dev{*srv, out};
        struct InputDeviceGuard {
            slash::world::World& w;
            ~InputDeviceGuard() noexcept { audio::set_input_device(w, nullptr); }
        } const idguard{world};
        audio::set_input_device(world, &trigger_dev);

        world.step(1.0 / 60.0);
        CHECK(!trigger_dev.armed);
        REQUIRE(per_owner.size() == 1025);
        const std::vector<std::string> expected{"clip:short.wav", "finished", "clip:"};
        for (int i = 0; i < 1025; ++i) {
            const std::string owner_id = "owner_" + std::to_string(i);
            const auto it = per_owner.find(owner_id);
            REQUIRE(it != per_owner.end());
            CHECK(it->second == expected);
        }
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(*srv) == 0);
        REQUIRE(srv->set_real_time(false));
    }

    SUBCASE("retained ID blocks wrap reuse until release and replay survives wrap") {
        audio::Server srv_direct(kRate);
        REQUIRE(srv_direct.set_real_time(true));
        audio::StreamFile raw_cfg;
        raw_cfg.kind = audio::StreamFile::Kind::Playlist;
        raw_cfg.loop = false;
        raw_cfg.fade_time = 0.0F;
        raw_cfg.streams = {{.stream = "r1"}};
        const auto raw_pl = audio::playlist_stream({make_tone_stream(64, 0.2F, false)}, raw_cfg);
        const auto id_x = srv_direct.start(raw_pl->instantiate(kRate, 1), "Master",
                                           {Frame{0.1F, 0.1F}}, 0.0, 1.0F);
        REQUIRE(id_x != 0);
        srv_direct.retain_clip_changes(id_x);
        std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
        srv_direct.mix_realtime(out);
        srv_direct.mix_realtime(out);
        srv_direct.pump_events();
        std::vector<audio::ClipChange> drained;
        srv_direct.take_clip_changes(id_x, drained);
        CHECK(!drained.empty());
        CHECK(audio::detail::server_pending_clip_order_size_for_testing(srv_direct) == 0);

        audio::detail::set_server_next_id_for_testing(srv_direct, id_x);
        const auto id_next = srv_direct.start(raw_pl->instantiate(kRate, 2), "Master",
                                              {Frame{0.1F, 0.1F}}, 0.0, 1.0F);
        REQUIRE(id_next != 0);
        CHECK(id_next != id_x);
        srv_direct.release_retained_id(id_x);
        audio::detail::set_server_next_id_for_testing(srv_direct, id_x);
        const auto id_reused = srv_direct.start(raw_pl->instantiate(kRate, 3), "Master",
                                                {Frame{0.1F, 0.1F}}, 0.0, 1.0F);
        CHECK(id_reused == id_x);
        REQUIRE(srv_direct.set_real_time(false));

        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        auto* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        REQUIRE(srv->set_real_time(true));
        std::vector<std::string> replay_events;
        world.set_event_listener([&](const slash::world::Event& ev) {
            if (ev.id != "wrap_replay") {
                return;
            }
            if (ev.kind == "clip_changed") {
                const auto* clip_val = ev.data.find("clip");
                const std::string clip_name =
                    (clip_val != nullptr && clip_val->is_string()) ? clip_val->as_string() : "";
                replay_events.push_back("clip:" + clip_name);
            } else if (ev.kind == "finished") {
                replay_events.push_back("finished");
            }
        });
        const auto ent = world.create("wrap_replay").value();
        auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
        player.stream = "mono_pl.audio.json";
        player.playing = true;
        world.step(1.0 / 60.0);
        REQUIRE(audio::players(world)[0].voices == 1);
        replay_events.clear();
        srv->mix_realtime(out);
        srv->mix_realtime(out);
        audio::detail::set_server_next_id_for_testing(*srv, 1);
        audio::play(world, ent, 0.0);
        world.step(1.0 / 60.0);
        CHECK(audio::players(world)[0].voices == 1);
        CHECK(player.playing);
        const std::vector<std::string> expected_replay{"clip:short.wav"};
        CHECK(replay_events == expected_replay);

        srv->mix_realtime(out);
        srv->mix_realtime(out);
        world.step(1.0 / 60.0);
        const std::vector<std::string> expected_end{"clip:short.wav", "finished", "clip:"};
        CHECK(replay_events == expected_end);

        replay_events.clear();
        audio::play(world, ent, 0.0);
        world.step(1.0 / 60.0);
        REQUIRE(audio::players(world)[0].voices == 1);
        replay_events.clear();
        srv->mix_realtime(out);
        srv->mix_realtime(out);
        audio::stop(world, ent);
        world.step(1.0 / 60.0);
        CHECK(audio::players(world)[0].voices == 0);
        CHECK(!player.playing);
        const std::vector<std::string> expected_stop{"clip:"};
        CHECK(replay_events == expected_stop);
        REQUIRE(srv->set_real_time(false));
    }

    SUBCASE("clip_changed listener changing mix rate suppresses stale entries and restarts") {
        const std::string long_clip = "second_long_clip_name_exceeding_32_characters_for_t4.wav";
        files.write(long_clip, make_wav(0.25F, 64));
        files.write("two_clip_pl.audio.json",
                    R"({"format":1,"playlist":[{"stream":"short.wav"},{"stream":")" + long_clip +
                        R"("}],"loop":false,"fade_time":0})");

        slash::asset::Assets assets{files.source()};
        slash::world::ComponentRegistry components;
        slash::world::World world(components);
        slash::world::register_builtin_components(components);
        audio::Settings cfg;
        cfg.mix_rate = kRate;
        audio::install(world, assets, cfg);
        REQUIRE(audio::server(world) != nullptr);

        const int next_rate = kRate == 48000 ? 44100 : 48000;
        bool trigger_reconfig = true;
        std::vector<std::string> events;
        world.set_event_listener([&](const slash::world::Event& ev) {
            if (ev.id != "t4_reconfig") {
                return;
            }
            if (ev.kind == "clip_changed") {
                const auto* clip_val = ev.data.find("clip");
                const std::string clip_name =
                    (clip_val != nullptr && clip_val->is_string()) ? clip_val->as_string() : "";
                events.push_back("clip:" + clip_name);
                if (trigger_reconfig) {
                    trigger_reconfig = false;
                    audio::Settings changed = cfg;
                    changed.mix_rate = next_rate;
                    audio::set_settings(world, changed);
                }
            } else if (ev.kind == "finished") {
                events.push_back("finished");
            }
        });

        const auto ent = world.create("t4_reconfig").value();
        auto& player = world.ecs().emplace<slash::world::SoundPlayer>(ent);
        player.stream = "two_clip_pl.audio.json";
        player.playing = true;
        world.step(1.0 / 60.0);

        CHECK(!trigger_reconfig);
        REQUIRE(audio::server(world) != nullptr);
        CHECK(audio::server(world)->mix_rate() == next_rate);
        const std::vector<std::string> expected_suppressed{"clip:short.wav"};
        CHECK(events == expected_suppressed);

        events.clear();
        audio::play(world, ent, 0.0);
        world.step(1.0 / 60.0);
        const std::vector<std::string> expected_restarted{"clip:short.wav", "clip:" + long_clip,
                                                          "finished", "clip:"};
        CHECK(events == expected_restarted);
    }
}

TEST_CASE("generator I8 Schedule A keeps staged audio without silent gap on active start") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;
    auto playback = audio::generator_stream(settings)->instantiate(kRate, 71);
    auto* gen = playback->generator();
    REQUIRE(gen != nullptr);
    const int full_cap = gen->frames_available();

    std::vector<Frame> seq(256);
    for (std::size_t i = 0; i < seq.size(); ++i) {
        const float v = static_cast<float>(i + 1);
        seq[i] = {v, -v};
    }
    playback->start(0.0);
    REQUIRE(gen->push_buffer(seq));

    std::vector<Frame> out1(128);
    REQUIRE(playback->mix(out1.data(), 1.0F, 128) == 128);
    REQUIRE(gen->frames_available() == full_cap - 128);

    struct MixHookState {
        StressGuard guard;
        std::atomic<bool> armed{true};
        std::atomic<bool> paused{false};
        std::atomic<bool> resume{false};
    } hook;
    struct MixHookGuard {
        ~MixHookGuard() noexcept {
            audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
        }
    };
    struct ResumeJoin {
        std::atomic<bool>& flag;
        std::thread& t;
        ~ResumeJoin() noexcept {
            flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };

    std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
    int mixed_ret = 0;
    std::thread mixer([&] {
        MixHookGuard const hguard;
        audio::detail::set_generator_mix_hook_for_testing(
            [](void* ctx, std::size_t) {
                auto* s = static_cast<MixHookState*>(ctx);
                if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                    s->paused.store(true, std::memory_order_release);
                    while (!s->resume.load(std::memory_order_acquire) && s->guard.keep_going()) {
                        std::this_thread::yield();
                    }
                }
            },
            &hook);
        mixed_ret = playback->mix(out2.data(), 1.0F, 128);
    });
    {
        ResumeJoin const rj{hook.resume, mixer};
        while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
            std::this_thread::yield();
        }
        REQUIRE(hook.paused.load(std::memory_order_acquire));
        playback->start(0.0);
    }
    REQUIRE(mixed_ret == 128);
    REQUIRE(hook.guard.ok());
    CHECK(gen->frames_available() == full_cap);

    std::vector<Frame> out3(130, Frame{9.0F, -9.0F});
    REQUIRE(playback->mix(out3.data(), 1.0F, 130) == 130);
    for (int i = 0; i < 130; ++i) {
        const float expected = static_cast<float>(127 + i);
        CHECK(out3[static_cast<std::size_t>(i)] == Frame{expected, -expected});
    }
}

TEST_CASE("generator I8 Schedule B preserves 1 A and all 127 B pushed before active start") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.02F;

    std::vector<Frame> b_frames(127);
    for (std::size_t i = 0; i < b_frames.size(); ++i) {
        const float v = static_cast<float>(i + 10);
        b_frames[i] = {v, -v};
    }

    struct HookState {
        StressGuard guard;
        std::atomic<bool> armed{true};
        std::atomic<bool> paused{false};
        std::atomic<bool> resume{false};
    };
    struct HookGuard {
        ~HookGuard() noexcept {
            audio::detail::set_generator_mix_hook_for_testing(nullptr, nullptr);
            audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
        }
    };
    struct ResumeJoin {
        std::atomic<bool>& flag;
        std::thread& t;
        ~ResumeJoin() noexcept {
            flag.store(true, std::memory_order_release);
            if (t.joinable()) {
                t.join();
            }
        }
    };

    for (const int use_stage8 : {0, 1}) {
        auto playback = audio::generator_stream(settings)->instantiate(
            kRate, static_cast<std::uint32_t>(81 + use_stage8));
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        const int full_cap = gen->frames_available();
        playback->start(0.0);
        REQUIRE(gen->push_frame({0.75F, -0.75F}));

        HookState hook;
        std::vector<Frame> out1(128, Frame{9.0F, -9.0F});
        int mixed_ret = 0;
        std::thread mixer([&] {
            HookGuard const hguard;
            if (use_stage8 == 0) {
                audio::detail::set_generator_mix_hook_for_testing(
                    [](void* ctx, std::size_t) {
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
            } else {
                audio::detail::set_generator_stage_hook_for_testing(
                    [](void* ctx, int stage) {
                        if (stage != 8) {
                            return;
                        }
                        auto* s = static_cast<HookState*>(ctx);
                        if (s->armed.exchange(false, std::memory_order_acq_rel)) {
                            s->paused.store(true, std::memory_order_release);
                            while (!s->resume.load(std::memory_order_acquire) &&
                                   s->guard.keep_going()) {
                                std::this_thread::yield();
                            }
                        }
                    },
                    &hook);
            }
            mixed_ret = playback->mix(out1.data(), 1.0F, 128);
        });
        {
            ResumeJoin const rj{hook.resume, mixer};
            while (!hook.paused.load(std::memory_order_acquire) && hook.guard.keep_going()) {
                std::this_thread::yield();
            }
            REQUIRE(hook.paused.load(std::memory_order_acquire));
            REQUIRE(gen->push_buffer(b_frames));
            playback->start(0.0);
        }
        REQUIRE(mixed_ret == 128);
        REQUIRE(hook.guard.ok());
        CHECK(gen->frames_available() == full_cap);

        std::vector<Frame> out2(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out2.data(), 1.0F, 128) == 128);
        CHECK(gen->frames_available() == full_cap);
        CHECK(out2[0] == Frame{});
        CHECK(out2[1] == Frame{});
        CHECK(out2[2] == Frame{0.75F, -0.75F});
        for (int i = 0; i < 125; ++i) {
            CHECK(out2[static_cast<std::size_t>(i + 3)] == b_frames[static_cast<std::size_t>(i)]);
        }

        std::vector<Frame> out3(128, Frame{9.0F, -9.0F});
        REQUIRE(playback->mix(out3.data(), 1.0F, 128) == 128);
        CHECK(out3[0] == b_frames[125]);
        CHECK(out3[1] == b_frames[126]);
        for (int i = 2; i < 128; ++i) {
            CHECK(out3[static_cast<std::size_t>(i)] == Frame{});
        }
    }
}

namespace {

std::string make_sine_wav(int rate, std::size_t frame_count, float freq = 440.0F) {
    std::vector<Frame> frames(frame_count);
    for (std::size_t i = 0; i < frame_count; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(rate);
        const float s = 0.4F * std::sin(2.0F * 3.14159265F * freq * t);
        frames[i] = {s, -0.75F * s};
    }
    return audio::encode_wav(frames, rate, 16, 1);
}

std::string make_test_mp3(std::size_t frame_count) {
    std::string out;
    out.reserve(frame_count * 417);
    for (std::size_t f = 0; f < frame_count; ++f) {
        std::array<std::uint8_t, 417> pkt{};
        pkt[0] = 0xFF;
        pkt[1] = 0xFB;
        pkt[2] = 0x90;
        pkt[3] = 0xC0;
        auto write_bits = [&](std::size_t& bit_pos, std::uint32_t value, int bits) {
            for (int b = bits - 1; b >= 0; --b) {
                const std::size_t byte_idx = 4 + (bit_pos >> 3U);
                const unsigned shift = 7U - static_cast<unsigned>(bit_pos & 7U);
                if (((value >> static_cast<unsigned>(b)) & 1U) != 0U) {
                    pkt[byte_idx] |= static_cast<std::uint8_t>(1U << shift);
                }
                ++bit_pos;
            }
        };
        std::size_t bit = 0;
        write_bits(bit, 0, 9);
        write_bits(bit, 0, 5);
        write_bits(bit, 0, 4);
        const auto gain = static_cast<std::uint32_t>(155 + (f % 16));
        for (int g = 0; g < 2; ++g) {
            write_bits(bit, 16, 12);
            write_bits(bit, 1, 9);
            write_bits(bit, gain, 8);
            write_bits(bit, 0, 4);
            write_bits(bit, 0, 1);
            write_bits(bit, 1, 5);
            write_bits(bit, 0, 5);
            write_bits(bit, 0, 5);
            write_bits(bit, 0, 4);
            write_bits(bit, 0, 3);
            write_bits(bit, 0, 1);
            write_bits(bit, 0, 1);
            write_bits(bit, 0, 1);
        }
        out.append(reinterpret_cast<const char*>(pkt.data()), pkt.size());
    }
    return out;
}

std::string make_test_ogg(int rate, std::size_t frame_count) {
    std::vector<float> stereo(frame_count * 2);
    for (std::size_t i = 0; i < frame_count; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(rate);
        const float s = 0.45F * std::sin(2.0F * 3.14159265F * 330.0F * t);
        stereo[i * 2] = s;
        stereo[i * 2 + 1] = -0.6F * s;
    }
    auto encoded = slash::soundtrack::encode_ogg(stereo, rate, 0.5, 11);
    REQUIRE(encoded.ok());
    return std::move(encoded).value();
}

std::vector<Frame> render_playback(const std::shared_ptr<const audio::Stream>& stream, int rate,
                                   double start_sec, std::size_t total_frames,
                                   std::size_t block = 512) {
    auto pb = stream->instantiate(rate, 1);
    pb->start(start_sec);
    std::vector<Frame> out(total_frames);
    std::size_t done = 0;
    while (done < total_frames) {
        const auto take = static_cast<int>(std::min(block, total_frames - done));
        const int mixed = pb->mix(out.data() + done, 1.0F, take);
        done += static_cast<std::size_t>(take);
        if (mixed < take) {
            break;
        }
    }
    return out;
}

}

TEST_CASE("StreamFile load_mode validates and parses cleanly") {
    const auto validate = [](std::string_view text) {
        auto parsed = json::parse(text);
        REQUIRE(parsed.ok());
        return audio::validate_stream_file(parsed.value());
    };
    CHECK(validate(R"({"format": 1, "source": "a.wav", "load_mode": "auto"})").empty());
    CHECK(validate(R"({"format": 1, "source": "a.wav", "load_mode": "memory"})").empty());
    CHECK(validate(R"({"format": 1, "source": "a.ogg", "load_mode": "stream"})").empty());
    CHECK_FALSE(validate(R"({"format": 1, "source": "a.wav", "load_mode": "disk"})").empty());
    CHECK_FALSE(
        validate(R"({"format": 1, "streams": [{"stream": "a.wav"}], "load_mode": "stream"})")
            .empty());

    auto doc = json::parse(R"({"format": 1, "source": "a.wav", "load_mode": "stream"})");
    REQUIRE(doc.ok());
    auto sf = audio::parse_stream_file(doc.value());
    REQUIRE(sf.ok());
    CHECK(sf.value().load_mode == audio::LoadMode::Stream);
    CHECK(audio::load_mode_name(audio::LoadMode::Auto) == "auto");
    CHECK(audio::load_mode_name(audio::LoadMode::Memory) == "memory");
    CHECK(audio::load_mode_name(audio::LoadMode::Stream) == "stream");

    auto def_doc = json::parse(R"({"format": 1, "source": "a.wav"})");
    REQUIRE(def_doc.ok());
    auto def_sf = audio::parse_stream_file(def_doc.value());
    REQUIRE(def_sf.ok());
    CHECK(def_sf.value().load_mode == audio::LoadMode::Auto);
}

TEST_CASE("disk streaming auto threshold, overrides, RAM footprint, and flac rejection") {
    const std::filesystem::path root = std::filesystem::absolute("slash_test_audio_stream");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root.string()).ok());

    const std::string big_wav = make_sine_wav(48000, 48000 * 12);
    REQUIRE(big_wav.size() > audio::kAutoStreamBytes);
    REQUIRE(slash::platform::write_file((root / "big.wav").string(), big_wav).ok());

    const std::string small_wav = make_sine_wav(48000, 4096);
    REQUIRE(small_wav.size() < audio::kAutoStreamBytes);
    REQUIRE(slash::platform::write_file((root / "small.wav").string(), small_wav).ok());

    REQUIRE(
        slash::platform::write_file((root / "big_mem.audio.json").string(),
                                    R"({"format": 1, "source": "big.wav", "load_mode": "memory"})")
            .ok());
    REQUIRE(slash::platform::write_file(
                (root / "small_stream.audio.json").string(),
                R"({"format": 1, "source": "small.wav", "load_mode": "stream"})")
                .ok());

    slash::asset::Assets assets(slash::asset::folder_source(root.string()));
    audio::add_asset_types(assets);

    auto auto_big = assets.load<audio::Sound>("big.wav");
    REQUIRE(auto_big.ok());
    CHECK(auto_big.value()->streamed);
    CHECK(auto_big.value()->samples.empty());
    CHECK(auto_big.value()->data.empty());
    CHECK(auto_big.value()->frames == 48000 * 12);
    CHECK(auto_big.value()->mix_rate == 48000);
    CHECK(auto_big.value()->channels == 2);

    auto mem_big = assets.load<audio::Sound>("big.wav::memory");
    REQUIRE(mem_big.ok());
    CHECK_FALSE(mem_big.value()->streamed);
    CHECK(mem_big.value()->samples.size() == 48000 * 12 * 2);

    auto auto_small = assets.load<audio::Sound>("small.wav");
    REQUIRE(auto_small.ok());
    CHECK_FALSE(auto_small.value()->streamed);
    CHECK(auto_small.value()->samples.size() == 4096 * 2);

    auto stream_small = assets.load<audio::Sound>("small.wav::stream");
    REQUIRE(stream_small.ok());
    CHECK(stream_small.value()->streamed);
    CHECK(stream_small.value()->samples.empty());

    std::size_t streamed_bytes = 0;
    std::size_t memory_bytes = 0;
    for (const auto& info : assets.list()) {
        if (info.path == "big.wav") {
            streamed_bytes = info.bytes;
        } else if (info.path == "big.wav::memory") {
            memory_bytes = info.bytes;
        }
    }
    CHECK(streamed_bytes < 1024);
    CHECK(memory_bytes > 4 * 1024 * 1024);

    auto loaded_mem = audio::load_stream(assets, "big_mem.audio.json");
    REQUIRE(loaded_mem.ok());
    REQUIRE(loaded_mem.value().sounds.size() == 1);
    CHECK_FALSE(loaded_mem.value().sounds[0]->streamed);

    auto loaded_stream = audio::load_stream(assets, "small_stream.audio.json");
    REQUIRE(loaded_stream.ok());
    REQUIRE(loaded_stream.value().sounds.size() == 1);
    CHECK(loaded_stream.value().sounds[0]->streamed);

    auto flac_mem = slash::platform::ReadStream::open_memory("fLaC0123456789");
    REQUIRE(flac_mem.ok());
    auto flac_res = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(flac_mem).value()), "x.flac");
    CHECK_FALSE(flac_res.ok());
    CHECK(flac_res.error().message == "\"x.flac\" is not a .wav, .ogg or .mp3 file");

    std::filesystem::remove_all(root);
}

TEST_CASE(
    "disk streaming WAV, OGG, and MP3 match in-memory playback with seek, loop, and hot reload") {
    constexpr int kSampleRate = 44100;
    const std::filesystem::path root = std::filesystem::absolute("slash_test_audio_parity");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root.string()).ok());

    const std::string wav_bytes = make_sine_wav(kSampleRate, 22050, 440.0F);
    const std::string ogg_bytes = make_test_ogg(kSampleRate, 22050);
    const std::string mp3_bytes = make_test_mp3(24);

    REQUIRE(slash::platform::write_file((root / "tone.wav").string(), wav_bytes).ok());
    REQUIRE(slash::platform::write_file((root / "tone.ogg").string(), ogg_bytes).ok());
    REQUIRE(slash::platform::write_file((root / "tone.mp3").string(), mp3_bytes).ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_wav.audio.json").string(),
            R"({"format": 1, "source": "tone.wav", "load_mode": "stream", "loop_mode": "forward", "loop_begin": 1000, "loop_end": 5000})")
            .ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_wav_mem.audio.json").string(),
            R"({"format": 1, "source": "tone.wav", "load_mode": "memory", "loop_mode": "forward", "loop_begin": 1000, "loop_end": 5000})")
            .ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_ogg.audio.json").string(),
            R"({"format": 1, "source": "tone.ogg", "load_mode": "stream", "loop": true, "loop_offset": 0.05})")
            .ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_ogg_mem.audio.json").string(),
            R"({"format": 1, "source": "tone.ogg", "load_mode": "memory", "loop": true, "loop_offset": 0.05})")
            .ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_mp3.audio.json").string(),
            R"({"format": 1, "source": "tone.mp3", "load_mode": "stream", "loop": true, "loop_offset": 0.05})")
            .ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop_mp3_mem.audio.json").string(),
            R"({"format": 1, "source": "tone.mp3", "load_mode": "memory", "loop": true, "loop_offset": 0.05})")
            .ok());

    slash::asset::Assets assets(slash::asset::folder_source(root.string()));
    audio::add_asset_types(assets);

    const auto check_parity = [&](const std::string& file, double seek_sec, std::size_t frames) {
        auto mem = assets.load<audio::Sound>(file + "::memory");
        auto str = assets.load<audio::Sound>(file + "::stream");
        REQUIRE(mem.ok());
        REQUIRE(str.ok());
        CHECK_FALSE(mem.value()->streamed);
        CHECK(str.value()->streamed);
        CHECK(mem.value()->frames == str.value()->frames);
        CHECK(mem.value()->mix_rate == str.value()->mix_rate);
        CHECK(mem.value()->channels == str.value()->channels);

        const auto a = render_playback(audio::sound_stream(mem.value().share()), kSampleRate,
                                       seek_sec, frames);
        const auto b = render_playback(audio::sound_stream(str.value().share()), kSampleRate,
                                       seek_sec, frames);
        REQUIRE(a.size() == b.size());
        bool any_nonzero = false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].left != 0.0F || a[i].right != 0.0F) {
                any_nonzero = true;
            }
            CHECK(a[i].left == doctest::Approx(b[i].left).epsilon(1e-6));
            CHECK(a[i].right == doctest::Approx(b[i].right).epsilon(1e-6));
        }
        CHECK(any_nonzero);
    };

    check_parity("tone.wav", 0.0, 12000);
    check_parity("tone.wav", 0.12, 8000);
    check_parity("tone.ogg", 0.0, 12000);
    check_parity("tone.ogg", 0.12, 8000);
    check_parity("tone.mp3", 0.0, 12000);
    check_parity("tone.mp3", 0.1, 8000);

    for (const auto& [s_json, m_json, len] :
         std::vector<std::tuple<std::string, std::string, std::size_t>>{
             {"loop_wav.audio.json", "loop_wav_mem.audio.json", 12000},
             {"loop_ogg.audio.json", "loop_ogg_mem.audio.json", 32000},
             {"loop_mp3.audio.json", "loop_mp3_mem.audio.json", 38000},
         }) {
        auto s_loaded = audio::load_stream(assets, s_json);
        auto m_loaded = audio::load_stream(assets, m_json);
        REQUIRE(s_loaded.ok());
        REQUIRE(m_loaded.ok());
        const auto a = render_playback(m_loaded.value().stream, kSampleRate, 0.0, len);
        const auto b = render_playback(s_loaded.value().stream, kSampleRate, 0.0, len);
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(a[i].left == doctest::Approx(b[i].left).epsilon(1e-5));
            CHECK(a[i].right == doctest::Approx(b[i].right).epsilon(1e-5));
        }
    }

    auto watched = audio::load_stream(assets, "loop_wav.audio.json");
    REQUIRE(watched.ok());
    CHECK_FALSE(watched.value().stale());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const std::string updated_wav = make_sine_wav(kSampleRate, 26000, 660.0F);
    REQUIRE(slash::platform::write_file((root / "tone.wav").string(), updated_wav).ok());
    const auto changes = assets.poll();
    CHECK_FALSE(changes.empty());
    CHECK(watched.value().stale());
    auto reloaded = audio::load_stream(assets, "loop_wav.audio.json");
    REQUIRE(reloaded.ok());
    CHECK(reloaded.value().sounds[0]->frames == 26000);

    std::filesystem::remove_all(root);
}

TEST_CASE("streamed WAV, OGG, and MP3 allocate zero heap memory on mix_realtime and pass TSan") {
    constexpr int kSampleRate = 44100;
    const std::filesystem::path root = std::filesystem::absolute("slash_test_audio_stream_rt");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root.string()).ok());

    REQUIRE(slash::platform::write_file((root / "music.wav").string(),
                                        make_sine_wav(kSampleRate, kSampleRate * 2, 440.0F))
                .ok());
    REQUIRE(slash::platform::write_file((root / "music.ogg").string(),
                                        make_test_ogg(kSampleRate, kSampleRate * 2))
                .ok());
    REQUIRE(slash::platform::write_file((root / "music.mp3").string(), make_test_mp3(80)).ok());

    slash::asset::Assets assets(slash::asset::folder_source(root.string()));
    audio::add_asset_types(assets);

    auto wav_s = assets.load<audio::Sound>("music.wav::stream");
    auto ogg_s = assets.load<audio::Sound>("music.ogg::stream");
    auto mp3_s = assets.load<audio::Sound>("music.mp3::stream");
    REQUIRE(wav_s.ok());
    REQUIRE(ogg_s.ok());
    REQUIRE(mp3_s.ok());

    audio::StreamFile loop_wav;
    loop_wav.loop_mode = audio::LoopMode::Forward;
    loop_wav.loop_begin = 0;
    loop_wav.loop_end = wav_s.value()->frames;
    audio::StreamFile loop_cmp;
    loop_cmp.loop = true;
    loop_cmp.loop_offset = 0.0;

    audio::Server server(kSampleRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);

    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto v_wav = server.start(
        audio::sound_stream(wav_s.value().share(), loop_wav)->instantiate(kSampleRate, 1), "Master",
        unity, 0.0, 1.0F);
    const auto v_ogg = server.start(
        audio::sound_stream(ogg_s.value().share(), loop_cmp)->instantiate(kSampleRate, 2), "Master",
        unity, 0.0, 1.0F);
    const auto v_mp3 = server.start(
        audio::sound_stream(mp3_s.value().share(), loop_cmp)->instantiate(kSampleRate, 3), "Master",
        unity, 0.0, 1.0F);
    REQUIRE(v_wav != 0);
    REQUIRE(v_ogg != 0);
    REQUIRE(v_mp3 != 0);

    std::atomic<bool> stop_audio{false};
    std::atomic<bool> saw_nonzero{false};
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::atomic<std::size_t> allocs{0};
    std::atomic<std::size_t> frees{0};
#endif
    std::thread audio_thread([&] {
        std::vector<Frame> buf(512);
        bool warmed = false;
        while (!stop_audio.load(std::memory_order_acquire)) {
            if (!warmed) {
                static_cast<void>(server.mix_realtime_chunk(token, buf));
                warmed = true;
                continue;
            }
#ifdef SLASH_TEST_COUNT_ALLOCS
            AllocScope const scope;
            static_cast<void>(server.mix_realtime_chunk(token, buf));
            allocs.fetch_add(g_alloc_count, std::memory_order_relaxed);
            frees.fetch_add(g_free_count, std::memory_order_relaxed);
#else
            static_cast<void>(server.mix_realtime_chunk(token, buf));
#endif
            for (const Frame& f : buf) {
                if (f.left != 0.0F || f.right != 0.0F) {
                    saw_nonzero.store(true, std::memory_order_relaxed);
                    break;
                }
            }
            std::this_thread::yield();
        }
    });

    for (int i = 0; i < 40; ++i) {
        if (auto* pb = server.playback(v_wav); pb != nullptr && (i % 7 == 0)) {
            pb->start(static_cast<double>(i % 3) * 0.25);
        }
        if (auto* pb = server.playback(v_ogg); pb != nullptr && (i % 9 == 0)) {
            pb->start(static_cast<double>(i % 3) * 0.2);
        }
        if (auto* pb = server.playback(v_mp3); pb != nullptr && (i % 11 == 0)) {
            pb->start(static_cast<double>(i % 2) * 0.15);
        }
        server.pump_events();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    stop_audio.store(true, std::memory_order_release);
    audio_thread.join();
    CHECK(server.stop(v_wav));
    CHECK(server.stop(v_ogg));
    CHECK(server.stop(v_mp3));
    server.pump_events();
    REQUIRE(server.unbind_consumer(token));

    CHECK(saw_nonzero.load(std::memory_order_relaxed));
#ifdef SLASH_TEST_COUNT_ALLOCS
    CHECK(allocs.load(std::memory_order_relaxed) == 0);
    CHECK(frees.load(std::memory_order_relaxed) == 0);
#endif

    std::filesystem::remove_all(root);
}

TEST_CASE("C1: with_texture_forms preserves FileSource open and avoids whole-file reads") {
    const std::filesystem::path root = std::filesystem::absolute("slash_test_audio_c1");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root.string()).ok());
    REQUIRE(
        slash::platform::write_file((root / "big.wav").string(), make_sine_wav(48000, 48000 * 12))
            .ok());
    REQUIRE(slash::platform::write_file((root / "small.wav").string(), make_sine_wav(48000, 2048))
                .ok());
    REQUIRE(slash::platform::write_file(
                (root / "small_stream.audio.json").string(),
                R"({"format": 1, "source": "small.wav", "load_mode": "stream"})")
                .ok());

    auto base = slash::asset::folder_source(root.string());
    int whole_reads = 0;
    int stream_opens = 0;
    slash::asset::FileSource counted{
        .read =
            [&](std::string_view path) {
                ++whole_reads;
                return base.read(path);
            },
        .stamp = base.stamp,
        .open =
            [&](std::string_view path) {
                ++stream_opens;
                return base.open(path);
            },
        .source_bytes = base.source_bytes,
    };
    auto wrapped = slash::canvas::with_texture_forms(
        counted, [](slash::render::TextureFormat) { return false; });
    REQUIRE(wrapped.open);
    slash::asset::Assets assets(wrapped);
    audio::add_asset_types(assets);

    auto big = assets.load<audio::Sound>("big.wav");
    REQUIRE(big.ok());
    CHECK(big.value()->streamed);
    CHECK(whole_reads == 0);
    CHECK(stream_opens > 0);

    auto small_s = audio::load_stream(assets, "small_stream.audio.json");
    REQUIRE(small_s.ok());
    REQUIRE(small_s.value().sounds.size() == 1);
    CHECK(small_s.value().sounds[0]->streamed);
    CHECK(whole_reads == 1);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    REQUIRE(slash::platform::write_file((root / "small.wav").string(), make_sine_wav(48000, 3072))
                .ok());
    const int reads_before_poll = whole_reads;
    const int opens_before_poll = stream_opens;
    CHECK_FALSE(assets.poll().empty());
    CHECK(whole_reads == reads_before_poll);
    CHECK(stream_opens > opens_before_poll);

    slash::asset::FileSource no_open{.read = base.read, .stamp = base.stamp, .open = nullptr};
    auto wrapped_no_open = slash::canvas::with_texture_forms(
        no_open, [](slash::render::TextureFormat) { return false; });
    CHECK_FALSE(wrapped_no_open.open);

    std::filesystem::remove_all(root);
}

TEST_CASE("C2: composite voices perform zero opener calls or allocations from first RT callback") {
    constexpr int kTestRate = 48000;
    const std::string wav_bytes = make_sine_wav(kTestRate, 24000, 330.0F);
    std::atomic<int> open_calls{0};
    thread_local bool on_rt_thread = false;
    std::atomic<int> rt_open_calls{0};
    auto make_sound = [&] {
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = kTestRate;
        s->channels = 2;
        s->frames = 24000;
        s->file_bytes = wav_bytes.size();
        s->streamed = true;
        s->open_stream =
            [&open_calls, &rt_open_calls,
             wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            open_calls.fetch_add(1, std::memory_order_relaxed);
            if (on_rt_thread) {
                rt_open_calls.fetch_add(1, std::memory_order_relaxed);
            }
            auto mem = slash::platform::ReadStream::open_memory(wav_bytes);
            if (!mem) {
                return mem.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(mem).value());
        };
        return s;
    };

    const auto snd = make_sound();
    audio::StreamFile loop_sf;
    loop_sf.loop_mode = audio::LoopMode::Forward;
    loop_sf.loop_begin = 0;
    loop_sf.loop_end = snd->frames;
    const auto stream_a = audio::sound_stream(snd, loop_sf);

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};

    audio::StreamFile poly_sf;
    poly_sf.kind = audio::StreamFile::Kind::Polyphonic;
    poly_sf.polyphony = 4;
    const auto poly_id = server.start(audio::polyphonic_stream(poly_sf)->instantiate(kTestRate, 1),
                                      "Master", unity, 0.0, 1.0F);
    REQUIRE(poly_id != 0);
    if (auto* pb = server.playback(poly_id); pb != nullptr && pb->polyphonic() != nullptr) {
        CHECK(pb->polyphonic()->play_stream(stream_a, 0.0, 0.0F, 1.0F) !=
              audio::PolyphonicPlayback::kInvalidId);
    }

    audio::StreamFile rand_sf;
    rand_sf.kind = audio::StreamFile::Kind::Randomizer;
    const auto rand_id = server.start(
        audio::randomizer_stream({{stream_a, 1.0F}}, rand_sf)->instantiate(kTestRate, 2), "Master",
        unity, 0.0, 1.0F);
    REQUIRE(rand_id != 0);

    audio::StreamFile pl_sf;
    pl_sf.kind = audio::StreamFile::Kind::Playlist;
    pl_sf.loop = true;
    pl_sf.streams = {{"a"}, {"b"}};
    const auto pl_id =
        server.start(audio::playlist_stream({stream_a, stream_a}, pl_sf)->instantiate(kTestRate, 3),
                     "Master", unity, 0.0, 1.0F);
    REQUIRE(pl_id != 0);

    audio::StreamFile sync_sf;
    sync_sf.kind = audio::StreamFile::Kind::Synchronized;
    sync_sf.streams = {{"a", 1.0F, 0.0F}};
    const auto sync_id =
        server.start(audio::synchronized_stream({stream_a}, sync_sf)->instantiate(kTestRate, 4),
                     "Master", unity, 0.0, 1.0F);
    REQUIRE(sync_id != 0);

    audio::StreamFile inter_sf;
    inter_sf.kind = audio::StreamFile::Kind::Interactive;
    inter_sf.clips = {{"c0", "a"}, {"c1", "b"}};
    inter_sf.transitions = {{0, 1, audio::TransitionFrom::Immediate, audio::TransitionTo::Start,
                             audio::FadeMode::Cross, 0.5F, -1, false}};
    inter_sf.initial_clip = 0;
    const auto inter_id = server.start(
        audio::interactive_stream({stream_a, stream_a}, inter_sf)->instantiate(kTestRate, 5),
        "Master", unity, 0.0, 1.0F);
    REQUIRE(inter_id != 0);
    if (auto* pb = server.playback(inter_id); pb != nullptr) {
        pb->set_parameter("switch_to_clip", json::Value("c1"));
    }

    const auto graph_json = parse_json(R"({
        "length": 0,
        "nodes": {"wave": {"type": "wave", "stream": "a.wav", "loop": true}},
        "output": "wave"
    })");
    auto graph = std::make_shared<audio::SoundGraph>(audio::parse_sound_graph(graph_json));
    const auto graph_id =
        server.start(audio::graph_stream(graph, {stream_a})->instantiate(kTestRate, 6), "Master",
                     unity, 0.0, 1.0F);
    REQUIRE(graph_id != 0);

    std::vector<Frame> buf(512);
    on_rt_thread = true;
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::size_t rt_allocs = 0;
    std::size_t rt_frees = 0;
    {
        AllocScope const scope;
        static_cast<void>(server.mix_realtime_chunk(token, buf));
        rt_allocs += g_alloc_count;
        rt_frees += g_free_count;
    }
    on_rt_thread = false;
    CHECK(rt_allocs == 0);
    CHECK(rt_frees == 0);
#else
    static_cast<void>(server.mix_realtime_chunk(token, buf));
    on_rt_thread = false;
#endif
    CHECK(rt_open_calls.load(std::memory_order_acquire) == 0);
    CHECK(open_calls.load(std::memory_order_acquire) >= 0);

    REQUIRE(server.unbind_consumer(token));
}

TEST_CASE("C3: Server mode switch keeps RT lock-free and restores sync beyond ring capacity") {
    constexpr int kTestRate = 48000;
    const std::string wav_bytes = make_sine_wav(kTestRate, 60000, 440.0F);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = 60000;
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto mem = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!mem) {
            return mem.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(mem).value());
    };
    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.0, 1.0F);
    REQUIRE(id != 0);

    std::vector<Frame> chunk(512);
    server.mix(chunk);

    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::detail::set_stream_pool_running_for_testing(server, false);
    std::size_t mixed_total = 0;
    bool saw_after_ring = false;
    while (mixed_total < 40000) {
        server.pump_streams();
        static_cast<void>(server.mix_realtime_chunk(token, chunk));
        mixed_total += chunk.size();
        if (mixed_total > 33000) {
            for (const Frame& f : chunk) {
                if (std::fabs(f.left) > 1e-4F) {
                    saw_after_ring = true;
                    break;
                }
            }
        }
    }
    CHECK(saw_after_ring);

    REQUIRE(server.unbind_consumer(token));
    bool saw_sync_tail = false;
    for (int i = 0; i < 30; ++i) {
        server.mix(chunk);
        for (const Frame& f : chunk) {
            if (std::fabs(f.left) > 1e-4F) {
                saw_sync_tail = true;
            }
        }
    }
    CHECK(saw_sync_tail);
}

TEST_CASE("C4: compressed beat-loop seek far beyond beat boundary does bounded O(1) work") {
    constexpr int kTestRate = 48000;
    const std::string mp3_bytes = make_test_mp3(2700);
    auto mem = slash::platform::ReadStream::open_memory(mp3_bytes);
    REQUIRE(mem.ok());
    auto probed = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(mem).value()), "long.mp3");
    REQUIRE(probed.ok());
    auto snd = std::make_shared<audio::Sound>(std::move(probed).value());
    REQUIRE(snd->length() > 60.0);
    snd->open_stream =
        [mp3_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(mp3_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::StreamFile sf;
    sf.loop = true;
    sf.bpm = 120.0;
    sf.beat_count = 1;
    sf.loop_offset = 0.49999;

    auto pb = audio::sound_stream(snd, sf)->instantiate(kTestRate, 1);
    pb->start(60.0);
    std::vector<Frame> out(128);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(pb->mix(out.data(), 1.0F, 128) == 128);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    CHECK(ms < 100);
    const int wraps_far = pb->loop_count();
    CHECK(wraps_far <= 128);
    CHECK(wraps_far >= 1);

    pb->start(0.1);
    CHECK(pb->mix(out.data(), 1.0F, 128) == 128);
    CHECK(pb->loop_count() == 0);

    pb->start(0.5);
    CHECK(pb->mix(out.data(), 1.0F, 128) == 128);
    CHECK(pb->loop_count() == wraps_far);
}

TEST_CASE("I8: staged prefix replay (131-frame pull) and overlapping loss schedules") {
    constexpr int kTestRate = 44100;
    audio::StreamFile settings;
    settings.mix_rate_mode = audio::MixRateMode::Custom;
    settings.mix_rate = static_cast<float>(kTestRate);
    settings.buffer_length = 0.002F;

    SUBCASE("131-frame old pull never replays consumed A") {
        audio::StreamFile wide = settings;
        wide.buffer_length = 0.004F;
        auto playback = audio::generator_stream(wide)->instantiate(kTestRate, 1);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        const int cap = gen->frames_available();
        REQUIRE(cap >= 128);
        std::vector<Frame> fill(128, Frame{0.1F, -0.1F});
        REQUIRE(gen->push_buffer(fill));
        std::vector<Frame> warm(128);
        REQUIRE(playback->mix(warm.data(), 1.0F, 128) == 128);

        struct HookCtx {
            audio::GeneratorPlayback* gen = nullptr;
            audio::Playback* pb = nullptr;
            bool pushed_a = false;
            bool restarted = false;
        } ctx{gen, playback.get(), false, false};
        audio::detail::set_generator_stage_hook_for_testing(
            [](void* raw, int stage) {
                auto* c = static_cast<HookCtx*>(raw);
                if (stage == 1 && !c->pushed_a) {
                    c->pushed_a = true;
                    REQUIRE(c->gen->push_frame(Frame{0.77F, -0.77F}));
                } else if (stage == 8 && c->pushed_a && !c->restarted) {
                    c->restarted = true;
                    c->pb->start(0.0);
                }
            },
            &ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr); }
        } const reset;

        std::vector<Frame> pull1(131);
        REQUIRE(playback->mix(pull1.data(), 1.0F, 131) == 131);
        REQUIRE(ctx.pushed_a);
        REQUIRE(ctx.restarted);
        int a_count = 0;
        for (const Frame& f : pull1) {
            if (std::fabs(f.left - 0.77F) < 1e-4F) {
                ++a_count;
            }
        }
        CHECK(a_count == 1);
        std::vector<Frame> b_frames(127, Frame{0.33F, -0.33F});
        REQUIRE(gen->push_buffer(b_frames));
        playback->start(0.0);
        std::vector<Frame> pull2(128);
        REQUIRE(playback->mix(pull2.data(), 1.0F, 128) == 128);
        for (const Frame& f : pull2) {
            CHECK(std::fabs(f.left - 0.77F) > 1e-4F);
        }
        CHECK(std::fabs(pull2[2].left - 0.33F) < 1e-4F);
    }

    SUBCASE(
        "empty pull paused at stage 6 retains exact intersection without losing B or leaking A") {
        audio::StreamFile wide = settings;
        wide.buffer_length = 0.004F;
        auto playback = audio::generator_stream(wide)->instantiate(kTestRate, 2);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        REQUIRE(gen->frames_available() >= 129);

        struct HookCtx {
            audio::GeneratorPlayback* gen = nullptr;
            audio::Playback* pb = nullptr;
            int hits = 0;
        } ctx{gen, playback.get(), 0};
        audio::detail::set_generator_stage_hook_for_testing(
            [](void* raw, int stage) {
                auto* c = static_cast<HookCtx*>(raw);
                if (stage == 6 && ++c->hits == 1) {
                    REQUIRE(c->gen->push_frame(Frame{0.99F, -0.99F}));
                    c->pb->start(0.0);
                    std::vector<Frame> b(128);
                    for (std::size_t i = 0; i < b.size(); ++i) {
                        const float v = 0.1F + static_cast<float>(i) * 0.001F;
                        b[i] = {v, -v};
                    }
                    REQUIRE(c->gen->push_buffer(b));
                    c->pb->start(0.0);
                }
            },
            &ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr); }
        } const reset;

        std::vector<Frame> pull1(256);
        REQUIRE(playback->mix(pull1.data(), 1.0F, 256) == 256);
        std::vector<Frame> pull2(128);
        REQUIRE(playback->mix(pull2.data(), 1.0F, 128) == 128);
        for (const Frame& f : pull2) {
            CHECK(std::fabs(f.left - 0.99F) > 1e-4F);
        }
        CHECK(std::fabs(pull2[2].left - 0.1F) < 1e-4F);
    }

    SUBCASE("empty pull paused at stage 6 with 1 B drops A cleanly") {
        audio::StreamFile wide = settings;
        wide.buffer_length = 0.004F;
        auto playback = audio::generator_stream(wide)->instantiate(kTestRate, 3);
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);
        struct HookCtx {
            audio::GeneratorPlayback* gen = nullptr;
            audio::Playback* pb = nullptr;
            int hits = 0;
        } ctx{gen, playback.get(), 0};
        audio::detail::set_generator_stage_hook_for_testing(
            [](void* raw, int stage) {
                auto* c = static_cast<HookCtx*>(raw);
                if (stage == 6 && ++c->hits == 1) {
                    REQUIRE(c->gen->push_frame(Frame{0.99F, -0.99F}));
                    c->pb->start(0.0);
                    REQUIRE(c->gen->push_frame(Frame{0.42F, -0.42F}));
                    c->pb->start(0.0);
                }
            },
            &ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr); }
        } const reset;

        std::vector<Frame> pull1(256);
        REQUIRE(playback->mix(pull1.data(), 1.0F, 256) == 256);
        std::vector<Frame> pull2(128);
        REQUIRE(playback->mix(pull2.data(), 1.0F, 128) == 128);
        for (const Frame& f : pull2) {
            CHECK(std::fabs(f.left - 0.99F) > 1e-4F);
        }
        CHECK(std::fabs(pull2[2].left - 0.42F) < 1e-4F);
    }
}

TEST_CASE("I9 & I10: StreamingPlayback generation-aware retirement and lookahead clearing") {
    constexpr int kTestRate = 48000;
    std::vector<Frame> samples(600);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = i < 300 ? Frame{0.5F, 0.5F} : Frame{-0.5F, -0.5F};
    }
    const std::string wav = audio::encode_wav(samples, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = static_cast<std::int64_t>(samples.size());
    snd->streamed = true;
    snd->open_stream = [wav]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.0, 1.0F);
    REQUIRE(id != 0);

    std::vector<Frame> out(512);
    server.mix(out);
    if (auto* pb = server.playback(id); pb != nullptr) {
        pb->start(static_cast<double>(320) / kTestRate);
    }

    struct RetireCtx {
        audio::Server* server = nullptr;
        audio::Server::PlaybackId id = 0;
        bool restarted = false;
    } rctx{&server, id, false};
    audio::detail::set_server_before_retire_hook_for_testing(
        [](void* raw) {
            auto* c = static_cast<RetireCtx*>(raw);
            if (!c->restarted) {
                c->restarted = true;
                if (auto* pb = c->server->playback(c->id); pb != nullptr) {
                    pb->start(0.0);
                }
            }
        },
        &rctx);
    struct ClearRetire {
        ~ClearRetire() {
            audio::detail::set_server_before_retire_hook_for_testing(nullptr, nullptr);
        }
    } const clear_retire;

    server.mix(out);
    bool saw_positive_leak = false;
    for (int i = 0; i < 64; ++i) {
        if (out[static_cast<std::size_t>(i)].left > 0.1F) {
            saw_positive_leak = true;
        }
    }
    CHECK_FALSE(saw_positive_leak);
    CHECK(rctx.restarted);
    CHECK(server.is_active(id));
}

TEST_CASE("I11 & I12 & I13: EOF staged samples, restart reset, WAV loop alignment, and clock") {
    constexpr int kTestRate = 48000;
    auto make_wav_sound = [&](const std::vector<Frame>& frames, bool streamed) {
        const std::string bytes = audio::encode_wav(frames, kTestRate, 16, 1);
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(frames.size());
        snd->streamed = streamed;
        if (streamed) {
            snd->open_stream =
                [bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
                auto m = slash::platform::ReadStream::open_memory(bytes);
                if (!m) {
                    return m.error();
                }
                return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
            };
        } else {
            snd->samples.reserve(frames.size() * 2);
            for (const Frame& f : frames) {
                snd->samples.push_back(f.left);
                snd->samples.push_back(f.right);
            }
        }
        return snd;
    };

    SUBCASE("I11: 1-frame WAV emits staged sample in 1-frame pulls") {
        const std::vector<Frame> one{{0.6F, -0.6F}};
        auto pb = audio::sound_stream(make_wav_sound(one, true))->instantiate(kTestRate, 1);
        pb->start(0.0);
        Frame f{};
        CHECK(pb->mix(&f, 1.0F, 1) == 1);
        CHECK(std::fabs(f.left) < 1e-4F);
        CHECK(pb->mix(&f, 1.0F, 1) == 1);
        CHECK(std::fabs(f.left) < 1e-4F);
        CHECK(pb->mix(&f, 1.0F, 1) == 1);
        CHECK(f.left == doctest::Approx(0.6F).epsilon(1e-3));
    }

    SUBCASE(
        "I11: 200-frame WAV matches memory in 128-frame blocks and restarts cleanly after EOF") {
        std::vector<Frame> data(200);
        for (std::size_t i = 0; i < data.size(); ++i) {
            const float v = 0.05F + static_cast<float>(i) * 0.002F;
            data[i] = {v, -v};
        }
        auto mem_pb = audio::sound_stream(make_wav_sound(data, false))->instantiate(kTestRate, 1);
        auto str_pb = audio::sound_stream(make_wav_sound(data, true))->instantiate(kTestRate, 1);
        mem_pb->start(0.0);
        str_pb->start(0.0);
        std::vector<Frame> m1(128), s1(128), m2(128), s2(128);
        CHECK(mem_pb->mix(m1.data(), 1.0F, 128) == str_pb->mix(s1.data(), 1.0F, 128));
        const int mc = mem_pb->mix(m2.data(), 1.0F, 128);
        const int sc = str_pb->mix(s2.data(), 1.0F, 128);
        CHECK(mc == sc);
        for (int i = 0; i < 128; ++i) {
            CHECK(m2[static_cast<std::size_t>(i)].left ==
                  doctest::Approx(s2[static_cast<std::size_t>(i)].left).epsilon(1e-3));
        }
        std::vector<Frame> drain(512);
        static_cast<void>(str_pb->mix(drain.data(), 1.0F, 512));
        str_pb->start(0.0);
        std::vector<Frame> after(64);
        CHECK(str_pb->mix(after.data(), 1.0F, 64) == 64);
        CHECK(std::fabs(after[10].left) > 1e-3F);
    }

    SUBCASE("I12: WAV Forward, Backward, and PingPong match memory at 127/128/129/512") {
        std::vector<Frame> data(600);
        for (std::size_t i = 0; i < data.size(); ++i) {
            const float v = std::sin(static_cast<float>(i) * 0.13F) * 0.5F;
            data[i] = {v, -v * 0.8F};
        }
        for (const audio::LoopMode mode :
             {audio::LoopMode::Forward, audio::LoopMode::Backward, audio::LoopMode::PingPong}) {
            for (const std::int64_t end : {127, 128, 129, 512}) {
                audio::StreamFile sf;
                sf.loop_mode = mode;
                sf.loop_begin = 0;
                sf.loop_end = end;
                const auto a = render_playback(audio::sound_stream(make_wav_sound(data, false), sf),
                                               kTestRate, 0.0, 1400, 128);
                const auto b = render_playback(audio::sound_stream(make_wav_sound(data, true), sf),
                                               kTestRate, 0.0, 1400, 128);
                REQUIRE(a.size() == b.size());
                for (std::size_t i = 0; i < a.size(); ++i) {
                    CHECK(a[i].left == doctest::Approx(b[i].left).epsilon(1e-3));
                }
            }
        }
    }

    SUBCASE("I13: transport clock reports true requested start and tracks backward wraps") {
        std::vector<Frame> data(48000, Frame{0.25F, 0.25F});
        auto pb = audio::sound_stream(make_wav_sound(data, true))->instantiate(kTestRate, 1);
        pb->start(0.0);
        CHECK(pb->position() == doctest::Approx(0.0));

        std::vector<Frame> bwd_data(256, Frame{0.25F, 0.25F});
        audio::StreamFile bwd;
        bwd.loop_mode = audio::LoopMode::Backward;
        bwd.loop_begin = 0;
        bwd.loop_end = 128;
        auto bpb =
            audio::sound_stream(make_wav_sound(bwd_data, true), bwd)->instantiate(kTestRate, 1);
        bpb->start(127.0 / kTestRate);
        std::vector<Frame> out(512);
        CHECK(bpb->mix(out.data(), 1.0F, 512) == 512);
        CHECK(bpb->loop_count() >= 3);
    }
}

TEST_CASE("I14: live hot-reload swaps active looping stream and keeps prior voice on error") {
    constexpr int kTestRate = 48000;
    const std::filesystem::path root = std::filesystem::absolute("slash_test_audio_i14");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root.string()).ok());
    const std::string wav_a =
        audio::encode_wav(std::vector<Frame>(4096, Frame{0.25F, 0.25F}), kTestRate, 16, 1);
    const std::string wav_b =
        audio::encode_wav(std::vector<Frame>(4096, Frame{-0.5F, -0.5F}), kTestRate, 16, 1);
    REQUIRE(slash::platform::write_file((root / "loop.wav").string(), wav_a).ok());
    REQUIRE(
        slash::platform::write_file(
            (root / "loop.audio.json").string(),
            R"({"format": 1, "source": "loop.wav", "load_mode": "stream", "loop_mode": "forward", "loop_begin": 0, "loop_end": 4096})")
            .ok());

    std::atomic<int> version{1};
    slash::asset::FileSource source{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            if (path == "loop.audio.json") {
                return std::string(
                    R"({"format": 1, "source": "loop.wav", "load_mode": "stream", "loop_mode": "forward", "loop_begin": 0, "loop_end": 4096})");
            }
            const int v = version.load(std::memory_order_acquire);
            if (v == 1) {
                return wav_a;
            }
            if (v == 2) {
                return wav_b;
            }
            return std::string("not a wav");
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            if (path == "loop.audio.json") {
                return slash::asset::FileStamp{.modified = 1, .size = 113};
            }
            const int v = version.load(std::memory_order_acquire);
            const std::size_t sz = v == 1 ? wav_a.size() : (v == 2 ? wav_b.size() : 9);
            return slash::asset::FileStamp{.modified = v, .size = static_cast<std::uint64_t>(sz)};
        },
        .open = [&](std::string_view path)
            -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            const int v = version.load(std::memory_order_acquire);
            std::string bytes;
            if (path == "loop.audio.json") {
                bytes =
                    R"({"format": 1, "source": "loop.wav", "load_mode": "stream", "loop_mode": "forward", "loop_begin": 0, "loop_end": 4096})";
            } else {
                bytes = v == 1 ? wav_a : (v == 2 ? wav_b : std::string("not a wav"));
            }
            auto m = slash::platform::ReadStream::open_memory(std::move(bytes));
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    {
        slash::asset::Assets assets(source);
        slash::world::ComponentRegistry comps;
        slash::world::register_builtin_components(comps);
        slash::world::World world(comps);
        audio::install(world, assets);

        auto made = world.create("loop");
        REQUIRE(made.ok());
        const entt::entity e = made.value();
        slash::world::SoundPlayer sp;
        sp.stream = "loop.audio.json";
        sp.autoplay = true;
        world.ecs().emplace<slash::world::SoundPlayer>(e, sp);

        std::vector<Frame> last_frames;
        audio::set_sink(world, [&](std::span<const Frame> frames, audio::SpeakerMode) {
            last_frames.assign(frames.begin(), frames.end());
        });
        world.step(0.02);
        REQUIRE_FALSE(last_frames.empty());
        CHECK(last_frames.back().left > 0.1F);

        version.store(2, std::memory_order_release);
        CHECK_FALSE(assets.poll().empty());
        world.step(0.02);
        CHECK(last_frames.back().left < -0.2F);

        version.store(3, std::memory_order_release);
        static_cast<void>(assets.poll());
        world.step(0.02);
        CHECK(last_frames.back().left < -0.2F);
    }

    std::filesystem::remove_all(root);
}

TEST_CASE("I15 & I16 & M2 & M3: truncation, corrupt data, bounded probe, reopen size, and memory") {
    constexpr int kTestRate = 48000;
    std::string full_wav = make_sine_wav(kTestRate, 48000, 440.0F);
    const std::string trunc_wav = full_wav.substr(0, 44 + 100 * 4);
    auto trunc_mem = slash::platform::ReadStream::open_memory(trunc_wav);
    REQUIRE(trunc_mem.ok());
    auto trunc_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(trunc_mem).value()), "trunc.wav");
    REQUIRE(trunc_probe.ok());
    CHECK(trunc_probe.value().frames == 100);

    auto bad_ogg = slash::platform::ReadStream::open_memory("OggSgarbage");
    REQUIRE(bad_ogg.ok());
    CHECK_FALSE(
        audio::probe_sound_stream(
            std::make_unique<slash::platform::ReadStream>(std::move(bad_ogg).value()), "bad.ogg")
            .ok());

    auto bad_sound = std::make_shared<audio::Sound>(trunc_probe.value());
    bad_sound->frames = 48000;
    bad_sound->open_stream =
        [trunc_wav]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(trunc_wav);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    CHECK_FALSE(audio::decode_frames(*bad_sound).ok());

    auto mismatch_sound = std::make_shared<audio::Sound>(trunc_probe.value());
    mismatch_sound->mix_rate = 44100;
    mismatch_sound->open_stream =
        [trunc_wav]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(trunc_wav);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    CHECK_FALSE(audio::decode_frames(*mismatch_sound).ok());

    int call_num = 0;
    const std::string short_wav = make_sine_wav(kTestRate, 1024, 220.0F);
    const std::string long_wav = make_sine_wav(kTestRate, 4096, 440.0F);
    slash::asset::FileSource growing{
        .read = [&](std::string_view) { return slash::Result<std::string>(short_wav); },
        .stamp = [](std::string_view) { return std::optional<slash::asset::FileStamp>({1, 10}); },
        .open =
            [&](std::string_view) -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            const std::string& pick = (++call_num == 1) ? short_wav : long_wav;
            auto m = slash::platform::ReadStream::open_memory(pick);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    slash::asset::Assets growing_assets(growing);
    audio::add_asset_types(growing_assets);
    auto auto_reopened = growing_assets.load<audio::Sound>("grow.wav");
    REQUIRE(auto_reopened.ok());
    CHECK(auto_reopened.value()->frames == 4096);

    const std::filesystem::path short_root = std::filesystem::absolute("sa");
    const std::filesystem::path long_root =
        std::filesystem::absolute("slash_very_long_root_directory_name_for_memory_test");
    std::filesystem::remove_all(short_root);
    std::filesystem::remove_all(long_root);
    REQUIRE(slash::platform::create_directories(short_root.string()).ok());
    REQUIRE(slash::platform::create_directories(long_root.string()).ok());
    const std::string big = make_sine_wav(kTestRate, 4096, 440.0F);
    REQUIRE(slash::platform::write_file((short_root / "x.wav").string(), big).ok());
    REQUIRE(slash::platform::write_file((long_root / "x.wav").string(), big).ok());
    {
        slash::asset::Assets a_short(slash::asset::folder_source(short_root.string()));
        slash::asset::Assets a_long(slash::asset::folder_source(long_root.string()));
        audio::add_asset_types(a_short);
        audio::add_asset_types(a_long);
        auto h_short = a_short.load<audio::Sound>("x.wav::stream");
        auto h_long = a_long.load<audio::Sound>("x.wav::stream");
        REQUIRE(h_short.ok());
        REQUIRE(h_long.ok());
        std::size_t short_bytes = 0;
        std::size_t long_bytes = 0;
        for (const auto& info : a_short.list()) {
            if (info.path == "x.wav::stream") {
                short_bytes = info.bytes;
            }
        }
        for (const auto& info : a_long.list()) {
            if (info.path == "x.wav::stream") {
                long_bytes = info.bytes;
            }
        }
        CHECK(long_bytes > short_bytes);

        auto h_short_mem = a_short.load<audio::Sound>("x.wav::memory");
        auto h_long_mem = a_long.load<audio::Sound>("x.wav::memory");
        REQUIRE(h_short_mem.ok());
        REQUIRE(h_long_mem.ok());
        std::size_t short_mem_bytes = 0;
        std::size_t long_mem_bytes = 0;
        for (const auto& info : a_short.list()) {
            if (info.path == "x.wav::memory") {
                short_mem_bytes = info.bytes;
            }
        }
        for (const auto& info : a_long.list()) {
            if (info.path == "x.wav::memory") {
                long_mem_bytes = info.bytes;
            }
        }
        CHECK(short_mem_bytes == long_mem_bytes);

        auto h_short_auto = a_short.load<audio::Sound>("x.wav");
        auto h_long_auto = a_long.load<audio::Sound>("x.wav");
        REQUIRE(h_short_auto.ok());
        REQUIRE(h_long_auto.ok());
        std::size_t short_auto_bytes = 0;
        std::size_t long_auto_bytes = 0;
        for (const auto& info : a_short.list()) {
            if (info.path == "x.wav") {
                short_auto_bytes = info.bytes;
            }
        }
        for (const auto& info : a_long.list()) {
            if (info.path == "x.wav") {
                long_auto_bytes = info.bytes;
            }
        }
        CHECK(short_auto_bytes == long_auto_bytes);

        audio::Server srv(kTestRate, audio::SpeakerMode::Stereo);
        CHECK(srv.streaming_buffer_bytes() == 0);
        CHECK(srv.streaming_voice_count() == 0);
        audio::Volumes unity{};
        unity[0] = {1.0F, 1.0F};
        const auto snd = h_short.value().share();
        const auto mem_snd = h_short_mem.value().share();
        const auto mem_vid = srv.start(audio::sound_stream(mem_snd)->instantiate(kTestRate, 2),
                                       "Master", unity, 0.0, 1.0F);
        REQUIRE(mem_vid != 0);
        CHECK(srv.streaming_voice_count() == 0);
        const auto vid = srv.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                   unity, 0.0, 1.0F);
        REQUIRE(vid != 0);
        CHECK(srv.streaming_voice_count() == 1);
        CHECK(srv.streaming_buffer_bytes() >= 3 * 32768 * sizeof(Frame));
    }

    std::filesystem::remove_all(short_root);
    std::filesystem::remove_all(long_root);
}

TEST_CASE("I16: bounded OGG probe and incremental cancellable seek alongside a second voice") {
    constexpr int kTestRate = 44100;
    const std::string ogg_bytes = make_test_ogg(kTestRate, kTestRate * 4);
    auto ogg_mem = slash::platform::ReadStream::open_memory(ogg_bytes);
    REQUIRE(ogg_mem.ok());
    const auto t0 = std::chrono::steady_clock::now();
    auto probed = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(ogg_mem).value()), "long.ogg");
    const auto probe_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    REQUIRE(probed.ok());
    CHECK(probed.value().frames == kTestRate * 4);
    CHECK(probe_ms < 1000);

    auto ogg_snd = std::make_shared<audio::Sound>(std::move(probed).value());
    ogg_snd->open_stream =
        [ogg_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(ogg_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    const std::string wav_bytes = make_sine_wav(kTestRate, kTestRate * 2, 440.0F);
    auto wav_snd = std::make_shared<audio::Sound>();
    wav_snd->format = audio::Sound::Format::Wav;
    wav_snd->mix_rate = kTestRate;
    wav_snd->channels = 2;
    wav_snd->frames = kTestRate * 2;
    wav_snd->streamed = true;
    wav_snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    audio::StreamFile loop_ogg;
    loop_ogg.loop = true;
    loop_ogg.loop_offset = 2.0;
    const auto v_ogg =
        server.start(audio::sound_stream(ogg_snd, loop_ogg)->instantiate(kTestRate, 1), "Master",
                     unity, 3.5, 1.0F);
    const auto v_wav = server.start(audio::sound_stream(wav_snd)->instantiate(kTestRate, 2),
                                    "Master", unity, 0.0, 1.0F);
    REQUIRE(v_ogg != 0);
    REQUIRE(v_wav != 0);

    std::vector<Frame> chunk(512);
    bool saw_audio = false;
    double wav_max_pos = 0.0;
    double ogg_post_seek_pos = 0.0;
    for (int i = 0; i < 60; ++i) {
        if (i == 10) {
            if (auto* pb = server.playback(v_ogg); pb != nullptr) {
                pb->start(3.8);
                pb->start(0.1);
            }
        }
        static_cast<void>(server.mix_realtime_chunk(token, chunk));
        for (const Frame& f : chunk) {
            if (std::fabs(f.left) > 1e-4F) {
                saw_audio = true;
            }
        }
        wav_max_pos = std::max(wav_max_pos, server.position(v_wav));
        if (i >= 15) {
            ogg_post_seek_pos = std::max(ogg_post_seek_pos, server.position(v_ogg));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(saw_audio);
    CHECK(wav_max_pos > 0.2);
    CHECK(ogg_post_seek_pos > 0.1);
    REQUIRE(server.unbind_consumer(token));
}

TEST_CASE("Fix wave 2: C2 pre-queued polyphonic child and Playlist->Synchronized RT transition") {
    constexpr int kTestRate = 48000;
    const std::string wav_bytes = make_sine_wav(kTestRate, 24000, 330.0F);
    const std::string ogg_mem_bytes = make_test_ogg(44100, 2048);
    const std::string mp3_mem_bytes = make_test_mp3(12);
    auto ogg_decoded = audio::decode_sound(ogg_mem_bytes, "small.ogg");
    REQUIRE(ogg_decoded.ok());
    REQUIRE(ogg_decoded.value().samples.empty());
    REQUIRE_FALSE(ogg_decoded.value().data.empty());
    auto mp3_decoded = audio::decode_sound(mp3_mem_bytes, "small.mp3");
    REQUIRE(mp3_decoded.ok());
    REQUIRE(mp3_decoded.value().samples.empty());
    REQUIRE_FALSE(mp3_decoded.value().data.empty());
    const auto ogg_snd = std::make_shared<audio::Sound>(std::move(ogg_decoded).value());
    const auto mp3_snd = std::make_shared<audio::Sound>(std::move(mp3_decoded).value());

    std::atomic<int> open_calls{0};
    thread_local bool on_rt_thread = false;
    std::atomic<int> rt_open_calls{0};
    std::atomic<int> rt_decoder_open{0};
    std::atomic<int> rt_decoder_read{0};
    std::atomic<int> rt_decoder_seek{0};
    std::atomic<int> rt_mutex_lock{0};
    std::atomic<int> rt_pool_notify{0};

    auto make_stream = [&](std::int64_t frames) {
        const std::string bytes =
            frames == 24000 ? wav_bytes
                            : make_sine_wav(kTestRate, static_cast<std::size_t>(frames), 440.0F);
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = kTestRate;
        s->channels = 2;
        s->frames = frames;
        s->file_bytes = bytes.size();
        s->streamed = true;
        s->open_stream = [&open_calls, &rt_open_calls,
                          bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            open_calls.fetch_add(1, std::memory_order_relaxed);
            if (on_rt_thread) {
                rt_open_calls.fetch_add(1, std::memory_order_relaxed);
            }
            auto mem = slash::platform::ReadStream::open_memory(bytes);
            if (!mem) {
                return mem.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(mem).value());
        };
        return audio::sound_stream(s);
    };

    const auto long_stream = make_stream(24000);
    const auto short_stream = make_stream(128);
    const auto ogg_stream = audio::sound_stream(ogg_snd);
    const auto mp3_stream = audio::sound_stream(mp3_snd);

    audio::StreamFile poly_sf;
    poly_sf.kind = audio::StreamFile::Kind::Polyphonic;
    poly_sf.polyphony = 4;
    auto poly_pb = audio::polyphonic_stream(poly_sf)->instantiate(kTestRate, 1);
    REQUIRE(poly_pb->polyphonic() != nullptr);
    CHECK(poly_pb->polyphonic()->play_stream(long_stream, 0.0, 0.0F, 1.0F) !=
          audio::PolyphonicPlayback::kInvalidId);

    audio::StreamFile sync_sf;
    sync_sf.kind = audio::StreamFile::Kind::Synchronized;
    sync_sf.streams = {{"wav", 1.0F, 0.0F}, {"ogg", 1.0F, 0.0F}, {"mp3", 1.0F, 0.0F}};
    const auto sync_stream =
        audio::synchronized_stream({long_stream, ogg_stream, mp3_stream}, sync_sf);

    audio::StreamFile pl_sf;
    pl_sf.kind = audio::StreamFile::Kind::Playlist;
    pl_sf.loop = false;
    pl_sf.streams = {{"short"}, {"sync"}};
    auto pl_pb =
        audio::playlist_stream({short_stream, sync_stream}, pl_sf)->instantiate(kTestRate, 2);

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto poly_id = server.start(std::move(poly_pb), "Master", unity, 0.0, 1.0F);
    const auto pl_id = server.start(std::move(pl_pb), "Master", unity, 0.0, 1.0F);
    REQUIRE(poly_id != 0);
    REQUIRE(pl_id != 0);

    struct OpCtx {
        std::atomic<int>* d_open = nullptr;
        std::atomic<int>* d_read = nullptr;
        std::atomic<int>* d_seek = nullptr;
        std::atomic<int>* m_lock = nullptr;
        std::atomic<int>* p_notify = nullptr;
    } op_ctx{&rt_decoder_open, &rt_decoder_read, &rt_decoder_seek, &rt_mutex_lock, &rt_pool_notify};
    audio::detail::set_stream_rt_op_hook_for_testing(
        [](void* raw, audio::detail::StreamRtOp op) {
            auto* c = static_cast<OpCtx*>(raw);
            switch (op) {
            case audio::detail::StreamRtOp::DecoderOpen:
                c->d_open->fetch_add(1, std::memory_order_relaxed);
                break;
            case audio::detail::StreamRtOp::DecoderRead:
                c->d_read->fetch_add(1, std::memory_order_relaxed);
                break;
            case audio::detail::StreamRtOp::DecoderSeek:
                c->d_seek->fetch_add(1, std::memory_order_relaxed);
                break;
            case audio::detail::StreamRtOp::MutexLock:
                c->m_lock->fetch_add(1, std::memory_order_relaxed);
                break;
            case audio::detail::StreamRtOp::PoolNotify:
                c->p_notify->fetch_add(1, std::memory_order_relaxed);
                break;
            }
        },
        &op_ctx);
    struct ResetOpHook {
        ~ResetOpHook() { audio::detail::set_stream_rt_op_hook_for_testing(nullptr, nullptr); }
    } const reset_op_hook;

    std::vector<Frame> buf(512);
    on_rt_thread = true;
#ifdef SLASH_TEST_COUNT_ALLOCS
    std::size_t rt_allocs = 0;
    {
        AllocScope const scope;
        static_cast<void>(server.mix_realtime_chunk(token, buf));
        rt_allocs = g_alloc_count;
    }
    on_rt_thread = false;
    CHECK(rt_allocs == 0);
#else
    static_cast<void>(server.mix_realtime_chunk(token, buf));
    on_rt_thread = false;
#endif
    CHECK(rt_open_calls.load(std::memory_order_acquire) == 0);
    CHECK(rt_decoder_open.load(std::memory_order_acquire) == 0);
    CHECK(rt_decoder_read.load(std::memory_order_acquire) == 0);
    CHECK(rt_decoder_seek.load(std::memory_order_acquire) == 0);
    CHECK(rt_mutex_lock.load(std::memory_order_acquire) == 0);
    CHECK(rt_pool_notify.load(std::memory_order_acquire) == 0);
    CHECK(open_calls.load(std::memory_order_acquire) >= 1);
    bool any_nonzero = false;
    for (const Frame& f : buf) {
        if (std::fabs(f.left) > 1e-4F) {
            any_nonzero = true;
            break;
        }
    }
    CHECK(any_nonzero);
    REQUIRE(server.unbind_consumer(token));

    const std::string auto_ogg_bytes = make_test_ogg(44100, 2048);
    const std::string mem_mp3_bytes = make_test_mp3(12);
    const std::string long_wav_bytes = make_sine_wav(kTestRate, 24000, 330.0F);
    const std::string short_wav_bytes = make_sine_wav(kTestRate, 128, 440.0F);
    const std::string mem_mp3_cfg = R"({"format": 1, "source": "mem.mp3", "load_mode": "memory"})";
    const std::string long_wav_cfg =
        R"({"format": 1, "source": "long.wav", "load_mode": "stream"})";
    const std::string short_wav_cfg =
        R"({"format": 1, "source": "short.wav", "load_mode": "stream"})";
    const std::string sync_all_cfg =
        R"({"format": 1, "synchronized": [{"stream": "long.audio.json", "volume_db": 0}, {"stream": "auto.ogg", "volume_db": 0}, {"stream": "mem_mp3.audio.json", "volume_db": 0}]})";
    const std::string pl_all_cfg =
        R"({"format": 1, "loop": false, "playlist": [{"stream": "short.audio.json"}, {"stream": "sync_all.audio.json"}]})";
    auto bytes_of = [&](std::string_view p) -> const std::string* {
        if (p == "auto.ogg") {
            return &auto_ogg_bytes;
        }
        if (p == "mem.mp3") {
            return &mem_mp3_bytes;
        }
        if (p == "long.wav") {
            return &long_wav_bytes;
        }
        if (p == "short.wav") {
            return &short_wav_bytes;
        }
        if (p == "mem_mp3.audio.json") {
            return &mem_mp3_cfg;
        }
        if (p == "long.audio.json") {
            return &long_wav_cfg;
        }
        if (p == "short.audio.json") {
            return &short_wav_cfg;
        }
        if (p == "sync_all.audio.json") {
            return &sync_all_cfg;
        }
        if (p == "pl_all.audio.json") {
            return &pl_all_cfg;
        }
        return nullptr;
    };
    slash::asset::FileSource c2_src{
        .read = [&](std::string_view p) -> slash::Result<std::string> {
            if (const std::string* b = bytes_of(p)) {
                return *b;
            }
            return make_error(slash::ErrorCode::NotFound, std::string(p));
        },
        .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
            if (const std::string* b = bytes_of(p)) {
                return slash::asset::FileStamp{.modified = 1,
                                               .size = static_cast<std::uint64_t>(b->size())};
            }
            return std::nullopt;
        },
        .open =
            [&](std::string_view p) -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            if (on_rt_thread) {
                rt_open_calls.fetch_add(1, std::memory_order_relaxed);
            }
            const std::string* b = bytes_of(p);
            if (b == nullptr) {
                return make_error(slash::ErrorCode::NotFound, std::string(p));
            }
            auto m = slash::platform::ReadStream::open_memory(*b);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    slash::asset::Assets c2_assets(c2_src);
    slash::world::ComponentRegistry c2_comps;
    slash::world::register_builtin_components(c2_comps);
    slash::world::World c2_world(c2_comps);
    audio::install(c2_world, c2_assets);

    auto loaded_ogg = audio::load_stream(c2_assets, "auto.ogg");
    REQUIRE(loaded_ogg.ok());
    REQUIRE(loaded_ogg.value().sounds.size() == 1);
    CHECK(loaded_ogg.value().sounds[0]->open_stream == nullptr);
    CHECK(loaded_ogg.value().sounds[0]->samples.empty());
    CHECK_FALSE(loaded_ogg.value().sounds[0]->data.empty());

    auto loaded_mp3 = audio::load_stream(c2_assets, "mem_mp3.audio.json");
    REQUIRE(loaded_mp3.ok());
    REQUIRE(loaded_mp3.value().sounds.size() == 1);
    CHECK(loaded_mp3.value().sounds[0]->open_stream == nullptr);
    CHECK(loaded_mp3.value().sounds[0]->samples.empty());
    CHECK_FALSE(loaded_mp3.value().sounds[0]->data.empty());

    auto loaded_long = audio::load_stream(c2_assets, "long.audio.json");
    REQUIRE(loaded_long.ok());
    auto loaded_short = audio::load_stream(c2_assets, "short.audio.json");
    REQUIRE(loaded_short.ok());

    for (const auto& [label, leaf] : {std::pair{"long_wav", loaded_long.value().stream},
                                      std::pair{"auto_ogg", loaded_ogg.value().stream},
                                      std::pair{"mem_mp3", loaded_mp3.value().stream}}) {
        audio::StreamFile leaf_sync_sf;
        leaf_sync_sf.kind = audio::StreamFile::Kind::Synchronized;
        leaf_sync_sf.streams = {{"leaf", 1.0F, 0.0F}};
        auto leaf_sync = audio::synchronized_stream({leaf}, leaf_sync_sf);

        audio::StreamFile leaf_pl_sf;
        leaf_pl_sf.kind = audio::StreamFile::Kind::Playlist;
        leaf_pl_sf.loop = false;
        leaf_pl_sf.fade_time = 0.0F;
        leaf_pl_sf.streams = {{"short"}, {"leaf_sync"}};
        auto leaf_pl = audio::playlist_stream({loaded_short.value().stream, leaf_sync}, leaf_pl_sf)
                           ->instantiate(kTestRate, 1);

        audio::Server leaf_srv(kTestRate, audio::SpeakerMode::Stereo);
        const std::uint64_t ltok = leaf_srv.bind_consumer();
        REQUIRE(ltok != 0);
        const auto lid = leaf_srv.start(std::move(leaf_pl), "Master", unity, 0.0, 1.0F);
        REQUIRE(lid != 0);
        rt_open_calls.store(0, std::memory_order_relaxed);
        rt_decoder_open.store(0, std::memory_order_relaxed);
        rt_decoder_read.store(0, std::memory_order_relaxed);
        rt_decoder_seek.store(0, std::memory_order_relaxed);
        rt_mutex_lock.store(0, std::memory_order_relaxed);
        rt_pool_notify.store(0, std::memory_order_relaxed);
        std::vector<Frame> lbuf(512);
        std::vector<Frame> all_leaf;
        all_leaf.reserve(2560);
        on_rt_thread = true;
#ifdef SLASH_TEST_COUNT_ALLOCS
        std::size_t leaf_allocs = 0;
        {
            AllocScope const scope;
            for (int iter = 0; iter < 5; ++iter) {
                const auto lres = leaf_srv.mix_realtime_chunk(ltok, lbuf);
                all_leaf.insert(all_leaf.end(), lbuf.begin(),
                                lbuf.begin() + static_cast<std::ptrdiff_t>(lres.frames));
            }
            leaf_allocs = g_alloc_count;
        }
        on_rt_thread = false;
        CHECK(leaf_allocs == 0);
#else
        for (int iter = 0; iter < 5; ++iter) {
            const auto lres = leaf_srv.mix_realtime_chunk(ltok, lbuf);
            all_leaf.insert(all_leaf.end(), lbuf.begin(),
                            lbuf.begin() + static_cast<std::ptrdiff_t>(lres.frames));
        }
        on_rt_thread = false;
#endif
        const std::string name(label);
        CAPTURE(name);
        CHECK(rt_open_calls.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_open.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_read.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_seek.load(std::memory_order_acquire) == 0);
        CHECK(rt_mutex_lock.load(std::memory_order_acquire) == 0);
        CHECK(rt_pool_notify.load(std::memory_order_acquire) == 0);
        bool after_short_audible = false;
        for (std::size_t i = 200; i < all_leaf.size(); ++i) {
            if (std::fabs(all_leaf[i].left) > 1e-4F || std::fabs(all_leaf[i].right) > 1e-4F) {
                after_short_audible = true;
                break;
            }
        }
        CHECK(after_short_audible);
        REQUIRE(leaf_srv.unbind_consumer(ltok));
    }

    {
        std::vector<float> entry6_stereo(2048ULL * 2ULL);
        for (std::size_t i = 0; i < 2048ULL; ++i) {
            entry6_stereo[i * 2] = 0.8F;
            entry6_stereo[i * 2 + 1] = -0.8F;
        }
        auto entry6_enc = slash::soundtrack::encode_ogg(entry6_stereo, 44100, 0.5, 41);
        REQUIRE(entry6_enc.ok());
        const std::string entry6_ogg = std::move(entry6_enc).value();
        auto entry6_mem = slash::platform::ReadStream::open_memory(entry6_ogg);
        REQUIRE(entry6_mem.ok());
        auto entry6_probe = audio::probe_sound_stream(
            std::make_unique<slash::platform::ReadStream>(std::move(entry6_mem).value()),
            "entry6.ogg");
        REQUIRE(entry6_probe.ok());
        auto entry6_snd = std::make_shared<audio::Sound>(std::move(entry6_probe).value());
        entry6_snd->open_stream =
            [entry6_ogg,
             &rt_open_calls]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            if (on_rt_thread) {
                rt_open_calls.fetch_add(1, std::memory_order_relaxed);
            }
            auto m = slash::platform::ReadStream::open_memory(entry6_ogg);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        };
        const auto entry6_stream = audio::sound_stream(entry6_snd);

        audio::StreamFile unpref_sf;
        unpref_sf.kind = audio::StreamFile::Kind::Playlist;
        unpref_sf.loop = false;
        unpref_sf.fade_time = 0.0F;
        unpref_sf.streams = {{"e0"}, {"e1"}, {"e2"}, {"e3"}, {"e4"}, {"e5"}};
        auto unpref_pl =
            audio::playlist_stream({loaded_short.value().stream, loaded_short.value().stream,
                                    loaded_short.value().stream, loaded_short.value().stream,
                                    loaded_short.value().stream, entry6_stream},
                                   unpref_sf)
                ->instantiate(kTestRate, 11);
        audio::Server unpref_srv(kTestRate, audio::SpeakerMode::Stereo);
        const std::uint64_t utok = unpref_srv.bind_consumer();
        REQUIRE(utok != 0);
        audio::detail::set_stream_pool_running_for_testing(unpref_srv, false);
        const auto uid = unpref_srv.start(std::move(unpref_pl), "Master", unity, 0.0, 1.0F);
        REQUIRE(uid != 0);
        rt_open_calls.store(0, std::memory_order_relaxed);
        rt_decoder_open.store(0, std::memory_order_relaxed);
        rt_decoder_read.store(0, std::memory_order_relaxed);
        rt_decoder_seek.store(0, std::memory_order_relaxed);
        rt_mutex_lock.store(0, std::memory_order_relaxed);
        rt_pool_notify.store(0, std::memory_order_relaxed);
        std::vector<Frame> ubuf(512);
        std::size_t parked_frames = 0;
        bool saw_entry6_while_parked = false;
        on_rt_thread = true;
#ifdef SLASH_TEST_COUNT_ALLOCS
        std::size_t unpref_allocs = 0;
        {
            AllocScope const scope;
            for (int step = 0; step < 3; ++step) {
                const auto ures = unpref_srv.mix_realtime_chunk(utok, ubuf);
                parked_frames += ures.frames;
                for (std::size_t k = 0; k < ures.frames; ++k) {
                    if (ubuf[k].left > 0.6F) {
                        saw_entry6_while_parked = true;
                    }
                }
            }
            unpref_allocs = g_alloc_count;
        }
        on_rt_thread = false;
        CHECK(unpref_allocs == 0);
#else
        for (int step = 0; step < 3; ++step) {
            const auto ures = unpref_srv.mix_realtime_chunk(utok, ubuf);
            parked_frames += ures.frames;
            for (std::size_t k = 0; k < ures.frames; ++k) {
                if (ubuf[k].left > 0.6F) {
                    saw_entry6_while_parked = true;
                }
            }
        }
        on_rt_thread = false;
#endif
        CHECK(parked_frames == 1536);
        CHECK_FALSE(saw_entry6_while_parked);
        CHECK(rt_open_calls.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_open.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_read.load(std::memory_order_acquire) == 0);
        CHECK(rt_decoder_seek.load(std::memory_order_acquire) == 0);
        CHECK(rt_mutex_lock.load(std::memory_order_acquire) == 0);
        CHECK(rt_pool_notify.load(std::memory_order_acquire) == 0);
        auto* pb = unpref_srv.playback(uid);
        REQUIRE(pb != nullptr);
        CHECK(pb->is_playing());
        CHECK_FALSE(pb->is_ready());
        CHECK_FALSE(pb->is_failed());
        CHECK(pb->is_waiting());
        bool saw_entry6_after_pump = false;
        for (int iter = 0; iter < 12 && !saw_entry6_after_pump; ++iter) {
            unpref_srv.pump_streams();
            const auto ures = unpref_srv.mix_realtime_chunk(utok, ubuf);
            for (std::size_t k = 0; k < ures.frames; ++k) {
                if (ubuf[k].left > 0.6F) {
                    saw_entry6_after_pump = true;
                    break;
                }
            }
        }
        CHECK(saw_entry6_after_pump);
        REQUIRE(unpref_srv.unbind_consumer(utok));
    }
}

TEST_CASE("Fix wave 3: N3 single preparation owner prevents duplicate slot publication") {
    constexpr int kTestRate = 48000;
    constexpr std::size_t kFrames = 16384;
    std::vector<Frame> samples(kFrames);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const float v = static_cast<float>(i + 1) / static_cast<float>(kFrames + 1);
        samples[i] = {v, v};
    }
    const std::string wav_bytes = audio::encode_wav(samples, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = static_cast<std::int64_t>(kFrames);
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.2, 1.0F);
    REQUIRE(id != 0);

    std::vector<Frame> chunk(512);
    static_cast<void>(server.mix_realtime_chunk(token, chunk));

    std::mutex mu;
    std::condition_variable cv;
    bool paused = false;
    bool resume = false;
    std::uint64_t target_gen = 0;
    struct HookCtx {
        std::mutex* mu = nullptr;
        std::condition_variable* cv = nullptr;
        bool* paused = nullptr;
        bool* resume = nullptr;
        std::uint64_t* target_gen = nullptr;
    } hctx{&mu, &cv, &paused, &resume, &target_gen};

    std::thread ctrl([&] {
        audio::detail::set_stream_after_req_gen_hook_for_testing(
            [](void* raw, std::uint64_t gen) {
                auto* c = static_cast<HookCtx*>(raw);
                std::unique_lock<std::mutex> lock(*c->mu);
                *c->target_gen = gen;
                *c->paused = true;
                c->cv->notify_all();
                c->cv->wait(lock, [c] { return *c->resume; });
            },
            &hctx);
        if (auto* pb = server.playback(id); pb != nullptr) {
            pb->start(0.0);
        }
        audio::detail::set_stream_after_req_gen_hook_for_testing(nullptr, nullptr);
    });

    auto join_and_reset = [&] {
        {
            const std::lock_guard<std::mutex> lock(mu);
            resume = true;
            cv.notify_all();
        }
        if (ctrl.joinable()) {
            ctrl.join();
        }
        audio::detail::set_stream_after_req_gen_hook_for_testing(nullptr, nullptr);
        audio::detail::set_stream_before_fill_hook_for_testing(nullptr, nullptr);
        audio::detail::set_stream_rt_op_hook_for_testing(nullptr, nullptr);
    };
    struct ThreadCleanup {
        std::function<void()> fn;
        ~ThreadCleanup() { fn(); }
    } cleanup{join_and_reset};

    bool saw_paused = false;
    {
        std::unique_lock<std::mutex> lock(mu);
        saw_paused = cv.wait_for(lock, std::chrono::seconds(2), [&] { return paused; });
    }
    REQUIRE(saw_paused);
    std::vector<Frame> pulled;
    std::optional<std::size_t> restart_idx;
    for (int iter = 0; iter < 50 && !restart_idx; ++iter) {
        server.pump_streams();
        static_cast<void>(server.mix_realtime_chunk(token, chunk));
        for (const Frame& f : chunk) {
            if (!restart_idx && f.left > 0.0F && f.left < 0.05F) {
                restart_idx = pulled.size();
            }
            pulled.push_back(f);
        }
        if (!restart_idx) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    REQUIRE(restart_idx.has_value());
    join_and_reset();

    for (int iter = 0; iter < 4; ++iter) {
        static_cast<void>(server.mix_realtime_chunk(token, chunk));
        pulled.insert(pulled.end(), chunk.begin(), chunk.end());
    }
    const auto quantize_16 = [&](std::size_t sample_idx) {
        const float raw = static_cast<float>(sample_idx) / static_cast<float>(kFrames + 1);
        return static_cast<float>(static_cast<std::int16_t>(
                   std::lround(std::clamp(raw, -1.0F, 1.0F) * 32767.0F))) /
               32768.0F;
    };
    const std::size_t start_i = *restart_idx;
    REQUIRE(pulled.size() > start_i + 600);
    for (std::size_t k = 0; k < 600; ++k) {
        CHECK(pulled[start_i + k].left == doctest::Approx(quantize_16(k + 1)).epsilon(1e-7));
    }
    REQUIRE(server.unbind_consumer(token));

    SUBCASE("worker yielding empty fill to control keeps slot pending") {
        audio::Server srv2(kTestRate, audio::SpeakerMode::Stereo);
        const std::uint64_t tok2 = srv2.bind_consumer();
        REQUIRE(tok2 != 0);
        audio::detail::set_stream_pool_running_for_testing(srv2, false);
        const auto id2 = srv2.start(audio::sound_stream(snd)->instantiate(kTestRate, 2), "Master",
                                    unity, 0.2, 1.0F);
        REQUIRE(id2 != 0);
        std::vector<Frame> c2(512);
        static_cast<void>(srv2.mix_realtime_chunk(tok2, c2));

        std::mutex m2;
        std::condition_variable cv2;
        bool ctrl_at_req = false;
        bool ctrl_release = false;
        bool ctrl_entering_lock = false;
        bool ctrl_wait_ok = false;
        bool ctrl_done = false;
        bool worker_entered_before_fill = false;
        bool worker_wait_ok = false;
        bool worker_done = false;
        int seq = 0;
        int worker_enter_seq = 0;
        int ctrl_lock_seq = 0;
        struct Ctx2 {
            std::mutex* m = nullptr;
            std::condition_variable* cv = nullptr;
            bool* ctrl_at_req = nullptr;
            bool* ctrl_release = nullptr;
            bool* ctrl_entering_lock = nullptr;
            bool* ctrl_wait_ok = nullptr;
            bool* worker_entered_before_fill = nullptr;
            bool* worker_wait_ok = nullptr;
            int* seq = nullptr;
            int* worker_enter_seq = nullptr;
            int* ctrl_lock_seq = nullptr;
        } ctx2{&m2,
               &cv2,
               &ctrl_at_req,
               &ctrl_release,
               &ctrl_entering_lock,
               &ctrl_wait_ok,
               &worker_entered_before_fill,
               &worker_wait_ok,
               &seq,
               &worker_enter_seq,
               &ctrl_lock_seq};

        std::thread ctrl2;
        std::thread worker2;
        auto cleanup2 = [&] {
            {
                const std::lock_guard<std::mutex> lock(m2);
                ctrl_release = true;
                ctrl_entering_lock = true;
                cv2.notify_all();
            }
            if (ctrl2.joinable()) {
                ctrl2.join();
            }
            if (worker2.joinable()) {
                worker2.join();
            }
            audio::detail::set_stream_after_req_gen_hook_for_testing(nullptr, nullptr);
            audio::detail::set_stream_before_fill_hook_for_testing(nullptr, nullptr);
            audio::detail::set_stream_rt_op_hook_for_testing(nullptr, nullptr);
        };
        struct Guard2 {
            std::function<void()> fn;
            ~Guard2() { fn(); }
        } g2{cleanup2};

        ctrl2 = std::thread([&] {
            audio::detail::set_stream_after_req_gen_hook_for_testing(
                [](void* raw, std::uint64_t /*gen*/) {
                    auto* c = static_cast<Ctx2*>(raw);
                    std::unique_lock<std::mutex> lock(*c->m);
                    *c->ctrl_at_req = true;
                    c->cv->notify_all();
                    *c->ctrl_wait_ok = c->cv->wait_for(lock, std::chrono::seconds(2),
                                                       [c] { return *c->ctrl_release; });
                },
                &ctx2);
            audio::detail::set_stream_rt_op_hook_for_testing(
                [](void* raw, audio::detail::StreamRtOp op) {
                    if (op == audio::detail::StreamRtOp::MutexLock) {
                        auto* c = static_cast<Ctx2*>(raw);
                        const std::lock_guard<std::mutex> lock(*c->m);
                        if (!*c->ctrl_entering_lock) {
                            *c->ctrl_lock_seq = ++(*c->seq);
                        }
                        *c->ctrl_entering_lock = true;
                        c->cv->notify_all();
                    }
                },
                &ctx2);
            if (auto* pb = srv2.playback(id2); pb != nullptr) {
                pb->start(0.0);
            }
            audio::detail::set_stream_after_req_gen_hook_for_testing(nullptr, nullptr);
            audio::detail::set_stream_rt_op_hook_for_testing(nullptr, nullptr);
            const std::lock_guard<std::mutex> lock(m2);
            ctrl_done = true;
            cv2.notify_all();
        });

        bool reached_req = false;
        {
            std::unique_lock<std::mutex> lock(m2);
            reached_req = cv2.wait_for(lock, std::chrono::seconds(2), [&] { return ctrl_at_req; });
        }
        REQUIRE(reached_req);

        worker2 = std::thread([&] {
            audio::detail::set_stream_before_fill_hook_for_testing(
                [](void* raw) {
                    auto* c = static_cast<Ctx2*>(raw);
                    std::unique_lock<std::mutex> lock(*c->m);
                    *c->worker_entered_before_fill = true;
                    *c->worker_enter_seq = ++(*c->seq);
                    *c->ctrl_release = true;
                    c->cv->notify_all();
                    *c->worker_wait_ok = c->cv->wait_for(lock, std::chrono::seconds(2),
                                                         [c] { return *c->ctrl_entering_lock; });
                },
                &ctx2);
            srv2.pump_streams();
            audio::detail::set_stream_before_fill_hook_for_testing(nullptr, nullptr);
            const std::lock_guard<std::mutex> lock(m2);
            worker_done = true;
            cv2.notify_all();
        });

        bool saw_handoff = false;
        bool snap_ctrl_wait_ok = false;
        bool snap_worker_wait_ok = false;
        int snap_worker_enter_seq = 0;
        int snap_ctrl_lock_seq = 0;
        {
            std::unique_lock<std::mutex> lock(m2);
            saw_handoff = cv2.wait_for(lock, std::chrono::seconds(2), [&] {
                return worker_entered_before_fill && ctrl_entering_lock && worker_done && ctrl_done;
            });
            snap_ctrl_wait_ok = ctrl_wait_ok;
            snap_worker_wait_ok = worker_wait_ok;
            snap_worker_enter_seq = worker_enter_seq;
            snap_ctrl_lock_seq = ctrl_lock_seq;
        }
        REQUIRE(saw_handoff);
        CHECK(snap_ctrl_wait_ok);
        CHECK(snap_worker_wait_ok);
        CHECK(snap_worker_enter_seq > 0);
        CHECK(snap_ctrl_lock_seq > snap_worker_enter_seq);
        cleanup2();
        REQUIRE(worker_done);
        if (auto* pb = srv2.playback(id2); pb != nullptr) {
            CHECK(pb->is_ready());
        }
        std::vector<Frame> out2;
        for (int iter = 0; iter < 4; ++iter) {
            const auto r2 = srv2.mix_realtime_chunk(tok2, c2);
            out2.insert(out2.end(), c2.begin(),
                        c2.begin() + static_cast<std::ptrdiff_t>(r2.frames));
        }
        REQUIRE(out2.size() >= 1024);
        for (std::size_t z = 0; z < 66; ++z) {
            CHECK(out2[z].left == 0.0F);
        }
        for (std::size_t k = 0; k < 600; ++k) {
            CHECK(out2[66 + k].left == doctest::Approx(quantize_16(k + 1)).epsilon(1e-7));
        }
        REQUIRE(srv2.unbind_consumer(tok2));
    }
}

TEST_CASE("Fix wave 2: C3 unbind before pump finishes pending generation beyond ring capacity") {
    constexpr int kTestRate = 48000;
    constexpr std::size_t kTotalFrames = 40000;
    std::vector<Frame> samples(kTotalFrames);
    for (std::size_t i = 0; i < kTotalFrames; ++i) {
        const float v = (i < 33000) ? 0.2F : -0.6F;
        samples[i] = {v, -v};
    }
    const std::string wav_bytes = audio::encode_wav(samples, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = static_cast<std::int64_t>(kTotalFrames);
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::detail::set_stream_pool_running_for_testing(server, false);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.0, 1.0F);
    REQUIRE(id != 0);
    if (auto* pb = server.playback(id); pb != nullptr) {
        pb->start_rt(0.0);
    }
    REQUIRE(server.unbind_consumer(token));

    std::vector<Frame> chunk(512);
    std::size_t mixed = 0;
    bool saw_tail_marker = false;
    while (mixed < 38000) {
        server.mix(chunk);
        mixed += chunk.size();
        if (mixed > 34000) {
            for (const Frame& f : chunk) {
                if (f.left < -0.4F) {
                    saw_tail_marker = true;
                }
            }
        }
    }
    CHECK(saw_tail_marker);
}

TEST_CASE("Fix wave 2: I8 Schedule B 128/129/130/131, stage-6 256/257, and fractional rate") {
    constexpr int kTestRate = 44100;
    audio::StreamFile wide;
    wide.mix_rate_mode = audio::MixRateMode::Custom;
    wide.mix_rate = static_cast<float>(kTestRate);
    wide.buffer_length = 0.006F;

    std::vector<Frame> b_frames(127);
    for (std::size_t i = 0; i < b_frames.size(); ++i) {
        const float v = static_cast<float>(i + 10);
        b_frames[i] = {v, -v};
    }

    for (const int first_pull : {128, 129, 130, 131, 384}) {
        auto playback = audio::generator_stream(wide)->instantiate(
            kTestRate, static_cast<std::uint32_t>(first_pull));
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        const int full_cap = gen->frames_available();
        playback->start(0.0);
        REQUIRE(gen->push_frame(Frame{0.75F, -0.75F}));

        struct HookCtx {
            audio::GeneratorPlayback* gen = nullptr;
            audio::Playback* pb = nullptr;
            const std::vector<Frame>* b = nullptr;
            bool armed = true;
            bool did_restart = false;
        } ctx{gen, playback.get(), &b_frames, true, false};
        audio::detail::set_generator_stage_hook_for_testing(
            [](void* raw, int stage) {
                auto* c = static_cast<HookCtx*>(raw);
                if (stage == 8 && c->armed) {
                    c->armed = false;
                    c->did_restart = true;
                    REQUIRE(c->gen->push_buffer(*c->b));
                    c->pb->start(0.0);
                }
            },
            &ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr); }
        } const reset;

        std::vector<Frame> p1(static_cast<std::size_t>(first_pull));
        std::vector<Frame> p2(128);
        std::vector<Frame> p3(128);
        REQUIRE(playback->mix(p1.data(), 1.0F, first_pull) == first_pull);
        REQUIRE(ctx.did_restart);
        REQUIRE(playback->mix(p2.data(), 1.0F, 128) == 128);
        REQUIRE(playback->mix(p3.data(), 1.0F, 128) == 128);
        CHECK(gen->frames_available() == full_cap);

        std::vector<Frame> all;
        all.insert(all.end(), p1.begin(), p1.end());
        all.insert(all.end(), p2.begin(), p2.end());
        all.insert(all.end(), p3.begin(), p3.end());
        int a_hits = 0;
        std::size_t a_idx = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (std::fabs(all[i].left - 0.75F) < 1e-4F) {
                ++a_hits;
                a_idx = i;
            }
        }
        CAPTURE(first_pull);
        CHECK(a_hits == 1);
        if (first_pull == 131) {
            CHECK(a_idx == 130U);
            for (std::size_t k = 0; k < b_frames.size(); ++k) {
                CHECK(all[131U + k].left == doctest::Approx(b_frames[k].left).epsilon(1e-4));
            }
        } else if (first_pull == 384) {
            CHECK(a_idx == 130U);
            for (std::size_t k = 0; k < b_frames.size(); ++k) {
                CHECK(all[258U + k].left == doctest::Approx(b_frames[k].left).epsilon(1e-4));
            }
            CHECK(all[384U].left == doctest::Approx(b_frames.back().left).epsilon(1e-4));
        } else {
            CHECK(a_idx == 130U);
            for (std::size_t k = 0; k < b_frames.size(); ++k) {
                CHECK(all[131U + k].left == doctest::Approx(b_frames[k].left).epsilon(1e-4));
            }
        }
    }

    for (const int first_pull : {256, 257}) {
        auto playback = audio::generator_stream(wide)->instantiate(
            kTestRate, static_cast<std::uint32_t>(first_pull));
        auto* gen = playback->generator();
        REQUIRE(gen != nullptr);
        playback->start(0.0);

        struct HookCtx {
            audio::GeneratorPlayback* gen = nullptr;
            audio::Playback* pb = nullptr;
            int hits = 0;
        } ctx{gen, playback.get(), 0};
        audio::detail::set_generator_stage_hook_for_testing(
            [](void* raw, int stage) {
                auto* c = static_cast<HookCtx*>(raw);
                if (stage == 6 && ++c->hits == 1) {
                    REQUIRE(c->gen->push_frame(Frame{0.99F, -0.99F}));
                    c->pb->start(0.0);
                    std::vector<Frame> b(128);
                    for (std::size_t i = 0; i < b.size(); ++i) {
                        const float v = 0.1F + static_cast<float>(i) * 0.001F;
                        b[i] = {v, -v};
                    }
                    REQUIRE(c->gen->push_buffer(b));
                    c->pb->start(0.0);
                }
            },
            &ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr); }
        } const reset;

        std::vector<Frame> pull1(static_cast<std::size_t>(first_pull));
        std::vector<Frame> pull2(128);
        std::vector<Frame> pull3(128);
        REQUIRE(playback->mix(pull1.data(), 1.0F, first_pull) == first_pull);
        REQUIRE(playback->mix(pull2.data(), 1.0F, 128) == 128);
        REQUIRE(playback->mix(pull3.data(), 1.0F, 128) == 128);
        CAPTURE(first_pull);
        for (const Frame& f : pull2) {
            CHECK(std::fabs(f.left - 0.99F) > 1e-4F);
        }
        CHECK(std::fabs(pull2[2].left - 0.1F) < 1e-4F);
        CHECK(std::fabs(pull3[1].left - 0.227F) < 1e-3F);
    }

    {
        auto cubic_sample = [](const std::vector<float>& src, std::int64_t idx, float mu) {
            auto at = [&](std::int64_t pos) {
                return (pos >= 0 && static_cast<std::size_t>(pos) < src.size())
                           ? src[static_cast<std::size_t>(pos)]
                           : 0.0F;
            };
            const float y0 = at(idx - 3);
            const float y1 = at(idx - 2);
            const float y2 = at(idx - 1);
            const float y3 = at(idx);
            const float mu2 = mu * mu;
            const float h11 = mu2 * (mu - 1.0F);
            const float z = mu2 - h11;
            const float h01 = z - h11;
            const float h10 = mu - z;
            return y1 + (y2 - y1) * h01 + ((y2 - y0) * h10 + (y3 - y1) * h11) * 0.5F;
        };
        std::vector<float> ref_256(128 + 128, 0.0F);
        ref_256[128] = 0.75F;
        for (std::size_t k = 0; k < b_frames.size(); ++k) {
            ref_256[129 + k] = b_frames[k].left;
        }
        std::vector<float> ref_768(128 + 128 + 128, 0.0F);
        ref_768[128] = 0.75F;
        for (std::size_t k = 0; k < b_frames.size(); ++k) {
            ref_768[256 + k] = b_frames[k].left;
        }
        for (const int first_pull : {256, 768, 769, 770, 771}) {
            auto playback = audio::generator_stream(wide)->instantiate(
                kTestRate, static_cast<std::uint32_t>(first_pull));
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            const int full_cap = gen->frames_available();
            playback->start(0.0);
            REQUIRE(gen->push_frame(Frame{0.75F, -0.75F}));
            struct HookCtx {
                audio::GeneratorPlayback* gen = nullptr;
                audio::Playback* pb = nullptr;
                const std::vector<Frame>* b = nullptr;
                bool armed = true;
            } ctx{gen, playback.get(), &b_frames, true};
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* raw, int stage) {
                    auto* c = static_cast<HookCtx*>(raw);
                    if (stage == 8 && c->armed) {
                        c->armed = false;
                        REQUIRE(c->gen->push_buffer(*c->b));
                        c->pb->start(0.0);
                    }
                },
                &ctx);
            struct ResetHook {
                ~ResetHook() {
                    audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
                }
            } const reset;
            std::vector<Frame> p1(static_cast<std::size_t>(first_pull));
            std::vector<Frame> p2(128);
            std::vector<Frame> p3(128);
            REQUIRE(playback->mix(p1.data(), 0.5F, first_pull) == first_pull);
            REQUIRE_FALSE(ctx.armed);
            REQUIRE(playback->mix(p2.data(), 0.5F, 128) == 128);
            REQUIRE(playback->mix(p3.data(), 0.5F, 128) == 128);
            CHECK(gen->frames_available() == full_cap);
            std::vector<Frame> all;
            all.insert(all.end(), p1.begin(), p1.end());
            all.insert(all.end(), p2.begin(), p2.end());
            all.insert(all.end(), p3.begin(), p3.end());
            const std::vector<float>& ref_src = first_pull == 256 ? ref_256 : ref_768;
            CAPTURE(first_pull);
            const std::size_t check_len = first_pull == 256 ? 512U : 776U;
            for (std::size_t i = 0; i < check_len; ++i) {
                const auto fp = static_cast<std::uint64_t>(i) * 32768ULL;
                const auto idx = static_cast<std::int64_t>(fp >> 16U);
                const float mu = static_cast<float>(fp & 0xFFFFULL) / 65536.0F;
                const float expected = cubic_sample(ref_src, idx, mu);
                CHECK(all[i].left == doctest::Approx(expected).epsilon(1e-3));
            }
            if (first_pull >= 768) {
                CHECK(all[771].left == doctest::Approx(-8.5F).epsilon(1e-3));
            }
        }

        {
            std::vector<float> ref_stage6(128 + 128 + 128, 0.0F);
            for (std::size_t k = 0; k < b_frames.size(); ++k) {
                ref_stage6[256 + k] = b_frames[k].left;
            }
            auto playback = audio::generator_stream(wide)->instantiate(kTestRate, 513);
            auto* gen = playback->generator();
            REQUIRE(gen != nullptr);
            playback->start(0.0);
            struct Stage6Ctx {
                audio::GeneratorPlayback* gen = nullptr;
                audio::Playback* pb = nullptr;
                const std::vector<Frame>* b = nullptr;
                int hits = 0;
            } ctx{gen, playback.get(), &b_frames, 0};
            audio::detail::set_generator_stage_hook_for_testing(
                [](void* raw, int stage) {
                    auto* c = static_cast<Stage6Ctx*>(raw);
                    if (stage == 6 && ++c->hits == 1) {
                        REQUIRE(c->gen->push_frame(Frame{0.99F, -0.99F}));
                        c->pb->start(0.0);
                        REQUIRE(c->gen->push_buffer(*c->b));
                        c->pb->start(0.0);
                    }
                },
                &ctx);
            struct ResetHook {
                ~ResetHook() {
                    audio::detail::set_generator_stage_hook_for_testing(nullptr, nullptr);
                }
            } const reset;
            std::vector<Frame> p1(513);
            std::vector<Frame> p2(128);
            std::vector<Frame> p3(128);
            REQUIRE(playback->mix(p1.data(), 0.5F, 513) == 513);
            REQUIRE(playback->mix(p2.data(), 0.5F, 128) == 128);
            REQUIRE(playback->mix(p3.data(), 0.5F, 128) == 128);
            std::vector<Frame> all;
            all.insert(all.end(), p1.begin(), p1.end());
            all.insert(all.end(), p2.begin(), p2.end());
            all.insert(all.end(), p3.begin(), p3.end());
            for (std::size_t i = 513; i < 640; ++i) {
                const auto fp = static_cast<std::uint64_t>(i) * 32768ULL;
                const auto idx = static_cast<std::int64_t>(fp >> 16U);
                const float mu = static_cast<float>(fp & 0xFFFFULL) / 65536.0F;
                const float expected = cubic_sample(ref_stage6, idx, mu);
                CHECK(all[i].left == doctest::Approx(expected).epsilon(1e-3));
            }
        }
    }
}

TEST_CASE("Fix wave 2: I9 & I10 Randomizer lookahead epoch and conditional retirement") {
    constexpr int kTestRate = 48000;
    std::vector<Frame> samples(2000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = i < 1000 ? Frame{0.5F, 0.5F} : Frame{-0.5F, -0.5F};
    }
    const std::string wav = audio::encode_wav(samples, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = static_cast<std::int64_t>(samples.size());
    snd->streamed = true;
    snd->open_stream = [wav]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::StreamFile rand_sf;
    rand_sf.kind = audio::StreamFile::Kind::Randomizer;
    const auto stream = audio::randomizer_stream({{audio::sound_stream(snd), 1.0F}}, rand_sf);

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(stream->instantiate(kTestRate, 1), "Master", unity, 0.0, 1.0F);
    REQUIRE(id != 0);

    std::vector<Frame> out(512);
    server.mix(out);
    if (auto* pb = server.playback(id); pb != nullptr) {
        pb->start(static_cast<double>(1100) / kTestRate);
    }
    server.mix(out);
    bool saw_positive_leak = false;
    for (int i = 0; i < 64; ++i) {
        if (out[static_cast<std::size_t>(i)].left > 0.1F) {
            saw_positive_leak = true;
        }
    }
    CHECK_FALSE(saw_positive_leak);

    if (auto* pb = server.playback(id); pb != nullptr) {
        pb->start(static_cast<double>(1800) / kTestRate);
    }
    struct RetireCtx {
        audio::Server* server = nullptr;
        audio::Server::PlaybackId id = 0;
        bool restarted = false;
    } rctx{&server, id, false};
    audio::detail::set_server_before_retire_hook_for_testing(
        [](void* raw) {
            auto* c = static_cast<RetireCtx*>(raw);
            if (!c->restarted) {
                c->restarted = true;
                if (auto* pb = c->server->playback(c->id); pb != nullptr) {
                    pb->start(0.0);
                }
            }
        },
        &rctx);
    struct ClearRetire {
        ~ClearRetire() {
            audio::detail::set_server_before_retire_hook_for_testing(nullptr, nullptr);
        }
    } const clear_retire;
    server.mix(out);
    CHECK(rctx.restarted);
    CHECK(server.is_active(id));
}

TEST_CASE("Fix wave 2: I11 exact drain counts at 1, 127, 128, 129, and 200 frames") {
    constexpr int kTestRate = 48000;
    for (const std::size_t len : {1U, 127U, 128U, 129U, 200U}) {
        std::vector<Frame> data(len);
        for (std::size_t i = 0; i < len; ++i) {
            const float v = 0.1F + static_cast<float>(i) * 0.002F;
            data[i] = {v, -v};
        }
        const std::string bytes = audio::encode_wav(data, kTestRate, 16, 1);
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(len);
        snd->streamed = true;
        snd->open_stream =
            [bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            auto m = slash::platform::ReadStream::open_memory(bytes);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        };

        for (const int pull_size : {1, 128}) {
            auto pb = audio::sound_stream(snd)->instantiate(kTestRate, 1);
            pb->start(0.0);
            std::vector<Frame> collected;
            std::vector<Frame> chunk(static_cast<std::size_t>(pull_size));
            int total = 0;
            for (int iter = 0; iter < 512; ++iter) {
                const int got = pb->mix(chunk.data(), 1.0F, pull_size);
                if (got <= 0) {
                    break;
                }
                collected.insert(collected.end(), chunk.begin(), chunk.begin() + got);
                total += got;
                if (got < pull_size) {
                    break;
                }
            }
            CAPTURE(len);
            CAPTURE(pull_size);
            CHECK(total == static_cast<int>(len + 2));
            REQUIRE(collected.size() == len + 2);
            CHECK(collected[len + 1].left == doctest::Approx(data.back().left).epsilon(1e-3));
        }
    }
}

TEST_CASE("Fix wave 2: I13 leading wrap updates immediately on first 128-frame pop") {
    constexpr int kTestRate = 48000;
    std::vector<Frame> data(512, Frame{0.25F, 0.25F});
    const std::string bytes = audio::encode_wav(data, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = static_cast<std::int64_t>(data.size());
    snd->streamed = true;
    snd->open_stream = [bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile bwd;
    bwd.loop_mode = audio::LoopMode::Backward;
    bwd.loop_begin = 128;
    bwd.loop_end = 512;
    auto pb = audio::sound_stream(snd, bwd)->instantiate(kTestRate, 1);
    pb->start(0.0);
    std::vector<Frame> out(128);
    CHECK(pb->mix(out.data(), 1.0F, 128) == 128);
    CHECK(pb->loop_count() == 1);
}

TEST_CASE("Fix wave 2: I14 Vorbis loop keeps playing after source replacement") {
    constexpr int kTestRate = 44100;
    const std::string ogg_bytes = make_test_ogg(kTestRate, 4096);
    std::atomic<bool> corrupted{false};
    auto mem = slash::platform::ReadStream::open_memory(ogg_bytes);
    REQUIRE(mem.ok());
    auto probed = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(mem).value()), "loop.ogg");
    REQUIRE(probed.ok());
    auto snd = std::make_shared<audio::Sound>(std::move(probed).value());
    snd->open_stream =
        [ogg_bytes, &corrupted]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(
            corrupted.load(std::memory_order_acquire) ? std::string("corrupt") : ogg_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile sf;
    sf.loop = true;
    sf.loop_offset = 0.0;
    auto pb = audio::sound_stream(snd, sf)->instantiate(kTestRate, 1);
    pb->start(0.0);
    corrupted.store(true, std::memory_order_release);

    std::vector<Frame> out(512);
    bool saw_post_wrap_audio = false;
    for (int i = 0; i < 20; ++i) {
        CHECK(pb->mix(out.data(), 1.0F, 512) == 512);
        if (i >= 10) {
            for (const Frame& f : out) {
                if (std::fabs(f.left) > 1e-4F) {
                    saw_post_wrap_audio = true;
                }
            }
        }
    }
    CHECK(saw_post_wrap_audio);
    CHECK(pb->loop_count() >= 1);
}

TEST_CASE("Fix wave 2: I14 atomic hot-reload keeps old voice when candidate reopen fails") {
    constexpr int kTestRate = 48000;
    const std::string wav_a =
        audio::encode_wav(std::vector<Frame>(4096, Frame{0.3F, 0.3F}), kTestRate, 16, 1);
    const std::string wav_b =
        audio::encode_wav(std::vector<Frame>(4096, Frame{-0.6F, -0.6F}), kTestRate, 16, 1);
    const std::string stream_cfg =
        R"({"format": 1, "source": "loop.wav", "load_mode": "stream", "loop_mode": "forward", "loop_begin": 0, "loop_end": 4096})";
    std::atomic<int> version{1};
    std::atomic<bool> fail_reopen{false};
    slash::asset::FileSource src{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            if (path == "loop.audio.json") {
                return stream_cfg;
            }
            return version.load() == 1 ? wav_a : wav_b;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            if (path == "loop.audio.json") {
                return slash::asset::FileStamp{
                    .modified = 1, .size = static_cast<std::uint64_t>(stream_cfg.size())};
            }
            const int v = version.load();
            return slash::asset::FileStamp{
                .modified = v, .size = static_cast<std::uint64_t>((v == 1 ? wav_a : wav_b).size())};
        },
        .open = [&](std::string_view path)
            -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            if (path == "loop.wav" && fail_reopen.load(std::memory_order_acquire)) {
                return make_error(slash::ErrorCode::PlatformFailure, "reopen failed");
            }
            const std::string& bytes =
                path == "loop.audio.json" ? stream_cfg : (version.load() == 1 ? wav_a : wav_b);
            auto m = slash::platform::ReadStream::open_memory(bytes);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    slash::asset::Assets assets(src);
    slash::world::ComponentRegistry comps;
    slash::world::register_builtin_components(comps);
    slash::world::World world(comps);
    audio::install(world, assets);
    auto made = world.create("loop");
    REQUIRE(made.ok());
    slash::world::SoundPlayer sp;
    sp.stream = "loop.audio.json";
    sp.autoplay = true;
    world.ecs().emplace<slash::world::SoundPlayer>(made.value(), sp);

    std::vector<Frame> last_frames;
    audio::set_sink(world, [&](std::span<const Frame> frames, audio::SpeakerMode) {
        last_frames.assign(frames.begin(), frames.end());
    });
    world.step(0.02);
    REQUIRE_FALSE(last_frames.empty());
    CHECK(last_frames.back().left > 0.15F);

    version.store(2);
    fail_reopen.store(false);
    REQUIRE_FALSE(assets.poll().empty());
    fail_reopen.store(true);
    world.step(0.02);
    CHECK(last_frames.back().left > 0.15F);

    const std::string sync_cfg =
        R"({"format": 1, "synchronized": [{"stream": "loop.audio.json", "volume_db": 0}]})";
    std::atomic<bool> fail_sync_reopen{false};
    std::atomic<int> sync_ver{1};
    slash::asset::FileSource sync_src{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            if (path == "sync.audio.json") {
                return sync_cfg;
            }
            if (path == "loop.audio.json") {
                return stream_cfg;
            }
            return sync_ver.load() == 1 ? wav_a : wav_b;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            if (path == "sync.audio.json") {
                return slash::asset::FileStamp{.modified = 1,
                                               .size = static_cast<std::uint64_t>(sync_cfg.size())};
            }
            if (path == "loop.audio.json") {
                return slash::asset::FileStamp{
                    .modified = 1, .size = static_cast<std::uint64_t>(stream_cfg.size())};
            }
            const int v = sync_ver.load();
            return slash::asset::FileStamp{
                .modified = v, .size = static_cast<std::uint64_t>((v == 1 ? wav_a : wav_b).size())};
        },
        .open = [&](std::string_view path)
            -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            if (path == "loop.wav" && fail_sync_reopen.load(std::memory_order_acquire)) {
                return make_error(slash::ErrorCode::PlatformFailure, "sync child open failed");
            }
            const std::string& bytes =
                path == "sync.audio.json"
                    ? sync_cfg
                    : (path == "loop.audio.json" ? stream_cfg
                                                 : (sync_ver.load() == 1 ? wav_a : wav_b));
            auto m = slash::platform::ReadStream::open_memory(bytes);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    slash::asset::Assets sync_assets(sync_src);
    slash::world::World sync_world(comps);
    audio::install(sync_world, sync_assets);
    auto smade = sync_world.create("sync_loop");
    REQUIRE(smade.ok());
    slash::world::SoundPlayer ssp;
    ssp.stream = "sync.audio.json";
    ssp.autoplay = true;
    sync_world.ecs().emplace<slash::world::SoundPlayer>(smade.value(), ssp);
    std::vector<Frame> slast;
    audio::set_sink(sync_world, [&](std::span<const Frame> frames, audio::SpeakerMode) {
        slast.assign(frames.begin(), frames.end());
    });
    sync_world.step(0.02);
    REQUIRE_FALSE(slast.empty());
    CHECK(slast.back().left > 0.15F);
    sync_ver.store(2);
    REQUIRE_FALSE(sync_assets.poll().empty());
    fail_sync_reopen.store(true);
    sync_world.step(0.02);
    CHECK(slast.back().left > 0.15F);

    auto short_mem = std::make_shared<audio::Sound>();
    short_mem->format = audio::Sound::Format::Wav;
    short_mem->mix_rate = kTestRate;
    short_mem->channels = 2;
    short_mem->frames = 1;
    short_mem->samples = {0.5F, -0.5F};
    audio::StreamFile one_sf;
    one_sf.kind = audio::StreamFile::Kind::Synchronized;
    one_sf.streams = {{"tiny", 1.0F, 0.0F}};
    auto one_sync_pb = audio::synchronized_stream({audio::sound_stream(short_mem)}, one_sf)
                           ->instantiate(kTestRate, 7);
    one_sync_pb->start(0.0);
    CHECK(one_sync_pb->is_ready());
    CHECK_FALSE(one_sync_pb->is_failed());
    std::vector<Frame> one_out(8);
    CHECK(one_sync_pb->mix(one_out.data(), 1.0F, 8) == 8);
    CHECK(one_out[2].left == doctest::Approx(0.5F).epsilon(1e-5));
    CHECK(one_out[2].right == doctest::Approx(-0.5F).epsilon(1e-5));

    const std::string one_wav_bytes =
        audio::encode_wav(std::vector<Frame>{{0.5F, -0.5F}}, kTestRate, 16, 1);
    const std::string long_pl_wav =
        audio::encode_wav(std::vector<Frame>(4096, Frame{0.2F, -0.2F}), kTestRate, 16, 1);
    const std::string pl_entry_cfg =
        R"({"format": 1, "source": "entry.wav", "load_mode": "memory"})";
    const std::string pl_one_cfg =
        R"({"format": 1, "loop": false, "playlist": [{"stream": "entry.audio.json"}]})";
    std::atomic<int> pl_ver{1};
    auto pl_bytes_of = [&](std::string_view p) -> const std::string* {
        if (p == "entry.wav") {
            return pl_ver.load(std::memory_order_acquire) == 1 ? &long_pl_wav : &one_wav_bytes;
        }
        if (p == "entry.audio.json") {
            return &pl_entry_cfg;
        }
        if (p == "pl_one.audio.json") {
            return &pl_one_cfg;
        }
        return nullptr;
    };
    slash::asset::FileSource pl_src{
        .read = [&](std::string_view p) -> slash::Result<std::string> {
            if (const std::string* b = pl_bytes_of(p)) {
                return *b;
            }
            return make_error(slash::ErrorCode::NotFound, std::string(p));
        },
        .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
            const std::string* b = pl_bytes_of(p);
            if (b == nullptr) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{
                .modified = p == "entry.wav" ? pl_ver.load(std::memory_order_acquire) : 1,
                .size = static_cast<std::uint64_t>(b->size())};
        },
    };
    slash::asset::Assets pl_assets(pl_src);
    slash::world::ComponentRegistry pl_comps;
    slash::world::register_builtin_components(pl_comps);
    slash::world::World pl_world(pl_comps);
    audio::Settings pl_settings = audio::settings(pl_world);
    pl_settings.mix_rate = kTestRate;
    audio::install(pl_world, pl_assets, pl_settings);
    auto pl_made = pl_world.create("pl_one");
    REQUIRE(pl_made.ok());
    slash::world::SoundPlayer pl_sp;
    pl_sp.stream = "pl_one.audio.json";
    pl_sp.autoplay = true;
    pl_world.ecs().emplace<slash::world::SoundPlayer>(pl_made.value(), pl_sp);
    std::vector<Frame> pl_last;
    audio::set_sink(pl_world, [&](std::span<const Frame> frames, audio::SpeakerMode) {
        pl_last.assign(frames.begin(), frames.end());
    });
    pl_world.step(0.02);
    REQUIRE_FALSE(pl_last.empty());
    CHECK(pl_last.back().left == doctest::Approx(0.2F).epsilon(1e-2));
    pl_ver.store(2, std::memory_order_release);
    REQUIRE_FALSE(pl_assets.poll().empty());
    pl_world.step(0.02);
    bool saw_one_marker = false;
    for (const Frame& f : pl_last) {
        if (f.left > 0.45F && f.right < -0.45F) {
            saw_one_marker = true;
            break;
        }
    }
    CHECK(saw_one_marker);

    auto failing_leaf_snd = std::make_shared<audio::Sound>();
    failing_leaf_snd->format = audio::Sound::Format::Wav;
    failing_leaf_snd->mix_rate = kTestRate;
    failing_leaf_snd->channels = 2;
    failing_leaf_snd->frames = 1024;
    failing_leaf_snd->streamed = true;
    failing_leaf_snd->open_stream =
        []() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        return make_error(slash::ErrorCode::PlatformFailure, "failing leaf");
    };
    const auto failing_leaf = audio::sound_stream(failing_leaf_snd);

    audio::StreamFile ia_sf;
    ia_sf.kind = audio::StreamFile::Kind::Interactive;
    ia_sf.initial_clip = 0;
    ia_sf.clips = {{.name = "bad", .stream = "bad"}};
    auto ia_pb = audio::interactive_stream({failing_leaf}, ia_sf)->instantiate(kTestRate, 3);
    ia_pb->start(0.0);
    CHECK_FALSE(ia_pb->is_ready());
    CHECK(ia_pb->is_failed());

    auto graph = std::make_shared<audio::SoundGraph>();
    graph->length = 1.0;
    audio::GraphNode wave_node;
    wave_node.name = "w";
    wave_node.type = audio::GraphNodeType::Wave;
    wave_node.stream = "bad";
    graph->nodes.push_back(std::move(wave_node));
    graph->left = {.node = 0};
    graph->right = {.node = 0};
    audio::StreamFile gr_sf;
    gr_sf.kind = audio::StreamFile::Kind::Graph;
    gr_sf.graph = graph;
    auto gr_pb = audio::graph_stream(graph, {failing_leaf})->instantiate(kTestRate, 4);
    gr_pb->start(0.0);
    CHECK_FALSE(gr_pb->is_ready());
    CHECK(gr_pb->is_failed());
}

TEST_CASE("Fix wave 3: I14 RT deferred Vorbis reload keeps old voice when seek fails") {
    constexpr int kTestRate = 44100;
    std::vector<float> old_stereo(static_cast<std::size_t>(kTestRate) * 4 * 2);
    std::vector<float> new_stereo(static_cast<std::size_t>(kTestRate) * 4 * 2);
    for (std::size_t i = 0; i < static_cast<std::size_t>(kTestRate) * 4; ++i) {
        old_stereo[i * 2] = 0.25F;
        old_stereo[i * 2 + 1] = -0.25F;
        new_stereo[i * 2] = -0.55F;
        new_stereo[i * 2 + 1] = 0.55F;
    }
    auto old_enc = slash::soundtrack::encode_ogg(old_stereo, kTestRate, 0.5, 21);
    REQUIRE(old_enc.ok());
    const std::string ogg_4s_old = std::move(old_enc).value();
    auto new_enc = slash::soundtrack::encode_ogg(new_stereo, kTestRate, 0.5, 23);
    REQUIRE(new_enc.ok());
    const std::string ogg_4s_new = std::move(new_enc).value();
    const std::string ogg_1s = make_test_ogg(kTestRate, static_cast<std::size_t>(kTestRate));
    const std::string cfg =
        R"({"format": 1, "source": "song.ogg", "load_mode": "stream", "loop": true, "loop_offset": 2.0})";

    std::atomic<int> version{1};
    std::atomic<int> v2_opens{0};
    auto content_of = [&](std::string_view p) -> const std::string* {
        if (p == "song.audio.json") {
            return &cfg;
        }
        if (p == "song.ogg") {
            const int v = version.load(std::memory_order_acquire);
            return v == 1 ? &ogg_4s_old : (v == 2 ? &ogg_1s : &ogg_4s_new);
        }
        return nullptr;
    };
    slash::asset::FileSource src{
        .read = [&](std::string_view p) -> slash::Result<std::string> {
            if (const std::string* b = content_of(p)) {
                return *b;
            }
            return make_error(slash::ErrorCode::NotFound, std::string(p));
        },
        .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
            if (p == "song.audio.json") {
                return slash::asset::FileStamp{.modified = 1,
                                               .size = static_cast<std::uint64_t>(cfg.size())};
            }
            if (p == "song.ogg") {
                const int v = version.load(std::memory_order_acquire);
                const std::string* b = v == 1 ? &ogg_4s_old : &ogg_4s_new;
                return slash::asset::FileStamp{.modified = v,
                                               .size = static_cast<std::uint64_t>(b->size())};
            }
            return std::nullopt;
        },
        .open =
            [&](std::string_view p) -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            const std::string* b = content_of(p);
            if (p == "song.ogg" && version.load(std::memory_order_acquire) == 2) {
                b = v2_opens.fetch_add(1, std::memory_order_relaxed) == 0 ? &ogg_4s_old : &ogg_1s;
            }
            if (b == nullptr) {
                return make_error(slash::ErrorCode::NotFound, std::string(p));
            }
            auto m = slash::platform::ReadStream::open_memory(*b);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        },
    };
    slash::asset::Assets assets(src);
    slash::world::ComponentRegistry comps;
    slash::world::register_builtin_components(comps);
    slash::world::World world(comps);
    audio::install(world, assets);
    audio::Server* srv = audio::server(world);
    REQUIRE(srv != nullptr);
    const std::uint64_t tok = srv->bind_consumer();
    REQUIRE(tok != 0);
    audio::detail::set_stream_pool_running_for_testing(*srv, false);

    auto made = world.create("song");
    REQUIRE(made.ok());
    slash::world::SoundPlayer sp;
    sp.stream = "song.audio.json";
    sp.autoplay = true;
    world.ecs().emplace<slash::world::SoundPlayer>(made.value(), sp);

    world.step(0.02);
    std::vector<Frame> chunk(512);
    for (int i = 0; i < 140; ++i) {
        srv->pump_streams();
        static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
    }
    double max_pos = 0.0;
    for (const auto& info : audio::players(world)) {
        max_pos = std::max(max_pos, info.position);
    }
    REQUIRE(max_pos > 1.3);

    version.store(2, std::memory_order_release);
    REQUIRE_FALSE(assets.poll().empty());
    world.step(0.02);

    bool saw_error = false;
    bool old_audible = false;
    for (int i = 0; i < 40 && !saw_error; ++i) {
        srv->pump_streams();
        static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
        for (const Frame& f : chunk) {
            if (f.left > 0.1F && f.left < 0.4F) {
                old_audible = true;
            }
        }
        world.step(0.02);
        for (const auto& info : audio::players(world)) {
            if (!info.error.empty()) {
                saw_error = true;
            }
        }
    }
    CHECK(saw_error);
    CHECK(old_audible);
    CHECK(srv->is_active(1));
    srv->pump_streams();
    static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
    bool old_audible_post_error = false;
    for (const Frame& f : chunk) {
        if (f.left > 0.1F && f.left < 0.4F) {
            old_audible_post_error = true;
            break;
        }
    }
    CHECK(old_audible_post_error);

    version.store(3, std::memory_order_release);
    REQUIRE_FALSE(assets.poll().empty());
    world.step(0.02);
    bool new_audible = false;
    for (int i = 0; i < 80 && !new_audible; ++i) {
        srv->pump_streams();
        world.step(0.02);
        static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
        for (const Frame& f : chunk) {
            if (f.left < -0.35F) {
                new_audible = true;
            }
        }
    }
    CHECK(new_audible);
    for (int i = 0; i < 4; ++i) {
        static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
        srv->pump_events();
    }
    CHECK(srv->playback_count() == 1);
    REQUIRE(srv->unbind_consumer(tok));
}

TEST_CASE("Fix wave 2: I15 async reopen error terminates generation without silent hang") {
    constexpr int kTestRate = 48000;
    const std::string wav_bytes = make_sine_wav(kTestRate, 8192, 440.0F);
    std::atomic<bool> fail_open{false};
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = 8192;
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes, &fail_open]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        if (fail_open.load(std::memory_order_acquire)) {
            return make_error(slash::ErrorCode::PlatformFailure, "simulated open failure");
        }
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    fail_open.store(true, std::memory_order_release);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.0, 1.0F);
    REQUIRE(id != 0);
    std::vector<Frame> buf(512);
    static_cast<void>(server.mix_realtime_chunk(token, buf));
    server.pump_events();
    CHECK_FALSE(server.is_active(id));
    REQUIRE(server.unbind_consumer(token));

    const std::string short_ogg = make_test_ogg(44100, 4096);
    auto ogg_mem = slash::platform::ReadStream::open_memory(short_ogg);
    REQUIRE(ogg_mem.ok());
    auto ogg_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(ogg_mem).value()), "short.ogg");
    REQUIRE(ogg_probe.ok());
    auto bad_ogg_snd = std::make_shared<audio::Sound>(std::move(ogg_probe).value());
    bad_ogg_snd->frames = 44100;
    bad_ogg_snd->open_stream =
        [short_ogg]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(short_ogg);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    CHECK_FALSE(audio::decode_frames(*bad_ogg_snd).ok());

    auto longer_ogg_snd = std::make_shared<audio::Sound>(*bad_ogg_snd);
    longer_ogg_snd->frames = 1024;
    CHECK_FALSE(audio::decode_frames(*longer_ogg_snd).ok());

    const std::string short_wav = make_sine_wav(48000, 1024, 440.0F);
    auto wav_mem = slash::platform::ReadStream::open_memory(short_wav);
    REQUIRE(wav_mem.ok());
    auto wav_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(wav_mem).value()), "short.wav");
    REQUIRE(wav_probe.ok());
    auto bad_wav = std::make_shared<audio::Sound>(std::move(wav_probe).value());
    bad_wav->open_stream =
        [short_wav]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(short_wav);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    bad_wav->frames = 2048;
    CHECK_FALSE(audio::decode_frames(*bad_wav).ok());
    bad_wav->frames = 512;
    CHECK_FALSE(audio::decode_frames(*bad_wav).ok());

    const std::string ogg_1s = make_test_ogg(44100, 44100);
    auto wprobe_mem = slash::platform::ReadStream::open_memory(ogg_1s);
    REQUIRE(wprobe_mem.ok());
    auto wprobe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(wprobe_mem).value()), "trunc.ogg");
    REQUIRE(wprobe.ok());
    auto trunc_loop_snd = std::make_shared<audio::Sound>(std::move(wprobe).value());
    trunc_loop_snd->frames = 44100 * 4;
    trunc_loop_snd->open_stream =
        [ogg_1s]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(ogg_1s);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile trunc_sf;
    trunc_sf.loop = true;
    trunc_sf.loop_offset = 2.0;
    audio::Server wsrv(44100, audio::SpeakerMode::Stereo);
    const std::uint64_t wtok = wsrv.bind_consumer();
    REQUIRE(wtok != 0);
    const auto wid =
        wsrv.start(audio::sound_stream(trunc_loop_snd, trunc_sf)->instantiate(44100, 9), "Master",
                   unity, 0.0, 1.0F);
    REQUIRE(wid != 0);
    bool saw_initial_pcm = false;
    std::vector<Frame> wchunk(512);
    for (int i = 0; i < 200 && wsrv.is_active(wid); ++i) {
        wsrv.pump_streams();
        static_cast<void>(wsrv.mix_realtime_chunk(wtok, wchunk));
        if (i < 10) {
            for (const Frame& f : wchunk) {
                if (std::fabs(f.left) > 1e-4F) {
                    saw_initial_pcm = true;
                }
            }
        }
        wsrv.pump_events();
        if (i % 10 == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    CHECK(saw_initial_pcm);
    CHECK_FALSE(wsrv.is_active(wid));
    REQUIRE(wsrv.unbind_consumer(wtok));
}

TEST_CASE("Fix wave 2: I16 sync late Vorbis loop completes without silence padding") {
    constexpr int kTestRate = 44100;
    const std::size_t total_frames = static_cast<std::size_t>(kTestRate) * 4;
    const std::string ogg_bytes = make_test_ogg(kTestRate, total_frames);
    auto ogg_mem = slash::platform::ReadStream::open_memory(ogg_bytes);
    REQUIRE(ogg_mem.ok());
    auto probed = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(ogg_mem).value()), "late.ogg");
    REQUIRE(probed.ok());
    auto snd = std::make_shared<audio::Sound>(std::move(probed).value());
    snd->open_stream =
        [ogg_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(ogg_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile sf;
    sf.loop = true;
    sf.loop_offset = static_cast<double>(total_frames - 48) / kTestRate;
    auto pb = audio::sound_stream(snd, sf)->instantiate(kTestRate, 1);
    pb->start(sf.loop_offset);
    std::vector<Frame> out(512);
    CHECK(pb->mix(out.data(), 1.0F, 512) == 512);
    int nonzero_after_wrap = 0;
    for (int i = 100; i < 512; ++i) {
        if (std::fabs(out[static_cast<std::size_t>(i)].left) > 1e-4F) {
            ++nonzero_after_wrap;
        }
    }
    CHECK(nonzero_after_wrap > 100);

    std::vector<float> marked_stereo(total_frames * 2);
    for (std::size_t i = 0; i < total_frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kTestRate);
        float seg = -0.25F;
        if (t < 0.5) {
            seg = -0.25F;
        } else if (t < 1.0) {
            seg = 0.40F;
        } else if (t < 1.5) {
            seg = -0.65F;
        } else if (t < 2.0) {
            seg = 0.85F;
        } else if (t < 2.5) {
            seg = 0.25F;
        } else if (t < 3.0) {
            seg = 0.55F;
        } else if (t < 3.2) {
            seg = 0.30F;
        } else if (t < 3.6) {
            seg = 0.75F;
        } else {
            seg = -0.45F;
        }
        marked_stereo[i * 2] = seg;
        marked_stereo[i * 2 + 1] = -seg;
    }
    auto marked_enc = slash::soundtrack::encode_ogg(marked_stereo, kTestRate, 0.5, 19);
    REQUIRE(marked_enc.ok());
    const std::string marked_ogg = std::move(marked_enc).value();
    auto m_mem = slash::platform::ReadStream::open_memory(marked_ogg);
    REQUIRE(m_mem.ok());
    auto m_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(m_mem).value()), "marked.ogg");
    REQUIRE(m_probe.ok());
    auto m_snd = std::make_shared<audio::Sound>(std::move(m_probe).value());
    m_snd->open_stream =
        [marked_ogg]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(marked_ogg);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile beat_sf;
    beat_sf.loop = true;
    beat_sf.bpm = 60.0;
    beat_sf.beat_count = 3;
    beat_sf.loop_offset = 2.1;

    audio::Server beat_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t beat_tok = beat_srv.bind_consumer();
    REQUIRE(beat_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(beat_srv, false);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto beat_id =
        beat_srv.start(audio::sound_stream(m_snd, beat_sf)->instantiate(kTestRate, 3), "Master",
                       unity, 2.95, 1.0F);
    REQUIRE(beat_id != 0);
    bool saw_pre_wrap = false;
    bool confirmed_wrap = false;
    int run = 0;
    int max_wrapped_run = 0;
    std::vector<Frame> chunk(512);
    for (int i = 0; i < 250; ++i) {
        beat_srv.pump_streams();
        static_cast<void>(beat_srv.mix_realtime_chunk(beat_tok, chunk));
        if (const auto* pb_now = beat_srv.playback(beat_id);
            pb_now != nullptr && pb_now->loop_count() >= 1) {
            confirmed_wrap = true;
        }
        for (const Frame& f : chunk) {
            if (!confirmed_wrap && f.left > 0.45F && f.left < 0.65F) {
                saw_pre_wrap = true;
            }
            if (confirmed_wrap && f.left > 0.15F && f.left < 0.35F) {
                ++run;
                max_wrapped_run = std::max(max_wrapped_run, run);
            } else {
                run = 0;
            }
        }
    }
    CHECK(saw_pre_wrap);
    CHECK(confirmed_wrap);
    CHECK(max_wrapped_run >= 100);
    REQUIRE(beat_srv.unbind_consumer(beat_tok));

    audio::StreamFile past_beat_sf;
    past_beat_sf.loop = true;
    past_beat_sf.bpm = 60.0;
    past_beat_sf.beat_count = 1;
    past_beat_sf.loop_offset = 3.2;
    audio::Server past_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t past_tok = past_srv.bind_consumer();
    REQUIRE(past_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(past_srv, false);
    const auto past_id =
        past_srv.start(audio::sound_stream(m_snd, past_beat_sf)->instantiate(kTestRate, 5),
                       "Master", unity, 3.15, 1.0F);
    REQUIRE(past_id != 0);
    bool past_saw_eof_seg = false;
    bool past_confirmed_wrap = false;
    int past_run = 0;
    int max_past_run = 0;
    for (int i = 0; i < 360; ++i) {
        past_srv.pump_streams();
        static_cast<void>(past_srv.mix_realtime_chunk(past_tok, chunk));
        if (const auto* pb_now = past_srv.playback(past_id);
            pb_now != nullptr && pb_now->loop_count() >= 1) {
            past_confirmed_wrap = true;
        }
        for (const Frame& f : chunk) {
            if (!past_confirmed_wrap && f.left < -0.35F) {
                past_saw_eof_seg = true;
            }
            if (past_confirmed_wrap && f.left > 0.65F) {
                ++past_run;
                max_past_run = std::max(max_past_run, past_run);
            } else {
                past_run = 0;
            }
        }
    }
    CHECK(past_saw_eof_seg);
    CHECK(past_confirmed_wrap);
    CHECK(max_past_run >= 500);
    REQUIRE(past_srv.unbind_consumer(past_tok));

    const std::size_t short_total = static_cast<std::size_t>(kTestRate) / 2;
    std::vector<float> ctrl_stereo(short_total * 2);
    for (std::size_t i = 0; i < short_total; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kTestRate);
        const float seg = t < 0.1 ? -0.50F : (t < 0.2 ? 0.50F : -0.20F);
        ctrl_stereo[i * 2] = seg;
        ctrl_stereo[i * 2 + 1] = -seg;
    }
    auto ctrl_enc = slash::soundtrack::encode_ogg(ctrl_stereo, kTestRate, 0.5, 43);
    REQUIRE(ctrl_enc.ok());
    const std::string ctrl_ogg = std::move(ctrl_enc).value();
    auto ctrl_mem = slash::platform::ReadStream::open_memory(ctrl_ogg);
    REQUIRE(ctrl_mem.ok());
    auto ctrl_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(ctrl_mem).value()), "ctrl.ogg");
    REQUIRE(ctrl_probe.ok());
    auto ctrl_snd = std::make_shared<audio::Sound>(std::move(ctrl_probe).value());
    ctrl_snd->open_stream =
        [ctrl_ogg]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(ctrl_ogg);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile ctrl_beat_sf;
    ctrl_beat_sf.loop = true;
    ctrl_beat_sf.bpm = 600.0;
    ctrl_beat_sf.beat_count = 2;
    ctrl_beat_sf.loop_offset = 0.02;
    audio::Server ctrl_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t ctrl_tok = ctrl_srv.bind_consumer();
    REQUIRE(ctrl_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(ctrl_srv, false);
    const auto ctrl_id =
        ctrl_srv.start(audio::sound_stream(ctrl_snd, ctrl_beat_sf)->instantiate(kTestRate, 9),
                       "Master", unity, 0.12, 1.0F);
    REQUIRE(ctrl_id != 0);
    if (const auto* cpb = ctrl_srv.playback(ctrl_id); cpb != nullptr) {
        CHECK(cpb->is_ready());
    }
    bool ctrl_saw_pre = false;
    bool ctrl_confirmed_wrap = false;
    int ctrl_run = 0;
    int max_ctrl_run = 0;
    for (int i = 0; i < 60; ++i) {
        ctrl_srv.pump_streams();
        static_cast<void>(ctrl_srv.mix_realtime_chunk(ctrl_tok, chunk));
        if (const auto* cpb = ctrl_srv.playback(ctrl_id);
            cpb != nullptr && cpb->loop_count() >= 1) {
            ctrl_confirmed_wrap = true;
        }
        for (const Frame& f : chunk) {
            if (!ctrl_confirmed_wrap && f.left > 0.35F) {
                ctrl_saw_pre = true;
            }
            if (ctrl_confirmed_wrap && f.left < -0.35F) {
                ++ctrl_run;
                max_ctrl_run = std::max(max_ctrl_run, ctrl_run);
            } else {
                ctrl_run = 0;
            }
        }
    }
    CHECK(ctrl_saw_pre);
    CHECK(ctrl_confirmed_wrap);
    CHECK(max_ctrl_run >= 100);
    REQUIRE(ctrl_srv.unbind_consumer(ctrl_tok));

    auto make_marked_mp3 = [](std::size_t frame_count) {
        std::string mp3;
        mp3.reserve(frame_count * 417);
        for (std::size_t f = 0; f < frame_count; ++f) {
            std::array<std::uint8_t, 417> pkt{};
            pkt[0] = 0xFF;
            pkt[1] = 0xFB;
            pkt[2] = 0x90;
            pkt[3] = 0xC0;
            auto write_bits = [&](std::size_t& bit_pos, std::uint32_t value, int bits) {
                for (int b = bits - 1; b >= 0; --b) {
                    const std::size_t byte_idx = 4 + (bit_pos >> 3U);
                    const unsigned shift = 7U - static_cast<unsigned>(bit_pos & 7U);
                    if (((value >> static_cast<unsigned>(b)) & 1U) != 0U) {
                        pkt[byte_idx] |= static_cast<std::uint8_t>(1U << shift);
                    }
                    ++bit_pos;
                }
            };
            std::size_t bit = 0;
            write_bits(bit, 0, 9);
            write_bits(bit, 0, 5);
            write_bits(bit, 0, 4);
            const std::uint32_t gain = f < 55 ? 140U : 185U;
            for (int g = 0; g < 2; ++g) {
                write_bits(bit, 16, 12);
                write_bits(bit, 1, 9);
                write_bits(bit, gain, 8);
                write_bits(bit, 0, 4);
                write_bits(bit, 0, 1);
                write_bits(bit, 1, 5);
                write_bits(bit, 0, 5);
                write_bits(bit, 0, 5);
                write_bits(bit, 0, 4);
                write_bits(bit, 0, 3);
                write_bits(bit, 0, 1);
                write_bits(bit, 0, 1);
                write_bits(bit, 0, 1);
            }
            mp3.append(reinterpret_cast<const char*>(pkt.data()), pkt.size());
        }
        return mp3;
    };
    const std::string mp3_marked = make_marked_mp3(120);
    auto mp3_mem = slash::platform::ReadStream::open_memory(mp3_marked);
    REQUIRE(mp3_mem.ok());
    auto mp3_probe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(mp3_mem).value()), "marked.mp3");
    REQUIRE(mp3_probe.ok());
    auto mp3_snd = std::make_shared<audio::Sound>(std::move(mp3_probe).value());
    mp3_snd->open_stream =
        [mp3_marked]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(mp3_marked);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    auto mp3_stream = audio::sound_stream(mp3_snd);
    const std::vector<Frame> quiet_ref = render_playback(mp3_stream, kTestRate, 0.3, 1024);
    const std::vector<Frame> loud_ref = render_playback(mp3_stream, kTestRate, 2.0, 1024);
    float quiet_peak = 0.0F;
    float loud_peak = 0.0F;
    for (const Frame& f : quiet_ref) {
        quiet_peak = std::max(quiet_peak, std::fabs(f.left));
    }
    for (const Frame& f : loud_ref) {
        loud_peak = std::max(loud_peak, std::fabs(f.left));
    }
    REQUIRE(loud_peak > quiet_peak * 4.0F);

    audio::Server mp3_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t mp3_tok = mp3_srv.bind_consumer();
    REQUIRE(mp3_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(mp3_srv, false);
    const auto mp3_id =
        mp3_srv.start(mp3_stream->instantiate(kTestRate, 4), "Master", unity, 2.0, 1.0F);
    REQUIRE(mp3_id != 0);
    if (auto* mpb = mp3_srv.playback(mp3_id); mpb != nullptr) {
        mpb->start(0.3);
    }
    float observed_peak = 0.0F;
    bool saw_mp3_target = false;
    bool saw_mp3_superseded = false;
    const float superseded_thresh = quiet_peak * 2.5F;
    for (int i = 0; i < 40; ++i) {
        mp3_srv.pump_streams();
        static_cast<void>(mp3_srv.mix_realtime_chunk(mp3_tok, chunk));
        for (const Frame& f : chunk) {
            const float a = std::fabs(f.left);
            observed_peak = std::max(observed_peak, a);
            if (a > quiet_peak * 0.25F && a < superseded_thresh) {
                saw_mp3_target = true;
            }
            if (a >= superseded_thresh) {
                saw_mp3_superseded = true;
            }
        }
    }
    CHECK(saw_mp3_target);
    CHECK_FALSE(saw_mp3_superseded);
    CHECK(observed_peak > 0.0F);
    REQUIRE(mp3_srv.unbind_consumer(mp3_tok));
}

TEST_CASE("Fix wave 2: N1 newly admitted RT voice outputs PCM on first callback without worker") {
    constexpr int kTestRate = 48000;
    const std::string wav_bytes = make_sine_wav(kTestRate, 16384, 440.0F);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = 16384;
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t token = server.bind_consumer();
    REQUIRE(token != 0);
    audio::detail::set_stream_pool_running_for_testing(server, false);
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};
    const auto id = server.start(audio::sound_stream(snd)->instantiate(kTestRate, 1), "Master",
                                 unity, 0.0, 1.0F);
    REQUIRE(id != 0);
    std::vector<Frame> buf(512);
    static_cast<void>(server.mix_realtime_chunk(token, buf));
    bool audible = false;
    for (const Frame& f : buf) {
        if (std::fabs(f.left) > 1e-4F) {
            audible = true;
            break;
        }
    }
    CHECK(audible);
    REQUIRE(server.unbind_consumer(token));

    const std::string wav_a =
        audio::encode_wav(std::vector<Frame>(128, Frame{0.3F, 0.3F}), kTestRate, 16, 1);
    const std::string wav_b =
        audio::encode_wav(std::vector<Frame>(128, Frame{-0.6F, -0.6F}), kTestRate, 16, 1);
    auto make_short = [&](const std::string& bytes) {
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = kTestRate;
        s->channels = 2;
        s->frames = 128;
        s->streamed = true;
        s->open_stream = [bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            auto m = slash::platform::ReadStream::open_memory(bytes);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        };
        return audio::sound_stream(s);
    };
    audio::StreamFile pl_sf;
    pl_sf.kind = audio::StreamFile::Kind::Playlist;
    pl_sf.loop = false;
    pl_sf.fade_time = 0.0F;
    pl_sf.streams = {{"a"}, {"b"}};
    audio::Server pl_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t pl_tok = pl_srv.bind_consumer();
    REQUIRE(pl_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(pl_srv, false);
    const auto pl_id =
        pl_srv.start(audio::playlist_stream({make_short(wav_a), make_short(wav_b)}, pl_sf)
                         ->instantiate(kTestRate, 3),
                     "Master", unity, 0.0, 1.0F);
    REQUIRE(pl_id != 0);
    std::vector<Frame> pl_buf(512);
    static_cast<void>(pl_srv.mix_realtime_chunk(pl_tok, pl_buf));
    bool saw_a = false;
    bool saw_b = false;
    for (const Frame& f : pl_buf) {
        if (f.left > 0.15F) {
            saw_a = true;
        }
        if (f.left < -0.3F) {
            saw_b = true;
        }
    }
    CHECK(saw_a);
    CHECK(saw_b);
    REQUIRE(pl_srv.unbind_consumer(pl_tok));

    const std::string ogg_4s = make_test_ogg(44100, 44100 * 4);
    auto dmem = slash::platform::ReadStream::open_memory(ogg_4s);
    REQUIRE(dmem.ok());
    auto dprobe = audio::probe_sound_stream(
        std::make_unique<slash::platform::ReadStream>(std::move(dmem).value()), "late.ogg");
    REQUIRE(dprobe.ok());
    auto dsnd = std::make_shared<audio::Sound>(std::move(dprobe).value());
    dsnd->open_stream = [ogg_4s]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(ogg_4s);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile dpl_sf;
    dpl_sf.kind = audio::StreamFile::Kind::Playlist;
    dpl_sf.loop = false;
    dpl_sf.streams = {{"late"}};
    audio::Server dsrv(44100, audio::SpeakerMode::Stereo);
    const std::uint64_t dtok = dsrv.bind_consumer();
    REQUIRE(dtok != 0);
    audio::detail::set_stream_pool_running_for_testing(dsrv, false);
    auto dpb = audio::playlist_stream({audio::sound_stream(dsnd)}, dpl_sf)->instantiate(44100, 5);
    const auto did = dsrv.start(std::move(dpb), "Master", unity, 1.0, 1.0F);
    REQUIRE(did != 0);
    static_cast<void>(dsrv.mix_realtime_chunk(dtok, pl_buf));
    if (auto* pb = dsrv.playback(did); pb != nullptr) {
        CHECK(pb->is_playing());
        CHECK_FALSE(pb->is_ready());
        CHECK_FALSE(pb->is_failed());
        CHECK(pb->position() == doctest::Approx(1.0).epsilon(1e-4));
    }
    bool deferred_audible = false;
    for (int i = 0; i < 40 && !deferred_audible; ++i) {
        dsrv.pump_streams();
        static_cast<void>(dsrv.mix_realtime_chunk(dtok, pl_buf));
        for (const Frame& f : pl_buf) {
            if (std::fabs(f.left) > 1e-4F) {
                deferred_audible = true;
                break;
            }
        }
    }
    CHECK(deferred_audible);
    REQUIRE(dsrv.unbind_consumer(dtok));

    auto make_16 = [&](float val) {
        const std::string bytes =
            audio::encode_wav(std::vector<Frame>(16, Frame{val, val}), kTestRate, 16, 1);
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = kTestRate;
        s->channels = 2;
        s->frames = 16;
        s->streamed = true;
        s->open_stream = [bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            auto m = slash::platform::ReadStream::open_memory(bytes);
            if (!m) {
                return m.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
        };
        return audio::sound_stream(s);
    };
    audio::StreamFile six_sf;
    six_sf.kind = audio::StreamFile::Kind::Playlist;
    six_sf.loop = false;
    six_sf.fade_time = 0.0F;
    six_sf.streams = {{"e0"}, {"e1"}, {"e2"}, {"e3"}, {"e4"}, {"e5"}};
    audio::Server six_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t six_tok = six_srv.bind_consumer();
    REQUIRE(six_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(six_srv, false);
    const auto six_id =
        six_srv.start(audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F),
                                              make_16(0.25F), make_16(0.3F), make_16(-0.75F)},
                                             six_sf)
                          ->instantiate(kTestRate, 6),
                      "Master", unity, 0.0, 1.0F);
    REQUIRE(six_id != 0);
    std::vector<Frame> six_buf(512);
    static_cast<void>(six_srv.mix_realtime_chunk(six_tok, six_buf));
    CHECK(six_srv.is_active(six_id));
    bool saw_sixth_early = false;
    for (const Frame& f : six_buf) {
        if (f.left < -0.4F) {
            saw_sixth_early = true;
        }
    }
    CHECK_FALSE(saw_sixth_early);
    six_srv.pump_streams();
    static_cast<void>(six_srv.mix_realtime_chunk(six_tok, six_buf));
    int sixth_hits = 0;
    for (std::size_t idx = 66; idx < 80; ++idx) {
        if (six_buf[idx].left < 0.0F) {
            ++sixth_hits;
        }
    }
    CHECK(sixth_hits == 14);
    REQUIRE(six_srv.unbind_consumer(six_tok));

    auto inner_six_stream = audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F),
                                                    make_16(0.25F), make_16(0.3F), make_16(-0.75F)},
                                                   six_sf);
    audio::StreamFile outer_sf;
    outer_sf.kind = audio::StreamFile::Kind::Playlist;
    outer_sf.loop = false;
    outer_sf.fade_time = 0.0F;
    outer_sf.streams = {{"inner"}};
    audio::Server nested_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t nested_tok = nested_srv.bind_consumer();
    REQUIRE(nested_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(nested_srv, false);
    const auto nested_id = nested_srv.start(
        audio::playlist_stream({inner_six_stream}, outer_sf)->instantiate(kTestRate, 12), "Master",
        unity, 0.0, 1.0F);
    REQUIRE(nested_id != 0);
    std::vector<Frame> nested_buf(512);
    static_cast<void>(nested_srv.mix_realtime_chunk(nested_tok, nested_buf));
    CHECK(nested_srv.is_active(nested_id));
    if (const auto* npb = nested_srv.playback(nested_id); npb != nullptr) {
        CHECK(npb->is_waiting());
    }
    bool nested_sixth_early = false;
    for (const Frame& f : nested_buf) {
        if (f.left < -0.4F) {
            nested_sixth_early = true;
        }
    }
    CHECK_FALSE(nested_sixth_early);
    nested_srv.pump_streams();
    static_cast<void>(nested_srv.mix_realtime_chunk(nested_tok, nested_buf));
    int nested_sixth_hits = 0;
    for (const Frame& f : nested_buf) {
        if (f.left < -0.4F) {
            ++nested_sixth_hits;
        }
    }
    CHECK(nested_sixth_hits > 0);
    REQUIRE(nested_srv.unbind_consumer(nested_tok));

    auto indexed_mem = std::make_shared<audio::Sound>();
    indexed_mem->format = audio::Sound::Format::Wav;
    indexed_mem->mix_rate = kTestRate;
    indexed_mem->channels = 2;
    indexed_mem->frames = 512;
    indexed_mem->samples.resize(512ULL * 2ULL);
    for (std::size_t i = 0; i < 512ULL; ++i) {
        const float v = static_cast<float>(i + 1) * 0.001F;
        indexed_mem->samples[i * 2] = v;
        indexed_mem->samples[i * 2 + 1] = v;
    }
    audio::StreamFile sync_pl_sf;
    sync_pl_sf.kind = audio::StreamFile::Kind::Synchronized;
    sync_pl_sf.streams = {{"indexed", 1.0F, 0.0F}, {"playlist", 1.0F, 0.0F}};
    auto sync_pl_pb = audio::synchronized_stream(
                          {audio::sound_stream(indexed_mem),
                           audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F),
                                                   make_16(0.25F), make_16(0.3F), make_16(-0.75F)},
                                                  six_sf)},
                          sync_pl_sf)
                          ->instantiate(kTestRate, 13);
    audio::Server sync_pl_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t sync_pl_tok = sync_pl_srv.bind_consumer();
    REQUIRE(sync_pl_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(sync_pl_srv, false);
    const auto sync_pl_id = sync_pl_srv.start(std::move(sync_pl_pb), "Master", unity, 0.0, 1.0F);
    REQUIRE(sync_pl_id != 0);
    std::vector<Frame> sync_pl_buf(512);
    static_cast<void>(sync_pl_srv.mix_realtime_chunk(sync_pl_tok, sync_pl_buf));
    if (const auto* spb = sync_pl_srv.playback(sync_pl_id); spb != nullptr) {
        CHECK(spb->is_waiting());
    }
    sync_pl_srv.pump_streams();
    static_cast<void>(sync_pl_srv.mix_realtime_chunk(sync_pl_tok, sync_pl_buf));
    std::optional<std::size_t> sync_sixth_idx;
    for (std::size_t k = 0; k < sync_pl_buf.size(); ++k) {
        if (sync_pl_buf[k].left < -0.2F) {
            sync_sixth_idx = k;
            break;
        }
    }
    REQUIRE(sync_sixth_idx.has_value());
    REQUIRE(*sync_sixth_idx >= 2);
    auto make_16_mem = [&](float v) {
        auto m = std::make_shared<audio::Sound>();
        m->format = audio::Sound::Format::Wav;
        m->mix_rate = kTestRate;
        m->channels = 2;
        m->frames = 16;
        m->samples.assign(16ULL * 2ULL, v);
        return audio::sound_stream(m);
    };
    auto ref_sync_pb =
        audio::synchronized_stream(
            {audio::sound_stream(indexed_mem),
             audio::playlist_stream({make_16_mem(0.1F), make_16_mem(0.15F), make_16_mem(0.2F),
                                     make_16_mem(0.25F), make_16_mem(0.3F), make_16_mem(-0.75F)},
                                    six_sf)},
            sync_pl_sf)
            ->instantiate(kTestRate, 13);
    audio::Server ref_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t ref_tok = ref_srv.bind_consumer();
    REQUIRE(ref_tok != 0);
    REQUIRE(ref_srv.start(std::move(ref_sync_pb), "Master", unity, 0.0, 1.0F) != 0);
    std::vector<Frame> ref_buf(512);
    static_cast<void>(ref_srv.mix_realtime_chunk(ref_tok, ref_buf));
    std::optional<std::size_t> ref_sixth_idx;
    for (std::size_t k = 0; k < ref_buf.size(); ++k) {
        if (ref_buf[k].left < -0.2F) {
            ref_sixth_idx = k;
            break;
        }
    }
    REQUIRE(ref_sixth_idx.has_value());
    REQUIRE(*ref_sixth_idx >= 2);
    CHECK(sync_pl_buf[*sync_sixth_idx - 2].left ==
          doctest::Approx(ref_buf[*ref_sixth_idx - 1].left - 0.001F).epsilon(1e-4));
    CHECK(sync_pl_buf[*sync_sixth_idx - 1].left ==
          doctest::Approx(ref_buf[*ref_sixth_idx - 1].left).epsilon(1e-4));
    for (std::size_t k = 0; k < 4; ++k) {
        CHECK(sync_pl_buf[*sync_sixth_idx + k].left ==
              doctest::Approx(ref_buf[*ref_sixth_idx + k].left).epsilon(1e-4));
    }
    REQUIRE(ref_srv.unbind_consumer(ref_tok));
    REQUIRE(sync_pl_srv.unbind_consumer(sync_pl_tok));

    audio::StreamFile rand_wrap_sf;
    rand_wrap_sf.kind = audio::StreamFile::Kind::Randomizer;
    rand_wrap_sf.playback_mode = audio::PlaybackMode::Sequential;
    rand_wrap_sf.random_pitch = 1.0F;
    rand_wrap_sf.random_volume_offset_db = 0.0F;
    auto rand_inner_stream = audio::randomizer_stream(
        {{audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F), make_16(0.25F),
                                  make_16(0.3F), make_16(-0.75F)},
                                 six_sf),
          1.0F}},
        rand_wrap_sf);
    audio::Server rand_nested_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t rand_nested_tok = rand_nested_srv.bind_consumer();
    REQUIRE(rand_nested_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(rand_nested_srv, false);
    const auto rand_nested_id = rand_nested_srv.start(
        audio::playlist_stream({rand_inner_stream}, outer_sf)->instantiate(kTestRate, 15), "Master",
        unity, 0.0, 1.0F);
    REQUIRE(rand_nested_id != 0);
    std::vector<Frame> rand_nested_buf(512);
    static_cast<void>(rand_nested_srv.mix_realtime_chunk(rand_nested_tok, rand_nested_buf));
    CHECK(rand_nested_srv.is_active(rand_nested_id));
    {
        const auto* rnpb = rand_nested_srv.playback(rand_nested_id);
        REQUIRE(rnpb != nullptr);
        CHECK(rnpb->is_waiting());
    }
    bool rand_sixth_early = false;
    for (const Frame& f : rand_nested_buf) {
        if (f.left < -0.4F) {
            rand_sixth_early = true;
        }
    }
    CHECK_FALSE(rand_sixth_early);
    rand_nested_srv.pump_streams();
    static_cast<void>(rand_nested_srv.mix_realtime_chunk(rand_nested_tok, rand_nested_buf));
    int rand_sixth_hits = 0;
    for (const Frame& f : rand_nested_buf) {
        if (f.left < -0.4F) {
            ++rand_sixth_hits;
        }
    }
    CHECK(rand_sixth_hits > 0);
    REQUIRE(rand_nested_srv.unbind_consumer(rand_nested_tok));

    auto rand_sync_inner = audio::randomizer_stream(
        {{audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F), make_16(0.25F),
                                  make_16(0.3F), make_16(-0.75F)},
                                 six_sf),
          1.0F}},
        rand_wrap_sf);
    auto rand_sync_pb =
        audio::synchronized_stream({audio::sound_stream(indexed_mem), rand_sync_inner}, sync_pl_sf)
            ->instantiate(kTestRate, 16);
    audio::Server rand_sync_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t rand_sync_tok = rand_sync_srv.bind_consumer();
    REQUIRE(rand_sync_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(rand_sync_srv, false);
    const auto rand_sync_id =
        rand_sync_srv.start(std::move(rand_sync_pb), "Master", unity, 0.0, 1.0F);
    REQUIRE(rand_sync_id != 0);
    std::vector<Frame> rand_sync_buf(512);
    static_cast<void>(rand_sync_srv.mix_realtime_chunk(rand_sync_tok, rand_sync_buf));
    {
        const auto* rspb = rand_sync_srv.playback(rand_sync_id);
        REQUIRE(rspb != nullptr);
        CHECK(rspb->is_waiting());
    }
    rand_sync_srv.pump_streams();
    static_cast<void>(rand_sync_srv.mix_realtime_chunk(rand_sync_tok, rand_sync_buf));
    std::optional<std::size_t> rand_sync_sixth_idx;
    for (std::size_t k = 0; k < rand_sync_buf.size(); ++k) {
        if (rand_sync_buf[k].left < -0.2F) {
            rand_sync_sixth_idx = k;
            break;
        }
    }
    REQUIRE(rand_sync_sixth_idx.has_value());
    REQUIRE(*rand_sync_sixth_idx >= 2);
    CHECK(rand_sync_buf[*rand_sync_sixth_idx - 2].left ==
          doctest::Approx(ref_buf[*ref_sixth_idx - 1].left - 0.001F).epsilon(1e-4));
    CHECK(rand_sync_buf[*rand_sync_sixth_idx - 1].left ==
          doctest::Approx(ref_buf[*ref_sixth_idx - 1].left).epsilon(1e-4));
    for (std::size_t k = 0; k < 4; ++k) {
        CHECK(rand_sync_buf[*rand_sync_sixth_idx + k].left ==
              doctest::Approx(ref_buf[*ref_sixth_idx + k].left).epsilon(1e-4));
    }
    REQUIRE(rand_sync_srv.unbind_consumer(rand_sync_tok));

    audio::StreamFile loop_six_sf = six_sf;
    loop_six_sf.loop = true;
    auto loop_six_pb = audio::playlist_stream({make_16(0.1F), make_16(0.15F), make_16(0.2F),
                                               make_16(0.25F), make_16(-0.75F), make_16(0.3F)},
                                              loop_six_sf)
                           ->instantiate(kTestRate, 14);
    audio::Server loop_six_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t loop_six_tok = loop_six_srv.bind_consumer();
    REQUIRE(loop_six_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(loop_six_srv, false);
    const auto loop_six_id = loop_six_srv.start(std::move(loop_six_pb), "Master", unity,
                                                80.0 / static_cast<double>(kTestRate), 1.0F);
    REQUIRE(loop_six_id != 0);
    std::vector<Frame> loop_six_buf(512);
    static_cast<void>(loop_six_srv.mix_realtime_chunk(loop_six_tok, loop_six_buf));
    double pos_before_pump = 0.0;
    if (const auto* lpb = loop_six_srv.playback(loop_six_id); lpb != nullptr) {
        CHECK(lpb->is_waiting());
        pos_before_pump = lpb->position();
        CHECK(pos_before_pump ==
              doctest::Approx(64.0 / static_cast<double>(kTestRate)).epsilon(4.0 / kTestRate));
    }
    loop_six_srv.pump_streams();
    static_cast<void>(loop_six_srv.mix_realtime_chunk(loop_six_tok, loop_six_buf));
    if (const auto* lpb = loop_six_srv.playback(loop_six_id); lpb != nullptr) {
        CHECK(lpb->position() > pos_before_pump);
        CHECK(lpb->position() >= 64.0 / static_cast<double>(kTestRate));
    }
    REQUIRE(loop_six_srv.unbind_consumer(loop_six_tok));

    audio::StreamFile gate_sf;
    gate_sf.kind = audio::StreamFile::Kind::Synchronized;
    gate_sf.streams = {{"ready", 1.0F, 0.0F}, {"pending", 1.0F, 0.0F}};
    auto gate_ready_mem = std::make_shared<audio::Sound>();
    gate_ready_mem->format = audio::Sound::Format::Wav;
    gate_ready_mem->mix_rate = kTestRate;
    gate_ready_mem->channels = 2;
    gate_ready_mem->frames = 16;
    gate_ready_mem->samples.assign(32, 0.4F);
    auto gate_pb = audio::synchronized_stream(
                       {audio::sound_stream(gate_ready_mem), audio::sound_stream(dsnd)}, gate_sf)
                       ->instantiate(kTestRate, 8);
    audio::Server gate_srv(kTestRate, audio::SpeakerMode::Stereo);
    const std::uint64_t gate_tok = gate_srv.bind_consumer();
    REQUIRE(gate_tok != 0);
    audio::detail::set_stream_pool_running_for_testing(gate_srv, false);
    const auto gate_id = gate_srv.start(std::move(gate_pb), "Master", unity, 1.0, 1.0F);
    REQUIRE(gate_id != 0);
    std::vector<Frame> gate_buf(128);
    static_cast<void>(gate_srv.mix_realtime_chunk(gate_tok, gate_buf));
    float gate_early_peak = 0.0F;
    for (const Frame& f : gate_buf) {
        gate_early_peak = std::max(gate_early_peak, std::fabs(f.left));
    }
    CHECK(gate_early_peak == 0.0F);
    REQUIRE(gate_srv.unbind_consumer(gate_tok));
}

TEST_CASE("Fix wave 2: N2 1-frame WAV loop runs >40000 frames at 30 Hz without worker") {
    constexpr int kTestRate = 48000;
    const std::vector<Frame> one{{0.42F, -0.42F}};
    const std::string wav_bytes = audio::encode_wav(one, kTestRate, 16, 1);
    auto snd = std::make_shared<audio::Sound>();
    snd->format = audio::Sound::Format::Wav;
    snd->mix_rate = kTestRate;
    snd->channels = 2;
    snd->frames = 1;
    snd->streamed = true;
    snd->open_stream =
        [wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    for (const audio::LoopMode mode :
         {audio::LoopMode::Forward, audio::LoopMode::Backward, audio::LoopMode::PingPong}) {
        audio::StreamFile sf;
        sf.loop_mode = mode;
        sf.loop_begin = 0;
        sf.loop_end = 1;

        audio::Server server(kTestRate, audio::SpeakerMode::Stereo);
        const std::uint64_t token = server.bind_consumer();
        REQUIRE(token != 0);
        audio::detail::set_stream_pool_running_for_testing(server, false);
        audio::Volumes unity{};
        unity[0] = {1.0F, 1.0F};
        const auto id = server.start(audio::sound_stream(snd, sf)->instantiate(kTestRate, 1),
                                     "Master", unity, 0.0, 1.0F);
        REQUIRE(id != 0);

        std::vector<Frame> tick_buf(1600);
        std::size_t total_frames = 0;
        bool all_valid_after_delay = true;
        for (int tick = 0; tick < 26; ++tick) {
            server.pump_streams();
            std::size_t got_tick = 0;
            while (got_tick < tick_buf.size()) {
                const auto res =
                    server.mix_realtime_chunk(token, std::span(tick_buf).subspan(got_tick));
                REQUIRE(res.frames > 0);
                got_tick += res.frames;
            }
            for (std::size_t i = 0; i < tick_buf.size(); ++i) {
                const std::size_t global = total_frames + i;
                if (global >= 128 && std::fabs(tick_buf[i].left - 0.42F) > 1e-2F) {
                    all_valid_after_delay = false;
                }
            }
            total_frames += tick_buf.size();
        }
        CAPTURE(static_cast<int>(mode));
        CHECK(total_frames > 40000);
        CHECK(all_valid_after_delay);
        if (auto* pb = server.playback(id); pb != nullptr) {
            CHECK(pb->loop_count() > 40000);
        }
        REQUIRE(server.unbind_consumer(token));
    }

    std::vector<Frame> three(16);
    for (std::size_t i = 0; i < three.size(); ++i) {
        const float v = static_cast<float>(i + 1) * 0.05F;
        three[i] = {v, v};
    }
    const std::string three_bytes = audio::encode_wav(three, kTestRate, 16, 1);
    auto three_snd = std::make_shared<audio::Sound>();
    three_snd->format = audio::Sound::Format::Wav;
    three_snd->mix_rate = kTestRate;
    three_snd->channels = 2;
    three_snd->frames = 16;
    three_snd->streamed = true;
    three_snd->open_stream =
        [three_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(three_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };
    audio::StreamFile pp_sf;
    pp_sf.loop_mode = audio::LoopMode::PingPong;
    pp_sf.loop_begin = 10;
    pp_sf.loop_end = 13;
    auto pp_pb = audio::sound_stream(three_snd, pp_sf)->instantiate(kTestRate, 9);
    pp_pb->start(10.0 / static_cast<double>(kTestRate));
    std::vector<Frame> pp_out(128);
    CHECK(pp_pb->mix(pp_out.data(), 1.0F, 128) == 128);
    const std::array<int, 6> cycle{10, 11, 12, 12, 11, 10};
    for (std::size_t i = 0; i < 18; ++i) {
        const float expected = static_cast<float>(cycle[i % 6] + 1) * 0.05F;
        CHECK(pp_out[2 + i].left == doctest::Approx(expected).epsilon(1e-3));
    }
    CHECK(pp_pb->loop_count() >= 40);
}

TEST_CASE(
    "Fix wave 4: N4 PendingReload invalidation on swap, stamp, retirement, and server replace") {
    constexpr int kTestRate = 44100;
    auto make_const_ogg = [&](float v, std::size_t frames, std::uint32_t seed) {
        std::vector<float> stereo(frames * 2);
        for (std::size_t i = 0; i < frames; ++i) {
            stereo[i * 2] = v;
            stereo[i * 2 + 1] = -v;
        }
        auto enc = slash::soundtrack::encode_ogg(stereo, kTestRate, 0.5, seed);
        REQUIRE(enc.ok());
        return std::move(enc).value();
    };
    const std::size_t long_frames = static_cast<std::size_t>(kTestRate) * 2;
    const std::size_t short_frames = static_cast<std::size_t>(kTestRate) / 2;
    const std::string ogg_a1 = make_const_ogg(0.2F, long_frames, 31);
    const std::string ogg_a2 = make_const_ogg(0.5F, long_frames, 32);
    const std::string ogg_a3 = make_const_ogg(0.8F, long_frames, 33);
    const std::string ogg_b = make_const_ogg(-0.6F, long_frames, 34);
    const std::string ogg_s1 = make_const_ogg(0.25F, short_frames, 35);
    const std::string ogg_s2 = make_const_ogg(0.55F, short_frames, 36);
    const std::string cfg_a = R"({"format": 1, "source": "a.ogg", "load_mode": "stream"})";
    const std::string cfg_b = R"({"format": 1, "source": "b.ogg", "load_mode": "stream"})";
    const std::string cfg_short = R"({"format": 1, "source": "s.ogg", "load_mode": "stream"})";

    std::atomic<int> ver_a{1};
    std::atomic<int> ver_s{1};
    auto content_of = [&](std::string_view p) -> const std::string* {
        if (p == "a.audio.json") {
            return &cfg_a;
        }
        if (p == "b.audio.json") {
            return &cfg_b;
        }
        if (p == "s.audio.json") {
            return &cfg_short;
        }
        if (p == "b.ogg") {
            return &ogg_b;
        }
        if (p == "a.ogg") {
            const int v = ver_a.load(std::memory_order_acquire);
            return v == 1 ? &ogg_a1 : (v == 2 ? &ogg_a2 : &ogg_a3);
        }
        if (p == "s.ogg") {
            return ver_s.load(std::memory_order_acquire) == 1 ? &ogg_s1 : &ogg_s2;
        }
        return nullptr;
    };
    slash::asset::FileSource src{
        .read = [&](std::string_view p) -> slash::Result<std::string> {
            if (const std::string* b = content_of(p)) {
                return *b;
            }
            return make_error(slash::ErrorCode::NotFound, std::string(p));
        },
        .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
            const std::string* b = content_of(p);
            if (b == nullptr) {
                return std::nullopt;
            }
            int m = 1;
            if (p == "a.ogg") {
                m = ver_a.load(std::memory_order_acquire);
            } else if (p == "s.ogg") {
                m = ver_s.load(std::memory_order_acquire);
            }
            return slash::asset::FileStamp{.modified = m,
                                           .size = static_cast<std::uint64_t>(b->size())};
        },
        .open =
            [&](std::string_view p) -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
            const std::string* b = content_of(p);
            if (b == nullptr) {
                return make_error(slash::ErrorCode::NotFound, std::string(p));
            }
            auto mem = slash::platform::ReadStream::open_memory(*b);
            if (!mem) {
                return mem.error();
            }
            return std::make_unique<slash::platform::ReadStream>(std::move(mem).value());
        },
    };
    slash::asset::Assets assets(src);
    slash::world::ComponentRegistry comps;
    slash::world::register_builtin_components(comps);
    slash::world::World world(comps);
    audio::Settings init_cfg = audio::settings(world);
    init_cfg.mix_rate = kTestRate;
    audio::install(world, assets, init_cfg);
    audio::Server* srv = audio::server(world);
    REQUIRE(srv != nullptr);
    const std::uint64_t tok = srv->bind_consumer();
    REQUIRE(tok != 0);
    audio::detail::set_stream_pool_running_for_testing(*srv, false);

    auto made = world.create("p");
    REQUIRE(made.ok());
    const entt::entity e = made.value();
    auto& sp = world.ecs().emplace<slash::world::SoundPlayer>(e);
    sp.stream = "a.audio.json";
    sp.autoplay = true;
    sp.max_polyphony = 2;

    std::vector<Frame> chunk(512);
    world.step(0.02);
    for (int i = 0; i < 40; ++i) {
        srv->pump_streams();
        static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
    }
    REQUIRE(srv->playback_count() == 1);

    ver_a.store(2, std::memory_order_release);
    REQUIRE_FALSE(assets.poll().empty());
    world.step(0.02);
    static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
    REQUIRE(srv->playback_count() == 2);
    REQUIRE(srv->voice_state(2) == audio::Server::VoiceState::Paused);

    SUBCASE("delayed A->B swap clears pending A reload") {
        world.ecs().get<slash::world::SoundPlayer>(e).stream = "b.audio.json";
        world.step(0.02);
        for (int i = 0; i < 40; ++i) {
            srv->pump_streams();
            world.step(0.02);
            static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
        }
        srv->pump_events();
        CHECK(srv->playback_count() == 1);
        bool saw_b = false;
        bool saw_a2 = false;
        for (const Frame& f : chunk) {
            if (f.left < -0.35F) {
                saw_b = true;
            }
            if (f.left > 0.35F) {
                saw_a2 = true;
            }
        }
        CHECK(saw_b);
        CHECK_FALSE(saw_a2);
    }

    SUBCASE("intervening stamp discards stale candidate and commits newest") {
        ver_a.store(3, std::memory_order_release);
        REQUIRE_FALSE(assets.poll().empty());
        bool saw_a3 = false;
        bool saw_a2 = false;
        for (int i = 0; i < 60; ++i) {
            world.step(0.02);
            srv->pump_streams();
            static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
            for (const Frame& f : chunk) {
                if (f.left > 0.65F) {
                    saw_a3 = true;
                }
                if (f.left > 0.38F && f.left < 0.62F) {
                    saw_a2 = true;
                }
            }
        }
        CHECK(saw_a3);
        CHECK_FALSE(saw_a2);
    }

    REQUIRE(srv->unbind_consumer(tok));

    SUBCASE("natural completion of prior voice cleans up pending candidate") {
        audio::Server* s2 = audio::server(world);
        const std::uint64_t t2 = s2->bind_consumer();
        REQUIRE(t2 != 0);
        audio::detail::set_stream_pool_running_for_testing(*s2, false);
        auto& comp = world.ecs().get<slash::world::SoundPlayer>(e);
        comp.stream = "s.audio.json";
        comp.playing = true;
        world.step(0.02);
        for (int i = 0; i < 30; ++i) {
            s2->pump_streams();
            static_cast<void>(s2->mix_realtime_chunk(t2, chunk));
        }
        ver_s.store(2, std::memory_order_release);
        REQUIRE_FALSE(assets.poll().empty());
        world.step(0.02);
        static_cast<void>(s2->mix_realtime_chunk(t2, chunk));
        CHECK(s2->playback_count() == 2);
        for (int i = 0; i < 30; ++i) {
            static_cast<void>(s2->mix_realtime_chunk(t2, chunk));
            s2->pump_events();
        }
        world.step(0.02);
        for (int i = 0; i < 4; ++i) {
            static_cast<void>(s2->mix_realtime_chunk(t2, chunk));
            s2->pump_events();
        }
        CHECK(s2->playback_count() == 0);
        REQUIRE(s2->unbind_consumer(t2));
    }

    SUBCASE("server replacement drops old pending ID before reusing ID 2") {
        audio::Settings next_cfg = audio::settings(world);
        next_cfg.mix_rate = 48000;
        audio::set_settings(world, next_cfg);
        audio::Server* replaced = audio::server(world);
        REQUIRE(replaced != nullptr);
        REQUIRE(replaced->mix_rate() == 48000);
        const std::uint64_t rt = replaced->bind_consumer();
        REQUIRE(rt != 0);
        audio::detail::set_stream_pool_running_for_testing(*replaced, false);
        auto unrelated_mem = std::make_shared<audio::Sound>();
        unrelated_mem->format = audio::Sound::Format::Wav;
        unrelated_mem->mix_rate = 48000;
        unrelated_mem->channels = 2;
        unrelated_mem->frames = 16384;
        unrelated_mem->samples.assign(16384ULL * 2ULL, 0.35F);
        audio::Volumes unity_r{};
        unity_r[0] = {1.0F, 1.0F};
        const auto id1 = replaced->start(audio::sound_stream(unrelated_mem)->instantiate(48000, 98),
                                         "Master", unity_r, 0.0, 1.0F);
        const auto id2 = replaced->start(audio::sound_stream(unrelated_mem)->instantiate(48000, 99),
                                         "Master", unity_r, 0.0, 1.0F);
        REQUIRE(id1 == 1);
        REQUIRE(id2 == 2);
        auto& comp = world.ecs().get<slash::world::SoundPlayer>(e);
        comp.playing = true;
        world.step(0.02);
        for (int i = 0; i < 6; ++i) {
            replaced->pump_streams();
            static_cast<void>(replaced->mix_realtime_chunk(rt, chunk));
            replaced->pump_events();
        }
        CHECK(replaced->is_active(1));
        CHECK(replaced->is_active(2));
        CHECK(replaced->playback_count() == 2);
        REQUIRE(replaced->unbind_consumer(rt));
    }

    SUBCASE("ready paused candidate cleared before queued replay on non-monophonic player") {
        for (int i = 0; i < 40; ++i) {
            srv->pump_streams();
            if (const auto* cpb = srv->playback(2); cpb != nullptr && cpb->is_ready()) {
                break;
            }
        }
        REQUIRE(srv->voice_state(2) == audio::Server::VoiceState::Paused);
        REQUIRE(srv->playback(2) != nullptr);
        REQUIRE(srv->playback(2)->is_ready());
        audio::play(world, e, 0.0);
        world.step(0.02);
        for (int i = 0; i < 10; ++i) {
            srv->pump_streams();
            static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
            srv->pump_events();
        }
        CHECK_FALSE(srv->is_active(2));
        CHECK(srv->voice_state(2) == audio::Server::VoiceState::Inactive);
        CHECK(srv->is_active(1));
        CHECK(srv->is_active(3));
        CHECK(srv->playback_count() == 2);
    }

    SUBCASE("ready paused candidate is not unpaused before queued stop") {
        for (int i = 0; i < 40; ++i) {
            srv->pump_streams();
            if (const auto* cpb = srv->playback(2); cpb != nullptr && cpb->is_ready()) {
                break;
            }
        }
        REQUIRE(srv->voice_state(2) == audio::Server::VoiceState::Paused);
        REQUIRE(srv->playback(2) != nullptr);
        REQUIRE(srv->playback(2)->is_ready());
        bool saw_unpause_on_candidate = false;
        audio::detail::set_server_pause_hook_for_testing(
            [](void* raw, std::uint32_t id, bool paused) {
                if (id == 2 && !paused) {
                    *static_cast<bool*>(raw) = true;
                }
            },
            &saw_unpause_on_candidate);
        struct ClearPauseHook {
            ~ClearPauseHook() noexcept {
                audio::detail::set_server_pause_hook_for_testing(nullptr, nullptr);
            }
        } const clear_pause_hook;
        audio::stop(world, e);
        world.step(0.02);
        CHECK_FALSE(saw_unpause_on_candidate);
        CHECK(srv->voice_state(2) != audio::Server::VoiceState::Active);
        for (int i = 0; i < 6; ++i) {
            static_cast<void>(srv->mix_realtime_chunk(tok, chunk));
            srv->pump_events();
        }
        CHECK(srv->playback_count() == 0);
        CHECK_FALSE(srv->is_active(1));
        CHECK_FALSE(srv->is_active(2));
    }

    SUBCASE("parameter update during deferred synchronized Vorbis reload applies on commit") {
        const std::string sync_cfg =
            R"({"format": 1, "synchronized": [{"stream": "a.audio.json", "volume_db": 0}]})";
        slash::asset::FileSource ps_src{
            .read = [&](std::string_view p) -> slash::Result<std::string> {
                if (p == "sync_a.audio.json") {
                    return sync_cfg;
                }
                if (const std::string* b = content_of(p)) {
                    return *b;
                }
                return make_error(slash::ErrorCode::NotFound, std::string(p));
            },
            .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
                if (p == "sync_a.audio.json") {
                    return slash::asset::FileStamp{
                        .modified = 1, .size = static_cast<std::uint64_t>(sync_cfg.size())};
                }
                const std::string* b = content_of(p);
                if (b == nullptr) {
                    return std::nullopt;
                }
                return slash::asset::FileStamp{
                    .modified = p == "a.ogg" ? ver_a.load(std::memory_order_acquire) : 1,
                    .size = static_cast<std::uint64_t>(b->size())};
            },
            .open = [&](std::string_view p)
                -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
                const std::string* b = content_of(p);
                if (b == nullptr) {
                    return make_error(slash::ErrorCode::NotFound, std::string(p));
                }
                auto mem = slash::platform::ReadStream::open_memory(*b);
                if (!mem) {
                    return mem.error();
                }
                return std::make_unique<slash::platform::ReadStream>(std::move(mem).value());
            },
        };
        ver_a.store(1, std::memory_order_release);
        slash::asset::Assets ps_assets(ps_src);
        slash::world::ComponentRegistry ps_comps;
        slash::world::register_builtin_components(ps_comps);
        slash::world::World ps_world(ps_comps);
        audio::Settings ps_cfg = audio::settings(ps_world);
        ps_cfg.mix_rate = kTestRate;
        audio::install(ps_world, ps_assets, ps_cfg);
        audio::Server* ps_srv = audio::server(ps_world);
        REQUIRE(ps_srv != nullptr);
        const std::uint64_t ps_tok = ps_srv->bind_consumer();
        REQUIRE(ps_tok != 0);
        audio::detail::set_stream_pool_running_for_testing(*ps_srv, false);
        auto ps_made = ps_world.create("ps");
        REQUIRE(ps_made.ok());
        auto& psp = ps_world.ecs().emplace<slash::world::SoundPlayer>(ps_made.value());
        psp.stream = "sync_a.audio.json";
        psp.autoplay = true;
        psp.parameters["stream_0_volume_db"] = slash::json::Value(0.0);
        ps_world.step(0.02);
        for (int i = 0; i < 40; ++i) {
            ps_srv->pump_streams();
            static_cast<void>(ps_srv->mix_realtime_chunk(ps_tok, chunk));
        }
        ver_a.store(2, std::memory_order_release);
        REQUIRE_FALSE(ps_assets.poll().empty());
        ps_world.step(0.02);
        static_cast<void>(ps_srv->mix_realtime_chunk(ps_tok, chunk));
        REQUIRE(ps_srv->playback_count() == 2);
        ps_world.ecs()
            .get<slash::world::SoundPlayer>(ps_made.value())
            .parameters["stream_0_volume_db"] = slash::json::Value(-12.0);
        ps_world.step(0.02);
        bool committed_seen = false;
        float committed_peak = 0.0F;
        for (int i = 0; i < 60; ++i) {
            ps_srv->pump_streams();
            ps_world.step(0.02);
            static_cast<void>(ps_srv->mix_realtime_chunk(ps_tok, chunk));
            if (committed_seen) {
                for (const Frame& f : chunk) {
                    committed_peak = std::max(committed_peak, std::fabs(f.left));
                }
            } else if (ps_srv->playback_count() == 1 && ps_srv->is_active(2)) {
                committed_seen = true;
            }
        }
        CHECK(committed_seen);
        CHECK(committed_peak > 0.05F);
        CHECK(committed_peak < 0.22F);
        REQUIRE(ps_srv->unbind_consumer(ps_tok));
    }
}

TEST_CASE("Fix wave 6: R5-1 no cross-voice bleed on short mix and 448/460 lookahead tail") {
    constexpr int kTestRate = 48000;
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};

    {
        audio::BusLayout layout;
        layout.buses.push_back({.name = "Master", .volume_db = 0.0F, .effects = {}});
        layout.buses.push_back({.name = "MutedA", .volume_db = 0.0F, .mute = true, .effects = {}});
        layout.buses.push_back({.name = "VoiceB", .volume_db = 0.0F, .effects = {}});

        audio::Server srv(kTestRate, audio::SpeakerMode::Stereo);
        REQUIRE(srv.set_layout(layout));

        auto long_a = std::make_shared<audio::Sound>();
        long_a->format = audio::Sound::Format::Wav;
        long_a->mix_rate = kTestRate;
        long_a->channels = 2;
        long_a->frames = 4096;
        long_a->samples.assign(4096ULL * 2ULL, 0.8F);

        auto short_b = std::make_shared<audio::Sound>();
        short_b->format = audio::Sound::Format::Wav;
        short_b->mix_rate = kTestRate;
        short_b->channels = 2;
        short_b->frames = 16;
        short_b->samples.assign(16ULL * 2ULL, 0.1F);

        audio::StreamFile sync_sf;
        sync_sf.kind = audio::StreamFile::Kind::Synchronized;
        sync_sf.streams = {{"b", 1.0F, 0.0F}};

        const auto id_a = srv.start(audio::sound_stream(long_a)->instantiate(kTestRate, 1),
                                    "MutedA", unity, 0.0, 1.0F);
        const auto id_b =
            srv.start(audio::synchronized_stream({audio::sound_stream(short_b)}, sync_sf)
                          ->instantiate(kTestRate, 2),
                      "VoiceB", unity, 0.0, 1.0F);
        REQUIRE(id_a != 0);
        REQUIRE(id_b != 0);

        float max_b_bleed = 0.0F;
        std::vector<Frame> bus_b_step;
        int current_step = 0;
        srv.set_bus_listener([&](int bus, int channel, std::span<const Frame> frames) {
            if (bus == 2 && channel == 0 && current_step >= 1) {
                for (const Frame& f : frames) {
                    max_b_bleed = std::max(max_b_bleed, std::fabs(f.left));
                }
            }
        });
        std::vector<Frame> out(512);
        for (current_step = 0; current_step < 5; ++current_step) {
            srv.mix(out);
        }
        CHECK(srv.is_active(id_a));
        CHECK_FALSE(srv.is_active(id_b));
        CHECK(max_b_bleed == 0.0F);
    }

    for (const std::size_t wav_len : {std::size_t{448}, std::size_t{460}}) {
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(wav_len);
        snd->samples.assign(wav_len * 2ULL, 0.0F);
        snd->samples[(wav_len - 2) * 2] = 0.65F;
        snd->samples[(wav_len - 2) * 2 + 1] = -0.65F;
        snd->samples[(wav_len - 1) * 2] = -0.75F;
        snd->samples[(wav_len - 1) * 2 + 1] = 0.75F;

        audio::Server srv(kTestRate, audio::SpeakerMode::Stereo);
        const auto id = srv.start(audio::sound_stream(snd)->instantiate(kTestRate, 3), "Master",
                                  unity, 0.0, 1.0F);
        REQUIRE(id != 0);
        std::vector<Frame> block(512);
        std::vector<Frame> all;
        all.reserve(1536);
        for (int step = 0; step < 3; ++step) {
            srv.mix(block);
            all.insert(all.end(), block.begin(), block.end());
        }
        CAPTURE(wav_len);
        CHECK_FALSE(srv.is_active(id));
        const std::size_t marker0 = 66 + wav_len - 2;
        const std::size_t marker1 = 66 + wav_len - 1;
        REQUIRE(all.size() > marker1);
        CHECK(all[marker0].left == doctest::Approx(0.65F).epsilon(1e-4));
        CHECK(all[marker0].right == doctest::Approx(-0.65F).epsilon(1e-4));
        CHECK(all[marker1].left == doctest::Approx(-0.75F).epsilon(1e-4));
        CHECK(all[marker1].right == doctest::Approx(0.75F).epsilon(1e-4));
    }
}

TEST_CASE("Fix wave 6: I14 intra-block transition, exact block fill, and sync wrapper tails") {
    constexpr int kTestRate = 48000;
    auto make_mem_wav = [&](std::size_t frames, float val) {
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = kTestRate;
        s->channels = 2;
        s->frames = static_cast<std::int64_t>(frames);
        s->samples.resize(frames * 2ULL);
        for (std::size_t i = 0; i < frames; ++i) {
            s->samples[i * 2] = val;
            s->samples[i * 2 + 1] = -val;
        }
        return audio::sound_stream(s);
    };

    {
        audio::StreamFile pl_sf;
        pl_sf.kind = audio::StreamFile::Kind::Playlist;
        pl_sf.loop = false;
        pl_sf.fade_time = 0.0F;
        pl_sf.streams = {{"silence"}, {"marker"}};
        auto pb = audio::playlist_stream({make_mem_wav(16, 0.0F), make_mem_wav(1, 0.7F)}, pl_sf)
                      ->instantiate(kTestRate, 1);
        pb->start(0.0);
        std::vector<Frame> out(128);
        const int got = pb->mix(out.data(), 1.0F, 128);
        CHECK(got == 19);
        CHECK(out[18].left == doctest::Approx(0.7F).epsilon(1e-5));
        CHECK(out[18].right == doctest::Approx(-0.7F).epsilon(1e-5));
        CHECK_FALSE(pb->is_playing());
    }

    for (const std::size_t len : {std::size_t{126}, std::size_t{127}}) {
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(len);
        snd->samples.resize(len * 2ULL, 0.0F);
        snd->samples[(len - 2) * 2] = 0.55F;
        snd->samples[(len - 2) * 2 + 1] = -0.55F;
        snd->samples[(len - 1) * 2] = -0.8F;
        snd->samples[(len - 1) * 2 + 1] = 0.8F;

        audio::StreamFile pl_sf;
        pl_sf.kind = audio::StreamFile::Kind::Playlist;
        pl_sf.loop = false;
        pl_sf.fade_time = 0.0F;
        pl_sf.streams = {{"only"}};
        const auto pl = audio::playlist_stream({audio::sound_stream(snd)}, pl_sf);

        auto pull_all = [&](std::initializer_list<int> sizes) {
            auto pb = pl->instantiate(kTestRate, 2);
            pb->start(0.0);
            std::vector<Frame> all;
            for (const int sz : sizes) {
                if (!pb->is_playing()) {
                    break;
                }
                std::vector<Frame> buf(static_cast<std::size_t>(sz));
                const int got = pb->mix(buf.data(), 1.0F, sz);
                all.insert(all.end(), buf.begin(), buf.begin() + got);
            }
            return all;
        };

        const std::vector<Frame> single = pull_all({128, 128});
        const std::vector<Frame> split = pull_all({125, 128});
        CAPTURE(len);
        REQUIRE(single.size() == len + 2);
        REQUIRE(split.size() == single.size());
        for (std::size_t i = 0; i < single.size(); ++i) {
            CHECK(single[i].left == doctest::Approx(split[i].left).epsilon(1e-6));
            CHECK(single[i].right == doctest::Approx(split[i].right).epsilon(1e-6));
        }
        CHECK(single[len].left == doctest::Approx(0.55F).epsilon(1e-5));
        CHECK(single[len + 1].left == doctest::Approx(-0.8F).epsilon(1e-5));
    }

    {
        audio::StreamFile sync_sf;
        sync_sf.kind = audio::StreamFile::Kind::Synchronized;
        sync_sf.streams = {{"marker", 1.0F, 0.0F}};
        auto sync_marker = audio::synchronized_stream({make_mem_wav(1, 0.6F)}, sync_sf);

        audio::StreamFile pl_sf;
        pl_sf.kind = audio::StreamFile::Kind::Playlist;
        pl_sf.loop = false;
        pl_sf.fade_time = 0.0F;
        pl_sf.streams = {{"sync_marker"}};
        auto pb = audio::playlist_stream({sync_marker}, pl_sf)->instantiate(kTestRate, 3);
        pb->start(0.0);
        std::vector<Frame> out(128);
        const int got = pb->mix(out.data(), 1.0F, 128);
        CHECK(got == 3);
        CHECK(out[2].left == doctest::Approx(0.6F).epsilon(1e-5));
        CHECK(out[2].right == doctest::Approx(-0.6F).epsilon(1e-5));
        CHECK_FALSE(pb->is_playing());
    }

    {
        const std::string one_wav_bytes =
            audio::encode_wav(std::vector<Frame>{{0.6F, -0.6F}}, kTestRate, 16, 1);
        const std::string long_wav_bytes =
            audio::encode_wav(std::vector<Frame>(4096, Frame{0.2F, -0.2F}), kTestRate, 16, 1);
        const std::string entry_cfg =
            R"({"format": 1, "source": "entry.wav", "load_mode": "memory"})";
        const std::string sync_cfg =
            R"({"format": 1, "synchronized": [{"stream": "entry.audio.json", "volume_db": 0}]})";
        const std::string pl_cfg =
            R"({"format": 1, "loop": false, "playlist": [{"stream": "sync.audio.json"}]})";
        std::atomic<int> ver{1};
        auto bytes_of = [&](std::string_view p) -> const std::string* {
            if (p == "entry.wav") {
                return ver.load(std::memory_order_acquire) == 1 ? &long_wav_bytes : &one_wav_bytes;
            }
            if (p == "entry.audio.json") {
                return &entry_cfg;
            }
            if (p == "sync.audio.json") {
                return &sync_cfg;
            }
            if (p == "pl_sync.audio.json") {
                return &pl_cfg;
            }
            return nullptr;
        };
        slash::asset::FileSource src{
            .read = [&](std::string_view p) -> slash::Result<std::string> {
                if (const std::string* b = bytes_of(p)) {
                    return *b;
                }
                return make_error(slash::ErrorCode::NotFound, std::string(p));
            },
            .stamp = [&](std::string_view p) -> std::optional<slash::asset::FileStamp> {
                const std::string* b = bytes_of(p);
                if (b == nullptr) {
                    return std::nullopt;
                }
                return slash::asset::FileStamp{
                    .modified = p == "entry.wav" ? ver.load(std::memory_order_acquire) : 1,
                    .size = static_cast<std::uint64_t>(b->size())};
            },
        };
        slash::asset::Assets assets(src);
        slash::world::ComponentRegistry comps;
        slash::world::register_builtin_components(comps);
        slash::world::World world(comps);
        audio::Settings cfg = audio::settings(world);
        cfg.mix_rate = kTestRate;
        audio::install(world, assets, cfg);
        auto made = world.create("pl_sync");
        REQUIRE(made.ok());
        slash::world::SoundPlayer sp;
        sp.stream = "pl_sync.audio.json";
        sp.autoplay = true;
        world.ecs().emplace<slash::world::SoundPlayer>(made.value(), sp);
        std::vector<Frame> last;
        audio::set_sink(world, [&](std::span<const Frame> frames, audio::SpeakerMode) {
            last.assign(frames.begin(), frames.end());
        });
        world.step(0.02);
        REQUIRE_FALSE(last.empty());
        CHECK(last.back().left == doctest::Approx(0.2F).epsilon(1e-2));
        ver.store(2, std::memory_order_release);
        REQUIRE_FALSE(assets.poll().empty());
        world.step(0.02);
        bool saw_sync_marker = false;
        for (const Frame& f : last) {
            if (f.left > 0.55F && f.right < -0.55F) {
                saw_sync_marker = true;
                break;
            }
        }
        CHECK(saw_sync_marker);
    }
}

TEST_CASE("Fix wave 7: R5-1 pause and stop during draining_tail") {
    constexpr int kTestRate = 48000;
    constexpr std::size_t kWavFrames = 460;
    audio::Volumes unity{};
    unity[0] = {1.0F, 1.0F};

    struct BeforeMixGuard {
        ~BeforeMixGuard() noexcept {
            audio::detail::set_server_before_mix_hook_for_testing(nullptr, nullptr);
        }
    };

    auto make_marker_wav = [&]() {
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(kWavFrames);
        snd->samples.assign(kWavFrames * 2ULL, 0.0F);
        snd->samples[(kWavFrames - 1) * 2] = 0.75F;
        snd->samples[(kWavFrames - 1) * 2 + 1] = -0.75F;
        return snd;
    };

    auto make_const_wav = [&]() {
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(kWavFrames);
        snd->samples.resize(kWavFrames * 2ULL);
        for (std::size_t i = 0; i < kWavFrames; ++i) {
            snd->samples[i * 2] = 0.75F;
            snd->samples[i * 2 + 1] = -0.75F;
        }
        return snd;
    };

    std::vector<Frame> const_frames(kWavFrames, Frame{0.75F, -0.75F});
    const std::string const_wav_bytes = audio::encode_wav(const_frames, kTestRate, 16, 1);
    auto streamed_const_snd = std::make_shared<audio::Sound>();
    streamed_const_snd->format = audio::Sound::Format::Wav;
    streamed_const_snd->mix_rate = kTestRate;
    streamed_const_snd->channels = 2;
    streamed_const_snd->frames = static_cast<std::int64_t>(kWavFrames);
    streamed_const_snd->streamed = true;
    streamed_const_snd->open_stream =
        [const_wav_bytes]() -> slash::Result<std::unique_ptr<slash::platform::ReadStream>> {
        auto m = slash::platform::ReadStream::open_memory(const_wav_bytes);
        if (!m) {
            return m.error();
        }
        return std::make_unique<slash::platform::ReadStream>(std::move(m).value());
    };

    auto run_step = [](audio::Server& srv, std::uint64_t tok, std::span<Frame> buf) {
        if (tok != 0) {
            static_cast<void>(srv.mix_realtime_chunk(tok, buf));
            srv.pump_events();
        } else {
            srv.mix(buf);
        }
    };

    for (const bool rt_mode : {false, true}) {
        CAPTURE(rt_mode);
        audio::Server srv(kTestRate, audio::SpeakerMode::Stereo);
        const std::uint64_t tok = rt_mode ? srv.bind_consumer() : 0;
        if (rt_mode) {
            REQUIRE(tok != 0);
        }

        std::atomic<int> mix_calls{0};
        BeforeMixGuard const bm_guard;
        audio::detail::set_server_before_mix_hook_for_testing(
            [](void* ctx) {
                static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed);
            },
            &mix_calls);

        const auto id = srv.start(audio::sound_stream(make_marker_wav())->instantiate(kTestRate, 1),
                                  "Master", unity, 0.0, 1.0F);
        REQUIRE(id != 0);

        std::vector<Frame> block(512);
        run_step(srv, tok, block);
        CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
        CHECK(srv.is_active(id));

        REQUIRE(srv.set_paused(id, true));
        run_step(srv, tok, block);
        CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
        CHECK(block[13].left == doctest::Approx(0.73096F).epsilon(1e-4));
        CHECK(block[13].right == doctest::Approx(-0.73096F).epsilon(1e-4));
        CHECK(block[14].left == 0.0F);
        CHECK_FALSE(srv.is_active(id));
        CHECK_FALSE(srv.is_paused(id));
        CHECK(srv.voice_state(id) == audio::Server::VoiceState::Inactive);
        CHECK(srv.playback_count() == 0);

        for (int extra = 0; extra < 4; ++extra) {
            run_step(srv, tok, block);
            CHECK(block[0].left == 0.0F);
        }
        CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
        CHECK(srv.playback_count() == 0);

        if (rt_mode) {
            REQUIRE(srv.unbind_consumer(tok));
        }
    }

    const auto const_mem_snd = make_const_wav();
    audio::StreamFile rand_sf;
    rand_sf.kind = audio::StreamFile::Kind::Randomizer;
    rand_sf.playback_mode = audio::PlaybackMode::Sequential;
    rand_sf.random_pitch = 1.0F;
    rand_sf.random_volume_offset_db = 0.0F;

    for (const bool rt_mode : {false, true}) {
        for (const int variant : {0, 1, 2}) {
            CAPTURE(rt_mode);
            CAPTURE(variant);
            audio::Server srv(kTestRate, audio::SpeakerMode::Stereo);
            const std::uint64_t tok = rt_mode ? srv.bind_consumer() : 0;
            if (rt_mode) {
                REQUIRE(tok != 0);
            }

            std::atomic<int> mix_calls{0};
            BeforeMixGuard const bm_guard;
            audio::detail::set_server_before_mix_hook_for_testing(
                [](void* ctx) {
                    static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed);
                },
                &mix_calls);

            std::unique_ptr<audio::Playback> pb;
            if (variant == 0) {
                pb = audio::sound_stream(const_mem_snd)->instantiate(kTestRate, 2);
            } else if (variant == 1) {
                pb = audio::sound_stream(streamed_const_snd)->instantiate(kTestRate, 3);
            } else {
                pb = audio::randomizer_stream({{audio::sound_stream(const_mem_snd), 1.0F}}, rand_sf)
                         ->instantiate(kTestRate, 4);
            }

            const auto id = srv.start(std::move(pb), "Master", unity, 0.0, 1.0F);
            REQUIRE(id != 0);

            std::vector<Frame> block(512);
            run_step(srv, tok, block);
            CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
            CHECK(block[66].left == doctest::Approx(0.75F).epsilon(1e-3));
            CHECK(srv.is_active(id));

            REQUIRE(srv.stop(id));
            run_step(srv, tok, block);
            CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
            CHECK(block[0].left == doctest::Approx(0.75F).epsilon(1e-3));
            CHECK(block[13].left == doctest::Approx(0.73096F).epsilon(1e-3));
            CHECK(block[13].right == doctest::Approx(-0.73096F).epsilon(1e-3));
            CHECK(block[14].left == 0.0F);
            CHECK_FALSE(srv.is_active(id));
            CHECK(srv.voice_state(id) == audio::Server::VoiceState::Inactive);
            CHECK(srv.playback_count() == 0);

            run_step(srv, tok, block);
            CHECK(mix_calls.load(std::memory_order_relaxed) == 1);
            CHECK(block[0].left == 0.0F);

            if (rt_mode) {
                REQUIRE(srv.unbind_consumer(tok));
            }
        }
    }
}

TEST_CASE("Fix wave 7: I14 nested playlist full-pull finite metadata") {
    constexpr int kTestRate = 48000;

    auto make_end_marker_wav = [&](std::size_t len) {
        auto snd = std::make_shared<audio::Sound>();
        snd->format = audio::Sound::Format::Wav;
        snd->mix_rate = kTestRate;
        snd->channels = 2;
        snd->frames = static_cast<std::int64_t>(len);
        snd->samples.assign(len * 2ULL, 0.0F);
        snd->samples[(len - 1) * 2] = 0.75F;
        snd->samples[(len - 1) * 2 + 1] = -0.75F;
        return audio::sound_stream(snd);
    };

    auto make_playlist = [](std::shared_ptr<const audio::Stream> child, bool loop) {
        audio::StreamFile sf;
        sf.kind = audio::StreamFile::Kind::Playlist;
        sf.loop = loop;
        sf.fade_time = 0.0F;
        sf.streams = {{"only"}};
        return audio::playlist_stream({std::move(child)}, sf);
    };

    auto make_sync = [](std::shared_ptr<const audio::Stream> child) {
        audio::StreamFile sf;
        sf.kind = audio::StreamFile::Kind::Synchronized;
        sf.streams = {{"only", 1.0F, 0.0F}};
        return audio::synchronized_stream({std::move(child)}, sf);
    };

    auto make_rand = [](std::shared_ptr<const audio::Stream> child) {
        audio::StreamFile sf;
        sf.kind = audio::StreamFile::Kind::Randomizer;
        sf.playback_mode = audio::PlaybackMode::Sequential;
        sf.random_pitch = 1.0F;
        sf.random_volume_offset_db = 0.0F;
        return audio::randomizer_stream({{std::move(child), 1.0F}}, sf);
    };

    for (const std::size_t len : {std::size_t{126}, std::size_t{127}}) {
        for (const int topology : {0, 1, 2}) {
            CAPTURE(len);
            CAPTURE(topology);
            auto inner = make_playlist(make_end_marker_wav(len), false);
            std::shared_ptr<const audio::Stream> mid = inner;
            if (topology == 1) {
                mid = make_sync(inner);
            } else if (topology == 2) {
                mid = make_rand(inner);
            }
            auto outer = make_playlist(mid, false);

            auto pull_all = [&](std::initializer_list<int> sizes) {
                auto pb = outer->instantiate(kTestRate, 1);
                pb->start(0.0);
                std::vector<Frame> all;
                for (const int sz : sizes) {
                    if (!pb->is_playing()) {
                        break;
                    }
                    std::vector<Frame> buf(static_cast<std::size_t>(sz));
                    const int got = pb->mix(buf.data(), 1.0F, sz);
                    all.insert(all.end(), buf.begin(), buf.begin() + got);
                }
                CHECK_FALSE(pb->is_playing());
                return all;
            };

            const std::vector<Frame> single = pull_all({128, 128});
            const std::vector<Frame> split = pull_all({125, 128});
            const std::size_t expected_total = len + 2;
            REQUIRE(single.size() == expected_total);
            REQUIRE(split.size() == expected_total);
            for (std::size_t i = 0; i < expected_total; ++i) {
                CHECK(single[i].left == doctest::Approx(split[i].left).epsilon(1e-6));
                CHECK(single[i].right == doctest::Approx(split[i].right).epsilon(1e-6));
            }
            CHECK(single[len + 1].left == doctest::Approx(0.75F).epsilon(1e-5));
            CHECK(single[len + 1].right == doctest::Approx(-0.75F).epsilon(1e-5));
        }
    }

    {
        auto long_snd = std::make_shared<audio::Sound>();
        long_snd->format = audio::Sound::Format::Wav;
        long_snd->mix_rate = kTestRate;
        long_snd->channels = 2;
        long_snd->frames = 4850;
        long_snd->samples.assign(4850ULL * 2ULL, 0.25F);
        audio::StreamFile wav_sf;
        wav_sf.bpm = 600.0;
        wav_sf.beat_count = 1;
        auto pl = make_playlist(audio::sound_stream(long_snd, wav_sf), false);
        auto pb = pl->instantiate(kTestRate, 2);
        pb->start(0.0);
        int total = 0;
        std::vector<Frame> buf(512);
        while (pb->is_playing() && total < 6000) {
            const int got = pb->mix(buf.data(), 1.0F, 512);
            if (got == 512) {
                CHECK(pb->mix_valid_frames() == -1);
            }
            total += got;
        }
        CHECK(total == 4800);
        CHECK_FALSE(pb->is_playing());
    }

    {
        auto short_snd = std::make_shared<audio::Sound>();
        short_snd->format = audio::Sound::Format::Wav;
        short_snd->mix_rate = kTestRate;
        short_snd->channels = 2;
        short_snd->frames = 16;
        short_snd->samples.assign(16ULL * 2ULL, 0.2F);
        auto loop_pl = make_playlist(audio::sound_stream(short_snd), true);
        auto pb = loop_pl->instantiate(kTestRate, 3);
        pb->start(0.0);
        std::vector<Frame> buf(128);
        const int got = pb->mix(buf.data(), 1.0F, 128);
        CHECK(got == 128);
        CHECK(pb->is_playing());
        CHECK(pb->loop_count() >= 7);
        CHECK(pb->mix_valid_frames() == -1);
    }
}

TEST_CASE("audio rt: streaming WebM Opus video audio does zero RT allocs and survives seek/swap "
          "stress") {
    const std::string root = "audio_rt_video_opus_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"format": 1, "name": "RtVideo",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());

    const auto make_flat = [](std::array<std::uint8_t, 3> c) {
        slash::render::Image img;
        img.width = 32;
        img.height = 16;
        img.pixels.resize(32ULL * 16ULL * 4ULL);
        for (std::size_t i = 0; i < img.pixels.size(); i += 4) {
            img.pixels[i] = c[0];
            img.pixels[i + 1] = c[1];
            img.pixels[i + 2] = c[2];
            img.pixels[i + 3] = 255;
        }
        return img;
    };
    const std::vector<slash::render::Image> frames{make_flat({255, 0, 0}), make_flat({0, 0, 255})};
    slash::video::PcmAudio tone_440;
    tone_440.sample_rate = 48000;
    tone_440.channels = 2;
    tone_440.samples.resize(48000ULL * 2ULL * 2ULL);
    slash::video::PcmAudio tone_880;
    tone_880.sample_rate = 48000;
    tone_880.channels = 2;
    tone_880.samples.resize(48000ULL * 2ULL * 2ULL);
    for (std::size_t i = 0; i < 48000ULL * 2ULL; ++i) {
        const auto s440 = static_cast<std::int16_t>(std::lround(
            10000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / 48000.0)));
        const auto s880 = static_cast<std::int16_t>(std::lround(
            10000.0 * std::sin(2.0 * std::numbers::pi * 880.0 * static_cast<double>(i) / 48000.0)));
        tone_440.samples[i * 2] = s440;
        tone_440.samples[(i * 2) + 1] = s440;
        tone_880.samples[i * 2] = s880;
        tone_880.samples[(i * 2) + 1] = s880;
    }
    auto opus = slash::video::encode_opus(tone_880, 96000);
    REQUIRE(opus);
    const auto webm_a = slash::video::encode_matroska(frames, 1, 1, &tone_440, &opus.value());
    REQUIRE(webm_a);
    const auto webm_b = slash::video::encode_matroska(frames, 1, 1, nullptr, &opus.value());
    REQUIRE(webm_b);
    REQUIRE(slash::platform::write_file(root + "/a.mkv",
                                        std::string(webm_a.value().begin(), webm_a.value().end()))
                .ok());
    REQUIRE(slash::platform::write_file(root + "/b.webm",
                                        std::string(webm_b.value().begin(), webm_b.value().end()))
                .ok());

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::asset::Assets assets(slash::asset::folder_source(root));
    slash::world::World world(components);
    audio::install(world, assets);
    slash::video::install(world, assets);
    audio::Server* srv = audio::server(world);
    REQUIRE(srv != nullptr);
    const std::uint64_t token = srv->bind_consumer();
    REQUIRE(token != 0U);
    slash::video::set_real_time(world, true);

    const auto created = world.create("tv");
    REQUIRE(created);
    const entt::entity tv = created.value();
    auto& video = world.ecs().emplace<slash::world::Video>(tv);
    video.stream = "a.mkv";
    video.audio_track = 1;
    video.autoplay = true;
    video.loop = true;
    world.step(0.02);

    std::vector<Frame> out(static_cast<std::size_t>(audio::Server::kMixStep));
    bool saw_nonzero = false;
    std::size_t rt_allocs = 0;
    std::size_t rt_frees = 0;
    for (int i = 0; i < 8; ++i) {
#ifdef SLASH_TEST_COUNT_ALLOCS
        const AllocScope scope;
#endif
        const auto res = srv->mix_realtime_chunk(token, out, audio::Server::kMixStep);
#ifdef SLASH_TEST_COUNT_ALLOCS
        rt_allocs += scope.allocs();
        rt_frees += scope.frees();
#endif
        REQUIRE(res.frames > 0);
        for (std::size_t f = 0; f < res.frames; ++f) {
            if (std::abs(out[f].left) > 1e-3F || std::abs(out[f].right) > 1e-3F) {
                saw_nonzero = true;
            }
        }
    }
    CHECK(rt_allocs == 0);
    CHECK(rt_frees == 0);
    CHECK(saw_nonzero);

    std::atomic<bool> stop_flag{false};
    std::atomic<std::size_t> stress_allocs{0};
    std::atomic<std::size_t> stress_frees{0};
    std::atomic<std::size_t> rt_io_ops{0};
    std::atomic<std::size_t> rt_lock_ops{0};
    std::atomic<bool> saw_post_switch_nonzero{false};
    std::atomic<std::uint64_t> last_mixed{0};
    std::atomic<std::uint64_t> capture_start_frame{std::numeric_limits<std::uint64_t>::max()};
    std::atomic<bool> capture_armed{false};
    std::atomic<bool> capture_done{false};
    std::vector<Frame> capture_buf(4096);
    std::size_t capture_count = 0;
    const audio::Server::PlaybackId initial_voice_id =
        audio::detail::latest_video_voice_id_for_testing(*srv);
    std::thread audio_thread([&] {
        std::vector<Frame> buf(static_cast<std::size_t>(audio::Server::kMixStep));
#ifdef SLASH_AUDIO_TEST_HOOKS
        struct OpCtx {
            std::atomic<std::size_t>* io = nullptr;
            std::atomic<std::size_t>* locks = nullptr;
        } op_ctx{&rt_io_ops, &rt_lock_ops};
        audio::detail::set_stream_rt_op_hook_for_testing(
            [](void* raw, audio::detail::StreamRtOp op) {
                auto* ctx = static_cast<OpCtx*>(raw);
                switch (op) {
                case audio::detail::StreamRtOp::DecoderOpen:
                case audio::detail::StreamRtOp::DecoderRead:
                case audio::detail::StreamRtOp::DecoderSeek:
                    ctx->io->fetch_add(1, std::memory_order_relaxed);
                    break;
                case audio::detail::StreamRtOp::MutexLock:
                    ctx->locks->fetch_add(1, std::memory_order_relaxed);
                    break;
                case audio::detail::StreamRtOp::PoolNotify:
                    break;
                }
            },
            &op_ctx);
        struct ResetHook {
            ~ResetHook() { audio::detail::set_stream_rt_op_hook_for_testing(nullptr, nullptr); }
        } const reset_hook;
#endif
        while (!stop_flag.load(std::memory_order_acquire)) {
#ifdef SLASH_TEST_COUNT_ALLOCS
            const AllocScope scope;
#endif
            const auto res = srv->mix_realtime_chunk(token, buf, audio::Server::kMixStep);
#ifdef SLASH_TEST_COUNT_ALLOCS
            stress_allocs.fetch_add(scope.allocs(), std::memory_order_relaxed);
            stress_frees.fetch_add(scope.frees(), std::memory_order_relaxed);
#endif
            bool chunk_nonzero = false;
            for (std::size_t f = 0; f < res.frames; ++f) {
                if (std::abs(buf[f].left) > 1e-3F || std::abs(buf[f].right) > 1e-3F) {
                    saw_post_switch_nonzero.store(true, std::memory_order_relaxed);
                    chunk_nonzero = true;
                }
            }
            const std::uint64_t cur_mixed = srv->mixed_frames();
            last_mixed.store(cur_mixed, std::memory_order_relaxed);
            if (!capture_done.load(std::memory_order_relaxed) &&
                cur_mixed >= capture_start_frame.load(std::memory_order_acquire)) {
                if (chunk_nonzero) {
                    capture_armed.store(true, std::memory_order_relaxed);
                }
                if (capture_armed.load(std::memory_order_relaxed)) {
                    const std::size_t take =
                        std::min(res.frames, capture_buf.size() - capture_count);
                    std::copy_n(buf.data(), take, capture_buf.data() + capture_count);
                    capture_count += take;
                    if (capture_count >= capture_buf.size()) {
                        capture_done.store(true, std::memory_order_release);
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });

    int isolated_track_switches = 0;
    for (int iter = 0; iter < 24; ++iter) {
        auto& v = world.ecs().get<slash::world::Video>(tv);
        if (iter % 6 == 0) {
            v.stream = (iter % 12 == 0) ? "b.webm" : "a.mkv";
            if (v.stream != "a.mkv") {
                v.audio_track = 0;
            }
        } else if (iter % 6 == 1 && v.stream == "a.mkv") {
            v.audio_track = (v.audio_track == 0) ? 1 : 0;
            ++isolated_track_switches;
        } else if (iter % 6 == 2) {
            v.paused = !v.paused;
        } else if (iter % 6 == 4) {
            v.stream_position = 0.25 + (0.15 * static_cast<double>(iter % 4));
        }
        world.step(0.02);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    auto& pre_final_v = world.ecs().get<slash::world::Video>(tv);
    pre_final_v.paused = false;
    pre_final_v.stream = "a.mkv";
    pre_final_v.audio_track = 0;
    pre_final_v.stream_position = 0.0;
    world.step(0.02);
    const std::uint64_t pre_final_mixed = srv->mixed_frames();
    for (int w = 0; w < 100 && last_mixed.load(std::memory_order_acquire) < pre_final_mixed + 1024;
         ++w) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const audio::Server::PlaybackId id_before_final_switch =
        audio::detail::latest_video_voice_id_for_testing(*srv);

    auto& final_v = world.ecs().get<slash::world::Video>(tv);
    final_v.paused = false;
    final_v.stream = "a.mkv";
    final_v.audio_track = 1;
    final_v.stream_position = 0.0;
    world.step(0.02);
    const audio::Server::PlaybackId post_switch_voice_id =
        audio::detail::latest_video_voice_id_for_testing(*srv);
    const std::uint64_t post_switch_base_mixed = srv->mixed_frames();
    saw_post_switch_nonzero.store(false, std::memory_order_release);
    capture_start_frame.store(post_switch_base_mixed + 4096, std::memory_order_release);
    for (int w = 0; w < 500; ++w) {
        if (capture_done.load(std::memory_order_acquire) &&
            saw_post_switch_nonzero.load(std::memory_order_acquire)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    stop_flag.store(true, std::memory_order_release);
    audio_thread.join();
    REQUIRE(id_before_final_switch != 0);
    REQUIRE(post_switch_voice_id > id_before_final_switch);
    const audio::Playback* pb = srv->playback(post_switch_voice_id);
    REQUIRE(pb != nullptr);
    const std::uint64_t post_switch_reset_epoch = pb->reset_epoch();
    const std::uint64_t post_switch_produced_epoch = pb->produced_epoch();
    REQUIRE(capture_done.load());
    double re440 = 0.0;
    double im440 = 0.0;
    double re880 = 0.0;
    double im880 = 0.0;
    const auto sr = static_cast<double>(srv->mix_rate());
    for (std::size_t i = 0; i < capture_buf.size(); ++i) {
        const auto x = static_cast<double>(capture_buf[i].left);
        const double a440 = 2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / sr;
        const double a880 = 2.0 * std::numbers::pi * 880.0 * static_cast<double>(i) / sr;
        re440 += x * std::cos(a440);
        im440 -= x * std::sin(a440);
        re880 += x * std::cos(a880);
        im880 -= x * std::sin(a880);
    }
    const double power_440 = (re440 * re440) + (im440 * im440);
    const double power_880 = (re880 * re880) + (im880 * im880);
    CHECK(isolated_track_switches > 0);
    CHECK(initial_voice_id != 0);
    CHECK(post_switch_voice_id > initial_voice_id);
    CHECK(post_switch_produced_epoch > 0);
    CHECK(post_switch_produced_epoch == post_switch_reset_epoch);
    CHECK(power_880 > power_440 * 10.0);
    CHECK(rt_io_ops.load() == 0);
    CHECK(rt_lock_ops.load() == 0);
    CHECK(saw_post_switch_nonzero.load());
    CHECK(last_mixed.load() > post_switch_base_mixed);
    CHECK(stress_allocs.load() == 0);
    CHECK(stress_frees.load() == 0);

    slash::video::set_real_time(world, false);
    REQUIRE(srv->unbind_consumer(token));
    std::filesystem::remove_all(root);
}
