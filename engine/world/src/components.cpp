#include "slash/world/components.hpp"

#include "slash/world/component_registry.hpp"

#include <initializer_list>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

namespace slash::world {

namespace {

// The 20 render layers.
constexpr double kMaxMask = 1048575;

// A member of a struct a component holds, for describe_members.
struct Member {
    std::string_view name;
    FieldMeta meta;
};

// Documents the members of the struct at a field's path: "angular_x" for a struct, "items[]"
// for a list's, "joints{}" for a map's.
ComponentType& describe_members(ComponentType& type, std::string_view path,
                                std::initializer_list<Member> members) {
    for (const Member& member : members) {
        type.describe(std::string(path) + "." + std::string(member.name), member.meta);
    }
    return type;
}

// A gradient's points, as particles' color ramps hold them.
void describe_gradient(ComponentType& type, std::string_view field) {
    describe_members(type, std::string(field) + "[]",
                     {{"offset", {.doc = "Where it is along the gradient, from 0 to 1."}},
                      {"color", {.doc = "Its color, as [r, g, b, a] from 0 to 1."}}});
}

// The items of a PopupList or MenuButton.
void describe_menu_items(ComponentType& type) {
    describe_members(
        type, "items[]",
        {{"text", {.doc = "What it says; with separator, the label in the line."}},
         {"icon",
          {.doc = "Project path of a PNG, BMP or KTX2 file shown before the text; \"\" for "
                  "none."}},
         {"checkable", {.doc = R"("none", "check" (a check box) or "radio" (a radio button).)"}},
         {"checked", {.doc = "Its check box or radio button is checked."}},
         {"id", {.doc = "What id_pressed reports; -1 for the item's index."}},
         {"disabled", {.doc = "Shown greyed out; it can't be picked."}},
         {"separator", {.doc = "A line across the menu, around the text if it has some."}},
         {"indent", {.doc = "Indented this many times the theme's indent."}},
         {"tooltip", {.doc = "Shown once the pointer rests on the item."}},
         {"auto_translate_mode",
          {.doc = "Whether its text shows translated: \"inherit\" (as its menu), \"always\" "
                  "or \"disabled\"."}}});
}

// The 2D physics components. Fields every body has come first.
void register_physics_components(ComponentRegistry& registry) {
    const FieldMeta layer{.doc = "The physics layers it is in, as bits: layer 1 is 1, layer 2 is "
                                 "2, layer 3 is 4."};
    const FieldMeta mask{.doc = "The layers it collides with or detects, as bits."};
    const FieldMeta friction{.doc = "How much it resists sliding: 0 is ice. Two bodies use the "
                                    "smaller friction.",
                             .min = 0};
    const FieldMeta bounce{
        .doc = "How much it bounces: 0 not at all, 1 fully. Two bodies add theirs, up to 1.",
        .min = 0,
        .max = 1};
    const FieldMeta material{.doc = "A .physics_material.json file whose friction, bounce, "
                                    "density and surface the body takes instead of its own."};
    const FieldMeta one_way{.doc = "Collide only with what comes from the shape's -y side, as "
                                   "platforms one can jump through from below."};
    const FieldMeta one_way_margin{
        .doc = "How deep something may be in a one-way shape and still land on it, in pixels.",
        .min = 0};
    const FieldMeta node_a{.doc = "ID of the first body; null attaches body_b to the world."};
    const FieldMeta node_b{.doc = "ID of the second body."};
    const FieldMeta disable_collision{.doc = "The two bodies don't collide with each other."};

    registry.add<Collider2D>()
        .set_doc("A shape of the entity's physics body or area, moved by position and rotation "
                 "and scaled by its Transform2D. On an entity with no body or area, a shape of "
                 "its parent's.")
        .describe("shape", {.doc = "Which shape; the fields after it size it.",
                            .choices = {"rectangle", "circle", "capsule", "segment", "polygon"}})
        .describe("size", {.doc = "Rectangle width and height, in pixels.", .min = 0})
        .describe("radius", {.doc = "Circle and capsule radius, in pixels.", .min = 0})
        .describe("height", {.doc = "Capsule height end to end along y, in pixels.", .min = 0})
        .describe("a", {.doc = "Segment start, in pixels."})
        .describe("b", {.doc = "Segment end, in pixels."})
        .describe("points", {.doc = "Polygon points in pixels; the shape is their convex hull. "
                                    "Use PolygonCollider2D for concave ones."})
        .describe("position", {.doc = "Moves the shape from the entity, in pixels."})
        .describe("rotation", {.doc = "Turns the shape, in radians clockwise."})
        .describe("disabled", {.doc = "Leave the shape out."})
        .describe("one_way_collision", one_way)
        .describe("one_way_collision_margin", one_way_margin);

    registry.add<PolygonCollider2D>()
        .set_doc("A polygon shape of the entity's physics body or area (its parent's, on an "
                 "entity with neither): any simple polygon, filled or only its edges.")
        .describe("polygon", {.doc = "Points as [x, y] in pixels, from the entity."})
        .describe("build_mode", {.doc = "\"solids\" fills it, split into convex parts; "
                                        "\"segments\" makes only its edges solid.",
                                 .choices = {"solids", "segments"}})
        .describe("disabled", {.doc = "Leave the shape out."})
        .describe("one_way_collision", one_way)
        .describe("one_way_collision_margin", one_way_margin);

    const FieldMeta constant_linear{.doc = "Carries what touches it as if it moved at this "
                                           "many pixels per second, as [x, y], as a conveyor "
                                           "belt."};
    const FieldMeta constant_angular{.doc = "Carries what touches it as if it turned at this "
                                            "many radians per second, clockwise."};

    registry.add<StaticBody2D>()
        .set_doc("A physics body that doesn't move on its own, such as a wall. Changing its "
                 "Transform2D moves it at once.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("constant_linear_velocity", constant_linear)
        .describe("constant_angular_velocity", constant_angular);

    registry.add<MovingBody2D>()
        .set_doc("A physics body that goes where its Transform2D says, such as a moving "
                 "platform, pushing bodies in its way.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("constant_linear_velocity",
                  {.doc = "Added to how it moves, in pixels per second, as [x, y]."})
        .describe("constant_angular_velocity",
                  {.doc = "Added to how it turns, in radians per second, clockwise."})
        .describe("sync_to_physics", {.doc = "Move during the physics step, pushing and carrying "
                                             "bodies; false jumps there."});

    registry.add<RigidBody2D>()
        .set_doc("A physics body moved by gravity, collisions, forces and joints. The physics "
                 "step writes its Transform2D, velocities and sleeping.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("mass", {.doc = "In kilograms.", .min = 0.001})
        .describe("inertia", {.doc = "Resistance to turning; 0 computes it from the shapes and "
                                     "the mass.",
                              .min = 0})
        .describe("center_of_mass_mode",
                  {.doc = "\"auto\" puts the center of mass where the shapes' is; \"custom\" "
                          "at center_of_mass.",
                   .choices = {"auto", "custom"}})
        .describe("center_of_mass", {.doc = "Where the center of mass is when "
                                            "center_of_mass_mode is \"custom\", in pixels in the "
                                            "body's space."})
        .describe("gravity_scale", {.doc = "Multiplies gravity; 0 floats."})
        .describe("linear_velocity", {.doc = "In pixels per second, as [x, y]."})
        .describe("angular_velocity", {.doc = "In radians per second, clockwise."})
        .describe("linear_damp_mode",
                  {.doc = "\"combine\" adds linear_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("linear_damp", {.doc = "Slows movement, per second.", .min = 0})
        .describe("angular_damp_mode",
                  {.doc = "\"combine\" adds angular_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("angular_damp", {.doc = "Slows turning, per second.", .min = 0})
        .describe("constant_force", {.doc = "A force applied every tick, as [x, y]."})
        .describe("constant_torque", {.doc = "A torque applied every tick."})
        .describe("lock_rotation", {.doc = "Never turn."})
        .describe("frozen", {.doc = "Stop simulating it; it acts as frozen_mode says."})
        .describe("frozen_mode", {.doc = "What a frozen body acts as: \"static\" or "
                                         "\"kinematic\" (moved by its Transform2D).",
                                  .choices = {"static", "kinematic"}})
        .describe("continuous_cd", {.doc = "Sweep it against other moving bodies so it can't "
                                           "pass through them when fast.",
                                    .choices = {"disabled", "cast_ray", "cast_shape"}})
        .describe("can_sleep", {.doc = "Stop simulating it while it rests."})
        .describe("sleeping", {.doc = "Resting and not simulated; set false to wake it."})
        .describe("report_contacts", {.doc = "Emit body_entered and body_exited events as "
                                             "bodies start and stop touching it."});

    registry.add<CharacterMover2D>()
        .set_doc("A physics body moved by setting its velocity: each tick it slides along what it "
                 "hits, and reports floors, walls and ceilings.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("movement", {.doc = "\"grounded\" has floors, walls and ceilings, for "
                                      "side views; \"floating\" has only walls, for top "
                                      "down.",
                               .choices = {"grounded", "floating"}})
        .describe("up", {.doc = "Which way is up, as a unit [x, y]."})
        .describe("velocity", {.doc = "In pixels per second, as [x, y]. Gameplay code sets it; "
                                      "each move slides it along what it hits."})
        .describe("max_slides", {.doc = "Slides per move at most.", .min = 1, .max = 16})
        .describe("slide_on_ceiling", {.doc = "Slide along ceilings; false stops and falls."})
        .describe("wall_min_slide_angle", {.doc = "Floating: a wall hit more head-on than this, "
                                                  "in radians, stops it instead of sliding.",
                                           .min = 0,
                                           .max = std::numbers::pi})
        .describe("floor_stop_on_slope", {.doc = "Don't slide down slopes while standing."})
        .describe("floor_constant_speed", {.doc = "Walk up and down slopes at the speed it walks "
                                                  "on flat floors."})
        .describe("floor_block_on_wall", {.doc = "Walls too steep to be floors stop it instead "
                                                 "of letting it climb them."})
        .describe("floor_max_angle",
                  {.doc = "Steepest floor, in radians from up.", .min = 0, .max = std::numbers::pi})
        .describe("floor_snap_length", {.doc = "How far down it keeps to a floor while walking "
                                               "off steps and slopes, in pixels.",
                                        .min = 0})
        .describe("platform_on_leave",
                  {.doc = "What it keeps of a moving floor's velocity on leaving it.",
                   .choices = {"add_velocity", "add_upward_velocity", "do_nothing"}})
        .describe("platform_floor_layers", {.doc = "Floors in these layers carry it as they "
                                                   "move, as bits."})
        .describe("platform_wall_layers", {.doc = "Walls in these layers carry it as they move, "
                                                  "as bits."})
        .describe("safe_margin", {.doc = "What is this close, in pixels, counts as touching; at "
                                         "least Box2D's 0.32.",
                                  .min = 0.001})
        .describe("on_floor", {.doc = "Touched a floor in the last move."})
        .describe("on_wall", {.doc = "Touched a wall in the last move."})
        .describe("on_ceiling", {.doc = "Touched a ceiling in the last move."})
        .describe("floor_normal", {.doc = "The floor's normal in the last move."})
        .describe("wall_normal", {.doc = "The wall's normal in the last move."})
        .describe("platform_velocity", {.doc = "The velocity of the floor it stands on."});

    const FieldMeta override_mode{
        .doc = "How it changes the bodies in it, by priority: \"combine\" adds its own to "
               "higher areas' and lets lower areas and the project add theirs, \"replace\" uses "
               "only its own, \"combine_replace\" adds and stops lower ones, "
               "\"replace_combine\" drops higher ones' and lets lower ones add.",
        .choices = {"disabled", "combine", "combine_replace", "replace", "replace_combine"}};

    registry.add<Zone2D>()
        .set_doc("A region that emits body_entered, body_exited, area_entered and area_exited "
                 "events, and can change the gravity and damping of rigid bodies in it. It goes "
                 "where its Transform2D says.")
        .describe("collision_layer", layer)
        .describe("collision_mask", {.doc = "The layers of bodies and areas it detects, as "
                                            "bits."})
        .describe("detects", {.doc = "Report bodies and areas entering it."})
        .describe("detectable", {.doc = "Other areas detect it."})
        .describe("priority", {.doc = "Areas of higher priority override first."})
        .describe("gravity_mode", override_mode)
        .describe("gravity_point", {.doc = "Pull toward gravity_point_center instead of along "
                                           "gravity_direction."})
        .describe("gravity_point_unit_distance",
                  {.doc = "Above 0, the pull is gravity this many pixels from the center and "
                          "falls off with distance squared; 0 pulls the same everywhere.",
                   .min = 0})
        .describe("gravity_point_center", {.doc = "Where a point pulls toward, in the area's "
                                                  "space."})
        .describe("gravity_direction", {.doc = "Which way gravity pulls, as a unit [x, y]."})
        .describe("gravity", {.doc = "How hard, in pixels per second squared."})
        .describe("linear_damp_mode", override_mode)
        .describe("linear_damp", {.doc = "Slows movement in it, per second.", .min = 0})
        .describe("angular_damp_mode", override_mode)
        .describe("angular_damp", {.doc = "Slows turning in it, per second.", .min = 0})
        .describe("bus_override",
                  {.doc = "SoundPlayer2D sounds in it play through audio_bus_name, when "
                          "its collision_layer is in their zone_mask."})
        .describe("audio_bus_name", {.doc = "The bus sounds in it play through, from the "
                                            "project's bus layout."});

    registry.add<PinJoint2D>()
        .set_doc("Pins two bodies together at the entity's Transform2D, letting them turn.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("disable_collision", disable_collision)
        .describe("angular_limit_enabled", {.doc = "Limit how far body_b turns from body_a."})
        .describe("angular_limit_lower", {.doc = "In radians, from -3.1 to 0.", .min = -3.1})
        .describe("angular_limit_upper", {.doc = "In radians, from 0 to 3.1.", .max = 3.1})
        .describe("motor_enabled", {.doc = "Turn body_b at motor_target_velocity."})
        .describe("motor_target_velocity", {.doc = "In radians per second."});

    registry.add<SpringJoint2D>()
        .set_doc("A spring from body_a at the entity's Transform2D to body_b, length pixels "
                 "along the entity's y axis.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("disable_collision", disable_collision)
        .describe("length", {.doc = "Where body_b is attached, in pixels along y.", .min = 0})
        .describe("rest_length", {.doc = "The length it pulls toward; 0 is length.", .min = 0})
        .describe("stiffness", {.doc = "How hard it pulls.", .min = 0})
        .describe("damping", {.doc = "How fast it settles.", .min = 0});

    registry.add<TrackJoint2D>()
        .set_doc("Keeps body_b on a groove of body_a's, from the entity's Transform2D length "
                 "pixels along its y axis; body_b slides along it and turns freely.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("disable_collision", disable_collision)
        .describe("length", {.doc = "The groove's length, in pixels.", .min = 0})
        .describe("initial_offset",
                  {.doc = "Where body_b starts along the groove, in pixels.", .min = 0});
}

// The 3D physics components.
void register_physics_3d_components(ComponentRegistry& registry) {
    const FieldMeta layer{.doc = "The physics layers it is in, as bits: layer 1 is 1, layer 2 is "
                                 "2, layer 3 is 4."};
    const FieldMeta mask{.doc = "The layers it collides with or detects, as bits."};
    const FieldMeta friction{.doc = "How much it resists sliding: 0 is ice. Two bodies use the "
                                    "smaller friction.",
                             .min = 0};
    const FieldMeta bounce{
        .doc = "How much it bounces: 0 not at all, 1 fully. Two bodies add theirs, up to 1.",
        .min = 0,
        .max = 1};
    const FieldMeta material{.doc = "A .physics_material.json file whose friction, bounce, "
                                    "density and surface the body takes instead of its own."};
    const FieldMeta constant_linear{.doc = "Carries what touches it as if it moved at this many "
                                           "meters per second, as [x, y, z], as a conveyor "
                                           "belt."};
    const FieldMeta constant_angular{.doc = "Carries what touches it as if it turned at this many "
                                            "radians per second about each axis, as [x, y, z]."};
    const FieldMeta axis_lock{.doc = "Never move or turn along this axis."};

    registry.add<Collider3D>()
        .set_doc("A shape of the entity's 3D physics body or area, moved by position and "
                 "rotation and scaled by its Transform3D. On an entity with no body or area, a "
                 "shape of its parent's.")
        .describe("shape", {.doc = "Which shape; the fields after it size it.",
                            .choices = {"box", "sphere", "capsule", "cylinder", "convex_polygon",
                                        "concave_polygon", "world_boundary"}})
        .describe("size", {.doc = "Box width, height and depth, in meters.", .min = 0})
        .describe("radius", {.doc = "Sphere, capsule and cylinder radius, in meters.", .min = 0})
        .describe("height", {.doc = "Capsule height end to end, and cylinder height, along y, in "
                                    "meters.",
                             .min = 0})
        .describe("points", {.doc = "convex_polygon points as [x, y, z]; the shape is their "
                                    "convex hull."})
        .describe("faces", {.doc = "concave_polygon triangles, three [x, y, z] points each, "
                                   "counterclockwise seen from the solid side. Static bodies "
                                   "and areas only."})
        .describe("backface_collision", {.doc = "concave_polygon faces are solid from behind "
                                                "too."})
        .describe("plane", {.doc = "world_boundary plane [x, y, z, d]: its normal and how far "
                                   "along it from the entity. Everything below is solid. Static "
                                   "bodies only."})
        .describe("margin", {.doc = "How much of a box, cylinder or convex polygon is rounded, "
                                    "in meters, at most 8% of its smallest size.",
                             .min = 0})
        .describe("position", {.doc = "Moves the shape from the entity, in meters."})
        .describe("rotation", {.doc = "Turns the shape, in radians about x, y and z, as "
                                      "Transform3D's."})
        .describe("disabled", {.doc = "Leave the shape out."});

    registry.add<StaticBody3D>()
        .set_doc("A 3D physics body that doesn't move on its own, such as a wall. Changing its "
                 "Transform3D moves it at once.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("constant_linear_velocity", constant_linear)
        .describe("constant_angular_velocity", constant_angular);

    registry.add<MovingBody3D>()
        .set_doc("A 3D physics body that goes where its Transform3D says, such as a moving "
                 "platform, pushing rigid bodies in its way.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("constant_linear_velocity", constant_linear)
        .describe("constant_angular_velocity", constant_angular)
        .describe("sync_to_physics", {.doc = "Move during the physics step, pushing and carrying "
                                             "bodies; false jumps there."});

    registry.add<RigidBody3D>()
        .set_doc("A 3D physics body moved by gravity, collisions and forces. The physics step "
                 "writes its Transform3D, velocities and sleeping.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("mass", {.doc = "In kilograms.", .min = 0.001})
        .describe("inertia", {.doc = "Resistance to turning about x, y and z; an axis left 0 is "
                                     "computed from the shapes and the mass.",
                              .min = 0})
        .describe("center_of_mass_mode",
                  {.doc = "\"auto\" puts the center of mass where the shapes' is; \"custom\" "
                          "at center_of_mass.",
                   .choices = {"auto", "custom"}})
        .describe("center_of_mass", {.doc = "Where the center of mass is when "
                                            "center_of_mass_mode is \"custom\", in meters in the "
                                            "body's space."})
        .describe("gravity_scale", {.doc = "Multiplies gravity; 0 floats."})
        .describe("linear_velocity", {.doc = "In meters per second, as [x, y, z]."})
        .describe("angular_velocity", {.doc = "In radians per second about each axis."})
        .describe("linear_damp_mode",
                  {.doc = "\"combine\" adds linear_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("linear_damp", {.doc = "Slows movement, per second.", .min = 0})
        .describe("angular_damp_mode",
                  {.doc = "\"combine\" adds angular_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("angular_damp", {.doc = "Slows turning, per second.", .min = 0})
        .describe("constant_force", {.doc = "A force applied every tick, as [x, y, z]."})
        .describe("constant_torque", {.doc = "A torque applied every tick, as [x, y, z]."})
        .describe("lock_rotation", {.doc = "Never turn."})
        .describe("axis_lock_linear_x", axis_lock)
        .describe("axis_lock_linear_y", axis_lock)
        .describe("axis_lock_linear_z", axis_lock)
        .describe("axis_lock_angular_x", axis_lock)
        .describe("axis_lock_angular_y", axis_lock)
        .describe("axis_lock_angular_z", axis_lock)
        .describe("frozen", {.doc = "Stop simulating it; it acts as frozen_mode says."})
        .describe("frozen_mode", {.doc = "What a frozen body acts as: \"static\" or "
                                         "\"kinematic\" (moved by its Transform3D).",
                                  .choices = {"static", "kinematic"}})
        .describe("continuous_cd", {.doc = "Sweep it as it moves so it can't pass through "
                                           "thin things when fast."})
        .describe("can_sleep", {.doc = "Stop simulating it while it rests."})
        .describe("sleeping", {.doc = "Resting and not simulated; set false to wake it."})
        .describe("report_contacts", {.doc = "Emit body_entered and body_exited events as "
                                             "bodies start and stop touching it."});

    registry.add<CharacterMover3D>()
        .set_doc("A 3D physics body moved by setting its velocity: each tick it slides along what "
                 "it hits, and reports floors, walls and ceilings.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("movement", {.doc = "\"grounded\" has floors, walls and ceilings; "
                                      "\"floating\" has only walls, as in space.",
                               .choices = {"grounded", "floating"}})
        .describe("up", {.doc = "Which way is up, as a unit [x, y, z]."})
        .describe("velocity", {.doc = "In meters per second, as [x, y, z]. Gameplay code sets "
                                      "it; each move slides it along what it hits."})
        .describe("max_slides", {.doc = "Slides per move at most.", .min = 1, .max = 16})
        .describe("slide_on_ceiling", {.doc = "Slide along ceilings; false stops and falls."})
        .describe("wall_min_slide_angle", {.doc = "A wall hit more head-on than this, in "
                                                  "radians, stops it instead of sliding.",
                                           .min = 0,
                                           .max = std::numbers::pi})
        .describe("floor_stop_on_slope", {.doc = "Don't slide down slopes while standing."})
        .describe("floor_constant_speed", {.doc = "Walk up and down slopes at the speed it walks "
                                                  "on flat floors."})
        .describe("floor_block_on_wall", {.doc = "Walls too steep to be floors stop it instead "
                                                 "of letting it climb them."})
        .describe("floor_max_angle",
                  {.doc = "Steepest floor, in radians from up.", .min = 0, .max = std::numbers::pi})
        .describe("floor_snap_length", {.doc = "How far down it keeps to a floor while walking "
                                               "off steps and slopes, in meters.",
                                        .min = 0})
        .describe("platform_on_leave",
                  {.doc = "What it keeps of a moving floor's velocity on leaving it.",
                   .choices = {"add_velocity", "add_upward_velocity", "do_nothing"}})
        .describe("platform_floor_layers", {.doc = "Floors in these layers carry it as they "
                                                   "move, as bits."})
        .describe("platform_wall_layers", {.doc = "Walls in these layers carry it as they move, "
                                                  "as bits."})
        .describe("safe_margin",
                  {.doc = "What is this close, in meters, counts as touching.", .min = 0.0001})
        .describe("on_floor", {.doc = "Touched a floor in the last move."})
        .describe("on_wall", {.doc = "Touched a wall in the last move."})
        .describe("on_ceiling", {.doc = "Touched a ceiling in the last move."})
        .describe("floor_normal", {.doc = "The floor's normal in the last move."})
        .describe("wall_normal", {.doc = "The wall's normal in the last move."})
        .describe("platform_velocity", {.doc = "The velocity of the floor it stands on."});

    const FieldMeta override_mode{
        .doc = "How it changes the rigid bodies in it, by priority: \"combine\" adds its own to "
               "higher areas' and lets lower areas and the project add theirs, \"replace\" uses "
               "only its own, \"combine_replace\" adds and stops lower ones, "
               "\"replace_combine\" drops higher ones' and lets lower ones add.",
        .choices = {"disabled", "combine", "combine_replace", "replace", "replace_combine"}};

    registry.add<Zone3D>()
        .set_doc("A 3D region that emits body_entered, body_exited, area_entered and area_exited "
                 "events, and can change the gravity and damping of rigid bodies in it. It goes "
                 "where its Transform3D says. It detects static bodies only when the project's "
                 "physics_3d.zones_detect_static_bodies is on.")
        .describe("collision_layer", layer)
        .describe("collision_mask", {.doc = "The layers of bodies and areas it detects, as "
                                            "bits."})
        .describe("detects", {.doc = "Report bodies and areas entering it."})
        .describe("detectable", {.doc = "Other areas detect it."})
        .describe("priority", {.doc = "Areas of higher priority override first."})
        .describe("gravity_mode", override_mode)
        .describe("gravity_point", {.doc = "Pull toward gravity_point_center instead of along "
                                           "gravity_direction."})
        .describe("gravity_point_unit_distance",
                  {.doc = "Above 0, the pull is gravity this many meters from the center and "
                          "falls off with distance squared; 0 pulls the same everywhere.",
                   .min = 0})
        .describe("gravity_point_center", {.doc = "Where a point pulls toward, in the area's "
                                                  "space."})
        .describe("gravity_direction", {.doc = "Which way gravity pulls, as a unit [x, y, z]."})
        .describe("gravity", {.doc = "How hard, in meters per second squared."})
        .describe("linear_damp_mode", override_mode)
        .describe("linear_damp", {.doc = "Slows movement in it, per second.", .min = 0})
        .describe("angular_damp_mode", override_mode)
        .describe("angular_damp", {.doc = "Slows turning in it, per second.", .min = 0})
        .describe("wind_force_magnitude", {.doc = "How hard its wind pushes the faces of "
                                                  "SoftBody3Ds in it; other bodies don't feel it."})
        .describe("wind_attenuation_factor",
                  {.doc = "How fast its wind weakens with distance from wind_source_path's "
                          "origin along its direction.",
                   .min = 0})
        .describe("wind_source_path",
                  {.doc = "The entity whose global -Z its wind blows along, from its origin; "
                          "null blows no wind."})
        .describe("bus_override",
                  {.doc = "SoundPlayer3D sounds in it play through audio_bus_name, when "
                          "its collision_layer is in their zone_mask."})
        .describe("audio_bus_name", {.doc = "The bus sounds in it play through, from the "
                                            "project's bus layout."})
        .describe("reverb_bus_enabled", {.doc = "Sounds in it send to reverb_bus_name. With no "
                                                "bus_override they play only there."})
        .describe("reverb_bus_name", {.doc = "The bus sounds in it send to, such as one with a "
                                             "reverb effect."})
        .describe("reverb_bus_amount",
                  {.doc = "How much of a sound goes to the reverb bus.", .min = 0, .max = 1})
        .describe("reverb_bus_uniformity",
                  {.doc = "How much the reverb comes from the area all around the listener "
                          "rather than from the sound.",
                   .min = 0,
                   .max = 1});

    const FieldMeta node_a{.doc = "ID of the first body; null attaches body_b to the world."};
    const FieldMeta node_b{.doc = "ID of the second body; null attaches body_a to the world."};
    const FieldMeta exclude{.doc = "The two bodies don't collide with each other."};

    registry.add<PinJoint3D>()
        .set_doc("Pins two 3D bodies together at the entity's Transform3D, letting them turn "
                 "every way.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("exclude_nodes_from_collision", exclude);

    registry.add<HingeJoint3D>()
        .set_doc("Lets two 3D bodies turn about the entity's z axis only, as a door's hinge.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("exclude_nodes_from_collision", exclude)
        .describe("angular_limit_enabled", {.doc = "Limit how far body_b turns."})
        .describe("angular_limit_upper",
                  {.doc = "In radians.", .min = -std::numbers::pi, .max = std::numbers::pi})
        .describe("angular_limit_lower",
                  {.doc = "In radians.", .min = -std::numbers::pi, .max = std::numbers::pi})
        .describe("motor_enabled", {.doc = "Turn body_b at motor_target_velocity."})
        .describe("motor_target_velocity", {.doc = "In radians per second."})
        .describe("motor_max_impulse", {.doc = "How hard the motor pushes each tick.", .min = 0});

    registry.add<SlideJoint3D>()
        .set_doc("Lets two 3D bodies slide along the entity's x axis only, between the limits.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("exclude_nodes_from_collision", exclude)
        .describe("linear_limit_upper", {.doc = "How far it slides one way, in meters."})
        .describe("linear_limit_lower", {.doc = "How far it slides the other way, in meters; "
                                                "above upper it slides freely."});

    registry.add<ConeJoint3D>()
        .set_doc("Lets two 3D bodies swing in a cone about the entity's x axis and twist about "
                 "it, as a shoulder or a rope's links.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("exclude_nodes_from_collision", exclude)
        .describe("swing_span", {.doc = "How far it swings from the x axis, in radians.",
                                 .min = 0,
                                 .max = std::numbers::pi})
        .describe("twist_span", {.doc = "How far it twists about the x axis each way, in "
                                        "radians.",
                                 .min = 0,
                                 .max = std::numbers::pi});

    const FieldMeta linear_axis{
        .doc = "Movement along this axis of the entity: {\"limit_enabled\" (true; false moves "
               "freely), \"limit_upper\", \"limit_lower\" (meters, 0), \"motor_enabled\", "
               "\"motor_target_velocity\" (meters per second), \"motor_force_limit\" (newtons, "
               "0), \"spring_enabled\", \"spring_stiffness\", \"spring_damping\" (0.01), "
               "\"spring_equilibrium_point\" (meters)}."};
    const FieldMeta angular_axis{
        .doc = "Turning about this axis of the entity: {\"limit_enabled\" (true; false turns "
               "freely), \"limit_upper\", \"limit_lower\" (radians, 0), \"motor_enabled\", "
               "\"motor_target_velocity\" (radians per second), \"motor_force_limit\" "
               "(newton-meters, 300), \"spring_enabled\", \"spring_stiffness\", "
               "\"spring_damping\" (0), \"spring_equilibrium_point\" (radians)}."};
    ComponentType& six_dof = registry.add<SixAxisJoint3D>();
    six_dof
        .set_doc("Limits, drives or springs each way two 3D bodies move apart, along and about "
                 "the entity's axes. By default every axis is locked.")
        .describe("body_a", node_a)
        .describe("body_b", node_b)
        .describe("exclude_nodes_from_collision", exclude)
        .describe("linear_x", linear_axis)
        .describe("linear_y", linear_axis)
        .describe("linear_z", linear_axis)
        .describe("angular_x", angular_axis)
        .describe("angular_y", angular_axis)
        .describe("angular_z", angular_axis);
    for (const std::string_view axis : {"linear_x", "linear_y", "linear_z"}) {
        describe_members(
            six_dof, axis,
            {{"limit_enabled", {.doc = "Holds it between the limits; false moves freely."}},
             {"limit_upper", {.doc = "In meters."}},
             {"limit_lower", {.doc = "In meters."}},
             {"motor_enabled", {.doc = "Drives it at motor_target_velocity."}},
             {"motor_target_velocity", {.doc = "In meters per second."}},
             {"motor_force_limit", {.doc = "The most the motor pushes, in newtons."}},
             {"spring_enabled", {.doc = "Pulls it toward spring_equilibrium_point."}},
             {"spring_stiffness", {.doc = "How hard the spring pulls."}},
             {"spring_damping", {.doc = "How much the spring slows it."}},
             {"spring_equilibrium_point", {.doc = "Where the spring rests, in meters."}}});
    }
    for (const std::string_view axis : {"angular_x", "angular_y", "angular_z"}) {
        describe_members(
            six_dof, axis,
            {{"limit_enabled", {.doc = "Holds it between the limits; false turns freely."}},
             {"limit_upper", {.doc = "In radians."}},
             {"limit_lower", {.doc = "In radians."}},
             {"motor_enabled", {.doc = "Drives it at motor_target_velocity."}},
             {"motor_target_velocity", {.doc = "In radians per second."}},
             {"motor_force_limit", {.doc = "The most the motor turns it, in newton-meters."}},
             {"spring_enabled", {.doc = "Pulls it toward spring_equilibrium_point."}},
             {"spring_stiffness", {.doc = "How hard the spring pulls."}},
             {"spring_damping", {.doc = "How much the spring slows it."}},
             {"spring_equilibrium_point", {.doc = "Where the spring rests, in radians."}}});
    }

    registry.add<WheeledBody3D>()
        .set_doc("A car: the RigidBody3D on the same entity rolls on the Wheel3D entities "
                 "right under it, forward along its z axis. Changes go to the wheels.")
        .describe("engine_force", {.doc = "Pushes forward through the wheels used as traction, "
                                          "in newtons; negative reverses."})
        .describe("brake", {.doc = "Slows every wheel."})
        .describe("steering", {.doc = "Turns the wheels used as steering, in radians; positive "
                                      "turns left."});

    registry.add<Wheel3D>()
        .set_doc("A wheel of the WheeledBody3D right above it: its suspension is a ray down its "
                 "y axis and its axle its x axis. The physics step rolls, steers and lifts it "
                 "from where it is mounted and writes what it found.")
        .describe("engine_force", {.doc = "Pushes forward, in newtons; set by the vehicle when "
                                          "used as traction."})
        .describe("brake", {.doc = "Slows the wheel; set by the vehicle."})
        .describe("steering", {.doc = "In radians; set by the vehicle when used as steering."})
        .describe("use_as_traction", {.doc = "Takes the vehicle's engine_force."})
        .describe("use_as_steering", {.doc = "Takes the vehicle's steering."})
        .describe("wheel_roll_influence", {.doc = "How much side forces roll the car: 0 none, "
                                                  "1 as a real car.",
                                           .min = 0})
        .describe("wheel_radius", {.doc = "In meters.", .min = 0})
        .describe("wheel_rest_length", {.doc = "How far the suspension reaches at rest, in "
                                               "meters.",
                                        .min = 0})
        .describe("wheel_friction_slip", {.doc = "How much it grips before skidding; about 1 "
                                                 "is realistic, higher grips more.",
                                          .min = 0})
        .describe("suspension_travel", {.doc = "How far the suspension compresses and extends "
                                               "from rest, in meters.",
                                        .min = 0})
        .describe("suspension_stiffness", {.doc = "How hard the spring pushes back: about 50 "
                                                  "for a race car, 200 for a rally car.",
                                           .min = 0})
        .describe("suspension_max_force",
                  {.doc = "The most the spring pushes, in newtons.", .min = 0})
        .describe("damping_compression",
                  {.doc = "How much the spring resists compressing.", .min = 0})
        .describe("damping_relaxation", {.doc = "How much the spring resists extending.", .min = 0})
        .describe("in_contact", {.doc = "Touched the ground in the last step."})
        .describe("contact_point", {.doc = "Where it touched, in the world."})
        .describe("contact_normal", {.doc = "The ground's normal where it touched."})
        .describe("contact_body", {.doc = "The body it stood on."})
        .describe("suspension_length", {.doc = "How far the suspension reached, in meters."})
        .describe("rotation", {.doc = "How far it has rolled, in radians."})
        .describe("rpm", {.doc = "How fast it rolls, in turns per minute."})
        .describe("skid_info", {.doc = "1 while it grips, toward 0 as it skids."});

    registry.add<BoneSimulation3D>()
        .set_doc("The ragdoll of the model the entity (or its Transform3D parent) draws: its "
                 "SimulatedBone3D children are bodies for the model's bones. While simulating, "
                 "physics moves the bones it names and they pose the model; the rest follow the "
                 "pose as kinematic bodies while it is active.")
        .describe("active", {.doc = "Whether it poses the model and its bodies follow the pose; "
                                    "inactive, the bodies that don't simulate collide with "
                                    "nothing."})
        .describe("influence", {.doc = "How far simulated bones replace the pose: 0 not at all, "
                                       "1 fully.",
                                .min = 0,
                                .max = 1})
        .describe("simulating", {.doc = "Physics moves simulated_bones; set false to give the "
                                        "model back to its animations."})
        .describe("simulated_bones", {.doc = "Bone names that simulate, with the bones under "
                                             "them; empty for every bone."})
        .describe("collision_exceptions",
                  {.doc = "Bodies its bones never collide with, such as the character's own."});

    ComponentType& bone = registry.add<SimulatedBone3D>();
    bone.set_doc(
            "A body for one bone of a model: a Transform3D child of a BoneSimulation3D's entity, "
            "shaped by Collider3D, at the bone times body_offset. Its joint holds it, at its "
            "bone's origin, to the body of the nearest bone above its own that has one. The "
            "physics step writes its Transform3D (top_level while it simulates) and velocities.")
        .describe("bone_name", {.doc = "The model's bone it moves."})
        .describe("body_offset_position", {.doc = "Where the body is in the bone's space, as "
                                                  "[x, y, z] meters."})
        .describe("body_offset_rotation",
                  {.doc = "How the body is turned in the bone's space, as Transform3D's "
                          "rotation."})
        .describe("joint_type",
                  {.doc = "How it joins the body above: \"pin\" turns every way, \"cone\" "
                          "swings in a cone about the joint's x axis and twists about it, "
                          "\"hinge\" turns about its z axis, \"slider\" slides along its x "
                          "axis, and \"6dof\" limits or springs each axis; \"none\" leaves it "
                          "free.",
                   .choices = {"none", "pin", "cone", "hinge", "slider", "6dof"}})
        .describe("joint_rotation", {.doc = "How the joint's axes are turned in the body's "
                                            "space, as Transform3D's rotation."})
        .describe("swing_span", {.doc = "cone: how far it swings, in radians."})
        .describe("twist_span", {.doc = "cone: how far it twists each way, in radians."})
        .describe("angular_limit_enabled", {.doc = "hinge: holds it between the limits."})
        .describe("angular_limit_upper", {.doc = "hinge: in radians."})
        .describe("angular_limit_lower", {.doc = "hinge: in radians."})
        .describe("linear_limit_upper", {.doc = "slider: in meters."})
        .describe("linear_limit_lower", {.doc = "slider: in meters."})
        .describe("x", {.doc = "6dof: along and about the joint's x axis. Each limit, when "
                               "enabled, holds the axis between lower and upper (meters or "
                               "radians; equal limits lock it); each spring pulls it toward "
                               "its equilibrium point."})
        .describe("y", {.doc = "6dof: along and about the joint's y axis."})
        .describe("z", {.doc = "6dof: along and about the joint's z axis."})
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("mass", {.doc = "In kilograms.", .min = 0.001})
        .describe("friction", friction)
        .describe("bounce", bounce)
        .describe("physics_material", material)
        .describe("gravity_scale", {.doc = "Multiplies gravity while it simulates; 0 floats."})
        .describe("linear_damp_mode",
                  {.doc = "\"combine\" adds linear_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("linear_damp", {.doc = "Slows movement, per second.", .min = 0})
        .describe("angular_damp_mode",
                  {.doc = "\"combine\" adds angular_damp to the project's; \"replace\" uses "
                          "only it.",
                   .choices = {"combine", "replace"}})
        .describe("angular_damp", {.doc = "Slows turning, per second.", .min = 0})
        .describe("linear_velocity", {.doc = "In meters per second, as [x, y, z], while it "
                                             "simulates."})
        .describe("angular_velocity", {.doc = "In radians per second about each axis, while it "
                                              "simulates."})
        .describe("can_sleep", {.doc = "Stop simulating it while it rests."})
        .describe("drive", {.doc = "Its muscle, as Unreal's physical animation drives: while it "
                                   "simulates, a spring that turns it toward where the animated "
                                   "pose puts it, as acceleration."});
    describe_members(
        bone, "drive",
        {{"space",
          {.doc = "\"local\" turns it toward the pose in its parent bone's body, "
                  "pushing the parent back, \"world\" toward the pose in the world, "
                  "\"off\" leaves it be.",
           .choices = {"off", "local", "world"}}},
         {"orientation_strength",
          {.doc = "How hard it turns toward the pose, per second squared.", .min = 0}},
         {"angular_velocity_strength",
          {.doc = "How much it slows turning away from the pose's, per second.", .min = 0}},
         {"position_strength",
          {.doc = "How hard it is pinned to the pose's place in the world, so it holds its own "
                  "weight, per second squared.",
           .min = 0}},
         {"velocity_strength", {.doc = "How much the pin slows its moving, per second.", .min = 0}},
         {"max_angular_acceleration",
          {.doc = "Radians a second squared it turns by at most; 0 for no limit.", .min = 0}},
         {"max_linear_acceleration",
          {.doc = "Meters a second squared it moves by at most; 0 for no limit.", .min = 0}}});
    registry.add<Ragdoll3D>()
        .set_doc("A character's or creature's own ragdoll from a .ragdoll.json profile, after "
                 "Unreal's physics assets and physical animation, on the entity that draws the "
                 "model. The ragdoll system keeps a BoneSimulation3D on it and a "
                 "SimulatedBone3D child (\"<id>_<bone>\") for each bone the profile names. Hits "
                 "weaken muscles and can knock it down; once it lies still it gets up.")
        .describe("profile", {.doc = "Project path of a .ragdoll.json file."})
        .describe("overrides", {.doc = "A JSON merge patch over the profile for this one, as "
                                       "ragdoll.tune writes: {\"bones\": {\"Neck\": "
                                       "{\"stiffness\": 300}}}."})
        .describe("state", {.doc = "\"animated\": the bodies follow the animation; \"active\": "
                                   "they simulate and their muscles drive them toward it; "
                                   "\"limp\": they simulate with no muscles; \"getting_up\": "
                                   "the animation takes over again.",
                            .choices = {"animated", "active", "limp", "getting_up"}})
        .describe("rest_state", {.doc = "The state getting up and hit reactions end in.",
                                 .choices = {"animated", "active"}})
        .describe("strength", {.doc = "A multiplier on every muscle.", .min = 0})
        .describe("weakness", {.doc = "How much strength hits took from each bone, 0 to 1, "
                                      "by bone name; it recovers."})
        .describe("reaction", {.doc = "Seconds a hit reaction has left before the ragdoll "
                                      "returns to rest_state.",
                               .min = 0})
        .describe("still", {.doc = "Seconds the bodies have lain still.", .min = 0})
        .describe("rising", {.doc = "Seconds into getting up.", .min = 0});
    registry.add<Ragdoll2D>()
        .set_doc("A 2D character's or creature's own ragdoll from a .ragdoll.json profile in "
                 "pixels, on the root of a cut-out character's Transform2D tree. Each profile "
                 "bone is an entity under it (by ID, without the ragdoll's own \"<id>/\"), which "
                 "the ragdoll system makes a RigidBody2D with a Collider2D joined to the "
                 "bone above by a PinJoint2D (\"<bone>_joint\"). Hits weaken muscles and can "
                 "knock it down; once it lies still it gets up.")
        .describe("profile", {.doc = "Project path of a .ragdoll.json file."})
        .describe("overrides", {.doc = "A JSON merge patch over the profile for this one, as "
                                       "ragdoll.tune writes: {\"bones\": {\"Neck\": "
                                       "{\"stiffness\": 300}}}."})
        .describe("state", {.doc = "\"animated\": the bodies follow the animation; \"active\": "
                                   "they simulate and their muscles drive them toward it; "
                                   "\"limp\": they simulate with no muscles; \"getting_up\": "
                                   "the animation takes over again.",
                            .choices = {"animated", "active", "limp", "getting_up"}})
        .describe("rest_state", {.doc = "The state getting up and hit reactions end in.",
                                 .choices = {"animated", "active"}})
        .describe("strength", {.doc = "A multiplier on every muscle.", .min = 0})
        .describe("weakness", {.doc = "How much strength hits took from each bone, 0 to 1, "
                                      "by bone name; it recovers."})
        .describe("reaction", {.doc = "Seconds a hit reaction has left before the ragdoll "
                                      "returns to rest_state.",
                               .min = 0})
        .describe("still", {.doc = "Seconds the bodies have lain still.", .min = 0})
        .describe("rising", {.doc = "Seconds into getting up.", .min = 0});
    for (const std::string_view axis : {"x", "y", "z"}) {
        describe_members(
            bone, axis,
            {{"linear_limit_enabled", {.doc = "Holds it along the axis between the limits."}},
             {"linear_limit_upper", {.doc = "In meters."}},
             {"linear_limit_lower", {.doc = "In meters."}},
             {"linear_spring_enabled", {.doc = "Pulls it toward linear_equilibrium_point."}},
             {"linear_spring_stiffness", {.doc = "How hard the spring pulls."}},
             {"linear_spring_damping", {.doc = "How much the spring slows it."}},
             {"linear_equilibrium_point", {.doc = "Where the spring rests, in meters."}},
             {"angular_limit_enabled", {.doc = "Holds it about the axis between the limits."}},
             {"angular_limit_upper", {.doc = "In radians."}},
             {"angular_limit_lower", {.doc = "In radians."}},
             {"angular_spring_enabled", {.doc = "Pulls it toward angular_equilibrium_point."}},
             {"angular_spring_stiffness", {.doc = "How hard the spring pulls."}},
             {"angular_spring_damping", {.doc = "How much the spring slows it."}},
             {"angular_equilibrium_point", {.doc = "Where the spring rests, in radians."}}});
    }

    registry.add<SoftBody3D>()
        .describe("tear_stretch", {.doc = "How many times its length an edge stretches before "
                                          "the faces along it tear away; 0 never. damage.apply's "
                                          "cut, pierce and explosive damage tear it within "
                                          "radius.",
                                   .min = 0})
        .describe("torn", {.doc = "The mesh's triangles torn away, by number in its index "
                                  "order; they neither draw nor hold its points together."})
        .set_doc("Makes the primitive mesh its entity draws a soft body, as cloth or a ball: "
                 "its vertices are points gravity and collisions move, held together by springs "
                 "along its edges. The physics step keeps them in world space; the Transform3D "
                 "places them when the body is made and moves them all when it changes.")
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("parent_collision_ignore", {.doc = "A body it never collides with."})
        .describe("simulation_precision",
                  {.doc = "Iterations per step: more keeps it stiffer and steadier.",
                   .min = 1,
                   .max = 100})
        .describe("total_mass", {.doc = "In kilograms, shared by its points.", .min = 0.01})
        .describe("linear_stiffness",
                  {.doc = "How hard its edges keep their length: 0 stretches, 1 hardly.",
                   .min = 0,
                   .max = 1})
        .describe("shrinking_factor", {.doc = "Shortens each edge's rest length by this share, "
                                              "so it tightens; negative values loosen it."})
        .describe("pressure_coefficient",
                  {.doc = "Pushes a closed mesh out, as air in a ball.", .min = 0})
        .describe("damping_coefficient", {.doc = "Slows its points, per second.", .min = 0})
        .describe("drag_coefficient",
                  {.doc = "How hard WindSource3Ds' wind pushes its faces: 0 not at all, 1 as "
                          "air drags a flat sheet square to it.",
                   .min = 0,
                   .max = 1})
        .describe("ray_pickable",
                  {.doc = "Kept for imported scenes; queries don't see soft bodies yet."})
        .describe("pinned_points", {.doc = "Points held in place."})
        .describe("pinned_points[].point", {.doc = "The index of the mesh vertex held.", .min = 0})
        .describe("pinned_points[].attachment",
                  {.doc = "An entity whose Transform3D the point follows; null keeps it where "
                          "it is."})
        .describe("pinned_points[].offset",
                  {.doc = "Where the point is in the attachment's space, as [x, y, z]."});

    registry.add<Cloth3D>()
        .set_doc("Simulates the surfaces of its entity's model drawn with the section material "
                 "as cloth on the model's skin, as Unreal's Chaos Cloth: each point may move up "
                 "to its share of max_distance from where the skin puts it, the share given by "
                 "max_distance_map, and is kept out of a backstop sphere behind the skin.")
        .describe("section", {.doc = "The name of the model's material whose surfaces are the "
                                     "cloth; \"\" makes every surface cloth."})
        .describe("max_distance",
                  {.doc = "How far a point may move from where the skin puts it, in meters, at "
                          "a share of 1; points with no share are skinned exactly.",
                   .min = 0})
        .describe("max_distance_map",
                  {.doc = "Each point's share of max_distance: \"uniform\" all of it, "
                          "\"gradient\" 0 to 1 along gradient across the section, "
                          "\"vertex_color\" a channel of its vertex's color.",
                   .choices = {"uniform", "gradient", "vertex_color"}})
        .describe("gradient", {.doc = "The way, in the model's space at rest, along which the "
                                      "share grows from 0 to 1, as [x, y, z]: down by default, "
                                      "so a cape hangs from its top."})
        .describe("vertex_color_channel",
                  {.doc = "The color channel vertex_color reads.", .choices = {"r", "g", "b", "a"}})
        .describe("backstop_distance",
                  {.doc = "How far behind the skinned point, against its normal, the backstop "
                          "sphere starts, in meters; negative values start it in front."})
        .describe("backstop_radius",
                  {.doc = "The backstop sphere's radius in meters, which points are pushed out "
                          "of, so cloth stays outside the body it covers; 0 for none.",
                   .min = 0})
        .describe("stiffness",
                  {.doc = "How hard its edges keep their length: 0 stretches, 1 hardly.",
                   .min = 0,
                   .max = 1})
        .describe("bend_stiffness", {.doc = "How hard it keeps the folds it was made with: 0 "
                                            "drapes freely, 1 hardly bends.",
                                     .min = 0,
                                     .max = 1})
        .describe("long_range_attachment",
                  {.doc = "Tethers each free point to the skinned points nearest across the "
                          "cloth, so it can't stretch past its length at rest."})
        .describe("total_mass", {.doc = "In kilograms, shared by the free points.", .min = 0.01})
        .describe("gravity_scale", {.doc = "How much gravity pulls it."})
        .describe("damping_coefficient", {.doc = "Slows its points, per second.", .min = 0})
        .describe("drag_coefficient",
                  {.doc = "How hard WindSource3Ds' wind pushes its faces: 0 not at all, 1 as "
                          "air drags a flat sheet square to it.",
                   .min = 0,
                   .max = 1})
        .describe("simulation_precision",
                  {.doc = "Iterations per step: more keeps it stiffer and steadier.",
                   .min = 1,
                   .max = 100})
        .describe("collision_layer", layer)
        .describe("collision_mask", mask)
        .describe("tear_stretch", {.doc = "How many times its length an edge stretches before "
                                          "the faces along it tear away; 0 never. damage.apply's "
                                          "cut, pierce and explosive damage tear it within "
                                          "radius.",
                                   .min = 0})
        .describe("torn", {.doc = "The section's triangles torn away, by number in its "
                                  "surfaces' index order; they neither draw nor hold its points "
                                  "together, and a part torn off every point the skin holds "
                                  "still falls free."});

    registry.add<Hair3D>()
        .set_doc("Grows hair or fur over the model its entity's Model3D draws, as "
                 "Unreal's Groom: groom names a .groom.json file saying how its strands grow, "
                 "draw and move. Guide strands follow the model's skin and skeleton, are stepped "
                 "by 3D physics (gravity, WindSource3Ds' wind, PhysicsField3Ds, the shapes of "
                 "the body it grows on) and the strands drawn follow them.")
        .describe("groom", {.doc = "Project path of the 3D .groom.json file it grows."})
        .describe("section", {.doc = "The name of the model's material whose surfaces it grows "
                                     "on; \"\" grows it on every surface."})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("simulate", {.doc = "Moves its guides with physics; off keeps them in their "
                                      "groomed shape on the skin."})
        .describe("collide", {.doc = "Keeps its strands out of the enabled sphere, capsule and "
                                     "box CollisionShape3Ds in its tree, but a "
                                     "CharacterMover3D's."})
        .describe("cast_shadow", {.doc = "As Model3D's.",
                                  .choices = {"off", "on", "double_sided", "shadows_only"}});
    registry.add<Hair2D>()
        .set_doc("Grows hair along a line in its entity's space, for sprites and Skeleton2D "
                 "bones: groom names a 2D .groom.json file. Its entity's global transform "
                 "carries its guide strands, which 2D physics steps (gravity, WindSource2Ds' "
                 "wind, PhysicsField2Ds, the shapes of the body it grows on); the strands drawn "
                 "follow them.")
        .describe("groom", {.doc = "Project path of the 2D .groom.json file it grows."})
        .describe("root_line", {.doc = "The points of the line its roots spread along, in its "
                                       "space, as [[x, y], ...]; strands stand out to the "
                                       "line's left on screen (up for a line drawn left to "
                                       "right)."})
        .describe("tint", {.doc = "Multiplies the strands' colors, as [r, g, b, a]."})
        .describe("simulate", {.doc = "Moves its guides with physics; off keeps them in their "
                                      "groomed shape."})
        .describe("collide", {.doc = "Keeps its strands out of the enabled circle, capsule and "
                                     "rectangle CollisionShape2Ds in its tree, but a "
                                     "CharacterMover2D's."})
        .describe("sort_order", {.doc = "Drawn after lower values."})
        .describe("sort_order_relative",
                  {.doc = "sort_order adds to its parents'; off makes it the "
                          "whole of it."})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("light_layers", {.doc = "Which 2D lights light it, as Sprite2D's."})
        .describe("filter", {.doc = "How a cards groom's texture is sampled, as "
                                    "Sprite2D's.",
                             .choices = {"inherit", "linear", "nearest"}});

    ComponentType& polygon_2d = registry.add<Polygon2D>();
    polygon_2d
        .set_doc("A filled polygon: its points in its entity's space, filled with a color, colors "
                 "per point or a texture, or several polygons over the same points, later ones "
                 "over earlier ones.")
        .describe("polygon", {.doc = "The points, as [[x, y], ...], wound either way."})
        .describe("polygons", {.doc = "Index lists into polygon, each a polygon drawn in turn; "
                                      "empty fills polygon itself."})
        .describe("color", {.doc = "The fill, as [r, g, b, a]."})
        .describe("vertex_colors", {.doc = "A color per point, multiplying color; empty for "
                                           "white."})
        .describe("offset", {.doc = "Moves every point."})
        .describe("texture", {.doc = "Project path of an image to fill with; \"\" for none."})
        .describe("uv", {.doc = "Where each point samples the texture, in its pixels; empty "
                                "samples at the points."})
        .describe("tint", {.doc = "Multiplies everything it draws, as [r, g, b, a]."})
        .describe("sort_order", {.doc = "Drawn after lower values."})
        .describe("sort_order_relative",
                  {.doc = "sort_order adds to its parents'; off makes it the "
                          "whole of it."})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("light_layers", {.doc = "Which 2D lights light it, as Sprite2D's."})
        .describe("filter", {.doc = "How its texture is sampled, as Sprite2D's.",
                             .choices = {"inherit", "linear", "nearest"}})
        .describe("skeleton", {.doc = "ID of the Skeleton2D whose bones bend it; its points "
                                      "follow the bones that weigh them. Keep it beside the "
                                      "bones, not under them, or it moves twice."})
        .describe("bone_weights",
                  {.doc = "The bones that move its points (skeleton.bind fills them): each a "
                          "bone and a weight per point, blended by weight; a point no bone "
                          "weighs stays put."});
    describe_members(polygon_2d, "bone_weights[]",
                     {{"bone", {.doc = "ID of a Bone2D of its skeleton."}},
                      {"weights", {.doc = "A weight per point, 0 to 1; missing ones are 0."}}});

    registry.add<Skeleton2D>()
        .set_doc("The root of a 2D skeleton: the Bone2Ds in its Transform2D tree are its bones, "
                 "and Polygon2Ds whose skeleton is this entity bend with them.")
        .describe("show_rest_only", {.doc = "Draws its polygons as they were weighted, leaving "
                                            "out how its bones have moved."});

    registry.add<Bone2D>()
        .set_doc("A bone of the Skeleton2D above it: its Transform2D is its pose, and rest_* the "
                 "Transform2D it had when polygons were weighted to it. Points weighted to it "
                 "move as it moves from rest. skeleton.bind sets rest to the pose.")
        .describe("rest_position", {.doc = "Its rest position in its parent's space."})
        .describe("rest_rotation", {.doc = "Its rest rotation, radians clockwise."})
        .describe("rest_scale", {.doc = "Its rest scale."})
        .describe("length", {.doc = "Pixels along its x axis that skeleton.bind weights points "
                                    "near; 0 reaches to its first child bone (16 with none)."});

    registry.add<Character2D>()
        .set_doc("A 2D character built from a .character.json recipe: its cut-out's bones are "
                 "children named <id>_<bone>, each with a Transform2D (left to animations and "
                 "ragdolls once made) and a Polygon2D of its body, face, hair and clothing, "
                 "remade when the recipe changes.")
        .describe("recipe", {.doc = "Project path of the .character.json file."})
        .describe("pixels_per_meter", {.doc = "How big it is drawn.", .min = 1.0})
        .describe("flip_h", {.doc = "Faces left instead of right."})
        .describe("look_at", {.doc = "An entity its eye looks toward; none leaves the eye to "
                                     "animations."})
        .describe("jaw_open",
                  {.doc = "How far its jaw is open, 0 to 1; 0 leaves the jaw to animations.",
                   .min = 0.0,
                   .max = 1.0})
        .describe("hand_front", {.doc = "The near hand's pose: \"open\", \"relaxed\", "
                                        "\"grip\", \"fist\" or \"point\"; \"\" leaves it "
                                        "to animations.",
                                 .choices = {"", "open", "relaxed", "grip", "fist", "point"}})
        .describe("hand_back", {.doc = "The far hand's pose, as hand_front.",
                                .choices = {"", "open", "relaxed", "grip", "fist", "point"}})
        .describe("expressions",
                  {.doc = "ARKit's expression shapes by name (\"eyeBlinkLeft\", "
                          "\"mouthSmileLeft\", ...), each 0 to 1, as a 3D character's "
                          "Model3D blend_shapes: the face's outline, brow and near eye "
                          "move, and jawOpen turns the jaw with jaw_open."})
        .describe("expressions{}", {.doc = "How far it is on, 0 to 1.", .min = 0.0, .max = 1.0});

    // The fields of flesh, the same in 3D and 2D.
    const auto describe_flesh = [](ComponentType& type) -> ComponentType& {
        return type.describe("enabled", {.doc = "Whether its flesh is simulated."})
            .describe(
                "stiffness",
                {.doc = "How firm its muscles are, 0 soft to 1 firm.", .min = 0.0, .max = 1.0})
            .describe("damping",
                      {.doc = "How soon its jiggling stops, 0 to 1.", .min = 0.0, .max = 1.0})
            .describe("jiggle", {.doc = "How loosely its muscles are held to its bones, 0 to 1.",
                                 .min = 0.0,
                                 .max = 1.0})
            .describe(
                "activation",
                {.doc = "Added to every muscle's activation, 0 to 1.", .min = 0.0, .max = 1.0})
            .describe("automatic",
                      {.doc = "Muscles activate as its joints bend them shorter, as a body "
                              "holding a pose does."})
            .describe("muscles",
                      {.doc = "Activations, 0 to 1, by a muscle's name (biceps_left), kind "
                              "(biceps) or group (arm); flesh.get lists them."})
            .describe("muscles{}", {.doc = "How hard it pulls, 0 to 1.", .min = 0.0, .max = 1.0})
            .describe(
                "substeps",
                {.doc = "Steps a tick: more for stiffer, steadier flesh.", .min = 1, .max = 16});
    };
    describe_flesh(registry.add<Flesh3D>().set_doc(
        "A character's muscles simulated as flesh, after Unreal's Chaos Flesh: on the "
        ".character.json model its Model3D draws, muscles keep their volume, so they "
        "bulge as they shorten or are activated, jiggle as it moves and stay over their bones, "
        "and its skin follows them. Draw the model's ::muscles or ::skeleton to see them."));
    describe_flesh(registry.add<Flesh2D>().set_doc(
                       "A Character2D's muscles simulated as flesh, as Flesh3D's, moving its "
                       "cut-out's points as they are drawn."))
        .describe(
            "view",
            {.doc =
                 R"(What it shows: its skin, its muscles and bones over it ("muscles") or its bones ("skeleton"), as an <id>_anatomy child.)",
             .choices = {"skin", "muscles", "skeleton"}});

    // The fields of a creature's mind, the same in 3D and 2D.
    const auto describe_mind = [](ComponentType& type) -> ComponentType& {
        return type
            .describe("mind", {.doc = "What it is doing, kept by the fauna system: saving, undo "
                                      "and replays keep it."})
            .describe("mind.mode",
                      {.doc = "What it is doing.",
                       .choices = {"idle", "grazing", "wandering", "eating", "fleeing", "hunting",
                                   "attacking", "following", "ridden", "caught"}})
            .describe("mind.target", {.doc = "What it flees, hunts, attacks or follows."})
            .describe("mind.owner", {.doc = "Who tamed it; null while wild."})
            .describe("mind.rider", {.doc = "Who rides it; null when no one does."})
            .describe("mind.fed", {.doc = "Feedings toward taming it.", .min = 0})
            .describe("mind.hunger", {.doc = "From 0 full to 1 starving.", .min = 0.0, .max = 1.0})
            .describe("mind.timer", {.doc = "Seconds left in what it is doing (an idle pause, "
                                            "an attack's cooldown)."})
            .describe("mind.homed", {.doc = "Whether home has been set, at its first tick."})
            .describe("mind.home", {.doc = "Where it roams around, in meters."})
            .describe("mind.goal", {.doc = "Where it is heading, in meters."})
            .describe("mind.velocity", {.doc = "How fast it moves, in meters a second."})
            .describe("mind.steer", {.doc = "Its rider's or owner's steering, as a direction "
                                            "in meters; zero for none."})
            .describe("mind.gait", {.doc = "How far through its stride it is, in cycles, for "
                                           "its legs and wings."});
    };

    describe_mind(
        registry.add<Creature3D>()
            .set_doc("An animal in 3D behaving as its .creature.json recipe says: it roams, "
                     "grazes, herds, flees, hunts, eats from hands, can be tamed and ridden. Its "
                     "Model3D draws the recipe as a rigged model, whose animations its "
                     "Animator plays as it moves.")
            .describe("recipe", {.doc = "Project path of the .creature.json file."})
            .describe("enabled", {.doc = "Behaves when on; off leaves it standing."})
            .describe("motion", {.doc = "A JSON merge patch over its recipe's motion block, "
                                        "which tunes this one's animations alone: speeds, "
                                        "turns, bones moved and waves added "
                                        "(animation.tune writes it)."}));

    describe_mind(
        registry.add<Creature2D>()
            .set_doc("An animal in 2D behaving as its .creature.json recipe says: its side-on "
                     "cut-out's bones are children named <id>_<bone> with a Polygon2D each, "
                     "posed as it walks, runs, flies or swims.")
            .describe("recipe", {.doc = "Project path of the .creature.json file."})
            .describe("pixels_per_meter", {.doc = "How big it is drawn, and how far a meter of "
                                                  "its recipe's speeds goes.",
                                           .min = 1.0})
            .describe("flip_h", {.doc = "Faces left instead of right; set as it turns."})
            .describe("enabled", {.doc = "Behaves when on; off leaves it standing."})
            .describe("motion", {.doc = "A JSON merge patch over its recipe's motion block, "
                                        "which tunes this one's animations alone: speeds, "
                                        "turns, bones moved and waves added "
                                        "(animation.tune writes it)."}));

    // The fields of a vehicle, the same in 3D and 2D.
    const auto describe_vehicle = [](ComponentType& type) -> ComponentType& {
        return type.describe("recipe", {.doc = "Project path of the .vehicle.json file."})
            .describe("enabled", {.doc = "Drives when on; off leaves its wheels free and its "
                                         "engine off."})
            .describe("overrides", {.doc = "A JSON merge patch over the recipe's physics, damage "
                                           "and design for this one, as vehicle.tune writes."})
            .describe("controls", {.doc = "What drives it this tick."})
            .describe("controls.throttle", {.doc = "From -1 (reverse) to 1; against the way it "
                                                   "rolls it brakes.",
                                            .min = -1.0,
                                            .max = 1.0})
            .describe("controls.brake", {.doc = "From 0 to 1.", .min = 0.0, .max = 1.0})
            .describe("controls.handbrake",
                      {.doc = "From 0 to 1, on the handbrake's wheels.", .min = 0.0, .max = 1.0})
            .describe("controls.steer",
                      {.doc = "From -1 (right) to 1 (left).", .min = -1.0, .max = 1.0})
            .describe("controls.pitch",
                      {.doc = "Aircraft: from -1 (nose down) to 1 (up).", .min = -1.0, .max = 1.0})
            .describe("drive", {.doc = "The drivetrain's state, kept by the vehicles system."})
            .describe("drive.gear", {.doc = "-1 reverse, 0 neutral, 1 and up the gears."})
            .describe("drive.rpm", {.doc = "The engine's revolutions a minute."})
            .describe("drive.shift_timer", {.doc = "Seconds left of a gear change, without "
                                                   "torque."})
            .describe("drive.steer", {.doc = "The steered wheels' angle, radians, positive left."})
            .describe("drive.speed", {.doc = "Meters a second forward, negative backward."});
    };

    describe_vehicle(registry.add<Vehicle3D>().set_doc(
        "A vehicle in 3D built from its .vehicle.json recipe, on a RigidBody3D: "
        "its own mass, engine, gears, steering, brakes, suspension and tires, or "
        "buoyancy and lift, drive it from its controls. Characters sit in its "
        "seats, and it pushes, knocks down and hurts what it hits."));

    describe_vehicle(
        registry.add<Vehicle2D>()
            .set_doc("A vehicle in 2D seen from the side, on a RigidBody2D: its wheels are "
                     "rigid bodies on suspension joints driven by its recipe's drivetrain, and "
                     "its body Polygon2Ds drawn pixels_per_meter big.")
            .describe("pixels_per_meter", {.doc = "How big it is drawn and how far a meter of "
                                                  "its recipe goes.",
                                           .min = 1.0})
            .describe("flip_h", {.doc = "Faces -x instead of +x."}));

    registry.add<VehicleRider>()
        .set_doc("Someone in a vehicle's seat, carried there by the vehicles systems; their "
                 "body collides with nothing while they ride.")
        .describe("vehicle", {.doc = "The Vehicle3D or Vehicle2D they ride."})
        .describe("seat", {.doc = "The recipe's seat they sit in; its driver's seat drives."})
        .describe("collision_layer", {.doc = "Their body's collision layer, given back when "
                                             "they get out."})
        .describe("collision_mask", {.doc = "Their body's collision mask, given back when they "
                                            "get out."});

    registry.add<Foliage2D>()
        .set_doc("Painted 2D plants and rocks: each group's instances draw their .foliage.json "
                 "type's texture standing on its origin, bend in WindSource2Ds' wind, part for "
                 "character and rigid bodies and block them as the type says.")
        .describe("groups", {.doc = R"(Each type's instances, as {"type", "instances"}.)"})
        .describe("groups[].type", {.doc = "Project path of the 2D .foliage.json file they are."})
        .describe("groups[].instances",
                  {.doc = "Four numbers an instance: x, y, rotation in radians and scale, a "
                          "negative scale mirroring it, in the entity's space."})
        .describe("tint", {.doc = "Multiplies every instance's color, as [r, g, b, a]."})
        .describe("collision_layer", {.doc = "The physics layers instances whose type has "
                                             "collision are on."})
        .describe("collision_mask", {.doc = "The physics layers they scan, as a static body's."})
        .describe("sort_order", {.doc = "Drawn after lower values."})
        .describe("sort_order_relative",
                  {.doc = "sort_order adds to its parents'; off makes it the "
                          "whole of it."})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("light_layers", {.doc = "Which 2D lights light it, as Sprite2D's."})
        .describe("filter", {.doc = "How textures are sampled, as Sprite2D's.",
                             .choices = {"inherit", "linear", "nearest"}});
    registry.add<Cloth2D>()
        .describe("tear_stretch", {.doc = "How many times its length an edge stretches before "
                                          "it tears; 0 never. damage.apply's cut, pierce and "
                                          "explosive damage tear it within radius.",
                                   .min = 0})
        .describe("torn", {.doc = "The edges torn, by number: across then down from each point "
                                  "of each row, top row first. Faces on a torn edge don't draw, "
                                  "and points no edge joins to a held one hang free."})
        .set_doc("A cut-out character's cloth, as Chaos Cloth on a 2D sheet: a grid of points "
                 "hanging down its entity's y from offset, drawn with texture over it. Its "
                 "entity's global transform carries the points, each free to move up to its "
                 "share of max_distance from where the transform puts it; points with no share "
                 "are held exactly. It is pushed out of the 2D bodies its mask meets and feels "
                 "gravity, PhysicsField2Ds and WindSource2Ds' wind.")
        .describe("texture", {.doc = "Project path of an image stretched over the sheet; \"\" "
                                     "draws it in color."})
        .describe("color", {.doc = "Multiplies the texture, as [r, g, b, a]."})
        .describe("size", {.doc = "The sheet's width and height at rest, in pixels."})
        .describe("offset", {.doc = "Where the middle of its top edge is, in its entity's "
                                    "space, as [x, y]."})
        .describe("columns", {.doc = "Points across.", .min = 2, .max = 64})
        .describe("rows", {.doc = "Points down.", .min = 2, .max = 64})
        .describe("max_distance",
                  {.doc = "How far a point may move from where the transform puts it, in "
                          "pixels, at a share of 1.",
                   .min = 0})
        .describe("max_distance_map",
                  {.doc = "Each point's share of max_distance: \"uniform\" all of it, "
                          "\"gradient\" 0 to 1 along gradient across the sheet.",
                   .choices = {"uniform", "gradient"}})
        .describe("gradient", {.doc = "The way, in its own space, along which the share grows "
                                      "from 0 to 1, as [x, y]: down by default, so the top row "
                                      "is held."})
        .describe("stiffness",
                  {.doc = "How hard its edges keep their length: 0 stretches, 1 hardly.",
                   .min = 0,
                   .max = 1})
        .describe("bend_stiffness",
                  {.doc = "How hard it keeps from folding and shearing: 0 swings and folds "
                          "freely, 1 hardly.",
                   .min = 0,
                   .max = 1})
        .describe("long_range_attachment",
                  {.doc = "Tethers each free point to the held point nearest, so it can't hang "
                          "farther from it than at rest."})
        .describe("total_mass", {.doc = "In kilograms, shared by the free points; fields' "
                                        "forces move lighter cloth further.",
                                 .min = 0.01})
        .describe("gravity_scale", {.doc = "How much gravity pulls it."})
        .describe("damping_coefficient", {.doc = "Slows its points, per second.", .min = 0})
        .describe("drag_coefficient",
                  {.doc = "How hard WindSource2Ds' wind carries its points: 0 not at all, 1 "
                          "quickly up to the wind's speed.",
                   .min = 0,
                   .max = 1})
        .describe("simulation_precision",
                  {.doc = "Small steps per tick: more keeps it stiffer and steadier.",
                   .min = 1,
                   .max = 100})
        .describe("collision_mask", {.doc = "The collision layers of the bodies it is pushed "
                                            "out of; 0 passes through everything."})
        .describe("point_radius",
                  {.doc = "How far, in pixels, each point keeps from what it collides with; 0 "
                          "collides with nothing.",
                   .min = 0})
        .describe("sort_order", {.doc = "Drawn after lower values."})
        .describe("sort_order_relative",
                  {.doc = "sort_order adds to its parents'; off makes it the "
                          "whole of it."})
        .describe("visible", {.doc = "Drawn when on; it simulates either way."})
        .describe("light_layers", {.doc = "Lit by 2D lights whose item_cull_mask shares a bit."})
        .describe("filter", {.doc = "How the texture is sampled.",
                             .choices = {"inherit", "linear", "nearest"}});

    const auto describe_breaking = [](ComponentType& type,
                                      std::string_view units) -> ComponentType& {
        return type
            .describe("pieces", {.doc = "Cells it is cut into when it has no profile; cells that "
                                        "miss it are left out.",
                                 .min = 2,
                                 .max = 256})
            .describe("seed", {.doc = "Picks the points the cells grow around, with no profile."})
            .describe("damage_threshold",
                      {.doc = "How hard one impact must be to break it, with no profile, in " +
                              std::string(units) +
                              ": the two bodies' reduced mass times how fast they meet along "
                              "the contact's normal. 0 breaks it only by hand.",
                       .min = 0})
            .describe("mass", {.doc = "Kilograms the pieces share by size when the entity isn't "
                                      "a rigid body, whose mass they share otherwise; a profile's "
                                      "density wins over it.",
                               .min = 0.001})
            .describe("debris_lifetime", {.doc = "Seconds the pieces stay before they go, with "
                                                 "no profile; 0 keeps them.",
                                          .min = 0})
            .describe("profile", {.doc = "Project path of a .damage.json file saying how it "
                                         "takes damage and breaks; \"\" breaks as the fields "
                                         "above say."})
            .describe("overrides", {.doc = "A JSON Merge Patch over the profile, for this one."})
            .describe("health", {.doc = "Health left; below 0, the profile's full health. It "
                                        "breaks at 0."})
            .describe("state", {.doc = "The profile's damage state it has reached, counted from "
                                       "1; 0 is undamaged.",
                                .min = 0})
            .describe("level", {.doc = "How many times what it is a piece of has broken; pieces "
                                       "break again while it is under the profile's levels.",
                                .min = 0});
    };
    describe_breaking(
        registry.add<Destructible3D>().set_doc(
            "Breaks its entity into pieces, as Unreal's geometry collections: the mesh its "
            "Model3D draws is cut into cells, and when its health runs out (an impact, "
            "damage.apply, a strain field) or physics.break says so, the entity is replaced by a "
            "rigid body per piece (FracturePiece3D) moving as it moved. A profile (.damage.json) "
            "says how its material takes damage, how it looks as it does, how it breaks where it "
            "is hit and whether its pieces stand linked until what holds them goes. Its entity "
            "is a StaticBody3D or a RigidBody3D."),
        "kilogram-meters per second")
        .describe("dents", {.doc = "Dents its profile's deform pushed in, in the mesh's space, "
                                   "oldest first: the surface within radius of at goes in along "
                                   "direction, depth at the middle."})
        .describe("dents[].at", {.doc = "Where it was hit."})
        .describe("dents[].direction", {.doc = "Which way the surface went in."})
        .describe("dents[].radius", {.doc = "How far around at the surface moved.", .min = 0})
        .describe("dents[].depth", {.doc = "How far the middle went in.", .min = 0})
        .describe("carves", {.doc = "Holes and blasts cut out of its mesh, in the mesh's space, "
                                    "oldest first: all within radius of the line from `from` "
                                    "to `to` (a sphere where they meet). Its pieces are cut from "
                                    "what is left."})
        .describe("carves[].from", {.doc = "Where the hole starts, or the blast's middle."})
        .describe("carves[].to", {.doc = "Where the hole ends; `from` for a blast."})
        .describe("carves[].radius", {.doc = "How wide it is.", .min = 0});
    const auto describe_cuts = [](ComponentType& type) -> ComponentType& {
        return type
            .describe("cuts", {.doc = "The cuts that made it, first to last, each naming the "
                                      "piece the next cut; empty for one voronoi cut of pieces "
                                      "cells by seed, piece index."})
            .describe(
                "cuts[].pattern",
                {.doc = "Where the cells' points go: anywhere, fine near the hit, rings "
                        "and spokes around it, long splinters, slabs or clusters.",
                 .choices = {"voronoi", "impact", "radial", "splinters", "slices", "clusters"}})
            .describe("cuts[].cells", {.doc = "Cells cut.", .min = 2, .max = 256})
            .describe("cuts[].seed", {.doc = "Picks the cells' points."})
            .describe("cuts[].at", {.doc = "Where it was hit, in the mesh's space."})
            .describe("cuts[].fine", {.doc = "How far from the hit the fine pieces reach; 0 a "
                                             "quarter of the size.",
                                      .min = 0})
            .describe("cuts[].index", {.doc = "Which of the cut's pieces.", .min = 0})
            .describe("cuts[].dents", {.doc = "The dents what it cut had, as Destructible3D's."})
            .describe("cuts[].dents[].at", {.doc = "Where it was hit."})
            .describe("cuts[].dents[].direction", {.doc = "Which way the surface went in."})
            .describe("cuts[].dents[].radius", {.doc = "How far around at it moved.", .min = 0})
            .describe("cuts[].dents[].depth", {.doc = "How far the middle went in.", .min = 0})
            .describe("cuts[].carves",
                      {.doc = "The holes and blasts cut out of what it cut, as Destructible3D's."})
            .describe("cuts[].carves[].from", {.doc = "Where the hole starts, or the blast."})
            .describe("cuts[].carves[].to", {.doc = "Where the hole ends."})
            .describe("cuts[].carves[].radius", {.doc = "How wide it is.", .min = 0});
    };
    const auto describe_links = [](ComponentType& type, std::string_view area) -> ComponentType& {
        return type
            .describe("group", {.doc = "The ID of the body it broke from; its linked pieces "
                                       "stand together."})
            .describe("links", {.doc = "The pieces it is joined to while it stands, as Chaos's "
                                       "connection graph; a link breaks when the weight it holds "
                                       "is more than the profile's strength times its area."})
            .describe("links[].piece", {.doc = "The other piece's ID."})
            .describe("links[].area", {.doc = std::string(area), .min = 0})
            .describe("anchored", {.doc = "Held in place, as the ground holds what stands on "
                                          "it; what no link joins to an anchored piece falls."});
    };
    describe_links(
        describe_cuts(
            registry.add<FracturePiece3D>()
                .set_doc("One piece of a broken Destructible3D: its Model3D draws only "
                         "this cell of its mesh's fracture, and its Collider3D is the "
                         "cell's hull.")
                .describe("pieces", {.doc = "The Destructible3D's pieces, which made the cells "
                                            "when cuts is empty.",
                                     .min = 2,
                                     .max = 256})
                .describe("seed", {.doc = "The Destructible3D's seed, which made the cells when "
                                          "cuts is empty."})
                .describe("index", {.doc = "Which cell it is, when cuts is empty.", .min = 0})
                .describe("lifetime",
                          {.doc = "Seconds left before it goes; 0 keeps it.", .min = 0})),
        "Square meters of the face they share.");
    describe_breaking(
        registry.add<Destructible2D>().set_doc(
            "Breaks a 2D body into pieces, as Destructible3D does in 3D: its outline (its "
            "PolygonCollider2D, else its Collider2D, else its Sprite2D's rectangle) is "
            "cut into cells, and each piece is a RigidBody2D with a PolygonCollider2D and a "
            "Polygon2D drawing that part of its look (FracturePiece2D). Its entity is a "
            "StaticBody2D or a RigidBody2D."),
        "kilogram-pixels per second");
    describe_links(
        registry.add<FracturePiece2D>()
            .set_doc("One piece of a broken Destructible2D: its PolygonCollider2D and "
                     "Polygon2D hold its outline, in the body's space.")
            .describe("lifetime", {.doc = "Seconds left before it goes; 0 keeps it.", .min = 0}),
        "Pixels of the edge they share.");
    registry.add<DamageEffect>()
        .set_doc("Something a hit, a break, a death or a wreck left, made from a .damage.json "
                 "profile's effects: debris or dust (a one-shot Emitter3D or "
                 "Emitter2D), a decal (a Decal or a Sprite2D) or a sound (an "
                 "SoundPlayer3D or SoundPlayer2D).")
        .describe("lifetime", {.doc = "Seconds left before it goes; 0 keeps it.", .min = 0})
        .describe("body", {.doc = "The ID of the body it came from."});
    registry.add<VisualEffect3D>()
        .set_doc("A visual effect playing a .vfx.json recipe at the entity's Transform3D, after "
                 "Unreal's Niagara components: each layer plays as an entity \"<id>_<layer>\" "
                 "under it. Under a model with a BoneSocket3D it follows a bone or point.")
        .describe("recipe", {.doc = "The .vfx.json recipe it plays."})
        .describe("parameters",
                  {.doc = "Values for the recipe's parameters by name, over its defaults."})
        .describe("playing", {.doc = "Whether its time moves on."})
        .describe("time", {.doc = "Seconds into the effect.", .min = 0})
        .describe("speed_scale", {.doc = "How fast its time moves.", .min = 0})
        .describe("lod_bias",
                  {.doc = "The camera's distance is divided by this before picking the level "
                          "of detail.",
                   .min = 0})
        .describe("seed", {.doc = "Added to its particles' seeds."})
        .describe("free_on_finish", {.doc = "Whether it is destroyed when it has finished."});
    registry.add<VisualEffect2D>()
        .set_doc("A visual effect playing a .vfx.json recipe made for 2D at the entity's "
                 "Transform2D, as VisualEffect3D does in 3D.")
        .describe("recipe", {.doc = "The .vfx.json recipe it plays, whose dimension is 2d."})
        .describe("parameters",
                  {.doc = "Values for the recipe's parameters by name, over its defaults."})
        .describe("playing", {.doc = "Whether its time moves on."})
        .describe("time", {.doc = "Seconds into the effect.", .min = 0})
        .describe("speed_scale", {.doc = "How fast its time moves.", .min = 0})
        .describe("lod_bias",
                  {.doc = "The camera's distance is divided by this before picking the level "
                          "of detail.",
                   .min = 0})
        .describe("seed", {.doc = "Added to its particles' seeds."})
        .describe("free_on_finish", {.doc = "Whether it is destroyed when it has finished."});
    registry.add<VfxPart>()
        .set_doc("A layer of a playing visual effect, made and removed by the vfx system.")
        .describe("effect", {.doc = "The ID of the effect it belongs to."})
        .describe("layer", {.doc = "The recipe's layer it plays."})
        .describe("cycle", {.doc = "The cycle of a looping effect it was made in.", .min = 0})
        .describe("linger",
                  {.doc = "Seconds left for its particles to finish once its time is over; "
                          "below 0 while it plays."});
    registry.add<CameraShake>()
        .set_doc("Shakes the current Camera3D's h_offset and v_offset and Camera2D's offset "
                 "while enabled, by smooth noise that repeats everywhere; shakes add up.")
        .describe(
            "strength",
            {.doc = "How far it shakes: meters for a Camera3D, pixels for a Camera2D.", .min = 0})
        .describe("frequency", {.doc = "Shakes a second.", .min = 0})
        .describe("radius", {.doc = "The camera's distance at which it fades to nothing; 0 reaches "
                                    "everywhere.",
                             .min = 0})
        .describe("enabled", {.doc = "Whether it shakes."});
    const auto describe_distortion = [&](ComponentType& type, bool flat) {
        type.describe("mode", {.doc = "How it bends the picture: heat (shimmer that rises), "
                                      "shockwave (a ring at progress), ripple (rings that run "
                                      "out) or lens (a bulge, or a pinch with a negative "
                                      "strength).",
                               .choices = {"heat", "shockwave", "ripple", "lens"}})
            .describe("radius", {.doc = flat ? "How far it reaches, in its canvas's pixels."
                                             : "How far it reaches, in meters.",
                                 .min = 0})
            .describe("strength", {.doc = "The most the picture moves, in screen pixels."})
            .describe("progress", {.doc = "Shockwave: where its ring is, as a share of radius; "
                                          "animate it from 0 to 1.",
                                   .min = 0})
            .describe("width",
                      {.doc = "Shockwave: the ring's width, as a share of radius.", .min = 0})
            .describe("frequency", {.doc = "Heat and ripple: waves across the radius.", .min = 0})
            .describe("speed", {.doc = "Heat and ripple: waves a second."})
            .describe("enabled", {.doc = "Whether it bends the picture."});
    };
    describe_distortion(
        registry.add<ScreenDistortion3D>().set_doc(
            "Bends what the screen shows round the entity's place as the current Camera3D sees "
            "it: heat shimmer, a shockwave, ripples or a lens, as Niagara's distortion. The "
            "world and the canvases below it bend, the controls over it don't."),
        false);
    describe_distortion(
        registry.add<ScreenDistortion2D>().set_doc(
            "Bends what the screen shows round the entity's place in its canvas: heat shimmer, "
            "a shockwave, ripples or a lens. The world and the canvases below it bend, the "
            "controls over it don't."),
        true);
    const auto describe_fluid = [&](ComponentType& type, bool flat) {
        const std::string unit = flat ? "pixels" : "meters";
        type.describe("recipe", {.doc = "The .fluid.json recipe it is made of."})
            .describe("enabled", {.doc = "Whether it steps; a fluid turned off keeps its "
                                         "particles where they are."})
            .describe("overrides", {.doc = "A JSON Merge Patch over the recipe's fields."})
            .describe("fill_size", {.doc = "A box centered on the entity, in " + unit +
                                           ", filled with particles once; zero for none."})
            .describe("fill_velocity", {.doc = "The velocity the filled particles start with."})
            .describe("bounds_size", {.doc = "A box centered on the entity, in " + unit +
                                             ", the particles stay in; zero for none."});
    };
    describe_fluid(
        registry.add<Fluid3D>()
            .set_doc("A body of liquid or gas from a .fluid.json recipe, stepped as "
                     "particles with no grid: it pours, splashes, fills containers "
                     "and pushes and floats bodies, or rises, cools, burns and swirls.")
            .describe("visible", {.doc = "Drawn when on."})
            .describe("layers", {.doc = "The render layers it draws in, as "
                                        "Model3D's."})
            .describe("cast_shadow", {.doc = "As Model3D's; a gas casts none.",
                                      .choices = {"off", "on", "double_sided", "shadows_only"}}),
        false);
    describe_fluid(
        registry.add<Fluid2D>()
            .set_doc("A body of liquid or gas from a 2D .fluid.json recipe, seen from "
                     "the side in pixels with y down.")
            .describe("visible", {.doc = "Drawn when on."})
            .describe("sort_order", {.doc = "Drawn after lower values."})
            .describe("sort_order_relative", {.doc = "sort_order adds to its parents'; off "
                                                     "makes it the whole of it."})
            .describe("tint", {.doc = "Multiplies its particles' colors, as "
                                      "[r, g, b, a]."})
            .describe("light_layers", {.doc = "Which 2D lights light it, as "
                                              "Sprite2D's."}),
        true);
    const auto describe_grains = [&](ComponentType& type, bool flat) {
        const std::string unit = flat ? "pixels" : "meters";
        type.describe("recipe", {.doc = "The .grains.json recipe it is made of."})
            .describe("enabled", {.doc = "Whether it steps; grains turned off stay where they "
                                         "are."})
            .describe("overrides", {.doc = "A JSON Merge Patch over the recipe's fields."})
            .describe("shape",
                      {.doc = flat ? "What it fills once: a box of fill_size, a disc "
                                     "fill_size's x across, or its polygon."
                                   : "What it fills once: a box of fill_size, a sphere "
                                     "fill_size's x across, or its model's volume.",
                       .choices = flat ? std::vector<std::string>{"box", "sphere", "polygon"}
                                       : std::vector<std::string>{"box", "sphere", "model"}})
            .describe("fill_size", {.doc = "The shape's size centered on the entity, in " + unit +
                                           "; zero for none."})
            .describe("fill_velocity", {.doc = "The velocity free grains start with."})
            .describe("bounds_size", {.doc = "A box centered on the entity, in " + unit +
                                             ", the grains stay in; zero for none."})
            .describe("attach_to", {.doc = "The entity dormant and attached grains hold to (a "
                                           "bone's or a body's); empty for this one."});
    };
    describe_grains(
        registry.add<Grains3D>()
            .set_doc("A body of grains from a .grains.json recipe: sand, mud, snow, rubble or "
                     "flesh that touches with friction, holds by glue that tears, dents and "
                     "clumps, and wakes where it is hit.")
            .describe("model", {.doc = "With shape model: the model (a Model3D's mesh path) "
                                       "whose closed volume it fills, in the entity's space; "
                                       "each grain keeps the texture coordinates of the surface "
                                       "nearest it, which a look's surface draws with."})
            .describe("visible", {.doc = "Drawn when on."})
            .describe("layers", {.doc = "The render layers it draws in, as Model3D's."})
            .describe("cast_shadow", {.doc = "As Model3D's.",
                                      .choices = {"off", "on", "double_sided", "shadows_only"}}),
        false);
    describe_grains(
        registry.add<Grains2D>()
            .set_doc("A body of grains from a 2D .grains.json recipe, seen from the side in "
                     "pixels with y down.")
            .describe("polygon", {.doc = "With shape polygon: the outline it fills, in pixels "
                                         "from the entity."})
            .describe("visible", {.doc = "Drawn when on."})
            .describe("sort_order", {.doc = "Drawn after lower values."})
            .describe("sort_order_relative", {.doc = "sort_order adds to its parents'; off "
                                                     "makes it the whole of it."})
            .describe("tint", {.doc = "Multiplies its grains' colors, as [r, g, b, a]."})
            .describe("light_layers", {.doc = "Which 2D lights light it, as Sprite2D's."}),
        true);
    const auto describe_activator = [&](ComponentType& type, bool flat) {
        const std::string unit = flat ? "pixels" : "meters";
        type.describe("grains", {.doc = std::string("The ") + (flat ? "Grains2D" : "Grains3D") +
                                        " entity it wakes; every one when empty."})
            .describe("shape", {.doc = "Where it wakes grains: a sphere (a disc in 2D) of "
                                       "radius, or a box of size.",
                                .choices = {"sphere", "box"}})
            .describe("radius", {.doc = "The sphere's radius, in " + unit + ".", .min = 0})
            .describe("size", {.doc = "The box's size, in " + unit + "."})
            .describe("phase", {.doc = "What the grains it reaches become: attached (held to "
                                       "their place by a spring that breaks) or free.",
                                .choices = {"attached", "free"}})
            .describe("push", {.doc = "The speed woken grains are pushed from its middle at, in " +
                                      unit + " a second.",
                               .min = 0})
            .describe("enabled", {.doc = "Whether it wakes grains each tick."});
    };
    describe_activator(registry.add<GrainsActivator3D>().set_doc(
                           "Wakes the grains of a Grains3D in a sphere or a box at the entity "
                           "each tick: sweep it through a wall to turn it to rubble."),
                       false);
    describe_activator(registry.add<GrainsActivator2D>().set_doc(
                           "Wakes the grains of a Grains2D in a disc or a box at the entity "
                           "each tick."),
                       true);
    const auto describe_emitter = [&](ComponentType& type, bool flat) {
        const std::string unit = flat ? "pixels" : "meters";
        type.describe("fluid", {.doc = "The Fluid3D or Fluid2D entity it pours into; when empty, "
                                       "the one on its entity or the nearest above it."})
            .describe("rate", {.doc = "Particles a second.", .min = 0})
            .describe("speed", {.doc = "How fast they leave it, in " + unit + " a second."})
            .describe("spread", {.doc = "The most they turn from direction, in radians.", .min = 0})
            .describe("radius", {.doc = "The disc they leave from, in " + unit + ".", .min = 0})
            .describe("temperature", {.doc = "Gases: the degrees they start at."})
            .describe("smoke", {.doc = "Gases: the smoke density they start with.", .min = 0})
            .describe("fuel", {.doc = "Gases: the fuel they carry, which burns above the "
                                      "recipe's ignition.",
                               .min = 0})
            .describe("enabled", {.doc = "Whether it pours."})
            .describe("inherit_velocity", {.doc = "The share of the entity's own velocity its "
                                                  "particles carry, so a moving emitter trails "
                                                  "what it pours."})
            .describe("direction", {.doc = "Which way they leave, in the entity's space."});
    };
    describe_emitter(registry.add<FluidEmitter3D>().set_doc(
                         "Pours particles into a fluid from a disc at the entity: a tap, a "
                         "fountain's nozzle, a chimney or a burner."),
                     false);
    describe_emitter(registry.add<FluidEmitter2D>().set_doc(
                         "Pours particles into a 2D fluid from the entity's place."),
                     true);
    registry.add<FluidSink3D>()
        .set_doc("Drains a fluid of the particles in a box at the entity: a drain or an outlet.")
        .describe("fluid", {.doc = "The fluid entity it drains; every fluid when empty."})
        .describe("size", {.doc = "The box's size in meters."})
        .describe("enabled", {.doc = "Whether it drains."});
    registry.add<FluidSink2D>()
        .set_doc("Drains a 2D fluid of the particles in a box at the entity.")
        .describe("fluid", {.doc = "The fluid entity it drains; every fluid when empty."})
        .describe("size", {.doc = "The box's size in pixels."})
        .describe("enabled", {.doc = "Whether it drains."});
    registry.add<Water3D>()
        .set_doc("A lake, ocean or river from a .water.json recipe: a surface of Gerstner waves "
                 "with ripples, wakes and foam that floats and drags bodies, as Unreal's water "
                 "bodies. It lies at rest on the entity's x-z plane.")
        .describe("recipe", {.doc = "The .water.json recipe it is made of."})
        .describe("overrides", {.doc = "A JSON Merge Patch over the recipe's fields."})
        .describe("size", {.doc = "A lake's area in meters (x, z), centered on the entity; an "
                                  "ocean's surface goes on past it, the size bounding only where "
                                  "its shore is measured; zero for none."})
        .describe("path", {.doc = "A river's Spline3D entity, which the river runs along."})
        .describe("width", {.doc = "A river's width in meters.", .min = 0})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("layers", {.doc = "The render layers it draws in, as Model3D's."});
    registry.add<Water2D>()
        .set_doc("Water seen from the side in 2D from a .water.json recipe: its surface waves, "
                 "ripples and foams, and floats and drags bodies.")
        .describe("recipe", {.doc = "The .water.json recipe it is made of."})
        .describe("overrides", {.doc = "A JSON Merge Patch over the recipe's fields."})
        .describe("width", {.doc = "How wide it is in pixels, centered on the entity.", .min = 0})
        .describe("depth",
                  {.doc = "How deep it draws below its surface at rest, in pixels.", .min = 0})
        .describe("visible", {.doc = "Drawn when on."})
        .describe("sort_order", {.doc = "Drawn after lower values."})
        .describe("sort_order_relative",
                  {.doc = "sort_order adds to its parents'; off makes it the whole of it."})
        .describe("tint", {.doc = "Multiplies its colors, as [r, g, b, a]."})
        .describe("light_layers", {.doc = "Which 2D lights light it, as Sprite2D's."});
    const auto describe_simulation = [&](ComponentType& type, bool flat) {
        const char* unit = flat ? "pixels" : "meters";
        type.describe("enabled", {.doc = "Whether the stages run."})
            .describe("neighbor_radius",
                      {.doc = std::string("How far, in ") + unit +
                              ", a particle feels its neighbors; 0 turns the neighbor stage off.",
                       .min = 0})
            .describe("max_neighbors",
                      {.doc = "The most neighbors each particle feels, nearest first.",
                       .min = 1,
                       .max = 256})
            .describe("separation",
                      {.doc = "How hard particles push away from neighbors closer than the "
                              "radius, per second.",
                       .min = 0})
            .describe("cohesion", {.doc = "How hard particles pull toward their neighbors' "
                                          "center, per second; below 0 they spread out."})
            .describe("alignment",
                      {.doc = "How fast particles take on their neighbors' average velocity, "
                              "per second.",
                       .min = 0})
            .describe("min_speed", {.doc = "The slowest a moving particle goes.", .min = 0})
            .describe("max_speed",
                      {.doc = "The fastest a particle goes; 0 for no limit.", .min = 0})
            .describe("drag", {.doc = "Of its velocity a particle loses each second.", .min = 0})
            .describe("curl_strength",
                      {.doc = "How hard curl noise swirls the particles, a speed per second."})
            .describe("curl_scale",
                      {.doc = std::string("How wide the noise's swirls are, in ") + unit + ".",
                       .min = 0.0001})
            .describe("curl_speed", {.doc = "How fast the noise moves along, in swirls a second."})
            .describe(
                "collide",
                {.doc = flat ? "What the particles collide with: none, or the "
                               "LightOccluder2Ds and tile occluders with sdf_collision."
                             : "What the particles collide with: none, the "
                               "GPUParticlesCollision3Ds (colliders), what the current "
                               "Camera3D sees (depth) or both.",
                 .choices = flat ? std::vector<std::string>{"none", "occluders"}
                                 : std::vector<std::string>{"none", "colliders", "depth", "both"}})
            .describe("response", {.doc = "What a particle does when it touches: bounce off, "
                                          "stick where it is or die.",
                                   .choices = {"bounce", "stick", "kill"}})
            .describe("collision_radius",
                      {.doc = std::string("How near, in ") + unit +
                              ", a particle comes to a surface before it touches.",
                       .min = 0})
            .describe("bounce", {.doc = "Of its speed into a surface a bouncing particle keeps.",
                                 .min = 0,
                                 .max = 1})
            .describe("friction", {.doc = "Of its speed along a surface a touching particle loses.",
                                   .min = 0,
                                   .max = 1})
            .describe("attributes", {.doc = "Values each particle carries, worked out in order."})
            .describe("attributes[].name",
                      {.doc = "Its name; size, alpha and kill change the particle."})
            .describe("attributes[].value",
                      {.doc = "An Expression over age, life, lifetime, speed, x, y, z, vx, vy, "
                              "vz, neighbors, collided, index, random, time and the attributes "
                              "before it."})
            .describe("attributes[].every_tick",
                      {.doc = "Whether it is worked out each tick rather than once at the start."})
            .describe("events", {.doc = "What happens when particles collide, die or arrive."})
            .describe("events[].on",
                      {.doc = "What sets it off.", .choices = {"collision", "death", "location"}})
            .describe("events[].spawn",
                      {.doc = "The ID of the CPU particles emitter whose particles it starts; "
                              "empty for none."})
            .describe("events[].name",
                      {.doc = "A particle_event world event's name; empty for none."})
            .describe("events[].region_position",
                      {.doc = "The low corner of the region a location event fires in, in the "
                              "world."})
            .describe("events[].region_size", {.doc = "The region's size."})
            .describe("events[].count", {.doc = "Particles it starts each time.", .min = 0})
            .describe("events[].chance", {.doc = "How often it fires, 0 to 1.", .min = 0, .max = 1})
            .describe("events[].inherit_velocity",
                      {.doc = "Of the particle's velocity those it starts begin with."})
            .describe("events[].speed",
                      {.doc = "How fast those it starts are pushed, each its own way.", .min = 0})
            .describe("events[].kill", {.doc = "Whether the particle dies."});
        if (!flat) {
            type.describe("attractors",
                          {.doc = "How much GPUParticlesAttractor3Ds push the particles; 0 for "
                                  "not at all."})
                .describe("depth_thickness",
                          {.doc = "How far, in meters, behind what the camera sees a particle "
                                  "still collides with it.",
                           .min = 0});
        }
    };
    describe_simulation(
        registry.add<ParticleSimulation3D>().set_doc(
            "Simulation stages over the entity's Emitter3D, after Niagara's: flocking by "
            "neighbors found along a Morton curve, curl noise, drag, speed limits, collision with "
            "GPUParticlesCollision3Ds or what the camera sees, attributes and events. Beside a "
            "GpuEmitter3D, its flocking, curl noise, drag and speed limits run on the device "
            "after each step."),
        false);
    describe_simulation(
        registry.add<ParticleSimulation2D>().set_doc(
            "Simulation stages over the entity's Emitter2D, after Niagara's: flocking by "
            "neighbors found along a Morton curve, curl noise, drag, speed limits, collision with "
            "occluders, attributes and events."),
        true);
    registry.add<StreamedScene3D>()
        .set_doc("A part of a large world kept in a scene file of its own, loaded as the entity "
                 "\"<id>_scene\" under this one while a StreamingSource3D is within load_radius "
                 "of its box, and unloaded when every source is farther than load_radius plus "
                 "unload_margin, as Unreal's World Partition streams cells.")
        .describe("scene", {.doc = "Project path of the .scene.json file it loads, which names "
                                   "its root."})
        .describe("size", {.doc = "Meters the box it covers measures along the world's axes, "
                                  "centered on the entity; 0 is a point.",
                           .min = 0})
        .describe("load_radius",
                  {.doc = "Meters from a source to the box at which it loads.", .min = 0})
        .describe("unload_margin", {.doc = "Meters past load_radius every source must be before "
                                           "it unloads, so a source on the edge doesn't load and "
                                           "unload it each tick.",
                                    .min = 0});
    registry.add<StreamingSource3D>()
        .set_doc("Streams in the StreamedScene3Ds near its entity's global position, as Unreal's "
                 "streaming sources: a player or a camera.")
        .describe("enabled", {.doc = "false stops it streaming anything in."});
    registry.add<WindSource3D>()
        .set_doc("Blows wind along its entity's global -Z, or out from it with point_wind, as "
                 "Unreal's WindDirectionalSource: gusts sweep along with the wind and turbulence "
                 "wanders across it. Spatial shaders read the wind at their node as WIND, "
                 "SoftBody3Ds feel it by drag_coefficient and 3D particles by wind_influence; "
                 "wind.sample measures it.")
        .describe("enabled", {.doc = "false stops it blowing."})
        .describe("point_wind", {.doc = "Blows out from the entity in every direction, dying "
                                        "away to nothing at radius."})
        .describe("strength", {.doc = "Meters per second it blows between gusts.", .min = 0})
        .describe("min_gust_amount", {.doc = "The least share of strength a gust adds.", .min = 0})
        .describe("max_gust_amount", {.doc = "The most share of strength a gust adds.", .min = 0})
        .describe("gust_frequency",
                  {.doc = "Gusts a second passing any point; 0 holds the gusts still.", .min = 0})
        .describe("turbulence",
                  {.doc = "Share of strength the wind wanders across its direction.", .min = 0})
        .describe("radius",
                  {.doc = "Meters from the entity at which point wind has died away.", .min = 0});
    registry.add<WindSource2D>()
        .set_doc("Blows wind along its entity's global x axis, or out from it with point_wind, "
                 "as WindSource3D does in 3D. Canvas shaders read the wind at their node as "
                 "WIND and Emitter2D feel it by wind_influence; wind.sample measures it.")
        .describe("enabled", {.doc = "false stops it blowing."})
        .describe("point_wind", {.doc = "Blows out from the entity in every direction, dying "
                                        "away to nothing at radius."})
        .describe("strength", {.doc = "Pixels per second it blows between gusts.", .min = 0})
        .describe("min_gust_amount", {.doc = "The least share of strength a gust adds.", .min = 0})
        .describe("max_gust_amount", {.doc = "The most share of strength a gust adds.", .min = 0})
        .describe("gust_frequency",
                  {.doc = "Gusts a second passing any point; 0 holds the gusts still.", .min = 0})
        .describe("turbulence",
                  {.doc = "Share of strength the wind wanders across its direction.", .min = 0})
        .describe("radius",
                  {.doc = "Pixels from the entity at which point wind has died away.", .min = 0});

    const std::vector<std::string> types{"radial_force",
                                         "directional_force",
                                         "radial_velocity",
                                         "directional_velocity",
                                         "noise_force",
                                         "strain",
                                         "anchor",
                                         "kill",
                                         "sleep"};
    const FieldMeta type{.doc = "What it does: radial_force and directional_force push, "
                                "radial_velocity and directional_velocity set velocities, "
                                "noise_force shakes, strain breaks Destructible3Ds, anchor holds "
                                "rigid bodies still, kill removes them and sleep puts slow ones "
                                "to sleep.",
                         .choices = types};
    const FieldMeta falloff{.doc = "How it weakens toward the edge of its shape: \"none\", "
                                   "\"linear\" or \"squared\".",
                            .choices = {"none", "linear", "squared"}};
    const FieldMeta field_mask{.doc = "The collision layers of the bodies it acts on."};
    const FieldMeta noise_frequency{.doc = "noise_force: times a second its push turns.", .min = 0};
    registry.add<PhysicsField3D>()
        .set_doc("Acts on every body in its reach at once, as Unreal's Chaos Fields: rigid "
                 "bodies, ragdolls' bones, soft bodies and Emitter3D. Directional types act "
                 "along its entity's global -Z.")
        .describe("enabled", {.doc = "false stops it acting."})
        .describe("type", type)
        .describe("magnitude", {.doc = "Newtons for forces, meters per second for velocities, "
                                       "kilogram-meters per second of impact for strain, the "
                                       "speed in meters per second below which sleep puts "
                                       "bodies to sleep."})
        .describe("shape", {.doc = "Where it reaches: a sphere of radius, a box of size, below "
                                   "its xz plane, or everywhere.",
                            .choices = {"sphere", "box", "plane", "everywhere"}})
        .describe("radius", {.doc = "Meters: a sphere's radius, or how far below a plane its "
                                    "falloff reaches full strength.",
                             .min = 0})
        .describe("size", {.doc = "A box's size in its entity's space, as [x, y, z].", .min = 0})
        .describe("falloff", falloff)
        .describe("collision_mask", field_mask)
        .describe("noise_frequency", noise_frequency)
        .describe("particles", {.doc = "Forces also push Emitter3D."});
    registry.add<PhysicsField2D>()
        .set_doc("PhysicsField3D in a 2D world: acts on RigidBody2Ds and Emitter2D, "
                 "directional types along its entity's global x axis. Strain does nothing in "
                 "2D yet.")
        .describe("enabled", {.doc = "false stops it acting."})
        .describe("type", type)
        .describe("magnitude", {.doc = "Kilogram-pixels per second squared for forces, pixels "
                                       "per second for velocities, the speed in pixels per "
                                       "second below which sleep puts bodies to sleep."})
        .describe("shape", {.doc = "Where it reaches: a circle of radius, a box of size, below "
                                   "its x axis (down the screen), or everywhere.",
                            .choices = {"sphere", "box", "plane", "everywhere"}})
        .describe("radius", {.doc = "Pixels: a circle's radius, or how far below a plane its "
                                    "falloff reaches full strength.",
                             .min = 0})
        .describe("size", {.doc = "A box's size in its entity's space, as [x, y].", .min = 0})
        .describe("falloff", falloff)
        .describe("collision_mask", field_mask)
        .describe("noise_frequency", noise_frequency)
        .describe("particles", {.doc = "Forces also push Emitter2D."});
}

// The skeleton modifiers: TwoBoneIK3D, FabrikIK3D, CcdIK3D, JacobianIK3D, BoneLookAt3D and
// BoneCopy3D.
void register_ik_components(ComponentRegistry& registry) {
    const FieldMeta active{.doc = "Whether it turns bones."};
    const FieldMeta influence{
        .doc = "How far its result replaces the pose: 0 not at all, 1 fully.", .min = 0, .max = 1};
    const FieldMeta mutable_bone_axes{
        .doc = "Follows bones whose children the pose moves, rather than their rest."};
    const std::string axes = R"("plus_x", "minus_x", "plus_y", "minus_y", "plus_z" or "minus_z")";
    const std::string directions = R"("from_parent", )" + axes;
    const std::string end = "end_bone; extend_end_bone reaches past it end_bone_length meters "
                            "along end_bone_direction (" +
                            directions + ")";
    const std::string chain_doc =
        "One chain each: root_bone, the bone it turns from, to " + end +
        "; target, the entity it reaches for; and joints, bone name -> {rotation_axis (\"all\", "
        "\"x\", \"y\", \"z\" or \"custom\" with rotation_axis_vector), limitation (\"\" or "
        "\"cone\": limitation_angle radians around limitation_rotation_offset, with "
        "limitation_right_axis and limitation_right_axis_vector as pole_direction)}.";
    const FieldMeta chain_settings{.doc = chain_doc};
    const FieldMeta max_iterations{.doc = "Most solver steps a tick.", .min = 0};
    const FieldMeta min_distance{.doc = "Meters from the target at which it stops.", .min = 0};
    const FieldMeta angular_delta_limit{.doc = "Most radians a joint turns in one step.", .min = 0};
    const FieldMeta deterministic{.doc = "Solves from the pose each time rather than carrying its "
                                         "chain from tick to tick."};

    const FieldMeta end_bone_direction{
        .doc = "The way end_bone_length reaches from the end bone: " + directions + "."};
    const FieldMeta end_bone_length{.doc = "Meters past the end bone it reaches with, with "
                                           "extend_end_bone."};
    const FieldMeta extend_end_bone{.doc = "Reaches with a point end_bone_length past the end "
                                           "bone."};
    const FieldMeta target{.doc = "ID of the entity it reaches for."};
    ComponentType& two_bone = registry.add<TwoBoneIK3D>();
    two_bone
        .set_doc("Bends two bones of the model the entity (or its Transform3D parent) draws so the "
                 "end reaches a target, toward a pole.")
        .describe("settings",
                  {.doc = "One limb each: root_bone, middle_bone and " + end +
                          "; use_virtual_end reaches with that point; target and pole, the "
                          "entities it reaches for and bends toward; pole_direction, the "
                          "middle bone's axis that points at the pole (\"none\" or one of " +
                          axes + ", or \"custom\" with pole_direction_vector)."})
        .describe("active", active)
        .describe("influence", influence)
        .describe("mutable_bone_axes", mutable_bone_axes);
    describe_members(
        two_bone, "settings[]",
        {{"root_bone", {.doc = "The limb's first bone, which turns toward the target."}},
         {"middle_bone", {.doc = "The bone that bends, as an elbow or a knee."}},
         {"end_bone", {.doc = "The bone that reaches the target."}},
         {"end_bone_direction", end_bone_direction},
         {"end_bone_length", end_bone_length},
         {"extend_end_bone", extend_end_bone},
         {"use_virtual_end",
          {.doc = "Reaches with the point past the end bone rather than the "
                  "end bone, making it the middle bone's child."}},
         {"target", target},
         {"pole", {.doc = "ID of the entity the middle bone bends toward."}},
         {"pole_direction",
          {.doc = "The middle bone's axis that points at the pole: \"none\", " + axes +
                  ", or \"custom\" (pole_direction_vector)."}},
         {"pole_direction_vector", {.doc = "The custom pole_direction, in the bone's space."}}});
    const auto chain = [&](ComponentType& added, const std::string& doc) {
        added.set_doc(doc)
            .describe("settings", chain_settings)
            .describe("active", active)
            .describe("influence", influence)
            .describe("mutable_bone_axes", mutable_bone_axes)
            .describe("max_iterations", max_iterations)
            .describe("min_distance", min_distance)
            .describe("angular_delta_limit", angular_delta_limit)
            .describe("deterministic", deterministic);
        describe_members(added, "settings[]",
                         {{"root_bone", {.doc = "The chain's first bone, which it turns from."}},
                          {"end_bone", {.doc = "The chain's last bone, which reaches the target."}},
                          {"end_bone_direction", end_bone_direction},
                          {"end_bone_length", end_bone_length},
                          {"extend_end_bone", extend_end_bone},
                          {"target", target},
                          {"joints",
                           {.doc = "How each bone of the chain may turn, by bone name; bones left "
                                   "out turn every way."}}});
        describe_members(
            added, "settings[].joints{}",
            {{"rotation_axis",
              {.doc = "The axes it turns about: \"all\", \"x\", \"y\", "
                      "\"z\" or \"custom\" (rotation_axis_vector), in the "
                      "bone's space."}},
             {"rotation_axis_vector", {.doc = "The custom rotation_axis."}},
             {"limitation",
              {.doc = "\"\" for none, or \"cone\": it turns within "
                      "limitation_angle of the cone's axis."}},
             {"limitation_angle", {.doc = "The cone's half angle, in radians."}},
             {"limitation_rotation_offset",
              {.doc = "The cone turned by radians about each "
                      "axis, as Transform3D's rotation."}},
             {"limitation_right_axis",
              {.doc = "Which way is right in the cone's space: "
                      "\"none\", " +
                      axes + ", or \"custom\" (limitation_right_axis_vector)."}},
             {"limitation_right_axis_vector", {.doc = "The custom limitation_right_axis."}}});
    };
    chain(registry.add<FabrikIK3D>(),
          "Turns a chain of bones so its end reaches a target by forward and backward reaching.");
    chain(registry.add<CcdIK3D>(),
          "Turns a chain of bones so its end reaches a target, one joint at a time from the end.");
    chain(registry.add<JacobianIK3D>(),
          "Turns a chain of bones so its end reaches a target by the Jacobian transpose.");

    const std::string limit = " in radians";
    registry.add<BoneLookAt3D>()
        .set_doc("Turns one bone of the model the entity (or its Transform3D parent) draws so its "
                 "forward_axis points at a target: eyes, a head or a turret.")
        .describe("bone", {.doc = "The bone it turns."})
        .describe("target", {.doc = "ID of the entity it looks at."})
        .describe("forward_axis",
                  {.doc = "The bone's axis that points at the target: " + axes + "."})
        .describe("primary_rotation_axis",
                  {.doc = R"(The bone's axis it turns about first: "x", "y" or "z".)"})
        .describe("use_secondary_rotation",
                  {.doc = "Also turns about the axis across the forward and primary axes."})
        .describe("relative", {.doc = "Turns from the bone's pose; false: from its rest."})
        .describe("origin_from", {.doc = "Where it looks from: \"self\" (the bone), "
                                         "\"specific_bone\" (origin_bone) or \"external_node\" "
                                         "(origin_entity)."})
        .describe("origin_bone", {.doc = "The bone it looks from, for \"specific_bone\"."})
        .describe("origin_entity",
                  {.doc = "ID of the entity it looks from, for \"external_node\"."})
        .describe("origin_offset", {.doc = "Moves the place it looks from, in its space."})
        .describe("origin_safe_margin",
                  {.doc = "How near an axis the target may pass before the turn eases over "
                          "duration instead of flipping.",
                   .min = 0})
        .describe("duration", {.doc = "Seconds it takes to turn when the target crosses an axis "
                                      "or the limits; 0 turns at once.",
                               .min = 0})
        .describe(
            "transition_type",
            {.doc =
                 "How that turn eases: \"linear\", \"sine\", \"quint\", \"quart\", \"quad\", "
                 "\"expo\", \"elastic\", \"cubic\", \"circ\", \"bounce\", \"back\" or \"spring\"."})
        .describe("ease_type", {.doc = R"("in", "out", "in_out" or "out_in".)"})
        .describe("use_angle_limitation", {.doc = "Holds each turn within its limit angles."})
        .describe("symmetry_limitation",
                  {.doc = "Each axis has one limit (limit_angle, across both ways); false: a "
                          "positive and a negative one."})
        .describe("primary_limit_angle",
                  {.doc = "The primary turn's whole range" + limit + ".", .min = 0})
        .describe("primary_damp_threshold",
                  {.doc = "Share of the limit past which the turn eases into it; 1 for none.",
                   .min = 0,
                   .max = 1})
        .describe("primary_positive_limit_angle",
                  {.doc = "The primary turn's positive limit" + limit + ".", .min = 0})
        .describe("primary_positive_damp_threshold",
                  {.doc = "The positive limit's damp threshold.", .min = 0, .max = 1})
        .describe("primary_negative_limit_angle",
                  {.doc = "The primary turn's negative limit" + limit + ".", .min = 0})
        .describe("primary_negative_damp_threshold",
                  {.doc = "The negative limit's damp threshold.", .min = 0, .max = 1})
        .describe("secondary_limit_angle",
                  {.doc = "The secondary turn's whole range" + limit + ".", .min = 0})
        .describe("secondary_damp_threshold",
                  {.doc = "Share of the limit past which the turn eases into it; 1 for none.",
                   .min = 0,
                   .max = 1})
        .describe("secondary_positive_limit_angle",
                  {.doc = "The secondary turn's positive limit" + limit + ".", .min = 0})
        .describe("secondary_positive_damp_threshold",
                  {.doc = "The positive limit's damp threshold.", .min = 0, .max = 1})
        .describe("secondary_negative_limit_angle",
                  {.doc = "The secondary turn's negative limit" + limit + ".", .min = 0})
        .describe("secondary_negative_damp_threshold",
                  {.doc = "The negative limit's damp threshold.", .min = 0, .max = 1})
        .describe("influence", influence)
        .describe("active", active);

    ComponentType& copy = registry.add<BoneCopy3D>();
    copy.set_doc("Copies bones' transforms onto other bones of the model the entity (or its "
                 "Transform3D parent) draws: twist bones taking a share of a hand's roll, an "
                 "eyelid following its eye.")
        .describe("settings", {.doc = "One bone it moves each, in order."})
        .describe("influence", influence)
        .describe("active", active);
    describe_members(
        copy, "settings[]",
        {{"amount", {.doc = "How much of the copy it takes: 0 none, 1 all.", .min = 0, .max = 1}},
         {"apply_bone", {.doc = "The bone it moves."}},
         {"reference_type",
          {.doc = R"(What it copies: "bone" (reference_bone) or "node" (reference_node).)"}},
         {"reference_bone", {.doc = "The bone it copies the pose of."}},
         {"reference_node", {.doc = "ID of the entity it copies the place of."}},
         {"copy_position", {.doc = "Copies the position."}},
         {"copy_rotation", {.doc = "Copies the rotation."}},
         {"copy_scale", {.doc = "Copies the scale."}},
         {"axis_x_enabled",
          {.doc = "Copies along and about x; a rotation with only one axis enabled is its roll "
                  "about it."}},
         {"axis_y_enabled", {.doc = "Copies along and about y."}},
         {"axis_z_enabled", {.doc = "Copies along and about z."}},
         {"axis_x_inverted", {.doc = "Turns the copy about x the other way."}},
         {"axis_y_inverted", {.doc = "Turns the copy about y the other way."}},
         {"axis_z_inverted", {.doc = "Turns the copy about z the other way."}},
         {"relative",
          {.doc = "Copies how far the reference is from its rest onto apply_bone's rest; false: "
                  "copies the pose itself. A node reference is never relative."}},
         {"additive", {.doc = "Adds the copy to apply_bone's pose."}}});

    registry.add<BoneSocket3D>()
        .set_doc("Puts the entity where a bone of a model is posed each tick, after animations and "
                 "skeleton modifiers, so its Transform3D children move with the bone.")
        .describe("bone_name", {.doc = "The bone (or other node) of the model it follows."})
        .describe("skeleton_entity",
                  {.doc = "The entity drawing the model it follows; none for its Transform3D "
                          "parent."});
}

// The navigation components: NavArea, NavLink, NavAgent and NavObstacle.
void register_navigation_components(ComponentRegistry& registry) {
    const FieldMeta enabled{.doc = "Whether paths can go through it."};
    const FieldMeta use_edge_connections{
        .doc = "Joins its edges to other regions' edges within the map's edge_connection_margin."};
    const FieldMeta layers{.doc = "The navigation layers it is on, as bits; a path uses it when "
                                  "its navigation_layers share one.",
                           .min = 0,
                           .max = 4294967295.0};
    const FieldMeta enter_cost{.doc = "Added to a path's cost where it enters from elsewhere.",
                               .min = 0};
    const FieldMeta travel_cost{.doc = "Multiplies the cost of each unit of distance in it.",
                                .min = 0};
    const FieldMeta bidirectional{.doc = "Paths can go both ways; false: only start to end."};
    const auto region = [&](ComponentType& added, const std::string& doc, std::string_view mesh,
                            const std::string& mesh_doc) {
        added.set_doc(doc)
            .describe(mesh, {.doc = mesh_doc})
            .describe("enabled", enabled)
            .describe("use_edge_connections", use_edge_connections)
            .describe("navigation_layers", layers)
            .describe("enter_cost", enter_cost)
            .describe("travel_cost", travel_cost);
    };
    region(registry.add<NavArea2D>(),
           "Places a navigation polygon on the 2D map at the entity's Transform2D. Regions join "
           "where their edges meet.",
           "navmesh", "The .navmesh2d.json file.");
    region(registry.add<NavArea3D>(),
           "Places a navigation mesh on the 3D map at the entity's Transform3D. Regions join where "
           "their edges meet.",
           "navmesh", "The .navmesh.json file.");
    const auto link = [&](ComponentType& added, const std::string& doc, const std::string& unit) {
        added.set_doc(doc)
            .describe("enabled", enabled)
            .describe("bidirectional", bidirectional)
            .describe("navigation_layers", layers)
            .describe("start_position", {.doc = "One end, in the entity's space, as " + unit +
                                                "; it joins the closest region within the map's "
                                                "link_connection_radius."})
            .describe("end_position", {.doc = "The other end, as " + unit + "."})
            .describe("enter_cost", enter_cost)
            .describe("travel_cost", travel_cost);
    };
    link(registry.add<NavLink2D>(),
         "A way between two places on the 2D map that regions don't join, such as a jump.",
         "[x, y] pixels");
    link(registry.add<NavLink3D>(),
         "A way between two places on the 3D map that regions don't join, such as a ladder.",
         "[x, y, z] meters");
    const FieldMeta postprocessing{
        .doc = "How the path's points are placed: corridorfunnel pulls it tight around corners, "
               "edgecentered puts a point at the middle of each edge it crosses, none at each "
               "crossing.",
        .choices = {"corridorfunnel", "edgecentered", "none"}};
    const FieldMeta simplify_path{.doc = "Leaves out points within simplify_epsilon of the line."};
    const FieldMeta simplify_epsilon{.doc = "How far off the line a point can be left out.",
                                     .min = 0};
    const FieldMeta max_length{.doc = "Cuts the path off at this length; 0 keeps it all.",
                               .min = 0};
    const FieldMeta max_radius{
        .doc = "Cuts the path off where it leaves this distance from its start; 0 keeps it all.",
        .min = 0};
    const FieldMeta max_polygons{
        .doc = "Most polygons the search looks at before taking the closest it found; 0: all.",
        .min = 0};
    const FieldMeta max_distance{.doc = "How far from the start the search looks; 0: everywhere.",
                                 .min = 0};
    const auto agent = [&](ComponentType& added, const std::string& doc,
                           const std::string& unit) -> ComponentType& {
        return added.set_doc(doc)
            .describe("target_position",
                      {.doc = "Where it goes, as " + unit + "; setting it asks for a path."})
            .describe("path_desired_distance",
                      {.doc = "How near a path point counts as reaching it.", .min = 0})
            .describe("target_desired_distance",
                      {.doc = "How near target_position counts as reaching it.", .min = 0})
            .describe(
                "path_max_distance",
                {.doc = "How far off its path it can be before the path is found again.", .min = 0})
            .describe("navigation_layers", layers)
            .describe("path_postprocessing", postprocessing)
            .describe("simplify_path", simplify_path)
            .describe("simplify_epsilon", simplify_epsilon)
            .describe("path_return_max_length", max_length)
            .describe("path_return_max_radius", max_radius)
            .describe("path_search_max_polygons", max_polygons)
            .describe("path_search_max_distance", max_distance);
    };
    const FieldMeta avoidance_layers{.doc = "The avoidance layers it is on, as bits; agents "
                                            "whose avoidance_mask shares one avoid it.",
                                     .min = 0,
                                     .max = 4294967295.0};
    const FieldMeta avoidance_enabled{
        .doc = "Turns velocity into a safe velocity each tick, emitted as velocity_computed."};
    const auto avoidance = [&](ComponentType& added, const std::string& unit) -> ComponentType& {
        return added.describe("avoidance_enabled", avoidance_enabled)
            .describe("velocity", {.doc = "The velocity gameplay code wants it to move at, in " +
                                          unit + " a second, while it follows a path."})
            .describe("radius", {.doc = "How far it keeps from others.", .min = 0})
            .describe("neighbor_distance",
                      {.doc = "How far it looks for agents to avoid.", .min = 0})
            .describe("max_neighbors", {.doc = "How many agents it avoids at most.", .min = 0})
            .describe("time_horizon_agents",
                      {.doc = "How many seconds ahead it avoids other agents.", .min = 0})
            .describe("time_horizon_obstacles",
                      {.doc = "How many seconds ahead it avoids obstacles' outlines.", .min = 0})
            .describe("max_speed",
                      {.doc = "The fastest its safe velocity can be, in " + unit + " a second.",
                       .min = 0})
            .describe("avoidance_layers", avoidance_layers)
            .describe("avoidance_mask", {.doc = "The avoidance layers of the agents and "
                                                "obstacles it avoids, as bits.",
                                         .min = 0,
                                         .max = 4294967295.0})
            .describe("avoidance_priority",
                      {.doc = "From 0 to 1: it leaves agents of a higher priority alone, so "
                              "they don't make way for it.",
                       .min = 0,
                       .max = 1});
    };
    avoidance(
        agent(registry.add<NavAgent2D>(),
              "Finds a path on the 2D map from the entity's Transform2D to target_position and "
              "follows how far along it the entity is. Gameplay code moves the entity toward "
              "navigation::next_path_position; it emits path_changed, waypoint_reached, "
              "link_reached, target_reached and navigation_finished events. With "
              "avoidance_enabled, it emits velocity_computed with a safe velocity near velocity.",
              "[x, y] pixels"),
        "pixels");
    avoidance(
        agent(registry.add<NavAgent3D>(),
              "Finds a path on the 3D map from the entity's Transform3D to target_position and "
              "follows how far along it the entity is. Gameplay code moves the entity toward "
              "navigation::next_path_position; it emits path_changed, waypoint_reached, "
              "link_reached, target_reached and navigation_finished events. With "
              "avoidance_enabled, it emits velocity_computed with a safe velocity near velocity.",
              "[x, y, z] meters"),
        "meters")
        .describe("path_height_offset",
                  {.doc = "How far the entity's origin is above the navigation mesh."})
        .describe("height", {.doc = "How tall it is, for avoiding agents and obstacles above or "
                                    "below it.",
                             .min = 0})
        .describe("use_3d_avoidance",
                  {.doc = "Avoids in every direction, only agents and obstacles' spheres that "
                          "use it too; false: on the ground, by height."})
        .describe("keep_y_velocity",
                  {.doc = "Without use_3d_avoidance, the safe velocity keeps velocity's y."});

    const auto obstacle = [&](ComponentType& added, const std::string& doc,
                              const std::string& unit) -> ComponentType& {
        return added.set_doc(doc)
            .describe("radius", {.doc = "The radius of the circle agents avoid; 0: none, though "
                                        "they still keep from its center.",
                                 .min = 0})
            .describe("vertices",
                      {.doc = "An outline agents keep out of, in the entity's space, as " + unit +
                              "; wound the other way they keep in."})
            .describe("avoidance_enabled", {.doc = "Whether agents avoid it."})
            .describe("velocity",
                      {.doc = "How fast its circle moves, so agents can see where it is going."})
            .describe("avoidance_layers", avoidance_layers)
            .describe("affect_navigation_mesh",
                      {.doc = "navigation.bake takes it out of the regions it is under."})
            .describe("carve_navigation_mesh",
                      {.doc = "The bake takes it out exactly as it is, not shrunk around by the "
                              "agent_radius."});
    };
    obstacle(registry.add<NavObstacle2D>(),
             "Something agents keep clear of on the 2D map, at the entity's Transform2D: a moving "
             "circle and an outline.",
             "[x, y] pixels");
    obstacle(
        registry.add<NavObstacle3D>(),
        "Something agents keep clear of on the 3D map, at the entity's Transform3D: a moving "
        "circle and an outline on the ground that reaches height up. Only its turn about y counts.",
        "[x, y, z] meters (y is not used)")
        .describe("height", {.doc = "How far up from the entity it reaches.", .min = 0})
        .describe("use_3d_avoidance",
                  {.doc = "Its circle is a sphere, avoided by agents with use_3d_avoidance."});

    registry.add<NpcAgent>()
        .set_doc("An NPC that plans, as F.E.A.R.'s goal-oriented action planning: its .npc.json "
                 "brain names facts, goals and actions, and the npc system pursues the first goal "
                 "by priority whose when conditions hold, running the cheapest chain of actions "
                 "that reaches it. It emits npc_goal_changed, npc_action_started and "
                 "npc_action_finished; gameplay code sets facts as the world changes.")
        .describe("brain", {.doc = "Project path of a .npc.json file."})
        .describe("facts", {.doc = "Fact values that differ from the brain's defaults (false is 0, "
                                   "true 1); actions' effects and gameplay code change them."})
        .describe("facts{}", {.doc = "The fact's value."})
        .describe("goal", {.doc = "The goal it is pursuing, or \"\" when none; set by the system."})
        .describe("plan", {.doc = "The actions left to reach its goal, the running one first; set "
                                  "by the system."})
        .describe("plan[]", {.doc = "An action's name."})
        .describe("action_time", {.doc = "Seconds the running action has run.", .min = 0})
        .describe("think_interval",
                  {.doc = "Seconds between choosing a goal again; it also thinks when its plan "
                          "ends or stops working.",
                   .min = 0})
        .describe("think_in",
                  {.doc = "Seconds until it thinks again; 0 thinks at the next tick.", .min = 0})
        .describe("speed", {.doc = "How fast go_to actions walk, in meters (2D: pixels) a second.",
                            .min = 0})
        .describe("arrive_distance",
                  {.doc = "How near a go_to action's target counts as there, in meters (2D: "
                          "pixels).",
                   .min = 0})
        .describe("waypoint", {.doc = "The point of its route a follow_route action walks to "
                                      "next; set by the system.",
                               .min = 0})
        .describe("story", {.doc = "The entity whose QuestLog its story.<name> facts are; null is "
                                   "the first QuestLog in the world."})
        .describe("enabled", {.doc = "Whether it thinks and acts."});

    registry.add<Perceiver>()
        .set_doc("An NPC's senses, after Unreal's AI Perception: it sees PerceptionSources in "
                 "front of it (-z in 3D, +x in 2D) within its sight unless a physics body is in "
                 "the way, and hears noises within reach. Its NpcAgent's brain gets the facts sees "
                 "and hears, and go_to \"$seen\" and \"$heard\" walk to what it senses. The "
                 "perception system emits perception_seen, perception_lost and perception_heard.")
        .describe("sight_radius",
                  {.doc = "How far it notices what it sees, in meters (2D: pixels).", .min = 0})
        .describe(
            "lose_sight_radius",
            {.doc = "How far it keeps seeing what it noticed; at least sight_radius.", .min = 0})
        .describe("sight_angle",
                  {.doc = "Degrees either side of forward it sees; 180 sees all round.",
                   .min = 0,
                   .max = 180})
        .describe("eye_height", {.doc = "In 3D, how far above its origin its eyes are."})
        .describe("line_of_sight",
                  {.doc = "Whether physics bodies in between hide what is behind them."})
        .describe("hearing_range",
                  {.doc = "How far it hears a noise of loudness 1; louder ones further.", .min = 0})
        .describe("memory", {.doc = "Seconds it remembers what it no longer senses.", .min = 0})
        .describe("groups", {.doc = "The PerceptionSource groups it notices; empty notices every "
                                    "group."})
        .describe("groups[]", {.doc = "A group's name."})
        .describe("known", {.doc = "What it senses now or remembers, most recent first; set by "
                                   "the system."})
        .describe("known[].entity", {.doc = "What it sensed; null for a noise nothing made."})
        .describe("known[].sense", {.doc = "How it sensed it.", .choices = {"sight", "hearing"}})
        .describe("known[].group", {.doc = "The source's group, or the noise's."})
        .describe("known[].position", {.doc = "Where it was sensed last; (x, y, 0) in 2D."})
        .describe("known[].age",
                  {.doc = "Seconds since it was last sensed; 0 while it is.", .min = 0})
        .describe("known[].strength", {.doc = "1 for a sight; a noise's loudness.", .min = 0})
        .describe("enabled", {.doc = "Whether it senses anything."});
    registry.add<PerceptionSource>()
        .set_doc("Something Perceivers can see, such as the player; noises it makes carry its "
                 "group.")
        .describe("group", {.doc = "Such as \"player\"; Perceivers' groups pick by it."})
        .describe("visible", {.doc = "Whether it can be seen; its noises are heard either way."})
        .describe("height", {.doc = "In 3D, how far above its origin perceivers look at it."});

    registry.add<Crowd3D>()
        .set_doc("Many lightweight agents walking at once, as Unreal's Mass: numbers the crowds "
                 "system moves rather than entities, each walking to a goal (one of goals, or a "
                 "random place in its box) along the navigation map's paths, keeping apart from "
                 "those near it. Near the viewer they move every tick, farther every 4th or 16th, "
                 "and past the cull distance they aren't drawn. A ModelInstances3D on the entity "
                 "draws them. crowd.get reports on them. Places are in the entity's space.")
        .describe("count", {.doc = "How many agents.", .min = 0, .max = 100000})
        .describe("seed", {.doc = "Picks where they start, their speeds and their goals."})
        .describe("extents", {.doc = "Half sizes of the box around the origin they start and "
                                     "wander in."})
        .describe("goals", {.doc = "Places they walk between, each picking the next at random "
                                   "when it arrives; empty: random places in the box."})
        .describe("speed", {.doc = "Meters a second.", .min = 0})
        .describe("speed_variation",
                  {.doc = "The share each agent's speed differs, either way.", .min = 0, .max = 1})
        .describe("radius", {.doc = "Each agent's radius.", .min = 0})
        .describe(
            "separation",
            {.doc = "How hard they steer apart from those near them; 0 not at all.", .min = 0})
        .describe("arrive_distance", {.doc = "How near a goal counts as there.", .min = 0})
        .describe("use_navigation",
                  {.doc = "Whether they walk the navigation map's paths, where there is one."})
        .describe("navigation_layers", {.doc = "The navigation layers their paths use."})
        .describe("lod_distances",
                  {.doc = "Near, far and cull distances from the viewer: nearer than near they "
                          "move every tick, then every 4th, past far every 16th, and past cull "
                          "they aren't drawn."})
        .describe("viewer", {.doc = "The entity whose distance sets how often each moves; null: "
                                    "the current Camera3D, and with none every agent is near."})
        .describe("agents", {.doc = "11 numbers an agent: position x, y, z, velocity x, z, goal "
                                    "x, y, z and the next corner of its path x, y, z; set by the "
                                    "system."})
        .describe("arrived", {.doc = "Goals reached in all; set by the system.", .min = 0})
        .describe("enabled", {.doc = "Whether they move."});

    registry.add<QuestLog>()
        .set_doc("The story's facts and the quests started, usually on the player. Each tick the "
                 "quests system starts waiting .quest.json quests whose start_when holds, meets "
                 "objectives, applies rewards and moves stages on, emitting quest_started, "
                 "quest_objective_done, quest_stage_changed and quest_finished. Dialogue changes "
                 "its facts, and NPC brains read and change them as story.<name> facts.")
        .describe("quests", {.doc = "Each quest started or waiting, by .quest.json path."})
        .describe("quests{}.state",
                  {.doc = "Where it is: waiting to start, active, succeeded or failed.",
                   .choices = {"waiting", "active", "succeeded", "failed"}})
        .describe("quests{}.stage", {.doc = "The stage it is at; \"\" while it waits."})
        .describe("quests{}.reached", {.doc = "The stages reached, in order, for the journal."})
        .describe("quests{}.reached[]", {.doc = "A stage's id."})
        .describe("quests{}.done", {.doc = "The current stage's objectives met, by id."})
        .describe("quests{}.done[]", {.doc = "An objective's id."})
        .describe("facts", {.doc = "The story's facts by name (false is 0, true 1); one that is "
                                   "missing is 0."})
        .describe("facts{}", {.doc = "The fact's value."})
        .describe("enabled", {.doc = "Whether its quests move on."});

    registry.add<Conversation>()
        .set_doc("Where a conversation from a .dialogue.json file is, on the entity hearing it; "
                 "dialogue.start, dialogue.choose and npc::advance_dialogue move it on, emitting "
                 "dialogue_line and dialogue_ended.")
        .describe("dialogue", {.doc = "The .dialogue.json file; \"\" when not talking."})
        .describe("line", {.doc = "The line being said."})
        .describe("speaker", {.doc = "The entity saying it, whose NpcAgent's facts are "
                                     "self.<name>."})
        .describe("said", {.doc = "The lines said so far, in order."})
        .describe("said[]", {.doc = "A line's id."});

    registry.add<AbilitySystem>()
        .set_doc("Attributes, gameplay tags, effects and abilities, as Unreal's Gameplay Ability "
                 "System, from a .abilities.json file: abilities cost attributes, cool down, need "
                 "and are blocked by tags and apply effects, which change attributes at once, for "
                 "a while or every period and grant tags. ability.activate uses an ability, "
                 "ability.apply applies an effect and ability.get shows it all. The abilities "
                 "system emits ability_activated, effect_applied, effect_removed and "
                 "attribute_emptied.")
        .describe("set", {.doc = "The .abilities.json file."})
        .describe("abilities",
                  {.doc = "The set's abilities it may use; empty: every one in the set."})
        .describe("abilities[]", {.doc = "An ability's name."})
        .describe("base", {.doc = "Base values by attribute; missing ones start at the set's. "
                                  "Instant and periodic effects and costs change them."})
        .describe("base{}", {.doc = "The attribute's base value."})
        .describe("tags", {.doc = "Gameplay tags it has of its own, such as \"faction.goblin\"; "
                                  "a tag also matches the tags under it (\"status\" matches "
                                  "\"status.burning\")."})
        .describe("tags[]", {.doc = "A tag."})
        .describe("effects", {.doc = "The effects working on it, oldest first: those with a "
                                     "duration until it runs out, infinite ones until removed."})
        .describe("effects[].set", {.doc = "The .abilities.json file the effect is from."})
        .describe("effects[].effect", {.doc = "Its name in that file."})
        .describe("effects[].remaining",
                  {.doc = "Seconds it has left; below 0, until it is removed."})
        .describe("effects[].period",
                  {.doc = "Seconds to its next tick, for a periodic effect.", .min = 0})
        .describe("effects[].stacks",
                  {.doc = "How many times it is applied, for a stacking effect.", .min = 1})
        .describe("effects[].source", {.doc = "Who applied it; null for no one."})
        .describe("cooldowns", {.doc = "Seconds each ability has left to cool down, by name."})
        .describe("cooldowns{}", {.doc = "Seconds left.", .min = 0})
        .describe("attributes",
                  {.doc = "Each attribute's value now, its base changed by the effects working "
                          "on it and held within its min and max; set by the system."})
        .describe("attributes{}", {.doc = "The attribute's value."})
        .describe("owned", {.doc = "Every tag it has: its own, its effects' and those of "
                                   "attributes at their min; set by the system."})
        .describe("owned[]", {.doc = "A tag."})
        .describe("invalid", {.doc = "Why its set doesn't load, if it doesn't; set by the "
                                     "system."})
        .describe("enabled", {.doc = "Whether its effects tick and its abilities can be used."});
}

} // namespace

// The particles component: Emitter2D. The UI components.
void register_ui_components(ComponentRegistry& registry) {
    const FieldMeta anchor{.doc =
                               "Where the edge is anchored in the parent's rect: 0 at its left or "
                               "top, 1 at its right or bottom, and past them outside 0 to 1."};
    const FieldMeta offset{.doc = "Pixels from the edge's anchor to the edge."};
    const FieldMeta grow{.doc = "Which way it grows when its minimum size is bigger than its "
                                "anchors and offsets make it.",
                         .choices = {"begin", "end", "both"}};
    const FieldMeta size_flags{
        .doc = "How a container sizes it on this axis: fill takes the space it is given, "
               "expand also takes a share of the space left over, and shrink_* keep it at its "
               "minimum size at the start, center or end.",
        .choices = {"fill", "expand_fill", "expand", "shrink_begin", "shrink_center", "shrink_end",
                    "expand_shrink_center", "expand_shrink_end"}};
    const FieldMeta axis_stretch{.doc = "How the middle parts fill the rect: stretched, tiled, or "
                                        "tiled with tiles stretched to fit a whole number.",
                                 .choices = {"stretch", "tile", "tile_fit"}};
    const FieldMeta alignment{.doc = "Where the children go when they don't fill it.",
                              .choices = {"begin", "center", "end"}};
    const FieldMeta focus_neighbor{
        .doc = "The control the ui_left, ui_up, ui_right or ui_down action moves focus to from "
               "this one; null for the closest one that way."};
    registry.add<Widget>()
        .set_doc("A UI element's rect: placed in its parent's rect by anchors and offsets, or in "
                 "the viewport when no Widget lists it in children. Label, ColorFill and the other "
                 "UI components draw in it; they lay out with these defaults when the entity has "
                 "no Widget. A container component places its children by size flags instead of "
                 "their anchors and offsets. Controls draw above the world, or in the ScreenLayer "
                 "that holds them, parents before children.")
        .describe("children",
                  {.doc = "Controls laid out in its rect, drawn over it in this order."})
        .describe("anchor_left", anchor)
        .describe("anchor_top", anchor)
        .describe("anchor_right", anchor)
        .describe("anchor_bottom", anchor)
        .describe("offset_left", offset)
        .describe("offset_top", offset)
        .describe("offset_right", offset)
        .describe("offset_bottom", offset)
        .describe("grow_horizontal", grow)
        .describe("grow_vertical", grow)
        .describe("min_size",
                  {.doc = "Its smallest size, [width, height]; it can be bigger to fit its "
                          "content.",
                   .min = 0})
        .describe("rotation", {.doc = "Radians, around pivot; its children turn with it."})
        .describe("scale", {.doc = "Drawn scaled around pivot; layout doesn't change."})
        .describe("pivot",
                  {.doc = "The point it turns and scales around, from its top-left corner."})
        .describe("visible", {.doc = "Draw it and its children."})
        .describe("clip_children",
                  {.doc = "Cut off its drawing and its children's at its rect; the pointer "
                          "reaches only the part of them inside it."})
        .describe("tint", {.doc = "Tints it and its children, as [r, g, b, a].", .min = 0})
        .describe("own_tint", {.doc = "Tints it only.", .min = 0})
        .describe("top_level",
                  {.doc = "Placed in the viewport instead of its parent's rect, left out by "
                          "containers, with none of its parent's transform, tint, sort_order "
                          "or clip, and drawn after its parent's tree. A hidden parent still "
                          "hides it."})
        .describe("sort_order",
                  {.doc = "Draws over controls with a lower one, added to its parent's.",
                   .min = -4096,
                   .max = 4096})
        .describe("sort_order_relative",
                  {.doc = "Add sort_order to its parent's; false makes it its own."})
        .describe("theme_colors",
                  {.doc = "Theme colors for this control by name, e.g. {\"font_color\": "
                          "[1, 0.8, 0.2, 1]}.",
                   .min = 0})
        .describe("theme_constants",
                  {.doc = "Theme constants by name, e.g. {\"outline_size\": 4}."})
        .describe("theme_fonts",
                  {.doc = "Theme fonts by name: a .ttf, .otf or .font.json file, e.g. "
                          "{\"font\": \"fonts/title.ttf\"}."})
        .describe(
            "theme_font_sizes",
            {.doc = "Theme font sizes by name, e.g. {\"font_size\": 32}.", .min = 1, .max = 1024})
        .describe("theme_icons",
                  {.doc = "Theme icons by name: a PNG, BMP or KTX2 file, a built-in icon such as "
                          "\"builtin:radio_checked\", or \"\" for none, e.g. "
                          "{\"checked\": \"ui/tick.png\"}."})
        .describe("theme_styles",
                  {.doc = "Theme style boxes by name, as in a .theme.json file, e.g. "
                          "{\"panel\": {\"background_color\": [0.1, 0.1, 0.2, 1], "
                          "\"corner_radius\": 8}}."})
        .describe("theme",
                  {.doc = "A .theme.json file whose items it and its children use before the "
                          "project's theme and the default one."})
        .describe("theme_type_variation",
                  {.doc = "A theme type to look its items up in before its own, e.g. "
                          "\"TitleLabel\" with base_type Label."})
        .describe("sizing_horizontal", size_flags)
        .describe("sizing_vertical", size_flags)
        .describe(
            "stretch_ratio",
            {.doc = "Its share of the space expanding children split in a container.", .min = 0})
        .describe("filter",
                  {.doc = "How its textures are sampled when scaled; inherit takes its parent's, "
                          "then the project's.",
                   .choices = {"inherit", "linear", "nearest"}})
        .describe("pointer_mode",
                  {.doc = "Whether clicks and touches stop at it, go on to its parent too (pass) "
                          "or pass it by (ignore); \"\" takes its type's: ignore for Label and "
                          "NineSlice, pass for containers and Picture, stop for the rest.",
                   .choices = {"", "stop", "pass", "ignore"}})
        .describe("tooltip_text",
                  {.doc = "Shown in a box beside the pointer once it rests on the control for "
                          "the project's ui.tooltip_delay_seconds, or on a child without one; \"\" "
                          "for none. Theme types TooltipPanel and TooltipLabel style it."})
        .describe("focus_mode",
                  {.doc = "Whether clicks and the keyboard or gamepad give it focus (all), only "
                          "clicks (click), both only while a screen reader is in use "
                          "(accessibility) or nothing (none); \"\" takes its type's: all for "
                          "buttons, accessibility for MenuButtons and ScrollBars, none for the "
                          "rest.",
                   .choices = {"", "none", "click", "all", "accessibility"}})
        .describe("layout_direction",
                  {.doc = "Which way it lays out; right to left mirrors its anchors, offsets, "
                          "grow directions, its children's order in containers and its text's "
                          "alignment. inherited takes its parent's (at the root, as the "
                          "project's localization.layout_direction "
                          "says); application_locale and system_locale go by how the game's "
                          "and the player's machine's locales write.",
                   .choices = {"inherited", "application_locale", "ltr", "rtl", "system_locale"}})
        .describe("auto_translate_mode",
                  {.doc = "Whether its text (a Label's, a button's, a placeholder, a menu's "
                          "items) shows translated into the game's locale through the "
                          "project's translations: inherit does as its parent, translating at "
                          "the root.",
                   .choices = {"inherit", "always", "disabled"}})
        .describe("tooltip_auto_translate_mode",
                  {.doc = "Whether its tooltip_text shows translated; inherit does as "
                          "auto_translate_mode.",
                   .choices = {"inherit", "always", "disabled"}})
        .describe("focus_left", focus_neighbor)
        .describe("focus_top", focus_neighbor)
        .describe("focus_right", focus_neighbor)
        .describe("focus_bottom", focus_neighbor)
        .describe("focus_next",
                  {.doc = "The control ui_focus_next (Tab) moves focus to; null for the next in "
                          "the tree."})
        .describe("focus_previous",
                  {.doc = "The control ui_focus_prev (Shift+Tab) moves focus to; null for the "
                          "previous in the tree."})
        .describe("accessibility_name",
                  {.doc = "What a screen reader calls it, translated as its text is; a "
                          "button's text, a text field's placeholder or a tooltip stands in "
                          "when it's \"\"."})
        .describe("accessibility_description",
                  {.doc = "What a screen reader says about it after its name."})
        .describe("accessibility_live",
                  {.doc = "Whether a screen reader reads changes to it out: when it's done "
                          "speaking (polite), at once (assertive) or not (off).",
                   .choices = {"off", "polite", "assertive"}})
        .describe("accessibility_controls_nodes",
                  {.doc = "Controls whose content or presence this one changes."})
        .describe("accessibility_described_by_nodes",
                  {.doc = "Controls whose text describes this one."})
        .describe("accessibility_labeled_by_nodes", {.doc = "Controls whose text names this one."})
        .describe("accessibility_flow_to_nodes",
                  {.doc = "The controls a screen reader reads after this one, out of tree "
                          "order."});
    registry.add<DragAndDrop>()
        .set_doc(
            "Lets a control be dragged and take drops, _can_drop_data and _drop_data. Moving the "
            "mouse past the project's ui.drag_threshold with the left button held on it drags "
            "drag_data; letting go over a control whose can_drop takes the data emits drop_data "
            "there (data {\"data\", \"from\", \"position\"}). The control dragged emits drag_begin "
            "and drag_end (data {\"successful\"}); a right click or ui_cancel cancels.")
        .describe("drag_data", {.doc = "What a drag from it carries, any JSON; null: it can't "
                                       "be dragged."})
        .describe("can_drop",
                  {.doc = "What it takes: data matching one of these, where an object needs "
                          "only the members given, e.g. [{\"kind\": \"item\"}]; anything else "
                          "must be equal. Empty takes nothing."})
        .describe("drag_preview", {.doc = "A control with no parent shown at the pointer while "
                                          "a drag from it goes on, even if hidden."});

    const FieldMeta text_direction{
        .doc = "The text's base direction: auto takes its first letter's (right to left for "
               "Arabic or Hebrew), inherited the control's layout_direction.",
        .choices = {"auto", "ltr", "rtl", "inherited"}};
    const FieldMeta language{.doc = "The text's language (BCP 47, such as \"ar\" or "
                                    "\"zh-Hant\"), which picks fallback fonts and the glyphs "
                                    "a font has for it; \"\" for none."};
    registry.add<Label>()
        .set_doc("Text in the control's rect. Theme items: font, font_size, font_color, "
                 "font_outline_color, outline_size, font_shadow_color, shadow_offset_x, "
                 "shadow_offset_y, shadow_outline_size, line_spacing and paragraph_spacing.")
        .describe("text", {.doc = R"(Lines break at "\n".)"})
        .describe("horizontal_alignment",
                  {.doc = "Each line's place across the rect; fill stretches spaces to its "
                          "width, except on a paragraph's last line.",
                   .choices = {"left", "center", "right", "fill"}})
        .describe("vertical_alignment",
                  {.doc = "The lines' place down the rect; fill spreads them over it.",
                   .choices = {"top", "center", "bottom", "fill"}})
        .describe("wrap", {.doc = "Wrap lines to the rect's width: between words, inside words too "
                                  "(word_smart), or anywhere.",
                           .choices = {"off", "arbitrary", "word", "word_smart"}})
        .describe("clip_text", {.doc = "Cut off text outside the rect."})
        .describe("overflow",
                  {.doc = "Cut lines wider than the rect, at a character or word, with or "
                          "without the ellipsis.",
                   .choices = {"no_trimming", "trim_char", "trim_word", "trim_ellipsis",
                               "trim_word_ellipsis"}})
        .describe("ellipsis_char", {.doc = "What a trimmed line ends with."})
        .describe("uppercase", {.doc = "Draw the text in capitals."})
        .describe("lines_skipped", {.doc = "Lines left out from the top.", .min = 0})
        .describe("max_lines_visible", {.doc = "Lines shown at most; -1 for all.", .min = -1})
        .describe(
            "visible_characters",
            {.doc = "Characters shown from the start, for typing effects; -1 for all.", .min = -1})
        .describe("visible_characters_behavior",
                  {.doc = "Lay out only the visible characters, or all of them and hide the "
                          "rest so lines don't move as more show.",
                   .choices = {"chars_before_shaping", "chars_after_shaping"}})
        .describe("text_direction", text_direction)
        .describe("language", language);

    registry.add<ColorFill>()
        .set_doc("Fills the control's rect with one color.")
        .describe("color", {.doc = "As [r, g, b, a] from 0 to 1.", .min = 0, .max = 1});

    registry.add<Panel>().set_doc("Draws the theme's panel style box in the control's rect.");

    registry.add<Picture>()
        .set_doc("Draws a texture in the control's rect.")
        .describe("texture",
                  {.doc = "Project path of a PNG, BMP or KTX2 file; \"\" draws nothing."})
        .describe("expand_mode",
                  {.doc = "Its minimum size: the texture's size, none, or the rect's height as "
                          "its width (fit_width) or its width as its height (fit_height), "
                          "_proportional keeping the texture's aspect.",
                   .choices = {"keep_size", "ignore_size", "fit_width", "fit_width_proportional",
                               "fit_height", "fit_height_proportional"}})
        .describe("stretch_mode",
                  {.doc = "How the texture fills the rect: scaled to it, tiled, at its own size "
                          "(keep), or scaled keeping its aspect to fit inside (keep_aspect) or "
                          "to cover it (keep_aspect_covered).",
                   .choices = {"scale", "tile", "keep", "keep_centered", "keep_aspect",
                               "keep_aspect_centered", "keep_aspect_covered"}})
        .describe("flip_h", {.doc = "Draw it mirrored left to right."})
        .describe("flip_v", {.doc = "Draw it upside down."});

    registry.add<Video>()
        .set_doc("Plays an AV1 video in the control's rect, and its sound on an audio bus. Emits "
                 "finished at the end unless it loops; stopped or paused, it shows the frame at "
                 "stream_position.")
        .describe("stream", {.doc = "Project path of an .ivf, .webm or .mkv file of AV1 video; "
                                    "\"\" plays nothing."})
        .describe("playing", {.doc = "Whether it plays: set it to start from stream_position; "
                                     "the video system clears it at the end."})
        .describe("autoplay", {.doc = "Play from the start once the video system first sees it."})
        .describe("paused", {.doc = "Hold the video where it is."})
        .describe("loop", {.doc = "Start again from the beginning at the end."})
        .describe("expand", {.doc = "Stretch the video to the rect; else it is drawn at its own "
                                    "size, which is the control's minimum size."})
        .describe("speed_scale", {.doc = "How fast it plays: 2 is twice as fast.", .min = 0.0})
        .describe("stream_position", {.doc = "Seconds into the video.", .min = 0.0})
        .describe("volume_db", {.doc = "The sound's volume in decibels."})
        .describe("bus", {.doc = "The audio bus the sound plays on."})
        .describe("audio_track",
                  {.doc = "Which of the video's audio tracks plays, from 0.", .min = 0});

    const FieldMeta patch_margin{.doc = "Pixels of the texture on this side that don't stretch.",
                                 .min = 0};
    registry.add<NineSlice>()
        .set_doc("Draws a texture cut into nine parts in the control's rect: the corners keep "
                 "their size, the sides stretch along and the middle both ways. Its minimum size "
                 "is its margins.")
        .describe("texture",
                  {.doc = "Project path of a PNG, BMP or KTX2 file; \"\" draws nothing."})
        .describe("region",
                  {.doc = "The part of the texture to use, [x, y, width, height] in pixels; a "
                          "zero size uses the whole texture.",
                   .min = 0})
        .describe("border_left", patch_margin)
        .describe("border_top", patch_margin)
        .describe("border_right", patch_margin)
        .describe("border_bottom", patch_margin)
        .describe("stretch_horizontal", axis_stretch)
        .describe("stretch_vertical", axis_stretch)
        .describe("fill_center", {.doc = "Draw the middle part."});

    registry.add<ProgressBar>()
        .set_doc("A bar filled to show value between min_value and max_value, with the percentage "
                 "on it. Theme items: background, fill, font, font_size, font_color, "
                 "font_outline_color and outline_size.")
        .describe("min_value", {.doc = "The value of an empty bar."})
        .describe("max_value", {.doc = "The value of a full bar."})
        .describe("value", {.doc = "Kept between min_value and max_value unless allow_greater or "
                                   "allow_lesser."})
        .describe("step",
                  {.doc = "The value is rounded to a multiple of it; 0 for none.", .min = 0})
        .describe("allow_greater", {.doc = "Let value go above max_value."})
        .describe("allow_lesser", {.doc = "Let value go below min_value."})
        .describe("fill_mode",
                  {.doc = "Which way the bar fills.",
                   .choices = {"begin_to_end", "end_to_begin", "top_to_bottom", "bottom_to_top"}})
        .describe("show_percentage", {.doc = "Draw the percentage on the bar."});

    registry.add<Slider>()
        .set_doc(
            "A grabber dragged along a track to pick a value, or VSlider when vertical: a click on "
            "the track moves the grabber there, and the mouse wheel, ui_left and ui_right (ui_up "
            "and ui_down when vertical), ui_home and ui_end step it while it has focus. Emits "
            "value_changed {\"value\"}, drag_started and drag_ended {\"value_changed\"}. Theme "
            "items: slider, grabber_area and grabber_area_highlight styles, the icons grabber, "
            "grabber_highlight, grabber_disabled and tick, center_grabber, grabber_offset, "
            "grabber_max_size, tick_offset and tick_max_size.")
        .describe("min_value", {.doc = "The value at the start: the left, or the bottom."})
        .describe("max_value", {.doc = "The value at the end; at least min_value."})
        .describe("step", {.doc = "The value is rounded to min_value plus a multiple of it; 0 for "
                                  "none.",
                           .min = 0})
        .describe("page", {.doc = "The value stays this far below max_value.", .min = 0})
        .describe("value", {.doc = "Kept between min_value and max_value less page unless "
                                   "allow_greater or allow_lesser."})
        .describe("rounded", {.doc = "Round the value to a whole number."})
        .describe("allow_greater", {.doc = "Let value go above max_value."})
        .describe("allow_lesser", {.doc = "Let value go below min_value."})
        .describe("editable", {.doc = "The pointer and keys move it; off, it draws dimmed."})
        .describe("scrollable", {.doc = "The mouse wheel moves it."})
        .describe("tick_count",
                  {.doc = "Marks drawn at even steps along the track; 0 or 1 for none.",
                   .min = 0,
                   .max = 4096})
        .describe("ticks_on_borders", {.doc = "Draw the first and last marks, at the ends."})
        .describe("ticks_position",
                  {.doc = "Which side of the track the marks go: bottom_right is below a "
                          "horizontal slider and right of a vertical one.",
                   .choices = {"bottom_right", "top_left", "both", "center"}})
        .describe("vertical", {.doc = "Run from bottom to top, as VSlider."});

    registry.add<ScrollBar>()
        .set_doc(
            "A bar with a grabber that shows how far along a value is and moves it, or VScrollBar "
            "when vertical: the grabber's length is page's share of the range. A click before or "
            "after the grabber moves the value a page, a drag moves the grabber, the wheel moves "
            "it an eighth of a page, and with focus ui_left and ui_right (ui_up and ui_down when "
            "vertical), ui_home and ui_end step it. Emits value_changed {\"value\"} and scrolling. "
            "Theme items: scroll, scroll_focus, grabber, grabber_highlight and grabber_pressed "
            "styles, the icons increment and decrement (and their _highlight and _pressed ones), "
            "icon_max_size, and padding constants.")
        .describe("min_value", {.doc = "The value at the start: the left, or the top."})
        .describe("max_value", {.doc = "The value at the end; at least min_value."})
        .describe("step", {.doc = "The value is rounded to min_value plus a multiple of it; 0 for "
                                  "none.",
                           .min = 0})
        .describe("page", {.doc = "The part of the range in view, which the grabber's length "
                                  "shows; the value stays this far below max_value.",
                           .min = 0})
        .describe("value", {.doc = "Kept between min_value and max_value less page unless "
                                   "allow_greater or allow_lesser."})
        .describe("rounded", {.doc = "Round the value to a whole number."})
        .describe("allow_greater", {.doc = "Let value go above max_value."})
        .describe("allow_lesser", {.doc = "Let value go below min_value."})
        .describe("custom_step",
                  {.doc = "What the ui_* actions and its arrows step the value by; -1 for step.",
                   .min = -1})
        .describe("vertical", {.doc = "Run from top to bottom, as VScrollBar."});

    const FieldMeta button_mask{.doc = "The mouse buttons that press it.",
                                .choices = {"left", "right", "middle"}};
    const FieldMeta shortcut{.doc =
                                 "What else presses it: bindings as in project.json's input, e.g. "
                                 "{\"type\": \"key\", \"key\": \"Escape\"}, or actions, e.g. "
                                 "{\"type\": \"action\", \"action\": \"ui_cancel\"}."};
    const FieldMeta action_mode{
        .doc = "Press it when the click or tap starts, or when it ends over the button.",
        .choices = {"press", "release"}};
    const FieldMeta button_group{.doc = "Toggle buttons with the same group name act as one "
                                        "choice: pressing one releases the others."};
    const auto describe_base = [&](ComponentType& type) -> ComponentType& {
        return type.describe("disabled", {.doc = "Can't be pressed, and draws dimmed."})
            .describe("toggles", {.doc = "Each press turns pressed on or off, as a switch."})
            .describe("pressed", {.doc = "Toggled on, for a toggle button."})
            .describe("press_on", action_mode)
            .describe("button_mask", button_mask)
            .describe("hold_outside",
                      {.doc = "Draw it pressed while the pointer that pressed it is outside."})
            .describe("button_group", button_group)
            .describe("shortcut", shortcut)
            .describe("shortcut_feedback",
                      {.doc = "Draw it pressed for a moment when its shortcut presses it."});
    };
    auto& button = registry.add<Button>().set_doc(
        "A button with text and an icon: a click or tap released over it, ui_accept while it has "
        "focus, or its shortcut presses it, emitting pressed (and toggled, data {\"toggled_on\": "
        "bool}, for toggle buttons), button_down and button_up events. Theme items: normal, hover, "
        "pressed, hover_pressed, disabled and focus styles, font_color, font_hover_color, "
        "font_pressed_color, font_hover_pressed_color, font_focus_color, font_disabled_color, "
        "icon_*_color for the same states, font, font_size, outline_size, font_outline_color, "
        "h_separation, icon_max_width, align_to_largest_stylebox, line_spacing and click_margin.");
    // A Button's fields but its text and icon, which an Dropdown takes from its options.
    const auto describe_button_look = [&](ComponentType& type) -> ComponentType& {
        return describe_base(type)
            .describe("flat", {.doc = "Draw no style box, only the text and icon."})
            .describe("alignment", {.doc = "The text's place across the button.",
                                    .choices = {"left", "center", "right"}})
            .describe("overflow",
                      {.doc = "Cut text wider than the button, at a character or word, with or "
                              "without an ellipsis.",
                       .choices = {"no_trimming", "trim_char", "trim_word", "trim_ellipsis",
                                   "trim_word_ellipsis"}})
            .describe("wrap", {.doc = "Wrap the text to the button's width.",
                               .choices = {"off", "arbitrary", "word", "word_smart"}})
            .describe("clip_text",
                      {.doc = "Let the button be narrower than its text, cutting the text off."})
            .describe("icon_alignment",
                      {.doc = "The icon's place across the button; center puts it behind the text.",
                       .choices = {"left", "center", "right"}})
            .describe("vertical_icon_alignment",
                      {.doc = "The icon's place down the button; top and bottom put the text above "
                              "or below it.",
                       .choices = {"top", "center", "bottom"}})
            .describe("expand_icon",
                      {.doc = "Scale the icon to fit the button, keeping its aspect."})
            .describe("text_direction", text_direction)
            .describe("language", language);
    };
    const auto describe_button = [&](ComponentType& type) -> ComponentType& {
        return describe_button_look(type)
            .describe("text", {.doc = R"(Lines break at "\n".)"})
            .describe("icon",
                      {.doc = "Project path of a PNG, BMP or KTX2 file drawn beside the text; "
                              "\"\" for none."});
    };
    describe_button(button);
    describe_button(registry.add<CheckBox>().set_doc(
        "A toggle button with a box beside its text showing whether it is on; in a button_group "
        "the box is round, as a radio button's. Pressed as Button is, with the same events. Theme "
        "items: Button's, plus the icons checked, unchecked, radio_checked, radio_unchecked and "
        "each one's _disabled, checkbox_checked_color, checkbox_unchecked_color and "
        "check_v_offset."));
    describe_button(registry.add<ToggleSwitch>().set_doc(
        "A toggle button with a switch at its end showing whether it is on. Pressed as Button is, "
        "with the same events. Theme items: Button's, plus the icons checked, unchecked, "
        "checked_disabled and unchecked_disabled and each one's _mirrored (drawn right to left), "
        "button_checked_color, button_unchecked_color and check_v_offset."));

    const FieldMeta items{.doc = "The items, in order: {\"text\", \"icon\", \"checkable\": "
                                 "\"none\", \"check\" or \"radio\", \"checked\", \"id\" (-1 for "
                                 "its index), \"disabled\", \"separator\", \"indent\", "
                                 "\"tooltip\", \"auto_translate_mode\": \"inherit\" (as the "
                                 "menu), \"always\" or \"disabled\"}."};
    registry.add<PopupList>()
        .set_doc("A list of items shown over everything at a point of the viewport while visible: "
                 "picked with a click, the arrow keys and ui_accept, or by typing an item's first "
                 "letters. Picking an item emits id_pressed and index_pressed (data {\"id\", "
                 "\"index\"}) and closes it; so do a click outside and ui_cancel. Opening and "
                 "closing emit about_to_popup and popup_hide, and moving to an item with the keys "
                 "id_focused. Theme items (type PopupList): panel, hover, separator, "
                 "labeled_separator_left and labeled_separator_right styles, the check box and "
                 "radio icons, font, font_size, font_separator, font_separator_size, font_color, "
                 "font_hover_color, font_disabled_color, font_separator_color, the outline colors "
                 "and sizes, v_separation, h_separation, indent, item_start_padding, "
                 "item_end_padding and icon_max_width.")
        .describe("items", items)
        .describe("position", {.doc = "Its top left corner in the viewport, in pixels; it is "
                                      "moved to fit inside the viewport."})
        .describe("visible", {.doc = "Shown. Set it to open the menu; closing it clears it."})
        .describe("hide_on_item_selection",
                  {.doc = "Close when an item that isn't checkable is picked."})
        .describe("hide_on_checkable_item_selection",
                  {.doc = "Close when a checkable item is picked."})
        .describe("allow_search", {.doc = "Typing the start of an item's text moves to the item."})
        .describe("theme", {.doc = "Project path of a .theme.json file to take theme items "
                                   "from before the project's; \"\" for none."})
        .describe("layout_direction",
                  {.doc = "Which way it lays out; inherited goes by the project's "
                          "localization.layout_direction.",
                   .choices = {"inherited", "application_locale", "ltr", "rtl", "system_locale"}});
    describe_menu_items(*registry.find_mutable("PopupList"));
    describe_button_look(
        registry.add<Dropdown>().set_doc(
            "A button showing the option picked, which opens a list of its options below it when "
            "pressed. Picking one sets selected and emits item_selected (data {\"index\"}); moving "
            "to one with the keys emits item_focused. Theme items: Button's, plus the arrow icon, "
            "arrow_margin and modulate_arrow, and PopupList's for the list."))
        .describe("items", {.doc = "The options, in order: {\"text\", \"icon\", \"id\" (-1 "
                                   "for its index), \"disabled\", \"separator\", "
                                   "\"tooltip\", \"auto_translate_mode\": \"inherit\" (as "
                                   "the button), \"always\" or \"disabled\"}."})
        .describe("selected", {.doc = "The option shown, by index; -1 for none.", .min = -1})
        .describe("fit_to_longest_item",
                  {.doc = "Be as wide as the widest option, not only the one shown."})
        .describe("allow_reselect",
                  {.doc = "Picking the option already shown emits item_selected again."});
    describe_members(
        *registry.find_mutable("Dropdown"), "items[]",
        {{"text", {.doc = "What it says; with separator, the label in the line."}},
         {"icon",
          {.doc = "Project path of a PNG, BMP or KTX2 file shown before the text; \"\" "
                  "for none."}},
         {"id", {.doc = "What the option is known by; -1 for its index."}},
         {"disabled", {.doc = "Shown greyed out; it can't be picked."}},
         {"separator", {.doc = "A line between options, around the text if it has some."}},
         {"tooltip", {.doc = "Shown once the pointer rests on the option in the list."}},
         {"auto_translate_mode",
          {.doc = "Whether its text shows translated: \"inherit\" (as "
                  "its button), \"always\" or \"disabled\"."}}});
    describe_button(
        registry.add<MenuButton>().set_doc(
            "A flat button that opens a menu of items below it when pressed. Picking an item emits "
            "id_pressed and index_pressed (data {\"id\", \"index\"}) from the button; it also "
            "emits about_to_popup and popup_hide as the menu opens and closes, and id_focused when "
            "the keys move to an item. Theme items: Button's, and PopupList's for the menu."))
        .describe("items", items)
        .describe("switch_on_hover",
                  {.doc = "While another MenuButton's menu is open, moving onto this one opens "
                          "its menu instead, as in a menu bar."});
    describe_menu_items(*registry.find_mutable("MenuButton"));

    const FieldMeta button_texture{.doc =
                                       "Project path of a PNG, BMP or KTX2 file; \"\" for none."};
    auto& texture_button = registry.add<ImageButton>().set_doc(
        "A button drawn with a texture per state: texture_normal, then texture_pressed, "
        "texture_hover and texture_disabled when they are set, and texture_focused over them while "
        "it has focus. Pressed as Button is, with the same events. Its minimum size is its "
        "texture's.");
    describe_base(texture_button)
        .describe("texture_normal", button_texture)
        .describe("texture_pressed", button_texture)
        .describe("texture_hover", button_texture)
        .describe("texture_disabled", button_texture)
        .describe("texture_focused", button_texture)
        .describe("ignore_image_size", {.doc = "Need no space for the texture."})
        .describe("stretch_mode",
                  {.doc = "How the texture fills the button: scaled to it, tiled, at its own "
                          "size (keep), or scaled keeping its aspect to fit inside "
                          "(keep_aspect) or to cover it (keep_aspect_covered).",
                   .choices = {"scale", "tile", "keep", "keep_centered", "keep_aspect",
                               "keep_aspect_centered", "keep_aspect_covered"}})
        .describe("flip_h", {.doc = "Draw it mirrored left to right."})
        .describe("flip_v", {.doc = "Draw it upside down."});

    registry.add<TextField>()
        .set_doc(
            "A one-line text field: a click, focus or ui_text_submit starts editing; typing, an "
            "input method and the on-screen keyboard insert at the caret; ui_text_* actions move "
            "the caret, select and delete; ui_cut, ui_copy, ui_paste, ui_undo and ui_redo work the "
            "clipboard and undo. Emits text_changed {\"text\"}, text_submitted {\"text\"} "
            "(ui_text_submit), text_change_rejected {\"rejected_substring\"} and editing_toggled "
            "{\"toggled_on\"}. Theme items: normal, read_only and focus styles, font, font_size, "
            "font_color, font_selected_color, font_uneditable_color, font_placeholder_color, "
            "font_outline_color, outline_size, caret_color, caret_width, selection_color, "
            "clear_button_color, clear_button_color_pressed and minimum_character_width.")
        .describe("text", {.doc = "One line; line breaks show as spaces."})
        .describe("placeholder_text", {.doc = "Shown, dimmed, while the text is empty."})
        .describe("alignment", {.doc = "The text's place across the field; fill acts as left.",
                                .choices = {"left", "center", "right", "fill"}})
        .describe("max_length",
                  {.doc = "Most characters it takes; 0 for no limit. Typing or pasting more "
                          "emits text_change_rejected with what didn't fit.",
                   .min = 0})
        .describe("editable", {.doc = "Typing changes the text; off, it can still be selected "
                                      "and copied."})
        .describe("keep_editing_on_text_submit",
                  {.doc = "Keep editing after ui_text_submit (Enter) instead of stopping."})
        .describe("expand_to_text_length", {.doc = "Its minimum width grows to fit the text."})
        .describe("backspace_deletes_composite_character_enabled",
                  {.doc = "Backspace deletes a whole character with its accents or an emoji "
                          "sequence, not one code point."})
        .describe("virtual_keyboard_enabled",
                  {.doc = "Show the on-screen keyboard while editing, on phones and tablets."})
        .describe("virtual_keyboard_show_on_focus",
                  {.doc = "Show it as soon as the field takes focus, not only when tapped."})
        .describe("virtual_keyboard_type",
                  {.doc = "The kind of on-screen keyboard.",
                   .choices = {"default", "multiline", "number", "number_decimal", "phone",
                               "email_address", "password", "url"}})
        .describe("clear_button_enabled", {.doc = "Show a button at the end that clears the text."})
        .describe("shortcut_keys_enabled",
                  {.doc = "Cut, copy, paste, select all, undo and redo by keyboard shortcut."})
        .describe("selecting_enabled", {.doc = "Text can be selected."})
        .describe("deselect_on_focus_loss_enabled", {.doc = "Losing focus drops the selection."})
        .describe("drag_and_drop_selection_enabled",
                  {.doc = "The selected text can be dragged into another text field, or moved "
                          "within this one."})
        .describe("right_icon", {.doc = "Project path of a PNG, BMP or KTX2 file drawn at the end; "
                                        "\"\" for none."})
        .describe("icon_expand_mode",
                  {.doc = "The right icon's size: its own, the font's height, or the field's "
                          "height times right_icon_scale.",
                   .choices = {"original_size", "fit_to_text", "fit_to_line_edit"}})
        .describe("right_icon_scale", {.doc = "For fit_to_line_edit.", .min = 0.0})
        .describe("flat", {.doc = "Draw no style box."})
        .describe("select_all_on_focus", {.doc = "Select all the text when it takes focus."})
        .describe("caret_blink", {.doc = "The caret blinks."})
        .describe("caret_blink_interval",
                  {.doc = "Seconds the caret is shown, then hidden, when it blinks.", .min = 0.001})
        .describe("caret_column", {.doc = "Characters before the caret.", .min = 0})
        .describe("caret_force_displayed", {.doc = "Draw the caret even when not editing."})
        .describe("caret_mid_grapheme",
                  {.doc = "Let the caret stop between a letter and its accents, or inside an "
                          "emoji sequence."})
        .describe("secret", {.doc = "Show each character as secret_character, for passwords; "
                                    "copying and cutting are off."})
        .describe("secret_character", {.doc = "One character."})
        .describe("text_direction", text_direction)
        .describe("language", language);

    registry.add<TextArea>()
        .set_doc("A text field of several lines: a click or focus puts the caret in it; typing, an "
                 "input method and the on-screen keyboard insert at the caret; ui_text_newline "
                 "breaks the line; ui_text_* actions move the caret, select, delete and scroll; "
                 "ui_cut, ui_copy, ui_paste, ui_undo and ui_redo work the clipboard and undo; its "
                 "scroll bars page, drag and take the wheel. A SyntaxColors on the entity colors "
                 "its text and a CodeEditor makes it a code editor. Emits text_changed, text_set, "
                 "lines_edited_from {\"from_line\", \"to_line\"}, caret_changed and, for a click "
                 "on a gutter, gutter_clicked {\"line\", \"gutter\"} with the gutter's name. Theme "
                 "items: normal, read_only and focus styles, font, font_size, font_color, "
                 "font_readonly_color, font_selected_color, font_placeholder_color, "
                 "font_outline_color, outline_size, caret_color, caret_background_color, "
                 "caret_width, selection_color, current_line_color, word_highlighted_color, "
                 "search_result_color, search_result_border_color, background_color and "
                 "line_spacing, and the scroll bars' ScrollBar items.")
        .describe("text", {.doc = R"(Lines break at "\n".)"})
        .describe("placeholder_text", {.doc = "Shown, dimmed, while the text is empty."})
        .describe("editable", {.doc = "Typing changes the text; off, it can still be selected "
                                      "and copied."})
        .describe("backspace_deletes_composite_character_enabled",
                  {.doc = "Backspace deletes a whole character with its accents or an emoji "
                          "sequence, not one code point."})
        .describe("shortcut_keys_enabled",
                  {.doc = "Cut, copy, paste, select all, undo and redo by keyboard shortcut."})
        .describe("selecting_enabled", {.doc = "Text can be selected."})
        .describe("deselect_on_focus_loss_enabled", {.doc = "Losing focus drops the selection."})
        .describe("drag_and_drop_selection_enabled",
                  {.doc = "The selected text can be dragged into another text field, or moved "
                          "within this one."})
        .describe("empty_selection_clipboard_enabled",
                  {.doc = "Cut and copy with nothing selected take the caret's line."})
        .describe("wrap_mode", {.doc = "Wrap lines wider than the field (boundary).",
                                .choices = {"none", "boundary"}})
        .describe("wrap", {.doc = "Where wrapped lines break: between words, inside words too "
                                  "(word_smart), or anywhere.",
                           .choices = {"arbitrary", "word", "word_smart"}})
        .describe("tab_input_mode",
                  {.doc = "Tab types a tab; off, Tab moves focus. ui_focus_mode (Ctrl+M) "
                          "switches it."})
        .describe("virtual_keyboard_enabled",
                  {.doc = "Show the on-screen keyboard while it has focus, on phones and "
                          "tablets."})
        .describe("virtual_keyboard_show_on_focus",
                  {.doc = "Show it as soon as the field takes focus, not only when tapped."})
        .describe("scroll_past_end_of_file",
                  {.doc = "Let the last line scroll up to the top of the field."})
        .describe("scroll_vertical",
                  {.doc = "Lines scrolled down, wrapped rows counted.", .min = 0.0})
        .describe("scroll_horizontal", {.doc = "Pixels scrolled right.", .min = 0})
        .describe("scroll_fit_content_height",
                  {.doc = "Its minimum height grows to fit every line."})
        .describe("scroll_fit_content_width",
                  {.doc = "Its minimum width grows to fit the widest line."})
        .describe("caret_type", {.doc = "A line between characters, or a block over one.",
                                 .choices = {"line", "block"}})
        .describe("caret_blink", {.doc = "The caret blinks."})
        .describe("caret_blink_interval",
                  {.doc = "Seconds the caret is shown, then hidden, when it blinks.", .min = 0.001})
        .describe("caret_draw_when_editable_disabled", {.doc = "Draw the caret when not editable."})
        .describe("caret_move_on_right_click",
                  {.doc = "A right click outside the selection moves the caret."})
        .describe("caret_mid_grapheme",
                  {.doc = "Let the caret stop between a letter and its accents, or inside an "
                          "emoji sequence."})
        .describe("caret_line", {.doc = "The caret's line, from 0.", .min = 0})
        .describe("caret_column", {.doc = "Characters before the caret in its line.", .min = 0})
        .describe("highlight_current_line",
                  {.doc = "Draw current_line_color behind the caret's line."})
        .describe("draw_tabs", {.doc = "Draw an arrow for each tab."})
        .describe("draw_spaces", {.doc = "Draw a dot for each space."})
        .describe("highlight_all_occurrences",
                  {.doc = "Mark the other copies of the selected text in view, whole words of "
                          "the same case, in word_highlighted_color."})
        .describe("search_text",
                  {.doc = "Marked wherever it occurs in view, in search_result_color with a "
                          "search_result_border_color border. ui.search finds it."})
        .describe("search_flags",
                  {.doc = "How search_text matches.", .choices = {"match_case", "whole_words"}})
        .describe("text_direction", text_direction)
        .describe("language", language)
        .describe("gutters",
                  {.doc = "Columns left of the text, after a CodeEditor's: {\"name\", \"type\" "
                          "(\"string\" or \"icon\"), \"width\" (24), \"draw\", \"lines\": "
                          "[{\"line\", \"text\", \"icon\", \"color\"}]}. Entries move with "
                          "their lines as the text is typed in, and go with a deleted line."});
    describe_members(*registry.find_mutable("TextArea"), "gutters[]",
                     {{"name", {.doc = "What gutter_clicked names it by."}},
                      {"type", {.doc = R"("string" (text) or "icon".)"}},
                      {"width", {.doc = "In pixels."}},
                      {"draw", {.doc = "Shown; false hides it."}},
                      {"lines", {.doc = "What it shows by the lines that have something."}}});
    describe_members(
        *registry.find_mutable("TextArea"), "gutters[].lines[]",
        {{"line", {.doc = "The line, from 0."}},
         {"text", {.doc = "What a \"string\" gutter shows on the line."}},
         {"icon",
          {.doc = "What an \"icon\" gutter shows: a PNG, BMP or KTX2 file, or a "
                  "built-in icon."}},
         {"color", {.doc = "Its text or icon's color, as [r, g, b, a] from 0 to 1."}}});

    registry.add<SyntaxColors>()
        .set_doc("Colors the text of the TextArea on its entity as code: keywords, then members "
                 "not after a '.', function names before '(', member variables after '.', symbols "
                 "and numbers (hex, floats, exponents) in their colors, the rest in the TextArea's "
                 "font_color. A color region colors from its start key to its end key, over "
                 "several lines, or to the line's end; a '\\' escapes the next character in a "
                 "region that starts with a quote.")
        .describe("number_color", {.doc = "Numbers."})
        .describe("symbol_color", {.doc = "Punctuation and operators, and escapes in strings."})
        .describe("function_color", {.doc = "A word before '('."})
        .describe("member_variable_color", {.doc = "A word after '.'."})
        .describe("keyword_colors", {.doc = "Words and their colors, e.g. {\"func\": [1, 0.4, 0.4, "
                                            "1]}; opaque black colors nothing."})
        .describe("member_keyword_colors",
                  {.doc = "Words colored as keywords unless they come after a '.'."})
        .describe("color_regions",
                  {.doc = "Regions by \"start end\" keys of symbols, e.g. {\"\\\" \\\"\": "
                          "string color, \"/* */\": comment color}; a key with no end, e.g. "
                          "\"#\", runs to the line's end. Longer start keys are tried first."});

    registry.add<CodeEditor>()
        .set_doc("Makes the TextArea on its entity a code editor: line numbers, and a gutter left "
                 "of them for breakpoints, bookmarks and executing lines, which move with their "
                 "lines as the text is typed in. A click on that gutter toggles a breakpoint (with "
                 "Shift, a bookmark) and emits breakpoint_toggled {\"line\"}, as an edit moving or "
                 "deleting one does; a click on a line number selects the line. Theme items (type "
                 "CodeEditor, then TextArea's): breakpoint, bookmark and executing_line icons, "
                 "breakpoint_color, bookmark_color, executing_line_color, line_number_color and "
                 "line_length_guideline_color.")
        .describe("gutters_draw_breakpoints_gutter",
                  {.doc = "Draw breakpoints, and toggle them with a click."})
        .describe("gutters_draw_bookmarks",
                  {.doc = "Draw bookmarks, and toggle them with Shift and a click."})
        .describe("gutters_draw_executing_lines", {.doc = "Draw an arrow on executing lines."})
        .describe("gutters_draw_line_numbers", {.doc = "Number the lines, from 1."})
        .describe("gutters_zero_pad_line_numbers",
                  {.doc = "Pad line numbers with zeros instead of spaces."})
        .describe(
            "gutters_line_numbers_min_digits",
            {.doc = "Digits the line numbers' gutter has room for at least.", .min = 1, .max = 5})
        .describe("line_length_guidelines",
                  {.doc = "Columns to draw a line at, the first brighter than the rest.", .min = 0})
        .describe("breakpointed_lines", {.doc = "Lines with a breakpoint, from 0.", .min = 0})
        .describe("bookmarked_lines", {.doc = "Lines with a bookmark, from 0.", .min = 0})
        .describe("executing_lines", {.doc = "Lines marked as executing, from 0.", .min = 0});

    registry.add<StackBox>()
        .set_doc("Lays out its children in a row, or a column when vertical: each at its minimum "
                 "size along it, plus a share of the space left for those that expand. Theme "
                 "constant: separation.")
        .describe("vertical", {.doc = "A column instead of a row."})
        .describe("alignment", alignment);

    registry.add<GridBox>()
        .set_doc("Lays out its children in a grid: left to right, a new row every columns "
                 "children. Theme constants: h_separation and v_separation.")
        .describe("columns", {.doc = "Children per row.", .min = 1, .max = 1024});

    registry.add<MarginBox>().set_doc(
        "Fits its children in its rect less margins. Theme constants: margin_left, margin_top, "
        "margin_right and margin_bottom.");

    registry.add<CenterBox>()
        .set_doc("Keeps its children at their minimum sizes in its center.")
        .describe("use_top_left",
                  {.doc = "Center them on its top-left corner, and need no space for them."});

    registry.add<FlowBox>()
        .set_doc("Lays out its children in rows that wrap to its width, or columns that wrap to "
                 "its height when vertical. Theme constants: h_separation and v_separation.")
        .describe("vertical", {.doc = "Columns instead of rows."})
        .describe("alignment", alignment)
        .describe("last_wrap_alignment",
                  {.doc = "Where the last line goes when it isn't full; inherit uses alignment.",
                   .choices = {"inherit", "begin", "center", "end"}})
        .describe("reverse_fill",
                  {.doc = "Fill rows from the bottom up, or columns from the right."});

    registry.add<PanelBox>().set_doc(
        "Draws the theme's panel style box and fits its children inside the style's margins.");

    const FieldMeta scroll_mode{
        .doc = "disabled: no scrolling, it is as big as its children that way; auto: a scroll bar "
               "when they don't fit; always; never: it scrolls with no bar; reserve: as auto, "
               "with room kept for the bar.",
        .choices = {"disabled", "auto", "always", "never", "reserve"}};
    const FieldMeta custom_step{.doc = "What its bar's arrows step by; -1 for none.", .min = -1};
    registry.add<ScrollBox>()
        .set_doc("Shows its children through its rect, scrolled, with scroll bars when they don't "
                 "fit. Each child takes its minimum size, or the whole visible width or height on "
                 "an axis its size flags expand. The wheel, the scroll bars and touch drags scroll "
                 "it, and it always clips its children. Emits scroll_started and scroll_ended "
                 "around a touch drag. Theme items: panel and focus styles, scrollbar_margin_left, "
                 "_top, _right and _bottom (-1 for the panel's margins), scrollbar_h_separation "
                 "and scrollbar_v_separation; its bars use HScrollBar's and VScrollBar's.")
        .describe("horizontal_scroll_mode", scroll_mode)
        .describe("vertical_scroll_mode", scroll_mode)
        .describe("scroll_horizontal", {.doc = "Pixels scrolled right; kept in range."})
        .describe("scroll_vertical", {.doc = "Pixels scrolled down; kept in range."})
        .describe("scroll_horizontal_custom_step", custom_step)
        .describe("scroll_vertical_custom_step", custom_step)
        .describe("scroll_deadzone",
                  {.doc = "Pixels a touch moves before it scrolls, so taps reach the children.",
                   .min = 0})
        .describe("follow_focus", {.doc = "Scroll to show a control inside it when it gets focus."})
        .describe("scroll_horizontal_by_default",
                  {.doc = "The wheel scrolls across, and Shift with the wheel scrolls down."})
        .describe("draw_focus_border",
                  {.doc = "Draw the focus style over it while it or a control inside it has "
                          "focus, keeping its children inside the style's margins."});
}

void register_particle_components(ComponentRegistry& registry) {
    const FieldMeta curve{.doc = "Multiplies it over each particle's life: points [offset, value], "
                                 "offsets from 0 to 1, joined by straight lines. None is 1."};
    const auto range = [&](ComponentType& type, const std::string& name, const std::string& what,
                           std::optional<double> min = std::nullopt,
                           std::optional<double> max = std::nullopt) -> ComponentType& {
        return type.describe(name + "_min", {.doc = what + ", at least.", .min = min, .max = max})
            .describe(name + "_max", {.doc = what + ", at most.", .min = min, .max = max});
    };
    ComponentType& type =
        registry.add<Emitter2D>()
            .set_doc(
                "Emits particles from the entity's Transform2D, moves and draws them. Each takes a "
                "random value between each _min and _max when emitted; a _curve multiplies it as "
                "it ages. Emits finished when a one_shot's last particle dies.")
            .describe("emitting", {.doc = "Emit new particles. Setting it again restarts a "
                                          "one_shot."})
            .describe("amount", {.doc = "Particles alive at most: one cycle emits this many, "
                                        "spread over lifetime.",
                                 .min = 1,
                                 .max = 65536})
            .describe("lifetime",
                      {.doc = "Seconds each particle lives and each cycle lasts.", .min = 0.001})
            .describe("one_shot", {.doc = "Emit one cycle, then stop."})
            .describe("preprocess",
                      {.doc = "Seconds it runs ahead when it starts, so it starts full.", .min = 0})
            .describe("speed_scale", {.doc = "Multiplies time for its particles.", .min = 0})
            .describe("burst", {.doc = "0 spreads emission over the cycle; 1 emits all at once.",
                                .min = 0,
                                .max = 1})
            .describe(
                "randomness",
                {.doc = "Randomizes when each particle is emitted, 0 to 1.", .min = 0, .max = 1})
            .describe("lifetime_randomness",
                      {.doc = "Shortens each particle's life by up to this fraction.",
                       .min = 0,
                       .max = 1})
            .describe("seed", {.doc = "Varies the random values; the same seed and entity ID "
                                      "always give the same particles."})
            .describe("local_space", {.doc = "Particles move with the entity; false leaves them "
                                             "where they were emitted."})
            .describe("draw_order", {.doc = "\"index\" draws in emission slots' order; "
                                            "\"lifetime\" draws the youngest on top.",
                                     .choices = {"index", "lifetime"}})
            .describe("texture",
                      {.doc = "Project path of a PNG, BMP or KTX2 file each particle draws; "
                              "\"\" draws a white pixel."})
            .describe("filter",
                      {.doc = "As Sprite2D's.", .choices = {"inherit", "linear", "nearest"}})
            .describe("columns",
                      {.doc = "Columns of frames in the texture.", .min = 1, .max = 16384})
            .describe("rows", {.doc = "Rows of frames in the texture.", .min = 1, .max = 16384})
            .describe("anim_loop", {.doc = "Frames past the last start again from the first; "
                                           "false stays on the last."})
            .describe("sort_order", {.doc = "As Sprite2D's.", .min = -4096, .max = 4096})
            .describe("sort_order_relative", {.doc = "As Sprite2D's."})
            .describe("visible", {.doc = "Draw the particles and its children; they move either "
                                         "way."})
            .describe("material", {.doc = "Project path of a .material.json file; \"\" for none."})
            .describe("material_params", {.doc = "Values for the material's params by name."})
            .describe(
                "light_layers",
                {.doc = "Lit by lights whose lit_layers shares a bit.", .min = 0, .max = kMaxMask})
            .describe("emission_shape",
                      {.doc = "Where particles start: at the entity, in a circle (sphere), on "
                              "its edge, in a rectangle, in a ring, or at emission_points.",
                       .choices = {"point", "sphere", "sphere_surface", "rectangle", "ring",
                                   "points", "directed_points"}})
            .describe("emission_sphere_radius", {.doc = "In pixels.", .min = 0})
            .describe("emission_rect_extents",
                      {.doc = "Half the rectangle's width and height, in pixels.", .min = 0})
            .describe("emission_ring_radius", {.doc = "In pixels.", .min = 0})
            .describe("emission_ring_inner_radius", {.doc = "In pixels.", .min = 0})
            .describe("emission_points", {.doc = "Points particles start at, in pixels from "
                                                 "the entity; each takes one at random."})
            .describe("emission_normals",
                      {.doc = "For directed_points, the direction each point emits along."})
            .describe("emission_colors", {.doc = "Colors multiplying each point's particles."})
            .describe("particle_flag_align_y",
                      {.doc = "Turn each particle so its y axis points along its velocity."})
            .describe("direction", {.doc = "Which way particles go, as [x, y]."})
            .describe("spread", {.doc = "Degrees either side of direction.", .min = 0, .max = 180})
            .describe("gravity", {.doc = "In pixels per second squared, as [x, y]."})
            .describe("wind_influence",
                      {.doc = "Pushes each particle every second by the wind where the emitter "
                              "is (WindSource2D) times this; 0 leaves them be.",
                       .min = 0});
    range(type, "initial_velocity", "Starting speed in pixels per second");
    range(type, "angular_velocity", "Degrees per second it turns")
        .describe("angular_velocity_curve", curve);
    range(type, "orbit_velocity", "Turns per second round the entity")
        .describe("orbit_velocity_curve", curve);
    range(type, "linear_accel", "Pixels per second squared along its velocity")
        .describe("linear_accel_curve", curve);
    range(type, "radial_accel", "Pixels per second squared away from the entity")
        .describe("radial_accel_curve", curve);
    range(type, "tangential_accel", "Pixels per second squared round the entity")
        .describe("tangential_accel_curve", curve);
    range(type, "damping", "Pixels per second squared it slows by", 0)
        .describe("damping_curve", curve);
    range(type, "angle", "Starting rotation in degrees").describe("angle_curve", curve);
    range(type, "scale_amount", "Size, times the texture's").describe("scale_amount_curve", curve);
    type.describe("color", {.doc = "Multiplies the texture, as [r, g, b, a] from 0 to 1."})
        .describe("color_ramp", {.doc = "Colors over each particle's life, multiplying color: "
                                        "points {offset, color}, blended between."})
        .describe("color_initial_ramp", {.doc = "Each particle multiplies its color by one "
                                                "picked at random from this gradient."});
    describe_gradient(type, "color_ramp");
    describe_gradient(type, "color_initial_ramp");
    range(type, "hue_variation", "Turns its hue, as a fraction of the color wheel", -1, 1)
        .describe("hue_variation_curve", curve);
    range(type, "anim_speed", "Times its frames play over its life", 0)
        .describe("anim_speed_curve", curve);
    range(type, "anim_offset", "The frame it starts on, as a fraction of the frames", 0, 1)
        .describe("anim_offset_curve", curve);

    ComponentType& type3d =
        registry.add<Emitter3D>()
            .set_doc("Emits particles from the entity's Transform3D, moves them and draws its "
                     "primitive mesh, or the model mesh names, at each; a Surface3D with billboard "
                     "\"particles\" faces them to the camera. Ranges and curves as Emitter2D's; "
                     "lengths in meters. Emits finished when a one_shot's last particle dies.")
            .describe("emitting", {.doc = "Emit new particles. Setting it again restarts a "
                                          "one_shot."})
            .describe("amount", {.doc = "Particles alive at most: one cycle emits this many, "
                                        "spread over lifetime.",
                                 .min = 1,
                                 .max = 65536})
            .describe("lifetime",
                      {.doc = "Seconds each particle lives and each cycle lasts.", .min = 0.001})
            .describe("one_shot", {.doc = "Emit one cycle, then stop."})
            .describe("preprocess",
                      {.doc = "Seconds it runs ahead when it starts, so it starts full.", .min = 0})
            .describe("speed_scale", {.doc = "Multiplies time for its particles.", .min = 0})
            .describe("burst", {.doc = "0 spreads emission over the cycle; 1 emits all at once.",
                                .min = 0,
                                .max = 1})
            .describe(
                "randomness",
                {.doc = "Randomizes when each particle is emitted, 0 to 1.", .min = 0, .max = 1})
            .describe("lifetime_randomness",
                      {.doc = "Shortens each particle's life by up to this fraction.",
                       .min = 0,
                       .max = 1})
            .describe("wind_influence",
                      {.doc = "Pushes each particle every second by the wind where the emitter "
                              "is (WindSource3D) times this; 0 leaves them be.",
                       .min = 0})
            .describe("seed", {.doc = "Varies the random values; the same seed and entity ID "
                                      "always give the same particles."})
            .describe("local_space", {.doc = "Particles move with the entity; false leaves them "
                                             "where they were emitted."})
            .describe("draw_order",
                      {.doc = "\"index\" draws in emission slots' order, \"lifetime\" the "
                              "youngest last, \"view_depth\" the nearest the camera last.",
                       .choices = {"index", "lifetime", "view_depth"}})
            .describe("mesh", {.doc = "A model file drawn at each particle in place of the "
                                      "entity's primitive mesh; \"\" for none."})
            .describe("layers", {.doc = "As Model3D's.", .min = 0, .max = kMaxMask})
            .describe("cast_shadow", {.doc = "As Model3D's.",
                                      .choices = {"off", "on", "double_sided", "shadows_only"}})
            .describe("emission_shape",
                      {.doc = "Where particles start: at the entity, in a sphere, on its surface, "
                              "in a box, at emission_points, or in a ring.",
                       .choices = {"point", "sphere", "sphere_surface", "box", "points",
                                   "directed_points", "ring"}})
            .describe("emission_sphere_radius", {.doc = "In meters.", .min = 0})
            .describe("emission_box_extents", {.doc = "Half the box's size, in meters.", .min = 0})
            .describe("emission_points", {.doc = "Points particles start at, in meters from "
                                                 "the entity; each takes one at random."})
            .describe("emission_normals",
                      {.doc = "For directed_points, the direction each point emits along, as its "
                              "z axis."})
            .describe("emission_colors", {.doc = "Colors multiplying each point's particles."})
            .describe("emission_ring_axis", {.doc = "The ring's axis, as [x, y, z]."})
            .describe("emission_ring_height", {.doc = "Meters along the axis.", .min = 0})
            .describe("emission_ring_radius", {.doc = "In meters.", .min = 0})
            .describe("emission_ring_inner_radius", {.doc = "In meters.", .min = 0})
            .describe("emission_ring_cone_angle",
                      {.doc = "Degrees its side leans from the axis; 90 is a cylinder.",
                       .min = 0,
                       .max = 90})
            .describe("particle_flag_align_y",
                      {.doc = "Turn each particle so its y axis points along its velocity."})
            .describe("particle_flag_rotate_y", {.doc = "Turn each particle about y by its angle."})
            .describe("particle_flag_disable_z",
                      {.doc = "Keep particles in the xy plane, turning about z by their angle, "
                              "as 2D particles; orbit_velocity needs it."})
            .describe("direction", {.doc = "Which way particles go, as [x, y, z]."})
            .describe("spread", {.doc = "Degrees either side of direction.", .min = 0, .max = 180})
            .describe("flatness", {.doc = "1 keeps the spread in the plane across direction's y.",
                                   .min = 0,
                                   .max = 1})
            .describe("gravity", {.doc = "In meters per second squared, as [x, y, z]."});
    range(type3d, "initial_velocity", "Starting speed in meters per second");
    range(type3d, "angular_velocity", "Degrees per second it turns")
        .describe("angular_velocity_curve", curve);
    range(type3d, "orbit_velocity", "Turns per second round the entity, with disable_z")
        .describe("orbit_velocity_curve", curve);
    range(type3d, "linear_accel", "Meters per second squared along its velocity")
        .describe("linear_accel_curve", curve);
    range(type3d, "radial_accel", "Meters per second squared away from the entity")
        .describe("radial_accel_curve", curve);
    range(type3d, "tangential_accel", "Meters per second squared round the entity, across gravity")
        .describe("tangential_accel_curve", curve);
    range(type3d, "damping", "Meters per second squared it slows by", 0)
        .describe("damping_curve", curve);
    range(type3d, "angle", "Starting rotation in degrees").describe("angle_curve", curve);
    range(type3d, "scale_amount", "Size, times the mesh's").describe("scale_amount_curve", curve);
    type3d.describe("split_scale", {.doc = "Scale each axis by its own curve."})
        .describe("scale_curve_x", curve)
        .describe("scale_curve_y", curve)
        .describe("scale_curve_z", curve)
        .describe("color", {.doc = "Each particle's color, as [r, g, b, a] from 0 to 1; its "
                                   "material shows it with vertex_color_use_as_albedo."})
        .describe("color_ramp", {.doc = "Colors over each particle's life, multiplying color: "
                                        "points {offset, color}, blended between."})
        .describe("color_initial_ramp", {.doc = "Each particle multiplies its color by one "
                                                "picked at random from this gradient."});
    describe_gradient(type3d, "color_ramp");
    describe_gradient(type3d, "color_initial_ramp");
    range(type3d, "hue_variation", "Turns its hue, as a fraction of the color wheel", -1, 1)
        .describe("hue_variation_curve", curve);
    range(type3d, "anim_speed", "Times its material's frames play over its life", 0)
        .describe("anim_speed_curve", curve);
    range(type3d, "anim_offset", "The frame it starts on, as a fraction of the frames", 0, 1)
        .describe("anim_offset_curve", curve);

    registry.add<GpuEmitter2D>()
        .set_doc(
            "Emits particles from the entity's Transform2D and moves them on the GPU, as its "
            "particle_rules file says. Emits finished when a one_shot's cycle has had time to end.")
        .describe("emitting", {.doc = "Emit new particles. Setting it again restarts a one_shot, "
                                      "which sets it back to false after one lifetime."})
        .describe("amount", {.doc = "Particles alive at most: one cycle emits this many, spread "
                                    "over lifetime.",
                             .min = 1,
                             .max = 1000000})
        .describe("amount_ratio", {.doc = "The share of amount it emits.", .min = 0, .max = 1})
        .describe("sub_emitter",
                  {.doc = "ID of another GpuEmitter2D its particles start particles in, as "
                          "its process material's sub_emitter_mode says; that one then emits "
                          "only those, stepping with this one. null for none."})
        .describe("particle_rules",
                  {.doc = "Project path of a .particles.json file: how particles start "
                          "and move. \"\" emits still white pixels."})
        .describe("texture", {.doc = "Project path of a PNG, BMP or KTX2 file each particle draws; "
                                     "\"\" draws a white pixel."})
        .describe("lifetime",
                  {.doc = "Seconds each particle lives and each cycle lasts.", .min = 0.001})
        .describe(
            "interp_to_end",
            {.doc = "Ages every particle toward the end of its life, 0 to 1.", .min = 0, .max = 1})
        .describe("one_shot", {.doc = "Emit one cycle, then stop."})
        .describe("preprocess",
                  {.doc = "Seconds it runs ahead when it starts, so it starts full.", .min = 0})
        .describe("speed_scale", {.doc = "Multiplies time for its particles.", .min = 0})
        .describe(
            "burst",
            {.doc = "0 spreads emission over the cycle; 1 emits all at once.", .min = 0, .max = 1})
        .describe("randomness",
                  {.doc = "Randomizes when each particle is emitted, 0 to 1.", .min = 0, .max = 1})
        .describe("use_fixed_seed",
                  {.doc = "Use seed as it is, so every restart repeats; otherwise seed and the "
                          "entity's ID vary the particles, and each one_shot restart differs."})
        .describe("seed", {.doc = "The random seed; see use_fixed_seed."})
        .describe("fixed_rate", {.doc = "Steps per second the particles move in; 0 steps once a "
                                        "tick.",
                                 .min = 0,
                                 .max = 1000})
        .describe("interpolate", {.doc = "Draw particles where they are between steps."})
        .describe("smooth_emission", {.doc = "A particle emitted partway through a step moves for "
                                             "that part only, so emission is smooth."})
        .describe("collision_size",
                  {.doc = "How near, in pixels, a particle comes to a Occluder2D before it "
                          "collides, when its process material collides; times half the "
                          "texture's average side.",
                   .min = 0.0})
        .describe("local_space", {.doc = "Particles move with the entity; false leaves them "
                                         "where they were emitted."})
        .describe("draw_order",
                  {.doc = "\"index\" draws in emission slots' order; \"lifetime\" draws the "
                          "youngest on top, \"reverse_lifetime\" the oldest.",
                   .choices = {"index", "lifetime", "reverse_lifetime"}})
        .describe("trail_enabled",
                  {.doc = "Draw each particle as a ribbon along the path it took, the texture "
                          "running down it. Steps at 60 a second when fixed_rate is 0."})
        .describe("trail_lifetime",
                  {.doc = "Seconds of each particle's path its trail shows.", .min = 0.01})
        .describe("trail_sections",
                  {.doc = "Points along the path the ribbon bends at.", .min = 2, .max = 128})
        .describe("trail_section_subdivisions",
                  {.doc = "Segments each section's curve is drawn with.", .min = 1, .max = 1024})
        .describe("filter", {.doc = "As Sprite2D's.", .choices = {"inherit", "linear", "nearest"}})
        .describe("columns", {.doc = "Columns of frames in the texture.", .min = 1, .max = 16384})
        .describe("rows", {.doc = "Rows of frames in the texture.", .min = 1, .max = 16384})
        .describe("anim_loop", {.doc = "Frames past the last start again from the first; false "
                                       "stays on the last."})
        .describe("sort_order", {.doc = "As Sprite2D's.", .min = -4096, .max = 4096})
        .describe("sort_order_relative", {.doc = "As Sprite2D's."})
        .describe("visible", {.doc = "Draw the particles and its children; they move either way."})
        .describe("material", {.doc = "Project path of a .material.json file; \"\" for none."})
        .describe("material_params", {.doc = "Values for the material's params by name."})
        .describe(
            "light_layers",
            {.doc = "Lit by lights whose lit_layers shares a bit.", .min = 0, .max = kMaxMask});

    const FieldMeta pass{.doc = "Project path of a .gltf, .glb, .obj, .fbx, .blend or .model.json "
                                "file drawn at each particle; \"\" for none."};
    registry.add<GpuEmitter3D>()
        .set_doc("Emits particles from the entity's Transform3D and moves them on the device, as "
                 "its particle_rules file says, drawing each draw pass's mesh at every particle; a "
                 "Surface3D on the entity takes the place of the meshes' materials. Lengths in "
                 "meters. Emits finished when a one_shot's cycle has had time to end.")
        .describe("emitting", {.doc = "Emit new particles. Setting it again restarts a one_shot, "
                                      "which sets it back to false after one lifetime."})
        .describe("amount", {.doc = "Particles alive at most: one cycle emits this many, spread "
                                    "over lifetime.",
                             .min = 1,
                             .max = 1000000})
        .describe("amount_ratio", {.doc = "The share of amount it emits.", .min = 0, .max = 1})
        .describe("particle_rules",
                  {.doc = "Project path of a .particles.json file: how particles start "
                          "and move. \"\" leaves them still at the emitter."})
        .describe("lifetime",
                  {.doc = "Seconds each particle lives and each cycle lasts.", .min = 0.001})
        .describe(
            "interp_to_end",
            {.doc = "Ages every particle toward the end of its life, 0 to 1.", .min = 0, .max = 1})
        .describe("one_shot", {.doc = "Emit one cycle, then stop."})
        .describe("preprocess",
                  {.doc = "Seconds it runs ahead when it starts, so it starts full.", .min = 0})
        .describe("speed_scale", {.doc = "Multiplies time for its particles.", .min = 0})
        .describe(
            "burst",
            {.doc = "0 spreads emission over the cycle; 1 emits all at once.", .min = 0, .max = 1})
        .describe("randomness",
                  {.doc = "Randomizes when each particle is emitted, 0 to 1.", .min = 0, .max = 1})
        .describe("use_fixed_seed", {.doc = "As GpuEmitter2D's."})
        .describe("seed", {.doc = "The random seed; see use_fixed_seed."})
        .describe("fixed_rate", {.doc = "Steps per second the particles move in; 0 steps once a "
                                        "tick.",
                                 .min = 0,
                                 .max = 1000})
        .describe("interpolate", {.doc = "Draw particles where they are between steps."})
        .describe("smooth_emission", {.doc = "As GpuEmitter2D's."})
        .describe("collision_size",
                  {.doc = "How near a particle comes to a GPUParticlesCollision3D before it "
                          "touches, in meters.",
                   .min = 0})
        .describe("wind_influence",
                  {.doc = "Pushes the particles every second by the wind at the emitter "
                          "(WindSource3D) times this; 0 leaves them be.",
                   .min = 0})
        .describe("visibility_aabb_position",
                  {.doc = "The corner of the box, in the entity's space, the particles are "
                          "drawn in: none is drawn when it is out of every camera's view."})
        .describe("visibility_aabb_size", {.doc = "The box's size in meters.", .min = 0})
        .describe("local_space", {.doc = "Particles move with the entity; false leaves them "
                                         "where they were emitted."})
        .describe("draw_order",
                  {.doc = "\"index\" draws in emission slots' order, \"lifetime\" the oldest "
                          "first, \"reverse_lifetime\" the youngest first and \"view_depth\" "
                          "the farthest from the camera first.",
                   .choices = {"index", "lifetime", "reverse_lifetime", "view_depth"}})
        .describe(
            "transform_align",
            {.doc = "Turns each particle: its z toward the camera (z_billboard), its y "
                    "along its velocity, or both.",
             .choices = {"disabled", "z_billboard", "y_to_velocity", "z_billboard_y_to_velocity"}})
        .describe("mesh_count", {.doc = "How many of the draw passes draw.", .min = 1, .max = 4})
        .describe("mesh_1",
                  {.doc = "Project path of a .gltf, .glb, .obj, .fbx, .blend or .model.json file "
                          "drawn at each particle; \"\" draws the entity's primitive mesh, such "
                          "as a QuadGeometry."})
        .describe("mesh_2", pass)
        .describe("mesh_3", pass)
        .describe("mesh_4", pass)
        .describe("layers", {.doc = "As Model3D's.", .min = 0, .max = kMaxMask})
        .describe("cast_shadow", {.doc = "As Model3D's.",
                                  .choices = {"off", "on", "double_sided", "shadows_only"}});

    const FieldMeta strength{.doc = "How hard it pulls particles toward it; negative pushes."};
    const FieldMeta attenuation{.doc = "How the pull falls off toward its edge: the share of the "
                                       "way in raised to this power. 1 is linear.",
                                .min = 0};
    const FieldMeta directionality{
        .doc = "0 pulls toward its center; 1 pushes along its -z instead, as a wind.",
        .min = 0,
        .max = 1};
    const FieldMeta cull_mask{
        .doc = "Acts on GPUParticles3Ds whose layers share a bit.", .min = 0, .max = kMaxMask};
    const FieldMeta box{.doc = "The box's size in meters, centered on the entity.", .min = 0};
    registry.add<ParticleAttractorSphere3D>()
        .set_doc(
            "Pulls the particles of GPUParticles3Ds inside a sphere, when their process material "
            "has attractor_interaction_enabled; at most 32 attractors act on an emitter.")
        .describe("strength", strength)
        .describe("attenuation", attenuation)
        .describe("directionality", directionality)
        .describe("layer_filter", cull_mask)
        .describe("radius", {.doc = "The sphere's radius in meters.", .min = 0});
    registry.add<ParticleAttractorBox3D>()
        .set_doc("Pulls the particles of GPUParticles3Ds inside a box.")
        .describe("strength", strength)
        .describe("attenuation", attenuation)
        .describe("directionality", directionality)
        .describe("layer_filter", cull_mask)
        .describe("size", box);
    registry.add<ParticleFlowField3D>()
        .set_doc("Pushes the particles of GPUParticles3Ds inside a box along a 3D texture of "
                 "directions; at most 7 vector fields act on an emitter.")
        .describe("texture", {.doc = "Project path of a .png, .jpg or .bmp file cut into slices, "
                                     "each texel's color c pushing along c * 2 - 1 in the box's "
                                     "space; \"\" reads as white."})
        .describe("strength", strength)
        .describe("attenuation", attenuation)
        .describe("directionality", directionality)
        .describe("layer_filter", cull_mask)
        .describe("size", box)
        .describe("slices_horizontal", {.doc = "Slices across the texture.", .min = 1, .max = 256})
        .describe("slices_vertical", {.doc = "Slices down the texture.", .min = 1, .max = 256});

    const FieldMeta collides{.doc = "Collides with GPUParticles3Ds whose layers share a bit.",
                             .min = 0,
                             .max = kMaxMask};
    registry.add<ParticleColliderSphere3D>()
        .set_doc(
            "A sphere the particles of GPUParticles3Ds collide with, when their process material's "
            "collision_mode is rigid or hide_on_contact; at most 32 colliders act on an emitter.")
        .describe("layer_filter", collides)
        .describe("radius", {.doc = "The sphere's radius in meters.", .min = 0});
    registry.add<ParticleColliderBox3D>()
        .set_doc("A box the particles of GPUParticles3Ds collide with.")
        .describe("layer_filter", collides)
        .describe("size", box);
    registry.add<ParticleColliderSdf3D>()
        .set_doc("The shape of the meshes in a box, which the particles of GPUParticles3Ds collide "
                 "with: particles.bake_sdf writes its signed distance field.")
        .describe("layer_filter", collides)
        .describe("size", box)
        .describe("resolution", {.doc = "Cells along the box's longest side.",
                                 .choices = {"16", "32", "64", "128", "256", "512"}})
        .describe("thickness",
                  {.doc = "How far behind a face counts as inside, in cells.", .min = 0})
        .describe("bake_mask",
                  {.doc = "The render layers of the meshes baked.", .min = 0, .max = 0xFFFFFFFF})
        .describe("texture",
                  {.doc = "Project path of the .sdf.png file particles.bake_sdf writes: 16-bit "
                          "gray, each sample a half float's bits; "
                          " collides with nothing."})
        .describe("slices_horizontal", {.doc = "Slices across the texture.", .min = 1, .max = 512})
        .describe("slices_vertical",
                  {.doc = "Slices down the texture, the cells' depth.", .min = 1, .max = 512});
    registry.add<ParticleColliderHeight3D>()
        .set_doc("The ground under a box, drawn from above, which the particles of GPUParticles3Ds "
                 "collide with; one acts on an emitter.")
        .describe("layer_filter", collides)
        .describe("size", box)
        .describe("resolution", {.doc = "Texels along the box's longer side across.",
                                 .choices = {"256", "512", "1024"}})
        .describe("update_mode",
                  {.doc = "Draws the ground again when the box moves, or every tick.",
                   .choices = {"when_moved", "always"}})
        .describe("follow_camera_enabled",
                  {.doc = "Steps the box after the current Camera3D, a meter at a time unscaled."})
        .describe("heightfield_mask",
                  {.doc = "The render layers of the meshes drawn.", .min = 0, .max = kMaxMask});
}

void register_audio_components(ComponentRegistry& registry) {
    const FieldMeta stream{.doc = "Project path of a .wav, .ogg, .mp3 or .audio.json file; \"\" "
                                  "plays nothing."};
    const FieldMeta volume{.doc = "Volume in dB.", .min = -80};
    const FieldMeta pitch{.doc = "Speed and pitch, times the sound's own.", .min = 0.01, .max = 16};
    const FieldMeta playing{.doc = "Whether it plays. Setting it starts the sound from the "
                                   "beginning or stops it; the sound ending sets it to false."};
    const FieldMeta autoplay{.doc = "Plays once the audio system first sees it."};
    const FieldMeta paused{.doc = "Holds its sounds where they are; clearing it resumes them."};
    const FieldMeta polyphony{
        .doc = "Sounds it may play at once; playing again past this stops the oldest.",
        .min = 1,
        .max = 64};
    const FieldMeta bus{.doc = "The bus it plays through, from the project's bus layout; Master "
                               "if there is no such bus."};
    const FieldMeta parameters{
        .doc = "The stream's parameters. Interactive music: switch_to_clip, a clip's name, which "
               "the music moves to as its transition says and which then follows the clip it goes "
               "to. Synchronized streams: stream_<index>_volume_db, a layer's volume."};
    registry.add<SoundPlayer>()
        .set_doc("Plays a sound through a bus, the same wherever the entity is. Emits finished "
                 "when a sound ends.")
        .describe("stream", stream)
        .describe("volume_db", volume)
        .describe("pitch", pitch)
        .describe("playing", playing)
        .describe("autoplay", autoplay)
        .describe("stream_paused", paused)
        .describe("max_polyphony", polyphony)
        .describe("bus", bus)
        .describe("mix_target",
                  {.doc = "Which speakers play it in 3.1, 5.1 and 7.1: the front pair, every "
                          "speaker, or the center and LFE. Stereo plays it on both.",
                   .choices = {"stereo", "surround", "center"}})
        .describe("parameters", parameters);
    registry.add<SoundPlayer2D>()
        .set_doc("Plays a sound at the entity's Transform2D: fading with distance from the "
                 "Listener2D (or the middle of the screen) and panned by its offset across the "
                 "screen. Emits finished when a sound ends.")
        .describe("stream", stream)
        .describe("volume_db", volume)
        .describe("pitch", pitch)
        .describe("playing", playing)
        .describe("autoplay", autoplay)
        .describe("stream_paused", paused)
        .describe("max_distance",
                  {.doc = "Pixels from the listener beyond which it is silent.", .min = 1})
        .describe("attenuation", {.doc = "How fast it fades with distance: volume is (1 - "
                                         "distance / max_distance) to this power.",
                                  .min = 0})
        .describe("max_polyphony", polyphony)
        .describe(
            "panning_strength",
            {.doc = "Times the project's audio.panning_strength_2d; 0 for no panning.", .min = 0})
        .describe("bus", bus)
        .describe("zone_mask", {.doc = "Zone2D layers, as bits, whose bus_override "
                                       "changes its bus while it is inside; the first such area "
                                       "by ID wins. 0 ignores areas."})
        .describe("parameters", parameters);
    registry.add<Listener2D>()
        .set_doc("Where SoundPlayer2D sounds are heard from, at its Transform2D and turned with "
                 "it. The first current one by ID is used; with none, the middle of the viewport.")
        .describe("current", {.doc = "Whether it is the listener."});
    const FieldMeta doppler{.doc = "Follows how fast it moves for doppler: \"idle_step\" and "
                                   "\"physics_step\" both measure it each tick.",
                            .choices = {"disabled", "idle_step", "physics_step"}};
    registry.add<SoundPlayer3D>()
        .set_doc("Plays a sound at the entity's Transform3D, heard from the Listener3D or else the "
                 "current Camera3D: quieter and muffled with distance, panned by where it is "
                 "around the listener, muffled outside its emission cone, pitched by doppler, and "
                 "routed by an Zone3D it is in. Emits finished when a sound ends.")
        .describe("stream", stream)
        .describe(
            "attenuation_model",
            {.doc = "How it fades with distance: as 1 / distance, 1 / distance squared, "
                    "by 20 dB each time the distance is multiplied by e, or not at all.",
             .choices = {"inverse_distance", "inverse_square_distance", "logarithmic", "disabled"}})
        .describe("volume_db", volume)
        .describe("reference_distance",
                  {.doc = "Meters from the listener at which it is at volume_db; "
                          "larger carries farther.",
                   .min = 0.01})
        .describe("max_volume_db",
                  {.doc = "The loudest it gets close up, in decibels.", .min = -24, .max = 6})
        .describe("pitch", pitch)
        .describe("playing", playing)
        .describe("autoplay", autoplay)
        .describe("stream_paused", paused)
        .describe("max_distance",
                  {.doc = "Meters from the listener beyond which it is silent, fading to it "
                          "linearly; 0 for no limit.",
                   .min = 0})
        .describe("max_polyphony", polyphony)
        .describe(
            "panning_strength",
            {.doc = "Times the project's audio.panning_strength_3d; 0 for no panning.", .min = 0})
        .describe("bus", bus)
        .describe("zone_mask", {.doc = "Zone3D layers, as bits, whose bus_override and "
                                       "reverb bus apply while it is inside; the first such "
                                       "area by ID wins. 0 ignores areas."})
        .describe("emission_angle_enabled",
                  {.doc = "Muffles it for listeners outside a cone down the entity's -z."})
        .describe("emission_angle_degrees",
                  {.doc = "The cone's half angle, in degrees.", .min = 0.1, .max = 90})
        .describe("emission_angle_filter_attenuation_db",
                  {.doc = "How much the high-shelf filter takes off outside the cone, in "
                          "decibels.",
                   .min = -80,
                   .max = 0})
        .describe("attenuation_filter_cutoff_hz",
                  {.doc = "Where the high-shelf filter that muffles it starts, in hertz.",
                   .min = 1,
                   .max = 20500})
        .describe("attenuation_filter_db",
                  {.doc = "How much the filter takes off as distance silences it, in "
                          "decibels.",
                   .min = -80,
                   .max = 0})
        .describe("doppler_tracking", doppler)
        .describe("parameters", parameters)
        .describe("occlusion_enabled",
                  {.doc = "Makes it quieter and muffled while a physics body is between it and "
                          "the listener, as each tick's ray from the listener finds."})
        .describe("occlusion_mask",
                  {.doc = "Physics layers, as bits, whose bodies block it. The player's and "
                          "listener's own bodies and their parents' never do."})
        .describe(
            "occlusion_volume_db",
            {.doc = "How much quieter it is while blocked, in decibels.", .min = -80, .max = 0})
        .describe("occlusion_filter_db",
                  {.doc = "How much more the high-shelf filter takes off while blocked, in "
                          "decibels.",
                   .min = -80,
                   .max = 0})
        .describe(
            "occlusion_fade_seconds",
            {.doc = "Seconds it takes to go from clear to blocked or back; 0 at once.", .min = 0});
    registry.add<Listener3D>()
        .set_doc("Where SoundPlayer3D sounds are heard from, at its Transform3D and turned with "
                 "it, in place of the current Camera3D. The first current one by ID is used, else "
                 "the first one.")
        .describe("current", {.doc = "Makes it the listener."})
        .describe("doppler_tracking", doppler);
    registry.add<Subtitles>()
        .set_doc("Subtitles for what a SoundPlayer, SoundPlayer2D, SoundPlayer3D or Video on the "
                 "same entity plays: each line shows on every SubtitleDisplay while the sound is "
                 "between its start and end.")
        .describe("file", {.doc = "Project path of a .subtitles.json, .srt or .vtt file; \"\" "
                                  "for none."});
    registry.add<SubtitleDisplay>()
        .set_doc("Shows the subtitle lines playing in the entity's Label, oldest first, each "
                 "translated into the world's language; captions show in brackets.")
        .describe("captions", {.doc = "Also show captions, the lines that describe sounds, for "
                                      "players who can't hear them."})
        .describe("speaker_names", {.doc = "Put the speaker's name before a line."})
        .describe("max_lines", {.doc = "The newest lines shown at once.", .min = 1, .max = 8});
}

// The solid shapes. Every one ends with the common solid fields, added by shape().
void register_path_components(ComponentRegistry& registry) {
    const FieldMeta progress{.doc = "How far along the curve, wrapped round it with loop or kept "
                                    "on it; the path_follow system writes back where it ends up."};
    const FieldMeta cubic_interp{.doc = "Moves between baked points on a curve rather than a "
                                        "line."};
    const FieldMeta loop{.doc = "Progress past either end goes round to the other."};
    registry.add<Spline2D>()
        .set_doc("A curve of Bezier segments in the entity's space; SplineFollower2D children move "
                 "along it.")
        .describe("points", {.doc = "Points as {\"position\", \"in\", \"out\"} in pixels, in "
                                    "and out the control handles before and after each, "
                                    "relative to it."})
        .describe("bake_interval",
                  {.doc = "Pixels between the points the curve is baked into.", .min = 0.01});
    describe_members(*registry.find_mutable("Spline2D"), "points[]",
                     {{"position", {.doc = "Where it is, as [x, y] pixels."}},
                      {"in", {.doc = "The control handle before it, relative to it."}},
                      {"out", {.doc = "The control handle after it, relative to it."}}});
    registry.add<SplineFollower2D>()
        .set_doc("Places the entity on its Transform2D parent's Spline2D curve each tick.")
        .describe("progress", progress)
        .describe("h_offset", {.doc = "Pixels along the curve."})
        .describe("v_offset", {.doc = "Pixels across the curve."})
        .describe("rotates", {.doc = "Turns it so +x faces the way the curve goes."})
        .describe("cubic_interp", cubic_interp)
        .describe("loop", loop);
    registry.add<Spline3D>()
        .set_doc("A curve of Bezier segments in the entity's space; SplineFollower3D children and "
                 "SolidExtrusion3D's path mode use it.")
        .describe("points", {.doc = "Points as {\"position\", \"in\", \"out\", \"tilt\"} in "
                                    "meters, in and out the control handles before and after "
                                    "each, relative to it, and tilt the radians it rolls there."})
        .describe("closed", {.doc = "Adds a segment from the last point back to the first."})
        .describe("bake_interval",
                  {.doc = "Meters between the points the curve is baked into.", .min = 0.01})
        .describe("up_vector_enabled",
                  {.doc = "Carries an up vector along the curve, for \"oriented\" followers "
                          "and rolling along it."});
    describe_members(*registry.find_mutable("Spline3D"), "points[]",
                     {{"position", {.doc = "Where it is, as [x, y, z] meters."}},
                      {"in", {.doc = "The control handle before it, relative to it."}},
                      {"out", {.doc = "The control handle after it, relative to it."}},
                      {"tilt", {.doc = "Radians the curve rolls there about the way it goes."}}});
    registry.add<SplineFollower3D>()
        .set_doc("Places the entity on its Transform3D parent's Spline3D curve each tick.")
        .describe("progress", progress)
        .describe("h_offset", {.doc = "Meters to the side of the curve."})
        .describe("v_offset", {.doc = "Meters up from the curve."})
        .describe("rotation_mode",
                  {.doc = "Which ways it turns with the curve: not at all, about y, about x and "
                          "y, every way, or every way with the curve's up vectors.",
                   .choices = {"none", "y", "xy", "xyz", "oriented"}})
        .describe("use_model_front", {.doc = "Faces +z along the curve instead of -z."})
        .describe("cubic_interp", cubic_interp)
        .describe("loop", loop)
        .describe("tilt_enabled", {.doc = "Rolls it by the curve's tilt."});
    registry.add<SplineMesh3D>()
        .set_doc("A model bent along a Spline3D's curve, as Unreal's SplineMeshComponent: fences, "
                 "pipes, rails and roads. Its forward_axis lies along the curve from start to end, "
                 "in copies end to end or one stretched copy; it draws in the path's space, "
                 "where the path is. The model needs vertices along that axis to bend smoothly.")
        .describe("mesh", {.doc = "The model file it bends: a .gltf, .glb, .obj, .fbx, .blend "
                                  "or .model.json file."})
        .describe("path", {.doc = "ID of the entity whose Spline3D it bends along; left out, "
                                  "its own, else its parent's."})
        .describe("forward_axis",
                  {.doc = "The model's axis laid along the curve.", .choices = {"x", "y", "z"}})
        .describe("mode", {.doc = "Copies of the model end to end, as many as fit, stretched to "
                                  "fill (\"tile\"), or one copy over the whole stretch "
                                  "(\"stretch\").",
                           .choices = {"tile", "stretch"}})
        .describe("start", {.doc = "Meters along the curve where it starts.", .min = 0})
        .describe("end", {.doc = "Meters along the curve where it ends; below 0, the curve's "
                                 "end."})
        .describe("start_scale", {.doc = "Its cross-section's scale at start, across and up."})
        .describe("end_scale", {.doc = "Its cross-section's scale at end; it blends between."})
        .describe("start_roll", {.doc = "Radians it rolls about the curve at start, added to "
                                        "the curve's tilt."})
        .describe("end_roll", {.doc = "Radians it rolls at end; it blends between."})
        .describe("layers", {.doc = "The render layers it draws in, as Model3D's."})
        .describe("cast_shadow", {.doc = "Which shadows it casts, as Model3D's.",
                                  .choices = {"off", "on", "double_sided", "shadows_only"}});
}

void register_csg_components(ComponentRegistry& registry) {
    const auto shape = [](ComponentType& type) {
        type.describe("operation",
                      {.doc = "How it combines with what comes before it in its CSG parent: "
                              "added to it, only where they overlap, or cut out of it.",
                       .choices = {"union", "intersection", "subtraction"}})
            .describe("calculate_tangents", {.doc = "Makes tangents, which normal maps need."})
            .describe("use_collision", {.doc = "A root shape is a static body of its triangles."})
            .describe("collision_layer", {.doc = "The root's physics layers."})
            .describe("collision_mask", {.doc = "The layers the root's body collides with."})
            .describe("layers", {.doc = "The root's render layers, as Model3D's."})
            .describe("cast_shadow", {.doc = "Which shadows the root casts, as Model3D's.",
                                      .choices = {"off", "on", "double_sided", "shadows_only"}});
    };
    const FieldMeta flip_faces{.doc = "Its faces point in, so its inside shows."};
    const FieldMeta smooth_faces{.doc = "Shades smoothly across its faces' edges."};
    const FieldMeta sides{.doc = "Faces around its axis.", .min = 3};
    shape(registry.add<SolidGroup3D>().set_doc(
        "A CSG shape with no shape of its own, only its children's."));
    shape(
        registry.add<SolidBox3D>()
            .set_doc("A box centered on the entity.")
            .describe("size", {.doc = "Width, height and depth in meters, as [x, y, z].", .min = 0})
            .describe("flip_faces", flip_faces));
    shape(registry.add<SolidSphere3D>()
              .set_doc("A sphere centered on the entity.")
              .describe("radius", {.doc = "Meters.", .min = 0.001})
              .describe("radial_segments", {.doc = "Faces around y.", .min = 4})
              .describe("rings", {.doc = "Rows of faces from pole to pole.", .min = 1})
              .describe("smooth_faces", smooth_faces)
              .describe("flip_faces", flip_faces));
    shape(registry.add<SolidCylinder3D>()
              .set_doc("A cylinder along y centered on the entity, or a cone pointing up.")
              .describe("radius", {.doc = "Meters.", .min = 0.001})
              .describe("height", {.doc = "Meters along y.", .min = 0.001})
              .describe("sides", sides)
              .describe("cone", {.doc = "Its top is a point."})
              .describe("smooth_faces", smooth_faces)
              .describe("flip_faces", flip_faces));
    shape(registry.add<SolidTorus3D>()
              .set_doc("A ring around y.")
              .describe("inner_radius", {.doc = "Meters from the center to its inside.", .min = 0})
              .describe("outer_radius", {.doc = "Meters from the center to its outside.", .min = 0})
              .describe("sides", sides)
              .describe("ring_sides", {.doc = "Faces around its tube.", .min = 3})
              .describe("smooth_faces", smooth_faces)
              .describe("flip_faces", flip_faces));
    shape(
        registry.add<SolidExtrusion3D>()
            .set_doc("A polygon in the entity's xy plane pushed along -z, turned around y or "
                     "pushed along a Spline3D.")
            .describe("polygon",
                      {.doc = "Corners in meters, as [[x, y], ...]; at least 3, its edges not "
                              "crossing."})
            .describe("mode", {.doc = "\"depth\" pushes it depth along -z; \"spin\" turns it "
                                      "spin_degrees around y; \"path\" pushes it along "
                                      "path's curve.",
                               .choices = {"depth", "spin", "path"}})
            .describe("depth", {.doc = "Meters along -z, in depth mode.", .min = 0.001})
            .describe(
                "spin_degrees",
                {.doc = "How far it turns, in spin mode; 360 closes it.", .min = 0.01, .max = 360})
            .describe("spin_sides", {.doc = "Steps it turns in, in spin mode.", .min = 3})
            .describe("path", {.doc = "ID of the entity whose Spline3D it follows, in path "
                                      "mode."})
            .describe("path_interval_type",
                      {.doc = "Cuts the path every path_interval meters (\"distance\") or "
                              "every path_interval of its points (\"subdivide\").",
                       .choices = {"distance", "subdivide"}})
            .describe("path_interval", {.doc = "Meters or points between cuts.", .min = 0.01})
            .describe(
                "path_simplify_angle",
                {.doc = "Joins cuts that turn less than this many degrees.", .min = 0, .max = 180})
            .describe("path_rotation",
                      {.doc = "\"polygon\" keeps it facing -z; \"path\" turns it with the "
                              "path; \"path_follow\" also rolls it with the path's up vectors "
                              "and tilt.",
                       .choices = {"polygon", "path", "path_follow"}})
            .describe("path_rotation_accurate",
                      {.doc = "Turns it by the curve's own directions instead of the line "
                              "between cuts."})
            .describe("path_local",
                      {.doc = "Starts at the SolidExtrusion3D instead of where the path is in the "
                              "world."})
            .describe("path_continuous_u",
                      {.doc = "Texture u runs along the whole path instead of 0 to 1 on each "
                              "piece."})
            .describe("path_u_distance",
                      {.doc = "Meters of path per texture repeat with path_continuous_u; 0 "
                              "stretches it over the path.",
                       .min = 0})
            .describe("path_joined", {.doc = "Joins the end to the start instead of capping both."})
            .describe("smooth_faces", smooth_faces)
            .describe("flip_faces", flip_faces));
    shape(
        registry.add<SolidMesh3D>()
            .set_doc(
                "A closed mesh as a CSG shape: a model's meshes, or the entity's primitive mesh.")
            .describe(
                "mesh",
                {.doc =
                     "Project path of a .gltf, .glb, .obj, .fbx, .blend or .model.json model, its "
                     "meshes placed as its nodes place them at rest, with its "
                     "materials unless the entity has a Surface3D; \"\" for "
                     "the entity's BoxGeometry, SphereGeometry, CylinderGeometry, CapsuleGeometry, "
                     "PrismGeometry or TorusGeometry."})
            .describe("flip_faces", flip_faces));
}

void register_network_components(ComponentRegistry& registry) {
    registry.add<NetSpawner>()
        .set_doc("Spawns, on every peer, the entities its multiplayer authority places under "
                 "spawn_path that extend one of spawnable_scenes, and despawns them when they go.")
        .describe("spawnable_scenes",
                  {.doc = "Prefab or scene files whose instances it spawns, by index."})
        .describe("spawn_path", {.doc = "ID of the entity whose Transform2D or Transform3D "
                                        "children it spawns and despawns."})
        .describe("spawn_limit",
                  {.doc = "How many it may have spawned at once; 0 for no limit.", .min = 0});
    registry.add<NetSync>()
        .set_doc("Replicates its root entity's properties from its multiplayer authority to the "
                 "peers it is visible to.")
        .describe("root_path", {.doc = "ID of the entity it replicates; null for its own entity."})
        .describe("replication_interval",
                  {.doc = "Seconds of world time between syncs of the \"always\" properties; 0 "
                          "for every tick.",
                   .min = 0.0})
        .describe("delta_interval", {.doc = "Seconds of world time between looks for changes "
                                            "to the \"on_change\" properties; 0 for every tick.",
                                     .min = 0.0})
        .describe("public_visibility",
                  {.doc = "Visible to every peer, not only those set visible in code."})
        .describe("visibility_update_mode",
                  {.doc = "When visibility filters are checked again: every tick before the "
                          "game's systems, after physics, or only when asked.",
                   .choices = {"idle", "physics", "none"}})
        .describe("properties",
                  {.doc = "What it replicates: each {\"path\": \"Component/field\", \"spawn\", "
                          "\"replication_mode\": \"never\" | \"always\" | \"on_change\"}."});
    describe_members(
        *registry.find_mutable("NetSync"), "properties[]",
        {{"path",
          {.doc = "\"Component/field\", or part of one (\"Transform2D/position/x\"), on "
                  "the root."}},
         {"spawn", {.doc = "Sent with the entity when a NetSpawner spawns it."}},
         {"replication_mode",
          {.doc = "\"never\", \"always\" (in every sync, unreliably) or "
                  "\"on_change\" (reliably, when it changes)."}}});
    registry.add<NetPredict>()
        .set_doc("Client-side prediction: its controller runs its inputs at once and corrects "
                 "itself from the server's state; other peers show the server's states, "
                 "interpolated.")
        .describe("function",
                  {.doc = "The prediction function that runs an input, as the game's code named "
                          "it with add_prediction."})
        .describe("controller",
                  {.doc = "The peer whose inputs drive it; 0 for the server's own.", .min = 0})
        .describe("state", {.doc = "What the server sends back: \"Component/field\" paths, or "
                                   "parts of one, such as \"Transform2D/position\"."})
        .describe("tolerance",
                  {.doc = "The largest difference between the prediction and the server's state "
                          "taken as right.",
                   .min = 0.0})
        .describe("history",
                  {.doc = "The most inputs kept waiting for the server.", .min = 1, .max = 1024})
        .describe("interpolation",
                  {.doc = "Seconds other peers show it behind the server; 0 shows the newest "
                          "state.",
                   .min = 0.0,
                   .max = 2.0})
        .describe("enabled", {.doc = "Predicts and sends states."});
    registry.add<NetRewind>()
        .set_doc("Lag compensation: the server keeps where it was, so a client's shot is checked "
                 "against where that client saw it.")
        .describe("seconds",
                  {.doc = "How far back the server keeps its place.", .min = 0.0, .max = 10.0});
}

void register_gridmap_components(ComponentRegistry& registry) {
    registry.add<BlockMap3D>()
        .set_doc("Items of a .blocks.json mesh library in a grid of cells in the entity's space: "
                 "each cell draws its item's mesh, collides as its shapes and, with "
                 "bake_navigation, is a navigation region of its navigation mesh.")
        .describe("blocks", {.doc = "Project path of a .blocks.json file."})
        .describe("cell_size", {.doc = "A cell's size in meters, as [x, y, z].", .min = 0.001})
        .describe("cell_octant_size",
                  {.doc = "Cells along each side of the blocks drawn and rebuilt together.",
                   .min = 1,
                   .max = 1024})
        .describe("cell_center_x", {.doc = "Moves items half a cell along x, to cells' centers."})
        .describe("cell_center_y", {.doc = "Moves items half a cell along y, to cells' centers."})
        .describe("cell_center_z", {.doc = "Moves items half a cell along z, to cells' centers."})
        .describe("cell_scale", {.doc = "Scales each cell's item."})
        .describe("collision_layer", {.doc = "The physics layers its cells' shapes are in."})
        .describe("collision_mask", {.doc = "The layers its shapes collide with."})
        .describe("friction", {.doc = "Its physics material's friction.", .min = 0, .max = 1})
        .describe("bounce", {.doc = "Its physics material's bounce.", .min = 0, .max = 1})
        .describe("bake_navigation",
                  {.doc = "Each cell whose item has a navigation mesh is a navigation region of "
                          "it."})
        .describe("legend",
                  {.doc = "Key -> item: the item's name, then \":\" and one of the 24 orientations "
                          "if it is turned, such as \"wall:16\" (turned 90 degrees about y)."})
        .describe("floors",
                  {.doc = "Cells by height, each {\"y\", \"origin\": [x, z], \"rows\"}: rows of "
                          "keys toward +x, each row one cell further toward +z, \".\" for an "
                          "empty cell."});
    describe_members(
        *registry.find_mutable("BlockMap3D"), "floors[]",
        {{"y", {.doc = "The cells' height, in cells."}},
         {"origin", {.doc = "[x, z] of the cell the first key of the first row stands for."}},
         {"rows",
          {.doc = "Keys of the legend toward +x, each row one cell further toward +z; "
                  "\".\" for an empty cell."}}});
}

void register_terrain_components(ComponentRegistry& registry) {
    registry.add<Terrain3D>()
        .set_doc("A heightmap terrain: heights a cell apart from a 16-bit PNG, four ground "
                 "textures weighed by a splat map and tinted by a color map whose alpha cuts "
                 "holes, drawn in chunks coarser with distance, colliding as a height field and "
                 "walked on by navigation bakes.")
        .describe("heightmap", {.doc = "Project path of a .height.png file, 16-bit gray; one that "
                                       "doesn't exist yet is flat."})
        .describe("resolution", {.doc = "Heights along each side, which every map's size "
                                        "matches: a power of two plus one.",
                                 .min = 65,
                                 .max = 4097})
        .describe("height_range",
                  {.doc = "The heights in meters the heightmap's 0 and 65535 stand for, as "
                          "[low, high]."})
        .describe("splatmap", {.doc = "Project path of a PNG whose R, G, B and A weigh the four "
                                      "textures; one that doesn't exist yet is the first."})
        .describe("colormap", {.doc = "Project path of a PNG that tints the textures, its alpha "
                                      "under 0.5 a hole; one that doesn't exist yet is white."})
        .describe("textures",
                  {.doc = "Up to 4 ground textures, each {\"albedo_bump\", \"normal_roughness\", "
                          "\"uv_scale\", \"colormap_opacity\"}: an sRGB albedo with its bump in "
                          "alpha, an OpenGL-style normal map with roughness in alpha (\"\" is "
                          "flat and rough), cells a repeat covers (20) and how much the color "
                          "map tints it (1)."})
        .describe("depth_blending",
                  {.doc = "Where textures meet, the one whose bump stands higher shows, as "
                          "Terrain3D's depth blending."})
        .describe("specular", {.doc = "How bright highlights are.", .min = 0, .max = 1})
        .describe("map_scale", {.doc = "Meters a cell covers along x and z, and what heights are "
                                       "multiplied by, as [x, y, z].",
                                .min = 0.01})
        .describe("centered", {.doc = "Its middle, not its corner, is at the entity."})
        .describe("chunk_size", {.doc = "Cells along each side of a chunk drawn at one level of "
                                        "detail: 16, 32 or 64.",
                                 .min = 16,
                                 .max = 64})
        .describe("lod_scale", {.doc = "How far each level of detail reaches, in chunks of its "
                                       "size; higher draws more detail further away.",
                                .min = 2,
                                .max = 5})
        .describe("collision_enabled", {.doc = "Collides as a static height field."})
        .describe("collision_layer", {.doc = "The physics layers it is in."})
        .describe("collision_mask", {.doc = "The layers it collides with."})
        .describe("friction", {.doc = "Its physics material's friction.", .min = 0, .max = 1})
        .describe("bounce", {.doc = "Its physics material's bounce.", .min = 0, .max = 1})
        .describe("render_layers", {.doc = "Render layers, as Model3D's layers."})
        .describe("cast_shadow", {.doc = "Which shadows it casts, as Model3D's.",
                                  .choices = {"off", "on", "double_sided", "shadows_only"}})
        .describe("craters",
                  {.doc = "Craters blasts left (damage.apply's explosive damage, with a "
                          "Destructible3D whose profile carves), cut into its heights oldest "
                          "first: a bowl with its rim thrown up around it."})
        .describe("craters[].center", {.doc = "Cells along x and z from the map's corner."})
        .describe("craters[].radius", {.doc = "Cells across from its middle to its rim.", .min = 0})
        .describe("craters[].depth",
                  {.doc = "Meters its middle goes down, before map_scale's y.", .min = 0});
    describe_members(
        *registry.find_mutable("Terrain3D"), "textures[]",
        {{"albedo_bump",
          {.doc = "Project path of an sRGB albedo image with its bump in alpha; "
                  "\"\" is white."}},
         {"normal_roughness",
          {.doc = "Project path of an OpenGL-style normal map with roughness "
                  "in alpha; \"\" is flat and rough."}},
         {"uv_scale", {.doc = "Cells one repeat of the texture covers."}},
         {"colormap_opacity", {.doc = "How much the color map tints it, from 0 to 1."}}});
}

void register_3d_components(ComponentRegistry& registry) {
    const FieldMeta flip_faces{.doc = "Turns its faces inside out, so its inside shows."};
    const FieldMeta subdivide{.doc = "Extra cuts across each face along this axis.", .min = 0};
    const FieldMeta radial{.doc = "Corners around its axis.", .min = 4};
    const FieldMeta orientation{.doc = "The axis it faces.", .choices = {"x", "y", "z"}};
    const FieldMeta offset{.doc = "Moves its corners from the entity, in meters, as [x, y, z]."};
    const FieldMeta channel{.doc = "The texture's channel it reads.",
                            .choices = {"red", "green", "blue", "alpha", "gray"}};
    const FieldMeta texture{.doc = "Project path of a PNG, BMP or KTX2 file; \"\" for none."};
    const FieldMeta color{.doc = "Color as [r, g, b, a] from 0 to 1, sRGB.", .min = 0, .max = 1};
    const FieldMeta energy{.doc = "Multiplies its color.", .min = 0};
    const FieldMeta light_specular{
        .doc = "How bright its highlights on shiny surfaces are.", .min = 0, .max = 16};
    const FieldMeta light_negative{.doc = "Takes light away instead of adding it."};
    const FieldMeta light_cull_mask{.doc = "Lights meshes whose layers share a bit."};
    const FieldMeta range{.doc = "How far it reaches, in meters.", .min = 0};
    const FieldMeta attenuation{.doc = "How it fades with distance: 1 as light does, 0 not at all.",
                                .min = -10};
    const FieldMeta shadow_bias{
        .doc = "Pushes shadow map depths away from the light, against acne.", .min = 0, .max = 10};
    const FieldMeta shadow_normal_bias{
        .doc = "Moves lit points along their normals, in shadow map texels, against acne.",
        .min = 0,
        .max = 10};
    const FieldMeta shadow_reverse_cull_face{
        .doc = "Shadow maps draw the faces meshes cull and cull the rest."};
    const FieldMeta shadow_opacity{
        .doc = "How dark its shadows are: 0 casts none, 1 a full one.", .min = 0, .max = 1};
    const FieldMeta shadow_caster_mask{.doc = "Meshes whose layers share a bit cast its shadows."};
    const FieldMeta transmittance_bias{.doc = "Clustered renderer: moves points into its shadow "
                                              "map, for subsurface materials' transmittance.",
                                       .min = -16,
                                       .max = 16};

    registry.add<Model3D>()
        .set_doc("Draws the entity's primitive mesh (BoxGeometry, SphereGeometry, ...) at its "
                 "Transform3D, with its Surface3D if it has one; or a model's meshes.")
        .describe("mesh", {.doc = "Project path of a .gltf, .glb, .obj, .fbx, .blend or "
                                  ".model.json model drawn in place of a "
                                  "primitive mesh, with its materials unless the entity has a "
                                  "Surface3D; \"\" for none."})
        .describe("layers", {.doc = "Render layers: cameras whose layer_filter and lights whose "
                                    "lit_layers share a bit see and light it."})
        .describe("cast_shadow",
                  {.doc = "Which shadows it casts: those of lights whose shadow_caster_mask "
                          "shares a bit with its layers, culled as its material culls; "
                          "double_sided culls no faces; shadows_only casts but isn't seen.",
                   .choices = {"off", "on", "double_sided", "shadows_only"}})
        .describe(
            "lighting_mode",
            {.doc = "\"static\" meshes are baked into a BakedLighting3D's lightmap and lit by "
                    "it, and voxelized by a VoxelLighting3D's bake; \"dynamic\" ones take ambient "
                    "light from its light probes; \"disabled\" ones from neither.",
             .choices = {"disabled", "static", "dynamic"}})
        .describe("lightmap_texel_scale",
                  {.doc = "Times the texels across its lightmap.", .min = 0.01, .max = 10.0})
        .describe("lod_bias", {.doc = "Times its size when picking a model's coarser LODs: "
                                      "above 1 keeps detail further away.",
                               .min = 0.001})
        .describe("virtualized",
                  {.doc = "Research: draws a model's surfaces as a hierarchy of clusters cut for "
                          "the camera, so detail follows distance across a surface, in place of "
                          "its LODs. Skinned and lightmapped surfaces draw as they are."})
        .describe("skip_occlusion", {.doc = "Always drawn: OccluderInstance3Ds never hide it."})
        .describe("material",
                  {.doc = "Project path of a spatial .material.json file (a game's shader) or a "
                          ".standard_material.json file drawn in place of every surface's "
                          "material, before a Surface3D; \"\" for none."})
        .describe("material_params",
                  {.doc = "Values for the spatial material's params by name, replacing their "
                          "defaults, e.g. {\"speed\": 2}."})
        .describe("blend_shapes",
                  {.doc = "Weights of the model's blend shapes (morph targets) by name, e.g. "
                          "{\"smile\": 0.5}: a name moves that shape in every mesh of the model, "
                          "and shapes not named keep their mesh's weight; 0 leaves a shape out and "
                          "1 applies it whole. Animations blend from these."});
    registry.add<VisibilityRange3D>()
        .set_doc("Draws the entity's meshes only within a range of distances from the camera to "
                 "its origin; with a parent, only while the camera is nearer the parent than the "
                 "parent's begin, so a coarse stand-in that hlod.build makes takes its place "
                 "further away.")
        .describe("begin", {.doc = "Hidden while the camera is nearer than this.", .min = 0})
        .describe("end", {.doc = "Hidden from this distance on; 0: no far end.", .min = 0})
        .describe("parent", {.doc = "The stand-in drawn in its place: it draws only while the "
                                    "camera is nearer the parent than the parent's begin; null: "
                                    "none."});
    registry.add<MeshBlend3D>()
        .set_doc("Blends the entity's meshes into the other blending meshes they cross, in the "
                 "clustered renderer with rendering.mesh_blend on: each one's surface fades into "
                 "the other's across the seam instead of meeting at a hard line.")
        .describe("enabled", {.doc = "Whether its meshes blend."})
        .describe("profile", {.doc = "The rendering.mesh_blend profile it starts from: small, "
                                     "medium, large, extra_large or one the project adds."})
        .describe("size", {.doc = "How far each side of a seam the blend reaches, in meters; 0 "
                                  "takes the profile's.",
                           .min = 0})
        .describe("sharpness", {.doc = "How steep the blend is: 1 across the whole size, 2 across "
                                       "half of it; 0 takes the profile's.",
                                .min = 0})
        .describe("noise", {.doc = "How much world-space noise breaks up the seam, 0 to 1; below "
                                   "0 takes the profile's.",
                            .max = 1})
        .describe("bias", {.doc = "Added to the profile's lean: the side with the higher bias "
                                  "spreads onto the other.",
                           .min = -1,
                           .max = 1})
        .describe("strength",
                  {.doc = "Times the profile's strength; 0 leaves the seam hard.", .min = 0})
        .describe("group", {.doc = "Entities in the same group (above 0) never blend with each "
                                   "other; 0: a group of its own."})
        .describe("blend_layers", {.doc = "The blend layers it is on."})
        .describe("blend_mask", {.doc = "The blend layers it blends with: two meshes blend only "
                                        "when each one's mask shares a bit with the other's "
                                        "layers."});
    registry.add<VirtualTexture3D>()
        .set_doc("A runtime virtual texture: caches the ground of an area drawn from above in "
                 "tiles, finer near the camera, which terrains on its layers draw from in place "
                 "of blending their layers. Decals under it draw into its tiles, and only there.")
        .describe("size", {.doc = "Meters along x and z, centered on its origin; never turned.",
                           .min = 0.01})
        .describe(
            "resolution",
            {.doc = "Texels across its finest level: a power of two.", .min = 256, .max = 65536})
        .describe("tile_size", {.doc = "Texels across a tile.", .choices = {"64", "128", "256"}})
        .describe(
            "max_tiles",
            {.doc = "Tiles kept baked; the least recently drawn go first.", .min = 1, .max = 4096})
        .describe("tiles_per_frame",
                  {.doc = "The most tiles it bakes in a frame, coarser ones drawing meanwhile; 0 "
                          "bakes all it needs.",
                   .min = 0})
        .describe("layers", {.doc = "Terrains whose render_layers share a bit draw from it."});
    registry.add<ModelInstances3D>()
        .set_doc("Draws a model once per instance, each placed by its own transform in the "
                 "entity's space; scatter.run makes them.")
        .describe("mesh", {.doc = "Project path of the model each instance draws, as "
                                  "Model3D's mesh."})
        .describe("instances", {.doc = "Each instance as {\"position\", \"rotation\", "
                                       "\"scale\"}, a Transform3D's fields in the entity's "
                                       "space."})
        .describe("instances[].position", {.doc = "Where the instance is in the entity's space, "
                                                  "as [x, y, z] meters."})
        .describe("instances[].rotation",
                  {.doc = "Its rotation in radians about each axis, in YXZ order, as [x, y, z]."})
        .describe("instances[].scale", {.doc = "Its scale on each axis, as [x, y, z]."})
        .describe("visible_instance_count",
                  {.doc = "How many instances draw, from the first; -1 for all.", .min = -1})
        .describe("layers", {.doc = "Render layers, as Model3D's."})
        .describe("cast_shadow", {.doc = "Which shadows it casts, as Model3D's.",
                                  .choices = {"off", "on", "double_sided", "shadows_only"}})
        .describe("lod_bias", {.doc = "As Model3D's.", .min = 0.001});
    registry.add<Foliage3D>()
        .set_doc("Painted plants and rocks, after Unreal's foliage: each group's instances draw "
                 "their .foliage.json type's model, bend in WindSource3Ds' wind, part for "
                 "character and rigid bodies and block them as the type says. foliage.paint and "
                 "foliage.erase brush them on and off.")
        .describe("groups", {.doc = R"(Each type's instances, as {"type", "instances"}.)"})
        .describe("groups[].type", {.doc = "Project path of the .foliage.json file they are."})
        .describe("groups[].instances",
                  {.doc = "Seven numbers an instance: x, y, z, rotation x, y, z in radians and "
                          "scale, in the entity's space."})
        .describe("layers", {.doc = "Render layers, as Model3D's."})
        .describe("collision_layer", {.doc = "The physics layers instances whose type has "
                                             "collision are on."})
        .describe("collision_mask", {.doc = "The physics layers they scan, as a static body's."})
        .describe("lod_bias", {.doc = "As Model3D's.", .min = 0.001});
    registry.add<Skeleton3D>()
        .set_doc("Poses bones of the model the entity's Model3D draws, by name, in place of their "
                 "animation or rest pose.")
        .describe("bone_positions",
                  {.doc = "Bone name -> position in its parent's space, as [x, y, z] meters."})
        .describe("bone_rotations", {.doc = "Bone name -> rotation in its parent's space, as "
                                            "Transform3D's: radians about each axis."})
        .describe("bone_scales", {.doc = "Bone name -> scale, as [x, y, z]."})
        .describe("show_rest_only",
                  {.doc = "Shows the rest pose, leaving out animations and these maps."});
    register_ik_components(registry);
    registry.add<BoxGeometry>()
        .set_doc("A box centered on the entity; Model3D draws it.")
        .describe("size", {.doc = "Width, height and depth in meters, as [x, y, z].", .min = 0})
        .describe("subdivide_width", subdivide)
        .describe("subdivide_height", subdivide)
        .describe("subdivide_depth", subdivide)
        .describe("flip_faces", flip_faces);
    registry.add<SphereGeometry>()
        .set_doc("A sphere; Model3D draws it.")
        .describe("radius", {.doc = "Meters around y.", .min = 0.001})
        .describe("height", {.doc = "Meters along y; twice radius is round.", .min = 0.001})
        .describe("radial_segments", radial)
        .describe("rings", {.doc = "Rows of corners from top to bottom.", .min = 1})
        .describe("is_hemisphere", {.doc = "Only its top half, closed underneath."})
        .describe("flip_faces", flip_faces);
    registry.add<CylinderGeometry>()
        .set_doc("A cylinder or cone along y; Model3D draws it.")
        .describe("top_radius", {.doc = "Meters; 0 makes a cone.", .min = 0})
        .describe("bottom_radius", {.doc = "Meters; 0 makes a cone.", .min = 0})
        .describe("height", {.doc = "Meters along y.", .min = 0.001})
        .describe("radial_segments", radial)
        .describe("rings", {.doc = "Extra rows of corners along its side.", .min = 0})
        .describe("cap_top", {.doc = "Closes its top."})
        .describe("cap_bottom", {.doc = "Closes its bottom."})
        .describe("flip_faces", flip_faces);
    registry.add<CapsuleGeometry>()
        .set_doc("A capsule along y; Model3D draws it.")
        .describe("radius", {.doc = "Meters.", .min = 0.001})
        .describe("height", {.doc = "Meters end to end, at least twice radius.", .min = 0.001})
        .describe("radial_segments", radial)
        .describe("rings", {.doc = "Extra rows of corners along each part.", .min = 0})
        .describe("flip_faces", flip_faces);
    registry.add<PlaneGeometry>()
        .set_doc("A flat rectangle; Model3D draws it.")
        .describe("size", {.doc = "Meters across and deep, as [x, y].", .min = 0})
        .describe("subdivide_width", subdivide)
        .describe("subdivide_depth", subdivide)
        .describe("center_offset", offset)
        .describe("orientation", orientation)
        .describe("flip_faces", flip_faces);
    registry.add<QuadGeometry>()
        .set_doc("A flat rectangle facing z; Model3D draws it.")
        .describe("size", {.doc = "Meters across and high, as [x, y].", .min = 0})
        .describe("subdivide_width", subdivide)
        .describe("subdivide_depth", subdivide)
        .describe("center_offset", offset)
        .describe("orientation", orientation)
        .describe("flip_faces", flip_faces);
    registry.add<PrismGeometry>()
        .set_doc("A wedge; Model3D draws it.")
        .describe("left_to_right",
                  {.doc = "Where its top edge is, from 0 (over the left) to 1 (over the right).",
                   .min = -2,
                   .max = 2})
        .describe("size", {.doc = "Meters, as [x, y, z].", .min = 0})
        .describe("subdivide_width", subdivide)
        .describe("subdivide_height", subdivide)
        .describe("subdivide_depth", subdivide)
        .describe("flip_faces", flip_faces);
    registry.add<TorusGeometry>()
        .set_doc("A ring around y; Model3D draws it.")
        .describe("inner_radius", {.doc = "Meters to its inside edge.", .min = 0.001})
        .describe("outer_radius", {.doc = "Meters to its outside edge.", .min = 0.001})
        .describe("rings", {.doc = "Corners around y.", .min = 3})
        .describe("ring_segments", {.doc = "Corners around its tube.", .min = 3})
        .describe("flip_faces", flip_faces);

    registry.add<Surface3D>()
        .set_doc("What the entity's mesh is made of: lit by Burley diffuse and GGX specular.")
        .describe("transparency",
                  {.doc = "\"alpha\" blends it, drawn after opaque meshes; \"alpha_scissor\" "
                          "cuts away pixels below alpha_scissor_threshold; \"alpha_hash\" cuts "
                          "them below a threshold hashed from the place on the mesh, dithering "
                          "alpha, for hair.",
                   .choices = {"disabled", "alpha", "alpha_scissor", "alpha_hash"}})
        .describe("alpha_scissor_threshold", {.doc = "The alpha kept.", .min = 0, .max = 1})
        .describe(
            "alpha_hash_scale",
            {.doc = "An alpha_hash dither's grain: above 1 finer, below 1 coarser.", .min = 0})
        .describe("blend_mode",
                  {.doc = "How an alpha mesh blends.", .choices = {"mix", "add", "sub", "mul"}})
        .describe("cull_mode", {.doc = "The faces it hides: those facing away (back), those "
                                       "facing the camera (front), or none.",
                                .choices = {"back", "front", "disabled"}})
        .describe("shading", {.doc = "\"unshaded\" shows its albedo as it is, unlit.",
                              .choices = {"per_pixel", "unshaded"}})
        .describe("vertex_color_use_as_albedo", {.doc = "Times the mesh's corner colors."})
        .describe("albedo_color", color)
        .describe("albedo_texture", texture)
        .describe("metallic",
                  {.doc = "0 for plastic, wood or stone; 1 for metal.", .min = 0, .max = 1})
        .describe("metallic_specular",
                  {.doc = "How much a non-metal reflects; 0.5 is most things.", .min = 0, .max = 1})
        .describe("metallic_texture", texture)
        .describe("metallic_texture_channel", channel)
        .describe("roughness", {.doc = "0 for a mirror finish, 1 for matte.", .min = 0, .max = 1})
        .describe("roughness_texture", texture)
        .describe("roughness_texture_channel", channel)
        .describe("emission_enabled", {.doc = "Glows with emission, lit or not."})
        .describe("emission", color)
        .describe("emission_energy_multiplier", energy)
        .describe("emission_intensity",
                  {.doc = "Nits of its emission, which emission_energy_multiplier multiplies, "
                          "with physical light units.",
                   .min = 0})
        .describe("emission_texture", {.doc = "Added to emission. " + texture.doc})
        .describe("normal_enabled", {.doc = "Bumps its lighting with normal_texture."})
        .describe("normal_scale", {.doc = "How strong the bumps are.", .min = -16, .max = 16})
        .describe("normal_texture",
                  {.doc = "A normal map with green up, as OpenGL's. " + texture.doc})
        .describe("uv_scale", {.doc = "Repeats textures this many times, as [x, y, z]."})
        .describe("uv_offset", {.doc = "Moves textures by this much, as [x, y, z]."})
        .describe("filter",
                  {.doc = "How textures are sampled. Textures have no mipmaps yet, so the "
                          "mipmap filters sample as the plain ones.",
                   .choices = {"nearest", "linear", "nearest_with_mipmaps", "linear_with_mipmaps"}})
        .describe("repeat", {.doc = "Textures tile past their edges; false stretches "
                                    "the edge pixels."})
        .describe("disable_fog", {.doc = "The Environment3D's fog leaves it alone."})
        .describe("billboard", {.doc = "Turns it to face the camera: \"fixed_y\" about y only, "
                                       "\"particles\" each particle, rotated by its angle.",
                                .choices = {"disabled", "enabled", "fixed_y", "particles"}})
        .describe("billboard_keep_scale",
                  {.doc = "A billboard keeps its scale, a particle its scale_amount."})
        .describe(
            "particles_anim_h_frames",
            {.doc = "Columns of frames in albedo_texture, for particles.", .min = 1, .max = 128})
        .describe("particles_anim_v_frames",
                  {.doc = "Rows of frames in albedo_texture, for particles.", .min = 1, .max = 128})
        .describe("particles_anim_loop",
                  {.doc = "Frames past the last start again from the first; false stays on the "
                          "last."})
        .describe("rim_enabled", {.doc = "Lights its edges, as skin and cloth catch light."})
        .describe("rim", {.doc = "How bright the rim is.", .min = 0, .max = 1})
        .describe("rim_tint",
                  {.doc = "0 lights the rim white, 1 in the albedo's color.", .min = 0, .max = 1})
        .describe("clearcoat_enabled",
                  {.doc = "Adds a glossy coat, as car paint, lacquer or the wet of an eye."})
        .describe("clearcoat", {.doc = "How strong the coat is.", .min = 0, .max = 1})
        .describe(
            "clearcoat_roughness",
            {.doc = "0 for a sharp highlight on the coat, 1 for a soft one.", .min = 0, .max = 1})
        .describe("anisotropy_enabled",
                  {.doc = "Stretches highlights along the mesh's tangents, as hair and brushed "
                          "metal."})
        .describe("anisotropy",
                  {.doc = "Above 0 along the tangents, below 0 across them.", .min = -1, .max = 1})
        .describe("subsurface_enabled", {.doc = "Clustered renderer: spreads the light it takes "
                                                "under its surface, as skin, wax and marble."})
        .describe("subsurface_strength",
                  {.doc = "How far the light spreads, from 0 to 1.", .min = 0, .max = 1})
        .describe("subsurface_skin_mode", {.doc = "Spreads red farther than blue, as skin does."})
        .describe("subsurface_transmittance_enabled",
                  {.doc = "Lets light through from behind, as through ears and leaves."})
        .describe("subsurface_transmittance_color",
                  {.doc = "The color of the light let through, [r, g, b, a] from 0 to 1, sRGB; a "
                          "scales it.",
                   .min = 0,
                   .max = 1})
        .describe(
            "subsurface_transmittance_depth",
            {.doc = "How thick a part lets light through, in meters.", .min = 0.001, .max = 8})
        .describe("subsurface_transmittance_boost",
                  {.doc = "Lets light through where it faces the light too, from 0 to 1.",
                   .min = 0,
                   .max = 1});

    registry.add<Camera3D>()
        .set_doc("What the 3D world is seen through, looking down the entity's -z. The current one "
                 "is the first with current set, else the first.")
        .describe("projection", {.doc = "\"orthogonal\" keeps sizes the same at any distance.",
                                 .choices = {"perspective", "orthogonal"}})
        .describe("keep_aspect", {.doc = "The axis fov or size spans; the other follows the "
                                         "window's shape.",
                                  .choices = {"height", "width"}})
        .describe("fov", {.doc = "Degrees it sees across, for perspective.", .min = 1, .max = 179})
        .describe("size", {.doc = "Meters it sees across, for orthogonal.", .min = 0.001})
        .describe("near", {.doc = "Meters to the nearest it sees.", .min = 0.001})
        .describe("far", {.doc = "Meters to the farthest it sees.", .min = 0.01})
        .describe("h_offset", {.doc = "Moves the view right, in meters."})
        .describe("v_offset", {.doc = "Moves the view up, in meters."})
        .describe("current", {.doc = "Makes it the camera the world is seen through."})
        .describe("layer_filter", {.doc = "Sees meshes whose layers share a bit."})
        .describe("doppler_tracking",
                  {.doc = "Follows how fast it moves for 3D sounds' doppler while it is the "
                          "listener: \"idle_step\" and \"physics_step\" both measure it each "
                          "tick.",
                   .choices = {"disabled", "idle_step", "physics_step"}})
        .describe(
            "compositor",
            {.doc = "Project path of a .pipeline.json file: its passes and effects in place of the "
                    "Environment3D's while the camera is current. \"\" for the environment's."});
    registry.add<XROrigin3D>()
        .set_doc(
            "Where the player's play space is in the world: XR nodes under it follow their "
            "trackers in its space. The current one is the first with current set, else the first.")
        .describe("world_scale",
                  {.doc = "World units per meter of the play space: 2 makes the player a giant.",
                   .min = 0.001})
        .describe("current", {.doc = "Makes it the play space the headset is placed in."});
    const FieldMeta xr_tracker{.doc = "The tracker it follows: \"head\", \"left_hand\", "
                                      "\"right_hand\" or one an interface added."};
    const FieldMeta xr_pose{.doc = "Which of the tracker's poses: \"default\", \"aim\", "
                                   "\"grip\" or \"palm\" on controllers."};
    const FieldMeta xr_show{.doc = "Hides it while its pose isn't tracked."};
    registry.add<XRController3D>()
        .set_doc("A hand controller: placed by its tracker's pose under its XROrigin3D, it emits "
                 "pressed, button_released, input_float_changed and input_vector2_changed.")
        .describe("tracker", xr_tracker)
        .describe("pose", xr_pose)
        .describe("show_when_tracked", xr_show);
    registry.add<XRAnchor3D>()
        .set_doc("Something the headset found in the room: placed by its tracker's pose under its "
                 "XROrigin3D.")
        .describe("tracker", xr_tracker)
        .describe("pose", xr_pose)
        .describe("show_when_tracked", xr_show);
    registry.add<XRCamera3D>().set_doc(
        "The headset: the entity's Camera3D follows the \"head\" tracker under its XROrigin3D.");
    registry.add<XRFace3D>()
        .set_doc("Moves a face by a face tracker: each blend shape of the target's model named in "
                 "Unified Expressions, ARKit (\"jawOpen\"), SRanipal or Meta's standard follows "
                 "the tracker's weight for it, set in the target's Model3D blend_shapes.")
        .describe("face_tracker", {.doc = "The face tracker it follows."})
        .describe("target", {.doc = "The entity drawing the face, by ID; \"\" for this one."});

    // Baking into a BakedLighting3D.
    const FieldMeta indirect_energy{
        .doc = "Times its light in a lightmap's bounces.", .min = 0.0, .max = 16.0};
    const FieldMeta bake_mode{
        .doc = "How a BakedLighting3D bakes it: \"disabled\" leaves it out; \"dynamic\" bakes its "
               "bounces only and it lights live; \"static\" bakes it whole and it doesn't light "
               "lightmapped meshes live. VoxelGIs light their cells with lights not disabled.",
        .choices = {"disabled", "static", "dynamic"}};
    const FieldMeta fog_energy{
        .doc = "Clustered renderer: how much it lights volumetric fog, times light_energy.",
        .min = 0};
    const FieldMeta shadow_blur{
        .doc = "How far its baked shadows blur, times the light's size.", .min = 0.0, .max = 10.0};
    const FieldMeta light_size{
        .doc = "Its radius in meters, for a lightmap's soft shadows.", .min = 0.0, .max = 64.0};
    const FieldMeta temperature{
        .doc = "Kelvin that tints light_color with physical light units: 1900 is a candle, 2700 a "
               "household bulb, 6500 daylight's white.",
        .min = 1000,
        .max = 20000};
    const FieldMeta lumens{
        .doc = "Lumens it gives out, which light_energy multiplies, with physical light units: "
               "800 is a household bulb.",
        .min = 0};
    registry.add<SunLight3D>()
        .set_doc(
            "Light from one direction everywhere, such as the sun, shining down the entity's -z.")
        .describe("light_color", color)
        .describe("light_energy", energy)
        .describe("light_specular", light_specular)
        .describe("light_negative", light_negative)
        .describe("lit_layers", light_cull_mask)
        .describe("shadow_enabled", {.doc = "Meshes cast shadows from it."})
        .describe("shadow_bias", shadow_bias)
        .describe("shadow_normal_bias", shadow_normal_bias)
        .describe("shadow_reverse_cull_face", shadow_reverse_cull_face)
        .describe("shadow_opacity", shadow_opacity)
        .describe("shadow_caster_mask", shadow_caster_mask)
        .describe("directional_shadow_mode",
                  {.doc = "How its shadow map covers the view: in one piece, in 2 or 4 "
                          "cascades split by distance, or virtual: pages of four squares round "
                          "the camera, drawn only where the view reaches.",
                   .choices = {"orthogonal", "parallel_2_splits", "parallel_4_splits", "virtual"}})
        .describe("directional_shadow_split_1",
                  {.doc = "Where the first cascade ends, as a fraction of max_distance.",
                   .min = 0,
                   .max = 1})
        .describe("directional_shadow_split_2",
                  {.doc = "Where the second cascade ends.", .min = 0, .max = 1})
        .describe("directional_shadow_split_3",
                  {.doc = "Where the third cascade ends.", .min = 0, .max = 1})
        .describe("directional_shadow_blend_splits",
                  {.doc = "Blends neighboring cascades where they meet, hiding the seam."})
        .describe("directional_shadow_fade_start",
                  {.doc = "Where shadows start fading out, as a fraction of max_distance.",
                   .min = 0,
                   .max = 1})
        .describe("directional_shadow_max_distance",
                  {.doc = "How far from the camera shadows reach, in meters.", .min = 0})
        .describe("directional_shadow_pancake_size",
                  {.doc = "How far behind the view, toward the light, meshes still cast; 0 "
                          "casts only from inside the view.",
                   .min = 0})
        .describe("light_angular_distance",
                  {.doc = "Degrees across its sun's radius in a sky.", .min = 0, .max = 90})
        .describe("sky_mode",
                  {.doc = "Whether it lights meshes and shows as a sun in the sky, only lights, "
                          "or only shows.",
                   .choices = {"light_and_sky", "light_only", "sky_only"}})
        .describe("light_indirect_energy", indirect_energy)
        .describe("light_bake_mode", bake_mode)
        .describe("shadow_blur", shadow_blur)
        .describe("light_volumetric_fog_energy", fog_energy)
        .describe("shadow_transmittance_bias", transmittance_bias)
        .describe("light_temperature", temperature)
        .describe("light_intensity_lux",
                  {.doc = "Lux it shines with, which light_energy multiplies, with physical light "
                          "units: 100000 is direct sunlight, 0.3 a full moon.",
                   .min = 0});
    const FieldMeta projector{.doc = "Clustered renderer: project path of a texture it casts, "
                                     "tinting its light by color times alpha; \"\" casts none."};
    const FieldMeta projector_scroll{
        .doc = "Moves the projector's texture coordinates by this much a second, wrapping."};
    const FieldMeta ies{.doc = "Clustered renderer: project path of an IES profile (.ies) whose "
                               "pattern it shines in, baked into its projector; \"\" for none."};
    registry.add<PointLight3D>()
        .set_doc("Light from the entity in every direction, such as a lamp.")
        .describe("light_color", color)
        .describe("light_energy", energy)
        .describe("light_specular", light_specular)
        .describe("light_negative", light_negative)
        .describe("lit_layers", light_cull_mask)
        .describe("omni_range", range)
        .describe("omni_attenuation", attenuation)
        .describe("shadow_enabled", {.doc = "Meshes cast shadows from it."})
        .describe("shadow_bias", shadow_bias)
        .describe("shadow_normal_bias", shadow_normal_bias)
        .describe("shadow_reverse_cull_face", shadow_reverse_cull_face)
        .describe("shadow_opacity", shadow_opacity)
        .describe("shadow_caster_mask", shadow_caster_mask)
        .describe("light_indirect_energy", indirect_energy)
        .describe("light_size", light_size)
        .describe("light_bake_mode", bake_mode)
        .describe("shadow_blur", shadow_blur)
        .describe("light_volumetric_fog_energy", fog_energy)
        .describe("shadow_transmittance_bias", transmittance_bias)
        .describe("light_temperature", temperature)
        .describe("light_intensity_lumens", lumens)
        .describe("light_projector", projector)
        .describe("light_projector_scroll", projector_scroll)
        .describe("light_ies", ies);
    registry.add<SpotLight3D>()
        .set_doc("Light from the entity in a cone down its -z, such as a torch.")
        .describe("light_color", color)
        .describe("light_energy", energy)
        .describe("light_specular", light_specular)
        .describe("light_negative", light_negative)
        .describe("lit_layers", light_cull_mask)
        .describe("spot_range", range)
        .describe("spot_attenuation", attenuation)
        .describe("spot_angle",
                  {.doc = "Degrees from its axis to the cone's edge.", .min = 0, .max = 180})
        .describe("spot_angle_attenuation",
                  {.doc = "How it fades toward the cone's edge.", .min = 0})
        .describe("shadow_enabled", {.doc = "Meshes cast shadows from it."})
        .describe("shadow_bias", shadow_bias)
        .describe("shadow_normal_bias", shadow_normal_bias)
        .describe("shadow_reverse_cull_face", shadow_reverse_cull_face)
        .describe("shadow_opacity", shadow_opacity)
        .describe("shadow_caster_mask", shadow_caster_mask)
        .describe("light_indirect_energy", indirect_energy)
        .describe("light_size", light_size)
        .describe("light_bake_mode", bake_mode)
        .describe("shadow_blur", shadow_blur)
        .describe("light_volumetric_fog_energy", fog_energy)
        .describe("shadow_transmittance_bias", transmittance_bias)
        .describe("light_temperature", temperature)
        .describe("light_intensity_lumens", lumens)
        .describe("light_projector", projector)
        .describe("light_projector_scroll", projector_scroll)
        .describe("light_ies", ies);

    const FieldMeta curve{
        .doc = "How sharply it changes; smaller is sharper.", .min = 0.001, .max = 1};
    const FieldMeta debanding{.doc = "Adds a little noise so smooth gradients show no bands."};
    registry.add<SkyGradient>()
        .set_doc("A sky from its top through the horizon to the ground, with each SunLight3D's sun "
                 "on it. It goes on a Environment3D's entity, whose background_mode is \"sky\".")
        .describe("sky_top_color", color)
        .describe("sky_horizon_color", color)
        .describe("sky_curve", curve)
        .describe("sky_energy_multiplier", energy)
        .describe("sky_cover", {.doc = "A panorama over the sky, such as clouds. " + texture.doc})
        .describe("sky_cover_tint", color)
        .describe("ground_bottom_color", color)
        .describe("ground_horizon_color", color)
        .describe("ground_curve", curve)
        .describe("ground_energy_multiplier", energy)
        .describe("sun_angle_max",
                  {.doc = "Degrees from a sun's edge its glow reaches.", .min = 0, .max = 360})
        .describe("sun_curve", curve)
        .describe("use_debanding", debanding)
        .describe("energy_multiplier", energy);
    registry.add<SkyScattering>()
        .set_doc("A sky of the first SunLight3D's light scattered by the air. It goes on a "
                 "Environment3D's entity, whose background_mode is \"sky\".")
        .describe("rayleigh_coefficient",
                  {.doc = "How much the air scatters, which colors the sky.", .min = 0, .max = 64})
        .describe("rayleigh_color", color)
        .describe(
            "mie_coefficient",
            {.doc = "How much haze scatters, which glows around the sun.", .min = 0, .max = 1})
        .describe("mie_eccentricity",
                  {.doc = "How much of the haze's light goes toward the sun's direction.",
                   .min = -1,
                   .max = 1})
        .describe("mie_color", color)
        .describe("turbidity", {.doc = "How hazy the air is.", .min = 0, .max = 1000})
        .describe("sun_disk_scale", {.doc = "Times the sun's size.", .min = 0, .max = 360})
        .describe("ground_color", color)
        .describe("energy_multiplier", energy)
        .describe("use_debanding", debanding)
        .describe("night_sky", {.doc = "A panorama behind the sky, such as stars. " + texture.doc});
    registry.add<SkyPanorama>()
        .set_doc("A sky of an equirectangular texture all round. It goes on a Environment3D's "
                 "entity, whose background_mode is \"sky\".")
        .describe("panorama", texture)
        .describe("filter", {.doc = "Samples it smoothly; false takes its nearest texel."})
        .describe("energy_multiplier", energy);
    const FieldMeta ratio{.doc = "A linear color, times its scale.", .min = 0.0};
    registry.add<SkyAtmosphere>()
        .set_doc("A sky of a planet's air, marched for each pixel: each SunLight3D's light "
                 "scattered by air and haze and dimmed by ozone, with sunsets, the ground below "
                 "the horizon and the sky from high up. Lengths are kilometers; the defaults are "
                 "Earth's. It goes on a Environment3D's entity, whose background_mode is \"sky\".")
        .describe("planet_radius", {.doc = "The planet's radius, kilometers.", .min = 1.0})
        .describe("atmosphere_height",
                  {.doc = "How high the air goes, kilometers.", .min = 0.1, .max = 10000.0})
        .describe("altitude", {.doc = "Kilometers the ground is below the world's y = 0; the "
                                      "camera's own y adds to it (meters).",
                               .min = 0.0})
        .describe("rayleigh_scattering", ratio)
        .describe("rayleigh_scale",
                  {.doc = "How much the air scatters, which colors the sky; per kilometer.",
                   .min = 0.0,
                   .max = 2.0})
        .describe("rayleigh_height", {.doc = "Kilometers the air thins to 1/e over.", .min = 0.01})
        .describe("mie_scattering",
                  {.doc = "How much haze scatters, which glows around the sun; per kilometer.",
                   .min = 0.0,
                   .max = 5.0})
        .describe("mie_absorption", {.doc = "How much haze darkens; per kilometer.", .min = 0.0})
        .describe(
            "mie_anisotropy",
            {.doc = "How much of the haze's light goes on forward.", .min = 0.0, .max = 0.999})
        .describe("mie_height", {.doc = "Kilometers the haze thins to 1/e over.", .min = 0.01})
        .describe("ozone_absorption", ratio)
        .describe(
            "ozone_scale",
            {.doc = "How much ozone, 10 to 40 kilometers up, absorbs; per kilometer.", .min = 0.0})
        .describe("ground_albedo", {.doc = "How much light the ground below the horizon gives "
                                           "back, a linear color."})
        .describe("multi_scattering",
                  {.doc = "How much light scattered more than once adds.", .min = 0.0, .max = 2.0})
        .describe("sun_disk_scale", {.doc = "Times the sun's size.", .min = 0, .max = 360})
        .describe("energy_multiplier", energy);
    registry.add<VolumetricClouds>()
        .set_doc("A layer of clouds over the sky, marched for each pixel through noise the wind "
                 "carries and lit by the first SunLight3D, red at sunset over a SkyAtmosphere. "
                 "Heights are meters of the world. It goes on a Environment3D's entity, whose "
                 "background_mode is \"sky\".")
        .describe("bottom", {.doc = "The layer's bottom, meters above y = 0."})
        .describe("thickness", {.doc = "Meters from its bottom to its top.", .min = 1.0})
        .describe("coverage",
                  {.doc = "How much of the sky it covers, 0 to 1.", .min = 0.0, .max = 1.0})
        .describe(
            "density",
            {.doc = "How much light the thickest cloud stops a meter.", .min = 0.0, .max = 1.0})
        .describe("albedo", {.doc = "The clouds' color, linear."})
        .describe("ambient",
                  {.doc = "How much of the sky behind lights their shadowed sides.", .min = 0.0})
        .describe("anisotropy",
                  {.doc = "How much more light goes on forward, the silver lining toward the sun.",
                   .min = 0.0,
                   .max = 0.95})
        .describe("scale", {.doc = "Meters across the noise's biggest features.", .min = 1.0})
        .describe("detail",
                  {.doc = "How much of the smaller features show, 0 to 1.", .min = 0.0, .max = 1.0})
        .describe("wind", {.doc = "Meters a second the clouds move along x and z, by game time."})
        .describe("distance", {.doc = "Meters away they fade out.", .min = 1.0})
        .describe("steps", {.doc = "Samples along each pixel's view; more is smoother and slower.",
                            .min = 4,
                            .max = 128})
        .describe("shadow_steps",
                  {.doc = "Samples toward the sun from each.", .min = 1, .max = 16});

    registry.add<ReflectionProbe>()
        .set_doc("A box whose meshes reflect a cube drawn from inside it, in the clustered "
                 "renderer. Overlapping probes blend, smallest first.")
        .describe("update_mode", {.doc = "\"once\" draws the cube when the probe or its settings "
                                         "change; \"always\" every frame.",
                                  .choices = {"once", "always"}})
        .describe("intensity", {.doc = "How bright its reflections are.", .min = 0.0})
        .describe("blend_distance",
                  {.doc = "How far in from the box's sides it fades in.", .min = 0.0})
        .describe("max_distance",
                  {.doc = "How far the cube sees, when further than the box's sides.", .min = 0.0})
        .describe("size", {.doc = "The box, centered on the probe, in meters."})
        .describe("origin_offset", {.doc = "Where the cube is drawn from, inside the box."})
        .describe("box_projection", {.doc = "Aims reflections at the box's walls, as for a room."})
        .describe("interior", {.doc = "Draws the cube without the sky, fog or ambient light."})
        .describe("enable_shadows", {.doc = "Draws shadows into the cube."})
        .describe("layer_filter", {.doc = "The layers the cube shows."})
        .describe("reflection_mask", {.doc = "The layers whose meshes reflect it."})
        .describe("mesh_lod_threshold",
                  {.doc = "Pixels a coarser LOD may be off by in the cube, as the project's "
                          "mesh_lod threshold_pixels; 0 draws every mesh in full.",
                   .min = 0.0})
        .describe("ambient_mode",
                  {.doc = "Ambient light inside it: none of its own, the cube's, or ambient_color.",
                   .choices = {"disabled", "environment", "color"}})
        .describe("ambient_color", {.doc = "sRGB, for ambient_mode \"color\"."})
        .describe("ambient_color_energy", {.doc = "ambient_color's energy.", .min = 0.0});
    registry.add<BakedLighting3D>()
        .set_doc("Light baked into lightmaps: lightmap.bake traces the static MeshInstance3Ds and "
                 "baked lights under its entity's parent (all of a root's world) into light_data, "
                 "and those meshes then take ambient light from it.")
        .describe("quality", {.doc = "Rays a texel: 32, 128, 512 or 2048.",
                              .choices = {"low", "medium", "high", "ultra"}})
        .describe("supersampling",
                  {.doc = "Bakes supersampling_factor times the texels, then shrinks them."})
        .describe("supersampling_factor",
                  {.doc = "Times the texels across, while baking.", .min = 1, .max = 8})
        .describe("bounces", {.doc = "Times light bounces.", .min = 0, .max = 16})
        .describe("bounce_indirect_energy",
                  {.doc = "Times the light each bounce carries.", .min = 0, .max = 2})
        .describe("use_texture_for_bounces",
                  {.doc = "Bounces take direct light from the lightmap rather than tracing "
                          "lights again: faster, a little less exact."})
        .describe("interior", {.doc = "Moving meshes inside its probes take only interior "
                                      "lightmaps' light, leaving out the others'."})
        .describe("use_denoiser", {.doc = "Smooths the lightmap's noise."})
        .describe("denoiser_strength",
                  {.doc = "How much the denoiser smooths.", .min = 0.001, .max = 1})
        .describe("denoiser_range",
                  {.doc = "Texels the denoiser looks across.", .min = 1, .max = 20})
        .describe("bias", {.doc = "How far rays start off surfaces, against self-shadowing.",
                           .min = 0.00001,
                           .max = 0.1})
        .describe("texel_scale",
                  {.doc = "Times every mesh's texels across.", .min = 0.01, .max = 100})
        .describe("max_texture_size",
                  {.doc = "The widest and tallest the lightmap's slices may be, in texels.",
                   .min = 2048,
                   .max = 16384})
        .describe("environment_mode",
                  {.doc = "The light rays leaving the world bring: none, the "
                          "Environment3D's ambient light or environment_custom_color.",
                   .choices = {"disabled", "scene", "custom_color"}})
        .describe("environment_custom_color", {.doc = "Linear RGB, for \"custom_color\"."})
        .describe("environment_custom_energy",
                  {.doc = "environment_custom_color's energy.", .min = 0, .max = 64})
        .describe("camera_attributes",
                  {.doc = "ID of the entity whose CameraLens's exposure_multiplier "
                          "light is baked with; \"\" for 1."})
        .describe("generate_probes_subdiv",
                  {.doc = "Light probes for moving meshes: 8 at the corners, or an octree's cells "
                          "along the longest side where static meshes are.",
                   .choices = {"disabled", "4", "8", "16", "32"}})
        .describe("light_data",
                  {.doc = "Project path of the .lightmap.json file lightmap.bake writes."});
    registry.add<LightProbe3D>().set_doc(
        "A place a BakedLighting3D bakes a light probe, under its parent as its meshes are: where "
        "moving meshes' light changes quickly.");
    registry.add<VoxelLighting3D>()
        .set_doc("Light bounced around a box of the world in real time: voxel_lighting.bake "
                 "voxelizes the static MeshInstance3Ds under its entity's parent in the box into "
                 "data, lights are injected as they change, and meshes in the box take ambient "
                 "light and reflections from it.")
        .describe("subdiv", {.doc = "Cells along the box's longest side.",
                             .choices = {"64", "128", "256", "512"}})
        .describe("size", {.doc = "The box, centered on the entity, in its space."})
        .describe("camera_attributes",
                  {.doc = "ID of the entity whose CameraLens's exposure_multiplier "
                          "emission is baked with; \"\" for 1."})
        .describe("data",
                  {.doc = "Project path of the .voxellight.json file voxel_lighting.bake writes."})
        .describe("dynamic_range",
                  {.doc = "The brightest light the cells hold.", .min = 1, .max = 8})
        .describe("energy", {.doc = "Times the light meshes take.", .min = 0, .max = 64})
        .describe("bias", {.doc = "Cells cones start out from surfaces, against self-lighting.",
                           .min = 0,
                           .max = 8})
        .describe("normal_bias",
                  {.doc = "Cells cones start out along surfaces' normals.", .min = 0, .max = 8})
        .describe("propagation",
                  {.doc = "How much light spreads up into bigger cells.", .min = 0, .max = 1})
        .describe("use_two_bounces", {.doc = "Light bounces twice inside the cells, not once."})
        .describe("interior",
                  {.doc = "Leaves out the environment's light: meshes take only the cells'."});
    registry.add<Occluder3D>()
        .set_doc("A shape that hides the meshes behind it from the camera, while project.json's "
                 "rendering.occlusion_culling.enabled is on. It draws nothing.")
        .describe("shape", {.doc = "Quad (size's x and y, facing +Z), box (size), sphere (radius), "
                                   "polygon or array (as occluder.bake writes).",
                            .choices = {"quad", "box", "sphere", "polygon", "array"}})
        .describe("size", {.doc = "quad and box: meters across, centered on the entity.", .min = 0})
        .describe("radius", {.doc = "sphere: meters.", .min = 0})
        .describe("polygon", {.doc = "polygon: points in the entity's XY plane, in meters."})
        .describe("vertices", {.doc = "array: points in the entity's space."})
        .describe("indices", {.doc = "array: into vertices, every three a triangle."})
        .describe("bake_mask", {.doc = "occluder.bake takes meshes whose layers share a bit."})
        .describe("bake_simplification_distance",
                  {.doc = "occluder.bake simplifies meshes until they stray this many meters; 0 "
                          "keeps them whole.",
                   .min = 0});
    registry.add<Decal>()
        .set_doc("A box that projects textures down its -Y onto the meshes inside it, in the "
                 "clustered renderer. Nearer decals draw over further ones.")
        .describe("size", {.doc = "The box, centered on the entity, in its space.", .min = 0.001})
        .describe("texture_albedo", {.doc = "Color mixed in where its alpha says. " + texture.doc})
        .describe("texture_normal", {.doc = "Normal map, Y down. " + texture.doc})
        .describe("texture_orm",
                  {.doc = "Ambient occlusion, roughness and metallic in red, green and blue, "
                          "where the albedo's alpha says. " +
                          texture.doc})
        .describe("texture_emission", {.doc = "Light added. " + texture.doc})
        .describe("emission_energy", {.doc = "Times the emission.", .min = 0})
        .describe("tint", {.doc = "Times the albedo and emission. " + color.doc})
        .describe("albedo_mix",
                  {.doc = "How much of the albedo replaces the surface's.", .min = 0, .max = 1})
        .describe("normal_fade",
                  {.doc = "Fades it on surfaces facing away from its up, from 0 (never) to 1.",
                   .min = 0,
                   .max = 1})
        .describe("upper_fade",
                  {.doc = "How it fades toward its top: the curve's power; 0 never.", .min = 0})
        .describe("lower_fade",
                  {.doc = "How it fades toward its bottom: the curve's power; 0 never.", .min = 0})
        .describe("distance_fade_enabled",
                  {.doc = "Fades it out from distance_fade_begin meters from the camera."})
        .describe("distance_fade_begin", {.doc = "Where it starts fading, in meters.", .min = 0})
        .describe("distance_fade_length",
                  {.doc = "Meters over which it fades out; past them it isn't drawn.", .min = 0})
        .describe("layer_filter", {.doc = "Draws on meshes whose layers share a bit."})
        .describe("layers", {.doc = "Cameras whose layer_filter shares a bit see it."})
        .describe("sorting_offset",
                  {.doc = "Meters taken off its distance from the camera, to draw it over "
                          "nearer decals."});
    registry.add<Splat3D>()
        .set_doc(
            "Research: a cloud of 3D Gaussians captured from a real place or thing (a 3D Gaussian "
            "Splatting .ply file, as Postshot, Polycam or nerfstudio write), blended over the "
            "opaque meshes in the clustered renderer. Only the software device draws them yet.")
        .describe("splats", {.doc = "Project path of the .ply file; \"\" for none."})
        .describe("sh_degree",
                  {.doc = "The most spherical harmonics degree its colors use: 0 looks the same "
                          "from every side, 3 shines as the capture did.",
                   .min = 0,
                   .max = 3})
        .describe("opacity", {.doc = "Times each splat's opacity.", .min = 0, .max = 1})
        .describe("layers", {.doc = "Cameras whose layer_filter shares a bit see it."});
    registry.add<FogVolume>()
        .set_doc("Clustered renderer: a place where the volumetric fog is thicker, thinner or "
                 "glows, filled as the FogVolumeLook on the entity says (with none, a density of "
                 "1). Shows while the Environment3D has volumetric fog.")
        .describe("size",
                  {.doc = "The shape's size, centered on the entity, in its space; not used by "
                          "\"world\".",
                   .min = 0})
        .describe("shape", {.doc = "Its shape; \"world\" fills the whole fog.",
                            .choices = {"ellipsoid", "cone", "cylinder", "box", "world"}})
        .describe("layers", {.doc = "Cameras whose layer_filter shares a bit see it."});
    registry.add<FogVolumeLook>()
        .set_doc("How the FogVolume on the entity fills its shape.")
        .describe("density", {.doc = "Added to the fog's density; below 0 takes fog away."})
        .describe("albedo", {.doc = "The color it scatters light with. " + color.doc})
        .describe("emission", {.doc = "The light it gives off. " + color.doc})
        .describe("height_falloff",
                  {.doc = "How fast it thins with height above the entity; 0 not at all."})
        .describe(
            "edge_fade",
            {.doc = "How it fades toward the shape's edges: the curve's power; 0 none.", .min = 0});
    registry.add<Environment3D>()
        .set_doc("The 3D world's background, ambient and reflected light, tonemap, glow, fog and "
                 "adjustments. The first one applies; with none, the background is the clear "
                 "color, there is no ambient light and colors stay as they are.")
        .describe("background_mode",
                  {.doc = "\"clear_color\" is the project's rendering.clear_color; \"color\" is "
                          "background_color; \"sky\" is the entity's sky material, or a "
                          "default SkyGradient.",
                   .choices = {"clear_color", "color", "sky"}})
        .describe("background_color", color)
        .describe("background_energy_multiplier", energy)
        .describe("background_intensity",
                  {.doc = "Nits of the background and sky, which background_energy_multiplier "
                          "multiplies, with physical light units.",
                   .min = 0})
        .describe(
            "sky_custom_fov",
            {.doc = "Degrees the sky is seen across; 0 for the camera's.", .min = 0, .max = 180})
        .describe("sky_rotation",
                  {.doc = "Turns the sky, in radians about x, y and z, as Transform3D's rotation."})
        .describe("sky_radiance_size",
                  {.doc = "Texels across each face of the cube the sky's light is drawn into: "
                          "32, 64, 128, 256, 512, 1024 or 2048.",
                   .min = 32,
                   .max = 2048})
        .describe("ambient_light_source",
                  {.doc = "Light every lit surface gets: the background's (its color, or a sky's "
                          "light), none, ambient_light_color, or the sky's light.",
                   .choices = {"background", "disabled", "color", "sky"}})
        .describe("ambient_light_color", color)
        .describe("ambient_light_sky_contribution",
                  {.doc = "How much of the sky's light makes the ambient light, over "
                          "ambient_light_color.",
                   .min = 0,
                   .max = 1})
        .describe("ambient_light_energy", energy)
        .describe("reflected_light_source",
                  {.doc = "What lit surfaces reflect: the sky if it is the background, nothing, "
                          "or the sky.",
                   .choices = {"background", "disabled", "sky"}})
        .describe("tonemap_mode", {.doc = "How lit colors map to the screen's range.",
                                   .choices = {"linear", "reinhard", "filmic", "aces", "agx"}})
        .describe("tonemap_exposure",
                  {.doc = "Multiplies lit colors before they are tonemapped.", .min = 0})
        .describe("tonemap_white",
                  {.doc = "The color tonemapped to white, at least 1 with the clustered renderer; "
                          "agx uses tonemap_agx_white instead with the clustered renderer and "
                          "ignores both with Compatibility.",
                   .min = 0})
        .describe("tonemap_agx_white",
                  {.doc = "agx's white with the clustered renderer, at least 2.", .min = 0})
        .describe("tonemap_agx_contrast",
                  {.doc = "How steep agx's curve is with the clustered renderer.", .min = 0})
        .describe("ssr_enabled",
                  {.doc = "Clustered renderer: screen-space reflections reflect what is on the "
                          "screen in opaque surfaces less rough than 0.7, over the sky's "
                          "reflections. Project.json's rendering.ssr sets their resolution."})
        .describe("ssr_max_steps",
                  {.doc = "How many steps a reflected ray takes at most.", .min = 1, .max = 512})
        .describe("ssr_fade_in",
                  {.doc = "How reflections fade in where they leave the surface, as an easing "
                          "curve.",
                   .min = 0})
        .describe("ssr_fade_out",
                  {.doc = "How reflections fade out toward the screen's edges, as an easing curve.",
                   .min = 0})
        .describe("ssr_depth_tolerance",
                  {.doc = "How far behind what is on the screen a ray still hits it, in meters.",
                   .min = 0.01,
                   .max = 128})
        .describe("ssao_enabled",
                  {.doc = "Clustered renderer: screen-space ambient occlusion darkens the ambient "
                          "light of creases, corners and what is close to a surface. "
                          "Project.json's rendering.ssao sets its quality."})
        .describe("ssao_radius",
                  {.doc = "How far around a pixel occludes it, in meters.", .min = 0.01, .max = 16})
        .describe("ssao_intensity", {.doc = "How dark the occlusion is.", .min = 0, .max = 16})
        .describe("ssao_power", {.doc = "The occlusion's curve.", .min = 0.01, .max = 10})
        .describe(
            "ssao_detail",
            {.doc = "How much the pixels right beside a pixel occlude it.", .min = 0, .max = 5})
        .describe("ssao_horizon",
                  {.doc = "Surfaces at less than this angle above a pixel's don't occlude it.",
                   .min = 0,
                   .max = 1})
        .describe("ssao_sharpness",
                  {.doc = "How much the blur keeps to edges.", .min = 0, .max = 1})
        .describe("ssao_light_affect",
                  {.doc = "How much the occlusion darkens direct light too, times "
                          "ssao_ao_channel_affect.",
                   .min = 0,
                   .max = 1})
        .describe(
            "ssao_ao_channel_affect",
            {.doc = "How much ssao_light_affect applies, mixing the two.", .min = 0, .max = 1})
        .describe("glow_enabled", {.doc = "Bright colors bleed into what is around them."})
        .describe("glow_levels", {.doc = "Clustered renderer: how much each of glow's seven levels "
                                         "adds, from the sharpest, half the screen's size, to the "
                                         "softest. Levels at 0.01 or less are skipped.",
                                  .min = 0})
        .describe(
            "glow_normalized",
            {.doc = "Clustered renderer: glow_levels are divided by their sum, so they add to 1."})
        .describe("glow_intensity", {.doc = "How strong the glow is.", .min = 0})
        .describe("glow_strength",
                  {.doc = "Clustered renderer: multiplies each level as it is blurred.", .min = 0})
        .describe(
            "glow_mix",
            {.doc = "Clustered renderer: how much glow replaces colors with the mix blend mode.",
             .min = 0,
             .max = 1})
        .describe("glow_blend_mode",
                  {.doc = "Clustered renderer: how glow blends in; Compatibility always screens.",
                   .choices = {"additive", "screen", "softlight", "replace", "mix"}})
        .describe("glow_bloom", {.doc = "How much of every color glows.", .min = 0, .max = 1})
        .describe("glow_hdr_threshold",
                  {.doc = "Colors above it glow. Compatibility draws colors up to 1 at most, so "
                          "there glow needs it below 1 or glow_bloom.",
                   .min = 0})
        .describe("glow_hdr_scale",
                  {.doc = "How far above the threshold colors reach full glow.", .min = 0})
        .describe("glow_hdr_luminance_cap", {.doc = "The brightest glow.", .min = 0})
        .describe("fog_enabled",
                  {.doc = "Meshes fade toward the fog's color with distance, and the sky by "
                          "fog_sky_affect."})
        .describe("fog_mode", {.doc = "\"exponential\" thickens with distance by fog_density; "
                                      "\"depth\" from fog_depth_begin to fog_depth_end.",
                               .choices = {"exponential", "depth"}})
        .describe("fog_light_color", color)
        .describe("fog_light_energy", energy)
        .describe("fog_sun_scatter",
                  {.doc = "How much directional lights brighten fog the camera looks toward them "
                          "through.",
                   .min = 0})
        .describe("fog_density", {.doc = "How thick the fog is.", .min = 0})
        .describe("fog_aerial_perspective",
                  {.doc = "How much the sky colors fog in front of it.", .min = 0, .max = 1})
        .describe("fog_sky_affect", {.doc = "How much fog covers the sky.", .min = 0, .max = 1})
        .describe("fog_height", {.doc = "Fog thickens below this height, in meters."})
        .describe("fog_height_density",
                  {.doc = "How fast fog thickens below fog_height; 0 for none, negative above "
                          "it."})
        .describe("fog_depth_curve",
                  {.doc = "Depth fog's curve from begin to end; 1 is even.", .min = 0.001})
        .describe("fog_depth_begin", {.doc = "Where depth fog starts, in meters.", .min = 0})
        .describe(
            "fog_depth_end",
            {.doc = "Where depth fog is thickest, in meters; 0 for the camera's far.", .min = 0})
        .describe("volumetric_fog_enabled",
                  {.doc = "Clustered renderer: fog fills the view up to volumetric_fog_length "
                          "meters, lit by the lights and shaded by their shadows."})
        .describe("volumetric_fog_density", {.doc = "How thick it is.", .min = 0})
        .describe("volumetric_fog_albedo", {.doc = "The color it scatters light with."})
        .describe("volumetric_fog_emission", {.doc = "The light it gives off itself."})
        .describe("volumetric_fog_emission_energy", energy)
        .describe("volumetric_fog_anisotropy",
                  {.doc = "Which way it scatters light: -1 back toward the light, 0 every way, "
                          "1 on.",
                   .min = -0.9,
                   .max = 0.9})
        .describe("volumetric_fog_length",
                  {.doc = "How far it reaches, in meters; what is past it is seen through it all.",
                   .min = 0})
        .describe("volumetric_fog_detail_spread",
                  {.doc = "Above 1, more of its detail is near the camera.", .min = 0.5, .max = 6})
        .describe("volumetric_fog_ambient_inject",
                  {.doc = "How much the ambient light lights it.", .min = 0, .max = 16})
        .describe(
            "volumetric_fog_gi_inject",
            {.doc = "How much the light of the VoxelGIs it is in lights it.", .min = 0, .max = 16})
        .describe("volumetric_fog_sky_affect",
                  {.doc = "How much it covers the sky.", .min = 0, .max = 1})
        .describe("volumetric_fog_temporal_reprojection_enabled",
                  {.doc = "Each frame blends in the frame before's fog, smoothing it."})
        .describe("volumetric_fog_temporal_reprojection_amount",
                  {.doc = "How much of the frame before's fog it keeps.", .min = 0.5, .max = 0.99})
        .describe("field_lighting_enabled",
                  {.doc = "Clustered renderer: field lighting, fully dynamic global illumination, "
                          "bounces the lights and the sky off the meshes around the camera with "
                          "nothing baked. A research spike: only the software device draws it."})
        .describe("field_lighting_use_occlusion",
                  {.doc = "Probes behind walls light less, which cuts light leaks."})
        .describe("field_lighting_read_sky_light",
                  {.doc = "Rays that leave the cascades take the sky's light."})
        .describe("field_lighting_bounce_feedback",
                  {.doc = "How much of the probes' light the surfaces bounce again; 0 for one "
                          "bounce.",
                   .min = 0,
                   .max = 1.99})
        .describe("field_lighting_cascades",
                  {.doc = "Cascades around the camera, each twice as far as the one before.",
                   .min = 1,
                   .max = 8})
        .describe("field_lighting_min_cell_size",
                  {.doc = "The nearest cascade's cell size in meters.", .min = 0.01, .max = 64})
        .describe("field_lighting_y_scale",
                  {.doc = "How far the cascades reach up and down, as a share of across.",
                   .choices = {"50_percent", "75_percent", "100_percent"}})
        .describe("field_lighting_energy", {.doc = "Multiplies its light.", .min = 0, .max = 8})
        .describe("field_lighting_normal_bias",
                  {.doc = "How far along a pixel's normal it reads the probes, in cells.",
                   .min = 0,
                   .max = 4})
        .describe("field_lighting_probe_bias",
                  {.doc = "How far probes' rays start from them, in cells.", .min = 0, .max = 4})
        .describe("adjustment_enabled",
                  {.doc = "Brightness, contrast, saturation and color correction apply."})
        .describe("adjustment_brightness", {.doc = "Multiplies colors.", .min = 0})
        .describe("adjustment_contrast", {.doc = "0 is flat gray, 1 as it is.", .min = 0})
        .describe("adjustment_saturation", {.doc = "0 is gray, 1 as it is.", .min = 0})
        .describe("adjustment_color_correction",
                  {.doc = "Project path of a lookup texture colors pass through: 1 pixel tall "
                          "(each channel read at its value along it), or as wide as its height "
                          "squared (a 3D LUT of height slices side by side); \"\" for none."})
        .describe("compositor",
                  {.doc = "Project path of a .pipeline.json file: the clustered renderer passes it "
                          "turns off and the compositor effects it draws over the world. A current "
                          "Camera3D's compositor takes its place. \"\" for none."});

    registry.add<CameraLens>()
        .set_doc("How the 3D world is exposed and focused: on a Camera3D's entity for that camera, "
                 "or on the Environment3D's for cameras without their own.")
        .describe("exposure_sensitivity",
                  {.doc = "The camera's ISO, which the auto exposure sensitivities are over.",
                   .min = 0.1})
        .describe(
            "exposure_multiplier",
            {.doc = "Multiplies the lights, emission, background and the sky's light.", .min = 0})
        .describe("auto_exposure_enabled",
                  {.doc = "Clustered renderer: each frame's brightness is measured and exposed "
                          "toward auto_exposure_scale, as an eye adapts."})
        .describe("auto_exposure_scale",
                  {.doc = "The brightness a frame's average comes out at.", .min = 0.01})
        .describe("auto_exposure_speed",
                  {.doc = "How fast exposure adapts: the fraction of the way it goes in a second.",
                   .min = 0.01})
        .describe("auto_exposure_min_sensitivity",
                  {.doc = "The darkest scene it brightens, in ISO.", .min = 0})
        .describe("auto_exposure_max_sensitivity",
                  {.doc = "The brightest scene it darkens, in ISO.", .min = 0})
        .describe("auto_exposure_metering",
                  {.doc = "\"average\" averages a frame's brightness; \"log_average\" its "
                          "logarithm, as Unreal, so bright spots darken less.",
                   .choices = {"average", "log_average"}})
        .describe("dof_blur_far_enabled",
                  {.doc = "Clustered renderer: blurs what is past dof_blur_far_distance."})
        .describe("dof_blur_far_distance",
                  {.doc = "Meters from the camera where far blur begins.", .min = 0.01})
        .describe("dof_blur_far_transition",
                  {.doc = "Meters over which far blur grows to full; below 0, the physical way.",
                   .min = -1})
        .describe("dof_blur_near_enabled",
                  {.doc = "Clustered renderer: blurs what is nearer than dof_blur_near_distance."})
        .describe("dof_blur_near_distance",
                  {.doc = "Meters from the camera where near blur begins.", .min = 0.01})
        .describe("dof_blur_near_transition",
                  {.doc = "Meters over which near blur grows to full; below 0, the physical way.",
                   .min = -1})
        .describe("dof_blur_amount",
                  {.doc = "How far the blur reaches: 1 is 64 pixels.", .min = 0, .max = 1})
        .describe("chromatic_aberration",
                  {.doc = "How far red and blue split apart at the frame's corners, red outward "
                          "and blue inward, as a share of the frame's size; 0 for none.",
                   .min = 0,
                   .max = 0.1})
        .describe("lens_flare", {.doc = "How strong lens flares are: the environment's glow "
                                        "mirrored through the frame's middle; 0 for none. "
                                        "Needs the Environment3D's glow.",
                                 .min = 0})
        .describe("lens_flare_ghosts", {.doc = "Ghosts a lens flare makes.", .min = 0, .max = 8})
        .describe("lens_flare_dispersal",
                  {.doc = "How far apart the ghosts are, as a share of the way to the middle.",
                   .min = 0,
                   .max = 1})
        .describe("lens_flare_halo",
                  {.doc = "The halo's distance from the middle, as a share of the frame; 0 puts "
                          "it on the ghosts' line through the middle.",
                   .min = 0,
                   .max = 1})
        .describe("vignette",
                  {.doc = "How dark the frame's corners get: 1 is black.", .min = 0, .max = 1})
        .describe("film_grain",
                  {.doc = "How much film grain: noise of up to half of it on each pixel, a new "
                          "pattern each frame; 0 for none.",
                   .min = 0,
                   .max = 1})
        .describe("motion_blur",
                  {.doc = "How much of what moved since the frame before is blurred along its "
                          "move, camera moves included: 1 the whole move, 0.5 half, as a shutter "
                          "open half the frame; 0 for none.",
                   .min = 0,
                   .max = 1})
        .describe("motion_blur_max",
                  {.doc = "The longest motion blur, as a share of the frame's width.",
                   .min = 0,
                   .max = 0.25});
}

void register_builtin_components(ComponentRegistry& registry) {
    // Fields lights, sprites and tile map layers share.
    const FieldMeta light_mask{
        .doc = "Lit by lights whose lit_layers shares a bit.", .min = 0, .max = kMaxMask};
    const FieldMeta light_color{
        .doc = "The light's color, as [r, g, b, a] from 0 to 1.", .min = 0, .max = 1};
    const FieldMeta energy{.doc = "Multiplies the color.", .min = 0};
    const FieldMeta light_blend{.doc = "How the light changes what it lights: add brightens, sub "
                                       "darkens and mix blends toward its color.",
                                .choices = {"add", "sub", "mix"}};
    const FieldMeta z_min{.doc = "Lights sprites and layers with at least this sort_order.",
                          .min = -4096,
                          .max = 4096};
    const FieldMeta z_max{.doc = "Lights sprites and layers with at most this sort_order.",
                          .min = -4096,
                          .max = 4096};
    const FieldMeta layer_min{.doc = "Lights canvases with at least this layer: the world is 0, "
                                     "a ScreenLayer its layer.",
                              .min = -512,
                              .max = 512};
    const FieldMeta layer_max{
        .doc = "Lights canvases with at most this layer.", .min = -512, .max = 512};
    const FieldMeta cull_mask{.doc = "Lights sprites and layers whose light_layers shares a bit.",
                              .min = 0,
                              .max = kMaxMask};
    const FieldMeta shadow_enabled{.doc = "Occluder2D polygons and tiles' occluders cast "
                                          "shadows from it."};
    const FieldMeta shadow_color{.doc = "What shadowed pixels get instead of the light, as [r, g, "
                                        "b, a]; alpha is times the light's.",
                                 .min = 0,
                                 .max = 1};
    const FieldMeta shadow_filter{.doc = "Shadow edges: hard (none), or softened over 5 or 13 "
                                         "samples.",
                                  .choices = {"none", "pcf5", "pcf13"}};
    const FieldMeta shadow_smooth{.doc = "Spreads the filter's samples further apart.", .min = 0};
    const FieldMeta shadow_mask{.doc = "Occluders whose light_layers shares a bit cast shadows.",
                                .min = 0,
                                .max = kMaxMask};

    registry.add<Transform2D>()
        .set_doc("Position, rotation and scale in 2D. Units are pixels and y points down. The "
                 "entities in children are placed in its space: they move, turn and scale with "
                 "it, and draw after it.")
        .describe("position", {.doc = "Position in pixels, as [x, y], in its parent's space."})
        .describe("rotation", {.doc = "Rotation in radians; positive turns clockwise."})
        .describe("scale", {.doc = "Scale factor on each axis, as [x, y]."})
        .describe("skew", {.doc = "Radians its y axis leans from square to its x axis, "
                                  "under 89.9 degrees either way.",
                           .min = -1.569,
                           .max = 1.569})
        .describe("top_level", {.doc = "Placed in the world rather than its parent's space, and "
                                       "drawn after its parent's tree without its parent's tint "
                                       "or sort_order. A hidden parent still hides it."})
        .describe("children", {.doc = "Entities with a Transform2D placed in its space, in "
                                      "drawing order. Each has one parent."});

    registry.add<Transform3D>()
        .set_doc("Position, rotation and scale in 3D. Units are meters and y points up. The "
                 "entities in children are placed in its space.")
        .describe("position", {.doc = "Position in meters, as [x, y, z], in its parent's space."})
        .describe(
            "rotation",
            {.doc = "Radians about x, y and z, as [x, y, z], turned z first, then x, then y."})
        .describe("scale", {.doc = "Scale factor on each axis, as [x, y, z]."})
        .describe("visible", {.doc = "False hides it and every entity under it."})
        .describe("top_level", {.doc = "Placed in the world rather than its parent's space. A "
                                       "hidden parent still hides it."})
        .describe("children", {.doc = "Entities with a Transform3D placed in its space. Each has "
                                      "one parent."});

    registry.add<StoryRef>()
        .set_doc("The storyboard entries this entity stands for.")
        .describe("ids", {.doc = "Storyboard entry IDs, e.g. [\"character/mira\"]."});

    registry.add<Sprite2D>()
        .set_doc(
            "A texture drawn at the entity's Transform2D. Sprites draw in order of sort_order, "
            "then in the order their entities were made.")
        .describe("texture",
                  {.doc = "Project path of a PNG, BMP or KTX2 file; \"\" draws nothing."})
        .describe("centered", {.doc = "Center the texture on the position; false puts its top "
                                      "left corner there."})
        .describe("offset", {.doc = "Moves the texture from the position, in pixels."})
        .describe("flip_h", {.doc = "Mirror the texture left to right."})
        .describe("flip_v", {.doc = "Mirror the texture top to bottom."})
        .describe("columns",
                  {.doc = "Columns of frames in a sprite sheet.", .min = 1, .max = 16384})
        .describe("rows", {.doc = "Rows of frames in a sprite sheet.", .min = 1, .max = 16384})
        .describe("frame",
                  {.doc = "The sheet's frame to draw, counted along rows from 0.", .min = 0})
        .describe("region", {.doc = "Part of the texture to use, as [x, y, width, height] in "
                                    "pixels, before splitting it into frames. A zero size uses "
                                    "the whole texture.",
                             .min = 0})
        .describe("tint", {.doc = "Color the texture and its children are multiplied by, as "
                                  "[r, g, b, a] from 0 to 1.",
                           .min = 0,
                           .max = 1})
        .describe("sort_order",
                  {.doc = "Higher draws on top; added to its parents'.", .min = -4096, .max = 4096})
        .describe("sort_order_relative",
                  {.doc = "Add sort_order to its parents'; false makes it its own."})
        .describe("visible", {.doc = "Draw it and its children."})
        .describe("filter",
                  {.doc = "How the texture is sampled when scaled: \"nearest\" keeps pixel art "
                          "sharp. \"inherit\" uses the project's rendering.filter.",
                   .choices = {"inherit", "linear", "nearest"}})
        .describe("material", {.doc = "Project path of a .material.json file, which colors the "
                                      "sprite's pixels; \"\" draws the texture as it is."})
        .describe("material_params",
                  {.doc = "Values for the material's params by name, replacing their defaults, "
                          "e.g. {\"flash\": 1}."})
        .describe("light_layers", light_mask)
        .describe("normal_texture", {.doc = "Project path of a normal map laid out as the "
                                            "texture, OpenGL style (green up); \"\" faces the "
                                            "viewer. Lights need a height to show it."})
        .describe("specular_texture", {.doc = "Project path of a specular map laid out as the "
                                              "texture: highlight color and, in alpha, "
                                              "shininess. Needs a normal_texture."})
        .describe("specular_color",
                  {.doc = "Multiplies the specular map's color.", .min = 0, .max = 1})
        .describe("specular_shininess",
                  {.doc = "Multiplies the specular map's shininess.", .min = 0, .max = 1});

    registry.add<Flipbook2D>()
        .set_doc("Plays an animation from a .frames.json file on the entity's Sprite2D, which it "
                 "adds if missing. Emits animation_finished when an animation that doesn't loop "
                 "ends.")
        .describe("sprite_frames",
                  {.doc = "Project path of a .frames.json file, or of an Aseprite file (.aseprite, "
                          ".ase), whose tags are its animations."})
        .describe("animation", {.doc = "Name of the animation to play."})
        .describe("playing", {.doc = "Advance the animation each tick."})
        .describe("speed_scale", {.doc = "Multiplies the animation's frames per second; "
                                         "negative plays backwards."})
        .describe("frame", {.doc = "The animation's current frame, from 0.", .min = 0})
        .describe("frame_progress",
                  {.doc = "How far through the current frame, from 0 to 1.", .min = 0, .max = 1});

    registry.add<Animator>()
        .set_doc("Plays a keyframe animation from a .anim.json file on the entity's components, "
                 "and on the entities its targets name, or a model file's animation on the "
                 "skeleton of the model its Model3D draws. Emits animation_finished when "
                 "an animation that doesn't loop ends, and the events of its event tracks.")
        .describe("library", {.doc = "Project path of a .anim.json file, or of a .gltf, .glb or "
                                     ".blend model whose animations it plays."})
        .describe("animation", {.doc = "Name of the animation to play."})
        .describe("playing", {.doc = "Advance the animation each tick."})
        .describe("speed_scale", {.doc = "Multiplies the playback speed; negative plays "
                                         "backwards."})
        .describe("time", {.doc = "Seconds into the animation, from 0 to its length.", .min = 0})
        .describe("backwards",
                  {.doc = "Play toward the start. Pingpong loops flip it at each end."})
        .describe("targets", {.doc = "The entity each track target names, by name; tracks with "
                                     "no target animate this entity."})
        .describe("audio_max_polyphony",
                  {.doc = "How many streams its audio tracks play at once on each audio player; a "
                          "start past it is dropped.",
                   .min = 1,
                   .max = 128});

    registry.add<AnimationGraph>()
        .set_doc("Blends the animations of its libraries as a .animtree.json tree says (blend "
                 "trees, blend spaces, one-shots, transitions), into the entity's components, its "
                 "targets' and the skeleton of the model its Model3D draws. Emits "
                 "animation_started and animation_finished, and the events of event tracks.")
        .describe("root", {.doc = "Project path of a .animtree.json file."})
        .describe("libraries",
                  {.doc = "Animation libraries by name: .anim.json files or models. The tree names "
                          "animations of the library \"\" by themselves, others' as "
                          "\"library/animation\". A RESET animation in \"\" gives tracks' rest "
                          "values."})
        .describe("targets", {.doc = "The entity each track target names, by name; tracks with "
                                     "no target animate this entity."})
        .describe("active", {.doc = "Play the tree each tick; turning it off clears state, so "
                                    "it starts over."})
        .describe("deterministic",
                  {.doc = "Tracks no animation plays go back to their RESET values. Off, each "
                          "track's weights are scaled to add up to 1 and unplayed tracks stay."})
        .describe("root_motion_track",
                  {.doc = "A model node whose motion is reported in root_motion_* instead of "
                          "posed, for gameplay code to move the entity by."})
        .describe("root_motion_local", {.doc = "Report root_motion_position in the node's own "
                                               "frame, turned by its rotation."})
        .describe("audio_max_polyphony",
                  {.doc = "How many streams its audio tracks play at once on each audio player; a "
                          "start past it is dropped.",
                   .min = 1,
                   .max = 128})
        .describe("parameters",
                  {.doc = "Values for the tree's parameters by name, as \"speed/blend_amount\", "
                          "\"shot/request\" or \"state/transition_request\". Requests go back to "
                          "their defaults once the tree acts on them."})
        .describe("state", {.doc = "What the tree keeps as it plays: times, fades, the current "
                                   "input. Set by the tree; empty starts it over."})
        .describe("playing", {.doc = "The animations the last tick played, with their times and "
                                     "weights. Set by the tree."})
        .describe("playing[].animation", {.doc = "Its name in the tree: \"Walk\", or "
                                                 "\"library/Walk\"."})
        .describe("playing[].time", {.doc = "Where it played to, in seconds."})
        .describe("playing[].weight", {.doc = "How much of it went into the blend."})
        .describe("playing[].node_weights",
                  {.doc = "Its weight through each of the tree's nodes it passed, by name."})
        .describe("invalid", {.doc = "Why the last tick played nothing, as a missing animation or "
                                     "an input connected to nothing; \"\" when it played."})
        .describe("root_motion_position", {.doc = "How far the root motion track moved in the "
                                                  "last tick."})
        .describe("root_motion_rotation", {.doc = "How the root motion track turned in the last "
                                                  "tick, as a quaternion."})
        .describe("root_motion_scale", {.doc = "How the root motion track's scale changed in "
                                               "the last tick."})
        .describe("root_motion_position_accumulator",
                  {.doc = "Where the animations put the root motion track."})
        .describe("root_motion_rotation_accumulator",
                  {.doc = "How the animations turn the root motion track."})
        .describe("root_motion_scale_accumulator",
                  {.doc = "The scale the animations give the root motion track."});

    registry.add<MotionMatcher3D>()
        .set_doc("Plays a model file's animations by motion matching, as Unreal's Motion "
                 "Matching: every search_interval it picks the frame whose pose and coming path "
                 "best match the pose it is in and the velocity and facing the game asks for, and "
                 "blends to it, on the skeleton of the model its Model3D draws. The root node "
                 "stays at rest; its motion is reported in root_motion_* for the game to move "
                 "the entity by. motion_matching.get shows the search.")
        .describe("library", {.doc = "A .gltf, .glb, .fbx or .blend model whose animations it "
                                     "plays; they need the root's motion in them."})
        .describe("animations", {.doc = "The animations it picks from; empty for all."})
        .describe("root", {.doc = "The node that carries the motion along the ground, facing "
                                  "its +z: its path is matched, and it stays at rest."})
        .describe("bones", {.doc = "Nodes whose places and speeds, in the root's space, match "
                                   "poses: feet and hips, say."})
        .describe("trajectory_times",
                  {.doc = "Seconds ahead where the root's place and facing are matched.", .min = 0})
        .describe("pose_weight", {.doc = "How much matching the pose counts.", .min = 0})
        .describe("trajectory_weight", {.doc = "How much matching the path counts.", .min = 0})
        .describe("velocity", {.doc = "The motion the game asks for, in meters a second in the "
                                      "entity's space; y is left out."})
        .describe("facing", {.doc = "The way the game asks it to face, in the entity's space; "
                                    "zero faces the way of velocity, or keeps its way when "
                                    "it stands."})
        .describe("search_interval",
                  {.doc = "Seconds between searches; 0 searches every tick.", .min = 0})
        .describe("blend_time", {.doc = "Seconds a change of animation blends over.", .min = 0})
        .describe("active", {.doc = "Search and play each tick."})
        .describe("animation", {.doc = "The animation it plays. Set as it plays."})
        .describe("time", {.doc = "Seconds into animation. Set as it plays.", .min = 0})
        .describe("previous", {.doc = "The animation it blends from. Set as it plays."})
        .describe("previous_time", {.doc = "Seconds into previous. Set as it plays.", .min = 0})
        .describe("blend", {.doc = "How far the blend from previous is, 0 to 1. Set as it "
                                   "plays.",
                            .min = 0,
                            .max = 1})
        .describe("since_search",
                  {.doc = "Seconds since the last search. Set as it plays.", .min = 0})
        .describe("cost", {.doc = "How far the last search's match was from what was asked: 0 "
                                  "is exact. Set as it plays.",
                           .min = 0})
        .describe("root_motion_position", {.doc = "How far the root moved in the last tick, in "
                                                  "the entity's space."})
        .describe("root_motion_rotation", {.doc = "How the root turned in the last tick, as a "
                                                  "quaternion."})
        .describe("invalid", {.doc = "Why it plays nothing, as a library that doesn't load or "
                                     "a root it hasn't; \"\" when it plays."});

    registry.add<TileLayer2D>()
        .set_doc("A grid of tiles from a .tileset.json file, drawn at the entity's Transform2D "
                 "if it has one. Cells are text: rows of legend keys, \".\" for empty. Edit them "
                 "with tilemap.paint and tilemap.set.")
        .describe("tile_set", {.doc = "Project path of a .tileset.json file."})
        .describe("origin", {.doc = "The cell the first key of the first row stands for, as "
                                    "[column, row]."})
        .describe("legend", {.doc = "The tile each key stands for: a tile's name or "
                                    "\"source:column,row\", then optionally \":\" and an "
                                    "alternative's number and \":\" and turns, letters h, v, "
                                    "t (flip horizontally, vertically, transpose), as "
                                    "\"crate:1:hv\". Keys are 1 to 3 characters, all the same "
                                    "length."})
        .describe("rows", {.doc = "Cells from the origin, one string of keys per row, \".\" for "
                                  "an empty cell."})
        .describe("sort_order",
                  {.doc = "Higher draws on top; added to its parents'.", .min = -4096, .max = 4096})
        .describe("sort_order_relative",
                  {.doc = "Add sort_order to its parents'; false makes it its own."})
        .describe("visible", {.doc = "Draw it and its children."})
        .describe("tint", {.doc = "Color every tile and its children are multiplied by, as "
                                  "[r, g, b, a] from 0 to 1.",
                           .min = 0,
                           .max = 1})
        .describe("filter",
                  {.doc = "How tiles are sampled when scaled: \"nearest\" keeps pixel art "
                          "sharp. \"inherit\" uses the project's rendering.filter.",
                   .choices = {"inherit", "linear", "nearest"}})
        .describe("light_layers", light_mask)
        .describe("collision_enabled", {.doc = "Its tiles' collision polygons are solid in 2D "
                                               "physics."})
        .describe("occlusion_enabled",
                  {.doc = "Its tiles' occluders cast shadows from 2D lights while it is visible."})
        .describe("navigation_enabled",
                  {.doc = "Each cell is a region of the 2D navigation map in each of the tile "
                          "set's navigation layers that its tile has outlines in."});

    registry.add<PointLight2D>()
        .set_doc("A light shining from the entity's Transform2D through a texture. It lights "
                 "sprites and tile map layers whose light_layers shares a bit with "
                 "lit_layers, in canvases its layer range holds; with shadow_enabled, "
                 "Occluder2D polygons and tiles' occluders cast shadows from it.")
        .describe("enabled", {.doc = "Shine."})
        .describe("texture",
                  {.doc = "Project path of a PNG, BMP or KTX2 file whose color and alpha "
                          "shape the light; \"\" is a soft round light 256 pixels "
                          "across."})
        .describe("texture_scale", {.doc = "Scales the texture.", .min = 0})
        .describe("offset", {.doc = "Moves the texture from the light, in pixels."})
        .describe("texture_scroll",
                  {.doc = "Scrolls the texture by this much of its size a second, wrapping, in "
                          "whole texels."})
        .describe("color", light_color)
        .describe("energy", energy)
        .describe("blend_mode", light_blend)
        .describe("height", {.doc = "Pixels above the plane, for normal maps: at 0 it lights "
                                    "them only from the side."})
        .describe("range_z_min", z_min)
        .describe("range_z_max", z_max)
        .describe("range_layer_min", layer_min)
        .describe("range_layer_max", layer_max)
        .describe("lit_layers", cull_mask)
        .describe("shadow_enabled", shadow_enabled)
        .describe("shadow_color", shadow_color)
        .describe("shadow_filter", shadow_filter)
        .describe("shadow_filter_smooth", shadow_smooth)
        .describe("shadow_layers", shadow_mask)
        .describe("temperature",
                  {.doc = "Kelvin that tints color, as a 3D light's light_temperature; 0 keeps "
                          "color as it is.",
                   .min = 0,
                   .max = 20000});

    registry.add<SunLight2D>()
        .set_doc("Light from one direction over everything, such as the sun. It shines down the "
                 "screen, turned by the entity's Transform2D rotation. Masks, ranges and shadows "
                 "work as PointLight2D's.")
        .describe("enabled", {.doc = "Shine."})
        .describe("color", light_color)
        .describe("energy", energy)
        .describe("blend_mode", light_blend)
        .describe("height", {.doc = "For normal maps: from 0, along the plane, to 1, straight "
                                    "down onto it.",
                             .min = 0,
                             .max = 1})
        .describe("max_distance",
                  {.doc = "How far shadows reach past their occluders, in pixels.", .min = 0})
        .describe("range_z_min", z_min)
        .describe("range_z_max", z_max)
        .describe("range_layer_min", layer_min)
        .describe("range_layer_max", layer_max)
        .describe("lit_layers", cull_mask)
        .describe("shadow_enabled", shadow_enabled)
        .describe("shadow_color", shadow_color)
        .describe("shadow_filter", shadow_filter)
        .describe("shadow_filter_smooth", shadow_smooth)
        .describe("shadow_layers", shadow_mask)
        .describe("temperature",
                  {.doc = "Kelvin that tints color, as a 3D light's light_temperature; 0 keeps "
                          "color as it is.",
                   .min = 0,
                   .max = 20000});

    registry.add<Occluder2D>()
        .set_doc("A polygon that casts shadows from lights with shadow_enabled, placed by the "
                 "entity's Transform2D.")
        .describe("polygon", {.doc = "Points as [x, y] in pixels."})
        .describe("closed", {.doc = "Join the last point to the first."})
        .describe("cull_mode",
                  {.doc = "Leave out edges that run clockwise or counter_clockwise around the "
                          "light, as seen on screen. For a polygon wound clockwise, "
                          "counter_clockwise lets light into it, lighting its own sprite.",
                   .choices = {"disabled", "clockwise", "counter_clockwise"}})
        .describe("sdf_collision",
                  {.doc = "GPU particles whose process material collides bounce off it or die."})
        .describe("light_layers",
                  {.doc = "Casts shadows from lights whose shadow_layers shares a bit.",
                   .min = 0,
                   .max = kMaxMask});

    registry.add<AmbientTint2D>()
        .set_doc("Tints everything lit in its canvas: the light the world, or the ScreenLayer "
                 "it is in, has where no light reaches. One per canvas.")
        .describe("color", {.doc = "As [r, g, b, a] from 0 to 1.", .min = 0, .max = 1});

    registry.add<Reflection2D>()
        .set_doc("A 2D reflection, SlashEngine's own: a rect whose top edge, at the entity's "
                 "Transform2D, is a mirror line, showing what its canvas drew before it above "
                 "the line upside down below it, rippled, faded and tinted, as water or a "
                 "polished floor.")
        .describe("size",
                  {.doc = "Across and down from the line, in the canvas's pixels.", .min = 0})
        .describe(
            "tint",
            {.doc = "Multiplies the reflection, as [r, g, b, a] from 0 to 1.", .min = 0, .max = 1})
        .describe("opacity", {.doc = "How much of the reflection shows at the line, from 0 to 1.",
                              .min = 0,
                              .max = 1})
        .describe("fade",
                  {.doc = "How much of that opacity it loses by the bottom, from 0 (none) to 1 "
                          "(all of it).",
                   .min = 0,
                   .max = 1})
        .describe(
            "ripple_amplitude",
            {.doc = "Pixels the reflection shifts sideways at most; 0 keeps it still.", .min = 0})
        .describe("ripple_wavelength",
                  {.doc = "Pixels down the rect from one ripple to the next.", .min = 1})
        .describe("ripple_speed", {.doc = "Ripples a second that pass down the rect."})
        .describe("sort_order",
                  {.doc = "Draw order among its canvas's sprites; it reflects what draws before "
                          "it."})
        .describe("sort_order_relative", {.doc = "Whether sort_order adds to its parents'."})
        .describe("visible", {.doc = "Hidden reflections draw nothing."});

    const FieldMeta limit{.doc = "Edge of the world the view stays inside, in pixels."};
    const FieldMeta drag_margin{
        .doc = "How far the entity moves from the center before the camera follows, as a share "
               "of half the screen.",
        .min = 0,
        .max = 1};
    const FieldMeta drag_offset{
        .doc = "Where the camera sits within its drag margins, from -1 to 1.", .min = -1, .max = 1};
    registry.add<Camera2D>()
        .set_doc("The part of the world the window shows, seen from the entity's Transform2D. The "
                 "first enabled one in drawing order is current. Controls stay put on the screen.")
        .describe("enabled", {.doc = "Whether it can be the current camera."})
        .describe("anchor_mode", {.doc = "\"drag_center\" puts the middle of the screen at the "
                                         "camera; \"fixed_top_left\" its top left corner.",
                                  .choices = {"drag_center", "fixed_top_left"}})
        .describe("ignore_rotation", {.doc = "Keep the view upright when the camera turns."})
        .describe("offset", {.doc = "Moves the view, in pixels, as [x, y]."})
        .describe("zoom", {.doc = "[2, 2] shows things twice as big; 0 counts as 1."})
        .describe("limit_enabled", {.doc = "Keep the view inside the limits."})
        .describe("limit_left", limit)
        .describe("limit_top", limit)
        .describe("limit_right", limit)
        .describe("limit_bottom", limit)
        .describe("limit_smoothed",
                  {.doc = "With position smoothing, glide to the limits instead of stopping."})
        .describe("position_smoothing_enabled",
                  {.doc = "Glide after the entity instead of moving with it."})
        .describe(
            "position_smoothing_speed",
            {.doc = "Each tick it closes this times the tick's seconds of the gap.", .min = 0})
        .describe("rotation_smoothing_enabled",
                  {.doc = "Turn smoothly with the entity, when not ignoring rotation."})
        .describe("rotation_smoothing_speed",
                  {.doc = "Each tick it turns this times the tick's seconds of the way.", .min = 0})
        .describe("drag_horizontal_enabled",
                  {.doc = "Follow the entity across only when it leaves the drag margins."})
        .describe("drag_vertical_enabled",
                  {.doc = "Follow the entity up and down only when it leaves the drag margins."})
        .describe("drag_horizontal_offset", drag_offset)
        .describe("drag_vertical_offset", drag_offset)
        .describe("drag_left_margin", drag_margin)
        .describe("drag_top_margin", drag_margin)
        .describe("drag_right_margin", drag_margin)
        .describe("drag_bottom_margin", drag_margin);

    registry.add<ScreenLayer>()
        .set_doc("A canvas of its own over or under the world: the entities in its children, and "
                 "theirs, draw in it, moved by its offset, rotation and scale instead of the "
                 "camera. Canvases draw in order of layer; the world is layer 0. Its controls lay "
                 "out in the viewport. Lights whose layer range holds its layer shade it; a "
                 "AmbientTint2D in it tints only it.")
        .describe("layer", {.doc = "Draws over canvases with a lower layer; the world is 0, under "
                                   "a ScreenLayer of 0. Negative layers draw behind the world."})
        .describe("visible", {.doc = "Hides everything in it when false."})
        .describe("offset", {.doc = "Moves it, in pixels, as [x, y]."})
        .describe("rotation", {.doc = "Turns it around its top left, in radians."})
        .describe("scale", {.doc = "Scales it from its top left, as [x, y]."})
        .describe("follow_viewport_enabled",
                  {.doc = "Seen through the camera too, as part of the world in front of it or "
                          "behind it."})
        .describe("follow_viewport_scale",
                  {.doc = "Following the viewport, scales it around the middle of the screen: "
                          "below 1 looks farther than the world, above 1 nearer."})
        .describe("children",
                  {.doc = "Entities that draw in it, with their own children: 2D entities and "
                          "controls with no parent."});

    registry.add<Parallax2D>()
        .set_doc(
            "Scrolls the entity's children at a different speed from the camera: each tick it sets "
            "the entity's Transform2D position from the camera's view. With a repeat_size its "
            "children draw again every repeat_size, so a background goes on forever.")
        .describe("scroll_scale",
                  {.doc = "How fast it scrolls as the camera moves, as [x, y]: 0 stays on the "
                          "screen, 1 moves with the world, 0.5 looks far away."})
        .describe("scroll_offset", {.doc = "Where it sits when the view is at [0, 0], in pixels."})
        .describe("repeat_size",
                  {.doc = "Draws the children again every this many pixels, as [x, y]; 0 for "
                          "none. At least the screen's size covers it.",
                   .min = 0})
        .describe(
            "autoscroll",
            {.doc = "Pixels a second scroll_offset moves by, as [x, y]; only with a repeat_size."})
        .describe("repeat_times", {.doc = "Copies drawn each way past the first, half of them "
                                          "before it, for a view zoomed out.",
                                   .min = 1})
        .describe("limit_begin",
                  {.doc = "Top left of the views it scrolls for, in pixels; past it, it stops."})
        .describe("limit_end", {.doc = "Bottom right of the views it scrolls for, in pixels."})
        .describe("follow_viewport",
                  {.doc = "Off for one in a ScreenLayer that doesn't follow the viewport, so it "
                          "scrolls as if it did."})
        .describe("ignore_camera_scroll",
                  {.doc = "Leave screen_offset alone, so code or an animation scrolls it."})
        .describe("screen_offset",
                  {.doc = "The view it scrolls for, set each tick from the current camera: the "
                          "middle of the screen in the world less half the screen."});

    register_3d_components(registry);
    register_path_components(registry);
    register_csg_components(registry);
    register_gridmap_components(registry);
    register_terrain_components(registry);
    register_physics_components(registry);
    register_physics_3d_components(registry);
    register_navigation_components(registry);
    register_particle_components(registry);
    register_audio_components(registry);
    register_ui_components(registry);
    register_network_components(registry);
}

} // namespace slash::world
