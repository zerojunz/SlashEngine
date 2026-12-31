#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_fit.hpp"
#include "slash/scene3d/surface_tree.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::Quat;
using slash::real_t;
using slash::to_float;
using slash::Vec2;
using slash::Vec3;

namespace {

double quat_angle_rad(Quat a, Quat b) {
    const double d = std::abs((static_cast<double>(a.x) * static_cast<double>(b.x)) +
                              (static_cast<double>(a.y) * static_cast<double>(b.y)) +
                              (static_cast<double>(a.z) * static_cast<double>(b.z)) +
                              (static_cast<double>(a.w) * static_cast<double>(b.w)));
    const double clamped = std::min(1.0, d);
    return 2.0 * static_cast<double>(slash::atan2(
                     static_cast<float>(std::sqrt(std::max(0.0, 1.0 - (clamped * clamped)))),
                     static_cast<float>(clamped)));
}

Quat euler_xyz_to_quat(Vec3 r) {
    const auto cx = slash::cos_sin(to_float(r.x) * 0.5F);
    const auto cy = slash::cos_sin(to_float(r.y) * 0.5F);
    const auto cz = slash::cos_sin(to_float(r.z) * 0.5F);
    const auto mul = [](Quat a, Quat b) -> Quat {
        return {
            (a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y),
            (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
            (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w),
            (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z),
        };
    };
    const Quat qx{cx.y, 0.0F, 0.0F, cx.x};
    const Quat qy{0.0F, cy.y, 0.0F, cy.x};
    const Quat qz{0.0F, 0.0F, cz.y, cz.x};
    return mul(qz, mul(qy, qx));
}

double vec_dist(Vec3 a, Vec3 b) {
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
    const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);
    const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
    return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
}

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

}

