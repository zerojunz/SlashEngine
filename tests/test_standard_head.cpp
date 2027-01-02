#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/humanoid.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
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
        CHECK(built.error().message.find("/shape_space") != std::string::npos);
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

namespace {

Vec3 skin_vertex(const scene3d::Model& model, const std::vector<world::Affine3D>& globals,
                 const slash::render::Vertex3D& v, const scene3d::VertexWeights& w) {
    const Vec3 p{static_cast<real_t>(v.position[0]), static_cast<real_t>(v.position[1]),
                 static_cast<real_t>(v.position[2])};
    if (model.skins.empty()) {
        return p;
    }
    const scene3d::ModelSkin& skin = model.skins[0];
    Vec3 out{};
    float sum = 0.0F;
    for (std::size_t k = 0; k < w.joints.size(); ++k) {
        if (w.weights[k] <= 0.0F || w.joints[k] >= skin.joints.size()) {
            continue;
        }
        const std::size_t node = skin.joints[w.joints[k]];
        const world::Affine3D xform = globals[node] * skin.inverse_binds[w.joints[k]];
        out = out + (xform.apply(p) * static_cast<real_t>(w.weights[k]));
        sum += w.weights[k];
    }
    return sum > 0.0F ? out : p;
}

double max_collar_stitch_gap(const scene3d::Model& model,
                             const std::vector<world::Affine3D>& globals) {
    REQUIRE_FALSE(model.meshes.empty());
    const scene3d::ModelMesh& mesh = model.meshes[0];
    REQUIRE(mesh.surfaces.size() >= 2);
    const scene3d::ModelSurface& body_skin = mesh.surfaces[0];
    std::size_t head_skin_idx = 1;
    for (std::size_t s = 1; s < mesh.surfaces.size(); ++s) {
        if (mesh.surfaces[s].material >= 0 &&
            static_cast<std::size_t>(mesh.surfaces[s].material) < model.materials.size() &&
            model.materials[static_cast<std::size_t>(mesh.surfaces[s].material)].name ==
                "head_skin") {
            head_skin_idx = s;
            break;
        }
    }
    const scene3d::ModelSurface& head_skin = mesh.surfaces[head_skin_idx];

    std::vector<std::size_t> stitch_top_indices;
    for (std::size_t i = body_skin.vertices.size(); i-- > 0;) {
        if (body_skin.vertices[i].uv[1] == 1.0F) {
            stitch_top_indices.push_back(i);
        } else {
            break;
        }
    }
    REQUIRE(stitch_top_indices.size() >= 12);

    std::vector<Vec3> head_rest;
    std::vector<Vec3> head_posed;
    head_rest.reserve(head_skin.vertices.size());
    head_posed.reserve(head_skin.vertices.size());
    for (std::size_t i = 0; i < head_skin.vertices.size(); ++i) {
        const auto& v = head_skin.vertices[i];
        head_rest.push_back({static_cast<real_t>(v.position[0]), static_cast<real_t>(v.position[1]),
                             static_cast<real_t>(v.position[2])});
        head_posed.push_back(skin_vertex(model, globals, v, head_skin.weights[i]));
    }

    double worst = 0.0;
    for (const std::size_t bi : stitch_top_indices) {
        const auto& bv = body_skin.vertices[bi];
        const Vec3 br{static_cast<real_t>(bv.position[0]), static_cast<real_t>(bv.position[1]),
                      static_cast<real_t>(bv.position[2])};
        std::size_t best_hi = 0;
        double best_d2 = std::numeric_limits<double>::infinity();
        for (std::size_t hi = 0; hi < head_rest.size(); ++hi) {
            const Vec3 d = head_rest[hi] - br;
            const double d2 = dot3(d, d);
            if (d2 < best_d2) {
                best_d2 = d2;
                best_hi = hi;
            }
        }
        const Vec3 bp = skin_vertex(model, globals, bv, body_skin.weights[bi]);
        const Vec3 diff = head_posed[best_hi] - bp;
        worst = std::max(worst, std::sqrt(dot3(diff, diff)));
    }
    return worst;
}

}

