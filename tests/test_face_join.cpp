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
#include <cstring>
#include <filesystem>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace slash {
namespace {

namespace fs = std::filesystem;

struct SyntheticData {
    fs::path dir;
    fs::path ict_dir;
    fs::path mhr_dir;
    std::vector<std::array<double, 3>> brow_l_delta;
    std::vector<std::array<double, 3>> brow_r_delta;

    ~SyntheticData() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string write_obj(const std::vector<std::array<double, 3>>& verts,
                      const std::vector<std::array<double, 2>>& uvs,
                      const std::vector<std::array<std::uint32_t, 3>>& tris,
                      const std::vector<std::array<std::uint32_t, 3>>& uv_tris) {
    std::ostringstream oss;
    oss.precision(9);
    for (const auto& v : verts) {
        oss << "v " << v[0] << ' ' << v[1] << ' ' << v[2] << '\n';
    }
    for (const auto& uv : uvs) {
        oss << "vt " << uv[0] << ' ' << uv[1] << '\n';
    }
    for (std::size_t ti = 0; ti < tris.size(); ++ti) {
        const auto& t = tris[ti];
        const auto& ut = uv_tris[ti];
        oss << "f " << (t[0] + 1) << '/' << (ut[0] + 1) << ' ' << (t[1] + 1) << '/' << (ut[1] + 1)
            << ' ' << (t[2] + 1) << '/' << (ut[2] + 1) << '\n';
    }
    return oss.str();
}

std::array<double, 3> rot_y_and_scale(std::array<double, 3> p, double angle_rad, double scale,
                                      std::array<double, 3> translate) {
    const Vec2f cs = cos_sin(static_cast<float>(angle_rad));
    const double c = static_cast<double>(cs.x);
    const double s = static_cast<double>(cs.y);
    const double rx = (c * p[0]) + (s * p[2]);
    const double ry = p[1];
    const double rz = (-s * p[0]) + (c * p[2]);
    return {(rx * scale) + translate[0], (ry * scale) + translate[1], (rz * scale) + translate[2]};
}

SyntheticData make_synthetic_ict_and_mhr(std::string_view tag, bool non_identity_ict = false) {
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
    std::vector<std::array<double, 3>> base_ict_verts;
    std::vector<std::array<double, 2>> ict_uvs;
    std::vector<std::array<std::uint32_t, 3>> ict_tris;
    std::vector<std::array<std::uint32_t, 3>> ict_uv_tris;

    for (int y = 0; y < kGrid; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kGrid - 1);
        const double py = (v - 0.5) * 0.11;
        for (int x = 0; x < kGrid; ++x) {
            const double u = static_cast<double>(x) / static_cast<double>(kGrid - 1);
            const double px = (u - 0.5) * 0.11;
            const double r2 = (px * px) + (py * py);
            const double pz = std::sqrt(std::max(1e-6, (kRadius * kRadius) - r2));
            base_ict_verts.push_back({px, py, pz});
            ict_uvs.push_back({u, v});
        }
    }
    const auto seam_uv_start = static_cast<std::uint32_t>(ict_uvs.size());
    for (int y = 0; y < kGrid; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kGrid - 1);
        ict_uvs.push_back({1.02, v});
    }
    for (int y = 0; y < kGrid - 1; ++y) {
        for (int x = 0; x < kGrid - 1; ++x) {
            const auto a = static_cast<std::uint32_t>((y * kGrid) + x);
            const std::uint32_t b = a + 1U;
            const std::uint32_t c = a + static_cast<std::uint32_t>(kGrid);
            const std::uint32_t d = c + 1U;
            ict_tris.push_back({a, b, d});
            ict_tris.push_back({a, d, c});
            if (x == kGrid - 2) {
                const std::uint32_t ub = seam_uv_start + static_cast<std::uint32_t>(y);
                const std::uint32_t ud = seam_uv_start + static_cast<std::uint32_t>(y + 1);
                ict_uv_tris.push_back({a, ub, ud});
                ict_uv_tris.push_back({a, ud, c});
            } else {
                ict_uv_tris.push_back({a, b, d});
                ict_uv_tris.push_back({a, d, c});
            }
        }
    }

