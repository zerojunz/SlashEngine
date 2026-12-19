// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::navigation {

inline constexpr std::string_view kMeshSuffix = ".navmesh.json";
inline constexpr std::string_view kPolygonSuffix = ".navmesh2d.json";

enum class ParsedGeometry : std::uint8_t { MeshInstances, StaticColliders, Both };
enum class Partition3D : std::uint8_t { Watershed, Monotone, Layers };
enum class Partition2D : std::uint8_t { ConvexPartition, Triangulate };

struct NavigationMesh {
    std::vector<Vec3> vertices;
    std::vector<std::vector<int>> polygons;
    float cell_size = 0.25F;
    float cell_height = 0.25F;
    Partition3D sample_partition_type = Partition3D::Watershed;
    ParsedGeometry geometry_parsed_geometry_type = ParsedGeometry::Both;
    std::uint32_t geometry_collision_mask = 0xFFFFFFFFU;
    float border_size = 0.0F;
    float agent_height = 1.5F;
    float agent_radius = 0.5F;
    float agent_max_climb = 0.25F;
    float agent_max_slope = 45.0F;
    float region_min_size = 2.0F;
    float region_merge_size = 20.0F;
    float edge_max_length = 0.0F;
    float edge_max_error = 1.3F;
    float vertices_per_polygon = 6.0F;
    float detail_sample_distance = 6.0F;
    float detail_sample_max_error = 1.0F;
    bool filter_low_hanging_obstacles = false;
    bool filter_ledge_spans = false;
    bool filter_walkable_low_height_spans = false;
    Vec3 filter_baking_aabb_position;
    Vec3 filter_baking_aabb_size;
    Vec3 filter_baking_aabb_offset;
};

struct NavigationPolygon {
    std::vector<Vec2> vertices;
    std::vector<std::vector<int>> polygons;
    std::vector<std::vector<Vec2>> outlines;
    float cell_size = 1.0F;
    Partition2D sample_partition_type = Partition2D::ConvexPartition;
    ParsedGeometry parsed_geometry_type = ParsedGeometry::Both;
    std::uint32_t parsed_collision_mask = 0xFFFFFFFFU;
    float border_size = 0.0F;
    float agent_radius = 10.0F;
    Vec2 baking_rect_position;
    Vec2 baking_rect_size;
    Vec2 baking_rect_offset;
};

[[nodiscard]] json::Value mesh_schema();
[[nodiscard]] json::Value polygon_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_mesh(const json::Value& doc);
[[nodiscard]] std::vector<json::ValidationError> validate_polygon(const json::Value& doc);

[[nodiscard]] Result<NavigationMesh> parse_mesh(const json::Value& doc);
[[nodiscard]] Result<NavigationPolygon> parse_polygon(const json::Value& doc);

void add_asset_types(asset::Assets& assets);


struct SourceGeometry3D {
    std::vector<float> vertices;
    std::vector<int> indices;
    struct Obstruction {
        std::vector<Vec3> vertices;
        float elevation = 0.0F;
        float height = 0.0F;
        bool carve = false;
    };
    std::vector<Obstruction> projected_obstructions{}; // NOLINT(readability-redundant-member-init)
};

struct SourceGeometry2D {
    std::vector<std::vector<Vec2>> traversable_outlines;
    std::vector<std::vector<Vec2>> obstruction_outlines;
    struct Obstruction {
        std::vector<Vec2> vertices;
        bool carve = false;
    };
    std::vector<Obstruction> projected_obstructions{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] SourceGeometry3D parse_source_geometry(const world::World& world,
                                                     asset::Assets& assets, entt::entity root,
                                                     const NavigationMesh& settings,
                                                     std::vector<std::string>* warnings = nullptr);
struct EntityGeometry {
    entt::entity entity = entt::null;
    SourceGeometry3D geometry;
};
[[nodiscard]] std::vector<EntityGeometry>
world_geometry(const world::World& world, asset::Assets& assets, const NavigationMesh& settings,
               std::vector<std::string>* warnings = nullptr);
[[nodiscard]] SourceGeometry2D parse_source_geometry(const world::World& world,
                                                     asset::Assets& assets, entt::entity root,
                                                     const NavigationPolygon& settings,
                                                     std::vector<std::string>* warnings = nullptr);

[[nodiscard]] Result<NavigationMesh> bake(const NavigationMesh& settings,
                                          const SourceGeometry3D& geometry,
                                          std::vector<std::string>* warnings = nullptr);
[[nodiscard]] Result<NavigationPolygon> bake(const NavigationPolygon& settings,
                                             const SourceGeometry2D& geometry);

[[nodiscard]] json::Value with_polygons(json::Value doc, const NavigationMesh& mesh);
[[nodiscard]] json::Value with_polygons(json::Value doc, const NavigationPolygon& polygon);

struct MapSettings {
    float cell_size = 0.25F;
    float cell_height = 0.25F;
    float merge_rasterizer_cell_scale = 1.0F;
    bool use_edge_connections = true;
    float edge_connection_margin = 0.25F;
    float link_connection_radius = 1.0F;
    Vec3 up{0.0F, 1.0F, 0.0F};

