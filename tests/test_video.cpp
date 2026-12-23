#include "devices.hpp"

#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/session.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/video/commands.hpp"
#include "slash/video/lossy_encoder.hpp"
#include "slash/video/video.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

using namespace slash;

namespace {

render::Image image_of(std::uint32_t width, std::uint32_t height, const auto& color) {
    render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto rgb = color(x, y);
            std::uint8_t* pixel = &image.pixels[((static_cast<std::size_t>(y) * width) + x) * 4];
            pixel[0] = rgb[0];
            pixel[1] = rgb[1];
            pixel[2] = rgb[2];
            pixel[3] = 255;
        }
    }
    return image;
}

int largest_difference(const render::Image& a, const render::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    int largest = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        largest = std::max(largest, std::abs(a.pixels[i] - b.pixels[i]));
    }
    return largest;
}

render::Image through_yuv(const render::Image& image) {
    const video::Yuv420 yuv = video::to_yuv420(image);
    video::YuvPicture picture;
    picture.width = yuv.width;
    picture.height = yuv.height;
    picture.planes[0] = yuv.y.data();
    picture.planes[1] = yuv.u.data();
    picture.planes[2] = yuv.v.data();
    picture.strides[0] = yuv.width;
    picture.strides[1] = (yuv.width + 1) / 2;
    render::Image back;
    video::to_rgba(picture, back);
    return back;
}

int mean_difference(const render::Image& a, const render::Image& b) {
    long long sum = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        sum += std::abs(a.pixels[i] - b.pixels[i]);
    }
    return static_cast<int>(sum * 100 / static_cast<long long>(a.pixels.size()));
}

}

TEST_CASE("video: YUV 4:2:0 converts back to the same flat colors") {
    const render::Image flat = image_of(16, 8, [](std::uint32_t x, std::uint32_t) {
        return x < 8 ? std::array<std::uint8_t, 3>{200, 40, 90}
                     : std::array<std::uint8_t, 3>{10, 220, 160};
    });
    const video::Yuv420 yuv = video::to_yuv420(flat);
    video::YuvPicture picture;
    picture.width = yuv.width;
    picture.height = yuv.height;
    picture.planes[0] = yuv.y.data();
    picture.planes[1] = yuv.u.data();
    picture.planes[2] = yuv.v.data();
    picture.strides[0] = yuv.width;
    picture.strides[1] = (yuv.width + 1) / 2;
    render::Image back;
    video::to_rgba(picture, back);
    CHECK(largest_difference(flat, back) <= 2);
}

TEST_CASE("video: the palette encoder's frames decode with dav1d") {
    const render::Image quarters = image_of(128, 64, [](std::uint32_t x, std::uint32_t y) {
        if (y < 32) {
            return x < 64 ? std::array<std::uint8_t, 3>{255, 0, 0}
                          : std::array<std::uint8_t, 3>{0, 255, 0};
        }
        return x < 64 ? std::array<std::uint8_t, 3>{0, 0, 255}
                      : std::array<std::uint8_t, 3>{255, 255, 255};
    });
    const render::Image busy = image_of(128, 64, [](std::uint32_t x, std::uint32_t y) {
        return std::array<std::uint8_t, 3>{
            static_cast<std::uint8_t>(x * 2), static_cast<std::uint8_t>(y * 4),
            static_cast<std::uint8_t>((((x / 3) + y) % 2) != 0 ? 200 : 30)};
    });
    const std::vector<render::Image> frames{quarters, busy};
    const auto bytes = video::encode_ivf(frames, 30);
    REQUIRE(bytes);
    const auto file = video::read_ivf(bytes.value());
    REQUIRE(file);
    CHECK(file.value().width == 128);
    CHECK(file.value().height == 64);
    REQUIRE(file.value().frames.size() == 2);
    CHECK(file.value().frames[0].key);
    CHECK(file.value().frames[1].key);

    video::Decoder decoder;
    render::Image out;
    const auto first = decoder.decode(file.value(), 0, out);
    if (!first) {
        FAIL(first.error().message);
    }
    CHECK(largest_difference(quarters, out) <= 2);
    const auto second = decoder.decode(file.value(), 1, out);
    if (!second) {
        FAIL(second.error().message);
    }
    CHECK(largest_difference(through_yuv(busy), out) <= 16);
    CHECK(mean_difference(through_yuv(busy), out) <= 200);
}

namespace {

std::vector<render::Image> rolling_ball(std::size_t count) {
    std::vector<render::Image> frames;
    for (std::size_t i = 0; i < count; ++i) {
        const int ball_x = 12 + static_cast<int>(i * 3);
        frames.push_back(image_of(96, 64, [i, ball_x](std::uint32_t x, std::uint32_t y) {
            const int dx = static_cast<int>(x) - ball_x;
            const int dy = static_cast<int>(y) - 40;
            if ((dx * dx) + (dy * dy) <= 100) {
                return std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(220 - (dy * 4)),
                                                   static_cast<std::uint8_t>(60),
                                                   static_cast<std::uint8_t>(40 + (dx * 3) + 30)};
            }
            return std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(40 + (i * 2) + x),
                                               static_cast<std::uint8_t>(90 + y + i),
                                               static_cast<std::uint8_t>(200 - y)};
        }));
    }
    return frames;
}

}

TEST_CASE("video: libaom's lossy clips decode with dav1d in order and after seeks") {
    const std::vector<render::Image> frames = rolling_ball(24);
    video::LossyOptions options;
    options.cq_level = 20;
    options.kf_interval = 8;
    const auto bytes = video::encode_lossy(frames, 24, 1, options);
    if (!bytes) {
        FAIL(bytes.error().message);
    }
    const auto file = video::read_ivf(bytes.value());
    REQUIRE(file);
    CHECK(file.value().width == 96);
    CHECK(file.value().height == 64);
    REQUIRE(file.value().frames.size() == 24);
    for (std::size_t i = 0; i < 24; ++i) {
        CAPTURE(i);
        CHECK(file.value().frames[i].key == (i % 8 == 0));
    }
    const auto palette = video::encode_ivf(frames, 24);
    REQUIRE(palette);
    CHECK(bytes.value().size() * 4 < palette.value().size());

    video::Decoder decoder;
    std::vector<render::Image> in_order(24);
    for (std::size_t i = 0; i < 24; ++i) {
        CAPTURE(i);
        const auto decoded = decoder.decode(file.value(), i, in_order[i]);
        if (!decoded) {
            FAIL(decoded.error().message);
        }
        CHECK(mean_difference(through_yuv(frames[i]), in_order[i]) <= 150);
        CHECK(largest_difference(through_yuv(frames[i]), in_order[i]) <= 48);
    }
    for (const std::size_t index : {std::size_t{5}, std::size_t{21}, std::size_t{9},
                                    std::size_t{10}, std::size_t{0}, std::size_t{23}}) {
        CAPTURE(index);
        video::Decoder seeking;
        render::Image out;
        REQUIRE(decoder.decode(file.value(), index, out));
        CHECK(out.pixels == in_order[index].pixels);
        REQUIRE(seeking.decode(file.value(), index, out));
        CHECK(out.pixels == in_order[index].pixels);
    }
}

TEST_CASE("video: libaom's settings and their errors") {
    const std::vector<render::Image> frames = rolling_ball(6);
    video::LossyOptions once;
    once.kf_interval = 0;
    once.cpu_used = 9;
    const auto bytes = video::encode_lossy(frames, 30, 1, once);
    REQUIRE(bytes);
    const auto file = video::read_ivf(bytes.value());
    REQUIRE(file);
    REQUIRE(file.value().frames.size() == 6);
    CHECK(file.value().frames[0].key);
    for (std::size_t i = 1; i < 6; ++i) {
        CHECK_FALSE(file.value().frames[i].key);
    }
    video::LossyOptions fine = once;
    fine.cq_level = 4;
    const auto finer = video::encode_lossy(frames, 30, 1, fine);
    REQUIRE(finer);
    CHECK(finer.value().size() > bytes.value().size());

    video::LossyOptions bad;
    bad.cq_level = 64;
    const auto quantizer = video::encode_lossy(frames, 30, 1, bad);
    REQUIRE_FALSE(quantizer);
    CHECK(quantizer.error().message == "cq_level must be 0 to 63, not 64");
    bad = {};
    bad.cpu_used = -1;
    CHECK(video::encode_lossy(frames, 30, 1, bad).error().message ==
          "cpu_used must be 0 to 9, not -1");
    CHECK(video::encode_lossy({}, 30).error().message == "a video needs at least one frame");
    std::vector<render::Image> mixed = frames;
    mixed.push_back(image_of(
        32, 32, [](std::uint32_t, std::uint32_t) { return std::array<std::uint8_t, 3>{0, 0, 0}; }));
    CHECK(video::encode_lossy(mixed, 30).error().message ==
          "frame 6 is 32x32, not 96x64 as the first is");
    const std::vector<render::Image> odd{image_of(37, 21, [](std::uint32_t x, std::uint32_t y) {
        return std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(x * 6),
                                           static_cast<std::uint8_t>(y * 12), 128};
    })};
    const auto odd_bytes = video::encode_lossy(odd, 30);
    REQUIRE(odd_bytes);
    const auto odd_file = video::read_ivf(odd_bytes.value());
    REQUIRE(odd_file);
    video::Decoder decoder;
    render::Image out;
    REQUIRE(decoder.decode(odd_file.value(), 0, out));
    CHECK(out.width == 37);
    CHECK(out.height == 21);
    CHECK(mean_difference(through_yuv(odd[0]), out) <= 300);
}

namespace {

json::Value parse_json(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

struct VideoEngine {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit VideoEngine(const std::string& root) {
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

    [[nodiscard]] std::array<int, 3> color_at(int x, int y) const {
        const json::Value captured = ok("frame.capture", R"({"points": [[)" + std::to_string(x) +
                                                             ", " + std::to_string(y) + "]]}");
        const json::Array& color = captured.find("colors")->as_array().at(0).as_array();
        return {static_cast<int>(std::lround(color.at(0).as_double() * 255.0)),
                static_cast<int>(std::lround(color.at(1).as_double() * 255.0)),
                static_cast<int>(std::lround(color.at(2).as_double() * 255.0))};
    }
};

bool close_to(std::array<int, 3> a, std::array<int, 3> b) {
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::abs(a.at(i) - b.at(i)) > 3) {
            return false;
        }
    }
    return true;
}

render::Image flat(std::array<std::uint8_t, 3> color) {
    return image_of(32, 16, [color](std::uint32_t, std::uint32_t) { return color; });
}

}

TEST_CASE("video: a Video plays in its control and on sprites, then finishes") {
    const std::string root = "video_player_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Video",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 160, "height": 90},
        "rendering": {"clear_color": [0, 0, 0, 1]}})")
                .ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}), flat({0, 255, 0}),
                                            flat({0, 0, 255})};
    const auto clip = video::encode_ivf(frames, 10);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.ivf",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());
    VideoEngine engine(root);
    (void)engine.ok("entity.create", R"({"id": "tv", "components": {
        "Widget": {"offset_left": 10, "offset_top": 10},
        "Video": {"stream": "clip.ivf", "autoplay": true}}})");
    (void)engine.ok("entity.create", R"({"id": "screen", "components": {
        "Transform2D": {"position": [100, 50]}, "Sprite2D": {"texture": "video:tv"}}})");
    CHECK(close_to(engine.color_at(20, 15), {0, 0, 0}));

    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    CHECK(close_to(engine.color_at(20, 15), {255, 0, 0}));
    CHECK(close_to(engine.color_at(100, 50), {255, 0, 0}));
    CHECK(engine.ok("ui.layout", R"({"ids": ["tv"]})") ==
          parse_json(R"({"controls": [{"id": "tv", "rect": [10, 10, 32, 16]}],
                         "viewport": [160, 90]})"));

    (void)engine.ok("step", R"({"ticks": 2, "tick_seconds": 0.05})");
    CHECK(close_to(engine.color_at(20, 15), {0, 255, 0}));
    (void)engine.ok("step", R"({"ticks": 4, "tick_seconds": 0.05})");
    CHECK(close_to(engine.color_at(20, 15), {0, 0, 255}));
    const auto player = [&engine] {
        return *engine.ok("entity.get", R"({"id": "tv"})").find("components")->find("Video");
    };
    CHECK_FALSE(player().find("playing")->as_bool());
    CHECK(player().find("stream_position")->as_double() == doctest::Approx(0.3));
    CHECK(video::stream_length(engine.session->world(), "tv") == doctest::Approx(0.3));

    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"loop": true, "playing": true, "stream_position": 0.2}}})");
    (void)engine.ok("step", R"({"ticks": 3, "tick_seconds": 0.05})");
    CHECK(close_to(engine.color_at(20, 15), {255, 0, 0}));
    CHECK(player().find("playing")->as_bool());
    (void)engine.ok("component.set", R"({"id": "tv", "components": {"Video":
        {"playing": false, "stream_position": 0.15}}})");
    (void)engine.ok("step", R"({"tick_seconds": 0.05})");
    CHECK(close_to(engine.color_at(20, 15), {0, 255, 0}));
    CHECK(close_to(engine.color_at(100, 50), {0, 255, 0}));

    (void)engine.ok("component.set",
                    R"({"id": "tv", "components": {"Video": {"stream": "missing.ivf"}}})");
    CHECK(engine.ok("ui.layout", R"({"ids": ["tv"]})") == parse_json(R"({
        "controls": [{"id": "tv", "rect": [10, 10, 0, 0]}],
        "problems": [{"id": "tv", "path": "/components/Video/stream",
                      "message": "asset \"missing.ivf\" could not be read: no such file"}],
        "viewport": [160, 90]})"));
}

TEST_CASE("video: video.encode turns captured frames into a cutscene") {
    const std::string root = "video_encode_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Cutscene",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 64, "height": 32},
        "rendering": {"clear_color": [0.1, 0.2, 0.6, 1]}})")
                .ok());
    world::ComponentRegistry components;
    command::Registry commands;
    world::register_builtin_components(components);
    command::register_builtin_commands(commands);
    command::register_run_commands(commands);
    video::register_commands(commands);
    command::SessionOptions options;
    options.project_root = root;
    options.capture_logs = false;
    command::Session session(components, commands, std::move(options));
    const auto ok = [&session](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse_json(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    };
    const auto fails = [&session](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse_json(params));
        REQUIRE_FALSE(reply.ok);
        return reply;
    };

    (void)ok("entity.create", R"({"id": "box", "components": {"Widget": {"offset_left": 0,
        "offset_top": 8, "offset_right": 16, "offset_bottom": 24},
        "ColorFill": {"color": [0.9, 0.2, 0.1, 1]}}})");
    for (int i = 0; i < 6; ++i) {
        const std::string x = std::to_string(i * 8);
        (void)ok("component.set", R"({"id": "box", "components": {"Widget": {"offset_left": )" + x +
                                      R"(, "offset_right": )" + std::to_string((i * 8) + 16) +
                                      "}}}");
        (void)ok("frame.capture", R"({"path": "shots/f0)" + std::to_string(i) + R"(.png"})");
    }
    CHECK(ok("video.encode",
             R"({"frames": ["shots/"], "out": "cut.ivf", "fps": 10, "kf_interval": 3})") ==
          parse_json(R"({"path": "cut.ivf", "frames": 6, "size": [64, 32], "seconds": 0.6,
                         "key_frames": [0, 3]})"));

    const auto bytes = platform::read_file(root + "/cut.ivf");
    REQUIRE(bytes);
    const std::vector<std::uint8_t> ivf(bytes.value().begin(), bytes.value().end());
    const auto file = video::read_ivf(ivf);
    REQUIRE(file);
    video::Decoder decoder;
    render::Image out;
    REQUIRE(decoder.decode(file.value(), 5, out));
    const auto shot = platform::read_file(root + "/shots/f05.png");
    REQUIRE(shot);
    const auto captured = render::decode_image(shot.value());
    REQUIRE(captured);
    CHECK(mean_difference(through_yuv(captured.value()), out) <= 200);

    CHECK(ok("video.encode", R"({"frames": ["shots/f00.png", "shots/f01.png"], "out": "two.ivf",
                                 "kf_interval": 0})")
              .find("key_frames")
              ->as_array()
              .size() == 1);
    CHECK(fails("video.encode", R"({"frames": ["shots/"], "out": "cut.mp4"})").message ==
          "/out: expected an .ivf file");
    CHECK(fails("video.encode", R"({"frames": ["shots/f00.png", "shots/f09.png"],
                                    "out": "x.ivf"})")
              .message == "/frames/1: no file shots/f09.png");
    REQUIRE(platform::create_directories(root + "/empty").ok());
    REQUIRE(platform::create_directories(root + "/small").ok());
    REQUIRE(platform::write_file(root + "/small/a.png", "not a png").ok());
    CHECK(fails("video.encode", R"({"frames": ["empty/"], "out": "x.ivf"})").message ==
          "/frames/0: no .png, .jpg or .bmp files in empty/");
    command::Reply bad = fails("video.encode", R"({"frames": ["small/"], "out": "x.ivf"})");
    CHECK(bad.message.starts_with("/frames/0: small/a.png: "));
    CHECK_FALSE(platform::exists(root + "/x.ivf"));
    std::filesystem::remove_all(root);
}

namespace {

video::VideoFile strip_inline_seq_hdr(const video::VideoFile& source) {
    video::VideoFile stripped = source;
    stripped.data.clear();
    stripped.frames.clear();
    for (const video::VideoFile::Frame& frame : source.frames) {
        std::size_t pos = 0;
        const std::uint8_t* ptr = source.data.data() + frame.offset;
        video::VideoFile::Frame out_frame = frame;
        out_frame.offset = stripped.data.size();
        while (pos < frame.size) {
            const std::uint8_t header = ptr[pos];
            const unsigned obu_type = (header >> 3U) & 0x0FU;
            const bool has_ext = (header & 0x04U) != 0U;
            const bool has_size = (header & 0x02U) != 0U;
            std::size_t cursor = pos + 1 + (has_ext ? 1 : 0);
            if (!has_size || cursor >= frame.size) {
                stripped.data.insert(stripped.data.end(), ptr + pos, ptr + frame.size);
                break;
            }
            std::size_t obu_size = 0;
            unsigned shift = 0;
            bool ok = true;
            while (cursor < frame.size) {
                const std::uint8_t b = ptr[cursor++];
                obu_size |= static_cast<std::size_t>(b & 0x7FU) << shift;
                if ((b & 0x80U) == 0U) {
                    break;
                }
                shift += 7;
                if (shift > 56) {
                    ok = false;
                    break;
                }
            }
            if (!ok || cursor + obu_size > frame.size) {
                stripped.data.insert(stripped.data.end(), ptr + pos, ptr + frame.size);
                break;
            }
            const std::size_t end = cursor + obu_size;
            if (obu_type != 1U) {
                stripped.data.insert(stripped.data.end(), ptr + pos, ptr + end);
            }
            pos = end;
        }
        out_frame.size = stripped.data.size() - out_frame.offset;
        stripped.frames.push_back(out_frame);
    }
    return stripped;
}

void check_mt_decoder_parity(const video::VideoFile& file,
                             const std::vector<render::Image>& reference) {
    const std::size_t n = file.frames.size();
    REQUIRE(reference.size() == n);
    for (const int req_threads : {2, 4, 0}) {
        CAPTURE(req_threads);
        video::Decoder decoder(req_threads);
        const int hw = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
        const int expected_threads = req_threads == 0 ? std::clamp(hw, 1, 4) : req_threads;
        CHECK(decoder.threads() == expected_threads);
        render::Image out;
        for (std::size_t i = 0; i < n; ++i) {
            CAPTURE(i);
            REQUIRE(decoder.decode(file, i, out));
            CHECK(out.pixels == reference[i].pixels);
        }
        CHECK(decoder.context_opens() == 1);
        const std::uint64_t flushes_before_seeks = decoder.flushes();
        for (const std::size_t idx :
             {std::size_t{5}, std::size_t{21}, std::size_t{9}, std::size_t{10}, std::size_t{0},
              std::size_t{23}, std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
            if (idx >= n) {
                continue;
            }
            CAPTURE(idx);
            REQUIRE(decoder.decode(file, idx, out));
            CHECK(out.pixels == reference[idx].pixels);
        }
        CHECK(decoder.context_opens() == 1);
        CHECK(decoder.flushes() > flushes_before_seeks);
    }
}

}

TEST_CASE("video: dav1d SIMD assembly is enabled on supported targets") {
#if defined(SLASH_REQUIRE_DAV1D_ASM)
    CHECK(video::simd_enabled());
#elif (defined(__aarch64__) || defined(__arm64__)) && !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    CHECK(video::simd_enabled());
#elif defined(SLASH_EXPECT_DAV1D_X86_64_ASM)
    CHECK(video::simd_enabled());
#else
    CHECK_FALSE(video::simd_enabled());
#endif
}

TEST_CASE("video: Decoder tracks source identity, rejects empty packets, cancels, and avoids "
          "redundant flushes") {
    const std::vector<render::Image> red_frames(6, flat({255, 0, 0}));
    const std::vector<render::Image> green_frames(6, flat({0, 255, 0}));
    video::LossyOptions options;
    options.cq_level = 16;
    options.kf_interval = 0;
    const auto red_bytes = video::encode_lossy(red_frames, 10, 1, options);
    const auto green_bytes = video::encode_lossy(green_frames, 10, 1, options);
    REQUIRE(red_bytes);
    REQUIRE(green_bytes);
    const auto red_file = video::read_ivf(red_bytes.value());
    const auto green_file = video::read_ivf(green_bytes.value());
    REQUIRE(red_file);
    REQUIRE(green_file);
    REQUIRE_FALSE(green_file.value().frames[1].key);

    video::VideoFile slot = red_file.value();
    video::Decoder shared_decoder(4);
    render::Image out;
    REQUIRE(shared_decoder.decode(slot, 0, out));
    CHECK(out.pixels[0] > 200);
    CHECK(out.pixels[1] < 30);

    slot = green_file.value();
    REQUIRE(shared_decoder.decode(slot, 1, out));
    video::Decoder fresh(1);
    render::Image expected;
    REQUIRE(fresh.decode(green_file.value(), 1, expected));
    CHECK(out.pixels[1] > 200);
    CHECK(out.pixels == expected.pixels);

    video::VideoFile broken = green_file.value();
    broken.frames[2].size = 0;
    REQUIRE(shared_decoder.decode(broken, 0, out));
    for (int i = 0; i < 4; ++i) {
        const auto bad = shared_decoder.decode(broken, 2, out);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().message.find("empty") != std::string::npos);
    }
    REQUIRE(shared_decoder.decode(green_file.value(), 1, out));
    CHECK(out.pixels == expected.pixels);

