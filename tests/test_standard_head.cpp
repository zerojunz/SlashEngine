#include "slash/core/json.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace json = slash::json;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::real_t;
using slash::to_float;
using slash::Vec3;

namespace {

world::CharacterFace parse_face_json(std::string_view text) {
    auto doc = json::parse(text);
    REQUIRE(doc.ok());
    auto face = world::parse_face(doc.value(), {});
    REQUIRE_MESSAGE(face.ok(), face.error().message);
    return std::move(face).value();
}

scene3d::ModelReader no_files() {
    return [](std::string_view /*path*/) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no file");
    };
}

Vec3 cross3(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

double dot3(Vec3 a, Vec3 b) {
    return (static_cast<double>(a.x) * static_cast<double>(b.x)) +
           (static_cast<double>(a.y) * static_cast<double>(b.y)) +
           (static_cast<double>(a.z) * static_cast<double>(b.z));
}

int count_skin_inversions(const scene3d::FaceBase& base, const std::vector<Vec3>& rest_pos,
                          const std::vector<Vec3>& deformed_pos) {
    const auto& skin = base.rest.meshes[0].surfaces[0];
    int inv = 0;
    for (std::size_t i = 0; i + 2 < skin.indices.size(); i += 3) {
        const std::uint32_t a = skin.indices[i + 0];
        const std::uint32_t b = skin.indices[i + 1];
        const std::uint32_t c = skin.indices[i + 2];
        const Vec3 rn = cross3(rest_pos[b] - rest_pos[a], rest_pos[c] - rest_pos[a]);
        if (dot3(rn, rn) <= 1e-18) {
            continue;
        }
        const Vec3 dn =
            cross3(deformed_pos[b] - deformed_pos[a], deformed_pos[c] - deformed_pos[a]);
        if (dot3(rn, dn) <= 0.0) {
            ++inv;
        }
    }
    return inv;
}

std::size_t landmark_idx(std::string_view name) {
    const auto& names = world::standard_landmark_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) {
            return i;
        }
    }
    FAIL("unknown landmark " << name);
    return 0;
}

}

TEST_CASE("standard head: empty standard face matches base rest bit-exactly") {
    const auto base = scene3d::stand_in_base();
    const world::CharacterFace face = parse_face_json(R"({"format": 1, "head": "standard"})");
    const auto built = scene3d::build_standard_head(*base, face, no_files());
    REQUIRE_MESSAGE(built.ok(), built.error().message);
    const std::vector<Vec3> base_pos = scene3d::base_rest_positions(*base);
    REQUIRE(built.value().rest.size() == base_pos.size());
    CHECK(std::memcmp(built.value().rest.data(), base_pos.data(), base_pos.size() * sizeof(Vec3)) ==
          0);
    CHECK(built.value().warnings.empty());
    CHECK(built.value().model.meshes[0].blend_shapes.size() == 56);
}

