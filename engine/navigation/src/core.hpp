// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <limits>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::navigation::detail {

inline constexpr float kCmpEpsilon = 0.00001F;
inline constexpr float kFloatMax = std::numeric_limits<float>::max();


inline float dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}
inline float length_squared(Vec3 v) {
    return dot(v, v);
}
inline float length(Vec3 v) {
    return std::sqrt(length_squared(v));
}
inline float distance(Vec3 a, Vec3 b) {
    return length(b - a);
}
inline float distance_squared(Vec3 a, Vec3 b) {
    return length_squared(b - a);
}
inline Vec3 divided(Vec3 v, float s) {
    return {v.x / s, v.y / s, v.z / s};
}
inline Vec3 normalized(Vec3 v) {
    const float squared = length_squared(v);
    if (squared == 0.0F) {
        return {};
    }
    return divided(v, std::sqrt(squared));
}
inline float lerp(float a, float b, float weight) {
    return a + (weight * (b - a));
}
inline Vec3 lerp(Vec3 a, Vec3 b, float weight) {
    return {lerp(a.x, b.x, weight), lerp(a.y, b.y, weight), lerp(a.z, b.z, weight)};
}
inline bool is_zero_approx(float value) {
    return std::abs(value) < kCmpEpsilon;
}
inline bool is_equal_approx(float a, float b) {
    if (a == b) {
        return true;
    }
    float tolerance = kCmpEpsilon * std::abs(a);
    if (tolerance < kCmpEpsilon) {
        tolerance = kCmpEpsilon;
    }
    return std::abs(a - b) < tolerance;
}
inline bool is_equal_approx(Vec3 a, Vec3 b) {
    return is_equal_approx(a.x, b.x) && is_equal_approx(a.y, b.y) && is_equal_approx(a.z, b.z);
}

Vec3 closest_point_to_segment(Vec3 point, Vec3 a, Vec3 b);
Vec3 closest_point_on_face(Vec3 v0, Vec3 v1, Vec3 v2, Vec3 point);
float face_area(Vec3 v0, Vec3 v1, Vec3 v2);

struct Aabb {
    Vec3 position;
    Vec3 size;

    void expand_to(Vec3 point);
    [[nodiscard]] Aabb grown(float by) const;
    [[nodiscard]] bool has_point(Vec3 point) const;
};

class Random {
public:
    explicit Random(std::uint64_t seed);
    std::uint32_t next();
    float unit();
    int between(int from, int to);

private:
    std::uint64_t state_ = 0;
    std::uint64_t increment_ = 0;
};


enum class OwnerType : std::uint8_t { Region, Link };

struct Base;

struct Polygon {
    std::uint32_t id = std::numeric_limits<std::uint32_t>::max();
    const Base* owner = nullptr;
    std::vector<Vec3> vertices;
    float surface_area = 0.0F;
};

struct Connection {
    const Polygon* polygon = nullptr;
    int edge = -1;
    Vec3 pathway_start;
    Vec3 pathway_end;
};

struct EdgeKey {
    std::uint64_t a = 0;
    std::uint64_t b = 0;

    friend bool operator==(const EdgeKey&, const EdgeKey&) = default;
};
struct EdgeKeyHash {
    std::size_t operator()(const EdgeKey& key) const noexcept;
};
std::uint64_t point_key(Vec3 position, Vec3 cell_size);
EdgeKey edge_key(Vec3 a, Vec3 b, Vec3 cell_size);

struct ConnectableEdge {
    EdgeKey key;
    std::uint32_t polygon_index = 0;
    int edge = -1;
    Vec3 pathway_start;
    Vec3 pathway_end;
};

struct Base {
    Base() = default;
    Base(const Base&) = delete;
    Base& operator=(const Base&) = delete;
    Base(Base&&) = delete;
    Base& operator=(Base&&) = delete;
    ~Base() = default;

    bool enabled = true;
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;
    OwnerType type = OwnerType::Region;
    entt::entity owner = entt::null;
    bool use_edge_connections = false;
    std::vector<Polygon> polygons;
    std::vector<std::vector<Connection>> internal_connections;
};

struct RegionSource {
    entt::entity owner = entt::null;
    bool enabled = true;
    bool use_edge_connections = true;
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;
    std::vector<Vec3> vertices;
    std::vector<std::vector<int>> polygons;
};