    const std::atomic<std::uint64_t> cancel_gen{1};
    const auto cancelled = shared_decoder.decode(
        green_file.value(), 3, out, video::DecodeCancel{.generation = &cancel_gen, .expected = 0});
    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().code == ErrorCode::Conflict);
    REQUIRE(shared_decoder.decode(green_file.value(), 1, out));
    CHECK(out.pixels == expected.pixels);

    const std::vector<render::Image> intra_frames{flat({255, 0, 0}), flat({0, 255, 0}),
                                                  flat({0, 0, 255}), flat({255, 255, 0}),
                                                  flat({0, 255, 255})};
    const auto intra_bytes = video::encode_ivf(intra_frames, 10);
    REQUIRE(intra_bytes);
    const auto intra_file = video::read_ivf(intra_bytes.value());
    REQUIRE(intra_file);
    for (const int threads : {1, 4}) {
        CAPTURE(threads);
        video::Decoder seq(threads);
        for (std::size_t i = 0; i < intra_file.value().frames.size(); ++i) {
            REQUIRE(seq.decode(intra_file.value(), i, out));
        }
        CHECK(seq.flushes() == 0);
    }
}

TEST_CASE("video: paused seek, stopped scrub, bounded workers, and retained memory accounting") {
    const std::string root = "video_rt_pool_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoPool",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 160, "height": 90}})")
                .ok());
    const std::vector<render::Image> frames{flat({255, 0, 0}),   flat({0, 255, 0}),
                                            flat({0, 0, 255}),   flat({255, 255, 0}),
                                            flat({255, 0, 255}), flat({0, 255, 255})};
    const auto clip = video::encode_ivf(frames, 10);
    REQUIRE(clip);
    REQUIRE(platform::write_file(root + "/clip.ivf",
                                 std::string(clip.value().begin(), clip.value().end()))
                .ok());
    const auto file = video::read_ivf(clip.value());
    REQUIRE(file);
    std::vector<render::Image> expected(frames.size());
    video::Decoder ref_decoder(1);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        REQUIRE(ref_decoder.decode(file.value(), i, expected[i]));
    }

    auto wait_for = [](VideoEngine& engine, const std::string& id, std::size_t want) {
        for (int attempt = 0; attempt < 200; ++attempt) {
            const video::Shown s = video::shown(engine.session->world(), id);
            if (s.image != nullptr && s.frame == want) {
                return s;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        }
        return video::shown(engine.session->world(), id);
    };

    auto video_count = [](VideoEngine& engine, std::string_view name) -> std::uint64_t {
        for (const auto& part : engine.session->world().memory()) {
            if (part.name == "video") {
                const auto it = part.counts.find(std::string(name));
                return it != part.counts.end() ? it->second : 0;
            }
        }
        return 0;
    };

    {
        VideoEngine engine(root);
        video::set_real_time(engine.session->world(), true);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {
            "Widget": {},
            "Video": {"stream": "clip.ivf", "autoplay": false, "playing": true, "paused": true, "stream_position": 0.0}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        const video::Shown f0 = wait_for(engine, "tv", 0);
        REQUIRE(f0.image != nullptr);
        CHECK(f0.image->pixels == expected[0].pixels);

        (void)engine.ok("component.set",
                        R"({"id": "tv", "components": {"Video": {"stream_position": 0.31}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        const video::Shown f3 = wait_for(engine, "tv", 3);
        REQUIRE(f3.image != nullptr);
        CHECK(f3.frame == 3);
        CHECK(f3.image->pixels == expected[3].pixels);

        (void)engine.ok(
            "component.set",
            R"({"id": "tv", "components": {"Video": {"playing": false, "paused": false, "stream_position": 0.51}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        const video::Shown f5 = wait_for(engine, "tv", 5);
        REQUIRE(f5.image != nullptr);
        CHECK(f5.frame == 5);
        CHECK(f5.image->pixels == expected[5].pixels);

        (void)engine.ok(
            "component.set",
            R"({"id": "tv", "components": {"Video": {"playing": true, "paused": false, "stream_position": 0.0}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        (void)engine.ok(
            "component.set",
            R"({"id": "tv", "components": {"Video": {"paused": true, "stream_position": 0.41}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        const video::Shown f4 = wait_for(engine, "tv", 4);
        REQUIRE(f4.image != nullptr);
        CHECK(f4.frame == 4);
        CHECK(f4.image->pixels == expected[4].pixels);

        for (int attempt = 0; attempt < 50 && video_count(engine, "queued") > 0; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(video_count(engine, "retained_bytes") > 0);

        for (int i = 0; i < 19; ++i) {
            (void)engine.ok(
                "entity.create",
                R"({"id": "p)" + std::to_string(i) +
                    R"(", "components": {"Widget": {}, "Video": {"stream": "clip.ivf", "autoplay": false, "paused": true}}})");
        }
        const auto start = std::chrono::steady_clock::now();
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start)
                                    .count();
        CHECK(video_count(engine, "players") == 20);
        CHECK(video_count(engine, "workers") <= 2);
        CHECK(elapsed_ms < 250);

        video::set_real_time(engine.session->world(), false);
        CHECK(video_count(engine, "workers") == 0);
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: multi-threaded Decoder matches single-threaded output and reuses context") {
    const std::vector<render::Image> frames = rolling_ball(24);
    video::LossyOptions options;
    options.cq_level = 20;
    options.kf_interval = 8;
    const auto ivf_bytes = video::encode_lossy(frames, 24, 1, options);
    REQUIRE(ivf_bytes);
    const auto ivf_file = video::read_ivf(ivf_bytes.value());
    REQUIRE(ivf_file);

    video::Decoder ref_decoder(1);
    CHECK(ref_decoder.threads() == 1);
    std::vector<render::Image> reference(24);
    for (std::size_t i = 0; i < 24; ++i) {
        REQUIRE(ref_decoder.decode(ivf_file.value(), i, reference[i]));
    }
    check_mt_decoder_parity(ivf_file.value(), reference);

    std::vector<std::vector<std::uint8_t>> raw_frames;
    raw_frames.reserve(ivf_file.value().frames.size());
    for (const auto& f : ivf_file.value().frames) {
        raw_frames.emplace_back(
            ivf_file.value().data.begin() + static_cast<std::ptrdiff_t>(f.offset),
            ivf_file.value().data.begin() + static_cast<std::ptrdiff_t>(f.offset + f.size));
    }
    const auto mkv_bytes = video::write_matroska(96, 64, 24, 1, raw_frames);
    const auto mkv_file = video::read_matroska(mkv_bytes);
    REQUIRE(mkv_file);
    REQUIRE_FALSE(mkv_file.value().config.empty());
    check_mt_decoder_parity(mkv_file.value(), reference);

    const video::VideoFile out_of_band = strip_inline_seq_hdr(mkv_file.value());
    REQUIRE_FALSE(out_of_band.config.empty());
    check_mt_decoder_parity(out_of_band, reference);

    for (const std::size_t short_count : {std::size_t{1}, std::size_t{2}}) {
        const std::vector<render::Image> short_frames(
            frames.begin(), frames.begin() + static_cast<std::ptrdiff_t>(short_count));
        const auto short_bytes = video::encode_lossy(short_frames, 24, 1, options);
        REQUIRE(short_bytes);
        const auto short_file = video::read_ivf(short_bytes.value());
        REQUIRE(short_file);
        video::Decoder single(1);
        video::Decoder multi(4);
        render::Image ref_img;
        render::Image mt_img;
        for (std::size_t i = 0; i < short_count; ++i) {
            REQUIRE(single.decode(short_file.value(), i, ref_img));
            REQUIRE(multi.decode(short_file.value(), i, mt_img));
            CHECK(mt_img.pixels == ref_img.pixels);
        }
    }
}

TEST_CASE("video: real_time background decode ring matches sync frames and survives stress") {
    const std::string root = "video_rt_ring_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoRT",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 160, "height": 90}})")
                .ok());
    const std::vector<render::Image> frames = rolling_ball(16);
    video::LossyOptions options;
    options.cq_level = 20;
    options.kf_interval = 4;
    const auto clip_a = video::encode_lossy(frames, 10, 1, options);
    REQUIRE(clip_a);
    REQUIRE(platform::write_file(root + "/clip_a.ivf",
                                 std::string(clip_a.value().begin(), clip_a.value().end()))
                .ok());
    const std::vector<render::Image> flat_frames{flat({255, 0, 0}), flat({0, 255, 0}),
                                                 flat({0, 0, 255}), flat({255, 255, 0})};
    const auto clip_b = video::encode_ivf(flat_frames, 10);
    REQUIRE(clip_b);
    REQUIRE(platform::write_file(root + "/clip_b.ivf",
                                 std::string(clip_b.value().begin(), clip_b.value().end()))
                .ok());

    const auto file_a = video::read_ivf(clip_a.value());
    REQUIRE(file_a);
    video::Decoder ref_decoder(1);
    std::vector<render::Image> ref_a(frames.size());
    for (std::size_t i = 0; i < frames.size(); ++i) {
        REQUIRE(ref_decoder.decode(file_a.value(), i, ref_a[i]));
    }

    {
        VideoEngine engine(root);
        video::set_real_time(engine.session->world(), true);
        CHECK(video::real_time(engine.session->world()));
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {
            "Widget": {"offset_left": 0, "offset_top": 0},
            "Video": {"stream": "clip_a.ivf", "autoplay": true, "loop": true}}})");

        const auto wait_for_frame = [&](std::size_t want) {
            for (int attempt = 0; attempt < 200; ++attempt) {
                const video::Shown s = video::shown(engine.session->world(), "tv");
                if (s.image != nullptr && s.frame == want) {
                    return s;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                (void)engine.ok("step", R"({"tick_seconds": 0.0001})");
            }
            return video::shown(engine.session->world(), "tv");
        };

        (void)engine.ok("step", R"({"tick_seconds": 0.0001})");
        const video::Shown first = wait_for_frame(0);
        REQUIRE(first.image != nullptr);
        CHECK(first.frame == 0);
        CHECK(first.image->pixels == ref_a[0].pixels);

        for (int attempt = 0; attempt < 100; ++attempt) {
            const std::vector<world::MemoryPart> parts = engine.session->world().memory();
            bool has_queued = false;
            for (const auto& part : parts) {
                if (part.name == "video") {
                    const auto q = part.counts.find("queued");
                    if (q != part.counts.end() && q->second > 0) {
                        has_queued = true;
                    }
                }
            }
            if (has_queued) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const std::vector<world::MemoryPart> mem = engine.session->world().memory();
        bool checked_queued = false;
        for (const auto& part : mem) {
            if (part.name == "video") {
                const auto q = part.counts.find("queued");
                REQUIRE(q != part.counts.end());
                CHECK(q->second > 0);
                CHECK(q->second <= 4);
                checked_queued = true;
            }
        }
        CHECK(checked_queued);

        for (const std::size_t want : {std::size_t{1}, std::size_t{5}, std::size_t{12},
                                       std::size_t{3}, std::size_t{15}, std::size_t{0}}) {
            CAPTURE(want);
            (void)engine.ok("component.set",
                            R"({"id": "tv", "components": {"Video": {"stream_position": )" +
                                std::to_string(static_cast<double>(want) * 0.1 + 0.01) + "}}}");
            (void)engine.ok("step", R"({"tick_seconds": 0.0001})");
            const video::Shown s = wait_for_frame(want);
            REQUIRE(s.image != nullptr);
            CHECK(s.error.empty());
            CHECK(s.frame == want);
            CHECK(s.image->pixels == ref_a[want].pixels);
        }

        for (int iter = 0; iter < 40; ++iter) {
            const double pos = static_cast<double>((iter * 7) % 16) * 0.1;
            const bool paused = (iter % 5) == 0;
            (void)engine.ok("component.set",
                            R"({"id": "tv", "components": {"Video": {"stream_position": )" +
                                std::to_string(pos) +
                                ", \"paused\": " + (paused ? "true" : "false") + "}}}");
            (void)engine.ok("step", R"({"tick_seconds": 0.016})");
            if (iter == 15) {
                (void)engine.ok(
                    "component.set",
                    R"({"id": "tv", "components": {"Video": {"stream": "clip_b.ivf"}}})");
            } else if (iter == 30) {
                (void)engine.ok(
                    "component.set",
                    R"({"id": "tv", "components": {"Video": {"stream": "clip_a.ivf"}}})");
            }
            const video::Shown s = video::shown(engine.session->world(), "tv");
            CHECK(s.player);
            CHECK(s.error.empty());
        }

        (void)engine.ok("entity.destroy", R"({"id": "tv"})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        CHECK_FALSE(video::shown(engine.session->world(), "tv").player);

        video::set_real_time(engine.session->world(), false);
        CHECK_FALSE(video::real_time(engine.session->world()));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("video: reset detaches queues, idle worlds start no workers, launch failure falls back, "
          "and cancel aborts mid-GOP") {
    const std::string root = "video_rt_fix2_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "VideoFix2",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 160, "height": 90}})")
                .ok());
    const std::vector<render::Image> frames = rolling_ball(12);
    video::LossyOptions options;
    options.cq_level = 20;
    options.kf_interval = 0;
    const auto clip = video::encode_lossy(frames, 10, 1, options);
    REQUIRE(clip);
    const std::string clip_bytes(clip.value().begin(), clip.value().end());
    for (int i = 0; i < 5; ++i) {
        REQUIRE(
            platform::write_file(root + "/reset_" + std::to_string(i) + ".ivf", clip_bytes).ok());
    }
    const auto file = video::read_ivf(clip.value());
    REQUIRE(file);
    REQUIRE_FALSE(file.value().frames[5].key);
    video::Decoder ref_decoder(1);
    render::Image ref_f0;
    render::Image ref_f5;
    REQUIRE(ref_decoder.decode(file.value(), 0, ref_f0));
    REQUIRE(ref_decoder.decode(file.value(), 5, ref_f5));

    auto video_count = [](VideoEngine& engine, std::string_view name) -> std::uint64_t {
        for (const auto& part : engine.session->world().memory()) {
            if (part.name == "video") {
                const auto it = part.counts.find(std::string(name));
                return it != part.counts.end() ? it->second : 0;
            }
        }
        return 0;
    };

    auto wait_frame = [](VideoEngine& engine, const std::string& id, std::size_t want) {
        for (int attempt = 0; attempt < 200; ++attempt) {
            const video::Shown s = video::shown(engine.session->world(), id);
            if (s.image != nullptr && s.frame == want) {
                return s;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            (void)engine.ok("step", R"({"tick_seconds": 0.001})");
        }
        return video::shown(engine.session->world(), id);
    };

    {
        VideoEngine engine(root);
        video::set_real_time(engine.session->world(), true);
        std::vector<std::weak_ptr<const video::VideoFile>> weak_files;
        for (int i = 0; i < 5; ++i) {
            const std::string path = "reset_" + std::to_string(i) + ".ivf";
            (void)engine.ok("entity.create",
                            R"({"id": "tv", "components": {"Widget": {}, "Video": {"stream": ")" +
                                path + R"(", "autoplay": true}}})");
            (void)engine.ok("step", R"({"tick_seconds": 0.016})");
            const std::weak_ptr<const video::VideoFile> w =
                video::playing(engine.session->world(), "tv").file;
            REQUIRE_FALSE(w.expired());
            weak_files.push_back(w);
            engine.session->world().clear();
            engine.session->world().reset_state();
            CHECK(w.expired());
            CHECK(w.use_count() == 0);
            CHECK(video_count(engine, "players") == 0);
            CHECK(video_count(engine, "queued") == 0);
            CHECK(video_count(engine, "workers") == 0);
            CHECK(video_count(engine, "retained_bytes") == 0);
        }
        for (const auto& w : weak_files) {
            CHECK(w.expired());
        }
    }

    {
        VideoEngine stopped_engine(root);
        video::set_real_time(stopped_engine.session->world(), true);
        (void)stopped_engine.ok("entity.create", R"({"id": "tv", "components": {
            "Widget": {},
            "Video": {"stream": "reset_0.ivf", "autoplay": false, "playing": false, "paused": false}}})");
        (void)stopped_engine.ok("step", R"({"tick_seconds": 0.016})");
        CHECK(video_count(stopped_engine, "workers") == 0);
        const video::Shown s = video::shown(stopped_engine.session->world(), "tv");
        REQUIRE(s.image != nullptr);
        CHECK(s.frame == 0);
        CHECK(s.image->pixels == ref_f0.pixels);
    }

    {
        VideoEngine paused_engine(root);
        video::set_real_time(paused_engine.session->world(), true);
        (void)paused_engine.ok("entity.create", R"({"id": "tv", "components": {
            "Widget": {},
            "Video": {"stream": "reset_0.ivf", "autoplay": false, "playing": true, "paused": true}}})");
        (void)paused_engine.ok("step", R"({"tick_seconds": 0.016})");
        CHECK(video_count(paused_engine, "workers") == 0);
        const video::Shown s = video::shown(paused_engine.session->world(), "tv");
        REQUIRE(s.image != nullptr);
        CHECK(s.frame == 0);
        CHECK(s.image->pixels == ref_f0.pixels);
    }

    struct FailMaskGuard {
        ~FailMaskGuard() noexcept { video::detail::set_worker_launch_fail_mask_for_testing(0U); }
    };
    {
        const FailMaskGuard guard;
        video::detail::set_worker_launch_fail_mask_for_testing(0x1U);
        VideoEngine engine(root);
        video::set_real_time(engine.session->world(), true);
        (void)engine.ok("entity.create", R"({"id": "tv", "components": {
            "Widget": {}, "Video": {"stream": "reset_0.ivf", "autoplay": true}}})");
        (void)engine.ok("step", R"({"tick_seconds": 0.016})");
        CHECK(video_count(engine, "workers") == 0);
        CHECK((video::detail::worker_launch_fail_hits_for_testing() & 0x1U) != 0U);
        const video::Shown s = video::shown(engine.session->world(), "tv");
        REQUIRE(s.image != nullptr);
        CHECK(s.frame == 0);
        CHECK(s.image->pixels == ref_f0.pixels);
    }

    {
        struct InFlightBarrier {
            std::mutex mutex;
            std::condition_variable cv;
            bool released = false;

            void wait() {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait_for(lock, std::chrono::seconds(2), [&] { return released; });
            }

            void release() {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    released = true;
                }
                cv.notify_all();
            }
        } barrier;
        const video::detail::WorkerInFlightHook in_flight_hook{
            .fn = [](void* ctx) { static_cast<InFlightBarrier*>(ctx)->wait(); },
            .ctx = &barrier,
        };
        struct InFlightGuard {
            ~InFlightGuard() noexcept {
                video::detail::set_worker_in_flight_hook_for_testing(nullptr);
            }
        };
        const FailMaskGuard guard;
        const InFlightGuard in_flight_guard;
        video::detail::set_worker_launch_fail_mask_for_testing(0x2U);
        video::detail::set_worker_in_flight_hook_for_testing(&in_flight_hook);
        {
            struct ReleaseGuard {
                InFlightBarrier& barrier;
                ~ReleaseGuard() noexcept { barrier.release(); }
            };
            VideoEngine engine(root);
            const ReleaseGuard release_guard{barrier};
            video::set_real_time(engine.session->world(), true);
            (void)engine.ok("entity.create", R"({"id": "a", "components": {
                "Widget": {}, "Video": {"stream": "reset_0.ivf", "autoplay": true}}})");
            (void)engine.ok("entity.create", R"({"id": "b", "components": {
                "Widget": {}, "Video": {"stream": "reset_1.ivf", "autoplay": true}}})");
            (void)engine.ok("step", R"({"tick_seconds": 0.001})");
            CHECK(video_count(engine, "workers") == 1);
            CHECK((video::detail::worker_launch_fail_hits_for_testing() & 0x2U) != 0U);
            barrier.release();
            const video::Shown sa = wait_frame(engine, "a", 0);
            const video::Shown sb = wait_frame(engine, "b", 0);
            REQUIRE(sa.image != nullptr);
            REQUIRE(sb.image != nullptr);
            CHECK(sa.image->pixels == ref_f0.pixels);
            CHECK(sb.image->pixels == ref_f0.pixels);
            CHECK(video_count(engine, "workers") == 1);
        }
    }

    {
        struct HookState {
            std::atomic<std::uint64_t> cancel_gen{0};
            std::size_t packets_sent = 0;
        } hook_state;
        struct HookGuard {
            ~HookGuard() noexcept {
                video::detail::set_after_send_packet_hook_for_testing(nullptr, nullptr);
            }
        };
        const HookGuard hook_guard;
        video::detail::set_after_send_packet_hook_for_testing(
            [](void* ctx, std::size_t packet_index) {
                auto* st = static_cast<HookState*>(ctx);
                ++st->packets_sent;
                if (packet_index == 0) {
                    st->cancel_gen.fetch_add(1, std::memory_order_release);
                }
            },
            &hook_state);
        video::Decoder decoder(1);
        render::Image out;
        const auto res = decoder.decode(
            file.value(), 5, out,
            video::DecodeCancel{.generation = &hook_state.cancel_gen, .expected = 0});
        REQUIRE_FALSE(res);
        CHECK(res.error().code == ErrorCode::Conflict);
        CHECK(hook_state.packets_sent == 1);
        video::detail::set_after_send_packet_hook_for_testing(nullptr, nullptr);
        REQUIRE(decoder.decode(file.value(), 5, out));
        CHECK(out.pixels == ref_f5.pixels);
    }

    std::filesystem::remove_all(root);
}

