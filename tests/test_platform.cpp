#include "slash/platform/certificates.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/process.hpp"
#include "slash/platform/run.hpp"

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using slash::platform::Config;
using slash::platform::Platform;
using slash::platform::RunOptions;

TEST_CASE("headless platform starts without a window") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    CHECK(platform.value().headless());
    CHECK(platform.value().video_driver() == "none");
}

TEST_CASE("only one platform may exist at a time") {
    auto first = Platform::create(Config{.headless = true});
    REQUIRE(first.ok());
    auto second = Platform::create(Config{.headless = true});
    REQUIRE_FALSE(second.ok());
    CHECK(second.error().code == slash::ErrorCode::InvalidArgument);
}

TEST_CASE("headless run executes exactly max_ticks ticks in order") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());

    std::uint64_t calls = 0;
    bool in_order = true;
    double seen_tick_seconds = 0.0;
    auto stats =
        slash::platform::run(platform.value(), RunOptions{.tick_hz = 50.0, .max_ticks = 120},
                             [&](std::uint64_t tick, double tick_seconds) {
                                 in_order = in_order && tick == calls;
                                 seen_tick_seconds = tick_seconds;
                                 ++calls;
                             });

    REQUIRE(stats.ok());
    CHECK(stats.value().ticks == 120);
    CHECK_FALSE(stats.value().quit_requested);
    CHECK(calls == 120);
    CHECK(in_order);
    CHECK(seen_tick_seconds == doctest::Approx(0.02));
}

TEST_CASE("headless run without a tick limit is rejected") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    auto stats = slash::platform::run(platform.value(), RunOptions{}, nullptr);
    REQUIRE_FALSE(stats.ok());
    CHECK(stats.error().code == slash::ErrorCode::InvalidArgument);
}

TEST_CASE("run rejects a non-positive tick rate") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    auto stats =
        slash::platform::run(platform.value(), RunOptions{.tick_hz = 0.0, .max_ticks = 1}, nullptr);
    REQUIRE_FALSE(stats.ok());
}

TEST_CASE("a frame cap must be from 0 to kMaxFps, and can change while the loop runs") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    for (const int bad : {-1, slash::platform::kMaxFps + 1}) {
        auto loop = slash::platform::Loop::create(
            platform.value(), RunOptions{.tick_hz = 60.0, .max_ticks = 1, .max_fps = bad});
        REQUIRE_FALSE(loop.ok());
        CHECK(loop.error().message.find("max_fps") != std::string::npos);
    }
    auto loop = slash::platform::Loop::create(
        platform.value(), RunOptions{.tick_hz = 60.0, .max_ticks = 1, .max_fps = 60});
    REQUIRE(loop.ok());
    CHECK(loop.value().max_fps() == 60);
    CHECK_FALSE(loop.value().set_max_fps(slash::platform::kMaxFps + 1));
    CHECK(loop.value().max_fps() == 60);
    CHECK(loop.value().set_max_fps(0));
    CHECK(loop.value().max_fps() == 0);
}

TEST_CASE("headless frames run one tick each and never wait for the frame cap") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    CHECK(platform.value().displays().empty());
    auto loop = slash::platform::Loop::create(
        platform.value(), RunOptions{.tick_hz = 60.0, .max_ticks = 50, .max_fps = 1});
    REQUIRE(loop.ok());
    CHECK(loop.value().frame_stats().frames == 0);
    const double start = platform.value().now_seconds();
    const slash::platform::RunStats stats = slash::platform::run(loop.value(), nullptr);
    CHECK(platform.value().now_seconds() - start < 10.0);
    CHECK(stats.ticks == 50);
    const slash::platform::FrameStats frames = loop.value().frame_stats();
    CHECK(frames.frames == 50);
    CHECK(frames.catch_up_frames == 0);
    CHECK(frames.frame_ms_min <= frames.frame_ms_avg);
    CHECK(frames.frame_ms_avg <= frames.frame_ms_max);
    CHECK(loop.value().interpolation() == 0.0);
}