    const double ict_angle = non_identity_ict ? 0.60 : 0.0;
    const double ict_scale = non_identity_ict ? 2.0 : 1.0;
    const std::array<double, 3> ict_trans = non_identity_ict
                                                ? std::array<double, 3>{0.03, -0.02, 0.04}
                                                : std::array<double, 3>{0.0, 0.0, 0.0};

    const auto xform_ict = [&](const std::vector<std::array<double, 3>>& pts) {
        std::vector<std::array<double, 3>> res(pts.size());
        for (std::size_t i = 0; i < pts.size(); ++i) {
            res[i] = rot_y_and_scale(pts[i], ict_angle, ict_scale, ict_trans);
        }
        return res;
    };

    const auto ict_verts = xform_ict(base_ict_verts);
    const fs::path fx = out.ict_dir / "FaceXModel";
    REQUIRE(platform::write_file((fx / "generic_neutral_mesh.obj").string(),
                                 write_obj(ict_verts, ict_uvs, ict_tris, ict_uv_tris))
                .ok());

    if (non_identity_ict) {
        const auto grid_v = [&](int gx, int gy) { return (gy * kGrid) + gx; };
        std::vector<int> lm(68, grid_v(20, 20));
        lm[8] = grid_v(20, 4);
        lm[21] = grid_v(16, 28);
        lm[22] = grid_v(24, 28);
        lm[30] = grid_v(20, 20);
        lm[36] = grid_v(6, 24);
        lm[39] = grid_v(12, 24);
        lm[42] = grid_v(27, 24);
        lm[45] = grid_v(33, 24);
        lm[48] = grid_v(14, 12);
        lm[54] = grid_v(26, 12);
        std::ostringstream mj;
        mj << "{\"idx_to_landmark_verts\":[";
        for (std::size_t i = 0; i < 68; ++i) {
            if (i > 0) {
                mj << ',';
            }
            mj << lm[i];
        }
        mj << "]}";
        REQUIRE(platform::write_file((fx / "vertex_indices.json").string(), mj.str()).ok());
    }

    for (int m = 0; m < 3; ++m) {
        auto shifted = base_ict_verts;
        for (std::size_t i = 0; i < shifted.size(); ++i) {
            const double dx = shifted[i][0] - (static_cast<double>(m - 1) * 0.02);
            const double dy = shifted[i][1];
            const double w = static_cast<double>(
                slash::exp(static_cast<float>(-((dx * dx) + (dy * dy)) / (2.0 * 0.025 * 0.025))));
            shifted[i][2] += 0.002 * w;
        }
        char name[32];
        std::snprintf(name, sizeof(name), "identity%03d.obj", m);
        REQUIRE(platform::write_file((fx / name).string(),
                                     write_obj(xform_ict(shifted), ict_uvs, ict_tris, ict_uv_tris))
                    .ok());
    }