TEST_CASE("video: DemuxStream streams IVF and WebM from disk with bit-exact seeks") {
    const std::string root = "video_demux_stream_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "DemuxStream",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 96, "height": 64}})")
                .ok());

    const std::vector<render::Image> frames = rolling_ball(24);
    video::LossyOptions options;
    options.cq_level = 20;
    options.kf_interval = 6;
    const auto ivf_bytes = video::encode_lossy(frames, 24, 1, options);
    REQUIRE(ivf_bytes);
    const auto ivf_mem = video::read_ivf(ivf_bytes.value());
    REQUIRE(ivf_mem);

    std::vector<std::vector<std::uint8_t>> raw_frames;
    raw_frames.reserve(ivf_mem.value().frames.size());
    for (const auto& f : ivf_mem.value().frames) {
        raw_frames.emplace_back(
            ivf_mem.value().data.begin() + static_cast<std::ptrdiff_t>(f.offset),
            ivf_mem.value().data.begin() + static_cast<std::ptrdiff_t>(f.offset + f.size));
    }
    const auto mkv_bytes = video::write_matroska(96, 64, 24, 1, raw_frames);
    const auto mkv_mem = video::read_matroska(mkv_bytes);
    REQUIRE(mkv_mem);

    REQUIRE(platform::write_file(root + "/clip.ivf",
                                 std::string(ivf_bytes.value().begin(), ivf_bytes.value().end()))
                .ok());
    REQUIRE(
        platform::write_file(root + "/clip.webm", std::string(mkv_bytes.begin(), mkv_bytes.end()))
            .ok());

    asset::Assets assets(asset::folder_source(root));
    video::add_asset_types(assets);

    const auto check_streamed = [&](std::string_view asset_path, const video::VideoFile& mem_file) {
        CAPTURE(asset_path);
        auto handle = assets.load<video::VideoFile>(asset_path);
        REQUIRE_MESSAGE(handle, (handle ? std::string() : handle.error().message));
        const video::VideoFile& streamed = *handle.value();
        CHECK(streamed.is_streamed());
        CHECK(streamed.data.empty());
        CHECK(streamed.frames.empty());
        CHECK(streamed.width == mem_file.width);
        CHECK(streamed.height == mem_file.height);
        CHECK(streamed.rate == mem_file.rate);
        CHECK(streamed.scale == mem_file.scale);
        CHECK(streamed.length() == doctest::Approx(mem_file.length()).epsilon(1e-6));
        CHECK(streamed.total_frames() == mem_file.frames.size());
        CHECK(streamed.config == mem_file.config);

        for (std::size_t i = 0; i < mem_file.frames.size(); ++i) {
            CHECK(streamed.frame_time(i) == doctest::Approx(mem_file.frame_time(i)).epsilon(1e-6));
            CHECK(streamed.is_key_frame_at(i) == mem_file.frames[i].key);
        }
        for (const double t : {0.0, 0.05, 0.25, 0.5, 0.99}) {
            CHECK(streamed.frame_at(t) == mem_file.frame_at(t));
        }

        auto demux = video::DemuxStream::open(streamed);
        REQUIRE(demux);
        video::DemuxPacket pkt;
        std::size_t count = 0;
        while (true) {
            auto has = demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
            REQUIRE(has);
            if (!has.value()) {
                break;
            }
            REQUIRE(count < mem_file.frames.size());
            const auto& ref = mem_file.frames[count];
            CHECK(pkt.video_frame_index == count);
            CHECK(pkt.pts == ref.pts);
            CHECK(pkt.key == ref.key);
            REQUIRE(pkt.data.size() == ref.size);
            CHECK(std::equal(pkt.data.begin(), pkt.data.end(),
                             mem_file.data.begin() + static_cast<std::ptrdiff_t>(ref.offset)));
            ++count;
        }
        CHECK(count == mem_file.frames.size());

        video::Decoder mem_dec(1);
        video::Decoder stream_dec(2);
        render::Image ref_img;
        render::Image str_img;
        for (const std::size_t idx :
             {std::size_t{0}, std::size_t{5}, std::size_t{19}, std::size_t{7}, std::size_t{23},
              std::size_t{1}, std::size_t{12}, std::size_t{0}}) {
            CAPTURE(idx);
            REQUIRE(mem_dec.decode(mem_file, idx, ref_img));
            REQUIRE(stream_dec.decode(streamed, idx, str_img));
            CHECK(str_img.pixels == ref_img.pixels);
        }
    };

    check_streamed("clip.ivf", ivf_mem.value());
    check_streamed("clip.webm", mkv_mem.value());

    std::filesystem::remove_all(root);
}

namespace {

std::vector<std::uint8_t> make_ivf_with_pts(std::uint32_t width, std::uint32_t height,
                                            std::uint32_t rate, std::uint32_t scale,
                                            std::uint32_t declared_count,
                                            const std::vector<std::vector<std::uint8_t>>& frames,
                                            const std::vector<std::uint64_t>& pts) {
    const auto put_u16 = [](std::vector<std::uint8_t>& out, std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    const auto put_u32 = [&](std::vector<std::uint8_t>& out, std::uint32_t v) {
        put_u16(out, v & 0xFFFFU);
        put_u16(out, v >> 16U);
    };
    const auto put_u64 = [&](std::vector<std::uint8_t>& out, std::uint64_t v) {
        put_u32(out, static_cast<std::uint32_t>(v & 0xFFFFFFFFU));
        put_u32(out, static_cast<std::uint32_t>(v >> 32U));
    };
    std::vector<std::uint8_t> out;
    out.insert(out.end(), {'D', 'K', 'I', 'F'});
    put_u16(out, 0);
    put_u16(out, 32);
    out.insert(out.end(), {'A', 'V', '0', '1'});
    put_u16(out, width);
    put_u16(out, height);
    put_u32(out, rate);
    put_u32(out, scale);
    put_u32(out, declared_count);
    put_u32(out, 0);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        put_u32(out, static_cast<std::uint32_t>(frames[i].size()));
        put_u64(out, pts[i]);
        out.insert(out.end(), frames[i].begin(), frames[i].end());
    }
    return out;
}

std::vector<std::uint8_t> prepend_padding_obu(std::span<const std::uint8_t> frame,
                                              std::size_t pad_bytes) {
    std::vector<std::uint8_t> out;
    out.push_back(0x7AU);
    std::size_t n = pad_bytes;
    do {
        std::uint8_t b = static_cast<std::uint8_t>(n & 0x7FU);
        n >>= 7U;
        if (n != 0) {
            b |= 0x80U;
        }
        out.push_back(b);
    } while (n != 0);
    out.insert(out.end(), pad_bytes, 0x00);
    out.insert(out.end(), frame.begin(), frame.end());
    return out;
}

struct ReadStats {
    std::atomic<std::uint64_t> bytes_read{0};
    std::atomic<std::uint64_t> read_calls{0};
    std::atomic<std::uint64_t> seeks{0};
    std::atomic<std::uint64_t> middle_bytes{0};
    std::uint64_t middle_start = 0;
    std::uint64_t middle_end = 0;
    std::atomic<bool> fail_after_enabled{false};
    std::atomic<std::uint64_t> fail_after_offset{0};
    std::atomic<bool> fail_range_enabled{false};
    std::atomic<std::uint64_t> fail_range_start{0};
    std::atomic<std::uint64_t> fail_range_end{0};
    std::atomic<std::uint64_t>* cancel_gen_on_read = nullptr;
    std::atomic<std::uint64_t> cancel_on_read_num{0};
    std::atomic<std::uint32_t> delay_ms{0};
    std::atomic<std::size_t> delay_min_read_size{0};
};

Result<std::unique_ptr<platform::ReadStream>>
make_counting_stream(std::vector<std::uint8_t> data, std::shared_ptr<ReadStats> stats) {
    const auto total = static_cast<std::int64_t>(data.size());
    platform::ReadStream::CustomCallbacks cb;
    cb.read = [bytes = std::move(data), stats = std::move(stats)](
                  std::uint64_t pos, std::span<std::byte> out, bool& out_error) -> std::size_t {
        if (stats) {
            const std::uint64_t call =
                stats->read_calls.fetch_add(1, std::memory_order_relaxed) + 1;
            const std::uint64_t cancel_at =
                stats->cancel_on_read_num.load(std::memory_order_relaxed);
            if (stats->cancel_gen_on_read != nullptr && cancel_at > 0 && call == cancel_at) {
                stats->cancel_gen_on_read->fetch_add(1, std::memory_order_release);
            }
            const std::uint32_t d = stats->delay_ms.load(std::memory_order_relaxed);
            const std::size_t min_sz = stats->delay_min_read_size.load(std::memory_order_relaxed);
            if (d > 0 && out.size() >= min_sz) {
                std::this_thread::sleep_for(std::chrono::milliseconds(d));
            }
            if (stats->fail_after_enabled.load(std::memory_order_relaxed) &&
                pos >= stats->fail_after_offset.load(std::memory_order_relaxed)) {
                out_error = true;
                return 0;
            }
            if (stats->fail_range_enabled.load(std::memory_order_relaxed) &&
                pos >= stats->fail_range_start.load(std::memory_order_relaxed) &&
                pos < stats->fail_range_end.load(std::memory_order_relaxed)) {
                out_error = true;
                return 0;
            }
        }
        const std::size_t avail =
            pos < bytes.size() ? bytes.size() - static_cast<std::size_t>(pos) : 0;
        const std::size_t take = std::min(avail, out.size());
        if (take > 0) {
            std::memcpy(out.data(), bytes.data() + static_cast<std::size_t>(pos), take);
            if (stats) {
                stats->bytes_read.fetch_add(take, std::memory_order_relaxed);
                if (stats->middle_end > stats->middle_start && pos >= stats->middle_start &&
                    pos < stats->middle_end) {
                    stats->middle_bytes.fetch_add(take, std::memory_order_relaxed);
                }
            }
        }
        return take;
    };
    auto res = platform::ReadStream::open_custom(total, std::move(cb));
    if (!res) {
        return res.error();
    }
    return std::make_unique<platform::ReadStream>(std::move(res).value());
}

using EbmlBytes = std::vector<std::uint8_t>;

EbmlBytes ebml_id(std::uint32_t value) {
    EbmlBytes out;
    int len = 1;
    if (value > 0xFFFFFF) {
        len = 4;
    } else if (value > 0xFFFF) {
        len = 3;
    } else if (value > 0xFF) {
        len = 2;
    }
    for (int i = len - 1; i >= 0; --i) {
        out.push_back(
            static_cast<std::uint8_t>((value >> (8U * static_cast<unsigned>(i))) & 0xFFU));
    }
    return out;
}

EbmlBytes ebml_size(std::uint64_t value) {
    int len = 1;
    while (len < 8 && value >= (std::uint64_t{1} << (7U * static_cast<unsigned>(len))) - 1) {
        ++len;
    }
    const std::uint64_t marked = value | (std::uint64_t{1} << (7U * static_cast<unsigned>(len)));
    EbmlBytes out;
    for (int i = len - 1; i >= 0; --i) {
        out.push_back(
            static_cast<std::uint8_t>((marked >> (8U * static_cast<unsigned>(i))) & 0xFFU));
    }
    return out;
}

EbmlBytes ebml_join(std::initializer_list<EbmlBytes> parts) {
    EbmlBytes out;
    for (const EbmlBytes& p : parts) {
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

EbmlBytes ebml_elem(std::uint32_t id, const EbmlBytes& body) {
    return ebml_join({ebml_id(id), ebml_size(body.size()), body});
}

EbmlBytes ebml_uint(std::uint32_t id, std::uint64_t v) {
    EbmlBytes body;
    do {
        body.insert(body.begin(), static_cast<std::uint8_t>(v & 0xFFU));
        v >>= 8U;
    } while (v != 0);
    return ebml_elem(id, body);
}

EbmlBytes ebml_str(std::uint32_t id, std::string_view s) {
    return ebml_elem(id, EbmlBytes(s.begin(), s.end()));
}

EbmlBytes ebml_f64(std::uint32_t id, double v) {
    const std::uint64_t bits = std::bit_cast<std::uint64_t>(v);
    EbmlBytes body;
    for (int i = 7; i >= 0; --i) {
        body.push_back(
            static_cast<std::uint8_t>((bits >> (8U * static_cast<unsigned>(i))) & 0xFFU));
    }
    return ebml_elem(id, body);
}

EbmlBytes ebml_header() {
    return ebml_elem(0x1A45DFA3,
                     ebml_join({ebml_uint(0x4286, 1), ebml_uint(0x42F7, 1), ebml_uint(0x42F2, 4),
                                ebml_uint(0x42F3, 8), ebml_str(0x4282, "matroska"),
                                ebml_uint(0x4287, 4), ebml_uint(0x4285, 2)}));
}

EbmlBytes ebml_av1_track(std::uint64_t num, std::uint32_t w, std::uint32_t h) {
    const EbmlBytes av1c{0x81, 0x00, 0x0C, 0x00};
    return ebml_elem(
        0xAE, ebml_join({ebml_uint(0xD7, num), ebml_uint(0x83, 1), ebml_str(0x86, "V_AV1"),
                         ebml_elem(0x63A2, av1c),
                         ebml_elem(0xE0, ebml_join({ebml_uint(0xB0, w), ebml_uint(0xBA, h)}))}));
}

EbmlBytes ebml_pcm_track(std::uint64_t num, int rate, int ch, int bits) {
    return ebml_elem(
        0xAE,
        ebml_join(
            {ebml_uint(0xD7, num), ebml_uint(0x83, 2), ebml_str(0x86, "A_PCM/INT/LIT"),
             ebml_elem(0xE1, ebml_join({ebml_f64(0xB5, static_cast<double>(rate)),
                                        ebml_uint(0x9F, static_cast<std::uint64_t>(ch)),
                                        ebml_uint(0x6264, static_cast<std::uint64_t>(bits))}))}));
}

EbmlBytes ebml_block(std::uint64_t track, std::int16_t rel_ts, std::uint8_t flags,
                     const EbmlBytes& payload) {
    EbmlBytes body;
    body.push_back(static_cast<std::uint8_t>(0x80U | track));
    const auto u = static_cast<std::uint16_t>(rel_ts);
    body.push_back(static_cast<std::uint8_t>((u >> 8U) & 0xFFU));
    body.push_back(static_cast<std::uint8_t>(u & 0xFFU));
    body.push_back(flags);
    body.insert(body.end(), payload.begin(), payload.end());
    return ebml_elem(0xA3, body);
}

EbmlBytes ebml_cluster(std::uint64_t ts, const std::vector<EbmlBytes>& blocks) {
    EbmlBytes body = ebml_uint(0xE7, ts);
    for (const EbmlBytes& b : blocks) {
        body.insert(body.end(), b.begin(), b.end());
    }
    return ebml_elem(0x1F43B675, body);
}

EbmlBytes ebml_cued_file(const EbmlBytes& tracks, double duration_ticks,
                         const std::vector<std::pair<std::uint64_t, EbmlBytes>>& clusters,
                         std::vector<std::uint64_t>* out_cluster_abs_offsets = nullptr) {
    EbmlBytes info_body = ebml_uint(0x2AD7B1, 1000000);
    if (duration_ticks > 0.0) {
        info_body = ebml_join({info_body, ebml_f64(0x4489, duration_ticks)});
    }
    const EbmlBytes info = ebml_elem(0x1549A966, info_body);
    const EbmlBytes tracks_elem = ebml_elem(0x1654AE6B, tracks);
    EbmlBytes clusters_blob;
    std::vector<std::uint64_t> rel_offsets;
    for (const auto& [cue_ts, c] : clusters) {
        rel_offsets.push_back(info.size() + tracks_elem.size() + clusters_blob.size());
        clusters_blob.insert(clusters_blob.end(), c.begin(), c.end());
    }
    const auto fixed_seek_head = [](std::uint64_t cues_pos) {
        EbmlBytes pos{0x53,
                      0xAC,
                      0x84,
                      static_cast<std::uint8_t>((cues_pos >> 24U) & 0xFFU),
                      static_cast<std::uint8_t>((cues_pos >> 16U) & 0xFFU),
                      static_cast<std::uint8_t>((cues_pos >> 8U) & 0xFFU),
                      static_cast<std::uint8_t>(cues_pos & 0xFFU)};
        return ebml_elem(0x114D9B74,
                         ebml_elem(0x4DBB, ebml_join({ebml_uint(0x53AB, 0x1C53BB6B), pos})));
    };
    const EbmlBytes seek_dummy = fixed_seek_head(0);
    EbmlBytes cues_body;
    for (std::size_t i = 0; i < clusters.size(); ++i) {
        const std::uint64_t abs_in_seg = seek_dummy.size() + rel_offsets[i];
        cues_body = ebml_join(
            {cues_body,
             ebml_elem(0xBB,
                       ebml_join({ebml_uint(0xB3, clusters[i].first),
                                  ebml_elem(0xB7, ebml_join({ebml_uint(0xF7, 1),
                                                             ebml_uint(0xF1, abs_in_seg)}))}))});
    }
    const EbmlBytes cues = ebml_elem(0x1C53BB6B, cues_body);
    const std::uint64_t cues_pos =
        seek_dummy.size() + info.size() + tracks_elem.size() + clusters_blob.size();
    const EbmlBytes seek_head = fixed_seek_head(cues_pos);
    REQUIRE(seek_head.size() == seek_dummy.size());
    const EbmlBytes hdr = ebml_header();
    const EbmlBytes seg_body = ebml_join({seek_head, info, tracks_elem, clusters_blob, cues});
    const EbmlBytes seg = ebml_elem(0x18538067, seg_body);
    if (out_cluster_abs_offsets != nullptr) {
        const std::uint64_t seg_data =
            hdr.size() + ebml_id(0x18538067).size() + ebml_size(seg_body.size()).size();
        out_cluster_abs_offsets->clear();
        for (const std::uint64_t rel : rel_offsets) {
            out_cluster_abs_offsets->push_back(seg_data + seek_head.size() + rel);
        }
    }
    return ebml_join({hdr, seg});
}

video::VideoFile make_counted_stream_file(std::vector<std::uint8_t> bytes, std::string_view path,
                                          const std::shared_ptr<ReadStats>& stats) {
    auto opener = [bytes = std::move(bytes),
                   stats]() -> Result<std::unique_ptr<platform::ReadStream>> {
        return make_counting_stream(bytes, stats);
    };
    auto s = opener();
    REQUIRE(s);
    auto probed = video::probe_stream(std::move(s).value(), path);
    REQUIRE_MESSAGE(probed, (probed ? std::string() : probed.error().message));
    probed.value().open_stream = opener;
    return std::move(probed).value();
}

render::Image solid_img(std::array<std::uint8_t, 3> rgb, std::uint32_t w = 32,
                        std::uint32_t h = 16) {
    render::Image img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * h * 4);
    for (std::size_t i = 0; i < img.pixels.size(); i += 4) {
        img.pixels[i] = rgb[0];
        img.pixels[i + 1] = rgb[1];
        img.pixels[i + 2] = rgb[2];
        img.pixels[i + 3] = 255;
    }
    return img;
}

}

TEST_CASE("video: streamed IVF uses verified record counts and relative PTS (I1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1);
    REQUIRE(f2);
    const std::vector<std::vector<std::uint8_t>> encoded{f0.value(), f1.value(), f2.value()};
    const std::vector<std::uint64_t> pts{10, 13, 17};

    for (const std::uint32_t declared : {0U, 1U, 3U, 99U}) {
        CAPTURE(declared);
        const auto bytes = make_ivf_with_pts(32, 16, 10, 1, declared, encoded, pts);
        const auto mem = video::read_ivf(bytes);
        REQUIRE(mem);
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile streamed = make_counted_stream_file(bytes, "pts.ivf", stats);

        CHECK(streamed.total_frames() == 3);
        CHECK(streamed.total_frames() == mem.value().frames.size());
        CHECK(streamed.frame_time(0) == doctest::Approx(0.0).epsilon(1e-9));
        CHECK(streamed.frame_time(1) == doctest::Approx(0.3).epsilon(1e-9));
        CHECK(streamed.frame_time(2) == doctest::Approx(0.7).epsilon(1e-9));
        CHECK(streamed.length() == doctest::Approx(1.1).epsilon(1e-9));
        CHECK(streamed.length() == doctest::Approx(mem.value().length()).epsilon(1e-9));
        CHECK(streamed.frame_at(0.0) == 0);
        CHECK(streamed.frame_at(0.2) == 0);
        CHECK(streamed.frame_at(0.3) == 1);
        CHECK(streamed.frame_at(0.69) == 1);
        CHECK(streamed.frame_at(0.7) == 2);
        CHECK(streamed.frame_at(10.0) == 2);

        auto demux = video::DemuxStream::open(streamed);
        REQUIRE(demux);
        REQUIRE(demux.value()->seek_time(0.2));
        video::DemuxPacket pkt;
        auto got = demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
        REQUIRE(got);
        REQUIRE(got.value());
        CHECK(pkt.video_frame_index == 0);
        CHECK(pkt.pts == 10);

        REQUIRE(demux.value()->seek_time(0.3));
        got = demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
        REQUIRE(got);
        REQUIRE(got.value());
        CHECK(pkt.video_frame_index == 1);
        CHECK(pkt.pts == 13);
    }
}

TEST_CASE("video: keyframe probe walks OBUs past 256 bytes in IVF and Matroska (I2)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1_raw = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1_raw);
    REQUIRE(f2);
    const auto f1 = prepend_padding_obu(f1_raw.value(), 300);
    REQUIRE(video::is_key_frame(f1));

    const auto ivf_bytes =
        make_ivf_with_pts(32, 16, 10, 1, 3, {f0.value(), f1, f2.value()}, {0, 1, 2});
    const auto ivf_stats = std::make_shared<ReadStats>();
    const video::VideoFile ivf_streamed = make_counted_stream_file(ivf_bytes, "pad.ivf", ivf_stats);
    CHECK(ivf_streamed.is_key_frame_at(1));
    auto ivf_demux = video::DemuxStream::open(ivf_streamed);
    REQUIRE(ivf_demux);
    REQUIRE(ivf_demux.value()->seek_video_frame(1));
    video::DemuxPacket pkt;
    auto got = ivf_demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 1);
    CHECK(pkt.key);
    CHECK(pkt.data == f1);

    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);
    const EbmlBytes c0 =
        ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 100, 0x80, f1),
                         ebml_block(1, 200, 0x80, f2.value())});
    const EbmlBytes mkv_bytes = ebml_cued_file(tracks, 300.0, {{0, c0}});
    const auto mkv_mem = video::read_matroska(mkv_bytes);
    REQUIRE(mkv_mem);
    CHECK(mkv_mem.value().frames[1].key);
    auto mkv_s = platform::ReadStream::open_memory(std::string(mkv_bytes.begin(), mkv_bytes.end()));
    REQUIRE(mkv_s);
    auto mkv_demux =
        video::DemuxStream::open(std::make_unique<platform::ReadStream>(std::move(mkv_s).value()),
                                 video::VideoFile::Container::Matroska);
    REQUIRE(mkv_demux);
    REQUIRE(mkv_demux.value()->seek_video_frame(1));
    got = mkv_demux.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 1);
    CHECK(pkt.key);
    CHECK(pkt.pts == 100);
    CHECK(pkt.data == f1);
}

