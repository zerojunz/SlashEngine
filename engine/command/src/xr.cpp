#include "slash/command/xr.hpp"

#include "schemas.hpp"

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/xr/face.hpp"
#include "slash/xr/openxr.hpp"
#include "slash/xr/xr.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

json::Value numbers(std::size_t count, std::string_view description) {
    json::Value schema = property("array", description);
    schema["items"]["type"] = "number";
    schema["minItems"] = count;
    schema["maxItems"] = count;
    return schema;
}

json::Value pose_properties_schema(std::string_view what) {
    json::Object properties{
        {"position", numbers(3, "Meters in the play space.")},
        {"rotation", numbers(3, "Radians, as Transform3D's.")},
        {"linear_velocity", numbers(3, "Meters a second.")},
        {"angular_velocity", numbers(3, "Radians a second.")},
        {"tracking", property("boolean", "false loses its tracking.")},
        {"confidence", enum_property({"low", "high"}, "Default: high.")},
    };
    json::Value schema = params_schema(std::move(properties));
    schema["description"] = what;
    return schema;
}

json::Value tracker_schema() {
    json::Value poses;
    poses["type"] = "object";
    poses["description"] = "Poses by name.";
    poses["additionalProperties"] = pose_properties_schema("");
    json::Value input;
    input["description"] = "A button (boolean), trigger (number) or thumbstick ([x, y]).";
    input["type"] = json::Array{"boolean", "number", "array"};
    input["items"]["type"] = "number";
    input["minItems"] = 2;
    input["maxItems"] = 2;
    json::Value inputs;
    inputs["type"] = "object";
    inputs["description"] = "Inputs by action name, as trigger, grip, primary or ax_button.";
    inputs["additionalProperties"] = std::move(input);
    json::Value shapes;
    shapes["type"] = "object";
    shapes["description"] = "A face tracker's weights by face shape, in Unified Expressions "
                            "(JawOpen) or ARKit (jawOpen) names; the rest stay.";
    shapes["additionalProperties"]["type"] = "number";
    json::Object properties{
        {"type",
         enum_property({"head", "controller", "basestation", "anchor", "hand", "body", "face"},
                       "Adds a tracker of this type, or changes one's.")},
        {"hand", enum_property({"unknown", "left", "right"}, "")},
        {"profile", property("string", "The interaction profile.")},
        {"position", numbers(3, "Moves every pose, in meters in the play space.")},
        {"rotation", numbers(3, "Turns every pose, in radians as Transform3D's.")},
        {"tracking", property("boolean", "Every pose's.")},
        {"poses", std::move(poses)},
        {"inputs", std::move(inputs)},
        {"blend_shapes", std::move(shapes)},
        {"remove", property("boolean", "Takes the tracker away.")},
    };
    return params_schema(std::move(properties));
}

Vec3 vec3_of(const json::Value& value) {
    const json::Array& items = value.as_array();
    return {static_cast<float>(items[0].as_double()), static_cast<float>(items[1].as_double()),
            static_cast<float>(items[2].as_double())};
}

// Sets what params give of a pose: a position or rotation keeps the other.
void apply_pose(const json::Value& params, xr::TestPose& pose) {
    world::Transform3D transform;
    transform.position = pose.transform.origin;
    transform.rotation = world::euler(world::orthonormalized(pose.transform));
    bool moved = false;
    if (const json::Value* position = params.find("position")) {
        transform.position = vec3_of(*position);
        moved = true;
    }
    if (const json::Value* rotation = params.find("rotation")) {
        transform.rotation = vec3_of(*rotation);
        moved = true;
    }
    if (moved) {
        pose.transform = world::affine(transform);
    }
    if (const json::Value* velocity = params.find("linear_velocity")) {
        pose.linear_velocity = vec3_of(*velocity);
    }
    if (const json::Value* velocity = params.find("angular_velocity")) {
        pose.angular_velocity = vec3_of(*velocity);
    }
    if (const json::Value* tracking = params.find("tracking")) {
        pose.tracking = tracking->as_bool();
    }
    if (const json::Value* confidence = params.find("confidence")) {
        pose.confidence =
            confidence->as_string() == "low" ? xr::Confidence::Low : xr::Confidence::High;
    }
}