TEST_CASE(
    "face_fit: clean and align scan with landmarks, without landmarks, and cm/Z-up/hole/piece") {
    const auto base = scene3d::stand_in_base();
    const auto& lm_names = world::standard_landmark_names();

    scene3d::StandInScanOptions opts;
    opts.rotation_radians = {static_cast<real_t>(0.2), static_cast<real_t>(-0.1),
                             static_cast<real_t>(0.05)};
    opts.translation_mm = {static_cast<real_t>(3.0), static_cast<real_t>(-2.0),
                           static_cast<real_t>(5.0)};
    opts.scale = 1.05F;
    opts.noise_mm = 0.0F;
    opts.keep_triangles = 1.0F;
    const scene3d::StandInScan planted = scene3d::stand_in_scan(opts);

    const Quat expected_rot = euler_xyz_to_quat(opts.rotation_radians);
    const Vec3 expected_trans{static_cast<real_t>(0.003), static_cast<real_t>(-0.002),
                              static_cast<real_t>(0.005)};

    auto prepared = scene3d::prepare_scan(planted.scan);
    REQUIRE_MESSAGE(prepared.ok(), prepared.error().message);

    {
        std::vector<std::pair<std::string, Vec3>> given;
        for (const std::size_t idx :
             {std::size_t{8}, std::size_t{30}, std::size_t{36}, std::size_t{45}, std::size_t{48},
              std::size_t{54}, std::size_t{68}, std::size_t{69}}) {
            given.emplace_back(std::string(lm_names[idx]), planted.landmark_points[idx]);
        }
        auto aligned = scene3d::align_scan(*base, prepared.value(), given);
        REQUIRE_MESSAGE(aligned.ok(), aligned.error().message);
        const scene3d::Similarity recovered = aligned.value().to_base.inverse();
        CHECK(quat_angle_rad(recovered.rotation, expected_rot) < 0.002);
        CHECK(vec_dist(recovered.translation, expected_trans) * 1000.0 < 0.05);
        CHECK(std::abs(recovered.scale - 1.05) < 0.001);
        CHECK(aligned.value().guessed.size() == base->landmarks.size() - given.size());
    }

    {
        auto aligned = scene3d::align_scan(*base, prepared.value(), {});
        REQUIRE_MESSAGE(aligned.ok(), aligned.error().message);
        const scene3d::Similarity recovered = aligned.value().to_base.inverse();
        CHECK(quat_angle_rad(recovered.rotation, expected_rot) < 0.005);
        CHECK(vec_dist(recovered.translation, expected_trans) * 1000.0 < 0.2);
        CHECK(std::abs(recovered.scale - 1.05) < 0.003);
        CHECK(aligned.value().guessed.size() == base->landmarks.size());
    }

    {
        scene3d::Model dirty = planted.scan;
        scene3d::ModelSurface& surf = dirty.meshes[0].surfaces[0];

        const Vec3 scalp_hole_center{0.0F, 0.115F, 0.0F};
        const scene3d::Similarity to_dirty{expected_rot, expected_trans, 1.05};
        const Vec3 dirty_hole = to_dirty.apply(scalp_hole_center);
        std::vector<std::uint32_t> kept_idx;
        kept_idx.reserve(surf.indices.size());
        for (std::size_t i = 0; i + 2 < surf.indices.size(); i += 3) {
            const auto& p0 = surf.vertices[surf.indices[i + 0]].position;
            const auto& p1 = surf.vertices[surf.indices[i + 1]].position;
            const auto& p2 = surf.vertices[surf.indices[i + 2]].position;
            const Vec3 c{static_cast<real_t>((p0[0] + p1[0] + p2[0]) / 3.0F),
                         static_cast<real_t>((p0[1] + p1[1] + p2[1]) / 3.0F),
                         static_cast<real_t>((p0[2] + p1[2] + p2[2]) / 3.0F)};
            if (vec_dist(c, dirty_hole) < 0.015) {
                continue;
            }
            kept_idx.push_back(surf.indices[i + 0]);
            kept_idx.push_back(surf.indices[i + 1]);
            kept_idx.push_back(surf.indices[i + 2]);
        }
        const std::size_t head_tris = kept_idx.size() / 3U;
        surf.indices = std::move(kept_idx);

        for (slash::render::Vertex3D& v : surf.vertices) {
            const float x = v.position[0] * 100.0F;
            const float y = v.position[1] * 100.0F;
            const float z = v.position[2] * 100.0F;
            v.position = {x, -z, y};
        }

        const auto floater_base = static_cast<std::uint32_t>(surf.vertices.size());
        constexpr int kGrid = 10;
        for (int gy = 0; gy <= kGrid; ++gy) {
            for (int gx = 0; gx <= kGrid; ++gx) {
                slash::render::Vertex3D v{};
                v.position = {40.0F + (static_cast<float>(gx) * 0.2F),
                              40.0F + (static_cast<float>(gy) * 0.2F), 40.0F};
                v.normal = {0.0F, 0.0F, 1.0F};
                surf.vertices.push_back(v);
            }
        }
        for (int gy = 0; gy < kGrid; ++gy) {
            for (int gx = 0; gx < kGrid; ++gx) {
                const auto i00 = floater_base + static_cast<std::uint32_t>((gy * (kGrid + 1)) + gx);
                const auto i10 = i00 + 1U;
                const auto i01 = i00 + static_cast<std::uint32_t>(kGrid + 1);
                const auto i11 = i01 + 1U;
                surf.indices.push_back(i00);
                surf.indices.push_back(i10);
                surf.indices.push_back(i11);
                surf.indices.push_back(i00);
                surf.indices.push_back(i11);
                surf.indices.push_back(i01);
            }
        }
        REQUIRE(surf.indices.size() / 3U == head_tris + 200U);

        auto clean = scene3d::prepare_scan(dirty);
        REQUIRE_MESSAGE(clean.ok(), clean.error().message);
        CHECK(clean.value().indices.size() / 3U == head_tris);

        auto aligned = scene3d::align_scan(*base, clean.value(), {});
        REQUIRE_MESSAGE(aligned.ok(), aligned.error().message);

        const auto z_up_rot = slash::cos_sin(static_cast<float>(std::numbers::pi * 0.25));
        const Quat q_zup{z_up_rot.y, 0.0F, 0.0F, z_up_rot.x};
        const scene3d::Similarity zup_cm{q_zup, {}, 100.0};
        const scene3d::Similarity expected_base_to_dirty = zup_cm.compose(to_dirty);
        const scene3d::Similarity recovered = aligned.value().to_base.inverse();
        const scene3d::Similarity err = aligned.value().to_base.compose(expected_base_to_dirty);
        CHECK(quat_angle_rad(err.rotation, Quat{0.0F, 0.0F, 0.0F, 1.0F}) < 0.005);
        CHECK(vec_dist(err.translation, Vec3{}) * 1000.0 < 0.3);
        CHECK(std::abs(recovered.scale - 105.0) < 0.5);
    }
}