TEST_CASE("video: cold Matroska seek_time and seek_video_frame match exact packets (I3, I4)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1);
    REQUIRE(f2);
    const std::vector<render::Image> two_fps{solid_img({255, 0, 0}), solid_img({0, 255, 0})};
    const auto muxed = video::encode_matroska(two_fps, 2, 1);
    REQUIRE(muxed);
    auto s =
        platform::ReadStream::open_memory(std::string(muxed.value().begin(), muxed.value().end()));
    REQUIRE(s);
    auto dm = video::DemuxStream::open(std::make_unique<platform::ReadStream>(std::move(s).value()),
                                       video::VideoFile::Container::Matroska);
    REQUIRE(dm);
    REQUIRE(dm.value()->seek_time(0.5));
    video::DemuxPacket pkt;
    auto got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 1);
    CHECK(pkt.pts == 500);
    CHECK(pkt.data == f1.value());
    REQUIRE(dm.value()->seek_time(0.0));
    got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 0);
    CHECK(pkt.pts == 0);
    CHECK(pkt.data == f0.value());

    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);
    const EbmlBytes c0 = ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value())});
    const EbmlBytes c1 = ebml_cluster(
        200, {ebml_block(1, -10, 0x80, f1.value()), ebml_block(1, 0, 0x80, f2.value())});
    const EbmlBytes cued = ebml_cued_file(tracks, 300.0, {{0, c0}, {190, c1}});
    auto cs = platform::ReadStream::open_memory(std::string(cued.begin(), cued.end()));
    REQUIRE(cs);
    auto cdm =
        video::DemuxStream::open(std::make_unique<platform::ReadStream>(std::move(cs).value()),
                                 video::VideoFile::Container::Matroska);
    REQUIRE(cdm);
    REQUIRE(cdm.value()->seek_time(0.19));
    got = cdm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 1);
    CHECK(pkt.pts_ticks == 190);
    CHECK(pkt.data == f1.value());
    got = cdm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 2);
    CHECK(pkt.pts_ticks == 200);
    CHECK(pkt.data == f2.value());
    REQUIRE(cdm.value()->seek_time(0.0));
    got = cdm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 0);
    CHECK(pkt.data == f0.value());

    const EbmlBytes inter{0x12, 0x00, 0x20};
    const EbmlBytes single_cluster =
        ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 100, 0x80, f1.value()),
                         ebml_block(1, 200, 0x00, inter)});
    const EbmlBytes single_file = ebml_cued_file(tracks, 300.0, {{0, single_cluster}});
    auto ss =
        platform::ReadStream::open_memory(std::string(single_file.begin(), single_file.end()));
    REQUIRE(ss);
    auto sdm =
        video::DemuxStream::open(std::make_unique<platform::ReadStream>(std::move(ss).value()),
                                 video::VideoFile::Container::Matroska);
    REQUIRE(sdm);
    REQUIRE(sdm.value()->seek_video_frame(2));
    got = sdm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 1);
    CHECK(pkt.pts == 100);
    CHECK(pkt.data == f1.value());
    CHECK_FALSE(sdm.value()->seek_video_frame(99));
}

TEST_CASE("video: Matroska normalizes leading audio cluster, validates incrementally, and "
          "propagates I/O errors (I5)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_join({ebml_av1_track(1, 32, 16), ebml_pcm_track(2, 8000, 1, 16)});
    const EbmlBytes audio_only = ebml_cluster(0, {ebml_block(2, 0, 0x80, {0, 0, 0, 0})});
    const EbmlBytes video_cluster = ebml_cluster(
        200, {ebml_block(1, -10, 0x80, f0.value()), ebml_block(1, 90, 0x80, f1.value())});
    const EbmlBytes leading_audio =
        ebml_cued_file(tracks, 390.0, {{0, audio_only}, {190, video_cluster}});
    const auto mem_lead = video::read_matroska(leading_audio);
    REQUIRE(mem_lead);
    const auto stats = std::make_shared<ReadStats>();
    const video::VideoFile str_lead = make_counted_stream_file(leading_audio, "lead.mkv", stats);
    CHECK(str_lead.first_pts_ticks == 190);
    CHECK(str_lead.length() == doctest::Approx(mem_lead.value().length()).epsilon(1e-6));
    auto dm = video::DemuxStream::open(str_lead);
    REQUIRE(dm);
    video::DemuxPacket pkt;
    auto got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.pts == 0);
    CHECK(pkt.pts_ticks == 190);

    const EbmlBytes bad_pts_c =
        ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 10, 0x80, f1.value()),
                         ebml_block(1, 5, 0x80, f0.value())});
    const EbmlBytes bad_pts = ebml_cued_file(tracks, 0.0, {{0, bad_pts_c}});
    CHECK_FALSE(video::read_matroska(bad_pts));
    const auto bad_stats = std::make_shared<ReadStats>();
    const video::VideoFile str_bad = make_counted_stream_file(bad_pts, "bad.mkv", bad_stats);
    CHECK(str_bad.total_frames() == 0);
    video::Decoder dec(1);
    render::Image out;
    CHECK_FALSE(dec.decode(str_bad, 2, out));

    const EbmlBytes no_key_c = ebml_cluster(0, {ebml_block(1, 0, 0x00, {0x12, 0x00, 0x20})});
    const EbmlBytes no_key = ebml_cued_file(tracks, 0.0, {{0, no_key_c}});
    CHECK_FALSE(video::read_matroska(no_key));
    auto nk_s = platform::ReadStream::open_memory(std::string(no_key.begin(), no_key.end()));
    REQUIRE(nk_s);
    CHECK_FALSE(video::probe_stream(std::make_unique<platform::ReadStream>(std::move(nk_s).value()),
                                    "nokey.mkv"));

    const auto io_stats = std::make_shared<ReadStats>();
    const EbmlBytes io_file =
        ebml_cued_file(tracks, 0.0,
                       {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                             ebml_block(1, 100, 0x80, f1.value())})}});
    const video::VideoFile str_io = make_counted_stream_file(io_file, "io.mkv", io_stats);
    io_stats->fail_after_offset.store(io_file.size() / 2);
    io_stats->fail_after_enabled.store(true);
    auto io_res = dec.decode(str_io, 1, out);
    CHECK_FALSE(io_res);
    CHECK(io_res.error().code == ErrorCode::PlatformFailure);
    auto io_res_again = dec.decode(str_io, 1, out);
    CHECK_FALSE(io_res_again);
}

TEST_CASE("video: large Matroska avoids full scan, jumps via Cues, cancels early, and isolates "
          "slow sources (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f_last = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f_last);
    const auto big_mid = prepend_padding_obu(f0.value(), 128 * 1024);

    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);
    std::vector<std::pair<std::uint64_t, EbmlBytes>> clusters;
    clusters.emplace_back(0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value())}));
    for (int i = 1; i <= 8; ++i) {
        clusters.emplace_back(
            static_cast<std::uint64_t>(i * 100),
            ebml_cluster(static_cast<std::uint64_t>(i * 100), {ebml_block(1, 0, 0x80, big_mid)}));
    }
    clusters.emplace_back(900, ebml_cluster(900, {ebml_block(1, 0, 0x80, f_last.value())}));
    std::vector<std::uint64_t> offsets;
    const EbmlBytes big_file = ebml_cued_file(tracks, 1000.0, clusters, &offsets);
    REQUIRE(big_file.size() > 1024 * 1024);

    const auto stats = std::make_shared<ReadStats>();
    const video::VideoFile streamed = make_counted_stream_file(big_file, "big.mkv", stats);
    const std::uint64_t after_probe = stats->bytes_read.load();
    CHECK(after_probe < 64 * 1024);

    stats->bytes_read.store(0);
    CHECK(streamed.frame_at(0.0) == 0);
    video::Decoder dec(1);
    render::Image img;
    REQUIRE(dec.decode(streamed, 0, img));
    CHECK(stats->bytes_read.load() < 64 * 1024);

    std::atomic<std::uint64_t> cancel_gen{2};
    const video::DecodeCancel pre_cancelled{.generation = &cancel_gen, .expected = 1};
    stats->bytes_read.store(0);
    auto cancelled_res = dec.decode(streamed, 9, img, pre_cancelled);
    CHECK_FALSE(cancelled_res);
    CHECK(cancelled_res.error().code == ErrorCode::Conflict);
    CHECK(stats->bytes_read.load() == 0);

    stats->bytes_read.store(0);
    stats->middle_bytes.store(0);
    stats->middle_start = offsets[1];
    stats->middle_end = offsets[9];
    auto dm = video::DemuxStream::open(streamed);
    REQUIRE(dm);
    stats->bytes_read.store(0);
    stats->middle_bytes.store(0);
    REQUIRE(dm.value()->seek_time(0.9));
    video::DemuxPacket pkt;
    auto got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.video_frame_index == 9);
    CHECK(pkt.data == f_last.value());
    CHECK(stats->middle_bytes.load() < 8 * 1024);
    CHECK(stats->bytes_read.load() < 64 * 1024);

    const auto slow_stats = std::make_shared<ReadStats>();
    const auto fast_stats = std::make_shared<ReadStats>();
    const video::VideoFile slow_file = make_counted_stream_file(big_file, "slow.mkv", slow_stats);
    const video::VideoFile fast_file = make_counted_stream_file(big_file, "fast.mkv", fast_stats);
    slow_stats->delay_ms.store(15);
    std::atomic<bool> slow_done{false};
    std::thread slow_thread([&] {
        video::Decoder slow_dec(1);
        render::Image slow_img;
        static_cast<void>(slow_dec.decode(slow_file, 9, slow_img));
        slow_done.store(true, std::memory_order_release);
    });
    const auto t0 = std::chrono::steady_clock::now();
    video::Decoder fast_dec(1);
    render::Image fast_img;
    REQUIRE(fast_dec.decode(fast_file, 0, fast_img));
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    CHECK(elapsed_ms < 250);
    slow_thread.join();
    CHECK(slow_done.load());
}

TEST_CASE("video: Decoder releases disk demux on switch to memory and DemuxStream owns shared "
          "VideoFile (I9, M2)") {
    constexpr auto can_open_rvalue = []<typename T>(T*) {
        return requires { video::DemuxStream::open(std::declval<T&&>()); };
    };
    static_assert(!can_open_rvalue(static_cast<const video::VideoFile*>(nullptr)));
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const auto bytes = make_ivf_with_pts(32, 16, 10, 1, 2, {f0.value(), f1.value()}, {0, 1});
    const auto mem_res = video::read_ivf(bytes);
    REQUIRE(mem_res);

    std::unique_ptr<video::DemuxStream> shared_demux;
    {
        auto shared = std::make_shared<const video::VideoFile>(mem_res.value());
        auto opened = video::DemuxStream::open(shared);
        REQUIRE(opened);
        shared_demux = std::move(opened).value();
    }
    video::DemuxPacket pkt;
    auto got = shared_demux->read_next_packet(pkt, video::PacketFilter::VideoOnly);
    REQUIRE(got);
    REQUIRE(got.value());
    CHECK(pkt.data == f0.value());
    CHECK(shared_demux->packet_buffer_bytes() == 0);

    const auto stats = std::make_shared<ReadStats>();
    const video::VideoFile streamed = make_counted_stream_file(bytes, "swap.ivf", stats);
    video::Decoder dec(1);
    render::Image img;
    REQUIRE(dec.decode(streamed, 0, img));
    CHECK(dec.buffer_bytes() > 0);
    REQUIRE(dec.decode(mem_res.value(), 1, img));
    CHECK(dec.buffer_bytes() == 0);
}

TEST_CASE("video: durationless startup, O(N) cursor resume, mid-header cancel, and two-player "
          "pool isolation (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const auto padded = prepend_padding_obu(f0.value(), 2048);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> blocks;
    blocks.reserve(600);
    for (int i = 0; i < 600; ++i) {
        blocks.push_back(ebml_block(1, static_cast<std::int16_t>(i * 10), 0x80, padded));
    }
    const EbmlBytes durationless_600 = ebml_cued_file(tracks, 0.0, {{0, ebml_cluster(0, blocks)}});

    {
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile file = make_counted_stream_file(durationless_600, "d600.mkv", stats);
        const std::string root = "video_c1_startup_project";
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "C1",
            "main_scene": "main.scene.json", "version": "1.0.0"})")
                    .ok());
        REQUIRE(platform::write_file(root + "/d600.mkv",
                                     std::string(durationless_600.begin(), durationless_600.end()))
                    .ok());

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(asset::folder_source(root));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, false);
        const auto ent = world.create("tv");
        REQUIRE(ent);
        auto& v = world.ecs().emplace<world::Video>(ent.value());
        v.stream = "d600.mkv";
        v.autoplay = true;
        world.step(0.02);
        const auto playing_info = video::playing(world, "tv");
        REQUIRE(playing_info.file);
        CHECK_FALSE(playing_info.file->is_index_complete());
        std::filesystem::remove_all(root);

        stats->bytes_read.store(0);
        stats->read_calls.store(0);
        CHECK(file.frame_at(0.0) == 0);
        CHECK(stats->bytes_read.load() < 4 * 1024);
        CHECK_FALSE(file.is_index_complete());

        stats->bytes_read.store(0);
        for (std::size_t idx = 2; idx < 102; ++idx) {
            CHECK(file.is_key_frame_at(idx));
        }
        CHECK(stats->bytes_read.load() < 64 * 1024);
        CHECK_FALSE(file.is_index_complete());
    }

    {
        std::vector<std::pair<std::uint64_t, EbmlBytes>> c100;
        c100.reserve(100);
        for (std::uint64_t i = 0; i < 100; ++i) {
            c100.emplace_back(i * 10, ebml_cluster(i * 10, {ebml_block(1, 0, 0x80, f0.value())}));
        }
        const EbmlBytes clip_100 = ebml_cued_file(tracks, 1000.0, c100);
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile file = make_counted_stream_file(clip_100, "c100.mkv", stats);
        std::atomic<std::uint64_t> cancel_gen{1};
        stats->read_calls.store(0);
        stats->cancel_gen_on_read = &cancel_gen;
        stats->cancel_on_read_num.store(1);
        const video::DecodeCancel cancel{.generation = &cancel_gen, .expected = 1};
        video::Decoder dec(1);
        render::Image out;
        auto res = dec.decode(file, 50, out, cancel);
        CHECK_FALSE(res);
        CHECK(res.error().code == ErrorCode::Conflict);
        CHECK(stats->read_calls.load() <= 2);
    }

    {
        const auto big_frame = prepend_padding_obu(f0.value(), std::size_t{64} * 1024);
        const EbmlBytes slow_bytes =
            ebml_cued_file(tracks, 200.0,
                           {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, big_frame),
                                                 ebml_block(1, 100, 0x80, big_frame)})}});
        const EbmlBytes fast_bytes =
            ebml_cued_file(tracks, 200.0,
                           {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                                 ebml_block(1, 100, 0x80, f1.value())})}});
        const auto slow_stats = std::make_shared<ReadStats>();
        const auto fast_stats = std::make_shared<ReadStats>();
        slow_stats->delay_min_read_size.store(1024);
        slow_stats->delay_ms.store(350);

        asset::FileSource custom_src;
        custom_src.open =
            [slow_bytes, fast_bytes, slow_stats,
             fast_stats](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "slow.mkv") {
                return make_counting_stream(slow_bytes, slow_stats);
            }
            if (path == "fast.mkv") {
                return make_counting_stream(fast_bytes, fast_stats);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        custom_src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(custom_src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto ea = world.create("slow_tv");
        const auto eb = world.create("fast_tv");
        REQUIRE(ea);
        REQUIRE(eb);
        auto& va = world.ecs().emplace<world::Video>(ea.value());
        va.stream = "slow.mkv";
        va.playing = true;
        va.stream_position = 0.0;
        auto& vb = world.ecs().emplace<world::Video>(eb.value());
        vb.stream = "fast.mkv";
        vb.playing = true;
        vb.stream_position = 0.0;

        const auto t0 = std::chrono::steady_clock::now();
        video::Shown shown_b;
        for (int attempt = 0; attempt < 20; ++attempt) {
            world.step(0.0);
            shown_b = video::shown(world, "fast_tv");
            if (shown_b.image != nullptr) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
        CHECK(shown_b.image != nullptr);
        CHECK(shown_b.frame == 0);
        CHECK(elapsed_ms < 250);
        video::set_real_time(world, false);
    }
    {
        std::vector<EbmlBytes> slow_blocks;
        slow_blocks.reserve(10);
        for (int i = 0; i < 10; ++i) {
            slow_blocks.push_back(
                ebml_block(1, static_cast<std::int16_t>(i * 100), 0x80, f0.value()));
        }
        const EbmlBytes slow_bytes =
            ebml_cued_file(tracks, 1000.0, {{0, ebml_cluster(0, slow_blocks)}});
        const EbmlBytes fast_bytes =
            ebml_cued_file(tracks, 200.0,
                           {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                                 ebml_block(1, 100, 0x80, f1.value())})}});
        auto slow_opens = std::make_shared<std::atomic<int>>(0);
        const auto idx_stats = std::make_shared<ReadStats>();
        idx_stats->delay_ms.store(50);
        idx_stats->delay_min_read_size.store(0);
        const auto fast_stats = std::make_shared<ReadStats>();

        asset::FileSource custom_src;
        custom_src.open =
            [slow_bytes, fast_bytes, slow_opens, idx_stats,
             fast_stats](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "slow_idx.mkv") {
                const int open_num = slow_opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 2) {
                    return make_counting_stream(slow_bytes, idx_stats);
                }
                return make_counting_stream(slow_bytes, nullptr);
            }
            if (path == "fast_idx.mkv") {
                return make_counting_stream(fast_bytes, fast_stats);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        custom_src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(custom_src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto ea = world.create("slow_tv");
        const auto eb = world.create("fast_tv");
        REQUIRE(ea);
        REQUIRE(eb);
        auto& va = world.ecs().emplace<world::Video>(ea.value());
        va.stream = "slow_idx.mkv";
        va.playing = true;
        va.stream_position = 0.0;
        auto& vb = world.ecs().emplace<world::Video>(eb.value());
        vb.stream = "fast_idx.mkv";
        vb.playing = true;
        vb.stream_position = 0.0;

        const auto t0 = std::chrono::steady_clock::now();
        video::Shown shown_b;
        for (int attempt = 0; attempt < 40; ++attempt) {
            world.step(0.0);
            shown_b = video::shown(world, "fast_tv");
            if (shown_b.image != nullptr) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
        CHECK(shown_b.image != nullptr);
        CHECK(shown_b.frame == 0);
        CHECK(elapsed_ms < 250);
        video::set_real_time(world, false);
        CHECK(slow_opens->load() >= 2);
        CHECK(idx_stats->read_calls.load() > 0);
    }
}

TEST_CASE("video: IVF seek_time propagates malformed non-increasing PTS (I1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1);
    REQUIRE(f2);
    const auto bad_ivf =
        make_ivf_with_pts(32, 16, 10, 1, 3, {f0.value(), f1.value(), f2.value()}, {10, 13, 12});
    CHECK_FALSE(video::read_ivf(bad_ivf));
    const auto stats = std::make_shared<ReadStats>();
    const video::VideoFile streamed = make_counted_stream_file(bad_ivf, "bad_pts.ivf", stats);
    auto dm = video::DemuxStream::open(streamed);
    REQUIRE(dm);
    const auto res = dm.value()->seek_time(1.0);
    CHECK_FALSE(res);

    const auto partial_stats = std::make_shared<ReadStats>();
    const video::VideoFile partial_bad =
        make_counted_stream_file(bad_ivf, "partial_bad.ivf", partial_stats);
    CHECK(partial_bad.frame_at(0.0) == 0);
    const std::size_t before_bytes = partial_bad.index_bytes();
    CHECK(partial_bad.total_frames() == 0);
    CHECK(partial_bad.index_bytes() < before_bytes);
}

TEST_CASE("video: Matroska 1ns tick scale and tied PTS match reference selection (I3)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1);
    REQUIRE(f2);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    {
        const EbmlBytes info =
            ebml_elem(0x1549A966, ebml_join({ebml_uint(0x2AD7B1, 1), ebml_f64(0x4489, 2e9)}));
        const EbmlBytes tracks_elem = ebml_elem(0x1654AE6B, tracks);
        const EbmlBytes c0 = ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value())});
        const EbmlBytes c1 = ebml_cluster(1001000000ULL, {ebml_block(1, 0, 0x80, f1.value())});
        const EbmlBytes seg = ebml_elem(0x18538067, ebml_join({info, tracks_elem, c0, c1}));
        const EbmlBytes mkv = ebml_join({ebml_header(), seg});

        const auto mem = video::read_matroska(mkv);
        REQUIRE(mem);
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile streamed = make_counted_stream_file(mkv, "ns.mkv", stats);
        const double t1 = streamed.frame_time(1);
        CHECK(t1 == doctest::Approx(mem.value().frame_time(1)).epsilon(1e-12));
        auto dm = video::DemuxStream::open(streamed);
        REQUIRE(dm);
        REQUIRE(dm.value()->seek_time(t1));
        video::DemuxPacket pkt;
        auto got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
        REQUIRE(got);
        REQUIRE(got.value());
        CHECK(pkt.video_frame_index == 1);
    }

    {
        const EbmlBytes tied_c = ebml_cluster(
            0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 0, 0x80, f1.value()),
                ebml_block(1, 0, 0x80, f2.value()), ebml_block(1, 50, 0x80, f0.value())});
        const EbmlBytes tied_mkv = ebml_cued_file(tracks, 0.0, {{0, tied_c}});
        const auto mem = video::read_matroska(tied_mkv);
        REQUIRE(mem);
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile streamed = make_counted_stream_file(tied_mkv, "tied.mkv", stats);
        const std::size_t cold = streamed.frame_at(0.0);
        const std::size_t ref = mem.value().frame_at(0.0);
        CHECK(ref == 2);
        CHECK(cold == 2);
        CHECK(streamed.total_frames() == 4);
        CHECK(streamed.frame_at(0.0) == 2);
        auto dm = video::DemuxStream::open(streamed);
        REQUIRE(dm);
        REQUIRE(dm.value()->seek_time(0.0));
        video::DemuxPacket pkt;
        auto got = dm.value()->read_next_packet(pkt, video::PacketFilter::VideoOnly);
        REQUIRE(got);
        REQUIRE(got.value());
        CHECK(pkt.video_frame_index == 2);
    }
}

