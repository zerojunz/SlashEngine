#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/core/json.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <thread>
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

void* alloc_aligned(std::size_t size, std::size_t alignment) {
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

void free_aligned(void* ptr) noexcept {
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

void* operator new(std::size_t size) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) {
        return ptr;
    }
    std::abort();
}

void* operator new[](std::size_t size) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) {
        return ptr;
    }
    std::abort();
}

void* operator new(std::size_t size, std::align_val_t alignment) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_aligned(size, static_cast<std::size_t>(alignment))) {
        return ptr;
    }
    std::abort();
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* ptr = alloc_aligned(size, static_cast<std::size_t>(alignment))) {
        return ptr;
    }
    std::abort();
}

void operator delete(void* ptr) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

void operator delete[](void* ptr, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    if (ptr != nullptr && g_count_allocs) {
        ++g_free_count;
    }
    free_aligned(ptr);
}
#endif

namespace {

constexpr int kRate = 48000;
constexpr auto kStressTimeout = std::chrono::seconds(10);

struct StressGuard {
    explicit StressGuard(std::chrono::seconds timeout = kStressTimeout)
        : deadline(std::chrono::steady_clock::now() + timeout) {}

    [[nodiscard]] bool keep_going() const noexcept {
        return !cancel.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < deadline;
    }

    void fail() noexcept {
        failed.store(true, std::memory_order_release);
        cancel.store(true, std::memory_order_release);
    }

    void stop() noexcept { cancel.store(true, std::memory_order_release); }

    std::chrono::steady_clock::time_point deadline;
    std::atomic<bool> cancel{false};
    std::atomic<bool> failed{false};
};

struct TestMixContext final : audio::MixContext {
    [[nodiscard]] int mix_rate() const override { return kRate; }
    Frame* bus_buffer(std::string_view /*bus*/, int /*channel*/) override { return nullptr; }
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

TEST_CASE("SpscRing handles capacity rounding, empty/full edges, wraparound, and clear") {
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
    ring.clear();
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
    CHECK_FALSE(guard.failed.load());
    CHECK(popped.load() == kTotal);
    CHECK(ring.empty());
}

TEST_CASE("Server input handles concurrent wrap, stalled reads, and reactivation cleanly") {
    constexpr int kSmallRate = 512;
    audio::Server server(kSmallRate);
    server.set_input_enabled(true);
    REQUIRE(server.set_input_active(true));

    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> mic_samples_checked{0};
    std::atomic<std::uint64_t> bulk_samples_checked{0};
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
            while (guard.keep_going() && takes_observed.load(std::memory_order_acquire) <= take) {
                std::this_thread::yield();
            }
        }
        while (guard.keep_going() && bulk_samples_checked.load(std::memory_order_acquire) == 0) {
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
                for (std::uint64_t idx = start; idx < snap.recorded && guard.keep_going(); ++idx) {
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
                for (const Frame& f : got) {
                    if (!std::isfinite(f.left) || !std::isfinite(f.right) || f.left <= 0.0F ||
                        f.right <= 0.0F) {
                        guard.fail();
                        return;
                    }
                    bulk_samples_checked.fetch_add(1, std::memory_order_relaxed);
                }
            }
            std::this_thread::yield();
        }
    });

    producer.join();
    stalled_mic.join();
    bulk_reader.join();

    CHECK_FALSE(guard.failed.load());
    CHECK(takes_observed.load() == 4);
    CHECK(mic_samples_checked.load() > 0);
    CHECK(bulk_samples_checked.load() > 0);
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

