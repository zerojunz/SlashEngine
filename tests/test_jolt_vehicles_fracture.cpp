#include "slash/physics3d/fracture_cook.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>

namespace {

using namespace slash;
using namespace slash::physics3d;

double tet_signed_vol(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) {
    const double bx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double by = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double bz = static_cast<double>(b.z) - static_cast<double>(a.z);
    const double cx = static_cast<double>(c.x) - static_cast<double>(a.x);
    const double cy = static_cast<double>(c.y) - static_cast<double>(a.y);
    const double cz = static_cast<double>(c.z) - static_cast<double>(a.z);
    const double dx = static_cast<double>(d.x) - static_cast<double>(a.x);
    const double dy = static_cast<double>(d.y) - static_cast<double>(a.y);
    const double dz = static_cast<double>(d.z) - static_cast<double>(a.z);
    const double crx = cy * dz - cz * dy;
    const double cry = cz * dx - cx * dz;
    const double crz = cx * dy - cy * dx;
    return (bx * crx + by * cry + bz * crz) / 6.0;
}

TriangleMeshInput make_unit_cube() {
    TriangleMeshInput mesh;
    mesh.exterior_material = "concrete";
    mesh.positions = {
        {-0.5F, -0.5F, -0.5F}, {0.5F, -0.5F, -0.5F}, {0.5F, 0.5F, -0.5F}, {-0.5F, 0.5F, -0.5F},
        {-0.5F, -0.5F, 0.5F},  {0.5F, -0.5F, 0.5F},  {0.5F, 0.5F, 0.5F},  {-0.5F, 0.5F, 0.5F},
    };
    const std::uint32_t idx[] = {
        0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
        2, 3, 7, 2, 7, 6, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5,
    };
    mesh.indices.assign(std::begin(idx), std::end(idx));
    return mesh;
}

TEST_CASE("Pacejka tire model, anti-roll bar transfer, and water hull buoyancy") {
    PacejkaParams pacejka;
    const float f0 = evaluate_pacejka_tire(0.0F, pacejka);
    const float f_pos = evaluate_pacejka_tire(0.15F, pacejka);
    const float f_neg = evaluate_pacejka_tire(-0.15F, pacejka);
    CHECK(f0 == doctest::Approx(0.0));
    CHECK(f_pos > 0.5F);
    CHECK(f_neg == doctest::Approx(-f_pos).epsilon(1e-4));
    CHECK(evaluate_pacejka_tire(std::numeric_limits<float>::quiet_NaN(), pacejka) ==
          doctest::Approx(0.0));

    std::vector<WheelContactState> wheels(2);
    wheels[0].in_contact = true;
    wheels[0].compression = 0.8F;
    wheels[1].in_contact = true;
    wheels[1].compression = 0.2F;
    const std::vector<AntiRollBarConfig> bars = {
        {.left_wheel = 0U, .right_wheel = 1U, .stiffness = 1000.0F}};
    const std::vector<float> forces = compute_anti_roll_forces(wheels, bars);
    REQUIRE(forces.size() == 2U);
    CHECK(forces[0] == doctest::Approx(600.0));
    CHECK(forces[1] == doctest::Approx(-600.0));

    wheels[0].compression = std::numeric_limits<float>::quiet_NaN();
    const std::vector<float> nan_forces = compute_anti_roll_forces(wheels, bars);
    CHECK(std::isfinite(nan_forces[0]));
    CHECK(std::isfinite(nan_forces[1]));

    BuoyancyHullConfig hull;
    hull.water_density = 1025.0F;
    hull.hull_volume_m3 = 2.0F;
    hull.linear_drag = 2.5F;
    const BuoyancyForceResult dry =
        compute_hull_buoyancy(1.5F, 1.0F, 0.0F, {0.0F, -1.0F, 0.0F}, hull);
    CHECK(dry.submerged_fraction == doctest::Approx(0.0));
    CHECK(dry.upward_force_n.y == doctest::Approx(0.0));

    const BuoyancyForceResult wet =
        compute_hull_buoyancy(-0.5F, 1.0F, 0.0F, {0.0F, -2.0F, 0.0F}, hull);
    CHECK(wet.submerged_fraction == doctest::Approx(0.5));
    CHECK(wet.upward_force_n.y > 9000.0F);
    CHECK(wet.drag_force_n.y > 0.0F);

    const BuoyancyForceResult nan_vel = compute_hull_buoyancy(
        -0.5F, 1.0F, 0.0F, {std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F}, hull);
    CHECK(std::isfinite(nan_vel.drag_force_n.x));
}

TEST_CASE("Offline fracture cooking, debris pool recycling, and conforming tetrahedral cage") {
    const TriangleMeshInput cube = make_unit_cube();
    FractureCookOptions opts;
    opts.cell_count = 6U;
    opts.seed = 42U;
    opts.interior_material = "rebar";
    opts.allow_non_watertight = false;

    const auto cooked = cook_geometry_collection(cube, opts);
    REQUIRE(cooked.ok());
    CHECK(cooked.value().source_watertight);
    CHECK(cooked.value().shards.size() >= 2U);
    CHECK_FALSE(cooked.value().adjacency_bonds.empty());

    const auto cooked2 = cook_geometry_collection(cube, opts);
    REQUIRE(cooked2.ok());
    CHECK(cooked2.value().shards.size() == cooked.value().shards.size());
    CHECK(cooked2.value().adjacency_bonds == cooked.value().adjacency_bonds);

    bool has_interior_caps = false;
    for (const FractureShard& s : cooked.value().shards) {
        CHECK(s.exterior_material == "concrete");
        CHECK(s.interior_material == "rebar");
        CHECK(s.estimated_volume > 0.0F);
        for (const bool flag : s.interior_face_flags) {
            if (flag) {
                has_interior_caps = true;
            }
        }
    }
    CHECK(has_interior_caps);

    TriangleMeshInput open_mesh = cube;
    open_mesh.indices.resize(open_mesh.indices.size() - 3U);
    CHECK_FALSE(cook_geometry_collection(open_mesh, opts).ok());
    FractureCookOptions open_opts = opts;
    open_opts.allow_non_watertight = true;
    const auto open_cooked = cook_geometry_collection(open_mesh, open_opts);
    REQUIRE(open_cooked.ok());
    CHECK_FALSE(open_cooked.value().source_watertight);

    DebrisObjectPool pool(2U);
    const std::size_t s0 = pool.spawn(1U, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 0.5F);
    const std::size_t s1 = pool.spawn(2U, {1.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 2.0F);
    CHECK(s0 != s1);
    CHECK(pool.active_count() == 2U);
    pool.step(0.25F, {0.0F, -9.81F, 0.0F});
    const std::size_t s2 = pool.spawn(3U, {2.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 1.0F);
    CHECK(s2 == s0);
    CHECK(pool.active_count() == 2U);
    pool.step(3.0F, {0.0F, -9.81F, 0.0F});
    CHECK(pool.active_count() == 0U);

    const auto cage = build_tetrahedral_cage_from_mesh(cube, 2);
    REQUIRE(cage.ok());
    CHECK(cage.value().vertices.size() == 27U);
    CHECK(cage.value().tetrahedra.size() == 40U);
    CHECK(cage.value().surface_to_cage.size() == cube.positions.size());
    CHECK(cage.value().total_volume == doctest::Approx(1.0).epsilon(1e-3));

    std::map<std::array<std::uint32_t, 3>, int> face_counts;
    for (const auto& t : cage.value().tetrahedra) {
        const double vol = tet_signed_vol(cage.value().vertices[t[0]], cage.value().vertices[t[1]],
                                          cage.value().vertices[t[2]], cage.value().vertices[t[3]]);
        CHECK(vol > 0.0);
        const std::array<std::array<std::uint32_t, 3>, 4> faces = {{
            {t[0], t[1], t[2]},
            {t[0], t[1], t[3]},
            {t[0], t[2], t[3]},
            {t[1], t[2], t[3]},
        }};
        for (auto f : faces) {
            std::sort(f.begin(), f.end());
            face_counts[f] += 1;
        }
    }
    int shared_faces = 0;
    for (const auto& [face, count] : face_counts) {
        (void)face;
        CHECK((count == 1 || count == 2));
        if (count == 2) {
            ++shared_faces;
        }
    }
    CHECK(shared_faces > 0);
}

}