TEST_CASE("video: direct seek_time validates decreasing PTS and optional metadata propagates "
          "reader failures (I5)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    {
        const EbmlBytes bad_c = ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                                 ebml_block(1, 10, 0x80, f1.value()),
                                                 ebml_block(1, 5, 0x80, f0.value())});
        const EbmlBytes bad_mkv = ebml_cued_file(tracks, 0.0, {{0, bad_c}});
        CHECK_FALSE(video::read_matroska(bad_mkv));
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile streamed =
            make_counted_stream_file(bad_mkv, "bad_direct.mkv", stats);
        auto dm = video::DemuxStream::open(streamed);
        REQUIRE(dm);
        CHECK_FALSE(dm.value()->seek_time(0.020));
    }

    {
        const EbmlBytes c0 = ebml_cluster(
            0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 10, 0x80, f1.value())});
        const EbmlBytes c1 = ebml_cluster(5, {ebml_block(1, 0, 0x80, f0.value())});
        const EbmlBytes bad_cross = ebml_cued_file(tracks, 0.0, {{0, c0}, {5, c1}});
        CHECK_FALSE(video::read_matroska(bad_cross));
        const auto stats = std::make_shared<ReadStats>();
        const video::VideoFile streamed =
            make_counted_stream_file(bad_cross, "bad_cross.mkv", stats);
        auto dm = video::DemuxStream::open(streamed);
        REQUIRE(dm);
        CHECK_FALSE(dm.value()->seek_time(0.020));
    }

    {
        const EbmlBytes info = ebml_elem(0x1549A966, ebml_uint(0x2AD7B1, 1000000));
        const EbmlBytes tracks_elem = ebml_elem(0x1654AE6B, tracks);
        const EbmlBytes c0 = ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value())});
        const EbmlBytes seek_head = ebml_elem(
            0x114D9B74,
            ebml_elem(0x4DBB, ebml_join({ebml_uint(0x53AB, 0x1C53BB6B), ebml_uint(0x53AC, 0)})));
        const EbmlBytes cues = ebml_elem(
            0x1C53BB6B,
            ebml_elem(
                0xBB,
                ebml_join({ebml_uint(0xB3, 0),
                           ebml_elem(0xB7, ebml_join({ebml_uint(0xF7, 1), ebml_uint(0xF1, 0)}))})));
        const EbmlBytes pad_void = ebml_elem(0xEC, EbmlBytes(128, 0x00));
        const EbmlBytes seg_body = ebml_join({seek_head, info, tracks_elem, c0, pad_void, cues});
        const EbmlBytes seg = ebml_elem(0x18538067, seg_body);
        const EbmlBytes hdr = ebml_header();
        const EbmlBytes full = ebml_join({hdr, seg});
        const std::uint64_t seg_data =
            hdr.size() + ebml_id(0x18538067).size() + ebml_size(seg_body.size()).size();

        const auto sh_stats = std::make_shared<ReadStats>();
        sh_stats->fail_range_start.store(seg_data + 4);
        sh_stats->fail_range_end.store(seg_data + seek_head.size());
        sh_stats->fail_range_enabled.store(true);
        auto sh_s = make_counting_stream(full, sh_stats);
        REQUIRE(sh_s);
        auto sh_res = video::probe_stream(std::move(sh_s).value(), "sh_io.mkv");
        CHECK_FALSE(sh_res);
        if (!sh_res) {
            CHECK(sh_res.error().code == ErrorCode::PlatformFailure);
        }

        const std::uint64_t cues_start = seg_data + seek_head.size() + info.size() +
                                         tracks_elem.size() + c0.size() + pad_void.size();
        const auto cues_stats = std::make_shared<ReadStats>();
        cues_stats->fail_range_start.store(cues_start);
        cues_stats->fail_range_end.store(full.size());
        cues_stats->fail_range_enabled.store(true);
        auto cues_s = make_counting_stream(full, cues_stats);
        REQUIRE(cues_s);
        auto cues_res = video::probe_stream(std::move(cues_s).value(), "cues_io.mkv");
        CHECK_FALSE(cues_res);
        if (!cues_res) {
            CHECK(cues_res.error().code == ErrorCode::PlatformFailure);
        }
    }
}

TEST_CASE("video: DemuxStream index_bytes counts retained Cues and metadata (I9)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    REQUIRE(f0);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);
    std::vector<std::pair<std::uint64_t, EbmlBytes>> clusters;
    clusters.reserve(1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        clusters.emplace_back(
            static_cast<std::uint64_t>(i * 10),
            ebml_cluster(static_cast<std::uint64_t>(i * 10), {ebml_block(1, 0, 0x80, f0.value())}));
    }
    const EbmlBytes big_cued = ebml_cued_file(tracks, 10000.0, clusters);
    const auto stats = std::make_shared<ReadStats>();
    const video::VideoFile streamed = make_counted_stream_file(big_cued, "cues1000.mkv", stats);
    auto dm = video::DemuxStream::open(streamed);
    REQUIRE(dm);
    CHECK(dm.value()->header().cues.size() == 1000);
    CHECK(dm.value()->index_bytes() >= 16384);

    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f1);
    const EbmlBytes bad_c =
        ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()), ebml_block(1, 10, 0x80, f1.value()),
                         ebml_block(1, 5, 0x80, f0.value())});
    const EbmlBytes bad_mkv = ebml_cued_file(tracks, 0.0, {{0, bad_c}});
    const auto bad_stats = std::make_shared<ReadStats>();
    const video::VideoFile bad_stream = make_counted_stream_file(bad_mkv, "bad_i9.mkv", bad_stats);
    CHECK(bad_stream.frame_at(0.0) == 0);
    const std::size_t before_bytes = bad_stream.index_bytes();
    CHECK(bad_stream.total_frames() == 0);
    CHECK(bad_stream.index_bytes() < before_bytes);
}