std::vector<std::string> names_of(const std::map<std::string, xr::TestTracker, std::less<>>& map) {
    std::vector<std::string> names;
    names.reserve(map.size());
    for (const auto& [name, tracker] : map) {
        names.push_back(name);
    }
    return names;
}

// Finds what would make set_tracker fail, before it changes anything.
Reply check_tracker(xr::TestInterface& test, const std::string& name, const json::Value& params,
                    const std::string& at) {
    const auto& trackers = test.trackers();
    if (const json::Value* remove = params.find("remove"); remove != nullptr && remove->as_bool()) {
        return Reply::success({});
    }
    if (!trackers.contains(name) && params.find("type") == nullptr) {
        std::string message =
            "the test headset has no tracker " + quoted(name) + "; give its type to add one";
        const std::vector<std::string> names = names_of(trackers);
        if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
            message += ", or did you mean " + quoted(hint) + "?";
        }
        return param_error(code::kNotFound, at, message);
    }
    if (const json::Value* shapes = params.find("blend_shapes")) {
        for (const auto& [shape_name, weight] : shapes->as_object()) {
            if (!xr::face_shape_named(shape_name)) {
                std::vector<std::string_view> names;
                names.reserve(xr::kFaceShapeCount);
                for (std::size_t i = 0; i < xr::kFaceShapeCount; ++i) {
                    names.push_back(xr::face_shape_name(i));
                }
                std::string message = quoted(shape_name) + " isn't a face shape";
                if (const std::string_view hint = closest_match(shape_name, names); !hint.empty()) {
                    message += "; did you mean " + quoted(hint) + "?";
                }
                return param_error(code::kInvalidParams,
                                   at + "/blend_shapes/" + json::pointer_escape(shape_name),
                                   message);
            }
        }
    }
    return Reply::success({});
}

// Applies one tracker's changes; check_tracker has already accepted them.
void set_tracker(xr::TestInterface& test, const std::string& name, const json::Value& params) {
    auto& trackers = test.trackers();
    auto found = trackers.find(name);
    if (const json::Value* remove = params.find("remove"); remove != nullptr && remove->as_bool()) {
        if (found != trackers.end()) {
            trackers.erase(found);
        }
        return;
    }
    if (found == trackers.end()) {
        found = trackers.emplace(name, xr::TestTracker{}).first;
    }
    xr::TestTracker& tracker = found->second;
    // The schema allows only names these know.
    if (const json::Value* type = params.find("type")) {
        tracker.type = xr::tracker_type_named(type->as_string()).value_or(tracker.type);
    }
    if (const json::Value* hand = params.find("hand")) {
        tracker.hand = xr::hand_named(hand->as_string()).value_or(tracker.hand);
    }
    if (const json::Value* profile = params.find("profile")) {
        tracker.profile = profile->as_string();
    }
    if (tracker.poses.empty() &&
        (params.find("position") != nullptr || params.find("rotation") != nullptr)) {
        tracker.poses["default"];
    }
    for (auto& [pose_name, pose] : tracker.poses) {
        apply_pose(params, pose);
    }
    if (const json::Value* poses = params.find("poses")) {
        for (const auto& [pose_name, pose_params] : poses->as_object()) {
            apply_pose(pose_params, tracker.poses[pose_name]);
        }
    }
    if (const json::Value* shapes = params.find("blend_shapes")) {
        for (const auto& [shape_name, weight] : shapes->as_object()) {
            // check_tracker refused the names that are no shape's.
            if (const std::optional<std::size_t> shape = xr::face_shape_named(shape_name)) {
                tracker.blend_shapes.insert_or_assign(*shape,
                                                      static_cast<float>(weight.as_double()));
            }
        }
    }
    if (const json::Value* inputs = params.find("inputs")) {
        for (const auto& [input_name, value] : inputs->as_object()) {
            if (value.is_bool()) {
                tracker.inputs.insert_or_assign(input_name, value.as_bool());
            } else if (value.is_number()) {
                tracker.inputs.insert_or_assign(input_name, static_cast<float>(value.as_double()));
            } else {
                const json::Array& axis = value.as_array();
                tracker.inputs.insert_or_assign(input_name,
                                                Vec2{static_cast<float>(axis[0].as_double()),
                                                     static_cast<float>(axis[1].as_double())});
            }
        }
    }
}

