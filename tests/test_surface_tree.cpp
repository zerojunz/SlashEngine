#include "slash/scene3d/surface_tree.hpp"

#include <doctest/doctest.h>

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

TEST_CASE("surface tree: 10000 hashed queries match brute force") {
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    make_icosphere(1, positions, indices);
    const scene3d::SurfaceTree tree(positions, indices);
    const std::size_t tri_count = indices.size() / 3;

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
            const std::array<std::uint32_t, 3> single = {indices[(t * 3) + 0], indices[(t * 3) + 1],
                                                         indices[(t * 3) + 2]};
            const scene3d::SurfaceTree one(positions, single);
            const auto one_hit = one.closest(p);
            if (one_hit && one_hit->distance < brute_d) {
                brute_d = one_hit->distance;
                brute_pt = one_hit->point;
            }
        }
        CHECK(hit->distance == doctest::Approx(brute_d).epsilon(1e-12));
        CHECK(std::abs(static_cast<double>(hit->point.x - brute_pt.x)) < 1e-5);
        CHECK(std::abs(static_cast<double>(hit->point.y - brute_pt.y)) < 1e-5);
        CHECK(std::abs(static_cast<double>(hit->point.z - brute_pt.z)) < 1e-5);
    }
}

}