TEST_CASE("video: advancing clock with looping completes cold Matroska scan without reopen thrash "
          "(C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> slow_blocks;
    slow_blocks.reserve(11);
    for (int i = 0; i < 10; ++i) {
        slow_blocks.push_back(ebml_block(1, static_cast<std::int16_t>(i * 100), 0x80,
                                         (i % 2 == 0) ? f0.value() : f1.value()));
        if (i == 0) {
            slow_blocks.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
        }
    }
    const EbmlBytes slow_bytes =
        ebml_cued_file(tracks, 1000.0, {{0, ebml_cluster(0, slow_blocks)}});
    const EbmlBytes fast_bytes =
        ebml_cued_file(tracks, 200.0,
                       {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                             ebml_block(1, 100, 0x80, f1.value())})}});

    auto run_case = [&](bool with_fast_player, std::uint32_t cold_delay_ms) {
        auto slow_opens = std::make_shared<std::atomic<int>>(0);
        auto cold_opens = std::make_shared<std::atomic<int>>(0);
        auto covered = std::make_shared<std::atomic<bool>>(false);
        const auto slow_stats = std::make_shared<ReadStats>();
        slow_stats->delay_ms.store(cold_delay_ms, std::memory_order_relaxed);
        const auto fast_stats = std::make_shared<ReadStats>();

        asset::FileSource custom_src;
        custom_src.open =
            [slow_bytes, fast_bytes, slow_opens, cold_opens, covered, slow_stats,
             fast_stats](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "slow_loop.mkv") {
                const int open_num = slow_opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (!covered->load(std::memory_order_acquire)) {
                    cold_opens->fetch_add(1, std::memory_order_relaxed);
                    if (open_num >= 2) {
                        return make_counting_stream(slow_bytes, slow_stats);
                    }
                }
                return make_counting_stream(slow_bytes, nullptr);
            }
            if (path == "fast_loop.mkv") {
                return make_counting_stream(fast_bytes, fast_stats);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        custom_src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(custom_src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto ea = world.create("slow_tv");
        REQUIRE(ea);
        auto& va = world.ecs().emplace<world::Video>(ea.value());
        va.stream = "slow_loop.mkv";
        va.playing = true;
        va.loop = true;
        va.stream_position = 0.0;

        if (with_fast_player) {
            const auto eb = world.create("fast_tv");
            REQUIRE(eb);
            auto& vb = world.ecs().emplace<world::Video>(eb.value());
            vb.stream = "fast_loop.mkv";
            vb.playing = true;
            vb.loop = true;
            vb.stream_position = 0.0;
        }

        int slow_first_tick = -1;
        int fast_first_tick = -1;
        bool saw_wrap_after_image = false;
        bool saw_image_after_wrap = false;
        double prev_pos = 0.0;
        std::size_t frame_after_wrap = 0;
        std::uint64_t version_at_wrap = 0;
        std::uint64_t version_after_wrap = 0;

        for (int tick = 0; tick < 350; ++tick) {
            world.step(0.020);
            const auto playing_slow = video::playing(world, "slow_tv");
            if (!covered->load(std::memory_order_relaxed) && playing_slow.file &&
                playing_slow.file->try_frame_at_cached(0.0).has_value()) {
                covered->store(true, std::memory_order_release);
                slow_stats->delay_ms.store(0, std::memory_order_relaxed);
            }
            const double cur_pos = world.ecs().get<world::Video>(ea.value()).stream_position;
            const video::Shown sa = video::shown(world, "slow_tv");
            if (sa.image != nullptr && slow_first_tick < 0) {
                slow_first_tick = tick;
            }
            if (slow_first_tick >= 0 && !saw_wrap_after_image && cur_pos < prev_pos) {
                saw_wrap_after_image = true;
                version_at_wrap = sa.version;
            }
            if (saw_wrap_after_image && sa.image != nullptr && cur_pos >= 0.15 && cur_pos < 0.85 &&
                sa.version > version_at_wrap && sa.frame >= 1 && sa.frame < 9) {
                saw_image_after_wrap = true;
                frame_after_wrap = sa.frame;
                version_after_wrap = sa.version;
            }
            prev_pos = cur_pos;

            if (with_fast_player) {
                const video::Shown sb = video::shown(world, "fast_tv");
                if (sb.image != nullptr && fast_first_tick < 0) {
                    fast_first_tick = tick;
                }
            }
            if (saw_image_after_wrap && (!with_fast_player || fast_first_tick >= 0)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        const auto final_playing = video::playing(world, "slow_tv");
        CHECK(slow_first_tick >= 0);
        CHECK(cold_opens->load() <= (with_fast_player ? 4 : 3));
        CHECK(slow_opens->load() <= (with_fast_player ? 16 : 3));
        CHECK(final_playing.file != nullptr);
        if (final_playing.file) {
            CHECK(final_playing.file->try_frame_at_cached(0.0).has_value());
        }
        CHECK(saw_wrap_after_image);
        CHECK(saw_image_after_wrap);
        CHECK(version_after_wrap > version_at_wrap);
        CHECK(frame_after_wrap >= 1);
        CHECK(frame_after_wrap < 9);
        if (with_fast_player) {
            CHECK(fast_first_tick >= 0);
            CHECK(fast_first_tick < 20);
        }
        video::set_real_time(world, false);
    };

    run_case(false, 100);
    run_case(true, 60);
}

TEST_CASE("video: cached discontinuity cancels obsolete distant scan promptly (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    REQUIRE(f0);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> items;
    items.reserve(384);
    for (int i = 0; i < 192; ++i) {
        items.push_back(ebml_block(1, static_cast<std::int16_t>(i * 10), 0x80, f0.value()));
        items.push_back(ebml_elem(0xEC, EbmlBytes(256, 0x00)));
    }
    const EbmlBytes padded_mkv = ebml_cued_file(tracks, 1920.0, {{0, ebml_cluster(0, items)}});

    enum class DiscontinuityMode : std::uint8_t { ExplicitSeek, LoopWrap, AudioClockBackward };
    auto run_mode = [&](DiscontinuityMode mode) {
        auto opens = std::make_shared<std::atomic<int>>(0);
        const auto scan_stats = std::make_shared<ReadStats>();
        scan_stats->delay_ms.store(2, std::memory_order_relaxed);
        auto clock_pos = std::make_shared<std::atomic<double>>(1.85);

        asset::FileSource custom_src;
        custom_src.open =
            [padded_mkv, opens,
             scan_stats](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "long_scan.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 2) {
                    return make_counting_stream(padded_mkv, scan_stats);
                }
                return make_counting_stream(padded_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        custom_src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(custom_src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);
        if (mode == DiscontinuityMode::AudioClockBackward) {
            video::set_audio_clock(world, [clock_pos](const video::AudioClockQuery&) {
                return video::AudioClock{.position = clock_pos->load(std::memory_order_acquire),
                                         .active = true,
                                         .paused = false,
                                         .live = true,
                                         .hold = false};
            });
        }

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "long_scan.mkv";
        v.autoplay = false;
        v.playing = true;
        v.loop = true;
        v.stream_position = 1.85;

        bool saw_first_batch = false;
        const auto wait_batch_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < wait_batch_deadline) {
            world.step(0.0);
            const auto p = video::playing(world, "tv");
            if (p.file && p.file->try_frame_at_cached(0.0).has_value()) {
                saw_first_batch = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(saw_first_batch);
        const auto before_playing = video::playing(world, "tv");
        REQUIRE(before_playing.file != nullptr);
        REQUIRE_FALSE(before_playing.file->try_frame_at_cached(1.85).has_value());
        const video::Shown before_shown = video::shown(world, "tv");
        const std::uint64_t version_before = before_shown.version;

        const auto change_at = std::chrono::steady_clock::now();
        if (mode == DiscontinuityMode::ExplicitSeek) {
            world.ecs().get<world::Video>(e.value()).stream_position = 0.0;
            world.step(0.0);
        } else if (mode == DiscontinuityMode::LoopWrap) {
            world.step(0.10);
        } else {
            clock_pos->store(0.0, std::memory_order_release);
            world.step(0.0);
        }

        bool presented = false;
        const auto present_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < present_deadline) {
            const video::Shown s = video::shown(world, "tv");
            if (s.image != nullptr && s.version > version_before) {
                presented = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            world.step(0.0);
        }
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - change_at)
                                    .count();
        const video::Shown after_shown = video::shown(world, "tv");
        const auto after_playing = video::playing(world, "tv");
        CHECK(presented);
        CHECK(elapsed_ms < 100);
        CHECK(after_shown.frame == 0);
        CHECK(after_shown.version > version_before);
        CHECK(after_playing.file != nullptr);
        if (after_playing.file) {
            CHECK_FALSE(after_playing.file->try_frame_at_cached(1.85).has_value());
        }
        video::set_real_time(world, false);
    };

    run_mode(DiscontinuityMode::ExplicitSeek);
    run_mode(DiscontinuityMode::LoopWrap);
    run_mode(DiscontinuityMode::AudioClockBackward);
}

TEST_CASE("video: fast index with slow decoder preserves forward work without reopen thrash (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> items;
    items.reserve(161);
    for (int i = 0; i < 160; ++i) {
        const EbmlBytes& payload = (i % 2 == 0) ? f0.value() : f1.value();
        items.push_back(ebml_block(1, static_cast<std::int16_t>(i * 100), 0x80, payload));
        if (i == 0) {
            items.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
        }
    }
    const EbmlBytes mkv = ebml_cued_file(tracks, 16000.0, {{0, ebml_cluster(0, items)}});

    auto run_schedule = [&](std::uint32_t read_delay_ms, int open_delay_ms, int zero_ticks) {
        auto opens = std::make_shared<std::atomic<int>>(0);
        const auto slow_stats = std::make_shared<ReadStats>();
        slow_stats->delay_ms.store(read_delay_ms, std::memory_order_relaxed);

        asset::FileSource custom_src;
        custom_src.open =
            [mkv, opens, slow_stats, open_delay_ms](
                std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "slow_dec.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num >= 3) {
                    if (open_delay_ms > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(open_delay_ms));
                    }
                    return make_counting_stream(mkv, slow_stats);
                }
                return make_counting_stream(mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        custom_src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(custom_src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "slow_dec.mkv";
        v.autoplay = true;
        v.loop = true;

        int first_image_tick = -1;
        for (int tick = 0; tick < 90; ++tick) {
            const double dt = (tick < zero_ticks) ? 0.0 : 0.020;
            world.step(dt);
            const video::Shown s = video::shown(world, "tv");
            if (s.image != nullptr) {
                first_image_tick = tick;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        const int total_opens = opens->load(std::memory_order_relaxed);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(first_image_tick >= 0);
        CHECK(first_image_tick < 25);
        CHECK(total_opens <= 4);
        CHECK(final_shown.image != nullptr);
        CHECK(final_shown.version >= 1);
        video::set_real_time(world, false);
    };

    run_schedule(40, 0, 3);
    run_schedule(27, 0, 1);
    run_schedule(0, 205, 5);
}

#ifdef SLASH_VIDEO_TEST_HOOKS
TEST_CASE("video: repeating displayed frame preserves lookahead for next frame (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> items;
    items.reserve(161);
    for (int i = 0; i < 160; ++i) {
        const EbmlBytes& payload = (i % 2 == 0) ? f0.value() : f1.value();
        items.push_back(ebml_block(1, static_cast<std::int16_t>(i * 100), 0x80, payload));
        if (i == 0) {
            items.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
        }
    }
    const EbmlBytes mkv = ebml_cued_file(tracks, 16000.0, {{0, ebml_cluster(0, items)}});

    struct LookaheadGate {
        std::mutex mutex;
        std::condition_variable cv;
        int jobs = 0;
        bool release_job2 = false;
        bool release_job3 = false;
        bool timed_out = false;

        void on_job() {
            std::unique_lock<std::mutex> lock(mutex);
            const int job = ++jobs;
            cv.notify_all();
            if (job == 2) {
                if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_job2; })) {
                    timed_out = true;
                }
            } else if (job == 3) {
                if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_job3; })) {
                    timed_out = true;
                }
            }
        }

        bool wait_for_job(int target) {
            std::unique_lock<std::mutex> lock(mutex);
            return cv.wait_for(lock, std::chrono::seconds(5), [&] { return jobs >= target; });
        }

        bool has_timed_out() {
            const std::lock_guard<std::mutex> lock(mutex);
            return timed_out;
        }

        void release_two() {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                release_job2 = true;
            }
            cv.notify_all();
        }

        void release_all() {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                release_job2 = true;
                release_job3 = true;
            }
            cv.notify_all();
        }
    } gate;

    const video::detail::WorkerInFlightHook hook{
        .fn = [](void* ctx) { static_cast<LookaheadGate*>(ctx)->on_job(); },
        .ctx = &gate,
    };
    struct HookGuard {
        LookaheadGate& gate;
        ~HookGuard() noexcept {
            gate.release_all();
            video::detail::set_worker_in_flight_hook_for_testing(nullptr);
        }
    };
    const HookGuard hook_guard{gate};
    video::detail::set_worker_in_flight_hook_for_testing(&hook);

    asset::FileSource custom_src;
    custom_src.open =
        [mkv](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
        if (path == "lookahead.mkv") {
            return make_counting_stream(mkv, nullptr);
        }
        return make_error(ErrorCode::NotFound, "missing");
    };
    custom_src.read = [](std::string_view) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "stream only");
    };
    custom_src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
        return std::nullopt;
    };

    world::ComponentRegistry registry;
    world::register_builtin_components(registry);
    asset::Assets assets(std::move(custom_src));
    world::World world(registry);
    video::install(world, assets);
    video::set_real_time(world, true);

    const auto e = world.create("tv");
    REQUIRE(e);
    auto& v = world.ecs().emplace<world::Video>(e.value());
    v.stream = "lookahead.mkv";
    v.autoplay = true;
    v.loop = false;

    const auto first_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < first_deadline) {
        world.step(0.0);
        if (video::shown(world, "tv").image != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const video::Shown initial = video::shown(world, "tv");
    REQUIRE(initial.image != nullptr);
    CHECK(initial.frame == 0);
    CHECK(initial.version == 1);

    const auto playing_info = video::playing(world, "tv");
    REQUIRE(playing_info.file != nullptr);
    (void)playing_info.file->frame_at(15.9);

    REQUIRE(gate.wait_for_job(2));

    world.step(0.020);
    CHECK(playing_info.file->try_frame_at_cached(0.020) == std::optional<std::size_t>{0});
    const video::Shown mid = video::shown(world, "tv");
    CHECK(mid.frame == 0);
    CHECK(mid.version == 1);

    gate.release_two();
    REQUIRE(gate.wait_for_job(3));

    world.step(0.090);
    CHECK(playing_info.file->try_frame_at_cached(0.110) == std::optional<std::size_t>{1});
    const video::Shown next = video::shown(world, "tv");
    CHECK(next.image != nullptr);
    CHECK(next.frame == 1);
    CHECK(next.version > initial.version);

    gate.release_all();
    video::set_real_time(world, false);
    CHECK_FALSE(gate.has_timed_out());
}

TEST_CASE("video: transient decoder open failure recovers with bounded retries (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    REQUIRE(f0);
    REQUIRE(f1);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> full_items;
    full_items.reserve(161);
    for (int i = 0; i < 160; ++i) {
        const EbmlBytes& payload = (i % 2 == 0) ? f0.value() : f1.value();
        full_items.push_back(ebml_block(1, static_cast<std::int16_t>(i * 100), 0x80, payload));
        if (i == 0) {
            full_items.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
        }
    }
    const EbmlBytes full_mkv = ebml_cued_file(tracks, 16000.0, {{0, ebml_cluster(0, full_items)}});

    std::vector<EbmlBytes> one_items;
    one_items.push_back(ebml_block(1, 0, 0x80, f0.value()));
    one_items.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
    const EbmlBytes one_mkv = ebml_cued_file(tracks, 16000.0, {{0, ebml_cluster(0, one_items)}});

    {
        struct FirstJobGate {
            std::mutex mutex;
            std::condition_variable cv;
            int jobs = 0;
            bool release_job1 = false;
            bool timed_out = false;

            void on_job() {
                std::unique_lock<std::mutex> lock(mutex);
                const int job = ++jobs;
                cv.notify_all();
                if (job == 1) {
                    if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_job1; })) {
                        timed_out = true;
                    }
                }
            }

            bool wait_for_job(int target) {
                std::unique_lock<std::mutex> lock(mutex);
                return cv.wait_for(lock, std::chrono::seconds(5), [&] { return jobs >= target; });
            }

            void release() {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    release_job1 = true;
                }
                cv.notify_all();
            }

            bool has_timed_out() {
                const std::lock_guard<std::mutex> lock(mutex);
                return timed_out;
            }
        } gate;

        const video::detail::WorkerInFlightHook hook{
            .fn = [](void* ctx) { static_cast<FirstJobGate*>(ctx)->on_job(); },
            .ctx = &gate,
        };
        struct HookGuard {
            FirstJobGate& gate;
            ~HookGuard() noexcept {
                gate.release();
                video::detail::set_worker_in_flight_hook_for_testing(nullptr);
            }
        };
        const HookGuard hook_guard{gate};
        video::detail::set_worker_in_flight_hook_for_testing(&hook);

        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [full_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "transient_paused.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 3) {
                    return make_error(ErrorCode::PlatformFailure, "transient open error");
                }
                return make_counting_stream(full_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "transient_paused.mkv";
        v.autoplay = true;
        v.loop = false;

        world.step(0.0);
        REQUIRE(gate.wait_for_job(1));
        const auto playing_info = video::playing(world, "tv");
        REQUIRE(playing_info.file != nullptr);
        CHECK(playing_info.file->frame_at(15.9) == 159);
        CHECK(opens->load(std::memory_order_relaxed) == 2);

        world.ecs().get<world::Video>(e.value()).paused = true;
        world.ecs().get<world::Video>(e.value()).stream_position = 0.210;
        world.step(0.0);
        gate.release();

        bool saw_error = false;
        bool recovered = false;
        for (int i = 0; i < 64; ++i) {
            world.step(0.020);
            const video::Shown s = video::shown(world, "tv");
            if (!s.error.empty()) {
                saw_error = true;
            }
            if (s.image != nullptr && s.frame == 2 && s.error.empty()) {
                recovered = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(saw_error);
        CHECK(recovered);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image != nullptr);
        CHECK(final_shown.frame == 2);
        CHECK(final_shown.version >= 1);
        CHECK(final_shown.error.empty());
        video::set_real_time(world, false);
        CHECK_FALSE(gate.has_timed_out());
    }

    {
        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [one_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "transient_active.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 3) {
                    return make_error(ErrorCode::PlatformFailure, "transient open error");
                }
                return make_counting_stream(one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "transient_active.mkv";
        v.autoplay = true;
        v.loop = false;

        bool saw_error = false;
        bool recovered = false;
        for (int i = 0; i < 64; ++i) {
            world.step(0.020);
            const video::Shown s = video::shown(world, "tv");
            if (!s.error.empty()) {
                saw_error = true;
            }
            if (s.image != nullptr && s.frame == 0 && s.error.empty()) {
                recovered = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(saw_error);
        CHECK(recovered);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image != nullptr);
        CHECK(final_shown.frame == 0);
        CHECK(final_shown.version >= 1);
        CHECK(final_shown.error.empty());
        video::set_real_time(world, false);
    }

    {
        std::vector<EbmlBytes> multi_items;
        multi_items.push_back(ebml_block(1, 0, 0x80, f0.value()));
        multi_items.push_back(ebml_elem(0xEC, EbmlBytes(1024, 0x00)));
        multi_items.push_back(ebml_block(1, 12000, 0x80, f1.value()));
        multi_items.push_back(ebml_block(1, 13000, 0x80, f0.value()));
        multi_items.push_back(ebml_block(1, 14000, 0x80, f1.value()));
        const EbmlBytes multi_mkv =
            ebml_cued_file(tracks, 16000.0, {{0, ebml_cluster(0, multi_items)}});

        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [multi_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "transient_multi.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 3) {
                    return make_error(ErrorCode::PlatformFailure, "transient open error");
                }
                return make_counting_stream(multi_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "transient_multi.mkv";
        v.autoplay = true;
        v.loop = false;

        bool saw_error = false;
        bool recovered = false;
        for (int i = 0; i < 64; ++i) {
            world.step(0.020);
            const video::Shown s = video::shown(world, "tv");
            if (!s.error.empty()) {
                saw_error = true;
            }
            if (s.image != nullptr && s.frame == 0 && s.error.empty()) {
                recovered = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(saw_error);
        CHECK(recovered);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image != nullptr);
        CHECK(final_shown.frame == 0);
        CHECK(final_shown.version >= 1);
        CHECK(final_shown.error.empty());
        CHECK(world.ecs().get<world::Video>(e.value()).stream_position < 12.0);
        video::set_real_time(world, false);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [short_one_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "permanent_fail.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num >= 3) {
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "permanent_fail.mkv";
        v.autoplay = true;
        v.loop = false;

        for (int i = 0; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK_FALSE(world.ecs().get<world::Video>(e.value()).playing);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image == nullptr);
        CHECK_FALSE(final_shown.error.empty());
        video::set_real_time(world, false);
        CHECK(opens->load(std::memory_order_relaxed) <= 5);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [short_one_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "permanent_fail_contended.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num >= 3) {
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "permanent_fail_contended.mkv";
        v.autoplay = true;
        v.loop = false;

        for (int i = 0; i < 20; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto p_before = video::playing(world, "tv");
        REQUIRE(p_before.file != nullptr);
        REQUIRE(p_before.file->try_frame_at_cached(0.400) == std::optional<std::size_t>{0});
        REQUIRE(world.ecs().get<world::Video>(e.value()).playing);
        REQUIRE(opens->load(std::memory_order_relaxed) == 5);

        std::mutex hold_mutex;
        std::condition_variable hold_cv;
        bool locked = false;
        bool release_hold = false;
        std::thread holder([&] {
            auto idx_lock = video::detail::lock_stream_index_for_testing(*p_before.file);
            {
                const std::lock_guard<std::mutex> lock(hold_mutex);
                locked = true;
            }
            hold_cv.notify_all();
            std::unique_lock<std::mutex> lock(hold_mutex);
            hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_hold; });
        });
        struct HolderGuard {
            std::mutex& mutex;
            std::condition_variable& cv;
            bool& release;
            std::thread& thread;
            ~HolderGuard() noexcept {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    release = true;
                }
                cv.notify_all();
                if (thread.joinable()) {
                    thread.join();
                }
            }
        };
        {
            const HolderGuard guard{hold_mutex, hold_cv, release_hold, holder};
            {
                std::unique_lock<std::mutex> lock(hold_mutex);
                REQUIRE(hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return locked; }));
            }
            REQUIRE_FALSE(p_before.file->try_frame_at_cached(0.400).has_value());
            world.step(0.020);
        }

        CHECK(p_before.file->frame_at(0.400) == 0);
        CHECK_FALSE(world.ecs().get<world::Video>(e.value()).playing);
        for (int i = 21; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        video::set_real_time(world, false);
        CHECK(p_before.file->try_frame_at_cached(0.400) == std::optional<std::size_t>{0});
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image == nullptr);
        CHECK_FALSE(final_shown.error.empty());
        CHECK(opens->load(std::memory_order_relaxed) == 5);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        auto release_open5 = std::make_shared<std::atomic<bool>>(false);
        asset::FileSource src;
        src.open = [short_one_mkv, opens, release_open5](
                       std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "permanent_fail_queued.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 5) {
                    const auto deadline =
                        std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (!release_open5->load(std::memory_order_acquire) &&
                           std::chrono::steady_clock::now() < deadline) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                if (open_num >= 3) {
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        struct Open5Guard {
            std::shared_ptr<std::atomic<bool>> flag;
            ~Open5Guard() noexcept { flag->store(true, std::memory_order_release); }
        };
        const Open5Guard open5_guard{release_open5};

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "permanent_fail_queued.mkv";
        v.autoplay = true;
        v.loop = false;

        for (int i = 0; i < 20; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto p_before = video::playing(world, "tv");
        REQUIRE(p_before.file != nullptr);
        REQUIRE(opens->load(std::memory_order_relaxed) == 5);
        REQUIRE(world.ecs().get<world::Video>(e.value()).playing);

        release_open5->store(true, std::memory_order_release);
        const auto queue_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        std::size_t queued = 0;
        while (std::chrono::steady_clock::now() < queue_deadline) {
            for (const auto& entry : world.memory()) {
                if (entry.name == "video") {
                    const auto it = entry.counts.find("queued");
                    queued = it != entry.counts.end() ? static_cast<std::size_t>(it->second) : 0;
                    break;
                }
            }
            if (queued >= 1) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(queued == 1);
        REQUIRE(p_before.file->try_frame_at_cached(0.400) == std::optional<std::size_t>{0});

        std::mutex hold_mutex;
        std::condition_variable hold_cv;
        bool locked = false;
        bool release_hold = false;
        std::thread holder([&] {
            auto idx_lock = video::detail::lock_stream_index_for_testing(*p_before.file);
            {
                const std::lock_guard<std::mutex> lock(hold_mutex);
                locked = true;
            }
            hold_cv.notify_all();
            std::unique_lock<std::mutex> lock(hold_mutex);
            hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_hold; });
        });
        struct HolderGuard {
            std::mutex& mutex;
            std::condition_variable& cv;
            bool& release;
            std::thread& thread;
            ~HolderGuard() noexcept {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    release = true;
                }
                cv.notify_all();
                if (thread.joinable()) {
                    thread.join();
                }
            }
        };
        {
            const HolderGuard guard{hold_mutex, hold_cv, release_hold, holder};
            {
                std::unique_lock<std::mutex> lock(hold_mutex);
                REQUIRE(hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return locked; }));
            }
            REQUIRE_FALSE(p_before.file->try_frame_at_cached(0.400).has_value());
            world.step(0.020);
        }

        CHECK_FALSE(world.ecs().get<world::Video>(e.value()).playing);
        for (int i = 21; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        video::set_real_time(world, false);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image == nullptr);
        CHECK_FALSE(final_shown.error.empty());
        CHECK(opens->load(std::memory_order_relaxed) == 5);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        asset::FileSource src;
        src.open = [short_one_mkv,
                    opens](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "permanent_fail_repeated.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num >= 3) {
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "permanent_fail_repeated.mkv";
        v.autoplay = true;
        v.loop = false;

        const auto err_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < err_deadline) {
            world.step(0.0);
            if (!video::shown(world, "tv").error.empty()) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE_FALSE(video::shown(world, "tv").error.empty());
        const auto p_file = video::playing(world, "tv").file;
        REQUIRE(p_file != nullptr);

        for (int miss = 0; miss < 6; ++miss) {
            std::mutex hold_mutex;
            std::condition_variable hold_cv;
            bool locked = false;
            bool release_hold = false;
            std::thread holder([&] {
                auto idx_lock = video::detail::lock_stream_index_for_testing(*p_file);
                {
                    const std::lock_guard<std::mutex> lock(hold_mutex);
                    locked = true;
                }
                hold_cv.notify_all();
                std::unique_lock<std::mutex> lock(hold_mutex);
                hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_hold; });
            });
            {
                struct HolderGuard {
                    std::mutex& mutex;
                    std::condition_variable& cv;
                    bool& release;
                    std::thread& thread;
                    ~HolderGuard() noexcept {
                        {
                            const std::lock_guard<std::mutex> lock(mutex);
                            release = true;
                        }
                        cv.notify_all();
                        if (thread.joinable()) {
                            thread.join();
                        }
                    }
                };
                const HolderGuard guard{hold_mutex, hold_cv, release_hold, holder};
                {
                    std::unique_lock<std::mutex> lock(hold_mutex);
                    REQUIRE(
                        hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return locked; }));
                }
                REQUIRE_FALSE(p_file->try_frame_at_cached(0.0).has_value());
                world.step(0.020);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        for (int i = 0; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        video::set_real_time(world, false);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image == nullptr);
        CHECK_FALSE(final_shown.error.empty());
        CHECK(opens->load(std::memory_order_relaxed) <= 5);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        auto release_open5 = std::make_shared<std::atomic<bool>>(false);
        asset::FileSource src;
        src.open = [short_one_mkv, opens, release_open5](
                       std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "permanent_fail_two_misses.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 5) {
                    const auto deadline =
                        std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (!release_open5->load(std::memory_order_acquire) &&
                           std::chrono::steady_clock::now() < deadline) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    return make_error(ErrorCode::PlatformFailure, "distinct open 5 failure");
                }
                if (open_num >= 3) {
                    return make_error(ErrorCode::PlatformFailure, "permanent open error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        struct Open5Guard {
            std::shared_ptr<std::atomic<bool>> flag;
            ~Open5Guard() noexcept { flag->store(true, std::memory_order_release); }
        };
        const Open5Guard open5_guard{release_open5};

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "permanent_fail_two_misses.mkv";
        v.autoplay = true;
        v.loop = false;

        for (int i = 0; i < 19; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto p_before = video::playing(world, "tv");
        REQUIRE(p_before.file != nullptr);
        REQUIRE(opens->load(std::memory_order_relaxed) == 5);
        REQUIRE(world.ecs().get<world::Video>(e.value()).playing);
        REQUIRE_FALSE(video::shown(world, "tv").error.empty());
        REQUIRE(p_before.file->try_frame_at_cached(0.400) == std::optional<std::size_t>{0});

        std::mutex hold_mutex;
        std::condition_variable hold_cv;
        bool locked = false;
        bool release_hold = false;
        std::thread holder([&] {
            auto idx_lock = video::detail::lock_stream_index_for_testing(*p_before.file);
            {
                const std::lock_guard<std::mutex> lock(hold_mutex);
                locked = true;
            }
            hold_cv.notify_all();
            std::unique_lock<std::mutex> lock(hold_mutex);
            hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_hold; });
        });
        {
            struct HolderGuard {
                std::mutex& mutex;
                std::condition_variable& cv;
                bool& release;
                std::thread& thread;
                ~HolderGuard() noexcept {
                    {
                        const std::lock_guard<std::mutex> lock(mutex);
                        release = true;
                    }
                    cv.notify_all();
                    if (thread.joinable()) {
                        thread.join();
                    }
                }
            };
            const HolderGuard guard{hold_mutex, hold_cv, release_hold, holder};
            {
                std::unique_lock<std::mutex> lock(hold_mutex);
                REQUIRE(hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return locked; }));
            }
            REQUIRE_FALSE(p_before.file->try_frame_at_cached(0.400).has_value());
            world.step(0.020);
            REQUIRE(world.ecs().get<world::Video>(e.value()).playing);
            REQUIRE_FALSE(p_before.file->try_frame_at_cached(0.400).has_value());
            world.step(0.020);
            CHECK_FALSE(world.ecs().get<world::Video>(e.value()).playing);
        }

        CHECK(opens->load(std::memory_order_relaxed) == 5);
        release_open5->store(true, std::memory_order_release);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        for (int i = 21; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        video::set_real_time(world, false);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image == nullptr);
        CHECK(final_shown.error.find("distinct open 5 failure") != std::string::npos);
        CHECK(opens->load(std::memory_order_relaxed) == 5);
    }

    {
        const EbmlBytes short_one_mkv =
            ebml_cued_file(tracks, 400.0, {{0, ebml_cluster(0, one_items)}});
        auto opens = std::make_shared<std::atomic<int>>(0);
        auto release_open4 = std::make_shared<std::atomic<bool>>(false);
        asset::FileSource src;
        src.open = [short_one_mkv, opens, release_open4](
                       std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "transient_open4_contended.mkv") {
                const int open_num = opens->fetch_add(1, std::memory_order_relaxed) + 1;
                if (open_num == 3) {
                    return make_error(ErrorCode::PlatformFailure, "transient open 3 error");
                }
                if (open_num == 4) {
                    const auto deadline =
                        std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (!release_open4->load(std::memory_order_acquire) &&
                           std::chrono::steady_clock::now() < deadline) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    return make_error(ErrorCode::PlatformFailure, "transient open 4 error");
                }
                return make_counting_stream(short_one_mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };

        struct Open4Guard {
            std::shared_ptr<std::atomic<bool>> flag;
            ~Open4Guard() noexcept { flag->store(true, std::memory_order_release); }
        };
        const Open4Guard open4_guard{release_open4};

        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(std::move(src));
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "transient_open4_contended.mkv";
        v.autoplay = true;
        v.loop = false;

        for (int i = 0; i < 20; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto p_before = video::playing(world, "tv");
        REQUIRE(p_before.file != nullptr);
        REQUIRE(opens->load(std::memory_order_relaxed) == 4);
        REQUIRE(world.ecs().get<world::Video>(e.value()).playing);
        REQUIRE_FALSE(video::shown(world, "tv").error.empty());
        REQUIRE(p_before.file->try_frame_at_cached(0.400) == std::optional<std::size_t>{0});

        std::mutex hold_mutex;
        std::condition_variable hold_cv;
        bool locked = false;
        bool release_hold = false;
        std::thread holder([&] {
            auto idx_lock = video::detail::lock_stream_index_for_testing(*p_before.file);
            {
                const std::lock_guard<std::mutex> lock(hold_mutex);
                locked = true;
            }
            hold_cv.notify_all();
            std::unique_lock<std::mutex> lock(hold_mutex);
            hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return release_hold; });
        });
        {
            struct HolderGuard {
                std::mutex& mutex;
                std::condition_variable& cv;
                bool& release;
                std::thread& thread;
                ~HolderGuard() noexcept {
                    {
                        const std::lock_guard<std::mutex> lock(mutex);
                        release = true;
                    }
                    cv.notify_all();
                    if (thread.joinable()) {
                        thread.join();
                    }
                }
            };
            const HolderGuard guard{hold_mutex, hold_cv, release_hold, holder};
            {
                std::unique_lock<std::mutex> lock(hold_mutex);
                REQUIRE(hold_cv.wait_for(lock, std::chrono::seconds(5), [&] { return locked; }));
            }
            REQUIRE_FALSE(p_before.file->try_frame_at_cached(0.400).has_value());
            world.step(0.020);
        }

        CHECK(opens->load(std::memory_order_relaxed) == 4);
        release_open4->store(true, std::memory_order_release);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        for (int i = 21; i < 40; ++i) {
            world.step(0.020);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        video::set_real_time(world, false);
        const video::Shown final_shown = video::shown(world, "tv");
        CHECK(final_shown.image != nullptr);
        CHECK(final_shown.frame == 0);
        CHECK(final_shown.version >= 1);
        CHECK(final_shown.error.empty());
        CHECK(opens->load(std::memory_order_relaxed) == 5);
    }
}
#endif