TEST_CASE("a frame cap spaces windowed frames out") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    auto platform = Platform::create(Config{.headless = false});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    REQUIRE_MESSAGE(platform.ok(), (platform.ok() ? std::string() : platform.error().message));
    const std::vector<slash::platform::Display> displays = platform.value().displays();
    REQUIRE(displays.size() == 1);
    CHECK(displays.front().primary);
    CHECK(displays.front().has_window);
    CHECK(displays.front().width > 0);

    constexpr int kFps = 200;
    constexpr int kFrames = 20;
    const double start = platform.value().now_seconds();
    auto loop = slash::platform::Loop::create(platform.value(),
                                              RunOptions{.tick_hz = 60.0, .max_fps = kFps});
    REQUIRE(loop.ok());
    for (int i = 0; i < kFrames; ++i) {
        CHECK(loop.value().frame(nullptr));
    }
    CHECK(platform.value().now_seconds() - start >= kFrames * (1.0 / kFps));
    const slash::platform::FrameStats frames = loop.value().frame_stats();
    CHECK(frames.frames == kFrames);
    CHECK(frames.frame_ms_avg >= 4.5);
    CHECK(loop.value().interpolation() >= 0.0);
    CHECK(loop.value().interpolation() < 1.0);
}

TEST_CASE("a platform starts the video drivers it is given unless SDL_VIDEO_DRIVER names others") {
    if (SDL_getenv("SDL_VIDEO_DRIVER") == nullptr) {
        auto platform = Platform::create(Config{.headless = false, .video_drivers = "dummy"});
        REQUIRE_MESSAGE(platform.ok(), (platform.ok() ? std::string() : platform.error().message));
        CHECK(platform.value().video_driver() == "dummy");
        CHECK(SDL_GetHint(SDL_HINT_VIDEO_DRIVER) == nullptr);
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    auto platform = Platform::create(Config{.headless = false, .video_drivers = "no-such-driver"});
    CHECK(std::string_view(SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) == "dummy");
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    REQUIRE_MESSAGE(platform.ok(), (platform.ok() ? std::string() : platform.error().message));
    CHECK(platform.value().video_driver() == "dummy");
}

TEST_CASE("choose_opengl decides, once video has started, whether the window is for OpenGL") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    bool video_started = false;
    auto platform = Platform::create(Config{.headless = false, .choose_opengl = [&] {
                                                video_started = SDL_WasInit(SDL_INIT_VIDEO) != 0;
                                                return true;
                                            }});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (!platform.ok()) {
        MESSAGE("no offscreen window here: " << platform.error().message);
        return;
    }
    CHECK(video_started);
    CHECK((SDL_GetWindowFlags(platform.value().window()) & SDL_WINDOW_OPENGL) != 0);
}

TEST_CASE("the running program's executable is found") {
    const std::string path = slash::platform::executable_path();
    REQUIRE_FALSE(path.empty());
    CHECK(std::filesystem::path(path).is_absolute());
    CHECK(std::filesystem::path(path).stem() == "slash_tests");
    CHECK(std::filesystem::is_regular_file(path));
}

