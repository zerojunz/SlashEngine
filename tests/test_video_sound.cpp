#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/session.hpp"
#include "slash/core/bits.hpp"
#include "slash/platform/file.hpp"
#include "slash/video/video.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace slash;

namespace {

using Bytes = std::vector<std::uint8_t>;

render::Image flat(std::array<std::uint8_t, 3> color) {
    render::Image image;
    image.width = 32;
    image.height = 16;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 4);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        image.pixels[i] = color[0];
        image.pixels[i + 1] = color[1];
        image.pixels[i + 2] = color[2];
        image.pixels[i + 3] = 255;
    }
    return image;
}

video::PcmAudio stereo_tone(int frames, std::int16_t amplitude) {
    video::PcmAudio audio;
    for (int i = 0; i < frames; ++i) {
        audio.samples.push_back(i % 96 < 48 ? amplitude : static_cast<std::int16_t>(-amplitude));
        audio.samples.push_back(static_cast<std::int16_t>(((i % 100) * 100) - 5000));
    }
    return audio;
}

Bytes element(std::uint32_t id, const Bytes& body) {
    Bytes out;
    for (int shift = 24; shift >= 0; shift -= 8) {
        if ((id >> static_cast<unsigned>(shift)) != 0) {
            out.push_back(static_cast<std::uint8_t>((id >> static_cast<unsigned>(shift)) & 0xFFU));
        }
    }
    out.push_back(0x01);
    for (int shift = 48; shift >= 0; shift -= 8) {
        out.push_back(
            static_cast<std::uint8_t>((body.size() >> static_cast<unsigned>(shift)) & 0xFFU));
    }
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Bytes unknown_size(std::uint32_t id, const Bytes& body) {
    Bytes out = element(id, {});
    std::fill(out.end() - 7, out.end(), 0xFF);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Bytes number(std::uint32_t id, std::uint64_t value) {
    Bytes body;
    for (int shift = 56; shift >= 0; shift -= 8) {
        body.push_back(static_cast<std::uint8_t>((value >> static_cast<unsigned>(shift)) & 0xFFU));
    }
    return element(id, body);
}

Bytes text(std::uint32_t id, std::string_view value) {
    return element(id, Bytes(value.begin(), value.end()));
}

Bytes real(std::uint32_t id, double value) {
    const auto bits = slash::bit_cast<std::uint64_t>(value);
    Bytes body;
    for (int shift = 56; shift >= 0; shift -= 8) {
        body.push_back(static_cast<std::uint8_t>((bits >> static_cast<unsigned>(shift)) & 0xFFU));
    }
    return element(id, body);
}

Bytes join(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& part : parts) {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

Bytes samples(std::initializer_list<int> values) {
    Bytes out;
    for (const int value : values) {
        const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(value));
        out.push_back(static_cast<std::uint8_t>(bits & 0xFFU));
        out.push_back(static_cast<std::uint8_t>(bits >> 8U));
    }
    return out;
}

Bytes block(std::uint32_t id, std::uint8_t track, std::uint8_t flags, const Bytes& lacing,
            const Bytes& data) {
    Bytes body{static_cast<std::uint8_t>(0x80U | track), 0x00, 0x00, flags};
    body.insert(body.end(), lacing.begin(), lacing.end());
    body.insert(body.end(), data.begin(), data.end());
    return element(id, body);
}

Bytes header(std::string_view doc_type) {
    return element(0x1A45DFA3, text(0x4282, doc_type));
}

Bytes video_track(std::string_view codec, const Bytes& extra = {}) {
    return element(0xAE, join({number(0xD7, 1), number(0x83, 1), text(0x86, codec), extra,
                               element(0xE0, join({number(0xB0, 32), number(0xBA, 16)}))}));
}

Bytes audio_track(std::uint64_t track, std::string_view codec, int channels,
                  const Bytes& extra = {}) {
    return element(0xAE,
                   join({number(0xD7, track), number(0x83, 2), text(0x86, codec), extra,
                         element(0xE1, join({real(0xB5, 8000.0),
                                             number(0x9F, static_cast<std::uint64_t>(channels)),
                                             number(0x6264, 16)}))}));
}

Bytes key_frame(std::array<std::uint8_t, 3> color) {
    auto unit = video::encode_frame(video::to_yuv420(flat(color)));
    REQUIRE(unit);
    return unit.value();
}

Bytes file_of(const Bytes& tracks, const Bytes& clusters) {
    return join(
        {header("webm"), element(0x18538067, join({element(0x1549A966, number(0x2AD7B1, 1000000)),
                                                   element(0x1654AE6B, tracks), clusters}))});
}

Bytes cluster_of_silence() {
    return element(0x1F43B675,
                   join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 0}))}));
}

std::string error_of(const Bytes& bytes) {
    auto read = video::read_matroska(bytes);
    return read ? std::string() : read.error().message;
}

}

TEST_CASE("video: Matroska files keep AV1 frames and PCM audio") {
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 255, 0}),
                                            flat({0, 0, 255})};
    const video::PcmAudio audio = stereo_tone(14400, 8000);
    const auto bytes = video::encode_matroska(frames, 10, 1, &audio);
    REQUIRE(bytes);
    auto read = video::read_matroska(bytes.value());
    REQUIRE_MESSAGE(read, (read ? std::string() : read.error().message));
    const video::VideoFile& file = read.value();
    CHECK(file.width == 32);
    CHECK(file.height == 16);
    REQUIRE(file.frames.size() == 3);
    CHECK(file.frames[1].key);
    CHECK(file.frame_time(1) == doctest::Approx(0.1));
    CHECK(file.length() == doctest::Approx(0.3));
    CHECK_FALSE(file.config.empty());
    REQUIRE(file.audio.size() == 1);
    const video::AudioTrack& track = file.audio[0];
    CHECK(track.codec == video::AudioTrack::Codec::Pcm);
    CHECK(track.codec_id == "A_PCM/INT/LIT");
    CHECK(track.sample_rate == 48000);
    CHECK(track.channels == 2);
    CHECK(track.bits == 16);
    CHECK(track.packets.size() == 15);

    auto decoded = video::decode_audio(file, 0);
    REQUIRE(decoded);
    CHECK(decoded.value().sample_rate == 48000);
    CHECK(decoded.value().channels == 2);
    REQUIRE(decoded.value().samples.size() == audio.samples.size());
    for (const std::size_t i :
         {std::size_t{0}, std::size_t{1}, std::size_t{97}, std::size_t{28799}}) {
        CHECK(decoded.value().samples[i] == static_cast<float>(audio.samples[i]) / 32768.0F);
    }
    CHECK(video::decode_audio(file, 1).error().message == "the video has 1 audio tracks, not 2");

    video::Decoder decoder;
    render::Image picture;
    REQUIRE(decoder.decode(file, 2, picture));
    CHECK(picture.pixels[0] < 8);
    CHECK(picture.pixels[2] > 240);

    const auto silent = video::encode_matroska(frames, 10);
    REQUIRE(silent);
    CHECK(video::read_matroska(silent.value()).value().audio.empty());
}

TEST_CASE("video: Matroska's laced blocks, clusters of unknown size and what can't be read") {
    const Bytes tracks = join({video_track("V_AV1"), audio_track(2, "A_PCM/INT/LIT", 1)});
    const Bytes clusters = join(
        {unknown_size(0x1F43B675,
                      join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                            block(0xA3, 2, 0x82, {0x02, 4, 2}, samples({1, 2, 3, 4, 5, 6}))})),
         element(0x1F43B675, join({number(0xE7, 100),
                                   element(0xA0, block(0xA1, 1, 0x00, {}, key_frame({0, 0, 255}))),
                                   block(0xA3, 2, 0x86, {0x02, 0x84, 0xBD}, samples({7, 8, 9, 10})),
                                   block(0xA3, 2, 0x84, {0x01}, samples({11, 12}))}))});
    auto read = video::read_matroska(file_of(tracks, clusters));
    REQUIRE_MESSAGE(read, (read ? std::string() : read.error().message));
    REQUIRE(read.value().frames.size() == 2);
    CHECK(read.value().frame_time(1) == doctest::Approx(0.1));
    CHECK(read.value().config.empty());
    auto decoded = video::decode_audio(read.value(), 0);
    REQUIRE(decoded);
    CHECK(decoded.value().channels == 1);
    REQUIRE(decoded.value().samples.size() == 12);
    for (std::size_t i = 0; i < 12; ++i) {
        CHECK(decoded.value().samples[i] == static_cast<float>(i + 1) / 32768.0F);
    }

    const Bytes surround = file_of(
        join({video_track("V_AV1"), audio_track(2, "A_PCM/INT/LIT", 6)}),
        element(0x1F43B675,
                join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 0})),
                      block(0xA3, 2, 0x80, {}, samples({1000, 2000, 3000, 9999, 4000, 5000}))})));
    decoded = video::decode_audio(video::read_matroska(surround).value(), 0);
    REQUIRE(decoded);
    REQUIRE(decoded.value().samples.size() == 2);
    CHECK(decoded.value().samples[0] * 32768.0F == doctest::Approx(1000 + (0.70710678 * 7000)));
    CHECK(decoded.value().samples[1] * 32768.0F == doctest::Approx(2000 + (0.70710678 * 8000)));

    Bytes opus_head{'O',  'p',  'u',  's',  'H', 'e', 'a', 'd', 1, 2,
                    0x38, 0x01, 0x80, 0xBB, 0,   0,   0,   0,   0};
    const Bytes with_opus = file_of(
        join({video_track("V_AV1"), audio_track(2, "A_OPUS", 2, element(0x63A2, opus_head))}),
        element(0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 0})),
                                  block(0xA3, 2, 0x80, {}, {0xFC, 0xFF, 0xFE})})));
    read = video::read_matroska(with_opus);
    REQUIRE(read);
    REQUIRE(read.value().audio.size() == 1);
    CHECK(read.value().audio[0].codec == video::AudioTrack::Codec::Opus);
    CHECK(read.value().audio[0].pre_skip == 312);
    CHECK(read.value().audio[0].sample_rate == 48000);
    decoded = video::decode_audio(read.value(), 0);
    REQUIRE_MESSAGE(decoded, (decoded ? std::string() : decoded.error().message));
    CHECK(decoded.value().sample_rate == 48000);
    CHECK(decoded.value().samples.size() == std::size_t{(960 - 312) * 2});
    opus_head[0] = 'X';
    read = video::read_matroska(file_of(
        join({video_track("V_AV1"), audio_track(2, "A_OPUS", 2, element(0x63A2, opus_head))}),
        cluster_of_silence()));
    CHECK(video::decode_audio(read.value(), 0).error().message ==
          "the video's Opus track's CodecPrivate isn't an OpusHead of version 0");
    read = video::read_matroska(
        file_of(join({video_track("V_AV1"), audio_track(2, "A_VORBIS", 2)}), cluster_of_silence()));
    CHECK(video::decode_audio(read.value(), 0).error().message ==
          "the video's audio is A_VORBIS, which can't be played; videos play Opus (A_OPUS) and "
          "PCM (A_PCM/INT/LIT or A_PCM/FLOAT/IEEE) audio");

    const Bytes cluster = element(
        0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 0}))}));
    CHECK(error_of({'D', 'K', 'I', 'F'}) ==
          "not a WebM or Matroska file: it doesn't start with an EBML header");
    CHECK(error_of(join({header("ogg"), element(0x18538067, {})})) ==
          "the EBML file is \"ogg\", not WebM or Matroska");
    CHECK(error_of(file_of(video_track("V_VP9"), cluster)) ==
          "the file's video is V_VP9, not AV1 (V_AV1)");
    CHECK(error_of(file_of(video_track("V_AV1", element(0x6D80, {})), cluster)) ==
          "the file's video track is compressed or encrypted");
    CHECK(error_of(file_of(audio_track(1, "A_PCM/INT/LIT", 1), {})) ==
          "the file has no video track");
    Bytes cut = file_of(video_track("V_AV1"), cluster);
    cut.resize(cut.size() - 10);
    CHECK(error_of(cut).starts_with("the file is cut short at byte "));
}