TEST_CASE("video: concurrent scanner wakes waiters on batch publish and prompt cancel (C1)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    REQUIRE(f0);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);

    std::vector<EbmlBytes> items;
    items.reserve(384);
    for (int i = 0; i < 192; ++i) {
        items.push_back(ebml_block(1, static_cast<std::int16_t>(i * 10), 0x80, f0.value()));
        items.push_back(ebml_elem(0xEC, EbmlBytes(256, 0x00)));
    }
    const EbmlBytes padded_mkv = ebml_cued_file(tracks, 1920.0, {{0, ebml_cluster(0, items)}});

    struct JoinGuard {
        std::thread& t;
        ~JoinGuard() {
            if (t.joinable()) {
                t.join();
            }
        }
    };

    {
        const auto stats = std::make_shared<ReadStats>();
        stats->delay_ms.store(2, std::memory_order_relaxed);
        const video::VideoFile streamed =
            make_counted_stream_file(padded_mkv, "padded_cancel.mkv", stats);
        const std::uint64_t probe_reads = stats->read_calls.load(std::memory_order_relaxed);

        std::size_t scanned_total = 0;
        std::thread scanner([&] { scanned_total = streamed.total_frames(); });
        const JoinGuard scanner_guard{scanner};
        const auto setup_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (stats->read_calls.load(std::memory_order_relaxed) < probe_reads + 4 &&
               std::chrono::steady_clock::now() < setup_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(stats->read_calls.load(std::memory_order_relaxed) >= probe_reads + 4);

        std::atomic<std::uint64_t> cancel_gen{0};
        const video::DecodeCancel cancel{.generation = &cancel_gen, .expected = 0};
        Result<void> waiter_res;
        std::chrono::steady_clock::time_point cancel_at;
        std::chrono::steady_clock::time_point waiter_done_at;
        std::thread waiter([&] {
            video::Decoder dec;
            render::Image img;
            waiter_res = dec.decode(streamed, 1, img, cancel);
            waiter_done_at = std::chrono::steady_clock::now();
        });
        const JoinGuard waiter_guard{waiter};
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        cancel_at = std::chrono::steady_clock::now();
        cancel_gen.fetch_add(1, std::memory_order_release);
        waiter.join();

        const auto cancel_wait_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(waiter_done_at - cancel_at)
                .count();
        CHECK_FALSE(waiter_res);
        if (!waiter_res) {
            CHECK(waiter_res.error().code == ErrorCode::Conflict);
        }
        CHECK(cancel_wait_ms < 200);
        scanner.join();
        CHECK(scanned_total == 192);
    }

    {
        const auto stats = std::make_shared<ReadStats>();
        stats->delay_ms.store(2, std::memory_order_relaxed);
        const video::VideoFile streamed =
            make_counted_stream_file(padded_mkv, "padded_batch.mkv", stats);
        const std::uint64_t probe_reads = stats->read_calls.load(std::memory_order_relaxed);

        std::atomic<bool> total_done{false};
        std::size_t scanned_total = 0;
        std::thread scanner([&] {
            scanned_total = streamed.total_frames();
            total_done.store(true, std::memory_order_release);
        });
        const JoinGuard scanner_guard{scanner};
        const auto setup_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (stats->read_calls.load(std::memory_order_relaxed) < probe_reads + 4 &&
               std::chrono::steady_clock::now() < setup_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(stats->read_calls.load(std::memory_order_relaxed) >= probe_reads + 4);

        video::Decoder dec;
        render::Image img;
        const auto waiter_res = dec.decode(streamed, 1, img);
        const bool finished_before_total = !total_done.load(std::memory_order_acquire);
        const bool covered_first_batch = streamed.try_frame_at_cached(0.62).has_value();
        const bool uncovered_next_batch = !streamed.try_frame_at_cached(0.64).has_value();
        CHECK(waiter_res);
        CHECK(finished_before_total);
        CHECK(covered_first_batch);
        CHECK(uncovered_next_batch);
        scanner.join();
        CHECK(scanned_total == 192);
    }
}

TEST_CASE("video: cold idle streamed Matroska players do not spawn workers (I10)") {
    const auto f0 = video::encode_frame(video::to_yuv420(solid_img({255, 0, 0})));
    const auto f1 = video::encode_frame(video::to_yuv420(solid_img({0, 255, 0})));
    const auto f2 = video::encode_frame(video::to_yuv420(solid_img({0, 0, 255})));
    REQUIRE(f0);
    REQUIRE(f1);
    REQUIRE(f2);
    const EbmlBytes tracks = ebml_av1_track(1, 32, 16);
    const EbmlBytes mkv =
        ebml_cued_file(tracks, 300.0,
                       {{0, ebml_cluster(0, {ebml_block(1, 0, 0x80, f0.value()),
                                             ebml_block(1, 100, 0x80, f1.value()),
                                             ebml_block(1, 200, 0x80, f2.value())})}});

    auto world_video_count = [](const world::World& world, std::string_view name) -> std::uint64_t {
        for (const auto& part : world.memory()) {
            if (part.name == "video") {
                const auto it = part.counts.find(std::string(name));
                return it != part.counts.end() ? it->second : 0;
            }
        }
        return 0;
    };

    auto make_source = [&]() {
        asset::FileSource src;
        src.open = [mkv](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (path == "cold_idle.mkv") {
                return make_counting_stream(mkv, nullptr);
            }
            return make_error(ErrorCode::NotFound, "missing");
        };
        src.read = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "stream only");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };
        return src;
    };

    {
        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(make_source());
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("stopped_tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "cold_idle.mkv";
        v.autoplay = false;
        v.playing = false;
        v.paused = false;

        CHECK(world_video_count(world, "workers") == 0);
        for (int i = 0; i < 4; ++i) {
            world.step(0.016);
            CHECK(world_video_count(world, "workers") == 0);
        }
        const video::Shown s = video::shown(world, "stopped_tv");
        REQUIRE(s.image != nullptr);
        CHECK(s.frame == 0);
        video::set_real_time(world, false);
    }

    {
        world::ComponentRegistry registry;
        world::register_builtin_components(registry);
        asset::Assets assets(make_source());
        world::World world(registry);
        video::install(world, assets);
        video::set_real_time(world, true);

        const auto e = world.create("paused_tv");
        REQUIRE(e);
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "cold_idle.mkv";
        v.autoplay = false;
        v.playing = true;
        v.paused = true;

        CHECK(world_video_count(world, "workers") == 0);
        for (int i = 0; i < 4; ++i) {
            world.step(0.016);
            CHECK(world_video_count(world, "workers") == 0);
        }
        const video::Shown s0 = video::shown(world, "paused_tv");
        REQUIRE(s0.image != nullptr);
        CHECK(s0.frame == 0);

        world.ecs().get<world::Video>(e.value()).stream_position = 0.2;
        for (int i = 0; i < 2; ++i) {
            world.step(0.016);
            CHECK(world_video_count(world, "workers") == 0);
        }
        const video::Shown s2 = video::shown(world, "paused_tv");
        REQUIRE(s2.image != nullptr);
        CHECK(s2.frame == 2);
        video::set_real_time(world, false);
    }
}

TEST_CASE("video: CanvasRenderer uses GPU YUV path without CPU to_rgba and matches software") {
    struct MemoryFiles {
        std::map<std::string, std::string> files;

        void write(std::string name, std::string bytes) {
            files[std::move(name)] = std::move(bytes);
        }
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{
                            .modified = 1,
                            .size = it->second.size(),
                        };
                    },
                    .open = {}};
        }
    };

    const render::Image red = image_of(16, 16, [](std::uint32_t x, std::uint32_t) {
        return x < 8 ? std::array<std::uint8_t, 3>{220, 40, 60}
                     : std::array<std::uint8_t, 3>{30, 190, 80};
    });
    const render::Image blue = image_of(24, 8, [](std::uint32_t, std::uint32_t y) {
        return y < 4 ? std::array<std::uint8_t, 3>{40, 80, 230}
                     : std::array<std::uint8_t, 3>{230, 210, 40};
    });
    auto clip_a = video::encode_ivf(std::span<const render::Image>{&red, 1}, 10);
    auto clip_b = video::encode_ivf(std::span<const render::Image>{&blue, 1}, 10);
    REQUIRE_MESSAGE(clip_a.ok(), (clip_a.ok() ? "" : clip_a.error().message));
    REQUIRE_MESSAGE(clip_b.ok(), (clip_b.ok() ? "" : clip_b.error().message));

    const auto make_world = [&](const std::string& bytes, const std::string& name,
                                std::shared_ptr<asset::Assets>& assets_out,
                                std::unique_ptr<world::World>& world_out,
                                std::shared_ptr<world::ComponentRegistry>& reg_out,
                                std::shared_ptr<MemoryFiles>& files_out) {
        files_out = std::make_shared<MemoryFiles>();
        files_out->write(name, bytes);
        assets_out = std::make_shared<asset::Assets>(files_out->source());
        reg_out = std::make_shared<world::ComponentRegistry>();
        world::register_builtin_components(*reg_out);
        world_out = std::make_unique<world::World>(*reg_out);
        video::install(*world_out, *assets_out);
        const auto e = world_out->create("tv");
        REQUIRE(e.ok());
        auto& v = world_out->ecs().emplace<world::Video>(e.value());
        v.stream = name;
        v.autoplay = true;
        auto& tr = world_out->ecs().emplace<world::Transform2D>(e.value());
        tr.position = {12.0F, 8.0F};
        auto& sp = world_out->ecs().emplace<world::Sprite2D>(e.value());
        sp.texture = "video:tv";
        sp.filter = "nearest";
        world_out->step(0.016);
    };

    const std::string bytes_a(reinterpret_cast<const char*>(clip_a.value().data()),
                              clip_a.value().size());
    const std::string bytes_b(reinterpret_cast<const char*>(clip_b.value().data()),
                              clip_b.value().size());

    std::shared_ptr<MemoryFiles> ref_files;
    std::shared_ptr<asset::Assets> ref_assets;
    std::shared_ptr<world::ComponentRegistry> ref_reg;
    std::unique_ptr<world::World> ref_world;
    make_world(bytes_a, "a.ivf", ref_assets, ref_world, ref_reg, ref_files);

    const video::Shown lazy_check = video::shown(*ref_world, "tv", false);
    REQUIRE(lazy_check.has_frame());
    CHECK(lazy_check.yuv != nullptr);
    CHECK(lazy_check.image == nullptr);

    auto soft = render::create_software_device();
    auto soft_target = soft->create_texture(
        {.width = 24, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(soft_target.ok());
    canvas::CanvasRenderer soft_renderer(*soft, *ref_assets);
    canvas::CanvasOptions soft_opts;
    soft_opts.target = soft_target.value();
    soft_opts.texture_filter = render::Filter::Nearest;
    REQUIRE(soft_renderer.draw(*ref_world, soft_opts).ok());
    auto soft_img = soft->read_texture(soft_target.value());
    REQUIRE(soft_img.ok());
    CHECK(video::shown(*ref_world, "tv", false).image != nullptr);

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::Software) {
            continue;
        }
        std::shared_ptr<MemoryFiles> files;
        std::shared_ptr<asset::Assets> assets;
        std::shared_ptr<world::ComponentRegistry> reg;
        std::unique_ptr<world::World> world;
        make_world(bytes_a, "a.ivf", assets, world, reg, files);
        REQUIRE(video::shown(*world, "tv", false).image == nullptr);

        auto target = device->create_texture(
            {.width = 24, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, *assets);
        canvas::CanvasOptions opts;
        opts.target = target.value();
        opts.texture_filter = render::Filter::Nearest;
        REQUIRE(renderer.draw(*world, opts).ok());
        CHECK(renderer.sprites_drawn() == 1);

        if (device->supports(render::TextureFormat::R8)) {
            CHECK(video::shown(*world, "tv", false).image == nullptr);
        }

        auto gpu_img = device->read_texture(target.value());
        REQUIRE(gpu_img.ok());
        CHECK(largest_difference(gpu_img.value(), soft_img.value()) <= 2);

        files->write("b.ivf", bytes_b);
        const auto tv = world->find("tv");
        world->ecs().get<world::Video>(tv).stream = "b.ivf";
        world->ecs().get<world::Video>(tv).stream_position = 0.0;
        world->step(0.016);
        REQUIRE(renderer.draw(*world, opts).ok());
        if (device->supports(render::TextureFormat::R8)) {
            CHECK(video::shown(*world, "tv", false).image == nullptr);
        }
        auto gpu_img_b = device->read_texture(target.value());
        REQUIRE(gpu_img_b.ok());
        const auto px = [&](std::uint32_t x, std::uint32_t y) {
            const std::size_t at = ((std::size_t{y} * 24) + x) * 4;
            return std::array<int, 3>{gpu_img_b.value().pixels[at],
                                      gpu_img_b.value().pixels[at + 1],
                                      gpu_img_b.value().pixels[at + 2]};
        };
        const auto top = px(12, 1);
        const auto bot = px(12, 6);
        CHECK(top[2] > top[0]);
        CHECK(bot[0] > bot[2]);
        device->destroy_texture(target.value());
    }
}

TEST_CASE("video: GPU Polygon2D avoids null CPU image dereference with and without capture") {
    struct MemoryFiles {
        std::map<std::string, std::string> files;
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{.modified = 1, .size = it->second.size()};
                    },
                    .open = {}};
        }
    };

    const render::Image frame = image_of(16, 16, [](std::uint32_t x, std::uint32_t y) {
        return std::array<std::uint8_t, 3>{x < 8 ? std::uint8_t{220} : std::uint8_t{40},
                                           y < 8 ? std::uint8_t{190} : std::uint8_t{60},
                                           std::uint8_t{80}};
    });
    auto clip = video::encode_ivf(std::span<const render::Image>{&frame, 1}, 10);
    REQUIRE(clip.ok());
    const std::string bytes(reinterpret_cast<const char*>(clip.value().data()),
                            clip.value().size());

    const auto make_world = [&](std::shared_ptr<MemoryFiles>& files_out,
                                std::shared_ptr<asset::Assets>& assets_out,
                                std::shared_ptr<world::ComponentRegistry>& reg_out,
                                std::unique_ptr<world::World>& world_out) {
        files_out = std::make_shared<MemoryFiles>();
        files_out->files["poly.ivf"] = bytes;
        assets_out = std::make_shared<asset::Assets>(files_out->source());
        reg_out = std::make_shared<world::ComponentRegistry>();
        world::register_builtin_components(*reg_out);
        world_out = std::make_unique<world::World>(*reg_out);
        video::install(*world_out, *assets_out);
        const auto e = world_out->create("tv");
        REQUIRE(e.ok());
        auto& v = world_out->ecs().emplace<world::Video>(e.value());
        v.stream = "poly.ivf";
        v.autoplay = true;
        world_out->ecs().emplace<world::Transform2D>(e.value());
        auto& poly = world_out->ecs().emplace<world::Polygon2D>(e.value());
        poly.polygon = {{0.0F, 0.0F}, {16.0F, 0.0F}, {16.0F, 16.0F}, {0.0F, 16.0F}};
        poly.texture = "video:tv";
        world_out->step(0.016);
    };

    std::shared_ptr<MemoryFiles> ref_files;
    std::shared_ptr<asset::Assets> ref_assets;
    std::shared_ptr<world::ComponentRegistry> ref_reg;
    std::unique_ptr<world::World> ref_world;
    make_world(ref_files, ref_assets, ref_reg, ref_world);
    auto soft = render::create_software_device();
    auto soft_target = soft->create_texture(
        {.width = 16, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(soft_target.ok());
    canvas::CanvasRenderer soft_renderer(*soft, *ref_assets);
    canvas::CanvasOptions soft_opts;
    soft_opts.target = soft_target.value();
    soft_opts.texture_filter = render::Filter::Nearest;
    REQUIRE(soft_renderer.draw(*ref_world, soft_opts).ok());
    auto soft_img = soft->read_texture(soft_target.value());
    REQUIRE(soft_img.ok());

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::Software) {
            continue;
        }
        for (const bool with_capture : {false, true}) {
            CAPTURE(with_capture);
            std::shared_ptr<MemoryFiles> files;
            std::shared_ptr<asset::Assets> assets;
            std::shared_ptr<world::ComponentRegistry> reg;
            std::unique_ptr<world::World> world;
            make_world(files, assets, reg, world);
            auto target = device->create_texture({.width = 16,
                                                  .height = 16,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            canvas::CanvasRenderer renderer(*device, *assets);
            canvas::FrameContents contents;
            canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.texture_filter = render::Filter::Nearest;
            opts.contents = with_capture ? &contents : nullptr;
            REQUIRE(renderer.draw(*world, opts).ok());
            if (device->supports(render::TextureFormat::R8)) {
                CHECK(video::shown(*world, "tv", false).image == nullptr);
            }
            auto gpu_img = device->read_texture(target.value());
            REQUIRE(gpu_img.ok());
            bool any_nonzero = false;
            for (std::size_t i = 0; i < gpu_img.value().pixels.size(); i += 4) {
                if (gpu_img.value().pixels[i] != 0 || gpu_img.value().pixels[i + 1] != 0 ||
                    gpu_img.value().pixels[i + 2] != 0) {
                    any_nonzero = true;
                    break;
                }
            }
            CHECK(any_nonzero);
            CHECK(largest_difference(gpu_img.value(), soft_img.value()) <= 2);
            device->destroy_texture(target.value());
        }
    }
}

TEST_CASE(
    "video: replacing player on same entity updates cached frame for equal and different sizes") {
    struct MemoryFiles {
        std::map<std::string, std::string> files;
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{.modified = 1, .size = it->second.size()};
                    },
                    .open = {}};
        }
    };

    const render::Image red_16 = image_of(16, 16, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{220, 30, 30};
    });
    const render::Image blue_24x8 = image_of(24, 8, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{30, 60, 230};
    });
    const render::Image green_16 = image_of(16, 16, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{30, 220, 40};
    });
    auto clip_red = video::encode_ivf(std::span<const render::Image>{&red_16, 1}, 10);
    auto clip_blue = video::encode_ivf(std::span<const render::Image>{&blue_24x8, 1}, 10);
    auto clip_green = video::encode_ivf(std::span<const render::Image>{&green_16, 1}, 10);
    REQUIRE(clip_red.ok());
    REQUIRE(clip_blue.ok());
    REQUIRE(clip_green.ok());

    const auto to_str = [](const std::vector<std::uint8_t>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    };
    const auto files = std::make_shared<MemoryFiles>();
    files->files["red.ivf"] = to_str(clip_red.value());
    files->files["blue.ivf"] = to_str(clip_blue.value());
    files->files["green.ivf"] = to_str(clip_green.value());

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        for (const std::string second_clip : {"blue.ivf", "green.ivf"}) {
            CAPTURE(second_clip);
            asset::Assets assets(files->source());
            world::ComponentRegistry reg;
            world::register_builtin_components(reg);
            world::World world(reg);
            video::install(world, assets);
            const auto e = world.create("tv");
            REQUIRE(e.ok());
            auto& tr = world.ecs().emplace<world::Transform2D>(e.value());
            tr.position = {12.0F, 8.0F};
            auto& sp = world.ecs().emplace<world::Sprite2D>(e.value());
            sp.texture = "video:tv";
            sp.filter = "nearest";
            auto& v1 = world.ecs().emplace<world::Video>(e.value());
            v1.stream = "red.ivf";
            v1.autoplay = true;
            world.step(0.016);

            auto target = device->create_texture({.width = 24,
                                                  .height = 16,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            canvas::CanvasRenderer renderer(*device, assets);
            canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.texture_filter = render::Filter::Nearest;
            REQUIRE(renderer.draw(world, opts).ok());
            auto first_img = device->read_texture(target.value());
            REQUIRE(first_img.ok());
            const std::size_t mid = ((std::size_t{8} * 24) + 12) * 4;
            CHECK(first_img.value().pixels[mid] > first_img.value().pixels[mid + 1]);
            CHECK(first_img.value().pixels[mid] > first_img.value().pixels[mid + 2]);

            const std::uint64_t gen1 = video::shown(world, "tv", false).generation;
            world.ecs().remove<world::Video>(e.value());
            world.step(0.016);
            auto& v2 = world.ecs().emplace<world::Video>(e.value());
            v2.stream = second_clip;
            v2.autoplay = true;
            world.step(0.016);
            const std::uint64_t gen2 = video::shown(world, "tv", false).generation;
            CHECK(gen2 > gen1);

            REQUIRE(renderer.draw(world, opts).ok());
            auto second_img = device->read_texture(target.value());
            REQUIRE(second_img.ok());
            if (second_clip == "blue.ivf") {
                CHECK(second_img.value().pixels[mid + 2] > second_img.value().pixels[mid]);
                CHECK(second_img.value().pixels[mid + 2] > second_img.value().pixels[mid + 1]);
            } else {
                CHECK(second_img.value().pixels[mid + 1] > second_img.value().pixels[mid]);
                CHECK(second_img.value().pixels[mid + 1] > second_img.value().pixels[mid + 2]);
            }
            device->destroy_texture(target.value());
        }
    }
}