TEST_CASE("face_fit: fit_shape recovers planted weights and mean head returns zero") {
    const auto base = scene3d::stand_in_base();
    const auto& lm_names = world::standard_landmark_names();

    {
        scene3d::StandInScanOptions opts;
        opts.weights = {1.5F, -1.0F, 0.5F, 0.0F, 2.0F, 0.0F, -0.5F, 1.0F};
        opts.rotation_radians = {static_cast<real_t>(0.1), static_cast<real_t>(-0.08),
                                 static_cast<real_t>(0.04)};
        opts.translation_mm = {static_cast<real_t>(2.0), static_cast<real_t>(-1.5),
                               static_cast<real_t>(3.0)};
        opts.scale = 1.02F;
        opts.noise_mm = 0.05F;
        opts.keep_triangles = 0.85F;
        opts.seed = 7;
        const scene3d::StandInScan scan = scene3d::stand_in_scan(opts);

        auto prepared = scene3d::prepare_scan(scan.scan);
        REQUIRE(prepared.ok());
        std::vector<std::pair<std::string, Vec3>> given;
        for (const std::size_t idx : {std::size_t{8}, std::size_t{30}, std::size_t{36},
                                      std::size_t{45}, std::size_t{48}, std::size_t{54}}) {
            given.emplace_back(std::string(lm_names[idx]), scan.landmark_points[idx]);
        }
        auto aligned = scene3d::align_scan(*base, prepared.value(), given);
        REQUIRE(aligned.ok());
        auto fit = scene3d::fit_shape(*base, prepared.value(), aligned.value(), 8);
        REQUIRE_MESSAGE(fit.ok(), fit.error().message);
        REQUIRE(fit.value().round_mean_mm.size() == 8);
        for (std::size_t i = 1; i < fit.value().round_mean_mm.size(); ++i) {
            CHECK(fit.value().round_mean_mm[i] <= fit.value().round_mean_mm[i - 1] + 1e-6);
        }
        REQUIRE(fit.value().weights.size() >= opts.weights.size());
        for (std::size_t m = 0; m < opts.weights.size(); ++m) {
            CHECK(std::abs(fit.value().weights[m] - static_cast<double>(opts.weights[m])) < 0.05);
        }
    }

    {
        scene3d::StandInScanOptions opts;
        opts.noise_mm = 0.0F;
        opts.keep_triangles = 1.0F;
        const scene3d::StandInScan mean_scan = scene3d::stand_in_scan(opts);
        auto prepared = scene3d::prepare_scan(mean_scan.scan);
        REQUIRE(prepared.ok());
        auto aligned = scene3d::align_scan(*base, prepared.value(), {});
        REQUIRE(aligned.ok());
        auto fit = scene3d::fit_shape(*base, prepared.value(), aligned.value(), 8);
        REQUIRE(fit.ok());
        for (const double w : fit.value().weights) {
            CHECK(std::abs(w) < 0.02);
        }
    }
}