namespace {

video::PcmAudio tone_in(int channels, int on, int frames, double hz, double amplitude) {
    video::PcmAudio audio;
    audio.channels = channels;
    audio.samples.assign(static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels), 0);
    for (int i = 0; i < frames; ++i) {
        audio.samples[(static_cast<std::size_t>(i) * static_cast<std::size_t>(channels)) +
                      static_cast<std::size_t>(on)] =
            static_cast<std::int16_t>(
                std::lround(amplitude * std::sin(2.0 * 3.14159265358979 * hz * i / 48000.0)));
    }
    return audio;
}

double rms(const std::vector<float>& samples, int channels, int channel, std::size_t first,
           std::size_t count) {
    double sum = 0.0;
    for (std::size_t i = first; i < first + count; ++i) {
        const double value =
            samples[(i * static_cast<std::size_t>(channels)) + static_cast<std::size_t>(channel)];
        sum += value * value;
    }
    return std::sqrt(sum / static_cast<double>(count));
}

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes,
                    std::uint64_t hash = 14695981039346656037ULL) {
    for (const std::uint8_t byte : bytes) {
        hash = (hash ^ byte) * 1099511628211ULL;
    }
    return hash;
}

}

TEST_CASE("video: Opus sound in WebM files, encoded and decoded with libopus") {
    video::PcmAudio audio = tone_in(2, 0, 24000, 1000.0, 8000.0);
    const video::PcmAudio right = tone_in(2, 1, 24000, 500.0, 4000.0);
    for (std::size_t i = 1; i < audio.samples.size(); i += 2) {
        audio.samples[i] = right.samples[i];
    }
    auto opus = video::encode_opus(audio);
    REQUIRE_MESSAGE(opus, (opus ? std::string() : opus.error().message));
    CHECK(opus.value().channels == 2);
    CHECK(opus.value().pre_skip == 312);
    CHECK(opus.value().head.size() == 19);
    CHECK(opus.value().packets.size() == (24000 + 312 + 959) / 960);
    CHECK(opus.value().end_padding == (26 * 960) - 24000 - 312);
    std::uint64_t hash = 14695981039346656037ULL;
    for (const auto& packet : opus.value().packets) {
        hash = fnv1a(packet, hash);
    }
    auto again = video::encode_opus(audio);
    REQUIRE(again);
    CHECK(again.value().packets == opus.value().packets);
    CHECK(hash == 117929826942146053ULL);

    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const auto bytes = video::encode_matroska(frames, 4, 1, nullptr, &opus.value());
    REQUIRE(bytes);
    const std::string_view webm("webm");
    CHECK(std::search(bytes.value().begin(), bytes.value().end(), webm.begin(), webm.end()) !=
          bytes.value().end());
    auto read = video::read_matroska(bytes.value());
    REQUIRE_MESSAGE(read, (read ? std::string() : read.error().message));
    REQUIRE(read.value().audio.size() == 1);
    const video::AudioTrack& track = read.value().audio[0];
    CHECK(track.codec == video::AudioTrack::Codec::Opus);
    CHECK(track.pre_skip == 312);
    CHECK(track.packets.size() == opus.value().packets.size());
    auto decoded = video::decode_audio(read.value(), 0);
    REQUIRE_MESSAGE(decoded, (decoded ? std::string() : decoded.error().message));
    CHECK(decoded.value().sample_rate == 48000);
    CHECK(decoded.value().channels == 2);
    const std::vector<float>& sound = decoded.value().samples;
    REQUIRE(sound.size() == audio.samples.size());
    CHECK(track.packets.back().discard_padding ==
          std::int64_t{(26 * 960) - 24000 - 312} * 1000000000 / 48000);
    std::uint64_t decoded_hash = 14695981039346656037ULL;
    for (const float sample : sound) {
        const auto bits = slash::bit_cast<std::uint32_t>(sample);
        const std::array<std::uint8_t, 4> word{static_cast<std::uint8_t>(bits & 0xFFU),
                                               static_cast<std::uint8_t>((bits >> 8U) & 0xFFU),
                                               static_cast<std::uint8_t>((bits >> 16U) & 0xFFU),
                                               static_cast<std::uint8_t>(bits >> 24U)};
        decoded_hash = fnv1a(word, decoded_hash);
    }
    CHECK(decoded_hash == 13699003354829908551ULL);
    CHECK(rms(sound, 2, 0, 2400, 19200) ==
          doctest::Approx(8000.0 / 32768.0 / std::sqrt(2.0)).epsilon(0.05));
    CHECK(rms(sound, 2, 1, 2400, 19200) ==
          doctest::Approx(4000.0 / 32768.0 / std::sqrt(2.0)).epsilon(0.05));
    const auto match = [&](int shift) {
        double sum = 0.0;
        for (std::size_t i = 2400; i < 21600; ++i) {
            sum += sound[(i + static_cast<std::size_t>(shift)) * 2] * audio.samples[i * 2];
        }
        return sum;
    };
    for (const int shift : {1, 2, 3, 6, 12}) {
        CAPTURE(shift);
        CHECK(match(0) > match(shift));
    }

    video::OpusAudio louder = opus.value();
    louder.head[16] = 0x00;
    louder.head[17] = 0x06;
    decoded = video::decode_audio(
        video::read_matroska(video::encode_matroska(frames, 4, 1, nullptr, &louder).value())
            .value(),
        0);
    CHECK(rms(decoded.value().samples, 2, 0, 2400, 19200) ==
          doctest::Approx(2.0 * 8000.0 / 32768.0 / std::sqrt(2.0)).epsilon(0.05));

    const auto surround = [&](int on) {
        auto encoded = video::encode_opus(tone_in(6, on, 9600, 1000.0, 8000.0), 256000);
        REQUIRE(encoded);
        CHECK(encoded.value().head.size() == 19 + 2 + 6);
        auto file = video::read_matroska(
            video::encode_matroska(frames, 4, 1, nullptr, &encoded.value()).value());
        REQUIRE(file);
        auto out = video::decode_audio(file.value(), 0);
        REQUIRE(out);
        CHECK(out.value().channels == 2);
        return std::array<double, 2>{rms(out.value().samples, 2, 0, 1200, 7200),
                                     rms(out.value().samples, 2, 1, 1200, 7200)};
    };
    const double tone = 8000.0 / 32768.0 / std::sqrt(2.0);
    const std::array<double, 2> center = surround(2);
    CHECK(center[0] == doctest::Approx(0.70710678 * tone).epsilon(0.08));
    CHECK(center[1] == doctest::Approx(0.70710678 * tone).epsilon(0.08));
    const std::array<double, 2> front_right = surround(1);
    CHECK(front_right[0] < 0.1 * tone);
    CHECK(front_right[1] == doctest::Approx(tone).epsilon(0.08));
    const std::array<double, 2> lfe = surround(3);
    CHECK(lfe[0] < 0.05 * tone);
    CHECK(lfe[1] < 0.05 * tone);

    const video::PcmAudio pcm = stereo_tone(14400, 8000);
    const auto both = video::encode_matroska(frames, 4, 1, &pcm, &opus.value());
    REQUIRE(both);
    read = video::read_matroska(both.value());
    REQUIRE(read);
    REQUIRE(read.value().audio.size() == 2);
    CHECK(read.value().audio[0].codec == video::AudioTrack::Codec::Pcm);
    CHECK(read.value().audio[1].codec == video::AudioTrack::Codec::Opus);
    CHECK(video::decode_audio(read.value(), 1).value().samples.size() == sound.size());

    video::PcmAudio slow = audio;
    slow.sample_rate = 44100;
    CHECK(video::encode_opus(slow).error().message == "Opus encodes 48000 Hz audio, not 44100 Hz");
    video::PcmAudio nine = tone_in(9, 0, 960, 1000.0, 1000.0);
    CHECK(video::encode_opus(nine).error().message == "Opus encodes 1 to 8 channels here, not 9");
}

namespace {

json::Value parse_json(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

struct SoundEngine {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit SoundEngine(const std::string& root) {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::register_run_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
    }

    [[nodiscard]] json::Value ok(std::string_view name, std::string_view params = "{}") const {
        command::Reply reply = session->call(name, parse_json(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    [[nodiscard]] audio::PlayerInfo sound() const {
        for (audio::PlayerInfo& info : audio::players(session->world())) {
            if (info.id == "tv") {
                return info;
            }
        }
        return {};
    }

    [[nodiscard]] double position() const {
        return ok("entity.get", R"({"id": "tv"})")
            .find("components")
            ->find("Video")
            ->find("stream_position")
            ->as_double();
    }

    [[nodiscard]] float peak_db() const {
        auto captured = audio::capture(session->world(), "Master", 0.02, 1);
        REQUIRE(captured);
        return captured.value().peak_db;
    }
};

bool close_to(double sound, double picture) {
    return std::abs(sound - picture) < 1024.0 / 44100.0;
}

}

TEST_CASE("video: a Video's sound plays on its bus with its picture") {
    const std::string root = "video_sound_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Video",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 255, 0}),
                                            flat({0, 0, 255})};
    video::PcmAudio audio = stereo_tone(13230, 16384);
    audio.sample_rate = 44100;
    for (std::size_t i = 1; i < audio.samples.size(); i += 2) {
        audio.samples[i] = audio.samples[i - 1];
    }
    const auto clip = video::encode_matroska(frames, 10, 1, &audio);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.mkv",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());
    SoundEngine engine(root);
    (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
        "Video": {"stream": "clip.mkv", "autoplay": true}}})");

    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    audio::PlayerInfo sound = engine.sound();
    CHECK(sound.kind == "Video");
    CHECK(sound.stream == "clip.mkv");
    CHECK(sound.voices == 1);
    CHECK(sound.length == doctest::Approx(0.3));
    CHECK(close_to(sound.position, engine.position() + 0.05));
    (void)engine.ok("step", R"({"ticks": 2, "tick_seconds": 0.05})");
    CHECK(close_to(engine.sound().position, engine.position() + 0.05));
    CHECK(engine.peak_db() == doctest::Approx(-6.02).epsilon(0.01));

    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"volume_db": -20}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    CHECK(engine.peak_db() == doctest::Approx(-26.02).epsilon(0.01));
    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"paused": true}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    const double held = engine.sound().position;
    (void)engine.ok("step", R"({"ticks": 2, "tick_seconds": 0.05})");
    sound = engine.sound();
    CHECK(sound.paused);
    CHECK(sound.position == held);
    CHECK(engine.peak_db() < -100.0F);

    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"paused": false, "stream_position": 0.05}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    CHECK(close_to(engine.sound().position, engine.position() + 0.05));

    (void)engine.ok("step", R"({"ticks": 6, "tick_seconds": 0.05})");
    CHECK(engine.sound().voices == 0);

    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"audio_track": 1, "playing": true, "stream_position": 0}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    CHECK(engine.sound().error == "audio_track 1 isn't one of the 1 audio tracks of the video");
    std::filesystem::remove_all(root);
}

