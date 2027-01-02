#include "slash/editor/live_link.hpp"
#include "slash/world/ofpa.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace {

using namespace slash;
using namespace slash::world;
using namespace slash::editor;

std::filesystem::path make_unique_temp_dir(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::uint64_t idx = counter.fetch_add(1U, std::memory_order_relaxed);
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        (std::string(prefix) + "_" + std::to_string(stamp) + "_" + std::to_string(idx));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

TEST_CASE("OFPA unpack, upsert, prune, diff, security checks, and lossless pack round-trip") {
    const std::filesystem::path tmp = make_unique_temp_dir("slash_test_ofpa_a");
    const std::filesystem::path tmp2 = make_unique_temp_dir("slash_test_ofpa_b");

    json::Value scene = json::Object{};
    scene["name"] = "TownSquare";
    scene["gravity"] = -9.81;
    json::Value entities = json::Object{};
    json::Value hero = json::Object{};
    hero["kind"] = "player";
    hero["hp"] = 100;
    entities["hero"] = hero;
    json::Value lamp = json::Object{};
    lamp["kind"] = "light";
    lamp["intensity"] = 4.5;
    entities["lamp_01"] = lamp;
    scene["entities"] = entities;

    const auto manifest = unpack_scene_to_ofpa(scene, tmp);
    REQUIRE(manifest.ok());
    CHECK(manifest.value().actors.size() == 2U);

    auto packed = pack_ofpa_to_scene(tmp);
    REQUIRE(packed.ok());
    CHECK(packed.value()["name"].as_string() == "TownSquare");
    CHECK(packed.value()["entities"]["hero"]["hp"].as_int() == 100);
    CHECK(packed.value()["entities"]["lamp_01"]["kind"].as_string() == "light");

    REQUIRE(unpack_scene_to_ofpa(scene, tmp2).ok());
    json::Value updated_lamp = lamp;
    updated_lamp["intensity"] = 9.0;
    REQUIRE(upsert_ofpa_actor(tmp2, "lamp_01", updated_lamp).ok());
    json::Value fountain = json::Object{};
    fountain["kind"] = "prop";
    REQUIRE(upsert_ofpa_actor(tmp2, "fountain", fountain).ok());
    const auto removed = remove_ofpa_actor(tmp2, "hero");
    REQUIRE(removed.ok());
    CHECK(removed.value());
    const auto removed_again = remove_ofpa_actor(tmp2, "hero");
    REQUIRE(removed_again.ok());
    CHECK_FALSE(removed_again.value());

    const auto diff = diff_ofpa_directories(tmp, tmp2);
    REQUIRE(diff.ok());
    REQUIRE(diff.value().added.size() == 1U);
    CHECK(diff.value().added[0] == "fountain");
    REQUIRE(diff.value().modified.size() == 1U);
    CHECK(diff.value().modified[0] == "lamp_01");
    REQUIRE(diff.value().removed.size() == 1U);
    CHECK(diff.value().removed[0] == "hero");

    json::Value pruned_scene = scene;
    pruned_scene["entities"].as_object().erase("lamp_01");
    const std::filesystem::path old_lamp_path =
        tmp / std::string(kOfpaActorsDir) / ofpa_actor_filename("lamp_01");
    CHECK(std::filesystem::exists(old_lamp_path));
    REQUIRE(unpack_scene_to_ofpa(pruned_scene, tmp).ok());
    CHECK_FALSE(std::filesystem::exists(old_lamp_path));

    json::Value empty_id_scene = scene;
    empty_id_scene["entities"][""] = fountain;
    CHECK_FALSE(unpack_scene_to_ofpa(empty_id_scene, tmp).ok());

    const std::filesystem::path bad_dir = make_unique_temp_dir("slash_test_ofpa_bad");
    {
        std::ofstream m(bad_dir / std::string(kOfpaManifestFile), std::ios::binary);
        m << R"({"format_version":1,"header":{},"actors":[{"id":"a","path":"scene.ofpa.json","sha256":"0000000000000000000000000000000000000000000000000000000000000000"}]})";
    }
    CHECK_FALSE(read_ofpa_manifest(bad_dir).ok());
    {
        std::ofstream m(bad_dir / std::string(kOfpaManifestFile), std::ios::binary);
        m << R"({"format_version":1,"header":{},"actors":[{"id":"a","path":"actors\\evil.actor.json","sha256":"0000000000000000000000000000000000000000000000000000000000000000"}]})";
    }
    CHECK_FALSE(read_ofpa_manifest(bad_dir).ok());
    {
        std::ofstream m(bad_dir / std::string(kOfpaManifestFile), std::ios::binary);
        m << R"({"format_version":1,"header":{},"actors":[{"id":"a","path":"actors/a.actor.json","sha256":""}]})";
    }
    CHECK_FALSE(read_ofpa_manifest(bad_dir).ok());
    {
        std::ofstream m(bad_dir / std::string(kOfpaManifestFile), std::ios::binary);
        m << R"({"format_version":1,"header":{},"actors":[{"id":"a","path":"actors/a.actor.json","sha256":"0000000000000000000000000000000000000000000000000000000000000000"},{"id":"a","path":"actors/b.actor.json","sha256":"0000000000000000000000000000000000000000000000000000000000000000"}]})";
    }
    CHECK_FALSE(read_ofpa_manifest(bad_dir).ok());

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::remove_all(tmp2, ec);
    std::filesystem::remove_all(bad_dir, ec);
}

TEST_CASE("ViewportGizmo snapping and DccLiveLinkSession change polling") {
    ViewportGizmo gizmo;
    gizmo.set_mode(GizmoMode::Translate);
    gizmo.set_snap(0.5F, 15.0F, 0.25F);

    GizmoTransform init{};
    init.position = {1.0F, 2.0F, 3.0F};
    init.scale = {1.0F, 1.0F, 1.0F};
    gizmo.begin_drag(GizmoAxis::X, init, 0.0F);
    const GizmoTransform moved = gizmo.update_drag(1.3F);
    CHECK(moved.position.x == doctest::Approx(2.5));
    CHECK(moved.position.y == doctest::Approx(2.0));
    const GizmoTransform nan_drag = gizmo.update_drag(std::numeric_limits<float>::quiet_NaN());
    CHECK(nan_drag.position.x == doctest::Approx(1.0));
    gizmo.end_drag();

    gizmo.set_mode(GizmoMode::Rotate);
    gizmo.begin_drag(GizmoAxis::Y, init, 10.0F);
    const GizmoTransform rot = gizmo.update_drag(32.0F);
    CHECK(rot.rotation_deg.y == doctest::Approx(15.0));
    gizmo.end_drag();

    gizmo.set_mode(GizmoMode::Scale);
    GizmoTransform tiny = init;
    tiny.scale = {0.005F, 0.005F, 0.005F};
    gizmo.begin_drag(GizmoAxis::Uniform, tiny, 0.0F);
    const GizmoTransform zero_delta = gizmo.update_drag(0.0F);
    CHECK(zero_delta.scale.x == doctest::Approx(0.005));
    const GizmoTransform shrunk = gizmo.update_drag(-1.0F);
    CHECK(shrunk.scale.x == doctest::Approx(0.01));
    gizmo.end_drag();

    const std::filesystem::path dir = make_unique_temp_dir("slash_test_livelink");
    const std::filesystem::path usd_file = dir / "hero.usda";
    {
        std::ofstream out(usd_file, std::ios::binary);
        out << "#usda 1.0\n";
    }

    DccLiveLinkSession link;
    link.register_asset("hero", usd_file, LiveLinkFormat::Usd);
    link.register_asset("dir_entry", dir, LiveLinkFormat::Usd);
    link.register_asset("missing_entry", dir / "does_not_exist.usda", LiveLinkFormat::Usd);
    const auto d1 = link.poll_changes();
    REQUIRE(d1.size() == 1U);
    CHECK(d1[0].revision == 1U);
    CHECK(d1[0].entity_id == "hero");

    link.register_asset("hero", usd_file, LiveLinkFormat::Usd);
    CHECK(link.poll_changes().empty());

    {
        std::ofstream out(usd_file, std::ios::binary | std::ios::app);
        out << "def Xform \"Root\" {}\n";
    }
    const auto d2 = link.poll_changes();
    REQUIRE(d2.size() == 1U);
    CHECK(d2[0].revision == 2U);
    CHECK(d2[0].content_sha256 != d1[0].content_sha256);

    json::Value scene = json::Object{};
    DccLiveLinkSession::apply_delta_to_scene(scene, d2[0]);
    CHECK(scene["entities"]["hero"]["live_link"]["format"].as_string() == "usd");
    CHECK(scene["entities"]["hero"]["live_link"]["revision"].as_int() == 2);

    LiveLinkDelta empty_delta = d2[0];
    empty_delta.entity_id.clear();
    DccLiveLinkSession::apply_delta_to_scene(scene, empty_delta);
    CHECK(scene["entities"].find("") == nullptr);

    CHECK(link.unregister_asset("hero"));
    CHECK_FALSE(link.unregister_asset("hero"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

}