struct Region : Base {
    float surface_area = 0.0F;
    Aabb bounds;
    std::vector<ConnectableEdge> external_edges;
    int edge_merge_errors = 0;
};

std::shared_ptr<const Region> build_region(const RegionSource& source, Vec3 merge_cell_size);

struct Link : Base {
    bool bidirectional = true;
    Vec3 start_position;
    Vec3 end_position;
};


struct MapBuild {
    bool use_edge_connections = true;
    float edge_connection_margin = 0.25F;
    float link_connection_radius = 1.0F;
    Vec3 up{0.0F, 1.0F, 0.0F};
};

struct NavigationPoly {
    const Polygon* poly = nullptr;
    std::uint32_t traversable_poly_index = std::numeric_limits<std::uint32_t>::max();
    int back_navigation_poly_id = -1;
    int back_navigation_edge = -1;
    Vec3 back_navigation_edge_pathway_start;
    Vec3 back_navigation_edge_pathway_end;
    Vec3 entry;
    float traveled_distance = 0.0F;
    float distance_to_destination = 0.0F;

    [[nodiscard]] float total_travel_cost() const {
        return traveled_distance + distance_to_destination;
    }
    void reset() {
        poly = nullptr;
        traversable_poly_index = std::numeric_limits<std::uint32_t>::max();
        back_navigation_poly_id = -1;
        back_navigation_edge = -1;
        traveled_distance = kFloatMax;
        distance_to_destination = 0.0F;
    }
};

class Heap {
public:
    static constexpr std::uint32_t kInvalidIndex = std::numeric_limits<std::uint32_t>::max();

    [[nodiscard]] bool empty() const { return buffer_.empty(); }
    void push(NavigationPoly* poly);
    NavigationPoly* pop();
    void shift(std::uint32_t index);
    void clear();

private:
    static bool less(const NavigationPoly* a, const NavigationPoly* b);
    bool shift_up(std::uint32_t index);
    bool shift_down(std::uint32_t index);

    std::vector<NavigationPoly*> buffer_;
};

struct Map {
    Vec3 up{0.0F, 1.0F, 0.0F};
    std::vector<std::shared_ptr<const Region>> regions;
    std::vector<std::shared_ptr<const Link>> links;
    std::unordered_map<const Base*, std::vector<std::vector<Connection>>> external;
    std::vector<Polygon> link_polygons;
    std::unordered_map<const Polygon*, std::uint32_t> poly_to_id;
    int polygon_count = 0;
    int edge_connection_count = 0;
    int edge_free_count = 0;
    int edge_merge_errors = 0;

    mutable std::vector<NavigationPoly> path_corridor;
    mutable Heap traversable_polys;
};

void build_map(Map& map, const MapBuild& build);


enum class PostProcessing : std::uint8_t { CorridorFunnel, EdgeCentered, None };

struct PathTask {
    Vec3 start_position;
    Vec3 target_position;
    std::uint32_t navigation_layers = 1;
    PostProcessing path_postprocessing = PostProcessing::CorridorFunnel;
    bool simplify_path = false;
    float simplify_epsilon = 0.0F;
    std::vector<entt::entity> excluded_regions;
    std::vector<entt::entity> included_regions;
    float path_return_max_length = 0.0F;
    float path_return_max_radius = 0.0F;
    int path_search_max_polygons = 4096;
    float path_search_max_distance = 0.0F;

    std::vector<Vec3> path_points;
    std::vector<OwnerType> path_types;
    std::vector<entt::entity> path_owners;
    float path_length = 0.0F;

    Vec3 begin_position;
    Vec3 end_position;
    const Polygon* begin_polygon = nullptr;
    const Polygon* end_polygon = nullptr;
    std::uint32_t least_cost_id = 0;
    bool finished = false;
};

void query_path(const Map& map, PathTask& task);

struct ClosestPoint {
    Vec3 point;
    Vec3 normal;
    entt::entity owner = entt::null;
};
ClosestPoint closest_point(const Map& map, Vec3 point);
Vec3 random_point(const Map& map, std::uint32_t navigation_layers, bool uniformly, Random& random);

}