    out.brow_l_delta.assign(base_ict_verts.size(), {0.0, 0.0, 0.0});
    out.brow_r_delta.assign(base_ict_verts.size(), {0.0, 0.0, 0.0});
    const auto write_expr = [&](const char* name, double cx, double dy_amp,
                                std::vector<std::array<double, 3>>& record) {
        auto shifted = base_ict_verts;
        for (std::size_t i = 0; i < shifted.size(); ++i) {
            const double dx = shifted[i][0] - cx;
            const double dy = shifted[i][1] - 0.02;
            const double w = static_cast<double>(
                slash::exp(static_cast<float>(-((dx * dx) + (dy * dy)) / (2.0 * 0.015 * 0.015))));
            shifted[i][1] += dy_amp * w;
            record[i] = {0.0, dy_amp * w, 0.0};
        }
        REQUIRE(platform::write_file((fx / name).string(),
                                     write_obj(xform_ict(shifted), ict_uvs, ict_tris, ict_uv_tris))
                    .ok());
    };
    write_expr("browInnerUp_L.obj", 0.015, 0.002, out.brow_l_delta);
    write_expr("browInnerUp_R.obj", -0.015, 0.002, out.brow_r_delta);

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
    std::vector<double> sp_uvs;
    polys.reserve(sp_tris.size() * 3);
    sp_uvs.reserve(sp_tris.size() * 6);
    for (const auto& f : sp_tris) {
        polys.push_back(static_cast<std::int32_t>(f[0]));
        polys.push_back(static_cast<std::int32_t>(f[1]));
        polys.push_back(-static_cast<std::int32_t>(f[2]) - 1);
        for (const std::uint32_t vi : f) {
            const auto& v = sp_verts[vi];
            const double u = 0.5 + (static_cast<double>(slash::atan2(static_cast<float>(v[0]),
                                                                     static_cast<float>(v[2]))) /
                                    (2.0 * std::numbers::pi));
            const double vv = 0.5 + (v[1] / (2.0 * kRadius));
            sp_uvs.push_back(std::clamp(u, 0.01, 0.99));
            sp_uvs.push_back(std::clamp(vv, 0.01, 0.99));
        }
    }
    fbx.geometry(100, "Skull", std::move(pos), std::move(polys), {}, std::move(sp_uvs));
    fbx.model(200, "SkullModel");
    fbx.connect(100, 200);
    fbx.connect(200, 0);

    fbx.bone(210, 211, "c_neck", {0.0, -0.08, 0.0});
    fbx.bone(220, 221, "c_head", {0.0, 0.08, 0.0});
    fbx.bone(222, 223, "c_jaw", {0.0, -0.02, 0.02});
    fbx.bone(224, 225, "unmapped_chin_leaf", {0.0, -0.03, 0.04});
    fbx.bone(226, 227, "l_eye", {0.03, 0.015, 0.08});
    fbx.bone(228, 229, "r_eye", {-0.03, 0.015, 0.08});
    fbx.connect(210, 0);
    fbx.connect(220, 210);
    fbx.connect(222, 220);
    fbx.connect(224, 222);
    fbx.connect(226, 220);
    fbx.connect(228, 220);
    fbx.skin(230, 100, "HeadSkin");