TEST_CASE(
    "video: CanvasRenderer prunes orphaned video textures on removal, reset, and world swap") {
    struct MemoryFiles {
        std::map<std::string, std::string> files;
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{.modified = 1, .size = it->second.size()};
                    },
                    .open = {}};
        }
    };

    const render::Image red_16 = image_of(16, 16, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{220, 30, 30};
    });
    auto clip_red = video::encode_ivf(std::span<const render::Image>{&red_16, 1}, 10);
    REQUIRE(clip_red.ok());
    const auto files = std::make_shared<MemoryFiles>();
    files->files["red.ivf"] = std::string(reinterpret_cast<const char*>(clip_red.value().data()),
                                          clip_red.value().size());

    const auto add_player = [](world::World& world) {
        const auto e = world.create("tv");
        REQUIRE(e.ok());
        auto& tr = world.ecs().emplace<world::Transform2D>(e.value());
        tr.position = {12.0F, 8.0F};
        auto& sp = world.ecs().emplace<world::Sprite2D>(e.value());
        sp.texture = "video:tv";
        sp.filter = "nearest";
        auto& v = world.ecs().emplace<world::Video>(e.value());
        v.stream = "red.ivf";
        v.autoplay = true;
        return e.value();
    };

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        asset::Assets assets(files->source());
        world::ComponentRegistry reg;
        world::register_builtin_components(reg);
        world::World world(reg);
        video::install(world, assets);

        auto target = device->create_texture(
            {.width = 24, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, assets);
        canvas::CanvasOptions opts;
        opts.target = target.value();
        opts.texture_filter = render::Filter::Nearest;

        REQUIRE(renderer.draw(world, opts).ok());
        const auto base_textures = device->stats().textures;
        const auto base_bytes = device->stats().texture_bytes;

        const auto e1 = add_player(world);
        world.step(0.016);
        REQUIRE(renderer.draw(world, opts).ok());
        CHECK(device->stats().textures > base_textures);
        CHECK(device->stats().texture_bytes > base_bytes);

        world.ecs().remove<world::Video>(e1);
        world.ecs().remove<world::Sprite2D>(e1);
        world.step(0.016);
        REQUIRE(renderer.draw(world, opts).ok());
        CHECK(device->stats().textures == base_textures);
        CHECK(device->stats().texture_bytes == base_bytes);
        world.destroy(e1);

        (void)add_player(world);
        world.step(0.016);
        REQUIRE(renderer.draw(world, opts).ok());
        CHECK(device->stats().textures > base_textures);
        CHECK(device->stats().texture_bytes > base_bytes);

        world.reset_state();
        world.clear();
        REQUIRE(renderer.draw(world, opts).ok());
        CHECK(device->stats().textures == base_textures);
        CHECK(device->stats().texture_bytes == base_bytes);

        (void)add_player(world);
        world.step(0.016);
        REQUIRE(renderer.draw(world, opts).ok());
        CHECK(device->stats().textures > base_textures);
        CHECK(device->stats().texture_bytes > base_bytes);

        world::World other_world(reg);
        video::install(other_world, assets);
        REQUIRE(renderer.draw(other_world, opts).ok());
        CHECK(device->stats().textures == base_textures);
        CHECK(device->stats().texture_bytes == base_bytes);

        device->destroy_texture(target.value());
    }
}

TEST_CASE("video: 3D Surface3D material preserves sRGB filtering and mipmaps on checkerboard") {
    struct MemoryFiles {
        std::map<std::string, std::string> files;
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{.modified = 1, .size = it->second.size()};
                    },
                    .open = {}};
        }
    };

    const auto encode_clip_and_png = [](const render::Image& img) {
        auto clip = video::encode_ivf(std::span<const render::Image>{&img, 1}, 10);
        REQUIRE(clip.ok());
        std::string ivf_bytes(reinterpret_cast<const char*>(clip.value().data()),
                              clip.value().size());
        auto ref_files = std::make_shared<MemoryFiles>();
        ref_files->files["clip.ivf"] = ivf_bytes;
        asset::Assets ref_assets(ref_files->source());
        world::ComponentRegistry ref_reg;
        world::register_builtin_components(ref_reg);
        world::World ref_world(ref_reg);
        video::install(ref_world, ref_assets);
        const auto ref_tv = ref_world.create("tv");
        REQUIRE(ref_tv.ok());
        auto& ref_v = ref_world.ecs().emplace<world::Video>(ref_tv.value());
        ref_v.stream = "clip.ivf";
        ref_v.autoplay = true;
        ref_world.step(0.016);
        const video::Shown decoded = video::shown(ref_world, "tv", true);
        REQUIRE(decoded.image != nullptr);
        auto png = render::encode_png(*decoded.image);
        REQUIRE(png.ok());
        return std::pair{std::move(ivf_bytes), std::move(png.value())};
    };

    struct MaterialCase {
        std::string name;
        std::string ivf_bytes;
        std::string png_bytes;
        float camera_z = 3.0F;
        bool normal_slot = false;
        std::vector<std::string> filters;
    };

    const render::Image checker = image_of(64, 64, [](std::uint32_t x, std::uint32_t y) {
        const bool white = (((x / 2U) + (y / 2U)) & 1U) == 0U;
        const std::uint8_t c = white ? 255 : 0;
        return std::array<std::uint8_t, 3>{c, c, c};
    });
    const render::Image bands = image_of(72, 72, [](std::uint32_t x, std::uint32_t) {
        const bool white = ((x / 8U) & 1U) == 0U;
        const std::uint8_t c = white ? 255 : 0;
        return std::array<std::uint8_t, 3>{c, c, c};
    });
    const render::Image normal_checker = image_of(64, 64, [](std::uint32_t x, std::uint32_t y) {
        const bool hi = (((x / 2U) + (y / 2U)) & 1U) == 0U;
        const std::uint8_t c = hi ? 160 : 150;
        return std::array<std::uint8_t, 3>{c, c, c};
    });

    auto [checker_ivf, checker_png] = encode_clip_and_png(checker);
    auto [bands_ivf, bands_png] = encode_clip_and_png(bands);
    auto [normal_ivf, normal_png] = encode_clip_and_png(normal_checker);

    const std::array<MaterialCase, 3> cases{{
        {.name = "64x64_checker_albedo",
         .ivf_bytes = checker_ivf,
         .png_bytes = checker_png,
         .camera_z = 3.0F,
         .normal_slot = false,
         .filters = {"linear_with_mipmaps", "linear"}},
        {.name = "72x72_bands_odd_mip_albedo",
         .ivf_bytes = bands_ivf,
         .png_bytes = bands_png,
         .camera_z = 36.0F,
         .normal_slot = false,
         .filters = {"linear_with_mipmaps"}},
        {.name = "64x64_checker_normal",
         .ivf_bytes = normal_ivf,
         .png_bytes = normal_png,
         .camera_z = 5.0F,
         .normal_slot = true,
         .filters = {"linear_with_mipmaps"}},
    }};

    const auto render_box = [&](render::RenderDevice& device, const MaterialCase& mc,
                                const std::string& texture_path, const std::string& filter_name,
                                int anisotropy) -> Result<render::Image> {
        auto files = std::make_shared<MemoryFiles>();
        files->files["clip.ivf"] = mc.ivf_bytes;
        files->files["clip.png"] = mc.png_bytes;
        asset::Assets assets(files->source());
        world::ComponentRegistry reg;
        world::register_builtin_components(reg);
        world::World world(reg);
        canvas::install(world, assets);
        video::install(world, assets);
        canvas::Settings settings = canvas::settings(world);
        settings.max_anisotropy = anisotropy;
        canvas::set_settings(world, settings);

        const auto tv = world.create("tv");
        if (!tv.ok()) {
            return tv.error();
        }
        auto& v = world.ecs().emplace<world::Video>(tv.value());
        v.stream = "clip.ivf";
        v.autoplay = true;
        auto& widget = world.ecs().emplace<world::Widget>(tv.value());
        widget.visible = false;

        const auto cam = world.create("cam");
        if (!cam.ok()) {
            return cam.error();
        }
        auto& cam_tr = world.ecs().emplace<world::Transform3D>(cam.value());
        cam_tr.position = {0.0F, 0.0F, mc.camera_z};
        auto& cam_c = world.ecs().emplace<world::Camera3D>(cam.value());
        cam_c.current = true;
        cam_c.fov = 45.0F;

        if (mc.normal_slot) {
            const auto sun = world.create("sun");
            if (!sun.ok()) {
                return sun.error();
            }
            world.ecs().emplace<world::Transform3D>(sun.value());
            auto& light = world.ecs().emplace<world::SunLight3D>(sun.value());
            light.light_energy = 0.35F;
            light.light_specular = 0.0F;
        }

        const auto box = world.create("box");
        if (!box.ok()) {
            return box.error();
        }
        world.ecs().emplace<world::Transform3D>(box.value());
        world.ecs().emplace<world::Model3D>(box.value());
        auto& geom = world.ecs().emplace<world::BoxGeometry>(box.value());
        geom.size = {1.0F, 1.0F, 1.0F};
        auto& surf = world.ecs().emplace<world::Surface3D>(box.value());
        surf.filter = filter_name;
        if (mc.normal_slot) {
            surf.shading = "per_pixel";
            surf.metallic_specular = 0.0F;
            surf.normal_enabled = true;
            surf.normal_texture = texture_path;
        } else {
            surf.shading = "unshaded";
            surf.albedo_texture = texture_path;
        }
        world.step(0.016);

        auto target = device.create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Linear, .render_target = true});
        if (!target.ok()) {
            return target.error();
        }
        canvas::CanvasRenderer renderer(device, assets);
        canvas::FrameContents contents;
        canvas::CanvasOptions opts;
        opts.target = target.value();
        opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        opts.contents = &contents;
        auto drawn = renderer.draw(world, opts);
        if (!drawn.ok()) {
            device.destroy_texture(target.value());
            return drawn.error();
        }
        CHECK(contents.problems.empty());
        CHECK(renderer.meshes_drawn() == 1U);
        CHECK(renderer.controls_drawn() == 0U);
        auto img = device.read_texture(target.value());
        device.destroy_texture(target.value());
        return img;
    };

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        for (const MaterialCase& mc : cases) {
            CAPTURE(mc.name);
            for (const std::string& filter_name : mc.filters) {
                CAPTURE(filter_name);
                for (const int aniso : {1, 8}) {
                    CAPTURE(aniso);
                    auto video_img = render_box(*device, mc, "video:tv", filter_name, aniso);
                    auto png_img = render_box(*device, mc, "clip.png", filter_name, aniso);
                    REQUIRE_MESSAGE(video_img.ok(),
                                    (video_img.ok() ? "" : video_img.error().message));
                    REQUIRE_MESSAGE(png_img.ok(), (png_img.ok() ? "" : png_img.error().message));
                    std::uint8_t min_r = 255;
                    std::uint8_t max_r = 0;
                    for (std::size_t i = 0; i < png_img.value().pixels.size(); i += 4U) {
                        min_r = std::min(min_r, png_img.value().pixels[i]);
                        max_r = std::max(max_r, png_img.value().pixels[i]);
                    }
                    CHECK(min_r < max_r);
                    const int diff = largest_difference(video_img.value(), png_img.value());
                    const std::size_t center = ((std::size_t{32} * 64) + 32) * 4;
                    INFO("center video_r=", int{video_img.value().pixels[center]},
                         " png_r=", int{png_img.value().pixels[center]}, " worst_diff=", diff);
                    CHECK(diff <= 4);
                }
            }
        }
    }
}

TEST_CASE("video: YUV GPU conversion matches video::to_rgba directly across format matrix") {
    constexpr std::array<video::Matrix, 4> kMatrices{
        video::Matrix::Bt709, video::Matrix::Bt601, video::Matrix::Bt2020, video::Matrix::Identity};
    constexpr std::array<std::pair<bool, bool>, 3> kSubsamplings{
        std::pair{true, true}, std::pair{true, false}, std::pair{false, false}};
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 2> kDims{std::pair{7U, 5U},
                                                                           std::pair{8U, 6U}};

    const auto to_render_matrix = [](video::Matrix m) {
        switch (m) {
        case video::Matrix::Bt709:
            return render::YuvMatrix::Bt709;
        case video::Matrix::Bt601:
            return render::YuvMatrix::Bt601;
        case video::Matrix::Bt2020:
            return render::YuvMatrix::Bt2020;
        case video::Matrix::Identity:
            return render::YuvMatrix::Identity;
        }
        return render::YuvMatrix::Bt709;
    };

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        for (const video::Matrix matrix : kMatrices) {
            for (const bool full_range : {false, true}) {
                for (const bool monochrome : {false, true}) {
                    for (const auto& [ss_x, ss_y] : kSubsamplings) {
                        for (const int bits : {8, 10, 12}) {
                            for (const auto& [width, height] : kDims) {
                                const std::size_t bpp = bits > 8 ? 2U : 1U;
                                const int extra = bits - 8;
                                const int max_val = (1 << bits) - 1;
                                const int y_lo = full_range ? 0 : (16 << extra);
                                const int y_hi = full_range ? max_val : (235 << extra);
                                const int c_lo = full_range ? 0 : (16 << extra);
                                const int c_hi = full_range ? max_val : (240 << extra);
                                const std::uint32_t cw = ss_x ? (width + 1U) / 2U : width;
                                const std::uint32_t ch = ss_y ? (height + 1U) / 2U : height;
                                const std::size_t y_stride = (std::size_t{width} * bpp) + 4U;
                                const std::size_t c_stride =
                                    monochrome ? 0U : ((std::size_t{cw} * bpp) + 2U);
                                std::vector<std::uint8_t> y_buf(y_stride * height, 0xA5);
                                std::vector<std::uint8_t> u_buf(c_stride * ch, 0x5A);
                                std::vector<std::uint8_t> v_buf(c_stride * ch, 0x3C);
                                const auto put = [&](std::vector<std::uint8_t>& buf,
                                                     std::size_t stride, std::uint32_t x,
                                                     std::uint32_t y, int val) {
                                    const std::size_t at =
                                        (std::size_t{y} * stride) + (std::size_t{x} * bpp);
                                    if (bpp == 2U) {
                                        const auto v =
                                            static_cast<std::uint16_t>(std::clamp(val, 0, max_val));
                                        buf[at] = static_cast<std::uint8_t>(v & 0xFFU);
                                        buf[at + 1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
                                    } else {
                                        buf[at] =
                                            static_cast<std::uint8_t>(std::clamp(val, 0, 255));
                                    }
                                };
                                for (std::uint32_t y = 0; y < height; ++y) {
                                    for (std::uint32_t x = 0; x < width; ++x) {
                                        const int val =
                                            y_lo + static_cast<int>(
                                                       ((x * 37U + y * 53U) % 101U) *
                                                       static_cast<unsigned>(y_hi - y_lo) / 100U);
                                        put(y_buf, y_stride, x, y, val);
                                    }
                                }
                                if (!monochrome) {
                                    for (std::uint32_t y = 0; y < ch; ++y) {
                                        for (std::uint32_t x = 0; x < cw; ++x) {
                                            const int u_val =
                                                c_lo +
                                                static_cast<int>(
                                                    ((x * 29U + y * 71U) % 101U) *
                                                    static_cast<unsigned>(c_hi - c_lo) / 100U);
                                            const int v_val =
                                                c_lo +
                                                static_cast<int>(
                                                    ((x * 61U + y * 19U) % 101U) *
                                                    static_cast<unsigned>(c_hi - c_lo) / 100U);
                                            put(u_buf, c_stride, x, y, u_val);
                                            put(v_buf, c_stride, x, y, v_val);
                                        }
                                    }
                                }
                                video::YuvPicture pic;
                                pic.width = width;
                                pic.height = height;
                                pic.bits = bits;
                                pic.ss_x = ss_x;
                                pic.ss_y = ss_y;
                                pic.monochrome = monochrome;
                                pic.full_range = full_range;
                                pic.matrix = matrix;
                                pic.planes[0] = y_buf.data();
                                pic.planes[1] = monochrome ? nullptr : u_buf.data();
                                pic.planes[2] = monochrome ? nullptr : v_buf.data();
                                pic.strides[0] = static_cast<std::ptrdiff_t>(y_stride);
                                pic.strides[1] = static_cast<std::ptrdiff_t>(c_stride);
                                render::Image expected;
                                video::to_rgba(pic, expected);

                                render::YuvUpload upload;
                                upload.width = width;
                                upload.height = height;
                                upload.bits = bits;
                                upload.ss_x = ss_x;
                                upload.ss_y = ss_y;
                                upload.monochrome = monochrome;
                                upload.full_range = full_range;
                                upload.matrix = to_render_matrix(matrix);
                                upload.chroma_filter = render::Filter::Nearest;
                                upload.planes[0] = y_buf.data();
                                upload.planes[1] = monochrome ? nullptr : u_buf.data();
                                upload.planes[2] = monochrome ? nullptr : v_buf.data();
                                upload.strides[0] = static_cast<std::ptrdiff_t>(y_stride);
                                upload.strides[1] = static_cast<std::ptrdiff_t>(c_stride);

                                auto target = device->create_texture(
                                    {.width = width, .height = height, .render_target = true});
                                REQUIRE(target.ok());
                                REQUIRE(device->convert_yuv_to_rgba(upload, target.value()).ok());
                                auto got = device->read_texture(target.value());
                                REQUIRE(got.ok());
                                const int diff = largest_difference(got.value(), expected);
                                CHECK(diff <= 1);
                                device->destroy_texture(target.value());
                            }
                        }
                    }
                }
            }
        }
    }
}

#ifdef SLASH_VIDEO_TEST_HOOKS
TEST_CASE("video: explicit seek clears stale displayed frame while worker is gated (M1)") {
    struct SeekGate {
        std::mutex mutex;
        std::condition_variable cv;
        std::atomic<int> calls{0};
        bool gated_entered = false;
        bool released = false;

        void on_worker() {
            const int n = calls.fetch_add(1, std::memory_order_acq_rel);
            if (n == 0) {
                return;
            }
            std::unique_lock<std::mutex> lock(mutex);
            gated_entered = true;
            cv.notify_all();
            cv.wait_for(lock, std::chrono::seconds(2), [&] { return released; });
        }

        void wait_entered() {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait_for(lock, std::chrono::seconds(2), [&] { return gated_entered; });
        }

        void release() {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                released = true;
            }
            cv.notify_all();
        }
    } gate;

    const video::detail::WorkerInFlightHook hook{
        .fn = [](void* ctx) { static_cast<SeekGate*>(ctx)->on_worker(); },
        .ctx = &gate,
    };
    struct HookGuard {
        SeekGate& g;
        ~HookGuard() noexcept {
            g.release();
            video::detail::set_worker_in_flight_hook_for_testing(nullptr);
        }
    } const hook_guard{gate};
    video::detail::set_worker_in_flight_hook_for_testing(&hook);

    const render::Image red = image_of(16, 16, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{255, 0, 0};
    });
    const render::Image blue = image_of(16, 16, [](std::uint32_t, std::uint32_t) {
        return std::array<std::uint8_t, 3>{0, 0, 255};
    });
    const std::array<render::Image, 2> frames{red, blue};
    auto encoded = video::encode_ivf(frames, 1, 1);
    REQUIRE_MESSAGE(encoded.ok(), (encoded.ok() ? "" : encoded.error().message));

    struct MemoryFiles {
        std::map<std::string, std::string> files;

        void write(std::string name, std::string bytes) {
            files[std::move(name)] = std::move(bytes);
        }
        [[nodiscard]] asset::FileSource source() const {
            return {.read = [this](std::string_view name) -> Result<std::string> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return make_error(ErrorCode::NotFound, "missing file");
                        }
                        return it->second;
                    },
                    .stamp = [this](std::string_view name) -> std::optional<asset::FileStamp> {
                        const auto it = files.find(std::string(name));
                        if (it == files.end()) {
                            return std::nullopt;
                        }
                        return asset::FileStamp{
                            .modified = 1,
                            .size = it->second.size(),
                        };
                    },
                    .open = {}};
        }
    } files;
    files.write("seek.ivf", std::string(reinterpret_cast<const char*>(encoded.value().data()),
                                        encoded.value().size()));
    asset::Assets assets(files.source());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);
    video::install(world, assets);
    video::set_real_time(world, true);
    struct RtGuard {
        world::World& w;
        ~RtGuard() { video::set_real_time(w, false); }
    } const rt_guard{world};

    const auto created = world.create("tv");
    REQUIRE(created.ok());
    auto& video_comp = world.ecs().emplace<world::Video>(created.value());
    video_comp.stream = "seek.ivf";
    video_comp.autoplay = true;
    auto& tr = world.ecs().emplace<world::Transform2D>(created.value());
    tr.position = {8.0F, 8.0F};
    auto& sp = world.ecs().emplace<world::Sprite2D>(created.value());
    sp.texture = "video:tv";
    sp.filter = "nearest";

    auto device = render::create_software_device();
    auto target = device->create_texture(
        {.width = 16, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, assets);
    canvas::CanvasOptions opts;
    opts.target = target.value();
    opts.texture_filter = render::Filter::Nearest;
    opts.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};

    video::Shown s0;
    for (int i = 0; i < 100; ++i) {
        world.step(0.02);
        s0 = video::shown(world, "tv", false);
        if (s0.has_frame()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(s0.has_frame());
    CHECK(s0.frame == 0);
    REQUIRE(renderer.draw(world, opts).ok());
    auto img0 = device->read_texture(target.value());
    REQUIRE(img0.ok());
    const std::size_t center = ((8U * 16U) + 8U) * 4U;
    CHECK(img0.value().pixels[center + 0] > 200);
    CHECK(img0.value().pixels[center + 2] < 50);

    gate.wait_entered();
    world.step(1.20);
    const video::Shown held = video::shown(world, "tv", false);
    CHECK(held.has_frame());
    CHECK(held.frame == 0);

    world.ecs().get<world::Video>(created.value()).stream_position = 1.250;
    world.step(0.02);
    const video::Shown pending = video::shown(world, "tv", false);
    CHECK_FALSE(pending.has_frame());
    REQUIRE(renderer.draw(world, opts).ok());
    auto img_pending = device->read_texture(target.value());
    REQUIRE(img_pending.ok());
    CHECK(img_pending.value().pixels[center + 3] == 0);

    world.step(0.02);
    CHECK_FALSE(video::shown(world, "tv", false).has_frame());

    gate.release();
    video::Shown s1;
    for (int i = 0; i < 200; ++i) {
        world.step(0.02);
        s1 = video::shown(world, "tv", false);
        if (s1.has_frame() && s1.frame == 1) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(s1.has_frame());
    CHECK(s1.frame == 1);
    REQUIRE(renderer.draw(world, opts).ok());
    auto img1 = device->read_texture(target.value());
    REQUIRE(img1.ok());
    CHECK(img1.value().pixels[center + 2] > 200);
    CHECK(img1.value().pixels[center + 0] < 50);
    device->destroy_texture(target.value());
}
#endif