TEST_CASE("video: a new mix rate leaves another player's voice alone when a Video restarts") {
    const std::string root = "video_sound_mix_rate_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Video",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({255, 0, 0}));
    video::PcmAudio audio = stereo_tone(44100, 16384);
    audio.sample_rate = 44100;
    const auto clip = video::encode_matroska(frames, 10, 1, &audio);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.mkv",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());
    const std::vector<audio::Frame> hum(48000 * 3, audio::Frame{0.5F, 0.5F});
    REQUIRE(platform::write_file(root + "/hum.wav", audio::encode_wav(hum, 48000)).ok());
    SoundEngine engine(root);
    (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
        "Video": {"stream": "clip.mkv", "autoplay": true}}})");
    (void)engine.ok("step", R"({"ticks": 4, "tick_seconds": 0.05})");
    REQUIRE(engine.sound().voices == 1);

    audio::Settings settings = audio::settings(engine.session->world());
    settings.mix_rate = 48000;
    audio::set_settings(engine.session->world(), settings);
    (void)engine.ok("entity.create", R"({"id": "hum", "components": {"SoundPlayer":
        {"stream": "hum.wav", "autoplay": true}}})");
    (void)engine.ok("step", R"({"ticks": 3, "tick_seconds": 0.05})");

    CHECK(engine.sound().voices == 1);
    CHECK(audio::server(engine.session->world())->playback_count() == 2);
    std::filesystem::remove_all(root);
}

TEST_CASE("video: Matroska EBML lace sizes that wrap when added are refused") {
    constexpr std::uint64_t kAverage = 0x0101010101010101ULL;
    constexpr std::uint64_t kFirst = (std::uint64_t{1} << 56) - 2;
    constexpr std::int64_t kBias = (std::int64_t{1} << 55) - 1;
    std::vector<std::uint64_t> sizes{kFirst};
    for (int i = 1; i < 254; ++i) {
        sizes.push_back(kAverage);
    }
    sizes.push_back((2 * kAverage) + 1 - kFirst);

    Bytes lacing{255};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const std::uint64_t value =
            i == 0 ? sizes[0]
                   : static_cast<std::uint64_t>(static_cast<std::int64_t>(sizes[i]) -
                                                static_cast<std::int64_t>(sizes[i - 1]) + kBias);
        lacing.push_back(0x01);
        for (int shift = 48; shift >= 0; shift -= 8) {
            lacing.push_back(
                static_cast<std::uint8_t>((value >> static_cast<unsigned>(shift)) & 0xFFU));
        }
    }
    const Bytes laced = file_of(
        video_track("V_AV1"),
        element(0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x06, lacing, {1, 2, 3, 4})})));
    CHECK(error_of(laced).find("has lace sizes past its end") != std::string::npos);
}

TEST_CASE("video: RT mode slaves video position to live audio clock and honors explicit seeks") {
    const std::string root = "video_sound_rt_slave_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoRTSync",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({255, 0, 0}));
    video::PcmAudio audio = stereo_tone(44100, 16384);
    audio.sample_rate = 44100;
    const auto clip = video::encode_matroska(frames, 10, 1, &audio);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.mkv",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());
    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        const auto pump_rt = [&](std::size_t frames_to_mix) {
            std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep) * 8);
            std::size_t remaining = frames_to_mix;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (remaining > 0) {
                srv->pump_streams();
                const int want =
                    static_cast<int>(std::min<std::size_t>(remaining, audio::Server::kMixStep));
                const auto res = srv->mix_realtime_chunk(token, chunk, want);
                REQUIRE(res.frames > 0);
                remaining -= res.frames;
                if (remaining > 0) {
                    REQUIRE(std::chrono::steady_clock::now() < deadline);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            srv->pump_events();
        };

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "clip.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        REQUIRE(engine.sound().voices == 1);

        const std::size_t advance_frames = static_cast<std::size_t>(srv->mix_rate()) * 35 / 100;
        pump_rt(advance_frames);
        const double audio_pos_before = engine.sound().position;
        CHECK(audio_pos_before > 0.30);
        CHECK(audio_pos_before < 0.40);

        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        const double video_pos_slaved = engine.position();
        const double audio_pos_after = engine.sound().position;
        CHECK(video_pos_slaved == doctest::Approx(audio_pos_before).epsilon(0.01));
        CHECK(audio_pos_after == doctest::Approx(audio_pos_before).epsilon(0.01));

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream_position": 0.1}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.1).epsilon(0.001));
        pump_rt(512);
        CHECK(engine.sound().position == doctest::Approx(0.1).epsilon(0.03));
        CHECK(engine.position() == doctest::Approx(0.1).epsilon(0.001));

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream_position": 0.99}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.99).epsilon(0.001));
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().position == doctest::Approx(0.99).epsilon(0.005));

        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: completed soundtrack does not restart across pump orderings") {
    const std::string root = "video_sound_complete_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoComplete",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({255, 0, 0}));
    video::PcmAudio audio_short = stereo_tone(44100 / 2, 16384);
    audio_short.sample_rate = 44100;
    const auto clip_short = video::encode_matroska(frames, 10, 1, &audio_short);
    REQUIRE(clip_short);
    REQUIRE(platform::write_file(root + "/short.mkv",
                                 std::string(clip_short.value().begin(), clip_short.value().end()))
                .ok());

    video::PcmAudio audio_equal = stereo_tone(44100, 16384);
    audio_equal.sample_rate = 44100;
    const auto clip_equal = video::encode_matroska(frames, 10, 1, &audio_equal);
    REQUIRE(clip_equal);
    REQUIRE(platform::write_file(root + "/equal.mkv",
                                 std::string(clip_equal.value().begin(), clip_equal.value().end()))
                .ok());

    video::PcmAudio audio_long = stereo_tone(44100 * 3 / 2, 16384);
    audio_long.sample_rate = 44100;
    const auto clip_long = video::encode_matroska(frames, 10, 1, &audio_long);
    REQUIRE(clip_long);
    REQUIRE(platform::write_file(root + "/long.mkv",
                                 std::string(clip_long.value().begin(), clip_long.value().end()))
                .ok());

    for (const bool pump_before_tick : {true, false}) {
        CAPTURE(pump_before_tick);
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);
#ifdef SLASH_AUDIO_TEST_HOOKS
        audio::detail::set_stream_pool_running_for_testing(*srv, false);
        struct ResumePoolGuard {
            audio::Server* s = nullptr;
            ~ResumePoolGuard() {
                if (s != nullptr) {
                    audio::detail::set_stream_pool_running_for_testing(*s, true);
                }
            }
        } const resume_pool{srv};
#endif

        const auto mix_frames = [&](std::size_t count) {
            std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep) * 8);
            std::size_t rem = count;
            while (rem > 0) {
                srv->pump_streams();
                const int want =
                    static_cast<int>(std::min<std::size_t>(rem, audio::Server::kMixStep));
                const auto res = srv->mix_realtime_chunk(token, chunk, want);
                REQUIRE(res.frames > 0);
                rem -= res.frames;
            }
        };

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "short.mkv", "autoplay": true, "loop": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        REQUIRE(engine.sound().voices == 1);

        mix_frames(44100);
        if (pump_before_tick) {
            srv->pump_events();
            CHECK(srv->playback_count() == 0);
        }
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        if (!pump_before_tick) {
            srv->pump_events();
        }
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream_position": 0.0}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 1);

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream": "equal.mkv", "stream_position": 0.0, "loop": false}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().length == doctest::Approx(1.0).epsilon(0.01));
        mix_frames(44100 + 4096);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream": "long.mkv", "stream_position": 0.0, "playing": true, "loop": false}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().length == doctest::Approx(1.5).epsilon(0.01));
        mix_frames(std::size_t{44100} * 2);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream": "short.mkv", "stream_position": 0.0, "playing": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().length == doctest::Approx(0.5).epsilon(0.01));

        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: completed soundtrack survives SFX eviction, pause at EOS, and busy snapshot") {
    const std::string root = "video_sound_i2_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoI2",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({255, 0, 0}));
    video::PcmAudio audio_short = stereo_tone(44100 / 2, 16384);
    audio_short.sample_rate = 44100;
    const auto clip_short = video::encode_matroska(frames, 10, 1, &audio_short);
    REQUIRE(clip_short);
    REQUIRE(platform::write_file(root + "/short.mkv",
                                 std::string(clip_short.value().begin(), clip_short.value().end()))
                .ok());
    video::PcmAudio audio_one = stereo_tone(44100, 16384);
    audio_one.sample_rate = 44100;
    const auto clip_one = video::encode_matroska(frames, 10, 1, &audio_one);
    REQUIRE(clip_one);
    REQUIRE(platform::write_file(root + "/one.mkv",
                                 std::string(clip_one.value().begin(), clip_one.value().end()))
                .ok());

    const auto make_short_sfx = []() {
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = 44100;
        s->channels = 2;
        s->frames = 256;
        s->samples.assign(256ULL * 2ULL, 0.05F);
        return audio::sound_stream(s);
    };
    const auto mix_blocks = [](audio::Server& srv, std::uint64_t token, int blocks) {
        std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (int i = 0; i < blocks; ++i) {
            srv.pump_streams();
            const auto res = srv.mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
            REQUIRE(res.frames > 0);
            if (i + 1 < blocks) {
                REQUIRE(std::chrono::steady_clock::now() < deadline);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    };

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "short.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        REQUIRE(engine.sound().voices == 1);

        mix_blocks(*srv, token, 60);
        srv->pump_events();
        REQUIRE(srv->playback_count() == 0);

        const auto sfx = make_short_sfx();
        audio::Volumes vol{};
        vol[0] = {0.1F, 0.1F};
        for (int i = 0; i < 512; ++i) {
            REQUIRE(srv->start(sfx->instantiate(44100, 0), "Master", vol, 0.0, 1.0F, false) != 0);
        }
        mix_blocks(*srv, token, 6);
        srv->pump_events();
        REQUIRE(srv->playback_count() == 0);

        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);
        mix_blocks(*srv, token, 2);
        srv->pump_events();
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "short.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        REQUIRE(engine.sound().voices == 1);

        mix_blocks(*srv, token, 30);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        mix_blocks(*srv, token, 13);
        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"paused": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        mix_blocks(*srv, token, 3);
        srv->pump_events();
        REQUIRE(srv->playback_count() == 0);

        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"paused": false}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(srv->playback_count() == 0);

        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "one.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        REQUIRE(engine.sound().voices == 1);

        mix_blocks(*srv, token, 10);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        const double held_pos = engine.position();
        REQUIRE(held_pos > 0.05);

        audio::Server::PlaybackId active_id = 0;
        for (audio::Server::PlaybackId candidate = 1; candidate < 16; ++candidate) {
            if (srv->voice_snapshot(candidate).state == audio::Server::VoiceState::Active) {
                active_id = candidate;
                break;
            }
        }
        REQUIRE(active_id != 0U);

        const std::uint64_t even_seq =
            audio::detail::server_voice_status_seq_for_testing(*srv, active_id);
        REQUIRE(even_seq != 0U);
        REQUIRE((even_seq & 1U) == 0U);
        audio::detail::set_server_voice_status_seq_for_testing(*srv, active_id, even_seq | 1U);
        REQUIRE(srv->voice_snapshot(active_id).state == audio::Server::VoiceState::Busy);

        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(held_pos).epsilon(1e-6));
        CHECK(srv->playback_count() == 1);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(held_pos).epsilon(1e-6));
        CHECK(srv->playback_count() == 1);

        audio::detail::set_server_voice_status_seq_for_testing(*srv, active_id, even_seq);
        CHECK(srv->voice_snapshot(active_id).state == audio::Server::VoiceState::Active);
        CHECK(srv->playback_count() == 1);

        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }

    std::filesystem::remove_all(root);
}