    friend bool operator==(const MapSettings&, const MapSettings&) = default;
};

struct Settings {
    MapSettings map_2d{.cell_size = 1.0F,
                       .cell_height = 1.0F,
                       .edge_connection_margin = 1.0F,
                       .link_connection_radius = 4.0F};
    MapSettings map_3d;

    friend bool operator==(const Settings&, const Settings&) = default;
};

enum class Map : std::uint8_t { TwoD, ThreeD };

[[nodiscard]] json::Value settings_schema(Map map);
[[nodiscard]] MapSettings parse_settings(Map map, const json::Value& settings);

void install(world::World& world, asset::Assets& assets, const Settings& settings = {});
void set_settings(world::World& world, const Settings& settings);


enum class Postprocessing : std::uint8_t { CorridorFunnel, EdgeCentered, None };
[[nodiscard]] std::string_view postprocessing_name(Postprocessing postprocessing);
[[nodiscard]] bool postprocessing_from_name(std::string_view name, Postprocessing& out);

struct PathOptions {
    std::uint32_t navigation_layers = 1;
    Postprocessing postprocessing = Postprocessing::CorridorFunnel;
    bool simplify_path = false;
    float simplify_epsilon = 0.0F;
    std::vector<entt::entity> excluded_regions{}; // NOLINT(readability-redundant-member-init)
    std::vector<entt::entity> included_regions{}; // NOLINT(readability-redundant-member-init)
    float path_return_max_length = 0.0F;
    float path_return_max_radius = 0.0F;
    int path_search_max_polygons = 4096;
    float path_search_max_distance = 0.0F;
};

enum class Segment : std::uint8_t { Region, Link };

template <typename V>
struct Path {
    std::vector<V> points;
    std::vector<Segment> types;
    std::vector<entt::entity> owners;
    float length = 0.0F;
};

[[nodiscard]] Path<Vec2> query_path(world::World& world, Vec2 start, Vec2 target,
                                    const PathOptions& options = {});
[[nodiscard]] Path<Vec3> query_path(world::World& world, Vec3 start, Vec3 target,
                                    const PathOptions& options = {});

struct ClosestPoint2D {
    Vec2 point;
    entt::entity owner = entt::null;
};
struct ClosestPoint3D {
    Vec3 point;
    Vec3 normal;
    entt::entity owner = entt::null;
};
[[nodiscard]] ClosestPoint2D closest_point(world::World& world, Vec2 point);
[[nodiscard]] ClosestPoint3D closest_point(world::World& world, Vec3 point);

[[nodiscard]] Vec2 random_point_2d(world::World& world, std::uint32_t navigation_layers,
                                   bool uniformly, std::uint64_t seed);
[[nodiscard]] Vec3 random_point_3d(world::World& world, std::uint32_t navigation_layers,
                                   bool uniformly, std::uint64_t seed);

struct MapInfo {
    std::uint64_t iteration_id = 0;
    std::size_t regions = 0;
    std::size_t links = 0;
    std::size_t polygons = 0;
    std::size_t edge_connections = 0;
    std::size_t free_edges = 0;
    std::size_t merge_errors = 0;
    struct Error {
        std::string id;
        std::string message;
    };
    std::vector<Error> errors{}; // NOLINT(readability-redundant-member-init)
};
[[nodiscard]] MapInfo map_info(world::World& world, Map map);

void sync(world::World& world);


void set_target_position(world::World& world, entt::entity agent, Vec2 position);
void set_target_position(world::World& world, entt::entity agent, Vec3 position);

[[nodiscard]] Vec2 next_path_position_2d(world::World& world, entt::entity agent);
[[nodiscard]] Vec3 next_path_position_3d(world::World& world, entt::entity agent);
[[nodiscard]] bool is_navigation_finished(world::World& world, entt::entity agent);
[[nodiscard]] bool is_target_reached(const world::World& world, entt::entity agent);
[[nodiscard]] bool is_target_reachable(world::World& world, entt::entity agent);
[[nodiscard]] Vec2 final_position_2d(world::World& world, entt::entity agent);
[[nodiscard]] Vec3 final_position_3d(world::World& world, entt::entity agent);
[[nodiscard]] float distance_to_target(const world::World& world, entt::entity agent);

[[nodiscard]] Vec2 safe_velocity_2d(const world::World& world, entt::entity agent);
[[nodiscard]] Vec3 safe_velocity_3d(const world::World& world, entt::entity agent);
void set_velocity_forced(world::World& world, entt::entity agent, Vec2 velocity);
void set_velocity_forced(world::World& world, entt::entity agent, Vec3 velocity);

struct AgentInfo {
    bool target_submitted = false;
    bool navigation_finished = true;
    bool target_reached = false;
    bool last_waypoint_reached = false;
    std::size_t path_index = 0;
    Path<Vec3> path;
    Vec3 safe_velocity;
};
[[nodiscard]] AgentInfo agent_info(world::World& world, entt::entity agent);

struct Snapshot {
    std::shared_ptr<const void> state;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

[[nodiscard]] std::vector<json::ValidationError> check_scene(const json::Value& as_written,
                                                             const world::FileReader& reader);

}