    std::vector<std::int32_t> neck_idx;
    std::vector<double> neck_w;
    std::vector<std::int32_t> head_idx;
    std::vector<double> head_w;
    std::vector<std::int32_t> jaw_child_idx;
    std::vector<double> jaw_child_w;
    for (std::size_t i = 0; i < sp_verts.size(); ++i) {
        if (sp_verts[i][1] < -0.05 && sp_verts[i][2] <= 0.02) {
            neck_idx.push_back(static_cast<std::int32_t>(i));
            neck_w.push_back(1.0);
        } else if (sp_verts[i][1] < -0.03 && sp_verts[i][2] > 0.02) {
            jaw_child_idx.push_back(static_cast<std::int32_t>(i));
            jaw_child_w.push_back(1.0);
        } else {
            head_idx.push_back(static_cast<std::int32_t>(i));
            head_w.push_back(1.0);
        }
    }
    const std::vector<double> eye16 = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    fbx.cluster(231, 230, 210, neck_idx, neck_w, eye16, eye16);
    fbx.cluster(232, 230, 220, head_idx, head_w, eye16, eye16);
    fbx.cluster(233, 230, 224, jaw_child_idx, jaw_child_w, eye16, eye16);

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

double len_d_check(Vec3 v) {
    return std::sqrt((static_cast<double>(v.x) * static_cast<double>(v.x)) +
                     (static_cast<double>(v.y) * static_cast<double>(v.y)) +
                     (static_cast<double>(v.z) * static_cast<double>(v.z)));
}

void check_face_base_bit_exact(const scene3d::FaceBase& a, const scene3d::FaceBase& b) {
    CHECK(a.key == b.key);
    CHECK(a.stand_in == b.stand_in);
    CHECK(a.landmarks == b.landmarks);
    CHECK(a.regions == b.regions);
    REQUIRE(a.rest.parts.size() == b.rest.parts.size());
    for (std::size_t i = 0; i < a.rest.parts.size(); ++i) {
        CHECK(a.rest.parts[i].node == b.rest.parts[i].node);
        CHECK(a.rest.parts[i].mesh == b.rest.parts[i].mesh);
        CHECK(a.rest.parts[i].skin == b.rest.parts[i].skin);
        CHECK(a.rest.parts[i].node_index == b.rest.parts[i].node_index);
    }
    REQUIRE(a.rest.nodes.size() == b.rest.nodes.size());
    for (std::size_t i = 0; i < a.rest.nodes.size(); ++i) {
        CHECK(a.rest.nodes[i].name == b.rest.nodes[i].name);
        CHECK(a.rest.nodes[i].parent == b.rest.nodes[i].parent);
        CHECK(to_float(a.rest.nodes[i].position.x) == to_float(b.rest.nodes[i].position.x));
        CHECK(to_float(a.rest.nodes[i].position.y) == to_float(b.rest.nodes[i].position.y));
        CHECK(to_float(a.rest.nodes[i].position.z) == to_float(b.rest.nodes[i].position.z));
        CHECK(to_float(a.rest.nodes[i].rotation.x) == to_float(b.rest.nodes[i].rotation.x));
        CHECK(to_float(a.rest.nodes[i].rotation.y) == to_float(b.rest.nodes[i].rotation.y));
        CHECK(to_float(a.rest.nodes[i].rotation.z) == to_float(b.rest.nodes[i].rotation.z));
        CHECK(to_float(a.rest.nodes[i].rotation.w) == to_float(b.rest.nodes[i].rotation.w));
        CHECK(to_float(a.rest.nodes[i].scale.x) == to_float(b.rest.nodes[i].scale.x));
        CHECK(to_float(a.rest.nodes[i].scale.y) == to_float(b.rest.nodes[i].scale.y));
        CHECK(to_float(a.rest.nodes[i].scale.z) == to_float(b.rest.nodes[i].scale.z));
    }
    REQUIRE(a.rest.skins.size() == b.rest.skins.size());
    for (std::size_t i = 0; i < a.rest.skins.size(); ++i) {
        CHECK(a.rest.skins[i].joints == b.rest.skins[i].joints);
        REQUIRE(a.rest.skins[i].inverse_binds.size() == b.rest.skins[i].inverse_binds.size());
        for (std::size_t j = 0; j < a.rest.skins[i].inverse_binds.size(); ++j) {
            const auto& ma = a.rest.skins[i].inverse_binds[j];
            const auto& mb = b.rest.skins[i].inverse_binds[j];
            CHECK(to_float(ma.x.x) == to_float(mb.x.x));
            CHECK(to_float(ma.x.y) == to_float(mb.x.y));
            CHECK(to_float(ma.x.z) == to_float(mb.x.z));
            CHECK(to_float(ma.y.x) == to_float(mb.y.x));
            CHECK(to_float(ma.y.y) == to_float(mb.y.y));
            CHECK(to_float(ma.y.z) == to_float(mb.y.z));
            CHECK(to_float(ma.z.x) == to_float(mb.z.x));
            CHECK(to_float(ma.z.y) == to_float(mb.z.y));
            CHECK(to_float(ma.z.z) == to_float(mb.z.z));
            CHECK(to_float(ma.origin.x) == to_float(mb.origin.x));
            CHECK(to_float(ma.origin.y) == to_float(mb.origin.y));
            CHECK(to_float(ma.origin.z) == to_float(mb.origin.z));
        }
    }
    REQUIRE(a.rest.materials.size() == b.rest.materials.size());
    for (std::size_t i = 0; i < a.rest.materials.size(); ++i) {
        CHECK(a.rest.materials[i].name == b.rest.materials[i].name);
        CHECK(a.rest.materials[i].standard.roughness == b.rest.materials[i].standard.roughness);
        CHECK(a.rest.materials[i].standard.metallic == b.rest.materials[i].standard.metallic);
        CHECK(a.rest.materials[i].standard.transparency ==
              b.rest.materials[i].standard.transparency);
        CHECK(a.rest.materials[i].standard.cull_mode == b.rest.materials[i].standard.cull_mode);
        CHECK(a.rest.materials[i].standard.vertex_color_use_as_albedo ==
              b.rest.materials[i].standard.vertex_color_use_as_albedo);
        CHECK(to_float(a.rest.materials[i].standard.albedo_color.x) ==
              to_float(b.rest.materials[i].standard.albedo_color.x));
        CHECK(to_float(a.rest.materials[i].standard.albedo_color.y) ==
              to_float(b.rest.materials[i].standard.albedo_color.y));
        CHECK(to_float(a.rest.materials[i].standard.albedo_color.z) ==
              to_float(b.rest.materials[i].standard.albedo_color.z));
        CHECK(to_float(a.rest.materials[i].standard.albedo_color.w) ==
              to_float(b.rest.materials[i].standard.albedo_color.w));
    }
    REQUIRE(a.rest.meshes.size() == b.rest.meshes.size());
    REQUIRE(a.rest.meshes[0].surfaces.size() == b.rest.meshes[0].surfaces.size());
    for (std::size_t s = 0; s < a.rest.meshes[0].surfaces.size(); ++s) {
        const auto& sa = a.rest.meshes[0].surfaces[s];
        const auto& sb = b.rest.meshes[0].surfaces[s];
        REQUIRE(sa.vertices.size() == sb.vertices.size());
        REQUIRE(sa.indices == sb.indices);
        REQUIRE(sa.weights.size() == sb.weights.size());
        for (std::size_t i = 0; i < sa.vertices.size(); ++i) {
            CHECK(std::memcmp(sa.vertices[i].position.data(), sb.vertices[i].position.data(),
                              sizeof(sa.vertices[i].position)) == 0);
            CHECK(std::memcmp(sa.vertices[i].normal.data(), sb.vertices[i].normal.data(),
                              sizeof(sa.vertices[i].normal)) == 0);
            CHECK(std::memcmp(sa.vertices[i].uv.data(), sb.vertices[i].uv.data(),
                              sizeof(sa.vertices[i].uv)) == 0);
            CHECK(std::memcmp(sa.vertices[i].tangent.data(), sb.vertices[i].tangent.data(),
                              sizeof(sa.vertices[i].tangent)) == 0);
            CHECK(sa.vertices[i].rgba == sb.vertices[i].rgba);
            CHECK(sa.weights[i].joints == sb.weights[i].joints);
            CHECK(std::memcmp(sa.weights[i].weights.data(), sb.weights[i].weights.data(),
                              sizeof(sa.weights[i].weights)) == 0);
        }
    }
    const auto check_modes = [](const std::vector<scene3d::FaceMode>& ma,
                                const std::vector<scene3d::FaceMode>& mb) {
        REQUIRE(ma.size() == mb.size());
        for (std::size_t m = 0; m < ma.size(); ++m) {
            CHECK(ma[m].name == mb[m].name);
            CHECK(ma[m].sigma == mb[m].sigma);
            REQUIRE(ma[m].vertices == mb[m].vertices);
            REQUIRE(ma[m].offsets.size() == mb[m].offsets.size());
            for (std::size_t k = 0; k < ma[m].offsets.size(); ++k) {
                const float ax = to_float(ma[m].offsets[k].x);
                const float ay = to_float(ma[m].offsets[k].y);
                const float az = to_float(ma[m].offsets[k].z);
                const float bx = to_float(mb[m].offsets[k].x);
                const float by = to_float(mb[m].offsets[k].y);
                const float bz = to_float(mb[m].offsets[k].z);
                CHECK(std::memcmp(&ax, &bx, sizeof(float)) == 0);
                CHECK(std::memcmp(&ay, &by, sizeof(float)) == 0);
                CHECK(std::memcmp(&az, &bz, sizeof(float)) == 0);
            }
        }
    };
    check_modes(a.identity, b.identity);
    check_modes(a.expressions, b.expressions);
    REQUIRE(a.region_sliders.size() == b.region_sliders.size());
    for (std::size_t i = 0; i < a.region_sliders.size(); ++i) {
        const auto& ra = a.region_sliders[i];
        const auto& rb = b.region_sliders[i];
        CHECK(ra.name == rb.name);
        CHECK(ra.family == rb.family);
        CHECK(ra.measure.kind == rb.measure.kind);
        CHECK(ra.measure.landmarks == rb.measure.landmarks);
        CHECK(std::memcmp(&ra.sigma, &rb.sigma, sizeof(double)) == 0);
        CHECK(std::memcmp(&ra.safe_limit, &rb.safe_limit, sizeof(double)) == 0);
        REQUIRE(ra.direction.size() == rb.direction.size());
        for (std::size_t j = 0; j < ra.direction.size(); ++j) {
            CHECK(std::memcmp(&ra.direction[j], &rb.direction[j], sizeof(double)) == 0);
        }
        REQUIRE(ra.vertices.size() == rb.vertices.size());
        CHECK(ra.vertices == rb.vertices);
        REQUIRE(ra.falloff.size() == rb.falloff.size());
        for (std::size_t j = 0; j < ra.falloff.size(); ++j) {
            CHECK(std::memcmp(&ra.falloff[j], &rb.falloff[j], sizeof(float)) == 0);
        }
    }
}

}