TEST_CASE("video: source swap and track change preserve seek position at voice capacity") {
    const std::string root = "video_sound_i5_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoI5",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({0, 0, 255}));
    video::PcmAudio audio_pcm = stereo_tone(48000, 16384);
    audio_pcm.sample_rate = 48000;
    const auto opus = video::encode_opus(audio_pcm);
    REQUIRE(opus);
    const auto clip_a = video::encode_matroska(frames, 10, 1, &audio_pcm, &opus.value());
    REQUIRE(clip_a);
    REQUIRE(platform::write_file(root + "/a.mkv",
                                 std::string(clip_a.value().begin(), clip_a.value().end()))
                .ok());
    const auto clip_b = video::encode_matroska(frames, 10, 1, &audio_pcm);
    REQUIRE(clip_b);
    REQUIRE(platform::write_file(root + "/b.mkv",
                                 std::string(clip_b.value().begin(), clip_b.value().end()))
                .ok());

    const auto make_silence = []() {
        auto s = std::make_shared<audio::Sound>();
        s->format = audio::Sound::Format::Wav;
        s->mix_rate = 48000;
        s->channels = 2;
        s->frames = std::int64_t{48000} * 5;
        s->samples.assign(static_cast<std::size_t>(s->frames * 2), 0.0F);
        return audio::sound_stream(s);
    };
    const auto mix_blocks = [](audio::Server& srv, std::uint64_t token, int blocks) {
        std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (int i = 0; i < blocks; ++i) {
            srv.pump_streams();
            const auto res = srv.mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
            REQUIRE(res.frames > 0);
            if (i + 1 < blocks) {
                REQUIRE(std::chrono::steady_clock::now() < deadline);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    };

    const auto run_case = [&](std::string_view update_json) {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "a.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        mix_blocks(*srv, token, 20);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");

        const auto silent = make_silence();
        const audio::Volumes zero{};
        std::vector<audio::Server::PlaybackId> fillers;
        for (std::size_t i = 0; i < audio::Server::kMaxVoices; ++i) {
            const auto id =
                srv->start(silent->instantiate(48000, 0), "Master", zero, 0.0, 1.0F, true);
            if (id == 0U) {
                break;
            }
            fillers.push_back(id);
        }
        REQUIRE(fillers.size() == audio::Server::kMaxVoices - 1);

        (void)engine.ok("component.set", update_json);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.100).epsilon(1e-4));
        CHECK(engine.sound().voices == 0);

        mix_blocks(*srv, token, 6);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.100).epsilon(1e-4));
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().position == doctest::Approx(0.100).epsilon(1e-4));

        for (const auto id : fillers) {
            srv->stop(id);
        }
        mix_blocks(*srv, token, 4);
        srv->pump_events();
        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    };

    run_case(
        R"({"id": "tv", "components": {"Video": {"stream": "b.mkv", "stream_position": 0.1}}})");
    run_case(
        R"({"id": "tv", "components": {"Video": {"audio_track": 1, "stream_position": 0.1}}})");

    const auto run_two_tick_case = [&](std::string_view swap_json, double expected_pos) {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "a.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        mix_blocks(*srv, token, 20);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");

        const auto silent = make_silence();
        const audio::Volumes zero{};
        std::vector<audio::Server::PlaybackId> fillers;
        for (std::size_t i = 0; i < audio::Server::kMaxVoices; ++i) {
            const auto id =
                srv->start(silent->instantiate(48000, 0), "Master", zero, 0.0, 1.0F, true);
            if (id == 0U) {
                break;
            }
            fillers.push_back(id);
        }
        REQUIRE(fillers.size() == audio::Server::kMaxVoices - 1);

        (void)engine.ok("component.set",
                        R"({"id": "tv", "components": {"Video": {"stream_position": 0.1}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.100).epsilon(1e-4));

        (void)engine.ok("component.set", swap_json);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(expected_pos).epsilon(1e-4));
        CHECK(engine.sound().voices == 0);

        srv->stop(fillers.back());
        fillers.pop_back();
        mix_blocks(*srv, token, 6);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(expected_pos).epsilon(1e-4));
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().position == doctest::Approx(expected_pos).epsilon(1e-4));

        for (const auto id : fillers) {
            srv->stop(id);
        }
        mix_blocks(*srv, token, 4);
        srv->pump_events();
        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    };

    run_two_tick_case(R"({"id": "tv", "components": {"Video": {"stream": "b.mkv"}}})", 0.100);
    run_two_tick_case(R"({"id": "tv", "components": {"Video": {"audio_track": 1}}})", 0.100);
    run_two_tick_case(
        R"({"id": "tv", "components": {"Video": {"stream": "b.mkv", "stream_position": 0.1}}})",
        0.100);
    run_two_tick_case(
        R"({"id": "tv", "components": {"Video": {"audio_track": 1, "stream_position": 0.1}}})",
        0.100);
    run_two_tick_case(
        R"({"id": "tv", "components": {"Video": {"stream": "b.mkv", "stream_position": 0.3}}})",
        0.300);
    run_two_tick_case(
        R"({"id": "tv", "components": {"Video": {"audio_track": 1, "stream_position": 0.3}}})",
        0.300);

    std::filesystem::remove_all(root);
}

TEST_CASE("video: live audio syncs without video workers and preserves seek at voice limit") {
    const std::string root = "video_sound_mixed_limit_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoMixed",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames(10, flat({0, 255, 0}));
    video::PcmAudio audio = stereo_tone(44100, 16384);
    audio.sample_rate = 44100;
    const auto clip = video::encode_matroska(frames, 10, 1, &audio);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.mkv",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), false);

        const auto pump_rt = [&](std::size_t frames_to_mix) {
            std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep) * 8);
            std::size_t remaining = frames_to_mix;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (remaining > 0) {
                srv->pump_streams();
                const int want =
                    static_cast<int>(std::min<std::size_t>(remaining, audio::Server::kMixStep));
                const auto res = srv->mix_realtime_chunk(token, chunk, want);
                REQUIRE(res.frames > 0);
                remaining -= res.frames;
                if (remaining > 0) {
                    REQUIRE(std::chrono::steady_clock::now() < deadline);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            srv->pump_events();
        };

        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "clip.mkv", "autoplay": true, "loop": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        pump_rt(static_cast<std::size_t>(srv->mix_rate()) * 36 / 100);
        const double audio_pos = engine.sound().position;
        (void)engine.ok("step", R"({"tick_seconds": 0.25})");
        CHECK(engine.position() == doctest::Approx(audio_pos).epsilon(0.01));

        std::vector<audio::Server::PlaybackId> fillers;
        const audio::Volumes zero{};
        auto silence = std::make_shared<audio::Sound>();
        silence->format = audio::Sound::Format::Wav;
        silence->mix_rate = 44100;
        silence->channels = 2;
        silence->frames = std::int64_t{44100} * 5;
        silence->samples.assign(static_cast<std::size_t>(silence->frames * 2), 0.0F);
        auto silent_stream = audio::sound_stream(silence);
        for (std::size_t i = 0; i < audio::Server::kMaxVoices; ++i) {
            const auto id =
                srv->start(silent_stream->instantiate(44100, 0), "Master", zero, 0.0, 1.0F, true);
            if (id == 0U) {
                break;
            }
            fillers.push_back(id);
        }
        REQUIRE_FALSE(fillers.empty());

        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream_position": 0.1}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.1).epsilon(0.005));

        srv->stop(fillers.back());
        fillers.pop_back();
        pump_rt(4096);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.1).epsilon(0.02));
        CHECK(engine.sound().position == doctest::Approx(0.1).epsilon(0.02));

        pump_rt(4096);
        (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
            {"stream_position": 0.99}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.99).epsilon(0.005));
        CHECK(engine.sound().voices == 1);

        pump_rt(4096);
        while (true) {
            const auto refill_id =
                srv->start(silent_stream->instantiate(44100, 0), "Master", zero, 0.0, 1.0F, true);
            if (refill_id == 0U) {
                break;
            }
            fillers.push_back(refill_id);
        }
        pump_rt(1024);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.0).epsilon(0.01));
        CHECK(engine.sound().voices == 0);

        srv->stop(fillers.back());
        fillers.pop_back();
        pump_rt(4096);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.position() == doctest::Approx(0.0).epsilon(0.01));
        CHECK(engine.sound().voices == 1);
        CHECK(engine.sound().position == doctest::Approx(0.0).epsilon(0.01));

        for (const auto id : fillers) {
            srv->stop(id);
        }
        pump_rt(4096);
        REQUIRE(srv->unbind_consumer(token));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: Server voice_snapshot preserves completion across pump_events") {
    audio::Server srv(44100);
    const std::uint64_t token = srv.bind_consumer();
    REQUIRE(token != 0U);
    auto sound = std::make_shared<audio::Sound>();
    sound->format = audio::Sound::Format::Wav;
    sound->mix_rate = 44100;
    sound->channels = 2;
    sound->frames = 4410;
    sound->samples.assign(static_cast<std::size_t>(sound->frames * 2), 0.1F);
    auto stream = audio::sound_stream(sound);
    audio::Volumes vol{};
    vol[0] = {1.0F, 1.0F};
    const auto id = srv.start(stream->instantiate(44100, 0), "Master", vol, 0.0, 1.0F, false);
    REQUIRE(id != 0U);
    std::vector<audio::Frame> chunk(audio::Server::kMixStep);
    for (int i = 0; i < 20; ++i) {
        static_cast<void>(srv.mix_realtime_chunk(token, chunk, audio::Server::kMixStep));
    }
    const auto before_pump = srv.voice_snapshot(id);
    CHECK(before_pump.completed);
    CHECK(before_pump.position > 0.0);
    srv.pump_events();
    CHECK(srv.voice_state(id) == audio::Server::VoiceState::Inactive);
    const auto after_pump = srv.voice_snapshot(id);
    CHECK(after_pump.state == audio::Server::VoiceState::Finished);
    CHECK(after_pump.completed);
    CHECK(after_pump.position > 0.0);
    srv.clear_completed(id);
    CHECK_FALSE(srv.voice_snapshot(id).completed);
    REQUIRE(srv.unbind_consumer(token));
}

