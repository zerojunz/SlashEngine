#include "slash/physics3d/fracture_cook.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <vector>

namespace {

using namespace slash;
using namespace slash::physics3d;

TriangleMeshInput make_unit_cube(bool open_top) {
    TriangleMeshInput mesh;
    mesh.exterior_material = "concrete";
    mesh.positions = {
        {-0.5F, -0.5F, -0.5F}, {0.5F, -0.5F, -0.5F}, {0.5F, 0.5F, -0.5F}, {-0.5F, 0.5F, -0.5F},
        {-0.5F, -0.5F, 0.5F},  {0.5F, -0.5F, 0.5F},  {0.5F, 0.5F, 0.5F},  {-0.5F, 0.5F, 0.5F},
    };
    mesh.uvs.resize(mesh.positions.size(), {0.0F, 0.0F});
    mesh.indices = {
        0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2,
    };
    if (!open_top) {
        const std::uint32_t top[6] = {3, 2, 6, 3, 6, 7};
        mesh.indices.insert(mesh.indices.end(), std::begin(top), std::end(top));
    }
    return mesh;
}

TEST_CASE("Pacejka tire curve, anti-roll bars, and water hull buoyancy") {
    const PacejkaParams tire;
    CHECK(evaluate_pacejka_tire(0.0F, tire) == doctest::Approx(0.0F));
    const float f_pos = evaluate_pacejka_tire(0.15F, tire);
    const float f_neg = evaluate_pacejka_tire(-0.15F, tire);
    CHECK(f_pos > 0.7F);
    CHECK(f_neg == doctest::Approx(-f_pos));

    std::vector<WheelContactState> wheels(2U);
    wheels[0].in_contact = true;
    wheels[0].compression = 0.8F;
    wheels[1].in_contact = true;
    wheels[1].compression = 0.2F;
    const auto arb = compute_anti_roll_forces(
        wheels, {{.left_wheel = 0U, .right_wheel = 1U, .stiffness = 1000.0F}});
    REQUIRE(arb.size() == 2U);
    CHECK(arb[0] == doctest::Approx(600.0F));
    CHECK(arb[1] == doctest::Approx(-600.0F));

    const BuoyancyHullConfig hull{.water_density = 1000.0F, .hull_volume_m3 = 2.0F};
    const BuoyancyForceResult dry =
        compute_hull_buoyancy(2.0F, 1.0F, 0.0F, {5.0F, 0.0F, 0.0F}, hull);
    CHECK(dry.submerged_fraction == doctest::Approx(0.0F));
    const BuoyancyForceResult half =
        compute_hull_buoyancy(-0.5F, 1.0F, 0.0F, {5.0F, 0.0F, 0.0F}, hull);
    CHECK(half.submerged_fraction == doctest::Approx(0.5F));
    CHECK(half.upward_force_n.y == doctest::Approx(9810.0F));
    CHECK(half.drag_force_n.x < 0.0F);
}

TEST_CASE("GeometryCollection fracture cooker handles watertight and non-watertight meshes, "
          "interior UVs, debris pooling, and tetrahedral cages") {
    const TriangleMeshInput closed_cube = make_unit_cube(false);
    const auto cooked = cook_geometry_collection(
        closed_cube, {.cell_count = 6U, .seed = 42U, .interior_uv_scale = 2.0F});
    REQUIRE(cooked.ok());
    CHECK(cooked.value().source_watertight);
    CHECK(cooked.value().shards.size() >= 2U);
    CHECK_FALSE(cooked.value().adjacency_bonds.empty());
    bool saw_interior = false;
    for (const FractureShard& s : cooked.value().shards) {
        CHECK(s.interior_material == "fracture_interior");
        for (const bool flag : s.interior_face_flags) {
            if (flag) {
                saw_interior = true;
            }
        }
    }
    CHECK(saw_interior);

    const TriangleMeshInput open_cube = make_unit_cube(true);
    CHECK_FALSE(cook_geometry_collection(open_cube, {.allow_non_watertight = false}).ok());
    const auto open_cooked =
        cook_geometry_collection(open_cube, {.cell_count = 4U, .allow_non_watertight = true});
    REQUIRE(open_cooked.ok());
    CHECK_FALSE(open_cooked.value().source_watertight);

    DebrisObjectPool pool(2U);
    pool.spawn(1U, {0.0F, 2.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, 0.5F);
    pool.spawn(2U, {0.0F, 2.0F, 0.0F}, {-1.0F, 0.0F, 0.0F}, 2.0F);
    CHECK(pool.active_count() == 2U);
    pool.spawn(3U, {0.0F, 3.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 2.0F);
    CHECK(pool.active_count() == 2U);
    pool.step(0.6F);
    CHECK(pool.slots()[0].position.y < 3.0F);

    const auto cage = build_tetrahedral_cage_from_mesh(closed_cube, 3);
    REQUIRE(cage.ok());
    CHECK(cage.value().vertices.size() == 64U);
    CHECK(cage.value().tetrahedra.size() == 3U * 3U * 3U * 5U);
    CHECK(cage.value().surface_to_cage.size() == closed_cube.positions.size());
    CHECK(cage.value().total_volume == doctest::Approx(1.0F).epsilon(0.02F));
}

}