#if !defined(__EMSCRIPTEN__)
TEST_CASE("start_detached returns the ID of a program that goes on running on its own") {
    const std::filesystem::path folder = std::filesystem::absolute("detached_test");
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string log = (folder / "editor.log").string();
    slash::platform::ProcessOptions options;
    options.working_directory = folder.string();
    options.environment = {{"FAKE_EDITOR_LOG", log}};
    const auto started = slash::platform::start_detached({SLASH_FAKE_EDITOR, "edit", "x"}, options);
    REQUIRE(started);
    CHECK(started.value() > 0);
    CHECK(started.value() != slash::platform::process_id());
    std::string said;
    for (int i = 0; i < 400 && said.empty(); ++i) {
        if (auto text = slash::platform::read_file(log); text) {
            said = text.value();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::erase(said, '\r');
    CHECK(said == "edit x\n");
    CHECK(slash::platform::process_running(started.value()));
    std::filesystem::remove(log);
    bool ended = false;
    for (int i = 0; i < 400 && !ended; ++i) {
        ended = !slash::platform::process_running(started.value());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(ended);
    std::filesystem::remove_all(folder);

    CHECK_FALSE(slash::platform::start_detached({(folder / "no-such-program").string()}, {}));
}
#endif

TEST_CASE("files round-trip through write_file and read_file") {
    const std::string path = "slash_test_file.txt";
    const std::string contents = std::string("line one\nline two\0end", 22);
    REQUIRE(slash::platform::write_file(path, contents).ok());
    auto read = slash::platform::read_file(path);
    REQUIRE(read.ok());
    CHECK(read.value() == contents);
    std::remove(path.c_str());

    auto missing = slash::platform::read_file("no/such/file.json");
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().code == slash::ErrorCode::NotFound);
}

namespace {

struct SwappedVariable {
    std::string name;
    std::string old;
    SwappedVariable(std::string variable, const char* value)
        : name(std::move(variable)), old(slash::platform::environment_variable(name)) {
        if (value == nullptr) {
            SDL_unsetenv_unsafe(name.c_str());
        } else {
            REQUIRE(SDL_setenv_unsafe(name.c_str(), value, 1) == 0);
        }
    }
    SwappedVariable(const SwappedVariable&) = delete;
    SwappedVariable& operator=(const SwappedVariable&) = delete;
    SwappedVariable(SwappedVariable&&) = delete;
    SwappedVariable& operator=(SwappedVariable&&) = delete;
    ~SwappedVariable() {
        if (old.empty()) {
            SDL_unsetenv_unsafe(name.c_str());
        } else {
            SDL_setenv_unsafe(name.c_str(), old.c_str(), 1);
        }
    }
};

}

TEST_CASE("slash_home is SLASH_HOME, else .slash in the home folder") {
#if defined(_WIN32)
    const char* const home_variable = "USERPROFILE";
#else
    const char* const home_variable = "HOME";
#endif
    {
        const SwappedVariable slash_home("SLASH_HOME", "/elsewhere/slash/");
        CHECK(slash::platform::slash_home() == "/elsewhere/slash");
    }
    {
        const SwappedVariable slash_home("SLASH_HOME", nullptr);
        const SwappedVariable home(home_variable, "C:\\Users\\Player");
        CHECK(slash::platform::slash_home() == "C:/Users/Player/.slash");
    }
    {
        const SwappedVariable slash_home("SLASH_HOME", nullptr);
        const SwappedVariable home(home_variable, "/home/player/");
        CHECK(slash::platform::slash_home() == "/home/player/.slash");
    }
    {
        const SwappedVariable slash_home("SLASH_HOME", nullptr);
        const SwappedVariable home(home_variable, nullptr);
        CHECK(slash::platform::slash_home().empty());
    }
}

TEST_CASE("read_file_tail reads a file's last bytes") {
    const std::string path = "slash_test_tail.txt";
    REQUIRE(slash::platform::write_file(path, "0123456789").ok());
    const auto tail = [&](std::size_t bytes) {
        auto read = slash::platform::read_file_tail(path, bytes);
        REQUIRE_MESSAGE(read.ok(), (read.ok() ? std::string() : read.error().message));
        return read.value();
    };
    CHECK(tail(4) == "6789");
    CHECK(tail(10) == "0123456789");
    CHECK(tail(100) == "0123456789");
    CHECK(tail(0).empty());
    std::remove(path.c_str());

    auto missing = slash::platform::read_file_tail("no/such/file.jsonl", 4);
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().code == slash::ErrorCode::NotFound);
}

TEST_CASE("read_file_from reads a file from an offset to its end") {
    const std::string path = "slash_test_from.txt";
    REQUIRE(slash::platform::write_file(path, "0123456789").ok());
    const auto from = [&](std::uint64_t offset) {
        auto read = slash::platform::read_file_from(path, offset);
        REQUIRE_MESSAGE(read.ok(), (read.ok() ? std::string() : read.error().message));
        return read.value();
    };
    CHECK(from(0) == "0123456789");
    CHECK(from(6) == "6789");
    CHECK(from(9) == "9");
    CHECK(from(10).empty());
    CHECK(from(1000).empty());
    REQUIRE(slash::platform::append_file(path, "abc").ok());
    CHECK(from(8) == "89abc");
    std::remove(path.c_str());

    auto missing = slash::platform::read_file_from("no/such/file.jsonl", 4);
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().code == slash::ErrorCode::NotFound);
}

