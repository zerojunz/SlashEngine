#include "fbx.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_join.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace slash {
namespace {

namespace fs = std::filesystem;

struct SyntheticData {
    fs::path dir;
    fs::path ict_dir;
    fs::path mhr_dir;

    ~SyntheticData() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string write_obj(const std::vector<std::array<double, 3>>& verts,
                      const std::vector<std::array<double, 2>>& uvs,
                      const std::vector<std::array<std::uint32_t, 3>>& tris) {
    std::ostringstream oss;
    oss.precision(9);
    for (const auto& v : verts) {
        oss << "v " << v[0] << ' ' << v[1] << ' ' << v[2] << '\n';
    }
    for (const auto& uv : uvs) {
        oss << "vt " << uv[0] << ' ' << uv[1] << '\n';
    }
    for (const auto& t : tris) {
        oss << "f " << (t[0] + 1) << '/' << (t[0] + 1) << ' ' << (t[1] + 1) << '/' << (t[1] + 1)
            << ' ' << (t[2] + 1) << '/' << (t[2] + 1) << '\n';
    }
    return oss.str();
}

SyntheticData make_synthetic_ict_and_mhr(std::string_view tag) {
    SyntheticData out;
    out.dir = fs::temp_directory_path() / ("slash-face-join-" + std::string(tag));
    std::error_code ec;
    fs::remove_all(out.dir, ec);
    out.ict_dir = out.dir / "ict";
    out.mhr_dir = out.dir / "mhr";
    fs::create_directories(out.ict_dir / "FaceXModel", ec);
    fs::create_directories(out.mhr_dir / "assets", ec);

    constexpr int kGrid = 40;
    constexpr double kRadius = 0.11;
    std::vector<std::array<double, 3>> ict_verts;
    std::vector<std::array<double, 2>> ict_uvs;
    std::vector<std::array<std::uint32_t, 3>> ict_tris;
    for (int y = 0; y < kGrid; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kGrid - 1);
        const double py = (v - 0.5) * 0.11;
        for (int x = 0; x < kGrid; ++x) {
            const double u = static_cast<double>(x) / static_cast<double>(kGrid - 1);
            const double px = (u - 0.5) * 0.11;
            const double r2 = (px * px) + (py * py);
            const double pz = std::sqrt(std::max(1e-6, (kRadius * kRadius) - r2));
            ict_verts.push_back({px, py, pz});
            ict_uvs.push_back({u, v});
        }
    }
    for (int y = 0; y < kGrid - 1; ++y) {
        for (int x = 0; x < kGrid - 1; ++x) {
            const auto a = static_cast<std::uint32_t>((y * kGrid) + x);
            const std::uint32_t b = a + 1U;
            const std::uint32_t c = a + static_cast<std::uint32_t>(kGrid);
            const std::uint32_t d = c + 1U;
            ict_tris.push_back({a, b, d});
            ict_tris.push_back({a, d, c});
        }
    }

    const fs::path fx = out.ict_dir / "FaceXModel";
    REQUIRE(platform::write_file((fx / "generic_neutral_mesh.obj").string(),
                                 write_obj(ict_verts, ict_uvs, ict_tris))
                .ok());

    for (int m = 0; m < 3; ++m) {
        auto shifted = ict_verts;
        for (std::size_t i = 0; i < shifted.size(); ++i) {
            const double dx = shifted[i][0] - (static_cast<double>(m - 1) * 0.02);
            const double dy = shifted[i][1];
            const double w = static_cast<double>(
                slash::exp(static_cast<float>(-((dx * dx) + (dy * dy)) / (2.0 * 0.025 * 0.025))));
            shifted[i][2] += 0.002 * w;
        }
        char name[32];
        std::snprintf(name, sizeof(name), "identity%03d.obj", m);
        REQUIRE(
            platform::write_file((fx / name).string(), write_obj(shifted, ict_uvs, ict_tris)).ok());
    }

    const auto write_expr = [&](const char* name, double cx, double dy_amp) {
        auto shifted = ict_verts;
        for (std::size_t i = 0; i < shifted.size(); ++i) {
            const double dx = shifted[i][0] - cx;
            const double dy = shifted[i][1] - 0.02;
            const double w = static_cast<double>(
                slash::exp(static_cast<float>(-((dx * dx) + (dy * dy)) / (2.0 * 0.015 * 0.015))));
            shifted[i][1] += dy_amp * w;
        }
        REQUIRE(
            platform::write_file((fx / name).string(), write_obj(shifted, ict_uvs, ict_tris)).ok());
    };
    write_expr("browInnerUp_L.obj", 0.015, 0.002);
    write_expr("browInnerUp_R.obj", -0.015, 0.002);