// Switches the session between the test headset and the machine's OpenXR runtime. A failed
// command puts the server's trackers back, which only matches the interfaces when nothing else
// changed with them, so the switch is a command of its own.
Reply use_interface(world::World& world, xr::TestInterface& test, const std::string& name,
                    const json::Value& params) {
    if (params.as_object().size() != 1) {
        return param_error(code::kInvalidArgument, "/interface",
                           "interface switches on its own; send the other changes after it");
    }
    xr::Interface* openxr = xr::find_interface(world, "OpenXR");
    if (name == "test") {
        if (openxr != nullptr && openxr->is_initialized()) {
            openxr->uninitialize(world);
        }
        if (!test.is_initialized()) {
            if (auto started = test.initialize(world); !started) {
                return Reply::failure(started.error());
            }
        }
    } else if (openxr == nullptr || !openxr->is_initialized()) {
        const bool was_running = test.is_initialized();
        test.uninitialize(world);
        if (auto started = xr::use_openxr_interface(world); !started) {
            if (was_running) {
                (void)test.initialize(world);
            }
            return param_error(code::kPlatformFailure, "/interface", started.error().message);
        }
    }
    json::Value out;
    out["tick"] = world.tick();
    return Reply::success(std::move(out));
}

// The rest of xr.set, after "interface". Everything that can fail is checked before the first
// change: starting the headset announces its trackers at once, and nothing takes an event back.
Reply set_headset(world::World& world, xr::TestInterface& headset, const json::Value& params) {
    const json::Value* initialize = params.find("initialize");
    if (initialize != nullptr && initialize->as_bool() && !headset.is_initialized() &&
        headset.trackers().empty()) {
        // What initialize() does first, so the trackers below are checked against the head and
        // hands it starts with. It sends no event, and xr_set puts it back when a check fails.
        headset.reset_trackers(world);
    }
    const json::Value* trackers = params.find("trackers");
    if (trackers != nullptr) {
        for (const auto& [name, tracker] : trackers->as_object()) {
            Reply checked =
                check_tracker(headset, name, tracker, "/trackers/" + json::pointer_escape(name));
            if (!checked.ok) {
                return checked;
            }
        }
    }
    std::optional<xr::PlayArea> play_area;
    if (const json::Value* mode = params.find("play_area_mode")) {
        play_area = xr::play_area_named(mode->as_string()).value_or(xr::PlayArea::Unknown);
        if (!headset.supports_play_area_mode(*play_area)) {
            return param_error(code::kInvalidArgument, "/play_area_mode",
                               "the test headset has no " + quoted(mode->as_string()) +
                                   " play area");
        }
    }
    if (initialize != nullptr) {
        if (initialize->as_bool()) {
            if (auto started = headset.initialize(world); !started) {
                return Reply::failure(started.error());
            }
        } else {
            headset.uninitialize(world);
        }
    }
    if (trackers != nullptr) {
        for (const auto& [name, tracker] : trackers->as_object()) {
            set_tracker(headset, name, tracker);
        }
    }
    if (play_area) {
        (void)headset.set_play_area_mode(world, *play_area);
    }
    if (const json::Value* size = params.find("play_area_size")) {
        const json::Array& items = size->as_array();
        headset.set_play_area_size(
            {static_cast<float>(items[0].as_double()), static_cast<float>(items[1].as_double())});
    }
    if (const json::Value* ipd = params.find("ipd")) {
        headset.set_ipd(static_cast<float>(ipd->as_double()));
    }
    if (const json::Value* size = params.find("render_target_size")) {
        const json::Array& items = size->as_array();
        headset.set_render_target_size({static_cast<std::int32_t>(items[0].as_int()),
                                        static_cast<std::int32_t>(items[1].as_int())});
    }
    if (const json::Value* blend = params.find("environment_blend_mode")) {
        (void)headset.set_environment_blend_mode(
            xr::blend_mode_named(blend->as_string()).value_or(xr::BlendMode::Opaque));
    }
    if (const json::Value* center = params.find("center_on_hmd")) {
        const std::string& mode = center->as_string();
        xr::RotationMode rotation = xr::RotationMode::ResetFullRotation;
        if (mode == "reset_but_keep_tilt") {
            rotation = xr::RotationMode::ResetButKeepTilt;
        } else if (mode == "dont_reset_rotation") {
            rotation = xr::RotationMode::DontResetRotation;
        }
        const json::Value* keep = params.find("keep_height");
        xr::center_on_hmd(world, rotation, keep == nullptr || keep->as_bool());
    }
    json::Value out;
    out["tick"] = world.tick();
    return Reply::success(std::move(out));
}

