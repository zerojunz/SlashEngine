#include "slash/core/jobs.hpp"
#include "slash/core/log.hpp"
#include "slash/core/sha256.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace slash {
namespace {

Result<std::string> no_reader(std::string_view) {
    return make_error(ErrorCode::NotFound, "no file");
}

}

TEST_CASE("face base: the stand-in has the standard layout") {
    const auto base = scene3d::stand_in_base();
    REQUIRE(base != nullptr);
    CHECK(base->stand_in);
    CHECK(base->key == "stand-in");
    REQUIRE(base->rest.meshes.size() == 1);
    CHECK(base->rest.meshes[0].name == "head");
    CHECK(base->rest.meshes[0].surfaces.size() == 11);
    CHECK(base->rest.materials.size() == 11);
    CHECK(base->identity.size() == 8);
    CHECK(base->expressions.size() == 56);
    CHECK(world::standard_landmark_names().size() == 76);
    CHECK(base->landmarks.size() == world::standard_landmark_names().size());
    CHECK(base->regions.size() == base->vertex_count());
    for (const std::uint32_t idx : base->landmarks) {
        CHECK(idx < base->vertex_count());
    }
}

TEST_CASE("face base: the stand-in and its scans are the same bytes on any thread count") {
    scene3d::StandInScanOptions options;
    options.weights = {1.0F, -0.5F, 0.25F};
    options.rotation_radians = {static_cast<real_t>(0.1), static_cast<real_t>(-0.2),
                                static_cast<real_t>(0.05)};
    options.translation_mm = {static_cast<real_t>(3.0), static_cast<real_t>(-2.0),
                              static_cast<real_t>(5.0)};
    options.scale = 1.05F;

    std::string hash_0;
    std::string hash_4;
    {
        jobs::Pool pool(0);
        pool.parallel_for(1, [&](std::size_t) {
            const auto scan = scene3d::stand_in_scan(options);
            const auto glb = scene3d::write_glb(scan.scan, "scan.glb", no_reader);
            REQUIRE(glb.ok());
            hash_0 = sha256_hex(glb.value());
        });
    }
    {
        jobs::Pool pool(4);
        pool.parallel_for(1, [&](std::size_t) {
            const auto scan = scene3d::stand_in_scan(options);
            const auto glb = scene3d::write_glb(scan.scan, "scan.glb", no_reader);
            REQUIRE(glb.ok());
            hash_4 = sha256_hex(glb.value());
        });
    }
    CHECK(hash_0 == hash_4);
}

TEST_CASE("face base: a stand-in scan carries its planted move") {
    const auto base = scene3d::stand_in_base();
    const auto& names = world::standard_landmark_names();
    std::size_t nose_idx = names.size();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == "nose_base_2") {
            nose_idx = i;
            break;
        }
    }
    REQUIRE(nose_idx < names.size());

    scene3d::StandInScanOptions options;
    options.weights = {1.0F};
    options.translation_mm = {static_cast<real_t>(3.0), static_cast<real_t>(-2.0),
                              static_cast<real_t>(5.0)};
    options.scale = 1.05F;
    options.keep_triangles = 0.6F;

    const auto scan = scene3d::stand_in_scan(options);
    REQUIRE(scan.landmark_points.size() == names.size());

    const std::uint32_t v = base->landmarks[nose_idx];
    const auto& rest_v = base->rest.meshes[0].surfaces[0].vertices[v];
    Vec3 expected{static_cast<real_t>(rest_v.position[0]), static_cast<real_t>(rest_v.position[1]),
                  static_cast<real_t>(rest_v.position[2])};
    for (std::size_t k = 0; k < base->identity[0].vertices.size(); ++k) {
        if (base->identity[0].vertices[k] == v) {
            expected.x += base->identity[0].offsets[k].x;
            expected.y += base->identity[0].offsets[k].y;
            expected.z += base->identity[0].offsets[k].z;
            break;
        }
    }
    expected.x = (expected.x * static_cast<real_t>(1.05)) + static_cast<real_t>(0.003);
    expected.y = (expected.y * static_cast<real_t>(1.05)) - static_cast<real_t>(0.002);
    expected.z = (expected.z * static_cast<real_t>(1.05)) + static_cast<real_t>(0.005);

    const Vec3 got = scan.landmark_points[nose_idx];
    CHECK(std::abs(static_cast<double>(got.x - expected.x)) < 1e-5);
    CHECK(std::abs(static_cast<double>(got.y - expected.y)) < 1e-5);
    CHECK(std::abs(static_cast<double>(got.z - expected.z)) < 1e-5);

    const std::size_t orig_tris = base->rest.meshes[0].surfaces[0].indices.size() / 3;
    const std::size_t scan_tris = scan.scan.meshes[0].surfaces[0].indices.size() / 3;
    const double ratio = static_cast<double>(scan_tris) / static_cast<double>(orig_tris);
    CHECK(ratio == doctest::Approx(0.6).epsilon(0.01));
}

TEST_CASE("face base: with no source the stand-in comes with one warning") {
    const auto old_sink = log::sink();
    std::vector<std::string> warnings;
    log::set_sink([&](log::Level level, std::string_view line) {
        if (level == log::Level::Warn) {
            warnings.emplace_back(line);
        }
    });

    scene3d::set_face_base_source({});
    const auto forced = scene3d::face_base(true);
    REQUIRE(forced.ok());
    CHECK(forced.value()->stand_in);
    CHECK(warnings.empty());

    const auto first = scene3d::face_base(false);
    REQUIRE(first.ok());
    CHECK(first.value()->stand_in);
    const auto second = scene3d::face_base(false);
    REQUIRE(second.ok());
    int missing_count = 0;
    for (const std::string& line : warnings) {
        if (line.find("face_data_missing") != std::string::npos) {
            ++missing_count;
            CHECK(line.find("slash-cli data install face") != std::string::npos);
        }
    }
    CHECK(missing_count == 1);

    log::set_sink(old_sink);
}

}
