#include "slash/navigation/tiled_navmesh.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using namespace slash;
using namespace slash::navigation;

NavigationMesh make_grid_mesh(float origin_x, float origin_z, int cells_x, int cells_z,
                              float cell_size, float agent_radius = 0.5F) {
    NavigationMesh mesh;
    mesh.agent_radius = agent_radius;
    const int vx_count = cells_x + 1;
    const int vz_count = cells_z + 1;
    mesh.vertices.reserve(static_cast<std::size_t>(vx_count * vz_count));
    for (int z = 0; z < vz_count; ++z) {
        for (int x = 0; x < vx_count; ++x) {
            mesh.vertices.push_back({origin_x + static_cast<float>(x) * cell_size, 0.0F,
                                     origin_z + static_cast<float>(z) * cell_size});
        }
    }
    for (int z = 0; z < cells_z; ++z) {
        for (int x = 0; x < cells_x; ++x) {
            const int v0 = z * vx_count + x;
            const int v1 = v0 + 1;
            const int v2 = v0 + vx_count + 1;
            const int v3 = v0 + vx_count;
            mesh.polygons.push_back({v0, v1, v2, v3});
        }
    }
    return mesh;
}

TEST_CASE("TiledNavMesh stitches cross-tile portals, queries via BVH, and supports streaming "
          "remove/re-add") {
    TiledNavMesh nav(16.0F, 0.05F);
    NavLayerConfig l0;
    l0.layer = 0;
    l0.agent_radius = 0.5F;
    l0.agent_height = 1.8F;
    NavLayerConfig l1;
    l1.layer = 1;
    l1.agent_radius = 1.2F;
    l1.agent_height = 2.5F;
    nav.add_layer(l0);
    nav.add_layer(l1);
    CHECK(nav.find_layer_for_radius(0.4F) == 0);
    CHECK(nav.find_layer_for_radius(1.0F) == 1);

    const NavigationMesh m0 = make_grid_mesh(0.0F, 0.0F, 8, 8, 2.0F);
    const NavigationMesh m1 = make_grid_mesh(16.0F, 0.0F, 8, 8, 2.0F);
    const auto t0 = nav.build_tile_from_mesh({0, 0, 0}, m0);
    const auto t1 = nav.build_tile_from_mesh({1, 0, 0}, m1);
    REQUIRE(t0.ok());
    REQUIRE(t1.ok());
    REQUIRE(nav.add_tile(t0.value()).ok());
    REQUIRE(nav.add_tile(t1.value()).ok());
    CHECK(nav.tile_count() == 2U);

    const NavPointQueryResult q = nav.find_nearest_poly({15.0F, 0.0F, 8.0F});
    REQUIRE(q.ref != kInvalidPolyRef);
    CHECK(nav.is_valid_ref(q.ref));
    CHECK(q.bvh_nodes_visited < 64U);

    NavPathRequest req_across;
    req_across.start = {2.0F, 0.0F, 2.0F};
    req_across.goal = {30.0F, 0.0F, 14.0F};
    req_across.layer = 0;
    const NavPathResult across = nav.find_path(req_across);
    REQUIRE(across.found);
    CHECK_FALSE(across.partial);
    CHECK(across.corridor.size() >= 10U);
    REQUIRE(across.points.size() >= 2U);
    CHECK(across.points.front().x == doctest::Approx(2.0F).epsilon(0.1F));
    CHECK(across.points.back().x == doctest::Approx(30.0F).epsilon(0.1F));

    REQUIRE(nav.remove_tile({1, 0, 0}));
    CHECK(nav.tile_count() == 1U);
    const NavPathResult broken = nav.find_path(req_across);
    CHECK_FALSE(broken.found);
}