TEST_CASE("standard head on character: head width, Review Focus 5, byte identity and baked load") {
    scene3d::install_standard_head_source();
    const auto base = scene3d::stand_in_base();
    scene3d::set_face_base_source(
        [base]() -> slash::Result<std::shared_ptr<const scene3d::FaceBase>> { return base; });
    struct ResetSource {
        ~ResetSource() { scene3d::set_face_base_source({}); }
    } reset_source;

    {
        auto doc = json::parse(
            R"({"format": 1, "name": "Hero", "face": {"head": "standard", "regions": {"mouth_width": 4}}})");
        REQUIRE(doc.ok());
        auto recipe = world::parse_character(doc.value(), {});
        REQUIRE(recipe.ok());
        auto built_head = scene3d::build_standard_head(*base, recipe.value().face, no_files());
        REQUIRE(built_head.ok());
        const world::StandardHeadInfo info = scene3d::standard_head_info(built_head.value());
        const world::CharacterMeasures m = world::character_measures(recipe.value(), info);

        auto model = scene3d::build_character(recipe.value(), no_files());
        REQUIRE_MESSAGE(model.ok(), model.error().message);
        REQUIRE(model.value().meshes.size() == 1);
        CHECK(model.value().meshes[0].blend_shapes.size() == 56);

        const scene3d::ModelSurface* head_skin = nullptr;
        for (const scene3d::ModelSurface& surf : model.value().meshes[0].surfaces) {
            if (surf.material >= 0 &&
                model.value().materials[static_cast<std::size_t>(surf.material)].name ==
                    "head_skin") {
                head_skin = &surf;
                break;
            }
        }
        REQUIRE(head_skin != nullptr);
        float min_x = std::numeric_limits<float>::infinity();
        float max_x = -std::numeric_limits<float>::infinity();
        for (const slash::render::Vertex3D& v : head_skin->vertices) {
            if (v.position[1] >= m.head_base - 0.005F) {
                min_x = std::min(min_x, v.position[0]);
                max_x = std::max(max_x, v.position[0]);
            }
        }
        CHECK(static_cast<double>(max_x - min_x) == doctest::Approx(info.width).epsilon(1e-6));
    }

    for (const auto& [height, build] :
         std::array<std::pair<double, double>, 2>{{{1.1, 0.2}, {2.1, 0.85}}}) {
        const std::string text =
            std::string(R"({"format": 1, "name": "Body", "body": {"height": )") +
            std::to_string(height) + ", \"build\": " + std::to_string(build) +
            R"(}, "face": {"head": "standard"}})";
        auto doc = json::parse(text);
        REQUIRE(doc.ok());
        auto recipe = world::parse_character(doc.value(), {});
        REQUIRE(recipe.ok());
        auto model = scene3d::build_character(recipe.value(), no_files());
        REQUIRE_MESSAGE(model.ok(), model.error().message);

        const std::vector<scene3d::NodePose> rest = scene3d::rest_pose(model.value());
        const std::vector<world::Affine3D> rest_globals =
            scene3d::node_globals(model.value(), rest);
        CHECK(max_collar_stitch_gap(model.value(), rest_globals) < 0.0001);

        std::vector<scene3d::NodePose> turned = rest;
        std::size_t head_node = model.value().nodes.size();
        for (std::size_t i = 0; i < model.value().nodes.size(); ++i) {
            if (model.value().nodes[i].name == "Head") {
                head_node = i;
                break;
            }
        }
        REQUIRE(head_node < model.value().nodes.size());
        const float half = 0.5F * (30.0F * std::numbers::pi_v<float> / 180.0F);
        const slash::Vec2f cs = slash::cos_sin(half);
        const slash::Quat rot{0.0F, cs.y, 0.0F, cs.x};
        const slash::Quat r0 = turned[head_node].rotation;
        turned[head_node].rotation = {
            (rot.w * r0.x) + (rot.x * r0.w) + (rot.y * r0.z) - (rot.z * r0.y),
            (rot.w * r0.y) - (rot.x * r0.z) + (rot.y * r0.w) + (rot.z * r0.x),
            (rot.w * r0.z) + (rot.x * r0.y) - (rot.y * r0.x) + (rot.z * r0.w),
            (rot.w * r0.w) - (rot.x * r0.x) - (rot.y * r0.y) - (rot.z * r0.z),
        };
        const std::vector<world::Affine3D> turned_globals =
            scene3d::node_globals(model.value(), turned);
        CHECK(max_collar_stitch_gap(model.value(), turned_globals) < 0.0001);
    }

    {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() / "slash_std_head_char_focus5";
        std::filesystem::remove_all(root);
        struct Cleanup {
            std::filesystem::path p;
            ~Cleanup() { std::filesystem::remove_all(p); }
        } cleanup{root};
        std::filesystem::create_directories(root / "characters");
        REQUIRE(
            slash::platform::write_file(
                (root / "main.scene.json").string(),
                R"({"format": 1, "entities": {"target": {"components": {"Transform3D": {"position": [2, 1.6, 2]}}}}})")
                .ok());
        REQUIRE(slash::platform::write_file(
                    (root / "characters" / "hero.character.json").string(),
                    R"({"format": 1, "name": "Hero", "face": {"head": "standard"}})")
                    .ok());
        world::ComponentRegistry components;
        world::register_builtin_components(components);
        slash::command::Registry commands;
        slash::command::register_builtin_commands(commands);
        slash::command::SessionOptions opts;
        opts.project_root = root.string();
        opts.capture_logs = false;
        opts.face_data = "stand_in";
        slash::command::Session session(components, commands, opts);
        auto opened =
            session.call("scene.open", json::parse(R"({"path": "main.scene.json"})").value());
        REQUIRE_MESSAGE(opened.ok, opened.message);

        auto placed = session.call(
            "character.place",
            json::parse(
                R"({"recipe": "characters/hero.character.json", "id": "hero", "at": [0, 0, 0], "look_at": "target", "flesh": true})")
                .value());
        REQUIRE_MESSAGE(placed.ok, placed.message);
        const entt::entity look_l = session.world().find("hero_look_left");
        const entt::entity look_r = session.world().find("hero_look_right");
        REQUIRE((look_l != entt::null));
        REQUIRE((look_r != entt::null));
        CHECK(session.world().ecs().all_of<world::BoneLookAt3D>(look_l));
        CHECK(session.world().ecs().all_of<world::BoneLookAt3D>(look_r));
        CHECK(session.world().ecs().all_of<world::Flesh3D>(session.world().find("hero")));

        auto stepped = session.call("step", json::parse(R"({"ticks": 2})").value());
        REQUIRE_MESSAGE(stepped.ok, stepped.message);

        auto ragdoll = session.call(
            "ragdoll.generate",
            json::parse(R"({"id": "hero", "fit": "skin", "out": "characters/hero.ragdoll.json"})")
                .value());
        REQUIRE_MESSAGE(ragdoll.ok, ragdoll.message);
        CHECK(ragdoll.value.find("humanoid")->as_bool());
        auto rag_text =
            slash::platform::read_file((root / "characters" / "hero.ragdoll.json").string());
        REQUIRE(rag_text.ok());
        CHECK(rag_text.value().find("\"Head\"") != std::string::npos);

        auto char_doc =
            json::parse(R"({"format": 1, "name": "Hero", "face": {"head": "standard"}})");
        REQUIRE(char_doc.ok());
        auto char_recipe = world::parse_character(char_doc.value(), {});
        REQUIRE(char_recipe.ok());
        auto char_model = scene3d::build_character(char_recipe.value(), no_files());
        REQUIRE(char_model.ok());
        const scene3d::BoneMap bone_map = scene3d::auto_map_bones(char_model.value());
        CHECK(bone_map.contains("Head"));
        CHECK(bone_map.contains("Neck"));
        CHECK(bone_map.contains("Jaw"));
        CHECK(bone_map.contains("LeftEye"));
        CHECK(bone_map.contains("RightEye"));
    }

    {
        auto doc = json::parse(
            R"({"format": 1, "name": "ProcRef", "body": {"height": 1.75, "build": 0.5}})");
        REQUIRE(doc.ok());
        auto recipe = world::parse_character(doc.value(), {});
        REQUIRE(recipe.ok());
        auto m1 = scene3d::build_character(recipe.value(), no_files());
        auto m2 = scene3d::build_character(recipe.value(), no_files());
        REQUIRE(m1.ok());
        REQUIRE(m2.ok());
        auto g1 = scene3d::write_glb(m1.value(), "proc.glb", no_files());
        auto g2 = scene3d::write_glb(m2.value(), "proc.glb", no_files());
        REQUIRE(g1.ok());
        REQUIRE(g2.ok());
        constexpr std::string_view kProceduralReferenceSha256 =
            "7d7e3d2b3a051a18f15de7114d31ee97f6fa2d992bcb994a68ed5293004c419f";
        CHECK(slash::sha256_hex(g1.value()) == kProceduralReferenceSha256);
        CHECK(slash::sha256_hex(g2.value()) == kProceduralReferenceSha256);
        CHECK(g1.value().size() == 2898256U);
    }

    {
        world::CharacterFace std_face;
        std_face.head = "standard";
        auto built_head = scene3d::build_standard_head(*base, std_face, no_files());
        REQUIRE(built_head.ok());
        auto glb = scene3d::write_glb(scene3d::exportable_head_model(built_head.value()),
                                      "characters/mira.head.glb", no_files());
        REQUIRE(glb.ok());
        const std::string baked_bytes = std::move(glb).value();

        const char* old_env = SDL_getenv_unsafe("SLASH_FACE_DATA");
        const std::optional<std::string> saved_env =
            old_env != nullptr ? std::optional<std::string>(old_env) : std::nullopt;
        SDL_unsetenv_unsafe("SLASH_FACE_DATA");
        scene3d::set_face_base_source({});

        bool saw_missing = false;
        const slash::log::Sink prev_sink = slash::log::sink();
        slash::log::set_sink([&](slash::log::Level /*level*/, std::string_view line) {
            if (line.find("face_data_missing") != std::string_view::npos) {
                saw_missing = true;
            }
        });

        const std::string char_json =
            R"({"format": 1, "name": "Mira", "face": {"head": "standard", "baked": "characters/mira.head.glb"}})";
        const scene3d::ModelReader reader =
            [&](std::string_view path) -> slash::Result<std::string> {
            if (path == "characters/mira.head.glb") {
                return baked_bytes;
            }
            return slash::make_error(slash::ErrorCode::NotFound, "missing");
        };
        auto loaded = scene3d::load_model(char_json, "characters/mira.character.json", reader);

        auto baked_doc = json::parse(char_json);
        REQUIRE(baked_doc.ok());
        auto baked_recipe = world::parse_character(baked_doc.value(), {});
        REQUIRE(baked_recipe.ok());
        const world::FileReader world_reader =
            [&](std::string_view path) -> slash::Result<std::string> {
            if (path == "characters/mira.head.glb") {
                return baked_bytes;
            }
            return slash::make_error(slash::ErrorCode::NotFound, "missing");
        };
        const world::CharacterMeasures baked_measures =
            world::character_measures(baked_recipe.value(), world_reader);
        const std::vector<world::CutoutBone> baked_cutout =
            world::character_cutout(baked_recipe.value(), {}, world_reader);
        auto baked_head = scene3d::resolve_standard_head(baked_recipe.value().face, reader);
        REQUIRE_MESSAGE(baked_head.ok(), baked_head.error().message);
        const world::StandardHeadInfo baked_info = scene3d::standard_head_info(baked_head.value());
        const world::CharacterMeasures expected_baked_measures =
            world::character_measures(baked_recipe.value(), baked_info);
        world::CharacterRecipe proc_recipe = baked_recipe.value();
        proc_recipe.face.head = "procedural";
        proc_recipe.face.baked.clear();
        const world::CharacterMeasures proc_measures = world::character_measures(proc_recipe);

        slash::log::set_sink(prev_sink);
        if (saved_env) {
            SDL_setenv_unsafe("SLASH_FACE_DATA", saved_env->c_str(), 1);
        }

        REQUIRE_MESSAGE(loaded.ok(), loaded.error().message);
        CHECK_FALSE(saw_missing);
        CHECK(loaded.value().meshes[0].blend_shapes.size() == 56);
        CHECK(baked_measures.head_height == doctest::Approx(expected_baked_measures.head_height));
        CHECK(baked_measures.neck_radius == doctest::Approx(expected_baked_measures.neck_radius));
        CHECK(std::abs(baked_measures.head_height - proc_measures.head_height) > 0.01F);
        const auto head_bone_it =
            std::find_if(baked_cutout.begin(), baked_cutout.end(),
                         [](const world::CutoutBone& b) { return b.name == "head"; });
        REQUIRE(head_bone_it != baked_cutout.end());
        REQUIRE(head_bone_it->shapes.size() >= 2U);
        CHECK(head_bone_it->shapes[1].points.size() ==
              baked_info.profile.points.size() - baked_info.profile.mouth_index + 1U);
    }
}

