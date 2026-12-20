#include "slash/bench/runtime.hpp"
#include "slash/core/json.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace bench = slash::bench;
namespace json = slash::json;

namespace {

void check_timing(const json::Value* timing) {
    REQUIRE(timing != nullptr);
    REQUIRE(timing->is_object());
    const json::Value* mean = timing->find("mean");
    const json::Value* median = timing->find("median");
    const json::Value* p95 = timing->find("p95");
    const json::Value* min = timing->find("min");
    const json::Value* max = timing->find("max");
    REQUIRE(mean != nullptr);
    REQUIRE(median != nullptr);
    REQUIRE(p95 != nullptr);
    REQUIRE(min != nullptr);
    REQUIRE(max != nullptr);
    CHECK(min->as_double() >= 0.0);
    CHECK(min->as_double() <= median->as_double());
    CHECK(median->as_double() <= max->as_double());
    CHECK(min->as_double() <= mean->as_double());
    CHECK(mean->as_double() <= max->as_double());
    CHECK(min->as_double() <= p95->as_double());
    CHECK(p95->as_double() <= max->as_double());
}

void check_scene_metrics(const json::Value& scene, std::string_view name, bool expect_vram) {
    CAPTURE(name);
    REQUIRE(scene.is_object());
    REQUIRE(scene.find("entities") != nullptr);
    CHECK(scene.find("entities")->as_int() > 0);
    REQUIRE(scene.find("load_ms") != nullptr);
    CHECK(scene.find("load_ms")->as_double() >= 0.0);
    check_timing(scene.find("tick_ms"));
    check_timing(scene.find("draw_ms"));
    check_timing(scene.find("frame_ms"));
    REQUIRE(scene.find("draws") != nullptr);
    CHECK(scene.find("draws")->as_int() > 0);
    REQUIRE(scene.find("triangles") != nullptr);
    REQUIRE(scene.find("meshes_culled") != nullptr);
    REQUIRE(scene.find("vram_bytes") != nullptr);
    if (expect_vram) {
        CHECK(scene.find("vram_bytes")->as_int() > 0);
    }
    REQUIRE(scene.find("transient_bytes") != nullptr);
    REQUIRE(scene.find("rss_bytes") != nullptr);
    REQUIRE(scene.find("peak_rss_bytes") != nullptr);
    CHECK(scene.find("peak_rss_bytes")->as_int() >= scene.find("rss_bytes")->as_int());
}

constexpr std::array<std::string_view, 5> kExpectedScenes{
    "entities_10k", "foliage_50k", "physics_1k", "ui_500", "tilemap_128",
};

}

TEST_CASE("runtime_scenes lists all five benchmark scenes") {
    const auto scenes = bench::runtime_scenes();
    REQUIRE(scenes.size() == kExpectedScenes.size());
    for (std::size_t i = 0; i < kExpectedScenes.size(); ++i) {
        CHECK(scenes[i].name == kExpectedScenes[i]);
        CHECK(!scenes[i].description.empty());
    }
}

TEST_CASE("run_runtime rejects invalid options") {
    bench::RuntimeOptions options;
    options.driver = "null";

    options.scale = 0.0;
    CHECK(!bench::run_runtime(options).ok());

    options.scale = 1.5;
    CHECK(!bench::run_runtime(options).ok());

    options.scale = 0.02;
    options.frames = 0;
    CHECK(!bench::run_runtime(options).ok());

    options.frames = 2;
    options.scenes = {"no_such_scene"};
    CHECK(!bench::run_runtime(options).ok());

    options.scenes.clear();
    options.driver = "bogus";
    CHECK(!bench::run_runtime(options).ok());
}

TEST_CASE("run_runtime runs all five scenes on the null device") {
    bench::RuntimeOptions options;
    options.driver = "null";
    options.scale = 0.02;
    options.warmup_frames = 1;
    options.frames = 2;
    options.width = 128;
    options.height = 72;

    auto report = bench::run_runtime(options);
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? std::string() : report.error().message));
    CHECK(report.value().find("format")->as_int() == 1);
    CHECK(report.value().find("driver")->as_string() == "null");
    CHECK(report.value().find("width")->as_int() == 128);
    CHECK(report.value().find("height")->as_int() == 72);
    CHECK(report.value().find("warmup_frames")->as_int() == 1);
    CHECK(report.value().find("frames")->as_int() == 2);
    CHECK(report.value().find("scale")->as_double() == doctest::Approx(0.02));

    const json::Value* scenes = report.value().find("scenes");
    REQUIRE(scenes != nullptr);
    for (const std::string_view name : kExpectedScenes) {
        const json::Value* scene = scenes->find(name);
        REQUIRE(scene != nullptr);
        check_scene_metrics(*scene, name, false);
        MESSAGE(name << ": entities=" << scene->find("entities")->as_int()
                     << " draws=" << scene->find("draws")->as_int());
    }
}

