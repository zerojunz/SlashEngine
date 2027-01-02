#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/navigation/navigation.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace slash::navigation {

struct NavTileCoord {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t layer = 0;

    friend bool operator==(const NavTileCoord&, const NavTileCoord&) = default;
};

struct NavTileCoordHash {
    std::size_t operator()(const NavTileCoord& c) const noexcept {
        std::uint64_t h = static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x));
        h = (h * 0x9E3779B97F4A7C15ULL) ^
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.y));
        h = (h * 0x9E3779B97F4A7C15ULL) ^
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.layer));
        return static_cast<std::size_t>(h ^ (h >> 32U));
    }
};

using NavPolyRef = std::uint64_t;
inline constexpr NavPolyRef kInvalidPolyRef = 0ULL;

struct NavPortalLink {
    std::uint32_t edge_index = 0U;
    NavPolyRef target_ref = kInvalidPolyRef;
    Vec3 portal_left{0.0F, 0.0F, 0.0F};
    Vec3 portal_right{0.0F, 0.0F, 0.0F};
};

struct NavTilePoly {
    std::vector<std::uint32_t> indices;
    std::vector<NavPortalLink> links;
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
    Vec3 centroid{0.0F, 0.0F, 0.0F};
    float area_cost = 1.0F;
    std::uint16_t flags = 1U;
    bool carved = false;
};

struct NavTileBvhNode {
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
    std::int32_t left = -1;
    std::int32_t right = -1;
    std::int32_t poly_index = -1;
};

struct NavTile {
    NavTileCoord coord;
    std::uint16_t generation = 1U;
    float agent_radius = 0.5F;
    std::vector<Vec3> vertices;
    std::vector<NavTilePoly> polygons;
    std::vector<NavTileBvhNode> bvh;
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
};

struct NavLayerConfig {
    std::int32_t layer = 0;
    float agent_radius = 0.5F;
    float agent_height = 1.8F;
};

enum class ObstacleShape : std::uint8_t { Box, Cylinder };

struct DynamicObstacle {
    std::uint32_t id = 0U;
    ObstacleShape shape = ObstacleShape::Box;
    Vec3 center{0.0F, 0.0F, 0.0F};
    Vec3 half_extents{0.5F, 1.0F, 0.5F};
    float radius = 0.5F;
    float height = 2.0F;
    bool active = true;
};

struct NavQueryFilter {
    std::uint16_t include_flags = 0xFFFFU;
    std::uint16_t exclude_flags = 0U;
};

struct NavPathRequest {
    Vec3 start{0.0F, 0.0F, 0.0F};
    Vec3 goal{0.0F, 0.0F, 0.0F};
    std::int32_t layer = 0;
    Vec3 search_extents{4.0F, 4.0F, 4.0F};
    NavQueryFilter filter;
};

struct NavPathResult {
    bool found = false;
    bool partial = false;
    std::vector<NavPolyRef> corridor;
    std::vector<Vec3> points;
    float total_cost = 0.0F;
};

struct NavPointQueryResult {
    NavPolyRef ref = kInvalidPolyRef;
    Vec3 nearest_point{0.0F, 0.0F, 0.0F};
    float distance_sq = 0.0F;
    std::size_t bvh_nodes_visited = 0U;
};

class TiledNavMesh {
public:
    explicit TiledNavMesh(float tile_size = 32.0F, float portal_weld_epsilon = 0.05F) noexcept;

    [[nodiscard]] float tile_size() const noexcept { return tile_size_; }

    void add_layer(const NavLayerConfig& config);
    [[nodiscard]] std::int32_t find_layer_for_radius(float agent_radius) const noexcept;

    [[nodiscard]] Result<NavTile> build_tile_from_mesh(const NavTileCoord& coord,
                                                       const NavigationMesh& mesh) const;
    [[nodiscard]] Result<void> add_tile(NavTile tile);
    bool remove_tile(const NavTileCoord& coord);
    [[nodiscard]] bool has_tile(const NavTileCoord& coord) const noexcept;
    [[nodiscard]] std::size_t tile_count() const noexcept { return active_tile_count_; }