namespace {

Bytes build_cues_webm(const Bytes& tracks,
                      const std::vector<std::pair<std::uint64_t, Bytes>>& clusters) {
    Bytes clusters_blob;
    std::vector<std::uint64_t> offsets;
    const Bytes info = element(0x1549A966, number(0x2AD7B1, 1000000));
    const Bytes tracks_elem = element(0x1654AE6B, tracks);
    const std::uint64_t pre_clusters = info.size() + tracks_elem.size();
    Bytes cues_body;
    for (const auto& [ts, cluster] : clusters) {
        offsets.push_back(pre_clusters + clusters_blob.size());
        clusters_blob.insert(clusters_blob.end(), cluster.begin(), cluster.end());
    }
    const std::uint64_t seek_head_size =
        element(0x114D9B74, element(0x4DBB, join({number(0x53AB, 0x1C53BB6B), number(0x53AC, 0)})))
            .size();
    const std::uint64_t cues_offset = seek_head_size + pre_clusters + clusters_blob.size();
    const Bytes seek_head =
        element(0x114D9B74,
                element(0x4DBB, join({number(0x53AB, 0x1C53BB6B), number(0x53AC, cues_offset)})));
    for (std::size_t i = 0; i < clusters.size(); ++i) {
        const std::uint64_t abs_in_seg = seek_head.size() + offsets[i];
        cues_body = join(
            {cues_body,
             element(0xBB,
                     join({number(0xB3, clusters[i].first),
                           element(0xB7, join({number(0xF7, 1), number(0xF1, abs_in_seg)}))}))});
    }
    const Bytes cues = element(0x1C53BB6B, cues_body);
    return join({header("webm"),
                 element(0x18538067, join({seek_head, info, tracks_elem, clusters_blob, cues}))});
}

Bytes pcm_samples_generic(const std::vector<double>& values, int bits, bool is_float) {
    Bytes out;
    const int bytes = bits / 8;
    for (const double v : values) {
        std::uint64_t raw = 0;
        if (is_float) {
            if (bits == 32) {
                raw = slash::bit_cast<std::uint32_t>(static_cast<float>(v));
            } else {
                raw = slash::bit_cast<std::uint64_t>(v);
            }
        } else if (bits == 8) {
            raw = static_cast<std::uint64_t>(
                std::clamp(static_cast<int>(std::lround((v * 128.0) + 128.0)), 0, 255));
        } else {
            const auto scale = static_cast<double>(std::int64_t{1} << (bits - 1));
            const auto s = static_cast<std::int64_t>(std::llround(v * scale));
            raw = static_cast<std::uint64_t>(s);
        }
        for (int i = 0; i < bytes; ++i) {
            out.push_back(
                static_cast<std::uint8_t>((raw >> (8U * static_cast<unsigned>(i))) & 0xFFU));
        }
    }
    return out;
}

Bytes audio_track_custom(std::uint64_t track, std::string_view codec, int rate, int channels,
                         int bits, const Bytes& extra = {}) {
    return element(0xAE,
                   join({number(0xD7, track), number(0x83, 2), text(0x86, codec), extra,
                         element(0xE1, join({real(0xB5, static_cast<double>(rate)),
                                             number(0x9F, static_cast<std::uint64_t>(channels)),
                                             number(0x6264, static_cast<std::uint64_t>(bits))}))}));
}

std::vector<float> read_all_audio(video::AudioStream& stream) {
    std::vector<float> out;
    std::vector<float> chunk(512 * static_cast<std::size_t>(std::max(1, stream.channels())));
    while (!stream.eof()) {
        auto got = stream.read(chunk);
        REQUIRE_MESSAGE(got, (got ? std::string() : got.error().message));
        if (got.value() == 0) {
            break;
        }
        out.insert(out.end(), chunk.begin(),
                   chunk.begin() + static_cast<std::ptrdiff_t>(
                                       got.value() * static_cast<std::size_t>(stream.channels())));
    }
    return out;
}

double max_abs_diff(std::span<const float> a, std::span<const float> b) {
    const std::size_t n = std::min(a.size(), b.size());
    double best = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        best = std::max(best, std::abs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
    }
    return best;
}

}

TEST_CASE("video: DemuxStream matches read_matroska with Cues, lacing, and unknown-size clusters") {
    const Bytes tracks = join({video_track("V_AV1"), audio_track(2, "A_PCM/INT/LIT", 1)});
    const Bytes laced_clusters =
        join({unknown_size(0x1F43B675,
                           join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                                 block(0xA3, 2, 0x82, {0x02, 4, 2}, samples({1, 2, 3, 4, 5, 6}))})),
              element(0x1F43B675,
                      join({number(0xE7, 100),
                            element(0xA0, join({block(0xA1, 2, 0x00, {}, samples({7, 8})),
                                                number(0x75A2, 123456)})),
                            block(0xA3, 1, 0x80, {}, key_frame({0, 255, 0})),
                            block(0xA3, 2, 0x86, {0x02, 0x84, 0xBD}, samples({9, 10, 11, 12})),
                            block(0xA3, 2, 0x84, {0x01}, samples({13, 14}))}))});
    const Bytes laced_file = file_of(tracks, laced_clusters);
    const auto mem = video::read_matroska(laced_file);
    REQUIRE(mem);

    auto mem_stream =
        platform::ReadStream::open_memory(std::string(laced_file.begin(), laced_file.end()));
    REQUIRE(mem_stream);
    auto demux = video::DemuxStream::open(
        std::make_unique<platform::ReadStream>(std::move(mem_stream).value()),
        video::VideoFile::Container::Matroska);
    REQUIRE(demux);

    video::DemuxPacket pkt;
    std::size_t vf = 0;
    std::size_t af = 0;
    while (true) {
        auto has = demux.value()->read_next_packet(pkt);
        REQUIRE(has);
        if (!has.value()) {
            break;
        }
        if (pkt.kind == video::DemuxPacket::Kind::Video) {
            REQUIRE(vf < mem.value().frames.size());
            CHECK(pkt.pts == mem.value().frames[vf].pts);
            CHECK(pkt.key == mem.value().frames[vf].key);
            REQUIRE(pkt.data.size() == mem.value().frames[vf].size);
            CHECK(std::equal(pkt.data.begin(), pkt.data.end(),
                             mem.value().data.begin() +
                                 static_cast<std::ptrdiff_t>(mem.value().frames[vf].offset)));
            ++vf;
        } else {
            REQUIRE(af < mem.value().audio[0].packets.size());
            const auto& ref = mem.value().audio[0].packets[af];
            CHECK(pkt.discard_padding == ref.discard_padding);
            REQUIRE(pkt.data.size() == ref.size);
            CHECK(std::equal(pkt.data.begin(), pkt.data.end(),
                             mem.value().data.begin() + static_cast<std::ptrdiff_t>(ref.offset)));
            ++af;
        }
    }
    CHECK(vf == mem.value().frames.size());
    CHECK(af == mem.value().audio[0].packets.size());

    const Bytes c0 =
        element(0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                                  block(0xA3, 2, 0x80, {}, samples({100, 200}))}));
    const Bytes c1 = element(
        0x1F43B675, join({number(0xE7, 100), block(0xA3, 1, 0x80, {}, key_frame({0, 255, 0})),
                          block(0xA3, 2, 0x80, {}, samples({300, 400}))}));
    const Bytes c2 = element(
        0x1F43B675, join({number(0xE7, 200), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 255})),
                          block(0xA3, 2, 0x80, {}, samples({500, 600}))}));
    const Bytes cued = build_cues_webm(tracks, {{0, c0}, {100, c1}, {200, c2}});
    auto cued_stream = platform::ReadStream::open_memory(std::string(cued.begin(), cued.end()));
    REQUIRE(cued_stream);
    auto cued_demux = video::DemuxStream::open(
        std::make_unique<platform::ReadStream>(std::move(cued_stream).value()),
        video::VideoFile::Container::Matroska);
    REQUIRE(cued_demux);
    CHECK(cued_demux.value()->header().cues.size() == 3);
    REQUIRE(cued_demux.value()->seek_time(0.2));
    auto got = cued_demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.pts == 200);
    REQUIRE(cued_demux.value()->seek_time(0.1));
    got = cued_demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.pts == 100);
}