TEST_CASE("run_runtime runs all five scenes on the software device") {
    bench::RuntimeOptions options;
    options.driver = "software";
    options.scale = 0.02;
    options.warmup_frames = 1;
    options.frames = 2;
    options.width = 64;
    options.height = 48;

    auto report = bench::run_runtime(options);
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? std::string() : report.error().message));
    CHECK(report.value().find("driver")->as_string() == "software");

    const json::Value* scenes = report.value().find("scenes");
    REQUIRE(scenes != nullptr);
    for (const std::string_view name : kExpectedScenes) {
        const json::Value* scene = scenes->find(name);
        REQUIRE(scene != nullptr);
        check_scene_metrics(*scene, name, true);
        MESSAGE(name << ": entities=" << scene->find("entities")->as_int()
                     << " draws=" << scene->find("draws")->as_int()
                     << " vram=" << scene->find("vram_bytes")->as_int());
    }
}

TEST_CASE("runtime_regressions flags regressions and missing baseline scenes") {
    json::Value baseline;
    json::Value& b_scene = baseline["scenes"]["entities_10k"];
    b_scene["frame_ms"]["median"] = 10.0;
    b_scene["load_ms"] = 20.0;
    b_scene["draws"] = std::int64_t{100};
    b_scene["vram_bytes"] = std::int64_t{1000};
    b_scene["peak_rss_bytes"] = std::int64_t{5000};

    CHECK(bench::runtime_regressions(baseline, baseline, 0.0).empty());

    json::Value within = baseline;
    within["scenes"]["entities_10k"]["frame_ms"]["median"] = 10.5;
    within["scenes"]["entities_10k"]["draws"] = std::int64_t{105};
    CHECK(bench::runtime_regressions(within, baseline, 0.1).empty());

    json::Value worse = baseline;
    worse["scenes"]["entities_10k"]["frame_ms"]["median"] = 12.0;
    worse["scenes"]["entities_10k"]["load_ms"] = 25.0;
    worse["scenes"]["entities_10k"]["draws"] = std::int64_t{120};
    worse["scenes"]["entities_10k"]["vram_bytes"] = std::int64_t{1500};
    worse["scenes"]["entities_10k"]["peak_rss_bytes"] = std::int64_t{6000};
    const json::Array found = bench::runtime_regressions(worse, baseline, 0.1);
    REQUIRE(found.size() == 5);
    CHECK(found[0].find("what")->as_string() == "entities_10k/frame_ms/median");
    CHECK(found[1].find("what")->as_string() == "entities_10k/load_ms");
    CHECK(found[2].find("what")->as_string() == "entities_10k/draws");
    CHECK(found[3].find("what")->as_string() == "entities_10k/vram_bytes");
    CHECK(found[4].find("what")->as_string() == "entities_10k/peak_rss_bytes");

    json::Value zero_base = baseline;
    zero_base["scenes"]["entities_10k"]["vram_bytes"] = std::int64_t{0};
    CHECK(bench::runtime_regressions(baseline, zero_base, 0.1).empty());

    const json::Array nan_tol =
        bench::runtime_regressions(within, baseline, std::numeric_limits<double>::quiet_NaN());
    CHECK(nan_tol.size() == 2);

    const json::Array neg_tol = bench::runtime_regressions(within, baseline, -0.5);
    CHECK(neg_tol.size() == 2);

    json::Value added = baseline;
    added["scenes"]["ui_500"]["frame_ms"]["median"] = 5.0;
    const json::Array added_out = bench::runtime_regressions(added, baseline, 0.1);
    REQUIRE(added_out.size() == 1);
    CHECK(added_out[0].find("what")->as_string() == "ui_500");
    CHECK(added_out[0].find("baseline")->is_null());
    CHECK(added_out[0].find("now")->as_string() == "new");
}