TEST_CASE("TiledNavMesh dynamic obstacle carving re-routes paths and restores on removal") {
    TiledNavMesh nav(16.0F, 0.05F);
    const NavigationMesh m0 = make_grid_mesh(0.0F, 0.0F, 8, 8, 2.0F, 0.25F);
    const auto t0 = nav.build_tile_from_mesh({0, 0, 0}, m0);
    REQUIRE(t0.ok());
    REQUIRE(nav.add_tile(t0.value()).ok());

    NavPathRequest req_line;
    req_line.start = {1.0F, 0.0F, 7.0F};
    req_line.goal = {15.0F, 0.0F, 7.0F};
    const NavPathResult clear = nav.find_path(req_line);
    REQUIRE(clear.found);

    DynamicObstacle obs;
    obs.shape = ObstacleShape::Box;
    obs.center = {8.0F, 0.0F, 7.0F};
    obs.half_extents = {1.5F, 2.0F, 4.5F};
    const std::uint32_t wall = nav.add_obstacle(obs);
    CHECK(nav.dirty_tile_count() == 1U);
    CHECK(nav.process_dirty_tiles(4U) == 1U);
    CHECK(nav.dirty_tile_count() == 0U);

    const NavPathResult rerouted = nav.find_path(req_line);
    REQUIRE(rerouted.found);
    CHECK(rerouted.total_cost > clear.total_cost);

    REQUIRE(nav.remove_obstacle(wall));
    CHECK(nav.process_dirty_tiles(4U) == 1U);
    const NavPathResult restored = nav.find_path(req_line);
    REQUIRE(restored.found);
    CHECK(restored.total_cost == doctest::Approx(clear.total_cost).epsilon(0.01F));
}

TEST_CASE("TiledNavMesh batch pathfinding is deterministic across Pool(0) and Pool(4), and "
          "NavCrowd avoids collisions") {
    TiledNavMesh nav(16.0F, 0.05F);
    const NavigationMesh m0 = make_grid_mesh(0.0F, 0.0F, 8, 8, 2.0F);
    REQUIRE(nav.add_tile(nav.build_tile_from_mesh({0, 0, 0}, m0).value()).ok());

    std::vector<NavPathRequest> batch;
    for (int i = 0; i < 8; ++i) {
        NavPathRequest r;
        r.start = {1.0F, 0.0F, 1.0F + static_cast<float>(i) * 1.5F};
        r.goal = {15.0F, 0.0F, 15.0F - static_cast<float>(i) * 1.5F};
        batch.push_back(r);
    }

    jobs::Pool serial(0);
    jobs::Pool parallel(4);
    const auto r_serial = nav.find_paths_batch(batch, &serial);
    const auto r_parallel = nav.find_paths_batch(batch, &parallel);
    REQUIRE(r_serial.size() == batch.size());
    REQUIRE(r_parallel.size() == batch.size());
    for (std::size_t i = 0U; i < batch.size(); ++i) {
        CHECK(r_serial[i].found == r_parallel[i].found);
        CHECK(r_serial[i].corridor == r_parallel[i].corridor);
        CHECK(r_serial[i].total_cost == doctest::Approx(r_parallel[i].total_cost));
    }

    NavCrowd crowd(&nav, 16U);
    CrowdAgentParams p1;
    p1.position = {2.0F, 0.0F, 8.0F};
    p1.radius = 0.5F;
    p1.max_speed = 4.0F;
    CrowdAgentParams p2;
    p2.position = {14.0F, 0.0F, 8.0F};
    p2.radius = 0.5F;
    p2.max_speed = 4.0F;
    const std::uint32_t a1 = crowd.add_agent(p1);
    const std::uint32_t a2 = crowd.add_agent(p2);
    REQUIRE(crowd.set_agent_target(a1, {14.0F, 0.0F, 8.0F}));
    REQUIRE(crowd.set_agent_target(a2, {2.0F, 0.0F, 8.0F}));

    float min_sep = 100.0F;
    for (int step = 0; step < 120; ++step) {
        crowd.step(0.05F, &serial);
        const CrowdAgentState* s1 = crowd.agent(a1);
        const CrowdAgentState* s2 = crowd.agent(a2);
        REQUIRE(s1 != nullptr);
        REQUIRE(s2 != nullptr);
        const float dx = static_cast<float>(s1->params.position.x - s2->params.position.x);
        const float dz = static_cast<float>(s1->params.position.z - s2->params.position.z);
        min_sep = std::min(min_sep, std::sqrt(dx * dx + dz * dz));
    }
    CHECK(min_sep > 0.35F);
    CHECK(crowd.agent(a1)->params.position.x > 8.0F);
    CHECK(crowd.agent(a2)->params.position.x < 8.0F);
}

}