TEST_CASE("face_fit: refine_fit captures out-of-space bump, excludes hole, keeps interior rigid") {
    const auto base = scene3d::stand_in_base();
    const scene3d::ModelSurface& skin = base->rest.meshes[0].surfaces[0];

    {
        scene3d::StandInScanOptions opts;
        opts.noise_mm = 0.0F;
        opts.keep_triangles = 1.0F;
        scene3d::StandInScan scan = scene3d::stand_in_scan(opts);
        auto prepared = scene3d::prepare_scan(scan.scan);
        REQUIRE(prepared.ok());
        scene3d::ScanMesh bumped = std::move(prepared).value();

        const Vec3 bump_center{0.035F, 0.015F, 0.075F};
        for (std::size_t i = 0; i < bumped.positions.size(); ++i) {
            const double d = vec_dist(bumped.positions[i], bump_center);
            if (d < 0.018) {
                const double t = d / 0.018;
                const double h = 0.0015 * (1.0 - (t * t)) * (1.0 - (t * t));
                bumped.positions[i].x +=
                    static_cast<real_t>(static_cast<double>(bumped.normals[i].x) * h);
                bumped.positions[i].y +=
                    static_cast<real_t>(static_cast<double>(bumped.normals[i].y) * h);
                bumped.positions[i].z +=
                    static_cast<real_t>(static_cast<double>(bumped.normals[i].z) * h);
            }
        }

        scene3d::ShapeFit zero_fit;
        zero_fit.weights.assign(base->identity.size(), 0.0);
        auto refined = scene3d::refine_fit(*base, bumped, zero_fit, 6);
        REQUIRE_MESSAGE(refined.ok(), refined.error().message);
        REQUIRE(refined.value().round_mean_mm.size() == 6);
        for (std::size_t r = 1; r < refined.value().round_mean_mm.size(); ++r) {
            CHECK(refined.value().round_mean_mm[r] <= refined.value().round_mean_mm[r - 1] + 1e-6);
        }
        CHECK(refined.value().round_mean_mm.back() < 0.15);

        const scene3d::SurfaceTree tree(bumped.positions, bumped.indices);
        std::vector<double> dists_mm;
        dists_mm.reserve(skin.vertices.size());
        for (std::size_t v = 0; v < skin.vertices.size(); ++v) {
            const Vec3 p{
                static_cast<real_t>(skin.vertices[v].position[0]) + refined.value().offsets[v].x,
                static_cast<real_t>(skin.vertices[v].position[1]) + refined.value().offsets[v].y,
                static_cast<real_t>(skin.vertices[v].position[2]) + refined.value().offsets[v].z};
            const auto hit = tree.closest(p);
            REQUIRE(hit.has_value());
            dists_mm.push_back(hit->distance * 1000.0);
        }
        std::sort(dists_mm.begin(), dists_mm.end());
        const double p95 = dists_mm[(dists_mm.size() * 95U) / 100U];
        CHECK(p95 < 0.4);

        REQUIRE(refined.value().offsets.size() == base->vertex_count());
        for (std::size_t v = skin.vertices.size(); v < refined.value().offsets.size(); ++v) {
            CHECK(refined.value().offsets[v].x == static_cast<real_t>(0));
            CHECK(refined.value().offsets[v].y == static_cast<real_t>(0));
            CHECK(refined.value().offsets[v].z == static_cast<real_t>(0));
        }
    }

    {
        scene3d::StandInScanOptions opts;
        opts.noise_mm = 0.0F;
        opts.keep_triangles = 1.0F;
        scene3d::StandInScan scan = scene3d::stand_in_scan(opts);
        auto prepared = scene3d::prepare_scan(scan.scan);
        REQUIRE(prepared.ok());
        scene3d::ScanMesh holed = std::move(prepared).value();

        const Vec3 hole_center{0.0F, 0.115F, 0.0F};
        std::vector<std::uint32_t> kept;
        kept.reserve(holed.indices.size());
        for (std::size_t i = 0; i + 2 < holed.indices.size(); i += 3) {
            const Vec3 p0 = holed.positions[holed.indices[i + 0]];
            const Vec3 p1 = holed.positions[holed.indices[i + 1]];
            const Vec3 p2 = holed.positions[holed.indices[i + 2]];
            const Vec3 c{(p0.x + p1.x + p2.x) / static_cast<real_t>(3),
                         (p0.y + p1.y + p2.y) / static_cast<real_t>(3),
                         (p0.z + p1.z + p2.z) / static_cast<real_t>(3)};
            if (vec_dist(c, hole_center) < 0.015) {
                continue;
            }
            kept.push_back(holed.indices[i + 0]);
            kept.push_back(holed.indices[i + 1]);
            kept.push_back(holed.indices[i + 2]);
        }
        holed.indices = std::move(kept);

        scene3d::ShapeFit zero_fit;
        zero_fit.weights.assign(base->identity.size(), 0.0);
        auto refined = scene3d::refine_fit(*base, holed, zero_fit, 6);
        REQUIRE(refined.ok());
        CHECK(!refined.value().unfitted.empty());
        for (const std::uint32_t u : refined.value().unfitted) {
            CHECK(refined.value().offsets[u].x == static_cast<real_t>(0));
            CHECK(refined.value().offsets[u].y == static_cast<real_t>(0));
            CHECK(refined.value().offsets[u].z == static_cast<real_t>(0));
        }
        CHECK(refined.value().round_mean_mm.back() < 0.15);
    }
}