TEST_CASE("video: AudioStream matches decode_audio for Opus, surround, gain, and PCM formats") {
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 255, 0})};

    const auto check_opus_variant = [&](int channels, int on_ch, std::int16_t gain_q8,
                                        int total_frames) {
        CAPTURE(channels);
        CAPTURE(on_ch);
        CAPTURE(gain_q8);
        const video::PcmAudio tone = tone_in(channels, on_ch, total_frames, 440.0, 6000.0);
        auto opus = video::encode_opus(tone, channels > 2 ? 256000 : 96000);
        REQUIRE(opus);
        if (gain_q8 != 0) {
            const auto g = static_cast<std::uint16_t>(gain_q8);
            opus.value().head[16] = static_cast<std::uint8_t>(g & 0xFFU);
            opus.value().head[17] = static_cast<std::uint8_t>(g >> 8U);
        }
        const auto bytes = video::encode_matroska(frames, 4, 1, nullptr, &opus.value());
        REQUIRE(bytes);
        auto mem = video::read_matroska(bytes.value());
        REQUIRE(mem);
        auto ref = video::decode_audio(mem.value(), 0);
        REQUIRE(ref);

        auto streamed = std::make_shared<video::VideoFile>(
            video::probe_stream(std::make_unique<platform::ReadStream>(
                                    platform::ReadStream::open_memory(
                                        std::string(bytes.value().begin(), bytes.value().end()))
                                        .value()),
                                "test.webm")
                .value());
        streamed->open_stream = [bytes_str =
                                     std::string(bytes.value().begin(), bytes.value().end())] {
            auto s = platform::ReadStream::open_memory(bytes_str);
            return Result<std::unique_ptr<platform::ReadStream>>(
                std::make_unique<platform::ReadStream>(std::move(s).value()));
        };
        CHECK(streamed->is_streamed());
        auto stream = video::AudioStream::open(streamed, 0);
        REQUIRE(stream);
        CHECK(stream.value()->sample_rate() == ref.value().sample_rate);
        CHECK(stream.value()->channels() == ref.value().channels);
        const std::vector<float> got = read_all_audio(*stream.value());
        REQUIRE(got.size() == ref.value().samples.size());
        CHECK(got == ref.value().samples);

        if (total_frames >= 24000) {
            const int out_ch = ref.value().channels;
            for (const double seek_sec : {0.0, 0.25, 0.413, 0.123, 0.0}) {
                CAPTURE(seek_sec);
                REQUIRE(stream.value()->seek(seek_sec));
                const auto start_frame = static_cast<std::size_t>(
                    seek_sec * static_cast<double>(ref.value().sample_rate));
                const std::size_t check_frames = 2048;
                std::vector<float> slice(check_frames * static_cast<std::size_t>(out_ch));
                auto read_n = stream.value()->read(slice);
                REQUIRE(read_n);
                REQUIRE(read_n.value() == check_frames);
                const std::span<const float> expected_slice(
                    ref.value().samples.data() + (start_frame * static_cast<std::size_t>(out_ch)),
                    check_frames * static_cast<std::size_t>(out_ch));
                const double gain_scale =
                    std::pow(10.0, (static_cast<double>(gain_q8) / 256.0) / 20.0);
                const double tol = seek_sec == 0.0 ? 0.0 : (0.02 * std::max(1.0, gain_scale));
                CHECK(max_abs_diff(slice, expected_slice) <= tol);
            }
        }
    };

    check_opus_variant(1, 0, 0, 24000);
    check_opus_variant(2, 0, 0, 24000);
    check_opus_variant(2, 1, 0x0600, 24000);
    check_opus_variant(6, 2, 0, 24000);

    const std::vector<double> vals{-0.5, -0.25, 0.0, 0.25, 0.5, 0.75, -0.75, 0.125};
    struct PcmSpec {
        std::string_view codec;
        int bits;
        bool is_float;
    };
    for (const PcmSpec& spec :
         {PcmSpec{"A_PCM/INT/LIT", 8, false}, PcmSpec{"A_PCM/INT/LIT", 16, false},
          PcmSpec{"A_PCM/INT/LIT", 24, false}, PcmSpec{"A_PCM/INT/LIT", 32, false},
          PcmSpec{"A_PCM/FLOAT/IEEE", 32, true}, PcmSpec{"A_PCM/FLOAT/IEEE", 64, true}}) {
        CAPTURE(spec.codec);
        CAPTURE(spec.bits);
        const Bytes raw = pcm_samples_generic(vals, spec.bits, spec.is_float);
        const Bytes mkv = file_of(
            join({video_track("V_AV1"), audio_track_custom(2, spec.codec, 48000, 2, spec.bits)}),
            element(0x1F43B675,
                    join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 0})),
                          block(0xA3, 2, 0x80, {}, raw)})));
        auto mem = video::read_matroska(mkv);
        REQUIRE(mem);
        auto ref = video::decode_audio(mem.value(), 0);
        REQUIRE(ref);
        auto stream = video::AudioStream::open(std::make_shared<video::VideoFile>(mem.value()), 0);
        REQUIRE(stream);
        const std::vector<float> got = read_all_audio(*stream.value());
        CHECK(got == ref.value().samples);
    }
}

TEST_CASE("video: streaming disk-backed WebM with Opus bounds video and audio memory") {
    const std::string root = "video_sound_bounded_mem_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "BoundedMem",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());

    constexpr int kSeconds = 12;
    constexpr int kRate = 48000;
    const std::size_t full_pcm_bytes =
        static_cast<std::size_t>(kSeconds) * kRate * 2 * sizeof(float);
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const video::PcmAudio tone = tone_in(2, 0, kSeconds * kRate, 440.0, 8000.0);
    auto opus = video::encode_opus(tone, 64000);
    REQUIRE(opus);
    const auto webm = video::encode_matroska(frames, 1, 6, nullptr, &opus.value());
    REQUIRE(webm);
    REQUIRE(platform::write_file(root + "/long.webm",
                                 std::string(webm.value().begin(), webm.value().end()))
                .ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    asset::Assets assets(asset::folder_source(root));
    world::World world(components);
    audio::install(world, assets);
    video::install(world, assets);
    const auto created = world.create("tv");
    REQUIRE(created);
    auto& video_comp = world.ecs().emplace<world::Video>(created.value());
    video_comp.stream = "long.webm";
    video_comp.autoplay = true;
    world.step(0.05);
    const video::Playing playing = video::playing(world, "tv");
    REQUIRE(playing.file != nullptr);
    CHECK(playing.file->is_streamed());
    CHECK(playing.file->data.empty());
    REQUIRE(playing.file->audio.size() == 1);
    CHECK(playing.file->audio[0].packets.empty());
    int voices = 0;
    for (const audio::PlayerInfo& info : audio::players(world)) {
        if (info.id == "tv") {
            voices = info.voices;
        }
    }
    CHECK(voices == 1);

    std::uint64_t video_bytes = 0;
    std::uint64_t video_sound_bytes = 0;
    bool saw_video_sound = false;
    for (const auto& part : world.memory()) {
        if (part.name == "video") {
            video_bytes = part.bytes;
        }
        if (part.name == "audio") {
            for (const auto& item : part.items) {
                if (item.name == "video sound") {
                    video_sound_bytes = item.bytes;
                    saw_video_sound = true;
                }
            }
        }
    }
    CHECK(saw_video_sound);
    CHECK(video_sound_bytes > 0);
    CHECK(video_sound_bytes * 2 < full_pcm_bytes);
    CHECK(video_bytes < 256ULL * 1024ULL);
    std::filesystem::remove_all(root);
}

TEST_CASE("video: Opus and PCM seek_frame uses exact cumulative sample ordinals (I6)") {
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const video::PcmAudio mono_pcm = tone_in(1, 0, 24000, 440.0, 10000.0);
    auto opus = video::encode_opus(mono_pcm, 64000);
    REQUIRE(opus);
    REQUIRE(opus.value().packets.size() >= 4);

    Bytes opus_head = opus.value().head;
    Bytes tracks = join({video_track("V_AV1"),
                         audio_track_custom(2, "A_OPUS", 48000, 1, 0, element(0x63A2, opus_head))});
    const auto make_xiph_lace = [](const std::vector<std::uint8_t>& a,
                                   const std::vector<std::uint8_t>& b) {
        Bytes lace;
        lace.push_back(0x01);
        std::size_t n = a.size();
        while (n >= 255) {
            lace.push_back(0xFF);
            n -= 255;
        }
        lace.push_back(static_cast<std::uint8_t>(n));
        Bytes payload = lace;
        payload.insert(payload.end(), a.begin(), a.end());
        payload.insert(payload.end(), b.begin(), b.end());
        return payload;
    };

    const std::int64_t shift_ms = 7;
    std::vector<Bytes> clusters;
    clusters.push_back(
        element(0x1F43B675,
                join({number(0xE7, shift_ms), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0}))})));
    std::size_t pi = 0;
    const std::size_t total_pkts = opus.value().packets.size();
    while (pi < total_pkts) {
        const std::uint64_t ts =
            static_cast<std::uint64_t>(shift_ms) + static_cast<std::uint64_t>(pi * 20);
        if (pi + 2 < total_pkts) {
            const Bytes laced =
                make_xiph_lace(opus.value().packets[pi], opus.value().packets[pi + 1]);
            Bytes body;
            body.push_back(0x82);
            body.push_back(0x00);
            body.push_back(0x00);
            body.push_back(0x02);
            body.insert(body.end(), laced.begin(), laced.end());
            clusters.push_back(element(0x1F43B675, join({number(0xE7, ts), element(0xA3, body)})));
            pi += 2;
        } else if (pi + 1 == total_pkts && opus.value().end_padding > 0) {
            const std::int64_t discard_ns =
                (static_cast<std::int64_t>(opus.value().end_padding) * 1000000000LL) / 48000LL;
            clusters.push_back(element(
                0x1F43B675,
                join({number(0xE7, ts),
                      element(0xA0,
                              join({block(0xA1, 2, 0x00, {}, opus.value().packets[pi]),
                                    number(0x75A2, static_cast<std::uint64_t>(discard_ns))}))})));
            ++pi;
        } else {
            clusters.push_back(element(
                0x1F43B675,
                join({number(0xE7, ts), block(0xA3, 2, 0x00, {}, opus.value().packets[pi])})));
            ++pi;
        }
    }
    const Bytes opus_mkv = file_of(tracks, join({clusters.front()}));
    Bytes all_clusters;
    for (const Bytes& c : clusters) {
        all_clusters.insert(all_clusters.end(), c.begin(), c.end());
    }
    static_cast<void>(opus_mkv);
    const Bytes full_opus_mkv = file_of(tracks, all_clusters);
    const auto opus_mem = video::read_matroska(full_opus_mkv);
    REQUIRE(opus_mem);
    const auto opus_ref = video::decode_audio(opus_mem.value(), 0);
    REQUIRE(opus_ref);
    REQUIRE(opus_ref.value().samples.size() == 24000);

    auto opus_shared = std::make_shared<const video::VideoFile>(opus_mem.value());
    auto opus_stream = video::AudioStream::open(opus_shared, 0);
    REQUIRE(opus_stream);
    for (const auto& [seek_f, expected_rem] : std::vector<std::pair<std::uint64_t, std::size_t>>{
             {0, 24000}, {1920, 22080}, {12000, 12000}, {23952, 48}, {24000, 0}}) {
        CAPTURE(seek_f);
        REQUIRE(opus_stream.value()->seek_frame(seek_f));
        const std::vector<float> got = read_all_audio(*opus_stream.value());
        CHECK(got.size() == expected_rem);
        if (expected_rem > 0) {
            const std::span<const float> ref_slice(opus_ref.value().samples.data() + seek_f,
                                                   expected_rem);
            CHECK(max_abs_diff(got, ref_slice) < 0.05);
        }
    }

    std::vector<double> ramp;
    ramp.reserve(80);
    for (int i = 0; i < 80; ++i) {
        ramp.push_back(static_cast<double>(i) / 100.0);
    }
    for (const auto& [bits, is_float, codec_id] :
         std::vector<std::tuple<int, bool, std::string_view>>{{8, false, "A_PCM/INT/LIT"},
                                                              {16, false, "A_PCM/INT/LIT"},
                                                              {24, false, "A_PCM/INT/LIT"},
                                                              {32, false, "A_PCM/INT/LIT"},
                                                              {32, true, "A_PCM/FLOAT/IEEE"},
                                                              {64, true, "A_PCM/FLOAT/IEEE"}}) {
        CAPTURE(bits);
        CAPTURE(is_float);
        const Bytes p0 = pcm_samples_generic(std::vector<double>(ramp.begin(), ramp.begin() + 33),
                                             bits, is_float);
        const Bytes p1 =
            pcm_samples_generic(std::vector<double>(ramp.begin() + 33, ramp.end()), bits, is_float);
        const Bytes ptracks =
            join({video_track("V_AV1"), audio_track_custom(2, codec_id, 8000, 1, bits)});
        const Bytes pclusters =
            join({element(0x1F43B675,
                          join({number(0xE7, 10), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                                block(0xA3, 2, 0x00, {}, p0)})),
                  element(0x1F43B675, join({number(0xE7, 14), block(0xA3, 2, 0x00, {}, p1)}))});
        const Bytes pfile = file_of(ptracks, pclusters);
        const auto pmem = video::read_matroska(pfile);
        REQUIRE(pmem);
        const auto pref = video::decode_audio(pmem.value(), 0);
        REQUIRE(pref);
        REQUIRE(pref.value().samples.size() == 80);
        auto pstream =
            video::AudioStream::open(std::make_shared<const video::VideoFile>(pmem.value()), 0);
        REQUIRE(pstream);
        REQUIRE(pstream.value()->seek_frame(40));
        const std::vector<float> got = read_all_audio(*pstream.value());
        REQUIRE(got.size() == 40);
        CHECK(got[0] == doctest::Approx(pref.value().samples[40]).epsilon(1e-6));
        REQUIRE(pstream.value()->seek_frame(80));
        CHECK(read_all_audio(*pstream.value()).empty());
    }

    {
        const video::PcmAudio short_pcm = tone_in(1, 0, 1200, 440.0, 10000.0);
        auto short_opus = video::encode_opus(short_pcm, 64000);
        REQUIRE(short_opus);
        REQUIRE(short_opus.value().packets.size() == 2);
        REQUIRE(short_opus.value().end_padding > 0);
        const std::int64_t discard_ns =
            (static_cast<std::int64_t>(short_opus.value().end_padding) * 1000000000LL) / 48000LL;
        const Bytes laced =
            make_xiph_lace(short_opus.value().packets[0], short_opus.value().packets[1]);
        Bytes block_body;
        block_body.push_back(0x82);
        block_body.push_back(0x00);
        block_body.push_back(0x00);
        block_body.push_back(0x02);
        block_body.insert(block_body.end(), laced.begin(), laced.end());
        const Bytes short_tracks = join(
            {video_track("V_AV1"), audio_track_custom(2, "A_OPUS", 48000, 1, 0,
                                                      element(0x63A2, short_opus.value().head))});
        const Bytes short_cluster = element(
            0x1F43B675,
            join({number(0xE7, shift_ms), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                  element(0xA0, join({element(0xA1, block_body),
                                      number(0x75A2, static_cast<std::uint64_t>(discard_ns))}))}));
        const Bytes short_mkv = file_of(short_tracks, short_cluster);
        const auto short_mem = video::read_matroska(short_mkv);
        REQUIRE(short_mem);
        const auto short_ref = video::decode_audio(short_mem.value(), 0);
        REQUIRE(short_ref);
        REQUIRE(short_ref.value().samples.size() == 1200);
        auto short_stream = video::AudioStream::open(
            std::make_shared<const video::VideoFile>(short_mem.value()), 0);
        REQUIRE(short_stream);
        for (const auto& [seek_f, expected_rem] :
             std::vector<std::pair<std::uint64_t, std::size_t>>{{0, 1200}, {1199, 1}, {1200, 0}}) {
            CAPTURE(seek_f);
            REQUIRE(short_stream.value()->seek_frame(seek_f));
            const std::vector<float> got = read_all_audio(*short_stream.value());
            CHECK(got.size() == expected_rem);
        }
    }
}