TEST_CASE("face join: joins ICT face to MHR skull cleanly with closed manifold, seams, and "
          "disjoint UVs") {
    const SyntheticData data = make_synthetic_ict_and_mhr("join");
    const auto ict = scene3d::read_ict(data.ict_dir, fs_reader);
    REQUIRE_MESSAGE(ict.ok(), (ict.ok() ? "" : ict.error().message));
    const auto mhr = scene3d::read_mhr(data.mhr_dir, fs_reader);
    REQUIRE_MESSAGE(mhr.ok(), (mhr.ok() ? "" : mhr.error().message));

    CHECK(ict.value().uvs.size() == 1640);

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

    const std::set<std::uint32_t> band_set(joined.band.begin(), joined.band.end());
    double min_band_angle = 180.0;
    for (const auto& t : joined.triangles) {
        if (band_set.contains(t[0]) || band_set.contains(t[1]) || band_set.contains(t[2])) {
            min_band_angle = std::min(min_band_angle, tri_min_angle_deg(joined.positions[t[0]],
                                                                        joined.positions[t[1]],
                                                                        joined.positions[t[2]]));
        }
    }
    CHECK(min_band_angle >= 10.0);
}

TEST_CASE("face join: build_face_base carries modes, weights, expressions, mouth AO, bit-exact "
          "round trip, and concurrency") {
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

    check_face_base_bit_exact(b0.value(), b4.value());

    const scene3d::FaceBase& base = b0.value();
    REQUIRE(base.rest.meshes.size() == 1);
    CHECK(base.rest.meshes[0].surfaces.size() == 13);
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
            REQUIRE(!expr.vertices.empty());
            std::map<std::uint32_t, Vec3> offset_by_v;
            for (std::size_t k = 0; k < expr.vertices.size(); ++k) {
                offset_by_v[expr.vertices[k]] = expr.offsets[k];
            }
            const auto& skin_v = base.rest.meshes[0].surfaces[0].vertices;
            int checked = 0;
            for (std::size_t i = 0; i < data.brow_l_delta.size() && i < skin_v.size(); ++i) {
                const double expected_y = data.brow_l_delta[i][1] + data.brow_r_delta[i][1];
                if (expected_y > 1e-4) {
                    const auto it = offset_by_v.find(static_cast<std::uint32_t>(i));
                    REQUIRE(it != offset_by_v.end());
                    CHECK(std::abs(static_cast<double>(it->second.y) - expected_y) < 1e-5);
                    ++checked;
                }
            }
            CHECK(checked > 50);
        }
    }
    CHECK(found_brow);

    bool has_jaw_skin_weight = false;
    bool has_neck_skin_weight = false;
    for (std::size_t si = 0; si < base.rest.meshes[0].surfaces.size(); ++si) {
        const auto& surf = base.rest.meshes[0].surfaces[si];
        REQUIRE(surf.weights.size() == surf.vertices.size());
        for (const auto& vw : surf.weights) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 8; ++k) {
                sum += static_cast<double>(vw.weights[k]);
                if (vw.weights[k] > 0.0F) {
                    CHECK(vw.joints[k] < 5U);
                    if (si == 0 && vw.joints[k] == 2U) {
                        has_jaw_skin_weight = true;
                    }
                    if (si == 0 && vw.joints[k] == 0U) {
                        has_neck_skin_weight = true;
                    }
                }
            }
            CHECK(std::abs(sum - 1.0) < 1e-6);
        }
    }
    CHECK(has_jaw_skin_weight);
    CHECK(has_neck_skin_weight);

    bool has_lower_gum_jaw = false;
    for (const auto& vw : base.rest.meshes[0].surfaces[5].weights) {
        if (vw.joints[0] == 2U && vw.weights[0] > 0.5F) {
            has_lower_gum_jaw = true;
        }
    }
    CHECK(has_lower_gum_jaw);
    REQUIRE(base.rest.skins.size() == 1);
    CHECK(len_d_check(base.rest.skins[0].inverse_binds[3].origin) > 0.02);
    CHECK(len_d_check(base.rest.skins[0].inverse_binds[4].origin) > 0.02);

    const auto& skin = base.rest.meshes[0].surfaces[0];
    const auto tri_normal = [](const std::array<float, 3>& p0, const std::array<float, 3>& p1,
                               const std::array<float, 3>& p2) -> std::array<double, 3> {
        const double ux = static_cast<double>(p1[0] - p0[0]);
        const double uy = static_cast<double>(p1[1] - p0[1]);
        const double uz = static_cast<double>(p1[2] - p0[2]);
        const double vx = static_cast<double>(p2[0] - p0[0]);
        const double vy = static_cast<double>(p2[1] - p0[1]);
        const double vz = static_cast<double>(p2[2] - p0[2]);
        return {(uy * vz) - (uz * vy), (uz * vx) - (ux * vz), (ux * vy) - (uy * vx)};
    };
    const auto dist3 = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        const double dx = static_cast<double>(a[0] - b[0]);
        const double dy = static_cast<double>(a[1] - b[1]);
        const double dz = static_cast<double>(a[2] - b[2]);
        return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
    };
    for (const auto& mode : base.identity) {
        for (const float sign : {-3.0F, 3.0F}) {
            std::vector<std::array<float, 3>> def(skin.vertices.size());
            for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
                def[i] = skin.vertices[i].position;
            }
            for (std::size_t k = 0; k < mode.vertices.size(); ++k) {
                if (mode.vertices[k] < def.size()) {
                    const float sc = sign * mode.sigma;
                    def[mode.vertices[k]][0] += to_float(mode.offsets[k].x) * sc;
                    def[mode.vertices[k]][1] += to_float(mode.offsets[k].y) * sc;
                    def[mode.vertices[k]][2] += to_float(mode.offsets[k].z) * sc;
                }
            }
            int inverted = 0;
            double max_stretch = 0.0;
            for (std::size_t i = 0; i + 2 < skin.indices.size(); i += 3) {
                const std::uint32_t a = skin.indices[i + 0];
                const std::uint32_t b = skin.indices[i + 1];
                const std::uint32_t c = skin.indices[i + 2];
                const auto nr = tri_normal(skin.vertices[a].position, skin.vertices[b].position,
                                           skin.vertices[c].position);
                const auto nd = tri_normal(def[a], def[b], def[c]);
                const double dot_n = (nr[0] * nd[0]) + (nr[1] * nd[1]) + (nr[2] * nd[2]);
                if (dot_n <= 0.0) {
                    ++inverted;
                }
                const std::array<std::pair<std::uint32_t, std::uint32_t>, 3> edges = {
                    {{a, b}, {b, c}, {c, a}}};
                for (const auto& [u, v] : edges) {
                    const double lr = dist3(skin.vertices[u].position, skin.vertices[v].position);
                    if (lr > 1e-6) {
                        max_stretch = std::max(max_stretch, dist3(def[u], def[v]) / lr);
                    }
                }
            }
            CHECK(inverted == 0);
            CHECK(max_stretch < 1.5);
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
    check_face_base_bit_exact(base, *reloaded.value());

    const fs::path shared_cache = data.dir / "concurrent";
    std::array<bool, 4> thread_ok = {false, false, false, false};
    std::vector<std::thread> writers;
    for (std::size_t t = 0; t < 4; ++t) {
        writers.emplace_back(
            [&, t]() { thread_ok[t] = scene3d::write_face_base(base, shared_cache).ok(); });
    }
    for (std::thread& th : writers) {
        th.join();
    }
    for (const bool ok : thread_ok) {
        CHECK(ok);
    }
    const auto concurrent_read = scene3d::read_face_base(shared_cache);
    REQUIRE(concurrent_read.ok());
    check_face_base_bit_exact(base, *concurrent_read.value());

    const fs::path bad_cache = data.dir / "malformed";
    fs::create_directories(bad_cache);
    REQUIRE(platform::write_file((bad_cache / "base.glb").string(), glb0.value()).ok());
    REQUIRE(platform::write_file((bad_cache / "regions.json").string(), "[]").ok());
    REQUIRE(
        platform::write_file(
            (bad_cache / "base.shapes.json").string(),
            R"({"code":1,"key":"joined","stand_in":false,"modes":[{}],"landmarks":[],"regions":[]})")
            .ok());
    CHECK_FALSE(scene3d::read_face_base(bad_cache).ok());
}