TEST_CASE("face_fit: bake_face_maps checker albedo, bump normal/disp, scale estimation, "
          "determinism and size limits") {
    const auto base = scene3d::stand_in_base();
    const scene3d::ModelSurface& skin = base->rest.meshes[0].surfaces[0];

    scene3d::StandInScanOptions opts;
    opts.noise_mm = 0.0F;
    opts.keep_triangles = 1.0F;
    const scene3d::StandInScan scan = scene3d::stand_in_scan(opts);
    auto prepared = scene3d::prepare_scan(scan.scan);
    REQUIRE(prepared.ok());

    std::vector<Vec3> fitted(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        fitted[i] = {static_cast<real_t>(skin.vertices[i].position[0]),
                     static_cast<real_t>(skin.vertices[i].position[1]),
                     static_cast<real_t>(skin.vertices[i].position[2])};
    }

    {
        scene3d::FaceBakeOptions bad_opts;
        bad_opts.size = 9000;
        bad_opts.delight = false;
        auto bad = scene3d::bake_face_maps(*base, fitted, prepared.value(), {}, bad_opts);
        CHECK_FALSE(bad.ok());
    }

    {
        constexpr std::uint32_t kTex = 128;
        render::Image checker;
        checker.width = kTex;
        checker.height = kTex;
        checker.srgb = true;
        checker.pixels.resize(static_cast<std::size_t>(kTex) * kTex * 4U);
        for (std::uint32_t y = 0; y < kTex; ++y) {
            for (std::uint32_t x = 0; x < kTex; ++x) {
                const bool odd = (((x / 16U) + (y / 16U)) & 1U) != 0U;
                const std::size_t off = (static_cast<std::size_t>(y) * kTex + x) * 4U;
                checker.pixels[off + 0] = odd ? 220 : 40;
                checker.pixels[off + 1] = odd ? 180 : 60;
                checker.pixels[off + 2] = odd ? 150 : 90;
                checker.pixels[off + 3] = 255;
            }
        }
        scene3d::ScanMaps smaps;
        smaps.albedo = checker;

        scene3d::FaceBakeOptions bopts;
        bopts.size = 128;
        bopts.delight = false;

        slash::jobs::Pool pool1(1);
        slash::jobs::Pool pool4(4);
        auto b1 = scene3d::bake_face_maps(*base, fitted, prepared.value(), smaps, bopts, &pool1);
        auto b4 = scene3d::bake_face_maps(*base, fitted, prepared.value(), smaps, bopts, &pool4);
        REQUIRE_MESSAGE(b1.ok(), b1.error().message);
        REQUIRE_MESSAGE(b4.ok(), b4.error().message);
        CHECK(b1.value().albedo.pixels == b4.value().albedo.pixels);
        CHECK(b1.value().normal.pixels == b4.value().normal.pixels);
        CHECK(b1.value().roughness.pixels == b4.value().roughness.pixels);
        CHECK(b1.value().displacement.values == b4.value().displacement.values);

        std::size_t checked = 0;
        for (std::size_t k = 0; k < 4000 && checked < 1000; ++k) {
            const std::uint64_t h = splitmix64(k + 101U);
            const std::uint32_t x = static_cast<std::uint32_t>(h % kTex);
            const std::uint32_t y = static_cast<std::uint32_t>((h >> 16U) % kTex);
            const std::uint32_t bx = x % 16U;
            const std::uint32_t by = y % 16U;
            if (bx < 2U || bx > 13U || by < 2U || by > 13U) {
                continue;
            }
            const std::size_t off = (static_cast<std::size_t>(y) * kTex + x) * 4U;
            for (std::size_t c = 0; c < 3; ++c) {
                CHECK(std::abs(static_cast<int>(b1.value().albedo.pixels[off + c]) -
                               static_cast<int>(checker.pixels[off + c])) <= 1);
            }
            ++checked;
        }
        CHECK(checked == 1000);
    }

    {
        scene3d::ScanMesh patch;
        constexpr int kN = 16;
        constexpr double kSpan = 0.020;
        for (int j = 0; j <= kN; ++j) {
            for (int i = 0; i <= kN; ++i) {
                const double u = static_cast<double>(i) / static_cast<double>(kN);
                const double v = static_cast<double>(j) / static_cast<double>(kN);
                patch.positions.push_back({static_cast<real_t>((u - 0.5) * kSpan),
                                           static_cast<real_t>((0.5 - v) * kSpan), 0.0F});
                patch.uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(v)});
                patch.normals.push_back({0.0F, 0.0F, 1.0F});
            }
        }
        for (int j = 0; j < kN; ++j) {
            for (int i = 0; i < kN; ++i) {
                const auto i00 = static_cast<std::uint32_t>((j * (kN + 1)) + i);
                const auto i10 = i00 + 1U;
                const auto i01 = i00 + static_cast<std::uint32_t>(kN + 1);
                const auto i11 = i01 + 1U;
                patch.indices.push_back(i00);
                patch.indices.push_back(i01);
                patch.indices.push_back(i10);
                patch.indices.push_back(i10);
                patch.indices.push_back(i01);
                patch.indices.push_back(i11);
            }
        }

        scene3d::FaceBase patch_base;
        patch_base.key = "patch";
        scene3d::ModelSurface psurf;
        psurf.vertices.resize(patch.positions.size());
        for (std::size_t i = 0; i < patch.positions.size(); ++i) {
            psurf.vertices[i].position = {to_float(patch.positions[i].x),
                                          to_float(patch.positions[i].y),
                                          to_float(patch.positions[i].z)};
            psurf.vertices[i].normal = {0.0F, 0.0F, 1.0F};
            psurf.vertices[i].uv = {to_float(patch.uvs[i].x), to_float(patch.uvs[i].y)};
        }
        psurf.indices = patch.indices;
        scene3d::ModelMesh pmesh;
        pmesh.surfaces.push_back(std::move(psurf));
        patch_base.rest.meshes.push_back(std::move(pmesh));

        constexpr std::uint32_t kD = 256;
        render::Image disp;
        disp.width = kD;
        disp.height = kD;
        disp.pixels.resize(static_cast<std::size_t>(kD) * kD * 4U);
        constexpr double kRadiusU = 0.0015 / kSpan;
        for (std::uint32_t y = 0; y < kD; ++y) {
            const double v = (static_cast<double>(y) + 0.5) / static_cast<double>(kD);
            for (std::uint32_t x = 0; x < kD; ++x) {
                const double u = (static_cast<double>(x) + 0.5) / static_cast<double>(kD);
                const double du = u - 0.5;
                const double dv = v - 0.5;
                const double r2 = ((du * du) + (dv * dv)) / (kRadiusU * kRadiusU);
                const double bump = r2 < 1.0 ? 0.5 * (1.0 - r2) * (1.0 - r2) : 0.0;
                const auto g = static_cast<std::uint8_t>(std::llround((0.5 + bump) * 255.0));
                const std::size_t off = (static_cast<std::size_t>(y) * kD + x) * 4U;
                disp.pixels[off + 0] = g;
                disp.pixels[off + 1] = g;
                disp.pixels[off + 2] = g;
                disp.pixels[off + 3] = 255;
            }
        }

        scene3d::ScanMaps smaps;
        smaps.displacement = disp;
        smaps.displacement_scale_m = 0.001;
        smaps.displacement_mid = 0.5;

        scene3d::FaceBakeOptions bopts;
        bopts.size = 256;
        bopts.delight = false;
        bopts.cast_mm = 4.0;

        auto baked = scene3d::bake_face_maps(patch_base, patch.positions, patch, smaps, bopts);
        REQUIRE_MESSAGE(baked.ok(), baked.error().message);

        const std::size_t center = (128U * 256U) + 128U;
        const double peak_mm =
            ((static_cast<double>(baked.value().displacement.values[center]) / 65535.0) - 0.5) *
            (2.0 * bopts.cast_mm);
        CHECK(peak_mm == doctest::Approx(0.5).epsilon(0.05));

        double max_right_x = -1.0;
        double min_left_x = 1.0;
        for (int dx = 4; dx <= 16; ++dx) {
            const std::size_t r_at = (128U * 256U) + static_cast<std::size_t>(128 + dx);
            const std::size_t l_at = (128U * 256U) + static_cast<std::size_t>(128 - dx);
            const double rx =
                (static_cast<double>(baked.value().normal.pixels[(r_at * 4U) + 0]) / 255.0) * 2.0 -
                1.0;
            const double lx =
                (static_cast<double>(baked.value().normal.pixels[(l_at * 4U) + 0]) / 255.0) * 2.0 -
                1.0;
            max_right_x = std::max(max_right_x, rx);
            min_left_x = std::min(min_left_x, lx);
        }
        CHECK(max_right_x > 0.1);
        CHECK(min_left_x < -0.1);

        render::Image synth_nrm;
        synth_nrm.width = kD;
        synth_nrm.height = kD;
        synth_nrm.pixels.resize(static_cast<std::size_t>(kD) * kD * 4U);
        constexpr double kTrueScale = 0.0008;
        for (std::uint32_t y = 0; y < kD; ++y) {
            for (std::uint32_t x = 0; x < kD; ++x) {
                const auto xm = x > 0 ? x - 1 : 0U;
                const auto xp = x + 1 < kD ? x + 1 : kD - 1U;
                const auto ym = y > 0 ? y - 1 : 0U;
                const auto yp = y + 1 < kD ? y + 1 : kD - 1U;
                const double gx = (static_cast<double>(disp.pixels[((y * kD) + xp) * 4U]) -
                                   static_cast<double>(disp.pixels[((y * kD) + xm) * 4U])) /
                                  255.0;
                const double gy = (static_cast<double>(disp.pixels[((yp * kD) + x) * 4U]) -
                                   static_cast<double>(disp.pixels[((ym * kD) + x) * 4U])) /
                                  255.0;
                const double step_m = (2.0 * kSpan) / static_cast<double>(kD);
                const double dh_dx = (kTrueScale * gx) / step_m;
                const double dh_dy = (kTrueScale * gy) / step_m;
                const double nx = -dh_dx;
                const double ny = -dh_dy;
                const double nz = 1.0;
                const double len = std::sqrt((nx * nx) + (ny * ny) + (nz * nz));
                const std::size_t off = (static_cast<std::size_t>(y) * kD + x) * 4U;
                synth_nrm.pixels[off + 0] =
                    static_cast<std::uint8_t>(std::llround(((nx / len) * 0.5 + 0.5) * 255.0));
                synth_nrm.pixels[off + 1] =
                    static_cast<std::uint8_t>(std::llround(((ny / len) * 0.5 + 0.5) * 255.0));
                synth_nrm.pixels[off + 2] =
                    static_cast<std::uint8_t>(std::llround(((nz / len) * 0.5 + 0.5) * 255.0));
                synth_nrm.pixels[off + 3] = 255;
            }
        }
        scene3d::ScanMaps est_maps;
        est_maps.displacement = disp;
        est_maps.normal = synth_nrm;
        const double est = scene3d::estimate_displacement_scale(patch, est_maps);
        CHECK(est == doctest::Approx(kTrueScale).epsilon(0.05));

        scene3d::FaceBase tiny_base;
        tiny_base.key = "tiny";
        scene3d::ModelSurface tsurf;
        tsurf.vertices.resize(3);
        tsurf.vertices[0].position = {0.0F, 0.0F, 0.0F};
        tsurf.vertices[1].position = {0.001F, 0.0F, 0.0F};
        tsurf.vertices[2].position = {0.0F, 0.001F, 0.0F};
        for (auto& v : tsurf.vertices) {
            v.normal = {0.0F, 0.0F, 1.0F};
        }
        tsurf.vertices[0].uv = {0.0F, 0.0F};
        tsurf.vertices[1].uv = {0.0005F, 0.0F};
        tsurf.vertices[2].uv = {0.0F, 0.0005F};
        tsurf.indices = {0, 1, 2};
        scene3d::ModelMesh tmesh;
        tmesh.surfaces.push_back(std::move(tsurf));
        tiny_base.rest.meshes.push_back(std::move(tmesh));
        std::vector<Vec3> tiny_fit{{0.0F, 0.0F, 0.0F}, {0.001F, 0.0F, 0.0F}, {0.0F, 0.001F, 0.0F}};
        scene3d::FaceBakeOptions opts8k;
        opts8k.size = 8192;
        opts8k.delight = false;
        auto ok8k = scene3d::bake_face_maps(tiny_base, tiny_fit, patch, {}, opts8k);
        REQUIRE_MESSAGE(ok8k.ok(), ok8k.error().message);
        CHECK(ok8k.value().albedo.width == 8192U);
        CHECK(ok8k.value().displacement.width == 8192U);
    }

    {
        constexpr std::uint32_t kTex = 64;
        render::Image shaded;
        shaded.width = kTex;
        shaded.height = kTex;
        shaded.srgb = true;
        shaded.pixels.resize(static_cast<std::size_t>(kTex) * kTex * 4U);
        for (std::uint32_t y = 0; y < kTex; ++y) {
            for (std::uint32_t x = 0; x < kTex; ++x) {
                const double u = (static_cast<double>(x) + 0.5) / static_cast<double>(kTex);
                const double shade = 0.4 + (0.6 * u);
                const std::size_t off = (static_cast<std::size_t>(y) * kTex + x) * 4U;
                shaded.pixels[off + 0] = static_cast<std::uint8_t>(std::llround(210.0 * shade));
                shaded.pixels[off + 1] = static_cast<std::uint8_t>(std::llround(165.0 * shade));
                shaded.pixels[off + 2] = static_cast<std::uint8_t>(std::llround(140.0 * shade));
                shaded.pixels[off + 3] = 255;
            }
        }
        scene3d::ScanMaps smaps;
        smaps.albedo = shaded;
        scene3d::FaceBakeOptions no_delight{.size = 64, .delight = false, .cast_mm = 4.0};
        scene3d::FaceBakeOptions with_delight{.size = 64, .delight = true, .cast_mm = 4.0};
        auto raw_bake = scene3d::bake_face_maps(*base, fitted, prepared.value(), smaps, no_delight);
        auto delit_bake =
            scene3d::bake_face_maps(*base, fitted, prepared.value(), smaps, with_delight);
        REQUIRE_MESSAGE(raw_bake.ok(), raw_bake.error().message);
        REQUIRE_MESSAGE(delit_bake.ok(), delit_bake.error().message);
        CHECK(raw_bake.value().albedo.pixels != delit_bake.value().albedo.pixels);
    }

    {
        scene3d::ScanMesh seamed;
        seamed.positions = {
            {-0.01F, -0.01F, 0.0F}, {0.0F, -0.01F, 0.004F}, {0.0F, 0.01F, 0.004F},
            {-0.01F, 0.01F, 0.0F},  {0.0F, -0.01F, 0.004F}, {0.01F, -0.01F, 0.0F},
            {0.01F, 0.01F, 0.0F},   {0.0F, 0.01F, 0.004F},
        };
        seamed.uvs = {
            {0.0F, 0.0F}, {0.4F, 0.0F}, {0.4F, 1.0F}, {0.0F, 1.0F},
            {0.6F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.6F, 1.0F},
        };
        seamed.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};

        render::Image disp;
        disp.width = 16;
        disp.height = 16;
        disp.pixels.resize(16U * 16U * 4U);
        for (std::uint32_t y = 0; y < 16U; ++y) {
            for (std::uint32_t x = 0; x < 16U; ++x) {
                const auto g = static_cast<std::uint8_t>(x < 8U ? 180U : 220U);
                const std::size_t off = ((y * 16U) + x) * 4U;
                disp.pixels[off + 0] = g;
                disp.pixels[off + 1] = g;
                disp.pixels[off + 2] = g;
                disp.pixels[off + 3] = 255;
            }
        }
        auto sub = scene3d::displace_scan(seamed, disp, 0.002, 0.5, 1);
        REQUIRE_MESSAGE(sub.ok(), sub.error().message);
        CHECK(vec_dist(sub.value().positions[1], sub.value().positions[4]) < 1e-6);
        CHECK(vec_dist(sub.value().positions[2], sub.value().positions[7]) < 1e-6);
        CHECK(vec_dist(sub.value().normals[1], sub.value().normals[4]) < 1e-5);
        CHECK(vec_dist(sub.value().normals[2], sub.value().normals[7]) < 1e-5);
    }
}
