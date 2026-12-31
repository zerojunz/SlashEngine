#include "slash/scene3d/surface_tree.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace slash {
namespace {

void make_icosphere(int subdivisions, std::vector<Vec3>& positions,
                    std::vector<std::uint32_t>& indices) {
    const double t = (1.0 + std::sqrt(5.0)) * 0.5;
    const auto add_norm = [&](double x, double y, double z) {
        const double len = std::sqrt((x * x) + (y * y) + (z * z));
        positions.push_back({static_cast<real_t>(x / len), static_cast<real_t>(y / len),
                             static_cast<real_t>(z / len)});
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

    indices = {0, 11, 5,  0, 5,  1, 0, 1, 7, 0, 7,  10, 0, 10, 11, 1, 5, 9, 5, 11,
               4, 11, 10, 2, 10, 7, 6, 7, 1, 8, 3,  9,  4, 3,  4,  2, 3, 2, 6, 3,
               6, 8,  3,  8, 9,  4, 9, 5, 2, 4, 11, 6,  2, 10, 8,  6, 7, 9, 8, 1};

    for (int s = 0; s < subdivisions; ++s) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> mid_cache;
        const auto midpoint = [&](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
            const auto key = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
            const auto it = mid_cache.find(key);
            if (it != mid_cache.end()) {
                return it->second;
            }
            const double x = static_cast<double>(positions[a].x + positions[b].x) * 0.5;
            const double y = static_cast<double>(positions[a].y + positions[b].y) * 0.5;
            const double z = static_cast<double>(positions[a].z + positions[b].z) * 0.5;
            const auto idx = static_cast<std::uint32_t>(positions.size());
            add_norm(x, y, z);
            mid_cache.emplace(key, idx);
            return idx;
        };
        std::vector<std::uint32_t> next;
        next.reserve(indices.size() * 4);
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            const std::uint32_t a = indices[i + 0];
            const std::uint32_t b = indices[i + 1];
            const std::uint32_t c = indices[i + 2];
            const std::uint32_t ab = midpoint(a, b);
            const std::uint32_t bc = midpoint(b, c);
            const std::uint32_t ca = midpoint(c, a);
            next.insert(next.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        indices = std::move(next);
    }
}

std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

}

TEST_CASE("surface tree: closest point and ray on an icosphere") {
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    make_icosphere(2, positions, indices);
    const scene3d::SurfaceTree tree(positions, indices);

    const auto hit =
        tree.closest({static_cast<real_t>(0), static_cast<real_t>(2), static_cast<real_t>(0)});
    REQUIRE(hit.has_value());
    CHECK(std::abs(static_cast<double>(hit->point.x)) < 0.02);
    CHECK(std::abs(static_cast<double>(hit->point.y) - 1.0) < 0.02);
    CHECK(std::abs(static_cast<double>(hit->point.z)) < 0.02);
    CHECK(hit->distance == doctest::Approx(1.0).epsilon(0.02));

    const auto rhit =
        tree.ray({static_cast<real_t>(0), static_cast<real_t>(0), static_cast<real_t>(5)},
                 {static_cast<real_t>(0), static_cast<real_t>(0), static_cast<real_t>(-1)});
    REQUIRE(rhit.has_value());
    CHECK(std::abs(static_cast<double>(rhit->point.z) - 1.0) < 0.03);
    CHECK(rhit->distance == doctest::Approx(4.0).epsilon(0.03));
}

TEST_CASE("surface tree: shared edge ties keep the lower triangle index") {
    std::vector<Vec3> positions;
    for (int y = 0; y <= 3; ++y) {
        for (int x = 0; x <= 3; ++x) {
            positions.push_back(
                {static_cast<real_t>(x), static_cast<real_t>(y), static_cast<real_t>(0)});
        }
    }
    std::vector<std::uint32_t> indices;
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            const auto a = static_cast<std::uint32_t>((y * 4) + x);
            const auto b = a + 1U;
            const auto c = a + 4U;
            const auto d = c + 1U;
            indices.insert(indices.end(), {a, b, d, a, d, c});
        }
    }
    const scene3d::SurfaceTree tree(positions, indices);
    const auto hit = tree.closest(
        {static_cast<real_t>(0.5), static_cast<real_t>(0.5), static_cast<real_t>(1.0)});
    REQUIRE(hit.has_value());
    CHECK(hit->triangle == 0U);
    CHECK(hit->distance == doctest::Approx(1.0).epsilon(1e-6));
}