TEST_CASE(
    "standard head on character: open curved-collar bust stitches cleanly across body sizes") {
    scene3d::install_standard_head_source();
    auto bust_base = std::make_shared<scene3d::FaceBase>(*scene3d::stand_in_base());
    scene3d::ModelSurface& skin = bust_base->rest.meshes[0].surfaces[0];
    skin.vertices.clear();
    skin.indices.clear();
    skin.weights.clear();

    constexpr int kRings = 16;
    constexpr int kSegs = 24;
    for (int r = 0; r < kRings; ++r) {
        const double t = static_cast<double>(r) / static_cast<double>(kRings - 1);
        double base_y = 0.0;
        double rad = 0.06;
        if (t <= 0.30) {
            const double u = t / 0.30;
            base_y = -0.15 + (0.14 * u);
            rad = 0.16 - (0.10 * u);
        } else if (t <= 0.50) {
            const double u = (t - 0.30) / 0.20;
            base_y = -0.01 + (0.04 * u);
            rad = 0.060 + (0.005 * u);
        } else {
            const double u = (t - 0.50) / 0.50;
            base_y = 0.03 + (0.20 * u);
            const slash::Vec2f su = slash::cos_sin(static_cast<float>(u * std::numbers::pi));
            rad = 0.065 + (0.030 * static_cast<double>(su.y));
        }
        for (int s = 0; s < kSegs; ++s) {
            const auto a = static_cast<float>((2.0 * std::numbers::pi * static_cast<double>(s)) /
                                              static_cast<double>(kSegs));
            const slash::Vec2f cs = slash::cos_sin(a);
            const double y_curve = (r == 0) ? (-0.063 * static_cast<double>(cs.x)) : 0.0;
            const double y = base_y + y_curve;
            const double x = rad * static_cast<double>(cs.y);
            const double z = rad * static_cast<double>(cs.x);
            slash::render::Vertex3D v{};
            v.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
            const double len = std::max(1e-6, std::sqrt((x * x) + (z * z)));
            v.normal = {static_cast<float>(x / len), 0.0F, static_cast<float>(z / len)};
            v.tangent = {1.0F, 0.0F, 0.0F, 1.0F};
            v.uv = {static_cast<float>(s) / static_cast<float>(kSegs), static_cast<float>(t)};
            skin.vertices.push_back(v);
            scene3d::VertexWeights w{};
            w.joints = {0, 1, 0, 0};
            w.weights = {t < 0.45 ? 1.0F : 0.0F, t < 0.45 ? 0.0F : 1.0F, 0.0F, 0.0F};
            skin.weights.push_back(w);
        }
    }
    for (int r = 0; r + 1 < kRings; ++r) {
        for (int s = 0; s < kSegs; ++s) {
            const auto i00 = static_cast<std::uint32_t>((r * kSegs) + s);
            const auto i01 = static_cast<std::uint32_t>((r * kSegs) + ((s + 1) % kSegs));
            const auto i10 = static_cast<std::uint32_t>(((r + 1) * kSegs) + s);
            const auto i11 = static_cast<std::uint32_t>(((r + 1) * kSegs) + ((s + 1) % kSegs));
            skin.indices.push_back(i00);
            skin.indices.push_back(i01);
            skin.indices.push_back(i11);
            skin.indices.push_back(i00);
            skin.indices.push_back(i11);
            skin.indices.push_back(i10);
        }
    }

    const auto pick_nearest = [&](float tx, float ty, float tz) -> std::uint32_t {
        std::uint32_t best = 0;
        double best_d2 = std::numeric_limits<double>::infinity();
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(skin.vertices.size()); ++i) {
            const auto& p = skin.vertices[i].position;
            const auto dx = static_cast<double>(p[0] - tx);
            const auto dy = static_cast<double>(p[1] - ty);
            const auto dz = static_cast<double>(p[2] - tz);
            const double d2 = (dx * dx) + (dy * dy) + (dz * dz);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = i;
            }
        }
        return best;
    };
    const std::uint32_t nose_tip_idx = pick_nearest(0.0F, 0.13F, 0.10F);
    skin.vertices[nose_tip_idx].position[2] = 0.145F;
    const std::uint32_t nose_base_idx = pick_nearest(0.0F, 0.11F, 0.09F);
    skin.vertices[nose_base_idx].position[2] = 0.110F;
    for (std::uint32_t& lm : bust_base->landmarks) {
        lm = 0;
    }
    bust_base->landmarks[landmark_idx("jaw_08")] = pick_nearest(0.0F, 0.04F, 0.08F);
    bust_base->landmarks[landmark_idx("lip_outer_3")] = pick_nearest(0.0F, 0.09F, 0.09F);
    bust_base->landmarks[landmark_idx("nose_bridge_3")] = nose_tip_idx;
    bust_base->landmarks[landmark_idx("nose_base_2")] = nose_base_idx;
    bust_base->landmarks[landmark_idx("tragus_l")] = pick_nearest(0.08F, 0.12F, 0.0F);
    bust_base->landmarks[landmark_idx("tragus_r")] = pick_nearest(-0.08F, 0.12F, 0.0F);
    bust_base->rest.meshes[0].blend_shapes.clear();
    bust_base->identity.clear();
    bust_base->expressions.clear();
    bust_base->region_sliders.clear();
    bust_base->regions.assign(skin.vertices.size(), scene3d::FaceRegion::Cheeks);

    const std::shared_ptr<const scene3d::FaceBase> const_bust = bust_base;
    scene3d::set_face_base_source(
        [const_bust]() -> slash::Result<std::shared_ptr<const scene3d::FaceBase>> {
            return const_bust;
        });
    struct ResetSource {
        ~ResetSource() { scene3d::set_face_base_source({}); }
    } reset_source;

    world::CharacterFace std_face;
    std_face.head = "standard";
    auto built_head = scene3d::build_standard_head(*bust_base, std_face, no_files());
    REQUIRE_MESSAGE(built_head.ok(), built_head.error().message);
    const world::StandardHeadInfo info = scene3d::standard_head_info(built_head.value());
    CHECK(info.neck_radius >= 0.055F);
    CHECK(info.neck_radius <= 0.075F);
    CHECK(info.neck_length >= 0.03F);
    float max_prof_x = -std::numeric_limits<float>::infinity();
    for (const slash::Vec2& pt : info.profile.points) {
        max_prof_x = std::max(max_prof_x, to_float(pt.x));
    }
    CHECK(max_prof_x > 0.11F);

    for (const auto& [height, build] :
         std::array<std::pair<double, double>, 3>{{{1.1, 0.2}, {1.75, 0.5}, {2.1, 0.85}}}) {
        const std::string text =
            std::string(R"({"format": 1, "name": "BustBody", "body": {"height": )") +
            std::to_string(height) + ", \"build\": " + std::to_string(build) +
            R"(}, "face": {"head": "standard"}})";
        auto doc = json::parse(text);
        REQUIRE(doc.ok());
        auto recipe = world::parse_character(doc.value(), {});
        REQUIRE(recipe.ok());
        const world::CharacterMeasures m = world::character_measures(recipe.value(), info);
        auto model = scene3d::build_character(recipe.value(), no_files());
        REQUIRE_MESSAGE(model.ok(), model.error().message);

        const std::vector<scene3d::NodePose> rest = scene3d::rest_pose(model.value());
        const std::vector<world::Affine3D> rest_globals =
            scene3d::node_globals(model.value(), rest);
        for (std::size_t i = 0; i < model.value().nodes.size(); ++i) {
            if (model.value().nodes[i].name == "LeftShoulder" ||
                model.value().nodes[i].name == "RightShoulder") {
                CHECK(std::abs(static_cast<double>(rest_globals[i].origin.x)) <
                      static_cast<double>(m.shoulder_half_width));
            }
        }
        CHECK(max_collar_stitch_gap(model.value(), rest_globals) < 0.0001);

        std::vector<scene3d::NodePose> turned = rest;
        std::size_t head_node = model.value().nodes.size();
        for (std::size_t i = 0; i < model.value().nodes.size(); ++i) {
            if (model.value().nodes[i].name == "Head") {
                head_node = i;
                break;
            }
        }
        REQUIRE(head_node < model.value().nodes.size());
        const float half = 0.5F * (30.0F * std::numbers::pi_v<float> / 180.0F);
        const slash::Vec2f cs = slash::cos_sin(half);
        const slash::Quat rot{0.0F, cs.y, 0.0F, cs.x};
        const slash::Quat r0 = turned[head_node].rotation;
        turned[head_node].rotation = {
            (rot.w * r0.x) + (rot.x * r0.w) + (rot.y * r0.z) - (rot.z * r0.y),
            (rot.w * r0.y) - (rot.x * r0.z) + (rot.y * r0.w) + (rot.z * r0.x),
            (rot.w * r0.z) + (rot.x * r0.y) - (rot.y * r0.x) + (rot.z * r0.w),
            (rot.w * r0.w) - (rot.x * r0.x) - (rot.y * r0.y) - (rot.z * r0.z),
        };
        const std::vector<world::Affine3D> turned_globals =
            scene3d::node_globals(model.value(), turned);
        CHECK(max_collar_stitch_gap(model.value(), turned_globals) < 0.0001);
    }
}