TEST_CASE("CaptureInstance is race-free across producer and consumer threads") {
    audio::CaptureInstance capture(0.25F, kRate);
    constexpr int kChunk = 256;
    constexpr int kBatches = 200;
    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<std::int64_t> consumed{0};

    std::thread producer([&] {
        const std::vector<Frame> src(kChunk, Frame{0.25F, -0.25F});
        std::vector<Frame> dst(kChunk);
        for (int b = 0; b < kBatches && guard.keep_going(); ++b) {
            capture.process(src.data(), dst.data(), kChunk);
            if (b % 8 == 0) {
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        while (guard.keep_going() &&
               (!done.load(std::memory_order_acquire) || capture.frames_available() > 0)) {
            if (capture.can_get_buffer(128)) {
                const auto got = capture.get_buffer(128);
                consumed.fetch_add(static_cast<std::int64_t>(got.size()),
                                   std::memory_order_relaxed);
                for (const Frame& f : got) {
                    if (f.left != 0.25F || f.right != -0.25F) {
                        guard.fail();
                        return;
                    }
                }
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK_FALSE(guard.failed.load());
    CHECK(capture.pushed_frames() + capture.discarded_frames() == kChunk * kBatches);
    CHECK(consumed.load() == capture.pushed_frames());
}

TEST_CASE("RecordInstance isolates takes, preserves synchronous length, and counts RT drops") {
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

    SUBCASE("concurrent start, stop, restart, and tagged blocks never leak across takes") {
        StressGuard guard;
        std::atomic<bool> stop_producer{false};
        std::atomic<std::uint64_t> old_written{0};

        std::thread producer([&] {
            std::vector<Frame> dst(256);
            std::vector<Frame> block(256);
            std::uint64_t seq = 0;
            while (guard.keep_going() && !stop_producer.load(std::memory_order_acquire)) {
                for (std::size_t i = 0; i < block.size(); ++i) {
                    block[i] = {static_cast<float>(seq + 1), -static_cast<float>(seq + 1)};
                }
                record.process(block.data(), dst.data(), static_cast<int>(block.size()));
                ++seq;
                old_written.fetch_add(1, std::memory_order_relaxed);
                if (seq % 16 == 0) {
                    std::this_thread::yield();
                }
            }
        });

        for (int take = 0; take < 8 && guard.keep_going(); ++take) {
            record.set_recording_active(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            record.set_recording_active(false);
            const auto captured = record.frames();
            for (const Frame& f : captured) {
                if (f.left != -f.right || f.left < 1.0F) {
                    guard.fail();
                    break;
                }
            }
        }
        stop_producer.store(true, std::memory_order_release);
        producer.join();
        CHECK_FALSE(guard.failed.load());
        CHECK(old_written.load() > 0);
    }

    SUBCASE("RT ring overflow retains exact prefix and exact drop count") {
        constexpr std::size_t kExtra = 1024;
        constexpr std::size_t kTotal = audio::RecordInstance::kRingFrames + kExtra;
        std::vector<Frame> src(kTotal);
        std::vector<Frame> dst(kTotal);
        for (std::size_t i = 0; i < kTotal; ++i) {
            const float val = static_cast<float>((i % 65536) + 1);
            src[i] = {val, -val};
        }
        record.set_recording_active(true);
        record.process(src.data(), dst.data(), static_cast<int>(kTotal));
        record.set_recording_active(false);

        const auto captured = record.frames();
        REQUIRE(captured.size() == audio::RecordInstance::kRingFrames);
        CHECK(captured.front() == src.front());
        CHECK(captured.back() == src[audio::RecordInstance::kRingFrames - 1]);
        CHECK(record.dropped_frames() == kExtra);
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

    SUBCASE("realtime mix fills ring and reports exact drop count") {
        auto server = make_server();
        auto* rec = audio::record_effect(*server, 0, 0);
        rec->set_recording_active(true);
        static_cast<void>(mix_all(*server, kTotalFrames, true));
        rec->set_recording_active(false);
        CHECK(rec->frames().size() == audio::RecordInstance::kRingFrames);
        CHECK(rec->dropped_frames() == kTotalFrames - audio::RecordInstance::kRingFrames);
    }
}

TEST_CASE("SpectrumAnalyzerInstance triple buffering publishes observed updates") {
    audio::SpectrumAnalyzerInstance analyzer(256, kRate);
    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<int> valid_reads{0};

    std::thread producer([&] {
        std::vector<Frame> src(512, Frame{0.4F, 0.4F});
        std::vector<Frame> dst(512);
        for (int i = 0; i < 400 && guard.keep_going(); ++i) {
            analyzer.process(src.data(), dst.data(), 512);
            if (valid_reads.load(std::memory_order_acquire) < 5 && i > 100) {
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        while (guard.keep_going() && (!done.load(std::memory_order_acquire) ||
                                      valid_reads.load(std::memory_order_relaxed) < 5)) {
            const Frame mag = analyzer.magnitude_for_frequency_range(0.0F, 4000.0F);
            if (!std::isfinite(mag.left) || !std::isfinite(mag.right)) {
                guard.fail();
                return;
            }
            if (mag.left > 0.1F) {
                valid_reads.fetch_add(1, std::memory_order_release);
            }
            std::this_thread::yield();
        }
    });

    producer.join();
    consumer.join();
    CHECK_FALSE(guard.failed.load());
    CHECK(valid_reads.load() >= 5);
}

TEST_CASE("GeneratorPlayback lifecycle stop, clear, refill, and restart are race-free") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;
    auto stream = audio::generator_stream(settings);
    auto playback = stream->instantiate(kRate, 1);
    auto* gen = playback->generator();
    REQUIRE(gen != nullptr);
    playback->start(0.0);

    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<bool> saw_take2{false};
    std::atomic<int> pushed_take1{0};

    std::thread consumer([&] {
        std::vector<Frame> out(128);
        while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
            const int mixed = playback->mix(out.data(), 1.0F, static_cast<int>(out.size()));
            for (int i = 0; i < mixed; ++i) {
                const Frame f = out[static_cast<std::size_t>(i)];
                if (!std::isfinite(f.left) || !std::isfinite(f.right) ||
                    std::abs(f.left + f.right) > 0.001F) {
                    guard.fail();
                    return;
                }
                if (f.left > 0.5F) {
                    saw_take2.store(true, std::memory_order_release);
                }
            }
            std::this_thread::yield();
        }
    });

    const std::vector<Frame> take1(128, Frame{0.25F, -0.25F});
    for (int i = 0; i < 40 && guard.keep_going(); ++i) {
        while (!gen->push_buffer(take1)) {
            if (!guard.keep_going()) {
                guard.fail();
                break;
            }
            std::this_thread::yield();
        }
        pushed_take1.fetch_add(128, std::memory_order_relaxed);
    }

    playback->stop();
    gen->clear_buffer();
    const std::vector<Frame> take2(2048, Frame{0.6F, -0.6F});
    const bool refilled = gen->push_buffer(take2);
    playback->start(0.0);

    for (int i = 0; i < 200 && guard.keep_going() && !saw_take2.load(std::memory_order_acquire);
         ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    done.store(true, std::memory_order_release);
    consumer.join();
    CHECK_FALSE(guard.failed.load());
    CHECK(refilled);
    CHECK(pushed_take1.load() == 40 * 128);
    CHECK(saw_take2.load());
}

TEST_CASE("PlaylistPlayback and InteractivePlayback keep the latest 64 clip changes") {
    auto make_clip = [](int frames, float val) { return make_tone_stream(frames, val, false); };

    SUBCASE("PlaylistPlayback 65 and 129 changes") {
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
            const int last_event_num = target_changes;
            const std::string_view expected_last =
                (last_event_num % 2 == 1) ? cfg.streams[0].stream : cfg.streams[1].stream;
            const std::string_view expected_prev =
                (last_event_num % 2 == 1) ? cfg.streams[1].stream : cfg.streams[0].stream;
            CHECK(changes.back().clip == expected_last);
            CHECK(changes.back().from == expected_prev);
            CHECK(changes.back().automatic);
            changes.clear();
            playback->take_clip_changes(changes);
            CHECK(changes.empty());
        }
    }

    SUBCASE("InteractivePlayback 65 and 129 changes") {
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
            const std::string_view expected_last =
                cfg.clips[static_cast<std::size_t>((target_changes - 1) % 2)].name;
            const std::string_view expected_prev =
                cfg.clips[static_cast<std::size_t>((target_changes - 2) % 2)].name;
            CHECK(changes.back().clip == expected_last);
            CHECK(changes.back().from == expected_prev);
            CHECK(changes.back().transition == 0);
            CHECK_FALSE(changes.back().automatic);
            changes.clear();
            playback->take_clip_changes(changes);
            CHECK(changes.empty());
        }
    }
}

TEST_CASE("InteractivePlayback handles concurrent switches, queries, and drains") {
    audio::StreamFile cfg;
    cfg.kind = audio::StreamFile::Kind::Interactive;
    cfg.initial_clip = 0;
    cfg.clips = {
        {.name = "concurrent_intro_clip_name_exceeding_sso", .stream = "a"},
        {.name = "concurrent_battle_clip_name_exceeding_sso", .stream = "b"},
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

    StressGuard guard;
    std::atomic<bool> done{false};
    std::atomic<std::size_t> drained_count{0};

    std::thread mixer([&] {
        std::vector<Frame> out(256);
        for (int i = 0; i < 400 && guard.keep_going(); ++i) {
            static_cast<void>(playback->mix(out.data(), 1.0F, 256));
            std::this_thread::yield();
        }
        done.store(true, std::memory_order_release);
    });

    std::thread controller([&] {
        std::vector<audio::ClipChange> changes;
        int idx = 0;
        while (guard.keep_going() && !done.load(std::memory_order_acquire)) {
            const std::string& want = cfg.clips[static_cast<std::size_t>(idx & 1)].name;
            playback->set_parameter("switch_to_clip", json::Value(want));
            const std::string_view cur = playback->clip();
            if (!cur.empty() && cur != cfg.clips[0].name && cur != cfg.clips[1].name) {
                guard.fail();
                return;
            }
            const json::Value param = playback->parameter("switch_to_clip");
            if (!param.is_string()) {
                guard.fail();
                return;
            }
            changes.clear();
            playback->take_clip_changes(changes);
            drained_count.fetch_add(changes.size(), std::memory_order_relaxed);
            ++idx;
            std::this_thread::yield();
        }
    });

    mixer.join();
    controller.join();
    CHECK_FALSE(guard.failed.load());
    CHECK(drained_count.load() > 0);
}

TEST_CASE("Compressor sidechain performs zero bus-name lookups during steady-state mix") {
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

    const int music = ducking.bus_index("Music");
    CHECK(ducking.bus_peak_db(music, 0).left ==
          doctest::Approx(audio::linear_to_db(0.25F)).epsilon(0.001));
    CHECK(ducking.bus_peak_db(music, 2).left < audio::linear_to_db(0.05F));
}

#ifdef SLASH_TEST_COUNT_ALLOCS
TEST_CASE("Allocation hooks intercept scalar, array, and aligned new and delete") {
    std::size_t scalar_a = 0;
    std::size_t scalar_f = 0;
    {
        AllocScope scope;
        int* p = new int(42);
        touch_ptr(p);
        delete p;
        scalar_a = scope.allocs();
        scalar_f = scope.frees();
    }
    CHECK(scalar_a >= 1);
    CHECK(scalar_f >= 1);

    std::size_t array_a = 0;
    std::size_t array_f = 0;
    {
        AllocScope scope;
        int* p = new int[16];
        touch_ptr(p);
        delete[] p;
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
}
#endif

TEST_CASE("Server::mix and GraphPlayback first use perform zero heap allocations or frees") {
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
#else
    for (int i = 0; i < 7; ++i) {
        server.mix(out);
    }
#endif

    CHECK(server.is_active(voice));
    CHECK(server.is_active(gen_id));
    CHECK(server.is_active(playlist_id));
    CHECK(server.is_active(graph_id));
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