TEST_CASE("video: audio duration stays exact above 8 MiB and without Duration (I7)") {
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 255, 0})};
    const Bytes void_pad = element(0xEC, Bytes(8ULL * 1024ULL * 1024ULL + 64ULL, 0x00));

    for (const double expected_len : {0.5, 1.0, 1.5}) {
        CAPTURE(expected_len);
        const auto nsamples = static_cast<int>(std::llround(expected_len * 48000.0));
        const video::PcmAudio tone = tone_in(1, 0, nsamples, 440.0, 8000.0);
        auto opus = video::encode_opus(tone, 64000);
        REQUIRE(opus);
        const auto base_res = video::encode_matroska(frames, 2, 1, nullptr, &opus.value());
        REQUIRE(base_res);
        const Bytes& base = base_res.value();

        const std::string root = "video_sound_8mib_project";
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        Bytes padded = base;
        padded.insert(padded.end(), void_pad.begin(), void_pad.end());
        REQUIRE(platform::write_file(root + "/big.mkv", std::string(padded.begin(), padded.end()))
                    .ok());

        asset::Assets assets(asset::folder_source(root));
        video::add_asset_types(assets);
        auto h = assets.load<video::VideoFile>("big.mkv");
        REQUIRE(h);
        auto as = video::AudioStream::open(h.value().share(), 0);
        REQUIRE(as);
        CHECK(as.value()->length() == doctest::Approx(expected_len).epsilon(0.01));
        auto as2 = video::AudioStream::open(h.value().share(), 0);
        REQUIRE(as2);
        CHECK(as2.value()->length() == doctest::Approx(expected_len).epsilon(0.01));
        std::filesystem::remove_all(root);
    }
}

TEST_CASE(
    "video: rolling audio decode errors surface distinctly and do not retry every tick (I8)") {
    const std::string root = "video_sound_err_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "ErrTest",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());

    const video::PcmAudio tone = tone_in(1, 0, 4800, 440.0, 8000.0);
    auto opus = video::encode_opus(tone, 64000);
    REQUIRE(opus);
    REQUIRE(opus.value().packets.size() >= 3);
    const Bytes tracks =
        join({video_track("V_AV1"),
              audio_track_custom(2, "A_OPUS", 48000, 1, 0, element(0x63A2, opus.value().head))});
    const Bytes bad_header{0x03};
    const Bytes bad_payload{0x0B, 0x82};
    const Bytes bad_hdr_mkv = file_of(
        tracks,
        element(0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                                  block(0xA3, 2, 0x00, {}, bad_header)})));
    const auto bad_hdr_mem = video::read_matroska(bad_hdr_mkv);
    REQUIRE(bad_hdr_mem);
    REQUIRE_FALSE(video::decode_audio(bad_hdr_mem.value(), 0));
    REQUIRE(platform::write_file(root + "/bad_hdr.mkv",
                                 std::string(bad_hdr_mkv.begin(), bad_hdr_mkv.end()))
                .ok());

    const Bytes prebuf_fail_mkv = file_of(
        tracks,
        element(0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                                  block(0xA3, 2, 0x00, {}, bad_payload)})));
    const auto bad_mem = video::read_matroska(prebuf_fail_mkv);
    REQUIRE(bad_mem);
    REQUIRE_FALSE(video::decode_audio(bad_mem.value(), 0));
    REQUIRE(platform::write_file(root + "/bad_first.mkv",
                                 std::string(prebuf_fail_mkv.begin(), prebuf_fail_mkv.end()))
                .ok());

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        video::set_real_time(engine.session->world(), false);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "bad_hdr.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK_FALSE(engine.sound().error.empty());
        CHECK(engine.sound().voices == 0);
    }

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        video::set_real_time(engine.session->world(), false);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "bad_first.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        const audio::PlayerInfo info = engine.sound();
        CHECK_FALSE(info.error.empty());
        CHECK(info.voices == 0);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(engine.sound().error == info.error);
    }

    const Bytes mid_fail_mkv = file_of(
        tracks,
        join({element(0x1F43B675,
                      join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0})),
                            block(0xA3, 2, 0x00, {}, opus.value().packets[0])})),
              element(0x1F43B675,
                      join({number(0xE7, 20), block(0xA3, 2, 0x00, {}, bad_payload)}))}));
    REQUIRE(platform::write_file(root + "/bad_mid.mkv",
                                 std::string(mid_fail_mkv.begin(), mid_fail_mkv.end()))
                .ok());

    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "bad_mid.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        {
            std::vector<audio::Frame> blk(static_cast<std::size_t>(audio::Server::kMixStep));
            for (int i = 0; i < 10; ++i) {
                srv->pump_streams();
                static_cast<void>(srv->mix_realtime_chunk(token, blk, audio::Server::kMixStep));
            }
        }
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        const audio::PlayerInfo info = engine.sound();
        CHECK_FALSE(info.error.empty());
        CHECK(info.voices == 0);
        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }

    const video::PcmAudio tone_1s = tone_in(1, 0, 48000, 440.0, 12000.0);
    auto opus_1s = video::encode_opus(tone_1s, 64000);
    REQUIRE(opus_1s);
    REQUIRE(opus_1s.value().packets.size() > 36);
    Bytes late_clusters = element(
        0x1F43B675, join({number(0xE7, 0), block(0xA3, 1, 0x80, {}, key_frame({255, 0, 0}))}));
    for (std::size_t pi = 0; pi < opus_1s.value().packets.size(); ++pi) {
        const Bytes& payload = (pi == 36) ? bad_payload : opus_1s.value().packets[pi];
        late_clusters =
            join({late_clusters,
                  element(0x1F43B675, join({number(0xE7, static_cast<std::uint64_t>(pi * 20)),
                                            block(0xA3, 2, 0x00, {}, payload)}))});
    }
    late_clusters = join(
        {late_clusters,
         element(0x1F43B675,
                 join({number(0xE7, 1000), block(0xA3, 1, 0x80, {}, key_frame({0, 0, 255}))}))});
    const Bytes late_tracks =
        join({video_track("V_AV1"),
              audio_track_custom(2, "A_OPUS", 48000, 1, 0, element(0x63A2, opus_1s.value().head))});
    const Bytes late_fail_mkv = file_of(late_tracks, late_clusters);
    REQUIRE(platform::write_file(root + "/bad_pkt36.mkv",
                                 std::string(late_fail_mkv.begin(), late_fail_mkv.end()))
                .ok());
    {
        SoundEngine engine(root);
        audio::Server* srv = audio::server(engine.session->world());
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        video::set_real_time(engine.session->world(), true);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
            "Video": {"stream": "bad_pkt36.mkv", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        std::vector<audio::Frame> blk(static_cast<std::size_t>(audio::Server::kMixStep));
        bool saw_audible = false;
        bool saw_failed = false;
        bool saw_completed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!saw_failed && std::chrono::steady_clock::now() < deadline) {
            srv->pump_streams();
            const auto res = srv->mix_realtime_chunk(token, blk, audio::Server::kMixStep);
            for (std::size_t f = 0; f < res.frames; ++f) {
                if (std::abs(blk[f].left) > 1e-3F || std::abs(blk[f].right) > 1e-3F) {
                    saw_audible = true;
                }
            }
            const auto snap = srv->voice_snapshot(1);
            if (snap.completed) {
                saw_completed = true;
            }
            if (snap.failed) {
                saw_failed = true;
            }
            if (!saw_failed) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        CHECK(saw_audible);
        CHECK(saw_failed);
        CHECK_FALSE(saw_completed);
        srv->pump_events();
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        const audio::PlayerInfo err_info = engine.sound();
        CHECK_FALSE(err_info.error.empty());
        CHECK(err_info.error.find("36") != std::string::npos);
        CHECK(err_info.voices == 0);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(engine.sound().error == err_info.error);
        (void)engine.ok("step", R"({"tick_seconds": 0.02})");
        CHECK(engine.sound().voices == 0);
        CHECK(engine.sound().error == err_info.error);
        video::set_real_time(engine.session->world(), false);
        REQUIRE(srv->unbind_consumer(token));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: memory accounting separates video sound from other stream buffers (I9)") {
    const std::string root = "video_sound_mixed_mem_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "MixedMem",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const video::PcmAudio tone = tone_in(2, 0, 48000, 440.0, 8000.0);
    auto opus = video::encode_opus(tone, 64000);
    REQUIRE(opus);
    const auto webm = video::encode_matroska(frames, 2, 1, nullptr, &opus.value());
    REQUIRE(webm);
    REQUIRE(platform::write_file(root + "/v.webm",
                                 std::string(webm.value().begin(), webm.value().end()))
                .ok());

    SoundEngine engine(root);
    audio::Server* srv = audio::server(engine.session->world());
    REQUIRE(srv != nullptr);
    const std::uint64_t token = srv->bind_consumer();
    REQUIRE(token != 0U);
    video::set_real_time(engine.session->world(), true);
    (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
        "Video": {"stream": "v.webm", "autoplay": true}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.02})");
    bool saw_video_sound = false;
    bool saw_stream_buffers = false;
    for (const auto& part : engine.session->world().memory()) {
        if (part.name == "audio") {
            for (const auto& item : part.items) {
                if (item.name == "video sound") {
                    saw_video_sound = true;
                }
                if (item.name == "stream buffers") {
                    saw_stream_buffers = true;
                }
            }
        }
    }
    CHECK(saw_video_sound);
    CHECK_FALSE(saw_stream_buffers);
    (void)engine.ok("component.set",
                    R"({"id": "tv", "components": {"Video": {"stream_position": 0.3}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.02})");
    bool saw_video_sound_retiring = false;
    bool saw_stream_buffers_retiring = false;
    std::uint64_t video_bytes_retiring = 0;
    for (const auto& part : engine.session->world().memory()) {
        if (part.name == "audio") {
            for (const auto& item : part.items) {
                if (item.name == "video sound") {
                    saw_video_sound_retiring = true;
                    video_bytes_retiring = item.bytes;
                }
                if (item.name == "stream buffers") {
                    saw_stream_buffers_retiring = true;
                }
            }
        }
    }
    const auto stream_snap = srv->streaming_memory_snapshot();
    CHECK(saw_video_sound_retiring);
    CHECK_FALSE(saw_stream_buffers_retiring);
    CHECK(stream_snap.other_bytes == 0);
    CHECK(video_bytes_retiring >= stream_snap.video_bytes);
    {
        std::vector<audio::Frame> blk(static_cast<std::size_t>(audio::Server::kMixStep));
        for (int i = 0; i < 4; ++i) {
            static_cast<void>(srv->mix_realtime_chunk(token, blk, audio::Server::kMixStep));
        }
    }
    srv->pump_events();
    video::set_real_time(engine.session->world(), false);
    REQUIRE(srv->unbind_consumer(token));
    std::filesystem::remove_all(root);
}