Reply xr_set(Session& session, const json::Value& params) {
    world::World& world = session.world();
    xr::TestInterface* test = xr::test_interface(world);
    if (test == nullptr) {
        return Reply::failure(code::kNotFound, "this session has no test headset");
    }
    if (const json::Value* use = params.find("interface")) {
        return use_interface(world, *test, use->as_string(), params);
    }
    // xr.set changes no entity, so the session keeps no copy of the world to put back: when the
    // call fails, the headset goes back to how it was here.
    const xr::Snapshot before = xr::save(world);
    Reply reply = set_headset(world, *test, params);
    if (!reply.ok) {
        xr::restore(world, before);
    }
    return reply;
}

Reply xr_state(Session& session, const json::Value& params) {
    std::vector<std::string> names;
    if (const json::Value* trackers = params.find("trackers")) {
        for (const json::Value& name : trackers->as_array()) {
            names.push_back(name.as_string());
        }
    }
    return Reply::success(xr::state_json(session.world(), names));
}

} // namespace

void register_xr_commands(Registry& registry) {
    using enum Capability;
    json::Value names = property("array", "Tracker names to return; default all.");
    names["items"]["type"] = "string";
    registry.add({
        .name = "xr.state",
        .description = "Returns XR: the interfaces, the trackers' poses and inputs, the XR "
                       "nodes and whether they are tracked, haptic pulses and problems.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"trackers", std::move(names)}}),
        .handler = xr_state,
    });
    json::Value trackers;
    trackers["type"] = "object";
    trackers["description"] = "Changes by tracker name: head, left_hand, right_hand or new ones.";
    trackers["additionalProperties"] = tracker_schema();
    json::Value ipd = property("number", "Meters between the eyes. Default: 0.064.");
    ipd["minimum"] = 0;
    ipd["maximum"] = 0.2;
    json::Value target = property("array", "Each view's image, in pixels. Default: [1024, 1024].");
    target["items"]["type"] = "integer";
    target["items"]["minimum"] = 1;
    target["items"]["maximum"] = 4096;
    target["minItems"] = 2;
    target["maxItems"] = 2;
    registry.add({
        .name = "xr.set",
        .description = "Moves the test headset's trackers, presses their inputs and sets its "
                       "play area, as a player would; the server has them at the next tick, "
                       "which it returns.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({
            {"interface",
             enum_property({"test", "openxr"},
                           "Switches to the test headset or the machine's OpenXR runtime; alone.")},
            {"initialize", property("boolean", "Starts or stops the test headset.")},
            {"trackers", std::move(trackers)},
            {"play_area_mode", enum_property({"sitting", "roomscale", "stage"},
                                             "The play area the headset tracks in.")},
            {"play_area_size", numbers(2, "Meters, x by z.")},
            {"environment_blend_mode",
             enum_property(
                 {"opaque", "additive", "alpha"},
                 "How the picture blends with the world: opaque for VR, the others for AR.")},
            {"ipd", std::move(ipd)},
            {"render_target_size", std::move(target)},
            {"center_on_hmd",
             enum_property(
                 {"reset_full_rotation", "reset_but_keep_tilt", "dont_reset_rotation"},
                 "Makes where the head is the play space's center; not in the stage play area.")},
            {"keep_height", property("boolean", "With center_on_hmd. Default: true.")},
        }),
        .handler = xr_set,
    });
}

} // namespace slash::command
