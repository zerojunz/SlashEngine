#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slash::physics3d {

struct PacejkaParams {
    float stiffness_b = 10.0F;
    float shape_c = 1.9F;
    float peak_d = 1.0F;
    float curvature_e = 0.97F;
};

struct WheelPhysicsConfig {
    Vec3 attachment_point{0.0F, 0.0F, 0.0F};
    float radius = 0.35F;
    float width = 0.22F;
    float suspension_min_length = 0.1F;
    float suspension_max_length = 0.45F;
    float suspension_frequency_hz = 2.0F;
    float suspension_damping = 0.5F;
    float max_steer_rad = 0.55F;
    bool driven = true;
    bool steerable = false;
    PacejkaParams longitudinal;
    PacejkaParams lateral;
};

struct AntiRollBarConfig {
    std::uint32_t left_wheel = 0U;
    std::uint32_t right_wheel = 1U;
    float stiffness = 1200.0F;
};

struct BuoyancyHullConfig {
    float water_density = 1000.0F;
    float hull_volume_m3 = 2.0F;
    float linear_drag = 0.8F;
    float angular_drag = 0.4F;
    float buoyancy_center_y = -0.15F;
};

struct VehiclePhysicsConfig {
    float chassis_mass_kg = 1400.0F;
    float max_engine_torque_nm = 420.0F;
    float max_brake_torque_nm = 1800.0F;
    std::vector<WheelPhysicsConfig> wheels;
    std::vector<AntiRollBarConfig> anti_roll_bars;
    BuoyancyHullConfig buoyancy;
};

struct WheelContactState {
    bool in_contact = false;
    float compression = 0.0F;
    float compression_velocity = 0.0F;
    float slip_ratio = 0.0F;
    float slip_angle_rad = 0.0F;
    float normal_load_n = 0.0F;
    float longitudinal_force_n = 0.0F;
    float lateral_force_n = 0.0F;
    float suspension_force_n = 0.0F;
};

struct BuoyancyForceResult {
    float submerged_fraction = 0.0F;
    Vec3 upward_force_n{0.0F, 0.0F, 0.0F};
    Vec3 drag_force_n{0.0F, 0.0F, 0.0F};
};

[[nodiscard]] float evaluate_pacejka_tire(float slip, const PacejkaParams& params) noexcept;

[[nodiscard]] std::vector<float>
compute_anti_roll_forces(const std::vector<WheelContactState>& wheels,
                         const std::vector<AntiRollBarConfig>& bars);

[[nodiscard]] BuoyancyForceResult compute_hull_buoyancy(float hull_bottom_y, float hull_height,
                                                        float water_surface_y, Vec3 linear_velocity,
                                                        const BuoyancyHullConfig& config) noexcept;

struct TriangleMeshInput {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    std::vector<std::uint32_t> indices;
    std::string exterior_material;
};

struct FractureCookOptions {
    std::uint32_t cell_count = 8U;
    std::uint32_t seed = 1337U;
    float interior_uv_scale = 1.0F;
    std::string interior_material = "fracture_interior";
    bool allow_non_watertight = true;
    float min_piece_volume = 1.0e-5F;
};

struct FractureShard {
    std::uint32_t shard_id = 0U;
    Vec3 center_of_mass{0.0F, 0.0F, 0.0F};
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
    float estimated_volume = 0.0F;
    std::vector<Vec3> positions;
    std::vector<Vec2> uvs;
    std::vector<std::uint32_t> indices;
    std::vector<bool> interior_face_flags;
    std::string exterior_material;
    std::string interior_material;
};

struct GeometryCollection {
    std::uint32_t seed = 0U;
    bool source_watertight = true;
    std::vector<FractureShard> shards;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> adjacency_bonds;
};

[[nodiscard]] Result<GeometryCollection>
cook_geometry_collection(const TriangleMeshInput& mesh, const FractureCookOptions& options = {});

struct DebrisSlot {
    std::uint32_t shard_id = 0U;
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
    float age_sec = 0.0F;
    float lifetime_sec = 5.0F;
    bool active = false;
};

class DebrisObjectPool {
public:
    explicit DebrisObjectPool(std::size_t capacity = 128U);
    std::size_t spawn(std::uint32_t shard_id, Vec3 position, Vec3 velocity,
                      float lifetime_sec = 5.0F);
    void step(float dt_seconds, Vec3 gravity = {0.0F, -9.81F, 0.0F});
    [[nodiscard]] std::size_t active_count() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }
    [[nodiscard]] const std::vector<DebrisSlot>& slots() const noexcept { return slots_; }

private:
    std::vector<DebrisSlot> slots_;
    std::size_t recycle_cursor_ = 0U;
};

struct TetrahedralCage {
    std::vector<Vec3> vertices;
    std::vector<std::array<std::uint32_t, 4>> tetrahedra;
    std::vector<std::uint32_t> surface_to_cage;
    float total_volume = 0.0F;
};

[[nodiscard]] Result<TetrahedralCage>
build_tetrahedral_cage_from_mesh(const TriangleMeshInput& mesh, int grid_resolution = 6);

}