    std::vector<std::array<double, 3>> sp_verts;
    std::vector<std::array<std::uint32_t, 3>> sp_tris;
    {
        const double t = (1.0 + std::sqrt(5.0)) * 0.5;
        const auto add_norm = [&](double x, double y, double z) {
            const double l = std::sqrt((x * x) + (y * y) + (z * z));
            sp_verts.push_back({(x / l) * kRadius, (y / l) * kRadius, (z / l) * kRadius});
        };
        add_norm(-1, t, 0);
        add_norm(1, t, 0);
        add_norm(-1, -t, 0);
        add_norm(1, -t, 0);
        add_norm(0, -1, t);
        add_norm(0, 1, t);
        add_norm(0, -1, -t);
        add_norm(0, 1, -t);
        add_norm(t, 0, -1);
        add_norm(t, 0, 1);
        add_norm(-t, 0, -1);
        add_norm(-t, 0, 1);
        sp_tris = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                   {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                   {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                   {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}};
        for (int sub = 0; sub < 3; ++sub) {
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> cache;
            const auto mid = [&](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
                const auto key = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
                const auto it = cache.find(key);
                if (it != cache.end()) {
                    return it->second;
                }
                const auto idx = static_cast<std::uint32_t>(sp_verts.size());
                add_norm(sp_verts[a][0] + sp_verts[b][0], sp_verts[a][1] + sp_verts[b][1],
                         sp_verts[a][2] + sp_verts[b][2]);
                cache.emplace(key, idx);
                return idx;
            };
            std::vector<std::array<std::uint32_t, 3>> next;
            next.reserve(sp_tris.size() * 4);
            for (const auto& f : sp_tris) {
                const std::uint32_t ab = mid(f[0], f[1]);
                const std::uint32_t bc = mid(f[1], f[2]);
                const std::uint32_t ca = mid(f[2], f[0]);
                next.push_back({f[0], ab, ca});
                next.push_back({f[1], bc, ab});
                next.push_back({f[2], ca, bc});
                next.push_back({ab, bc, ca});
            }
            sp_tris = std::move(next);
        }
    }

    slash::test::Fbx fbx;
    fbx.unit_scale = 100.0;
    std::vector<double> pos;
    pos.reserve(sp_verts.size() * 3);
    for (const auto& v : sp_verts) {
        pos.push_back(v[0]);
        pos.push_back(v[1]);
        pos.push_back(v[2]);
    }
    std::vector<std::int32_t> polys;
    polys.reserve(sp_tris.size() * 3);
    for (const auto& f : sp_tris) {
        polys.push_back(static_cast<std::int32_t>(f[0]));
        polys.push_back(static_cast<std::int32_t>(f[1]));
        polys.push_back(-static_cast<std::int32_t>(f[2]) - 1);
    }
    fbx.geometry(100, "Skull", std::move(pos), std::move(polys));
    fbx.model(200, "SkullModel");
    fbx.connect(100, 200);
    fbx.connect(200, 0);

    fbx.bone(210, 211, "Neck", {0.0, -0.08, 0.0});
    fbx.bone(220, 221, "Head", {0.0, 0.0, 0.0});
    fbx.connect(210, 0);
    fbx.connect(220, 210);
    fbx.skin(230, 100, "HeadSkin");

    std::vector<std::int32_t> all_idx;
    std::vector<double> head_w;
    all_idx.reserve(sp_verts.size());
    head_w.reserve(sp_verts.size());
    for (std::size_t i = 0; i < sp_verts.size(); ++i) {
        all_idx.push_back(static_cast<std::int32_t>(i));
        head_w.push_back(1.0);
    }
    const std::vector<double> eye16 = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    fbx.cluster(231, 230, 220, all_idx, head_w, eye16, eye16);

    fbx.blend_deformer(300, "HeadShapes");
    fbx.connect(300, 100);
    for (int m = 0; m < 2; ++m) {
        std::vector<std::int32_t> idxs;
        std::vector<double> offs;
        for (std::size_t i = 0; i < sp_verts.size(); ++i) {
            idxs.push_back(static_cast<std::int32_t>(i));
            const double scale = m == 0 ? 0.015 : -0.012;
            offs.push_back(sp_verts[i][0] * scale);
            offs.push_back(sp_verts[i][1] * scale);
            offs.push_back(sp_verts[i][2] * scale);
        }
        fbx.blend_channel(310 + (m * 2), "mhr_head_0" + std::to_string(m), 0.0);
        fbx.blend_shape(311 + (m * 2), "mhr_head_0" + std::to_string(m), std::move(idxs),
                        std::move(offs));
        fbx.connect(311 + (m * 2), 310 + (m * 2));
        fbx.connect(310 + (m * 2), 300);
    }

    REQUIRE(
        platform::write_file((out.mhr_dir / "assets" / "lod1.fbx").string(), fbx.binary()).ok());
    return out;
}

Result<std::string> fs_reader(std::string_view path) {
    return platform::read_file(std::string(path));
}

double tri_min_angle_deg(Vec3 a, Vec3 b, Vec3 c) {
    const auto sub = [](Vec3 p, Vec3 q) {
        return std::array<double, 3>{static_cast<double>(p.x - q.x), static_cast<double>(p.y - q.y),
                                     static_cast<double>(p.z - q.z)};
    };
    const auto len = [](std::array<double, 3> v) {
        return std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
    };
    const auto dot3 = [](std::array<double, 3> u, std::array<double, 3> v) {
        return (u[0] * v[0]) + (u[1] * v[1]) + (u[2] * v[2]);
    };
    const auto angle = [&](std::array<double, 3> u, std::array<double, 3> v) {
        const double lu = len(u);
        const double lv = len(v);
        if (lu <= 1e-12 || lv <= 1e-12) {
            return 0.0;
        }
        const double cos_a = std::clamp(dot3(u, v) / (lu * lv), -1.0, 1.0);
        const double sin_a = std::sqrt(std::max(0.0, 1.0 - (cos_a * cos_a)));
        return static_cast<double>(
                   slash::atan2(static_cast<float>(sin_a), static_cast<float>(cos_a))) *
               (180.0 / std::numbers::pi);
    };
    const double a0 = angle(sub(b, a), sub(c, a));
    const double a1 = angle(sub(a, b), sub(c, b));
    const double a2 = angle(sub(a, c), sub(b, c));
    return std::min({a0, a1, a2});
}

}

TEST_CASE("face join: joins ICT face to MHR skull cleanly with closed manifold and disjoint UVs") {
    const SyntheticData data = make_synthetic_ict_and_mhr("join");
    const auto ict = scene3d::read_ict(data.ict_dir, fs_reader);
    REQUIRE_MESSAGE(ict.ok(), (ict.ok() ? "" : ict.error().message));
    const auto mhr = scene3d::read_mhr(data.mhr_dir, fs_reader);
    REQUIRE_MESSAGE(mhr.ok(), (mhr.ok() ? "" : mhr.error().message));

    const auto joined_res = scene3d::join_heads(ict.value(), mhr.value());
    REQUIRE_MESSAGE(joined_res.ok(), (joined_res.ok() ? "" : joined_res.error().message));
    const scene3d::Joined& joined = joined_res.value();

    CHECK(joined.from_ict.size() == 1600);
    CHECK(!joined.from_mhr.empty());
    CHECK(!joined.band.empty());

    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edge_counts;
    double min_area = 1e30;
    for (const auto& t : joined.triangles) {
        const auto add = [&](std::uint32_t u, std::uint32_t v) {
            edge_counts[u < v ? std::make_pair(u, v) : std::make_pair(v, u)] += 1;
        };
        add(t[0], t[1]);
        add(t[1], t[2]);
        add(t[2], t[0]);

        const Vec3& p0 = joined.positions[t[0]];
        const Vec3& p1 = joined.positions[t[1]];
        const Vec3& p2 = joined.positions[t[2]];
        const double ux = static_cast<double>(p1.x - p0.x);
        const double uy = static_cast<double>(p1.y - p0.y);
        const double uz = static_cast<double>(p1.z - p0.z);
        const double vx = static_cast<double>(p2.x - p0.x);
        const double vy = static_cast<double>(p2.y - p0.y);
        const double vz = static_cast<double>(p2.z - p0.z);
        const double cx = (uy * vz) - (uz * vy);
        const double cy = (uz * vx) - (ux * vz);
        const double cz = (ux * vy) - (uy * vx);
        const double area = 0.5 * std::sqrt((cx * cx) + (cy * cy) + (cz * cz));
        min_area = std::min(min_area, area);
    }
    int non_manifold_or_open = 0;
    for (const auto& [edge, count] : edge_counts) {
        if (count != 2) {
            ++non_manifold_or_open;
        }
    }
    CHECK(non_manifold_or_open == 0);
    CHECK(min_area > 0.0);

    for (const Vec2& uv : joined.uvs) {
        CHECK(static_cast<double>(uv.x) >= 0.0);
        CHECK(static_cast<double>(uv.x) <= 1.0);
        CHECK(static_cast<double>(uv.y) >= 0.0);
        CHECK(static_cast<double>(uv.y) <= 1.0);
    }

    constexpr int kRes = 512;
    std::vector<std::uint8_t> claims(static_cast<std::size_t>(kRes) * kRes, 0);
    int overlaps = 0;
    for (const auto& ut : joined.uv_triangles) {
        const std::array<double, 2> a = {static_cast<double>(joined.uvs[ut[0]].x) * kRes,
                                         static_cast<double>(joined.uvs[ut[0]].y) * kRes};
        const std::array<double, 2> b = {static_cast<double>(joined.uvs[ut[1]].x) * kRes,
                                         static_cast<double>(joined.uvs[ut[1]].y) * kRes};
        const std::array<double, 2> c = {static_cast<double>(joined.uvs[ut[2]].x) * kRes,
                                         static_cast<double>(joined.uvs[ut[2]].y) * kRes};
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a[0], b[0], c[0]}))));
        const int x1 =
            std::min(kRes - 1, static_cast<int>(std::ceil(std::max({a[0], b[0], c[0]}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a[1], b[1], c[1]}))));
        const int y1 =
            std::min(kRes - 1, static_cast<int>(std::ceil(std::max({a[1], b[1], c[1]}))));
        const double denom = ((b[1] - c[1]) * (a[0] - c[0])) + ((c[0] - b[0]) * (a[1] - c[1]));
        if (std::abs(denom) < 1e-9) {
            continue;
        }
        for (int y = y0; y <= y1; ++y) {
            const double py = static_cast<double>(y) + 0.5;
            for (int x = x0; x <= x1; ++x) {
                const double px = static_cast<double>(x) + 0.5;
                const double w0 =
                    (((b[1] - c[1]) * (px - c[0])) + ((c[0] - b[0]) * (py - c[1]))) / denom;
                const double w1 =
                    (((c[1] - a[1]) * (px - c[0])) + ((a[0] - c[0]) * (py - c[1]))) / denom;
                const double w2 = 1.0 - w0 - w1;
                if (w0 > 1e-4 && w1 > 1e-4 && w2 > 1e-4) {
                    const std::size_t idx =
                        (static_cast<std::size_t>(y) * kRes) + static_cast<std::size_t>(x);
                    if (claims[idx] > 0) {
                        ++overlaps;
                    }
                    claims[idx] += 1;
                }
            }
        }
    }
    CHECK(overlaps == 0);

    double min_band_angle = 180.0;
    const std::size_t band_start = joined.triangles.size() - 1;
    (void)band_start;
    std::set<std::uint32_t> ict_set(joined.from_ict.begin(), joined.from_ict.end());
    for (const auto& t : joined.triangles) {
        const int ict_cnt = (ict_set.contains(t[0]) ? 1 : 0) + (ict_set.contains(t[1]) ? 1 : 0) +
                            (ict_set.contains(t[2]) ? 1 : 0);
        if (ict_cnt == 1 || ict_cnt == 2) {
            min_band_angle = std::min(min_band_angle, tri_min_angle_deg(joined.positions[t[0]],
                                                                        joined.positions[t[1]],
                                                                        joined.positions[t[2]]));
        }
    }
    CHECK(min_band_angle >= 10.0);
}