    std::uint32_t add_obstacle(const DynamicObstacle& obstacle);
    bool update_obstacle(const DynamicObstacle& obstacle);
    bool remove_obstacle(std::uint32_t obstacle_id);
    std::size_t process_dirty_tiles(std::size_t max_tiles = 4U);
    [[nodiscard]] std::size_t dirty_tile_count() const noexcept { return dirty_tiles_.size(); }

    [[nodiscard]] NavPointQueryResult find_nearest_poly(const Vec3& point,
                                                        const Vec3& extents = {4.0F, 4.0F, 4.0F},
                                                        std::int32_t layer = 0,
                                                        const NavQueryFilter& filter = {}) const;

    [[nodiscard]] std::vector<NavPolyRef> query_polygons(const Vec3& aabb_min, const Vec3& aabb_max,
                                                         std::int32_t layer = 0,
                                                         const NavQueryFilter& filter = {}) const;

    [[nodiscard]] NavPathResult find_path(const NavPathRequest& request) const;
    [[nodiscard]] std::vector<NavPathResult>
    find_paths_batch(const std::vector<NavPathRequest>& requests, jobs::Pool* pool = nullptr) const;

    [[nodiscard]] bool is_valid_ref(NavPolyRef ref) const noexcept;

private:
    struct TileSlot {
        bool occupied = false;
        std::uint16_t generation = 1U;
        NavTile tile;
    };

    [[nodiscard]] static NavPolyRef encode_ref(std::uint32_t slot_index, std::uint32_t poly_index,
                                               std::uint16_t generation) noexcept;
    static void decode_ref(NavPolyRef ref, std::uint32_t& slot_index, std::uint32_t& poly_index,
                           std::uint16_t& generation) noexcept;

    void build_bvh(NavTile& tile) const;
    void build_intra_tile_links(std::uint32_t slot_index);
    void stitch_cross_tile_links(std::uint32_t slot_index);
    void unstitch_references_to_slot(std::uint32_t slot_index);
    void mark_tiles_dirty_for_obstacle(const DynamicObstacle& obstacle);
    void apply_obstacles_to_slot(std::uint32_t slot_index);

    float tile_size_ = 32.0F;
    float portal_weld_epsilon_ = 0.05F;
    std::vector<NavLayerConfig> layers_;
    std::vector<TileSlot> slots_;
    std::unordered_map<NavTileCoord, std::uint32_t, NavTileCoordHash> coord_to_slot_;
    std::size_t active_tile_count_ = 0U;
    std::uint32_t next_obstacle_id_ = 1U;
    std::unordered_map<std::uint32_t, DynamicObstacle> obstacles_;
    std::vector<NavTileCoord> dirty_tiles_;
};

struct CrowdAgentParams {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
    Vec3 target{0.0F, 0.0F, 0.0F};
    float radius = 0.5F;
    float max_speed = 4.0F;
    float max_acceleration = 12.0F;
    float separation_weight = 1.5F;
    std::int32_t layer = 0;
    bool has_target = false;
};

struct CrowdAgentState {
    std::uint32_t id = 0U;
    CrowdAgentParams params;
    std::vector<Vec3> path;
    std::size_t waypoint_index = 0U;
    bool arrived = false;
};

class NavCrowd {
public:
    explicit NavCrowd(const TiledNavMesh* navmesh = nullptr,
                      std::size_t max_agents = 256U) noexcept;

    void set_navmesh(const TiledNavMesh* navmesh) noexcept { navmesh_ = navmesh; }
    std::uint32_t add_agent(const CrowdAgentParams& params);
    bool remove_agent(std::uint32_t agent_id);
    bool set_agent_target(std::uint32_t agent_id, const Vec3& target);
    [[nodiscard]] const CrowdAgentState* agent(std::uint32_t agent_id) const noexcept;
    [[nodiscard]] std::size_t agent_count() const noexcept { return agents_.size(); }

    void step(float dt_seconds, jobs::Pool* pool = nullptr);

private:
    const TiledNavMesh* navmesh_ = nullptr;
    std::size_t max_agents_ = 256U;
    std::uint32_t next_agent_id_ = 1U;
    std::vector<CrowdAgentState> agents_;
};

}