TEST_CASE("surface tree: 10000 hashed queries match independent brute force") {
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    make_icosphere(1, positions, indices);
    const scene3d::SurfaceTree tree(positions, indices);
    const std::size_t tri_count = indices.size() / 3;

    const auto independent_tri_closest = [](Vec3 p, Vec3 a, Vec3 b,
                                            Vec3 c) -> std::pair<Vec3, double> {
        const auto to3 = [](Vec3 u) -> std::array<double, 3> {
            return {static_cast<double>(u.x), static_cast<double>(u.y), static_cast<double>(u.z)};
        };
        const auto sub = [](std::array<double, 3> u,
                            std::array<double, 3> v) -> std::array<double, 3> {
            return {u[0] - v[0], u[1] - v[1], u[2] - v[2]};
        };
        const auto d_v = [](std::array<double, 3> u, std::array<double, 3> v) {
            return (u[0] * v[0]) + (u[1] * v[1]) + (u[2] * v[2]);
        };
        const auto pd = to3(p);
        const auto ad = to3(a);
        const auto bd = to3(b);
        const auto cd = to3(c);
        const auto seg_pt = [&](std::array<double, 3> u,
                                std::array<double, 3> v) -> std::pair<Vec3, double> {
            const auto uv = sub(v, u);
            const double len2 = d_v(uv, uv);
            double t = len2 > 1e-30 ? d_v(sub(pd, u), uv) / len2 : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            const std::array<double, 3> qd = {u[0] + (t * uv[0]), u[1] + (t * uv[1]),
                                              u[2] + (t * uv[2])};
            const auto diff = sub(pd, qd);
            return {{static_cast<real_t>(qd[0]), static_cast<real_t>(qd[1]),
                     static_cast<real_t>(qd[2])},
                    std::sqrt(d_v(diff, diff))};
        };
        const auto ab = sub(bd, ad);
        const auto ac = sub(cd, ad);
        const double a00 = d_v(ab, ab);
        const double a01 = d_v(ab, ac);
        const double a11 = d_v(ac, ac);
        const double det = (a00 * a11) - (a01 * a01);
        if (det > 1e-24) {
            const auto ap = sub(pd, ad);
            const double b0 = d_v(ap, ab);
            const double b1 = d_v(ap, ac);
            const double v = ((a11 * b0) - (a01 * b1)) / det;
            const double w = ((a00 * b1) - (a01 * b0)) / det;
            const double u = 1.0 - v - w;
            if (u >= 0.0 && v >= 0.0 && w >= 0.0) {
                const std::array<double, 3> qd = {(u * ad[0]) + (v * bd[0]) + (w * cd[0]),
                                                  (u * ad[1]) + (v * bd[1]) + (w * cd[1]),
                                                  (u * ad[2]) + (v * bd[2]) + (w * cd[2])};
                const auto diff = sub(pd, qd);
                return {{static_cast<real_t>(qd[0]), static_cast<real_t>(qd[1]),
                         static_cast<real_t>(qd[2])},
                        std::sqrt(d_v(diff, diff))};
            }
        }
        auto best = seg_pt(ad, bd);
        const auto bc_pt = seg_pt(bd, cd);
        if (bc_pt.second < best.second) {
            best = bc_pt;
        }
        const auto ca_pt = seg_pt(cd, ad);
        if (ca_pt.second < best.second) {
            best = ca_pt;
        }
        return best;
    };

    for (std::uint64_t i = 0; i < 10000; ++i) {
        const auto next_coord = [&](std::uint64_t salt) -> real_t {
            const double u = static_cast<double>(splitmix64((i * 3ULL) + salt) >> 11U) *
                             (1.0 / 9007199254740992.0);
            return static_cast<real_t>((u * 4.0) - 2.0);
        };
        const Vec3 p{next_coord(1), next_coord(2), next_coord(3)};
        const auto hit = tree.closest(p);
        REQUIRE(hit.has_value());

        double brute_d = 1e30;
        Vec3 brute_pt{};
        for (std::size_t t = 0; t < tri_count; ++t) {
            const auto [q, d] = independent_tri_closest(p, positions[indices[(t * 3) + 0]],
                                                        positions[indices[(t * 3) + 1]],
                                                        positions[indices[(t * 3) + 2]]);
            if (d < brute_d) {
                brute_d = d;
                brute_pt = q;
            }
        }
        CHECK(hit->distance == doctest::Approx(brute_d).epsilon(1e-12));
        CHECK(std::abs(static_cast<double>(hit->point.x - brute_pt.x)) < 1e-5);
        CHECK(std::abs(static_cast<double>(hit->point.y - brute_pt.y)) < 1e-5);
        CHECK(std::abs(static_cast<double>(hit->point.z - brute_pt.z)) < 1e-5);
    }

    const auto independent_tri_ray = [](Vec3 orig, Vec3 dir, Vec3 a, Vec3 b,
                                        Vec3 c) -> std::optional<double> {
        const auto sub = [](Vec3 u, Vec3 v) -> std::array<double, 3> {
            return {static_cast<double>(u.x) - static_cast<double>(v.x),
                    static_cast<double>(u.y) - static_cast<double>(v.y),
                    static_cast<double>(u.z) - static_cast<double>(v.z)};
        };
        const auto cross = [](std::array<double, 3> u,
                              std::array<double, 3> v) -> std::array<double, 3> {
            return {(u[1] * v[2]) - (u[2] * v[1]), (u[2] * v[0]) - (u[0] * v[2]),
                    (u[0] * v[1]) - (u[1] * v[0])};
        };
        const auto dot = [](std::array<double, 3> u, std::array<double, 3> v) {
            return (u[0] * v[0]) + (u[1] * v[1]) + (u[2] * v[2]);
        };
        const auto e1 = sub(b, a);
        const auto e2 = sub(c, a);
        const std::array<double, 3> d{static_cast<double>(dir.x), static_cast<double>(dir.y),
                                      static_cast<double>(dir.z)};
        const auto h = cross(d, e2);
        const double det = dot(e1, h);
        if (std::abs(det) < 1e-12) {
            return std::nullopt;
        }
        const double inv = 1.0 / det;
        const auto s = sub(orig, a);
        const double u = inv * dot(s, h);
        if (u < -1e-9 || u > 1.0 + 1e-9) {
            return std::nullopt;
        }
        const auto q = cross(s, e1);
        const double v = inv * dot(d, q);
        if (v < -1e-9 || (u + v) > 1.0 + 1e-9) {
            return std::nullopt;
        }
        const double t = inv * dot(e2, q);
        if (t < 0.0) {
            return std::nullopt;
        }
        return t;
    };

    for (std::uint64_t i = 0; i < 1000; ++i) {
        const auto next_coord = [&](std::uint64_t salt) -> double {
            const double u = static_cast<double>(splitmix64((i * 7ULL) + salt + 99991ULL) >> 11U) *
                             (1.0 / 9007199254740992.0);
            return (u * 6.0) - 3.0;
        };
        const Vec3 orig{static_cast<real_t>(next_coord(1)), static_cast<real_t>(next_coord(2)),
                        static_cast<real_t>(next_coord(3))};
        double dx = -static_cast<double>(orig.x) + (0.2 * next_coord(4));
        double dy = -static_cast<double>(orig.y) + (0.2 * next_coord(5));
        double dz = -static_cast<double>(orig.z) + (0.2 * next_coord(6));
        const double dl = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
        if (dl < 1e-6) {
            continue;
        }
        dx /= dl;
        dy /= dl;
        dz /= dl;
        const Vec3 dir{static_cast<real_t>(dx), static_cast<real_t>(dy), static_cast<real_t>(dz)};
        const auto hit = tree.ray(orig, dir, 100.0);

        std::optional<double> brute_t;
        for (std::size_t t = 0; t < tri_count; ++t) {
            if (const auto rt = independent_tri_ray(orig, dir, positions[indices[(t * 3) + 0]],
                                                    positions[indices[(t * 3) + 1]],
                                                    positions[indices[(t * 3) + 2]]);
                rt && (!brute_t || *rt < *brute_t)) {
                brute_t = rt;
            }
        }
        if (brute_t) {
            REQUIRE(hit.has_value());
            CHECK(hit->distance == doctest::Approx(*brute_t).epsilon(1e-6));
        } else {
            CHECK_FALSE(hit.has_value());
        }
    }
}