TEST_CASE("face join: build_face_base carries modes, weights, expressions, mouth AO and is "
          "deterministic") {
    const SyntheticData data = make_synthetic_ict_and_mhr("base");
    const auto ict = scene3d::read_ict(data.ict_dir, fs_reader);
    REQUIRE(ict.ok());
    const auto mhr = scene3d::read_mhr(data.mhr_dir, fs_reader);
    REQUIRE(mhr.ok());

    jobs::Pool pool0(0);
    jobs::Pool pool4(4);
    const auto b0 = scene3d::build_face_base(ict.value(), mhr.value(), &pool0);
    REQUIRE_MESSAGE(b0.ok(), (b0.ok() ? "" : b0.error().message));
    const auto b4 = scene3d::build_face_base(ict.value(), mhr.value(), &pool4);
    REQUIRE(b4.ok());

    const scene3d::FaceBase& base = b0.value();
    REQUIRE(base.rest.meshes.size() == 1);
    CHECK(base.rest.meshes[0].surfaces.size() == 11);
    CHECK(base.identity.size() == 5);
    CHECK(base.expressions.size() == 56);
    CHECK(base.landmarks.size() == 76);
    CHECK(base.regions.size() == base.vertex_count());

    const auto& arkit = world::face_expression_names();
    for (std::size_t i = 0; i < arkit.size(); ++i) {
        CHECK(base.expressions[i].name == arkit[i]);
    }
    CHECK(base.expressions[52].name == "cheekRaiserLeft");
    CHECK(base.expressions[53].name == "cheekRaiserRight");
    CHECK(base.expressions[54].name == "pupilDilateLeft");
    CHECK(base.expressions[55].name == "pupilDilateRight");

    bool found_brow = false;
    for (const auto& expr : base.expressions) {
        if (expr.name == "browInnerUp") {
            found_brow = true;
            CHECK(!expr.vertices.empty());
        }
    }
    CHECK(found_brow);

    for (const auto& surf : base.rest.meshes[0].surfaces) {
        REQUIRE(surf.weights.size() == surf.vertices.size());
        for (const auto& vw : surf.weights) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 8; ++k) {
                sum += static_cast<double>(vw.weights[k]);
                if (vw.weights[k] > 0.0F) {
                    CHECK(vw.joints[k] < 5U);
                }
            }
            CHECK(std::abs(sum - 1.0) < 1e-5);
        }
    }

    const scene3d::ModelSurface& mouth = base.rest.meshes[0].surfaces[7];
    double max_z = -1e9;
    double min_z = 1e9;
    for (const auto& v : mouth.vertices) {
        max_z = std::max(max_z, static_cast<double>(v.position[2]));
        min_z = std::min(min_z, static_cast<double>(v.position[2]));
    }
    double lip_r = 0.0;
    double deep_r = 1.0;
    for (const auto& v : mouth.vertices) {
        const double r = static_cast<double>(v.rgba[0]) / 255.0;
        if (std::abs(static_cast<double>(v.position[2]) - max_z) < 1e-4) {
            lip_r = std::max(lip_r, r);
        }
        if (std::abs(static_cast<double>(v.position[2]) - min_z) < 1e-4) {
            deep_r = std::min(deep_r, r);
        }
    }
    CHECK(lip_r > 0.8);
    CHECK(deep_r < 0.35);

    const fs::path cache0 = data.dir / "cache0";
    const fs::path cache4 = data.dir / "cache4";
    REQUIRE(scene3d::write_face_base(b0.value(), cache0).ok());
    REQUIRE(scene3d::write_face_base(b4.value(), cache4).ok());

    const auto glb0 = platform::read_file((cache0 / "base.glb").string());
    const auto glb4 = platform::read_file((cache4 / "base.glb").string());
    REQUIRE(glb0.ok());
    REQUIRE(glb4.ok());
    CHECK(sha256_hex(glb0.value()) == sha256_hex(glb4.value()));

    const auto reloaded = scene3d::read_face_base(cache0);
    REQUIRE_MESSAGE(reloaded.ok(), (reloaded.ok() ? "" : reloaded.error().message));
    CHECK(reloaded.value()->identity.size() == base.identity.size());
    CHECK(reloaded.value()->expressions.size() == base.expressions.size());
    CHECK(reloaded.value()->landmarks == base.landmarks);
    CHECK(reloaded.value()->regions == base.regions);
    CHECK(reloaded.value()->vertex_count() == base.vertex_count());
}

}
