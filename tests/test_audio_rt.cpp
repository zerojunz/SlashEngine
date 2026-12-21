#include "slash/audio/audio.hpp"
#include "slash/audio/effects.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/core/json.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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

struct AllocScope {
    AllocScope() : prev_active_(g_count_allocs), prev_count_(g_alloc_count) {
        g_alloc_count = 0;
        g_count_allocs = true;
    }
    ~AllocScope() {
        g_count_allocs = prev_active_;
        g_alloc_count = prev_count_;
    }
    AllocScope(const AllocScope&) = delete;
    AllocScope& operator=(const AllocScope&) = delete;
    AllocScope(AllocScope&&) = delete;
    AllocScope& operator=(AllocScope&&) = delete;

    [[nodiscard]] std::size_t count() const { return g_alloc_count; }

private:
    bool prev_active_;
    std::size_t prev_count_;
};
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
    return ::operator new(size);
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
    std::free(ptr);
}
#endif

namespace {

constexpr int kRate = 48000;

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
    std::atomic<bool> ok{true};

    std::thread producer([&] {
        for (std::uint64_t i = 0; i < kTotal; ++i) {
            while (!ring.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        for (std::uint64_t i = 0; i < kTotal; ++i) {
            std::uint64_t val = 0;
            while (!ring.try_pop(val)) {
                std::this_thread::yield();
            }
            if (val != i) {
                ok.store(false, std::memory_order_relaxed);
                break;
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK(ok.load());
    CHECK(ring.empty());
}

TEST_CASE("CaptureInstance is race-free across producer and consumer threads") {
    audio::CaptureInstance capture(0.25F, kRate);
    constexpr int kChunk = 256;
    constexpr int kBatches = 200;
    std::atomic<bool> done{false};
    std::int64_t consumed = 0;

    std::thread producer([&] {
        const std::vector<Frame> src(kChunk, Frame{0.25F, -0.25F});
        std::vector<Frame> dst(kChunk);
        for (int b = 0; b < kBatches; ++b) {
            capture.process(src.data(), dst.data(), kChunk);
            if (b % 8 == 0) {
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        while (!done.load(std::memory_order_acquire) || capture.frames_available() > 0) {
            if (capture.can_get_buffer(128)) {
                const auto got = capture.get_buffer(128);
                consumed += static_cast<std::int64_t>(got.size());
                for (const Frame& f : got) {
                    if (f.left != 0.25F || f.right != -0.25F) {
                        FAIL("corrupted frame in CaptureInstance");
                    }
                }
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK(capture.pushed_frames() + capture.discarded_frames() == kChunk * kBatches);
    CHECK(consumed == capture.pushed_frames());
}

TEST_CASE("RecordInstance records without allocation in process and matches frames after drain") {
    TestMixContext context;
    audio::EffectSlot slot;
    slot.type = "record";
    auto made = audio::make_effect(slot, context);
    REQUIRE(made.ok());
    auto& record = static_cast<audio::RecordInstance&>(*made.value());

    const std::vector<Frame> block(512, Frame{0.5F, -0.25F});
    std::vector<Frame> dst(512);
    record.set_recording_active(true);

#ifdef SLASH_TEST_COUNT_ALLOCS
    {
        AllocScope scope;
        for (int i = 0; i < 8; ++i) {
            record.process(block.data(), dst.data(), 512);
        }
        CHECK(scope.count() == 0);
    }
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

TEST_CASE("SpectrumAnalyzerInstance double/triple buffering is race-free across threads") {
    audio::SpectrumAnalyzerInstance analyzer(256, kRate);
    std::atomic<bool> done{false};
    std::atomic<bool> valid{true};

    std::thread producer([&] {
        std::vector<Frame> src(512, Frame{0.4F, 0.4F});
        std::vector<Frame> dst(512);
        for (int i = 0; i < 200; ++i) {
            analyzer.process(src.data(), dst.data(), 512);
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        while (!done.load(std::memory_order_acquire)) {
            const Frame mag = analyzer.magnitude_for_frequency_range(0.0F, 4000.0F);
            if (!std::isfinite(mag.left) || !std::isfinite(mag.right)) {
                valid.store(false, std::memory_order_relaxed);
            }
        }
    });

    producer.join();
    consumer.join();
    CHECK(valid.load());
    CHECK(analyzer.magnitude_for_frequency_range(0.0F, 50.0F).left > 0.1F);
}

TEST_CASE("GeneratorPlayback ring buffer is race-free across producer and consumer threads") {
    audio::StreamFile settings;
    settings.mix_rate = static_cast<float>(kRate);
    settings.buffer_length = 0.25F;
    auto stream = audio::generator_stream(settings);
    auto playback = stream->instantiate(kRate, 1);
    auto* gen = playback->generator();
    REQUIRE(gen != nullptr);
    playback->start(0.0);

    constexpr int kChunk = 128;
    constexpr int kTotalChunks = 200;
    std::atomic<bool> done{false};
    std::atomic<int> pushed{0};

    std::thread producer([&] {
        const std::vector<Frame> src(kChunk, Frame{0.2F, -0.2F});
        for (int i = 0; i < kTotalChunks; ++i) {
            while (!gen->push_buffer(src)) {
                std::this_thread::yield();
            }
            pushed.fetch_add(kChunk, std::memory_order_release);
        }
        done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        std::vector<Frame> out(kChunk);
        int consumed_chunks = 0;
        while (!done.load(std::memory_order_acquire) || consumed_chunks < kTotalChunks) {
            static_cast<void>(playback->mix(out.data(), 1.0F, kChunk));
            if (done.load(std::memory_order_acquire)) {
                ++consumed_chunks;
            }
            std::this_thread::yield();
        }
    });

    producer.join();
    consumer.join();
    CHECK(pushed.load() == kChunk * kTotalChunks);
    CHECK(playback->position() > 0.0);
}

TEST_CASE("PlaylistPlayback and InteractivePlayback drain clip changes without mix allocations") {
    auto a = make_tone_stream(1024, 0.2F, false);
    auto b = make_tone_stream(1024, 0.4F, false);

    audio::StreamFile playlist_cfg;
    playlist_cfg.kind = audio::StreamFile::Kind::Playlist;
    playlist_cfg.loop = true;
    playlist_cfg.streams = {{"clip_a"}, {"clip_b"}};
    auto playlist = audio::playlist_stream({a, b}, playlist_cfg)->instantiate(kRate, 7);
    playlist->start(0.0);

    std::vector<Frame> out(2048);
#ifdef SLASH_TEST_COUNT_ALLOCS
    {
        AllocScope scope;
        static_cast<void>(playlist->mix(out.data(), 1.0F, 2048));
        CHECK(scope.count() == 0);
    }
#else
    static_cast<void>(playlist->mix(out.data(), 1.0F, 2048));
#endif
    std::vector<audio::ClipChange> changes;
    playlist->take_clip_changes(changes);
    REQUIRE(changes.size() >= 2);
    CHECK(changes[0].clip == "clip_a");
    CHECK(changes[1].clip == "clip_b");
    CHECK(changes[1].from == "clip_a");
    CHECK(changes[1].automatic);

    audio::StreamFile interactive_cfg;
    interactive_cfg.kind = audio::StreamFile::Kind::Interactive;
    interactive_cfg.initial_clip = 0;
    interactive_cfg.clips = {
        {.name = "intro", .stream = "a"},
        {.name = "battle", .stream = "b"},
    };
    audio::StreamFile::Transition transition;
    transition.from_clip = 0;
    transition.to_clip = 1;
    transition.from_time = audio::TransitionFrom::Immediate;
    transition.fade_mode = audio::FadeMode::Disabled;
    interactive_cfg.transitions = {transition};
    auto interactive = audio::interactive_stream(
                           {make_tone_stream(4096, 0.1F, true), make_tone_stream(4096, 0.3F, true)},
                           interactive_cfg)
                           ->instantiate(kRate, 3);
    interactive->start(0.0);
    static_cast<void>(interactive->mix(out.data(), 1.0F, 512));
    interactive->set_parameter("switch_to_clip", json::Value("battle"));
#ifdef SLASH_TEST_COUNT_ALLOCS
    {
        AllocScope scope;
        static_cast<void>(interactive->mix(out.data(), 1.0F, 1024));
        CHECK(scope.count() == 0);
    }
#else
    static_cast<void>(interactive->mix(out.data(), 1.0F, 1024));
#endif
    changes.clear();
    interactive->take_clip_changes(changes);
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].clip == "intro");
    CHECK(changes[1].clip == "battle");
    CHECK(changes[1].from == "intro");
}

TEST_CASE("Server::mix performs zero heap allocations in steady state") {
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
            {"name": "SFX", "send": "Master"},
            {"name": "Music", "send": "Master"}
        ]
    })"));
    REQUIRE(layout.ok());
    server.set_layout(layout.value());

    audio::record_effect(server, 0, 3)->set_recording_active(true);

    const auto tone = make_tone_stream(8192, 0.2F, true);
    const auto voice =
        server.start(tone->instantiate(kRate, 1), "SFX", {Frame{0.5F, 0.5F}}, 0.0, 1.0F);
    server.set_bus_volumes(voice, {{"SFX", {Frame{0.5F, 0.5F}}}, {"Music", {Frame{0.25F, 0.25F}}}});

    audio::StreamFile gen_cfg;
    gen_cfg.mix_rate = static_cast<float>(kRate);
    gen_cfg.buffer_length = 0.5F;
    const auto gen_id = server.start(audio::generator_stream(gen_cfg)->instantiate(kRate, 2),
                                     "Master", {Frame{0.2F, 0.2F}}, 0.0, 1.0F);
    auto* gen = server.playback(gen_id)->generator();
    REQUIRE(gen != nullptr);
    const std::vector<Frame> gen_frames(4096, Frame{0.1F, -0.1F});
    CHECK(gen->push_buffer(gen_frames));

    const auto graph_json = parse_json(R"({
        "length": 0,
        "nodes": {
            "wave": {"type": "wave", "stream": "tone.wav", "loop": true}
        },
        "output": "wave"
    })");
    REQUIRE(audio::validate_sound_graph(graph_json, "/graph").empty());
    auto graph = std::make_shared<audio::SoundGraph>(audio::parse_sound_graph(graph_json));
    server.start(audio::graph_stream(graph, {tone})->instantiate(kRate, 3), "Music",
                 {Frame{0.2F, 0.2F}}, 0.0, 1.0F);

    audio::StreamFile playlist_cfg;
    playlist_cfg.kind = audio::StreamFile::Kind::Playlist;
    playlist_cfg.loop = true;
    playlist_cfg.streams = {{"p0"}, {"p1"}};
    server.start(audio::playlist_stream(
                     {make_tone_stream(1024, 0.1F, false), make_tone_stream(1024, 0.2F, false)},
                     playlist_cfg)
                     ->instantiate(kRate, 4),
                 "Music", {Frame{0.15F, 0.15F}}, 0.0, 1.0F);

    std::vector<Frame> out(audio::Server::kMixStep);
    server.mix(out);

#ifdef SLASH_TEST_COUNT_ALLOCS
    {
        AllocScope scope;
        for (int i = 0; i < 6; ++i) {
            server.mix(out);
        }
        CHECK(scope.count() == 0);
    }
#else
    for (int i = 0; i < 6; ++i) {
        server.mix(out);
    }
#endif

    audio::record_effect(server, 0, 3)->set_recording_active(false);
    CHECK(audio::record_effect(server, 0, 3)->frames().size() ==
          static_cast<std::size_t>(audio::Server::kMixStep) * 7);
}