TEST_CASE("video: forced starvation holds position, resumes samples, and completes once (M1)") {
    const std::string root = "video_sound_starvation_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Starve",
        "main_scene": "main.scene.json", "version": "1.0.0"})")
                .ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const video::PcmAudio tone = tone_in(2, 0, 48000, 440.0, 12000.0);
    auto opus = video::encode_opus(tone, 64000);
    REQUIRE(opus);
    const auto webm = video::encode_matroska(frames, 2, 1, nullptr, &opus.value());
    REQUIRE(webm);
    REQUIRE(platform::write_file(root + "/s.webm",
                                 std::string(webm.value().begin(), webm.value().end()))
                .ok());

    SoundEngine engine(root);
    audio::Server* srv = audio::server(engine.session->world());
    REQUIRE(srv != nullptr);
    const std::uint64_t token = srv->bind_consumer();
    REQUIRE(token != 0U);
    video::set_real_time(engine.session->world(), true);
    (void)engine.ok("entity.create", R"({"id": "tv", "components": {"Widget": {},
        "Video": {"stream": "s.webm", "autoplay": true}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.02})");
    REQUIRE(engine.sound().voices == 1);

#ifdef SLASH_AUDIO_TEST_HOOKS
    audio::detail::set_stream_pool_running_for_testing(*srv, false);
    struct ResumePool {
        audio::Server* s = nullptr;
        ~ResumePool() {
            if (s != nullptr) {
                audio::detail::set_stream_pool_running_for_testing(*s, true);
            }
        }
    } const resume_guard{srv};
#endif
    std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep));
    bool starved = false;
    for (int i = 0; i < 100; ++i) {
        const auto res = srv->mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
        REQUIRE(res.frames > 0);
        bool silent = true;
        for (std::size_t f = 0; f < res.frames; ++f) {
            if (std::abs(chunk[f].left) > 1e-6F || std::abs(chunk[f].right) > 1e-6F) {
                silent = false;
                break;
            }
        }
        if (silent) {
            starved = true;
            break;
        }
    }
    REQUIRE(starved);
    const double held_pos = engine.sound().position;
    bool all_silent = true;
    for (int i = 0; i < 3; ++i) {
        const auto res = srv->mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
        REQUIRE(res.frames > 0);
        for (std::size_t f = 0; f < res.frames; ++f) {
            if (std::abs(chunk[f].left) > 1e-6F || std::abs(chunk[f].right) > 1e-6F) {
                all_silent = false;
            }
        }
    }
    CHECK(all_silent);
    CHECK(engine.sound().voices == 1);
    CHECK(engine.sound().position == doctest::Approx(held_pos).epsilon(1e-6));

    srv->pump_streams();
    bool saw_resumed = false;
    for (int i = 0; i < 16; ++i) {
        srv->pump_streams();
        const auto res = srv->mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
        REQUIRE(res.frames > 0);
        for (std::size_t f = 0; f < res.frames; ++f) {
            if (std::abs(chunk[f].left) > 1e-3F || std::abs(chunk[f].right) > 1e-3F) {
                saw_resumed = true;
            }
        }
    }
    CHECK(saw_resumed);
    CHECK(engine.sound().position > held_pos);

#ifdef SLASH_AUDIO_TEST_HOOKS
    struct CompletionCounter {
        audio::Server::PlaybackId target_id = 0;
        std::size_t target_completions = 0;
        std::size_t total_completions = 0;
    } counter{.target_id = audio::detail::latest_video_voice_id_for_testing(*srv)};
    REQUIRE(counter.target_id != 0U);
    audio::detail::set_server_natural_complete_hook_for_testing(
        [](void* raw, audio::Server::PlaybackId id) {
            auto* c = static_cast<CompletionCounter*>(raw);
            ++c->total_completions;
            if (id == c->target_id) {
                ++c->target_completions;
            }
        },
        &counter);
    struct ResetCompleteHook {
        ~ResetCompleteHook() {
            audio::detail::set_server_natural_complete_hook_for_testing(nullptr, nullptr);
        }
    } const reset_complete_hook;
#endif
    int extra_pumps_after_done = 0;
    for (int i = 0; i < 120; ++i) {
        srv->pump_streams();
        static_cast<void>(srv->mix_realtime_chunk(token, chunk, audio::Server::kMixStep));
        srv->pump_events();
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (counter.target_completions > 0) {
            ++extra_pumps_after_done;
            if (extra_pumps_after_done >= 20) {
                break;
            }
        }
#endif
    }
    (void)engine.ok("step", R"({"tick_seconds": 0.02})");
#ifdef SLASH_AUDIO_TEST_HOOKS
    CHECK(extra_pumps_after_done >= 20);
    CHECK(counter.target_completions == 1);
    CHECK(counter.total_completions == 1);
#endif
    CHECK(engine.sound().voices == 0);
    CHECK(srv->playback_count() == 0);

    video::set_real_time(engine.session->world(), false);
    REQUIRE(srv->unbind_consumer(token));
    std::filesystem::remove_all(root);
}

TEST_CASE("video: live audio clock sync works regardless of audio and video install order (I2)") {
    const std::string root = "video_sound_clock_order_project";
    std::filesystem::remove_all(root);
    struct DirGuard {
        std::string path;
        ~DirGuard() { std::filesystem::remove_all(path); }
    } const dir_guard{root};
    REQUIRE(platform::create_directories(root).ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 0, 255})};
    const video::PcmAudio tone = tone_in(2, 0, 2 * 48000, 440.0, 8000.0);
    auto opus = video::encode_opus(tone, 64000);
    REQUIRE(opus);
    const auto webm = video::encode_matroska(frames, 1, 1, nullptr, &opus.value());
    REQUIRE(webm);
    REQUIRE(platform::write_file(root + "/clock.webm",
                                 std::string(webm.value().begin(), webm.value().end()))
                .ok());

    for (const bool video_first : {true, false}) {
        CAPTURE(video_first);
        world::ComponentRegistry components;
        world::register_builtin_components(components);
        asset::Assets assets(asset::folder_source(root));
        world::World world(components);
        if (video_first) {
            video::install(world, assets);
            audio::install(world, assets);
        } else {
            audio::install(world, assets);
            video::install(world, assets);
        }
        audio::Server* srv = audio::server(world);
        REQUIRE(srv != nullptr);
        const std::uint64_t token = srv->bind_consumer();
        REQUIRE(token != 0U);
        struct UnbindGuard {
            audio::Server* s = nullptr;
            std::uint64_t t = 0;
            world::World* w = nullptr;
            ~UnbindGuard() {
                video::set_real_time(*w, false);
                static_cast<void>(s->unbind_consumer(t));
            }
        } const unbind_guard{srv, token, &world};

        video::set_real_time(world, true);
        const auto created = world.create("tv");
        REQUIRE(created);
        auto& video_comp = world.ecs().emplace<world::Video>(created.value());
        video_comp.stream = "clock.webm";
        video_comp.autoplay = true;
        world.step(0.02);

        std::vector<audio::Frame> chunk(static_cast<std::size_t>(audio::Server::kMixStep));
        for (int i = 0; i < 20; ++i) {
            srv->pump_streams();
            const auto res = srv->mix_realtime_chunk(token, chunk, audio::Server::kMixStep);
            REQUIRE(res.frames == static_cast<std::size_t>(audio::Server::kMixStep));
        }
        srv->pump_events();
        world.step(0.02);

        double audio_pos = -1.0;
        for (const audio::PlayerInfo& info : audio::players(world)) {
            if (info.id == "tv") {
                audio_pos = info.position;
                REQUIRE(info.voices == 1);
            }
        }
        REQUIRE(audio_pos > 0.15);
        const double video_pos = world.ecs().get<world::Video>(created.value()).stream_position;
        CHECK(video_pos == doctest::Approx(audio_pos).epsilon(1e-6));

        world.ecs().get<world::Video>(created.value()).stream_position = 1.250;
        world.step(0.02);
        CHECK(world.ecs().get<world::Video>(created.value()).stream_position ==
              doctest::Approx(1.250).epsilon(1e-6));

        video::set_audio_clock(world, {});
        world.step(0.02);
        CHECK(world.ecs().get<world::Video>(created.value()).stream_position ==
              doctest::Approx(1.270).epsilon(1e-6));
    }
}
