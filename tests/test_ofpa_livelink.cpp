#include "slash/editor/live_link.hpp"
#include "slash/world/ofpa.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace slash;
using namespace slash::world;
using namespace slash::editor;

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name) : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

TEST_CASE("OFPA scene partitioning round-trips losslessly and supports single-actor edits and "
          "diffs") {
    TempDir tmp("slash_test_ofpa_roundtrip");
    const fs::path base_dir = tmp.path / "base";
    const fs::path work_dir = tmp.path / "work";

    json::Value scene = json::Object{};
    scene["name"] = "OpenWorld";
    scene["format"] = static_cast<std::int64_t>(1);
    json::Value entities = json::Object{};
    json::Value hero = json::Object{};
    hero["tag"] = "player";
    json::Value tree = json::Object{};
    tree["tag"] = "foliage";
    entities["hero"] = hero;
    entities["tree_01"] = tree;
    scene["entities"] = entities;

    const auto manifest = unpack_scene_to_ofpa(scene, base_dir);
    REQUIRE(manifest.ok());
    CHECK(manifest.value().actors.size() == 2U);

    const auto repacked = pack_ofpa_to_scene(base_dir);
    REQUIRE(repacked.ok());
    CHECK(json::write(repacked.value(), json::Style::Compact) ==
          json::write(scene, json::Style::Compact));

    REQUIRE(unpack_scene_to_ofpa(scene, work_dir).ok());
    json::Value hero_v2 = hero;
    hero_v2["hp"] = static_cast<std::int64_t>(95);
    REQUIRE(upsert_ofpa_actor(work_dir, "hero", hero_v2).ok());
    json::Value npc = json::Object{};
    npc["tag"] = "merchant";
    REQUIRE(upsert_ofpa_actor(work_dir, "npc_01", npc).ok());
    const auto removed = remove_ofpa_actor(work_dir, "tree_01");
    REQUIRE(removed.ok());
    CHECK(removed.value());

    const auto diff = diff_ofpa_directories(base_dir, work_dir);
    REQUIRE(diff.ok());
    CHECK(diff.value().added == std::vector<std::string>{"npc_01"});
    CHECK(diff.value().modified == std::vector<std::string>{"hero"});
    CHECK(diff.value().removed == std::vector<std::string>{"tree_01"});
}

TEST_CASE("ViewportGizmo snapping and DccLiveLinkSession delta polling") {
    ViewportGizmo gizmo;
    gizmo.set_mode(GizmoMode::Translate);
    gizmo.set_snap(0.5F, 15.0F, 0.25F);
    gizmo.begin_drag(GizmoAxis::X, {}, 1.0F);
    CHECK(gizmo.dragging());
    const GizmoTransform moved = gizmo.update_drag(2.3F);
    CHECK(moved.position.x == doctest::Approx(1.5F));
    CHECK(moved.position.y == doctest::Approx(0.0F));
    gizmo.end_drag();
    CHECK_FALSE(gizmo.dragging());

    gizmo.set_mode(GizmoMode::Rotate);
    gizmo.begin_drag(GizmoAxis::Y, {}, 0.0F);
    const GizmoTransform rot = gizmo.update_drag(23.0F);
    CHECK(rot.rotation_deg.y == doctest::Approx(30.0F));
    gizmo.end_drag();

    TempDir tmp("slash_test_livelink");
    const fs::path usd_file = tmp.path / "hero.usda";
    {
        std::ofstream out(usd_file);
        out << "#usda 1.0\n";
    }

    DccLiveLinkSession session;
    session.register_asset("hero", usd_file, LiveLinkFormat::Usd);
    const auto d1 = session.poll_changes();
    REQUIRE(d1.size() == 1U);
    CHECK(d1[0].revision == 1U);
    CHECK(session.poll_changes().empty());

    {
        std::ofstream out(usd_file, std::ios::app);
        out << "def Xform \"Root\" {}\n";
    }
    const auto d2 = session.poll_changes();
    REQUIRE(d2.size() == 1U);
    CHECK(d2[0].revision == 2U);

    json::Value scene = json::Object{};
    DccLiveLinkSession::apply_delta_to_scene(scene, d2[0]);
    REQUIRE(scene.find("entities") != nullptr);
    REQUIRE(scene["entities"].find("hero") != nullptr);
    REQUIRE(scene["entities"]["hero"].find("live_link") != nullptr);
    CHECK(scene["entities"]["hero"]["live_link"]["format"].as_string() == "usd");
}

}