TEST_CASE("surface tree: degenerate triangles and invalid indices stay deterministic") {
    const std::vector<Vec3> positions = {
        {static_cast<real_t>(0), static_cast<real_t>(0), static_cast<real_t>(0)},
        {static_cast<real_t>(0), static_cast<real_t>(0), static_cast<real_t>(0)},
        {static_cast<real_t>(2), static_cast<real_t>(0), static_cast<real_t>(0)},
        {static_cast<real_t>(5), static_cast<real_t>(0), static_cast<real_t>(0)},
        {static_cast<real_t>(6), static_cast<real_t>(0), static_cast<real_t>(0)},
        {static_cast<real_t>(5), static_cast<real_t>(1), static_cast<real_t>(0)},
    };
    const std::vector<std::uint32_t> indices = {
        0, 1, 2, 0, 99, 2, 3, 4, 5,
    };
    const scene3d::SurfaceTree tree(positions, indices);

    const auto hit_deg = tree.closest(
        {static_cast<real_t>(1.0), static_cast<real_t>(0.5), static_cast<real_t>(0.0)});
    REQUIRE(hit_deg.has_value());
    CHECK(hit_deg->triangle == 0U);
    CHECK(std::isfinite(hit_deg->distance));
    CHECK(hit_deg->distance == doctest::Approx(0.5).epsilon(1e-6));
    CHECK(static_cast<double>(hit_deg->point.x) == doctest::Approx(1.0).epsilon(1e-6));

    const auto hit_valid = tree.closest(
        {static_cast<real_t>(5.2), static_cast<real_t>(0.2), static_cast<real_t>(1.0)});
    REQUIRE(hit_valid.has_value());
    CHECK(hit_valid->triangle == 2U);
    CHECK(hit_valid->distance == doctest::Approx(1.0).epsilon(1e-6));
}

}