TEST_CASE("standard head: identity, regions, drags, sculpt and asymmetry layers work") {
    const auto base = scene3d::stand_in_base();
    const std::vector<Vec3> base_pos = scene3d::base_rest_positions(*base);
    const std::vector<double> mean = scene3d::measure_face(*base, base_pos);
    const std::uint32_t nose_v = base->landmarks[landmark_idx("nose_base_2")];

    {
        const world::CharacterFace face =
            parse_face_json(R"({"format": 1, "head": "standard", "identity": {"mode_00": 1}})");
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        const Vec3 diff = built.value().rest[nose_v] - base_pos[nose_v];
        const double mm = std::sqrt(dot3(diff, diff)) * 1000.0;
        CHECK(mm == doctest::Approx(3.0).epsilon(0.02));
    }

    {
        const world::CharacterFace face =
            parse_face_json(R"({"format": 1, "head": "standard", "regions": {"mouth_width": 4}})");
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        const auto midx = world::face_slider_index("mouth_width");
        REQUIRE(midx.has_value());
        CHECK(built.value().measures[*midx] - mean[*midx] == doctest::Approx(4.0).epsilon(0.03));
    }

    {
        const world::CharacterFace face = parse_face_json(
            R"({"format": 1, "head": "standard", "drags": [{"landmark": "nose_base_2", "offset_mm": [0, 0, 2]}]})");
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        REQUIRE(built.value().drags.size() == 1);
        CHECK(built.value().drags[0].remaining_mm < 0.1);
    }

    {
        scene3d::Model sculpt_model = base->rest;
        sculpt_model.meshes[0].blend_shapes = {"sculpt"};
        sculpt_model.meshes[0].blend_weights = {0.0F};
        for (auto& surf : sculpt_model.meshes[0].surfaces) {
            scene3d::SurfaceBlendShape target;
            target.positions.assign(surf.vertices.size(), {0.0F, 0.0F, 0.0F});
            surf.blend_shapes = {std::move(target)};
        }
        constexpr std::uint32_t kTargetVert = 42;
        sculpt_model.meshes[0].surfaces[0].blend_shapes[0].positions[kTargetVert] = {0.0F, 0.0F,
                                                                                     0.001F};
        const auto glb = scene3d::write_glb(sculpt_model, "faces/s.sculpt.glb", no_files());
        REQUIRE(glb.ok());
        const scene3d::ModelReader reader = [&](std::string_view p) -> slash::Result<std::string> {
            if (p == "faces/s.sculpt.glb") {
                return glb.value();
            }
            return slash::make_error(slash::ErrorCode::NotFound, "missing");
        };
        const world::CharacterFace face =
            parse_face_json(R"({"format": 1, "head": "standard", "sculpt": "faces/s.sculpt.glb"})");
        const auto built = scene3d::build_standard_head(*base, face, reader);
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        CHECK(to_float(built.value().rest[kTargetVert].z - base_pos[kTargetVert].z) ==
              doctest::Approx(0.001).epsilon(1e-4));
        CHECK(built.value().out_of_space_mm > 0.0);

        scene3d::Model wrong_model = sculpt_model;
        wrong_model.meshes[0].surfaces[0].vertices.pop_back();
        wrong_model.meshes[0].surfaces[0].indices.clear();
        wrong_model.meshes[0].surfaces[0].blend_shapes[0].positions.pop_back();
        const auto bad_glb = scene3d::write_glb(wrong_model, "faces/bad.sculpt.glb", no_files());
        REQUIRE(bad_glb.ok());
        const scene3d::ModelReader bad_reader =
            [&](std::string_view p) -> slash::Result<std::string> {
            if (p == "faces/bad.sculpt.glb") {
                return bad_glb.value();
            }
            return slash::make_error(slash::ErrorCode::NotFound, "missing");
        };
        const world::CharacterFace bad_face = parse_face_json(
            R"({"format": 1, "head": "standard", "sculpt": "faces/bad.sculpt.glb"})");
        const auto bad_built = scene3d::build_standard_head(*base, bad_face, bad_reader);
        CHECK_FALSE(bad_built.ok());
        CHECK(bad_built.error().message.find("/sculpt") != std::string::npos);

        scene3d::Model two_target_model = sculpt_model;
        two_target_model.meshes[0].blend_shapes.emplace_back("second");
        two_target_model.meshes[0].blend_weights.push_back(0.0F);
        for (auto& surf : two_target_model.meshes[0].surfaces) {
            scene3d::SurfaceBlendShape extra;
            extra.positions.assign(surf.vertices.size(), {0.0F, 0.0F, 0.0F});
            surf.blend_shapes.push_back(std::move(extra));
        }
        const auto two_glb =
            scene3d::write_glb(two_target_model, "faces/two.sculpt.glb", no_files());
        REQUIRE(two_glb.ok());
        const scene3d::ModelReader two_reader =
            [&](std::string_view p) -> slash::Result<std::string> {
            if (p == "faces/two.sculpt.glb") {
                return two_glb.value();
            }
            return slash::make_error(slash::ErrorCode::NotFound, "missing");
        };
        const world::CharacterFace two_face = parse_face_json(
            R"({"format": 1, "head": "standard", "sculpt": "faces/two.sculpt.glb"})");
        const auto two_built = scene3d::build_standard_head(*base, two_face, two_reader);
        CHECK_FALSE(two_built.ok());
        CHECK(two_built.error().message.find("/sculpt") != std::string::npos);
    }

    {
        const world::CharacterFace face =
            parse_face_json(R"({"format": 1, "head": "standard", "asymmetry": 0.5, "seed": 3})");
        const auto a = scene3d::build_standard_head(*base, face, no_files());
        const auto b = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE(a.ok());
        REQUIRE(b.ok());
        CHECK(std::memcmp(a.value().rest.data(), b.value().rest.data(),
                          a.value().rest.size() * sizeof(Vec3)) == 0);
        bool differs = false;
        for (std::size_t i = 0; i < base->region_sliders.size(); ++i) {
            const std::string& nm = base->region_sliders[i].name;
            if (nm.ends_with("_l") && base->region_sliders[i].sigma > 0.0) {
                const std::string rn = nm.substr(0, nm.size() - 2) + "_r";
                if (const auto ridx = world::face_slider_index(rn);
                    ridx && base->region_sliders[*ridx].sigma > 0.0) {
                    if (std::abs((a.value().measures[i] - mean[i]) -
                                 (a.value().measures[*ridx] - mean[*ridx])) > 1e-4) {
                        differs = true;
                        break;
                    }
                }
            }
        }
        CHECK(differs);
    }

    {
        const world::CharacterFace drag_only = parse_face_json(
            R"({"format": 1, "head": "standard", "drags": [{"landmark": "eye_l_0", "offset_mm": [0, 0, 1]}]})");
        const world::CharacterFace drag_and_asym = parse_face_json(
            R"({"format": 1, "head": "standard", "drags": [{"landmark": "eye_l_0", "offset_mm": [0, 0, 1]}], "asymmetry": 0.8, "seed": 5})");
        const auto d_only = scene3d::build_standard_head(*base, drag_only, no_files());
        const auto d_asym = scene3d::build_standard_head(*base, drag_and_asym, no_files());
        REQUIRE(d_only.ok());
        REQUIRE(d_asym.ok());
        CHECK(d_only.value().weights == d_asym.value().weights);
        CHECK(d_only.value().drags[0].remaining_mm ==
              doctest::Approx(d_asym.value().drags[0].remaining_mm));
    }

    {
        const world::CharacterFace brow_tilt =
            parse_face_json(R"({"format": 1, "head": "standard", "regions": {"brow.tilt": 0.5}})");
        const world::CharacterFace eyes_tilt =
            parse_face_json(R"({"format": 1, "head": "standard", "regions": {"eyes.tilt": 0.5}})");
        const auto bt = scene3d::build_standard_head(*base, brow_tilt, no_files());
        const auto et = scene3d::build_standard_head(*base, eyes_tilt, no_files());
        REQUIRE(bt.ok());
        REQUIRE(et.ok());
        CHECK(std::memcmp(bt.value().rest.data(), et.value().rest.data(),
                          bt.value().rest.size() * sizeof(Vec3)) != 0);
        const std::uint32_t bl4 = base->landmarks[landmark_idx("brow_l_4")];
        const std::uint32_t br4 = base->landmarks[landmark_idx("brow_r_4")];
        CHECK(bt.value().rest[bl4].y > base_pos[bl4].y);
        CHECK(bt.value().rest[br4].y > base_pos[br4].y);
        const auto bhl = world::face_slider_index("brow_ridge_height_l");
        const auto bhr = world::face_slider_index("brow_ridge_height_r");
        REQUIRE(bhl.has_value());
        REQUIRE(bhr.has_value());
        CHECK((bt.value().measures[*bhl] - bt.value().measures[*bhr]) ==
              doctest::Approx(mean[*bhl] - mean[*bhr]).epsilon(0.05));
    }

    {
        const auto mw_idx = world::face_slider_index("mouth_width");
        REQUIRE(mw_idx.has_value());
        const auto& mw = base->region_sliders[*mw_idx];
        REQUIRE(mw.sigma > 0.0);
        REQUIRE(mw.safe_limit > 0.0);
        const world::CharacterFace over_alias = parse_face_json(
            R"({"format": 1, "head": "standard", "regions": {"mouth.width": 1.2}})");
        const auto built = scene3d::build_standard_head(*base, over_alias, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        REQUIRE(built.value().warnings.size() == 1);
        CHECK(built.value().warnings[0].pointer == "/regions/mouth.width");
        CHECK(built.value().warnings[0].sigmas ==
              doctest::Approx((1.2 * mw.safe_limit) / mw.sigma).epsilon(1e-4));
    }

    {
        const world::CharacterFace face = parse_face_json(
            R"({"format": 1, "head": "standard", "shape_space": "faces/studio.shapes.json"})");
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        CHECK_FALSE(built.ok());
        CHECK(built.error().message.find("face.learn") != std::string::npos);
    }
}

TEST_CASE("standard head: Review Focus 4 extreme sliders and conflicting drags") {
    const auto base = scene3d::stand_in_base();
    const std::vector<Vec3> base_pos = scene3d::base_rest_positions(*base);
    const auto model_skin_pos = [](const scene3d::Model& m) {
        std::vector<Vec3> pos;
        const auto& verts = m.meshes[0].surfaces[0].vertices;
        pos.reserve(verts.size());
        for (const auto& v : verts) {
            pos.push_back({static_cast<real_t>(v.position[0]), static_cast<real_t>(v.position[1]),
                           static_cast<real_t>(v.position[2])});
        }
        return pos;
    };

    for (const double sign : {5.0, -5.0}) {
        for (const scene3d::RegionSlider& slider : base->region_sliders) {
            if (slider.sigma <= 0.0) {
                continue;
            }
            world::CharacterFace face;
            face.head = "standard";
            face.regions.emplace_back(slider.name, static_cast<float>(sign * slider.sigma));
            const auto built = scene3d::build_standard_head(*base, face, no_files());
            REQUIRE_MESSAGE(built.ok(), slider.name << ": " << built.error().message);
            REQUIRE_MESSAGE(built.value().warnings.size() == 1, slider.name);
            CHECK(built.value().warnings[0].pointer == "/regions/" + slider.name);
            CHECK(built.value().warnings[0].sigmas == doctest::Approx(5.0).epsilon(0.05));
            CHECK_MESSAGE(
                count_skin_inversions(*base, base_pos, model_skin_pos(built.value().model)) == 0,
                slider.name << " inverted float32 skin triangles at " << sign << " sigma");
        }
    }

    {
        const world::CharacterFace face = parse_face_json(
            R"({"format": 1, "head": "standard", "drags": [{"landmark": "nose_base_2", "offset_mm": [0, 0, 10]}, {"landmark": "nose_base_2", "offset_mm": [0, 0, -10]}]})");
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        REQUIRE(built.value().drags.size() == 2);
        CHECK(built.value().drags[0].remaining_mm == doctest::Approx(10.0).epsilon(0.05));
        CHECK(built.value().drags[1].remaining_mm == doctest::Approx(10.0).epsilon(0.05));
        CHECK(count_skin_inversions(*base, base_pos, model_skin_pos(built.value().model)) == 0);
    }

    for (const double z_mm : {50.0, -50.0}) {
        world::CharacterFace face;
        face.head = "standard";
        face.drags.push_back({.landmark = "nose_base_2",
                              .offset_mm = {static_cast<real_t>(0.0), static_cast<real_t>(0.0),
                                            static_cast<real_t>(z_mm)}});
        const auto built = scene3d::build_standard_head(*base, face, no_files());
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        CHECK_FALSE(built.value().warnings.empty());
        CHECK(count_skin_inversions(*base, base_pos, model_skin_pos(built.value().model)) == 0);
    }
}