TEST_CASE("face join: non-identity ICT transform rotates and scales displacement vectors") {
    const SyntheticData data = make_synthetic_ict_and_mhr("xform", true);
    const auto ict = scene3d::read_ict(data.ict_dir, fs_reader);
    REQUIRE(ict.ok());
    const auto mhr = scene3d::read_mhr(data.mhr_dir, fs_reader);
    REQUIRE(mhr.ok());

    const auto joined_res = scene3d::join_heads(ict.value(), mhr.value());
    REQUIRE_MESSAGE(joined_res.ok(), (joined_res.ok() ? "" : joined_res.error().message));
    CHECK(joined_res.value().ict_scale < 0.70);
    CHECK(joined_res.value().ict_scale > 0.35);

    const auto base_res = scene3d::build_face_base(ict.value(), mhr.value());
    REQUIRE_MESSAGE(base_res.ok(), (base_res.ok() ? "" : base_res.error().message));
    const auto& id0 = base_res.value().identity[0];
    REQUIRE(!id0.offsets.empty());
    double max_z = 0.0;
    double max_x = 0.0;
    for (const Vec3& d : id0.offsets) {
        max_z = std::max(max_z, std::abs(static_cast<double>(d.z)));
        max_x = std::max(max_x, std::abs(static_cast<double>(d.x)));
    }
    CHECK(max_z > 0.001);
    CHECK(max_z < 0.003);
    CHECK(max_x < max_z * 0.20);
}

}