TEST_CASE("standard head skin material enables skin look, transmittance, and painted skin maps") {
    const auto base = scene3d::stand_in_base();
    world::CharacterFace face;
    face.head = "standard";
    face.skin.resolution = 512;
    const auto built = scene3d::build_standard_head(*base, face, {});
    REQUIRE_MESSAGE(built.ok(), built.error().message);
    const scene3d::Model& model = built.value().model;
    REQUIRE(!model.meshes.empty());
    REQUIRE(!model.meshes[0].surfaces.empty());
    const scene3d::ModelSurface& skin = model.meshes[0].surfaces[0];
    REQUIRE(skin.material >= 0);
    REQUIRE(static_cast<std::size_t>(skin.material) < model.materials.size());
    const scene3d::ModelMaterial& mat = model.materials[static_cast<std::size_t>(skin.material)];
    CHECK(mat.standard.look == "skin");
    CHECK(mat.standard.subsurface_enabled);
    CHECK(mat.standard.subsurface_transmittance_enabled);
    CHECK(mat.standard.skin_roughness_2 == doctest::Approx(0.62F));
    CHECK(mat.albedo_image >= 0);
    CHECK(mat.normal_image >= 0);
    CHECK(mat.cavity_image >= 0);
    CHECK(mat.scatter_image >= 0);
    REQUIRE(mat.roughness_image >= 0);
    REQUIRE(static_cast<std::size_t>(mat.roughness_image) < model.images.size());
    const slash::render::Image& rimg =
        model.images[static_cast<std::size_t>(mat.roughness_image)].image;
    REQUIRE(rimg.width > 0U);
    REQUIRE(rimg.height > 0U);

    double lip_sum = 0.0;
    std::size_t lip_count = 0;
    double cheek_sum = 0.0;
    std::size_t cheek_count = 0;
    for (std::size_t i = 0; i < skin.vertices.size() && i < base->regions.size(); ++i) {
        const auto r = base->regions[i];
        if (r != scene3d::FaceRegion::Mouth && r != scene3d::FaceRegion::Cheeks) {
            continue;
        }
        const auto& uv = skin.vertices[i].uv;
        const auto px = static_cast<std::uint32_t>(
            std::clamp(static_cast<int>(std::floor(uv[0] * static_cast<float>(rimg.width))), 0,
                       static_cast<int>(rimg.width - 1U)));
        const auto py = static_cast<std::uint32_t>(
            std::clamp(static_cast<int>(std::floor(uv[1] * static_cast<float>(rimg.height))), 0,
                       static_cast<int>(rimg.height - 1U)));
        const std::size_t off = ((static_cast<std::size_t>(py) * rimg.width) + px) * 4U;
        const double val = static_cast<double>(rimg.pixels[off + 1U]) / 255.0;
        if (r == scene3d::FaceRegion::Mouth) {
            lip_sum += val;
            ++lip_count;
        } else {
            cheek_sum += val;
            ++cheek_count;
        }
    }
    REQUIRE(lip_count > 0U);
    REQUIRE(cheek_count > 0U);
    const double lip_mean = lip_sum / static_cast<double>(lip_count);
    const double cheek_mean = cheek_sum / static_cast<double>(cheek_count);
    CAPTURE(lip_mean);
    CAPTURE(cheek_mean);
    CHECK(lip_mean < 0.32);
    CHECK(cheek_mean > 0.42);
    CHECK(lip_mean < cheek_mean);
}