TEST_CASE(
    "list_folder lists one folder's files and subfolders, and folder_modified moves with it") {
    const std::filesystem::path folder = std::filesystem::absolute("slash_test_list_folder");
    std::filesystem::remove_all(folder);
    const std::string path = folder.string();
    REQUIRE(slash::platform::create_directories(path + "/b").ok());
    REQUIRE(slash::platform::create_directories(path + "/a/deeper").ok());
    REQUIRE(slash::platform::create_directories(path + "/.hidden").ok());
    REQUIRE(slash::platform::write_file(path + "/two.txt", "12").ok());
    REQUIRE(slash::platform::write_file(path + "/one.txt", "1").ok());
    REQUIRE(slash::platform::write_file(path + "/.dot", "xxxx").ok());
    REQUIRE(slash::platform::write_file(path + "/a/inner.txt", "xxxxx").ok());

    auto listing = slash::platform::list_folder(path);
    REQUIRE(listing.ok());
    REQUIRE(listing.value().files.size() == 2);
    CHECK(listing.value().files[0].name == "one.txt");
    CHECK(listing.value().files[0].size == 1);
    CHECK(listing.value().files[1].name == "two.txt");
    CHECK(listing.value().files[1].size == 2);
    CHECK(listing.value().folders == std::vector<std::string>{"a", "b"});
    CHECK_FALSE(slash::platform::list_folder(path + "/nope").ok());

    const auto before = slash::platform::folder_modified(path);
    REQUIRE(before.has_value());
    CHECK_FALSE(slash::platform::folder_modified(path + "/one.txt").has_value());
    CHECK_FALSE(slash::platform::folder_modified(path + "/nope").has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    REQUIRE(slash::platform::write_file(path + "/three.txt", "3").ok());
    const auto after = slash::platform::folder_modified(path);
    REQUIRE(after.has_value());
    CHECK(*after > *before);
    std::filesystem::remove_all(folder);
}

TEST_CASE("a file lock keeps a second holder out until released") {
    const std::filesystem::path folder = std::filesystem::absolute("slash_test_lock");
    std::filesystem::remove_all(folder);
    const std::string path = (folder / "nested" / "a.lock").string();
    auto first = slash::platform::lock_file(path);
    REQUIRE(first);
    CHECK(first.value().held());
    auto blocked = slash::platform::try_lock_file(path);
    REQUIRE(blocked);
    CHECK_FALSE(blocked.value().has_value());
    first.value().release();
    CHECK_FALSE(first.value().held());
    auto second = slash::platform::try_lock_file(path);
    REQUIRE(second);
    REQUIRE(second.value().has_value());
    CHECK(second.value()->held());
    second.value()->release();
    CHECK_FALSE(second.value()->held());
    std::filesystem::remove_all(folder);
}

TEST_CASE("list_files walks subfolders, skipping hidden names and refused folders") {
    const std::string root = "slash_test_list";
    std::filesystem::remove_all(root);
    for (const char* folder : {"/scenes/levels", "/build", "/.slash"}) {
        REQUIRE(slash::platform::create_directories(root + folder).ok());
    }
    for (const char* file :
         {"/project.json", "/scenes/main.scene.json", "/scenes/levels/one.scene.json",
          "/build/game.scene.json", "/.slash/server.json", "/scenes/.draft.json"}) {
        REQUIRE(slash::platform::write_file(root + file, "{}").ok());
    }
    std::vector<std::string> seen;
    auto files = slash::platform::list_files(root, [&](std::string_view folder) {
        seen.emplace_back(folder);
        return folder != "build/";
    });
    REQUIRE(files.ok());
    CHECK(files.value() == std::vector<std::string>{"project.json", "scenes/levels/one.scene.json",
                                                    "scenes/main.scene.json"});
    std::ranges::sort(seen);
    CHECK(seen == std::vector<std::string>{"build/", "scenes/", "scenes/levels/"});
    CHECK(slash::platform::list_files(root + "/").value().size() == 4);
    std::filesystem::remove_all(root);

    CHECK_FALSE(slash::platform::list_files("no/such/folder").ok());
}

TEST_CASE("read_file_in names the closest file of the same type when a file is missing") {
    const std::string root = "slash_test_read_in";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/prefabs").ok());
    REQUIRE(slash::platform::create_directories(root + "/build").ok());
    for (const char* file :
         {"/prefabs/coin.prefab.json", "/prefabs/coins.json", "/build/coin.prefab.json"}) {
        REQUIRE(slash::platform::write_file(root + file, "{}").ok());
    }
    CHECK(slash::platform::read_file_in(root, "prefabs/coin.prefab.json").value() == "{}");
    CHECK(slash::platform::read_file_in(root + "/", "prefabs/coins.json").value() == "{}");

    const auto message = [&](std::string_view path) {
        auto text = slash::platform::read_file_in(root, path);
        REQUIRE_FALSE(text.ok());
        CHECK(text.error().code == slash::ErrorCode::NotFound);
        return text.error().message;
    };
    CHECK(message("prefabs/coins.prefab.json") ==
          "no such file; did you mean \"prefabs/coin.prefab.json\"?");
    CHECK(message("prefab/coin.prefab.json") ==
          "no such file; did you mean \"prefabs/coin.prefab.json\"?");
    CHECK(message("prefabs/nothing-like-it.prefab.json") == "no such file");
    std::filesystem::remove_all(root);
}

TEST_CASE("paths with a name Windows keeps for a device are refused") {
    using slash::platform::reserved_device_name;
    CHECK(reserved_device_name("prefabs/con.prefab.json") == "con");
    CHECK(reserved_device_name("AUX") == "AUX");
    CHECK(reserved_device_name("levels\\Nul.scene.json") == "Nul");
    CHECK(reserved_device_name("lpt1/x.json") == "lpt1");
    CHECK(reserved_device_name("com9.txt") == "com9");
    for (const char* fine : {"prefabs/coin.prefab.json", "console.json", "com0.json", "com10",
                             "lpt.json", "icon/con_x.png", ""}) {
        CHECK(reserved_device_name(fine).empty());
    }
    auto refused = slash::platform::read_file_in(".", "prefabs/con.prefab.json");
    REQUIRE_FALSE(refused.ok());
    CHECK(refused.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(refused.error().message ==
          "path \"prefabs/con.prefab.json\" uses \"con\", a name Windows keeps for a device; "
          "choose another name");
}

TEST_CASE("system_ca_certificates reads SSL_CERT_FILE when it names a file") {
    const std::filesystem::path file = std::filesystem::absolute("certificates_test/roots.pem");
    std::filesystem::create_directories(file.parent_path());
    const std::string roots = "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n";
    REQUIRE(slash::platform::write_file(file.string(), roots));
    REQUIRE(SDL_setenv_unsafe("SSL_CERT_FILE", file.string().c_str(), 1) == 0);
    CHECK(slash::platform::system_ca_certificates() == roots);
    SDL_unsetenv_unsafe("SSL_CERT_FILE");
    std::filesystem::remove_all(file.parent_path());
#if defined(__APPLE__)
    CHECK(slash::platform::system_trust_available());
#else
    CHECK_FALSE(slash::platform::system_trust_available());
    CHECK_FALSE(slash::platform::system_trusts({}, "localhost"));
#endif
}

TEST_CASE("headless platform relative mouse mode is a safe no-op returning false") {
    auto platform = Platform::create(Config{.headless = true});
    REQUIRE(platform.ok());
    CHECK_FALSE(platform.value().relative_mouse_mode());
    CHECK_FALSE(platform.value().set_relative_mouse_mode(true));
    CHECK_FALSE(platform.value().relative_mouse_mode());
    CHECK_FALSE(platform.value().set_relative_mouse_mode(false));
}

TEST_CASE("ReadStream reads, seeks, moves, and reports missing files cleanly") {
    using slash::platform::ReadStream;
    const auto missing = ReadStream::open("no/such/slash_read_stream_missing.bin");
    REQUIRE_FALSE(missing.ok());

    const std::filesystem::path folder = std::filesystem::absolute("slash_test_read_stream");
    std::filesystem::remove_all(folder);
    REQUIRE(slash::platform::create_directories(folder.string()).ok());
    const std::string path = (folder / "sample.bin").string();
    const std::string payload = "0123456789abcdef";
    REQUIRE(slash::platform::write_file(path, payload).ok());

    auto opened = ReadStream::open(path);
    REQUIRE(opened.ok());
    ReadStream stream = std::move(opened).value();
    CHECK(stream.is_open());
    CHECK(stream.ok());
    CHECK(stream.size() == static_cast<std::int64_t>(payload.size()));
    CHECK(stream.tell() == 0);

    std::array<std::byte, 4> buf{};
    CHECK(stream.read(buf) == 4);
    CHECK(std::string_view(reinterpret_cast<const char*>(buf.data()), 4) == "0123");
    CHECK(stream.tell() == 4);

    CHECK(stream.seek(2, ReadStream::SeekOrigin::Current));
    CHECK(stream.tell() == 6);
    CHECK(stream.read(buf) == 4);
    CHECK(std::string_view(reinterpret_cast<const char*>(buf.data()), 4) == "6789");

    CHECK(stream.seek(-4, ReadStream::SeekOrigin::End));
    CHECK(stream.tell() == 12);
    std::array<std::byte, 8> tail{};
    CHECK(stream.read(tail) == 4);
    CHECK(std::string_view(reinterpret_cast<const char*>(tail.data()), 4) == "cdef");
    CHECK(stream.eof());

    CHECK(stream.seek(0, ReadStream::SeekOrigin::Start));
    ReadStream moved(std::move(stream));
    CHECK_FALSE(stream.is_open());
    CHECK(moved.is_open());
    CHECK(moved.tell() == 0);
    CHECK(moved.read(buf) == 4);
    CHECK(std::string_view(reinterpret_cast<const char*>(buf.data()), 4) == "0123");

    ReadStream assigned;
    assigned = std::move(moved);
    CHECK_FALSE(moved.is_open());
    CHECK(assigned.is_open());
    CHECK(assigned.tell() == 4);

    auto mem = ReadStream::open_memory("hello!");
    REQUIRE(mem.ok());
    CHECK(mem.value().size() == 6);
    std::array<std::byte, 6> mbuf{};
    CHECK(mem.value().read(mbuf) == 6);
    CHECK(std::string_view(reinterpret_cast<const char*>(mbuf.data()), 6) == "hello!");
    CHECK_FALSE(mem.value().eof());
    std::array<std::byte, 1> one{};
    CHECK(mem.value().read(one) == 0);
    CHECK(mem.value().eof());
    CHECK(mem.value().read(std::span<std::byte>{}) == 0);
    CHECK(mem.value().eof());
    CHECK(mem.value().seek(0, ReadStream::SeekOrigin::Start));
    CHECK_FALSE(mem.value().eof());
    CHECK(mem.value().tell() == 0);
    CHECK_FALSE(mem.value().seek(-1, ReadStream::SeekOrigin::Start));
    CHECK(mem.value().tell() == 0);
    CHECK_FALSE(mem.value().seek(1, ReadStream::SeekOrigin::End));
    CHECK(mem.value().tell() == 0);
    CHECK_FALSE(
        mem.value().seek(std::numeric_limits<std::int64_t>::max(), ReadStream::SeekOrigin::End));
    CHECK(mem.value().seek(0, ReadStream::SeekOrigin::End));
    CHECK(mem.value().tell() == 6);
    CHECK(mem.value().read(std::span<std::byte>{}) == 0);
    CHECK_FALSE(mem.value().eof());

    CHECK(assigned.seek(0, ReadStream::SeekOrigin::End));
    CHECK(assigned.tell() == 16);
    CHECK_FALSE(assigned.eof());
    CHECK(assigned.read(one) == 0);
    CHECK(assigned.eof());
    CHECK(assigned.read(std::span<std::byte>{}) == 0);
    CHECK(assigned.eof());
    CHECK(assigned.seek(0, ReadStream::SeekOrigin::Start));
    CHECK_FALSE(assigned.eof());
    CHECK_FALSE(assigned.seek(-1, ReadStream::SeekOrigin::Start));
    CHECK(assigned.tell() == 0);
    CHECK_FALSE(assigned.seek(1, ReadStream::SeekOrigin::End));
    CHECK(assigned.tell() == 0);
    CHECK_FALSE(
        assigned.seek(std::numeric_limits<std::int64_t>::max(), ReadStream::SeekOrigin::End));

    assigned.close();
    CHECK_FALSE(assigned.is_open());
    std::filesystem::remove_all(folder);
}
