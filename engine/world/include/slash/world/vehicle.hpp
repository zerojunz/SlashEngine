#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/character.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kVehicleSuffix = ".vehicle.json";

[[nodiscard]] bool is_vehicle_path(std::string_view path);

struct VehicleBody {
    float length = 4.2F;
    float width = 1.8F;
    float height = 1.4F;
    float clearance = 0.3F;
    float cabin = 0.5F;
    Vec4 color{0.7F, 0.1F, 0.1F, 1.0F};
    Vec4 trim{0.12F, 0.12F, 0.12F, 1.0F};
    std::string model;
    bool draw = true;
};

struct VehiclePart {
    std::string name;
    std::string shape = "box";
    std::string model;
    Vec3 position;
    Vec3 size{1.0F, 1.0F, 1.0F};
    Vec3 rotation;
    std::string material = "paint";
    std::optional<Vec4> color;
    bool collide = false;
};

struct VehicleSeat {
    std::string name;
    Vec3 position;
    bool driver = false;
    bool door = false;
};

struct VehicleWheel {
    Vec3 position;
    float radius = 0.35F;
    float width = 0.25F;
    bool steer = false;
    bool drive = false;
    bool handbrake = false;
};

struct VehicleEngine {
    float max_torque = 300.0F;
    float max_rpm = 6500.0F;
    float idle_rpm = 900.0F;
    std::vector<std::pair<float, float>> torque_curve{{0.0F, 0.6F}, {0.5F, 1.0F}, {1.0F, 0.75F}};
    float thrust = 0.0F;
};

struct VehicleGears {
    std::vector<float> ratios{3.5F, 2.2F, 1.5F, 1.1F, 0.9F};
    float reverse = 3.2F;
    float final_drive = 3.7F;
    float shift_up = 0.85F;
    float shift_down = 0.35F;
    float shift_time = 0.25F;
    float efficiency = 0.9F;
};

struct VehiclePhysics {
    float mass = 1200.0F;
    Vec3 center_of_mass{0.0F, 0.45F, 0.0F};
    VehicleEngine engine;
    VehicleGears gears;
    std::string differential = "rear";
    float front_share = 0.5F;
    float max_steer = 0.6F;
    float steer_speed = 2.0F;
    float steer_at_speed = 0.5F;
    float brake_force = 4000.0F;
    float handbrake_force = 6000.0F;
    float suspension_stiffness = 40.0F;
    float suspension_damping = 2.5F;
    float suspension_relaxation = 2.8F;
    float suspension_travel = 0.2F;
    float suspension_rest = 0.15F;
    float suspension_max_force = 0.0F;
    float tire_friction = 10.5F;
    float roll_influence = 0.1F;
    float drag = 0.35F;
    float balance = 0.0F;
    float water_level = 0.0F;
    float draft = 0.5F;
    float water_drag = 2.0F;
    float rudder = 1.5F;
    float lift = 1.2F;
    float control = 1.0F;
};

struct VehicleDamage {
    float per_impulse = 0.02F;
    float knockdown = 400.0F;
    float min_speed = 1.5F;
};

struct VehicleDesign {
    std::array<float, 2> top_speed{0.0F, 0.0F};
    std::array<float, 2> acceleration{0.0F, 0.0F};
    std::array<float, 2> braking_distance{0.0F, 0.0F};
    std::array<float, 2> turning_radius{0.0F, 0.0F};
};

struct VehicleRecipe {
    std::string name;
    std::string kind = "car";
    VehicleBody body;
    std::vector<VehicleSeat> seats;
    std::vector<VehicleWheel> wheels;
    std::vector<VehiclePart> parts;
    float wing_span = 0.0F;
    float wing_chord = 0.0F;
    VehiclePhysics physics;
    VehicleDamage damage;
    VehicleDesign design;
    std::map<std::string, std::string, std::less<>> vfx;
};

[[nodiscard]] json::Value vehicle_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_vehicle(const json::Value& doc);

[[nodiscard]] Result<VehicleRecipe> parse_vehicle(const json::Value& source,
                                                  const FileReader& read_file);
[[nodiscard]] Result<json::Value> resolve_vehicle(const json::Value& doc,
                                                  const FileReader& read_file);
[[nodiscard]] Result<VehicleRecipe> tuned_vehicle(const json::Value& resolved,
                                                  const json::Value& overrides);

[[nodiscard]] bool vehicle_rolls(const VehicleRecipe& recipe);

[[nodiscard]] Result<std::shared_ptr<const VehicleRecipe>> load_vehicle(const World& world,
                                                                        std::string_view path);
[[nodiscard]] Result<json::Value> load_vehicle_json(const World& world, std::string_view path);
void prepare_vehicles(World& world);

struct DriveInput {
    float throttle = 0.0F;
    float brake = 0.0F;
    float handbrake = 0.0F;
    float steer = 0.0F;
    float pitch = 0.0F;
};

struct DriveOutput {
    float force = 0.0F;
    float brake = 0.0F;
    float handbrake = 0.0F;
    float steer = 0.0F;
};

struct DriveState {
    int gear = 1;
    float rpm = 0.0F;
    float shift_timer = 0.0F;
    float steer = 0.0F;
};
[[nodiscard]] DriveOutput drive_step(const VehiclePhysics& physics, DriveState& state,
                                     const DriveInput& input, float wheel_rpm, float speed,
                                     float wheel_radius, float tick_seconds);

[[nodiscard]] float torque_share(const VehicleEngine& engine, float rpm_share);

struct VehicleSideView {
    struct Piece {
        std::string name;
        std::vector<Vec2> points;
        Vec4 color;
    };
    std::vector<Piece> body;
    std::vector<std::pair<Vec2, float>> wheels;
    std::vector<std::size_t> wheel_of;
};
[[nodiscard]] VehicleSideView vehicle_side_view(const VehicleRecipe& recipe);

}
