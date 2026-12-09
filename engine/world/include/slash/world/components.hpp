#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/reflect.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <map>
#include <numbers>
#include <string>
#include <vector>

// Components every SlashEngine world understands.
namespace slash::world {

class ComponentRegistry;

// Position, rotation and scale in 2D. Units are pixels, and y points down. An entity listed in
// another's children is placed in its parent's space: its global transform is its parent's global
// transform, then its own (see tree2d.hpp).
struct Transform2D {
    Vec2 position;
    float rotation = 0.0F; // radians, clockwise
    Vec2 scale{1.0F, 1.0F};
    float skew = 0.0F; // radians the y axis leans from square to the x axis
    // Placed in the world, not its parent's space, and drawn after its parent's tree without its
    // parent's tint or z_index; a hidden parent still hides it.
    bool top_level = false;
    std::vector<entt::entity> children; // entities placed in its space, in drawing order
};
SLASH_COMPONENT(Transform2D, position, rotation, scale, skew, top_level, children)

// Position, rotation and scale in 3D. Units are meters, and y points up. An entity listed in
// another's children is placed in its parent's space (see tree3d.hpp).
struct Transform3D {
    Vec3 position;
    // Radians about each axis, applied in YXZ order: z, then x, then y.
    Vec3 rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};
    bool visible = true; // false hides it and the entities under it
    // Placed in the world, not its parent's space; a hidden parent still hides it.
    bool top_level = false;
    std::vector<entt::entity> children; // entities placed in its space

    friend bool operator==(const Transform3D&, const Transform3D&) = default;
};
SLASH_COMPONENT(Transform3D, position, rotation, scale, visible, top_level, children)

// ---- 3D drawing (engine/scene3d) ----

// Draws the entity's mesh at its Transform3D: its primitive mesh component (BoxGeometry,
// SphereGeometry and the rest), colored by its Surface3D, or a default material without one; or a
// model file, with its own materials.
struct Model3D {
    // A .gltf, .glb, .obj, .fbx, .blend or .model.json file's meshes, placed as its nodes place
    // them, in place of a primitive mesh component; "" for none. A Surface3D on the entity replaces
    // the file's materials.
    std::string mesh;
    // The render layers it is on: cameras whose cull_mask and lights whose light_cull_mask share
    // a bit with them see it and light it.
    std::uint32_t layers = 1;
    // Which lights' shadows it casts: "off", "on", "double_sided" (with no faces culled) or
    // "shadows_only" (it casts but isn't seen).
    std::string cast_shadow = "on";
    // How it takes part in global illumination: "static" meshes are baked into a BakedLighting3D's
    // lightmap (and lit by it), "dynamic" ones take their ambient light from its light probes, and
    // "disabled" ones from neither. gi_lightmap_texel_scale scales its lightmap's texels across.
    std::string lighting_mode = "static";
    float lightmap_texel_scale = 1.0F;
    // Times its size when picking a coarser LOD of a model's surfaces: above 1 keeps detail further
    // away, below 1 drops it sooner.
    float lod_bias = 1.0F;
    // A research feature, SlashEngine's own (docs/reference/virtualized-geometry.md): the model's
    // surfaces draw as a hierarchy of clusters of triangles (scene3d::build_cluster_hierarchy) cut
    // for the camera, each part as fine as its distance needs, in place of their LODs. Skinned and
    // lightmapped surfaces draw as they are.
    bool virtualized = false;
    // Always drawn, never hidden by OccluderInstance3Ds.
    bool skip_occlusion = false;
    // A spatial .material.json file (a game's shader) or a .standard_material.json file that takes
    // the place of every surface's material; "" for none. It goes before a Surface3D on the entity.
    std::string material;
    // Values for the spatial material's params, as Sprite2D's material_params.
    std::map<std::string, json::Value> material_params;
    // The weights of the model's blend shapes, by name: 0 leaves a shape out and 1 applies it
    // whole. A name moves the shape of that name in every mesh of the model; shapes not named keep
    // their mesh's weight, and animations' blend shape tracks blend from these.
    std::map<std::string, float> blend_shapes;

    friend bool operator==(const Model3D&, const Model3D&) = default;
};
SLASH_COMPONENT(Model3D, mesh, layers, cast_shadow, lighting_mode, lightmap_texel_scale, lod_bias,
                virtualized, skip_occlusion, material, material_params, blend_shapes)

// Draws the entity's meshes only within a range of distances from the camera, measured to its
// global origin: hidden nearer than begin and from end on (0: no far end). With a parent, it is
// drawn only while the camera is nearer the parent than the parent's begin, so a coarse stand-in
// (the parent, which hlod.build makes) takes its place further away.
struct VisibilityRange3D {
    float begin = 0.0F;
    float end = 0.0F;
    entt::entity parent = entt::null;

    friend bool operator==(const VisibilityRange3D&, const VisibilityRange3D&) = default;
};
SLASH_COMPONENT(VisibilityRange3D, begin, end, parent)

// Blends the entity's meshes into the other blending meshes they cross, in the clustered renderer
// with the project's rendering.mesh_blend on: where two meet on screen, each one's surface fades
// into the other's across the seam instead of meeting at a hard line. A profile from
// rendering.mesh_blend.profiles gives how far and how steeply; the other fields tune it for this
// entity alone (docs/reference/rendering.md#mesh-blending).
struct MeshBlend3D {
    bool enabled = true;
    // The profile it starts from: "small", "medium", "large", "extra_large" or one the project
    // adds.
    std::string profile = "medium";
    // How far each side of a seam the blend reaches, in meters; 0 takes the profile's.
    float size = 0.0F;
    // How steep the blend is (1 across the whole size, 2 across half of it); 0 takes the
    // profile's.
    float sharpness = 0.0F;
    // How much world-space noise breaks up the seam, 0 to 1; below 0 takes the profile's.
    float noise = -1.0F;
    // Added to the profile's lean, -1 to 1: the side with the higher bias spreads onto the other.
    float bias = 0.0F;
    // Times the profile's strength: 0 leaves the seam hard.
    float strength = 1.0F;
    // Entities in the same group (above 0) never blend with each other, as one entity's meshes
    // don't; 0 puts it in a group of its own.
    std::uint32_t group = 0;
    // The blend layers it is on, and those it blends with: two meshes blend only when each one's
    // blend_mask shares a bit with the other's blend_layers.
    std::uint32_t blend_layers = 1;
    std::uint32_t blend_mask = 0xFFFFFFFFU;

    friend bool operator==(const MeshBlend3D&, const MeshBlend3D&) = default;
};
SLASH_COMPONENT(MeshBlend3D, enabled, profile, size, sharpness, noise, bias, strength, group,
                blend_layers, blend_mask)

// One instance of a ModelInstances3D's mesh: where it is in the entity's space, as a Transform3D's
// position, rotation (radians, YXZ order) and scale.
struct MultiMeshInstance {
    Vec3 position;
    Vec3 rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};

    friend bool operator==(const MultiMeshInstance&, const MultiMeshInstance&) = default;
};
SLASH_REFLECT(MultiMeshInstance, position, rotation, scale)

// Draws a model many times: each instance where its transform puts it in the entity's space.
// Scatter rules make them.
struct ModelInstances3D {
    // A .gltf, .glb, .obj, .fbx, .blend or .model.json file, as Model3D's mesh. A
    // Surface3D on the entity replaces its materials.
    std::string mesh;
    std::vector<MultiMeshInstance> instances;
    // How many of the instances draw, from the first; -1 for all of them.
    int visible_instance_count = -1;
    std::uint32_t layers = 1;       // as Model3D's
    std::string cast_shadow = "on"; // as Model3D's
    float lod_bias = 1.0F;          // as Model3D's

    friend bool operator==(const ModelInstances3D&, const ModelInstances3D&) = default;
};
SLASH_COMPONENT(ModelInstances3D, mesh, instances, visible_instance_count, layers, cast_shadow,
                lod_bias)

// The instances painted of one foliage type, as a group of Unreal's foliage instances: type names a
// .foliage.json file (3D) and instances holds seven numbers each, x, y, z, rotation x, y, z
// (radians, YXZ order) and scale, in the Foliage3D's space. foliage.paint fills it.
struct FoliageGroup3D {
    std::string type;
    std::vector<float> instances;

    friend bool operator==(const FoliageGroup3D&, const FoliageGroup3D&) = default;
};
SLASH_REFLECT(FoliageGroup3D, type, instances)

// Painted plants and rocks, after Unreal's InstancedFoliageActor: each group's instances draw
// their type's model, bend in the wind, part for characters and block them as the type says.
struct Foliage3D {
    std::vector<FoliageGroup3D> groups;
    std::uint32_t layers = 1;          // render layers, as Model3D's
    std::uint32_t collision_layer = 1; // the layers types with collision block on
    std::uint32_t collision_mask = 1;
    float lod_bias = 1.0F; // as Model3D's

    friend bool operator==(const Foliage3D&, const Foliage3D&) = default;
};
SLASH_COMPONENT(Foliage3D, groups, layers, collision_layer, collision_mask, lod_bias)

// Poses the skeleton of the model the entity's Model3D draws by hand: each bone, or other node of
// the model, named in these maps takes the position, the rotation (radians about each axis, in
// Transform3D's order) or the scale given, in its parent's space, in place of what its animation or
// its rest pose gives it.
struct Skeleton3D {
    std::map<std::string, Vec3> bone_positions;
    std::map<std::string, Vec3> bone_rotations;
    std::map<std::string, Vec3> bone_scales;
    // Shows the rest pose, leaving out animations and these maps.
    bool show_rest_only = false;

    friend bool operator==(const Skeleton3D&, const Skeleton3D&) = default;
};
SLASH_COMPONENT(Skeleton3D, bone_positions, bone_rotations, bone_scales, show_rest_only)

// Skeleton modifiers turn bones of the model an entity's Model3D draws after its animations and
// Skeleton3D: those on the entity, then those on each entity in its Transform3D children, in list
// order; on each, TwoBoneIK3D, FabrikIK3D, CcdIK3D, JacobianIK3D, then BoneSimulation3D. Each moves
// the pose influence of the way.

// One arm or leg a TwoBoneIK3D bends: from root_bone through middle_bone to end_bone (or, with
// use_virtual_end, to a point end_bone_length past middle_bone), the end reaching for the target
// entity and bending toward the pole entity.
struct TwoBoneIKSetting {
    std::string root_bone;
    std::string middle_bone;
    std::string end_bone;
    // "from_parent" (the way from its parent to it), or "plus_x", "minus_x", "plus_y",
    // "minus_y", "plus_z" or "minus_z" in the bone's space.
    std::string end_bone_direction = "from_parent";
    // The middle bone's axis rolled toward the pole: "none", "plus_x", "minus_x", "plus_y",
    // "minus_y", "plus_z", "minus_z" or "custom" (pole_direction_vector).
    std::string pole_direction = "none";
    Vec3 pole_direction_vector;
    float end_bone_length = 0.0F;
    entt::entity target{entt::null};
    entt::entity pole{entt::null};
    bool use_virtual_end = false;
    // Reaches with a point end_bone_length along end_bone_direction from the end bone.
    bool extend_end_bone = false;

    friend bool operator==(const TwoBoneIKSetting&, const TwoBoneIKSetting&) = default;
};
SLASH_REFLECT(TwoBoneIKSetting, root_bone, middle_bone, end_bone, use_virtual_end, extend_end_bone,
              end_bone_direction, end_bone_length, target, pole, pole_direction,
              pole_direction_vector)

// Bends two bones so the end of the second reaches a target.
struct TwoBoneIK3D {
    std::vector<TwoBoneIKSetting> settings;
    float influence = 1.0F;
    bool active = true;
    // Bone lengths come from where the bones are posed, not where they rest.
    bool mutable_bone_axes = true;

    friend bool operator==(const TwoBoneIK3D&, const TwoBoneIK3D&) = default;
};
SLASH_COMPONENT(TwoBoneIK3D, settings, active, influence, mutable_bone_axes)

// How one bone of a chain may turn: only about rotation_axis, and within a cone around where it
// points at rest (limitation "cone", limitation_angle radians across).
struct ChainIKJoint {
    // "all", "x", "y", "z" or "custom" (rotation_axis_vector), in the bone's space.
    std::string rotation_axis = "all";
    std::string limitation; // "" or "cone"
    // Which way is right in the cone's space: "none", "plus_x", ... or "custom".
    std::string limitation_right_axis = "none";
    Vec3 rotation_axis_vector{1.0F, 0.0F, 0.0F};
    Vec3 limitation_right_axis_vector{1.0F, 0.0F, 0.0F};
    // The cone turned by radians about each axis, as Transform3D's rotation.
    Vec3 limitation_rotation_offset;
    float limitation_angle = 1.5707964F; // a quarter turn

    friend bool operator==(const ChainIKJoint&, const ChainIKJoint&) = default;
};
SLASH_REFLECT(ChainIKJoint, rotation_axis, rotation_axis_vector, limitation, limitation_angle,
              limitation_right_axis, limitation_right_axis_vector, limitation_rotation_offset)

// One chain an iterating IK solver turns: every bone from root_bone down to end_bone, the end
// reaching for the target entity. joints limits bones, by name.
struct ChainIKSetting {
    std::string root_bone;
    std::string end_bone;
    std::string end_bone_direction = "from_parent";
    std::map<std::string, ChainIKJoint> joints;
    float end_bone_length = 0.0F;
    entt::entity target{entt::null};
    bool extend_end_bone = false;

    friend bool operator==(const ChainIKSetting&, const ChainIKSetting&) = default;
};
SLASH_REFLECT(ChainIKSetting, root_bone, end_bone, extend_end_bone, end_bone_direction,
              end_bone_length, target, joints)

// The iterating IK solvers, FabrikIK3D, CcdIK3D and JacobianIK3D: each tick takes up to
// max_iterations steps, each turning a bone at most angular_delta_limit radians, until the end is
// within min_distance of the target. Unless deterministic, a chain carries on from where the last
// tick left it, so it eases toward a target that jumps.
struct FabrikIK3D {
    std::vector<ChainIKSetting> settings;
    double min_distance = 0.001;
    double angular_delta_limit = 0.03490658503988659; // 2 degrees
    int max_iterations = 4;
    float influence = 1.0F;
    bool active = true;
    bool mutable_bone_axes = true;
    bool deterministic = false;

    friend bool operator==(const FabrikIK3D&, const FabrikIK3D&) = default;
};
SLASH_COMPONENT(FabrikIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

struct CcdIK3D {
    std::vector<ChainIKSetting> settings;
    double min_distance = 0.001;
    double angular_delta_limit = 0.03490658503988659;
    int max_iterations = 4;
    float influence = 1.0F;
    bool active = true;
    bool mutable_bone_axes = true;
    bool deterministic = false;

    friend bool operator==(const CcdIK3D&, const CcdIK3D&) = default;
};
SLASH_COMPONENT(CcdIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

struct JacobianIK3D {
    std::vector<ChainIKSetting> settings;
    double min_distance = 0.001;
    double angular_delta_limit = 0.03490658503988659;
    int max_iterations = 4;
    float influence = 1.0F;
    bool active = true;
    bool mutable_bone_axes = true;
    bool deterministic = false;

    friend bool operator==(const JacobianIK3D&, const JacobianIK3D&) = default;
};
SLASH_COMPONENT(JacobianIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

// Turns one bone so an axis of it points at a target: about its primary_rotation_axis first, then
// (use_secondary_rotation) the axis across, each within its limit angles when use_angle_limitation
// is on, eased toward the limits past their damp thresholds. A target that jumps across an axis
// turns the bone over duration seconds by transition_type and ease_type.
struct BoneLookAt3D {
    std::string bone;
    entt::entity target{entt::null};
    std::string forward_axis = "plus_z";     // "plus_x", "minus_x", ... "minus_z"
    std::string primary_rotation_axis = "y"; // "x", "y" or "z"
    bool use_secondary_rotation = true;
    bool relative = true;             // from the bone's pose rather than its rest
    std::string origin_from = "self"; // "self", "specific_bone" or "external_node"
    std::string origin_bone;
    entt::entity origin_entity{entt::null};
    Vec3 origin_offset;
    float origin_safe_margin = 0.1F;
    float duration = 0.0F;
    std::string transition_type = "linear"; // an easing transition, by name
    std::string ease_type = "in";           // "in", "out", "in_out" or "out_in"
    bool use_angle_limitation = false;
    bool symmetry_limitation = true;
    float primary_limit_angle = 6.2831855F;
    float primary_damp_threshold = 1.0F;
    float primary_positive_limit_angle = std::numbers::pi_v<float>;
    float primary_positive_damp_threshold = 1.0F;
    float primary_negative_limit_angle = std::numbers::pi_v<float>;
    float primary_negative_damp_threshold = 1.0F;
    float secondary_limit_angle = 6.2831855F;
    float secondary_damp_threshold = 1.0F;
    float secondary_positive_limit_angle = std::numbers::pi_v<float>;
    float secondary_positive_damp_threshold = 1.0F;
    float secondary_negative_limit_angle = std::numbers::pi_v<float>;
    float secondary_negative_damp_threshold = 1.0F;
    float influence = 1.0F;
    bool active = true;

    friend bool operator==(const BoneLookAt3D&, const BoneLookAt3D&) = default;
};
SLASH_COMPONENT(BoneLookAt3D, bone, target, forward_axis, primary_rotation_axis,
                use_secondary_rotation, relative, origin_from, origin_bone, origin_entity,
                origin_offset, origin_safe_margin, duration, transition_type, ease_type,
                use_angle_limitation, symmetry_limitation, primary_limit_angle,
                primary_damp_threshold, primary_positive_limit_angle,
                primary_positive_damp_threshold, primary_negative_limit_angle,
                primary_negative_damp_threshold, secondary_limit_angle, secondary_damp_threshold,
                secondary_positive_limit_angle, secondary_positive_damp_threshold,
                secondary_negative_limit_angle, secondary_negative_damp_threshold, influence,
                active)

// One bone a BoneCopy3D moves: apply_bone takes amount of the reference's transform (reference_type
// "bone": reference_bone's pose; "node": the reference_node entity's place in the bone's parent's
// space), masked to the axes enabled.
struct CopyTransformSetting {
    float amount = 1.0F;
    std::string apply_bone;
    std::string reference_type = "bone"; // "bone" or "node"
    std::string reference_bone;
    entt::entity reference_node{entt::null};
    bool copy_position = true;
    bool copy_rotation = true;
    bool copy_scale = true;
    bool axis_x_enabled = true;
    bool axis_y_enabled = true;
    bool axis_z_enabled = true;
    bool axis_x_inverted = false;
    bool axis_y_inverted = false;
    bool axis_z_inverted = false;
    bool relative = true; // from rest to pose, onto apply_bone's rest
    bool additive = false;

    friend bool operator==(const CopyTransformSetting&, const CopyTransformSetting&) = default;
};
SLASH_REFLECT(CopyTransformSetting, amount, apply_bone, reference_type, reference_bone,
              reference_node, copy_position, copy_rotation, copy_scale, axis_x_enabled,
              axis_y_enabled, axis_z_enabled, axis_x_inverted, axis_y_inverted, axis_z_inverted,
              relative, additive)

// Copies bones' transforms onto others: a twist bone takes a share of its hand's roll, an eyelid
// follows its eye.
struct BoneCopy3D {
    std::vector<CopyTransformSetting> settings;
    float influence = 1.0F;
    bool active = true;

    friend bool operator==(const BoneCopy3D&, const BoneCopy3D&) = default;
};
SLASH_COMPONENT(BoneCopy3D, settings, influence, active)

// Follows a bone of a model: each tick, after the model's animations and skeleton modifiers, the
// entity goes where the bone is posed, so what hangs under it in its Transform3D children (a sword
// in a hand, a hit box on a head) moves with the bone. The model is the one its Transform3D parent
// draws, or external_skeleton's.
struct BoneSocket3D {
    std::string bone_name;
    entt::entity skeleton_entity{entt::null};

    friend bool operator==(const BoneSocket3D&, const BoneSocket3D&) = default;
};
SLASH_COMPONENT(BoneSocket3D, bone_name, skeleton_entity)

// A box of size centered on the entity, each face cut into subdivisions + 1 strips along each axis.
struct BoxGeometry {
    Vec3 size{1.0F, 1.0F, 1.0F};
    int subdivide_width = 0;
    int subdivide_height = 0;
    int subdivide_depth = 0;
    bool flip_faces = false; // its inside shows

    friend bool operator==(const BoxGeometry&, const BoxGeometry&) = default;
};
SLASH_COMPONENT(BoxGeometry, size, subdivide_width, subdivide_height, subdivide_depth, flip_faces)

// An ellipsoid of radius around y and height along it, or its top half.
struct SphereGeometry {
    float radius = 0.5F;
    float height = 1.0F;
    int radial_segments = 64;
    int rings = 32;
    bool is_hemisphere = false;
    bool flip_faces = false;

    friend bool operator==(const SphereGeometry&, const SphereGeometry&) = default;
};
SLASH_COMPONENT(SphereGeometry, radius, height, radial_segments, rings, is_hemisphere, flip_faces)

// A cylinder or cone along y, with caps.
struct CylinderGeometry {
    float top_radius = 0.5F;
    float bottom_radius = 0.5F;
    float height = 2.0F;
    int radial_segments = 64;
    int rings = 4;
    bool cap_top = true;
    bool cap_bottom = true;
    bool flip_faces = false;

    friend bool operator==(const CylinderGeometry&, const CylinderGeometry&) = default;
};
SLASH_COMPONENT(CylinderGeometry, top_radius, bottom_radius, height, radial_segments, rings,
                cap_top, cap_bottom, flip_faces)

// A cylinder along y with half spheres on its ends, height end to end.
struct CapsuleGeometry {
    float radius = 0.5F;
    float height = 2.0F;
    int radial_segments = 64;
    int rings = 8;
    bool flip_faces = false;

    friend bool operator==(const CapsuleGeometry&, const CapsuleGeometry&) = default;
};
SLASH_COMPONENT(CapsuleGeometry, radius, height, radial_segments, rings, flip_faces)

// A flat rectangle facing up y (or x or z, by orientation).
struct PlaneGeometry {
    Vec2 size{2.0F, 2.0F};
    int subdivide_width = 0;
    int subdivide_depth = 0;
    Vec3 center_offset;
    std::string orientation = "y"; // the axis it faces: "x", "y" or "z"
    bool flip_faces = false;

    friend bool operator==(const PlaneGeometry&, const PlaneGeometry&) = default;
};
SLASH_COMPONENT(PlaneGeometry, size, subdivide_width, subdivide_depth, center_offset, orientation,
                flip_faces)

// A PlaneGeometry that faces z and is 1 by 1.
struct QuadGeometry {
    Vec2 size{1.0F, 1.0F};
    int subdivide_width = 0;
    int subdivide_depth = 0;
    Vec3 center_offset;
    std::string orientation = "z";
    bool flip_faces = false;

    friend bool operator==(const QuadGeometry&, const QuadGeometry&) = default;
};
SLASH_COMPONENT(QuadGeometry, size, subdivide_width, subdivide_depth, center_offset, orientation,
                flip_faces)

// A wedge of size whose top edge sits left_to_right of the way across.
struct PrismGeometry {
    float left_to_right = 0.5F;
    Vec3 size{1.0F, 1.0F, 1.0F};
    int subdivide_width = 0;
    int subdivide_height = 0;
    int subdivide_depth = 0;
    bool flip_faces = false;

    friend bool operator==(const PrismGeometry&, const PrismGeometry&) = default;
};
SLASH_COMPONENT(PrismGeometry, left_to_right, size, subdivide_width, subdivide_height,
                subdivide_depth, flip_faces)

// A ring around y between inner_radius and outer_radius.
struct TorusGeometry {
    float inner_radius = 0.5F;
    float outer_radius = 1.0F;
    int rings = 64;
    int ring_segments = 32;
    bool flip_faces = false;

    friend bool operator==(const TorusGeometry&, const TorusGeometry&) = default;
};
SLASH_COMPONENT(TorusGeometry, inner_radius, outer_radius, rings, ring_segments, flip_faces)

// What the entity's mesh is made of. Colors are sRGB. Textures are project paths of PNG, BMP or
// KTX2 files; "" leaves one out.
struct Surface3D {
    // "disabled", "alpha", "alpha_scissor" or "alpha_hash"
    std::string transparency = "disabled";
    float alpha_scissor_threshold = 0.5F;
    float alpha_hash_scale = 1.0F;
    std::string blend_mode = "mix";    // how an alpha mesh blends: "mix", "add", "sub" or "mul"
    std::string cull_mode = "back";    // "back", "front" or "disabled"
    std::string shading = "per_pixel"; // "per_pixel" or "unshaded"
    bool vertex_color_use_as_albedo = false;
    Vec4 albedo_color{1.0F, 1.0F, 1.0F, 1.0F};
    std::string albedo_texture;
    float metallic = 0.0F;
    float metallic_specular = 0.5F;
    std::string metallic_texture;
    std::string metallic_texture_channel = "red"; // "red", "green", "blue", "alpha" or "gray"
    float roughness = 1.0F;
    std::string roughness_texture;
    std::string roughness_texture_channel = "red";
    bool emission_enabled = false;
    Vec4 emission{0.0F, 0.0F, 0.0F, 1.0F};
    float emission_energy_multiplier = 1.0F;
    // Nits, which emission_energy_multiplier multiplies with physical light units.
    float emission_intensity = 1000.0F;
    std::string emission_texture;
    bool normal_enabled = false;
    float normal_scale = 1.0F;
    float rim = 1.0F;
    float rim_tint = 0.5F;
    float clearcoat = 1.0F;
    float clearcoat_roughness = 0.5F;
    float anisotropy = 0.0F;
    // Subsurface scattering (subsurface_*), in the clustered renderer: how far the light it takes
    // spreads under the surface, and with transmittance the color, depth and boost of the light
    // that shines through it from behind.
    float subsurface_strength = 0.0F;
    Vec4 subsurface_transmittance_color{1.0F, 1.0F, 1.0F, 1.0F};
    float subsurface_transmittance_depth = 0.1F;
    float subsurface_transmittance_boost = 0.0F;
    // With billboard_mode "particles", the albedo texture's frames, which each particle steps
    // through as its anim_speed and anim_offset say; with particles_anim_loop, frames past the last
    // start again from the first.
    int particles_anim_h_frames = 1;
    int particles_anim_v_frames = 1;
    std::string normal_texture;
    Vec3 uv_scale{1.0F, 1.0F, 1.0F};
    Vec3 uv_offset;
    // "nearest", "linear", "nearest_with_mipmaps" or "linear_with_mipmaps"
    std::string filter = "linear_with_mipmaps";
    // Turns the mesh to face the camera: "disabled", "enabled", "fixed_y" (turning about y only) or
    // "particles" (each particle faces it, rotated by its angle). billboard_keep_scale keeps the
    // mesh's scale, which billboards otherwise drop.
    std::string billboard = "disabled";
    bool repeat = true;       // textures tile past 0..1; false stretches their edges
    bool disable_fog = false; // the Environment3D's fog leaves it alone
    bool billboard_keep_scale = false;
    bool particles_anim_loop = false;
    // Rim (rim_enabled, rim, rim_tint): each light also lights the edges facing away from the
    // camera, rim_tint of the way from white to the albedo.
    bool rim_enabled = false;
    // Clearcoat (clearcoat_enabled, clearcoat, clearcoat_roughness): a glossy coat lit about the
    // mesh's own normal, not the normal map's.
    bool clearcoat_enabled = false;
    // Anisotropy (anisotropy_enabled, anisotropy): highlights stretched along the tangent (above 0)
    // or across it.
    bool anisotropy_enabled = false;
    // Whether light scatters under its surface, by skin's own profile when skin_mode is set, and
    // whether it shines through from behind.
    bool subsurface_enabled = false;
    bool subsurface_skin_mode = false;
    bool subsurface_transmittance_enabled = false;

    friend bool operator==(const Surface3D&, const Surface3D&) = default;
};
SLASH_COMPONENT(Surface3D, transparency, alpha_scissor_threshold, alpha_hash_scale, blend_mode,
                cull_mode, shading, vertex_color_use_as_albedo, albedo_color, albedo_texture,
                metallic, metallic_specular, metallic_texture, metallic_texture_channel, roughness,
                roughness_texture, roughness_texture_channel, emission_enabled, emission,
                emission_energy_multiplier, emission_intensity, emission_texture, normal_enabled,
                normal_scale, normal_texture, uv_scale, uv_offset, filter, repeat, disable_fog,
                billboard, billboard_keep_scale, particles_anim_h_frames, particles_anim_v_frames,
                particles_anim_loop, rim_enabled, rim, rim_tint, clearcoat_enabled, clearcoat,
                clearcoat_roughness, anisotropy_enabled, anisotropy, subsurface_enabled,
                subsurface_strength, subsurface_skin_mode, subsurface_transmittance_enabled,
                subsurface_transmittance_color, subsurface_transmittance_depth,
                subsurface_transmittance_boost)

// What the 3D world is seen through: it looks down its entity's -z. The world is seen through the
// current camera: the first with current set, else the first one, in tree order (tree3d.hpp).
struct Camera3D {
    std::string projection = "perspective"; // "perspective" or "orthogonal"
    std::string keep_aspect = "height";     // the axis fov or size spans: "height" or "width"
    float fov = 75.0F;                      // degrees, perspective
    float size = 1.0F;                      // meters, orthogonal
    float near = 0.05F;
    float far = 4000.0F;
    float h_offset = 0.0F; // moves the view along its x, in meters
    float v_offset = 0.0F; // and its y
    bool current = false;
    std::uint32_t layer_filter = 0xFFFFFU; // the render layers it sees
    // Whether 3D sounds' doppler follows its speed while it is the listener: "disabled",
    // "idle_step" or "physics_step".
    std::string doppler_tracking = "disabled";
    // A .pipeline.json file's project path: its passes and effects in place of the Environment3D's
    // while it is current. "" for the environment's.
    std::string compositor{}; // NOLINT(readability-redundant-member-init)

    friend bool operator==(const Camera3D&, const Camera3D&) = default;
};
SLASH_COMPONENT(Camera3D, projection, keep_aspect, fov, size, near, far, h_offset, v_offset,
                current, layer_filter, doppler_tracking, compositor)

// Where the player's play space is in the world: XR nodes under it are placed by their trackers'
// poses in its space. The current one is the first with current set, else the first.
struct XROrigin3D {
    float world_scale = 1.0F; // the play space's meters per world unit, as XRServer's world_scale
    bool current = false;

    friend bool operator==(const XROrigin3D&, const XROrigin3D&) = default;
};
SLASH_COMPONENT(XROrigin3D, world_scale, current)

// Placed by a tracker's pose under its XROrigin3D: tracker names the tracker ("head", "left_hand",
// "right_hand" or an anchor's), pose which of its poses.
struct XRNode3D {
    std::string tracker;
    std::string pose = "default";
    bool show_when_tracked = false; // hidden while the pose isn't tracked

    friend bool operator==(const XRNode3D&, const XRNode3D&) = default;
};

// A hand controller: an XR node that sends its tracker's buttons, triggers and thumbsticks as
// events.
struct XRController3D : XRNode3D {
    friend bool operator==(const XRController3D&, const XRController3D&) = default;
};
SLASH_COMPONENT(XRController3D, tracker, pose, show_when_tracked)

// Something the headset found in the room, such as a wall or a table.
struct XRAnchor3D : XRNode3D {
    friend bool operator==(const XRAnchor3D&, const XRAnchor3D&) = default;
};
SLASH_COMPONENT(XRAnchor3D, tracker, pose, show_when_tracked)

// The headset: the entity's Camera3D follows the "head" tracker's "default" pose.
struct XRCamera3D {
    friend bool operator==(const XRCamera3D&, const XRCamera3D&) = default;
};
SLASH_COMPONENT(XRCamera3D)

// Moves a face's blend shapes by a face tracker: each blend shape of the target's model named in
// Unified Expressions, ARKit, SRanipal or Meta's standard (slash/xr/face.hpp) takes its face
// shape's weight into the target's Model3D.
struct XRFace3D {
    std::string face_tracker = "/user/face_tracker";
    std::string target; // the entity drawing the face; "" for this one

    friend bool operator==(const XRFace3D&, const XRFace3D&) = default;
};
SLASH_COMPONENT(XRFace3D, face_tracker, target)

// Light from one direction over the whole world, such as the sun: it shines down its entity's -z.
struct SunLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;            // takes light away instead
    std::uint32_t lit_layers = 0xFFFFFFFFU; // the render layers it lights
    // Shadows: what pushes depths away from the light and moves pixels along their normals against
    // acne, whether shadow maps draw the faces meshes cull instead, how dark the shadow is, and the
    // render layers that cast it.
    bool shadow_enabled = false;
    float shadow_bias = 0.1F;
    float shadow_normal_bias = 2.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    // How its shadow map covers the view: "orthogonal" in one piece, or "parallel_2_splits" and
    // "parallel_4_splits" in cascades, which split where the splits say, as fractions of
    // max_distance (or the camera's far plane, if nearer). Shadows fade out from fade_start of
    // that distance, neighboring cascades blend when blend_splits is set, and casters up to
    // pancake_size behind the view still cast. "virtual", as Unreal's virtual shadow maps: four
    // squares round the camera, the last max_distance across each way and each before it half as
    // wide, cut into 16 by 16 pages, of which only those the view reaches are drawn (one light a
    // frame; others take four cascades).
    std::string directional_shadow_mode = "parallel_4_splits";
    float directional_shadow_split_1 = 0.1F;
    float directional_shadow_split_2 = 0.2F;
    float directional_shadow_split_3 = 0.5F;
    bool directional_shadow_blend_splits = false;
    float directional_shadow_fade_start = 0.8F;
    float directional_shadow_max_distance = 100.0F;
    float directional_shadow_pancake_size = 20.0F;
    // Its sun in a Environment3D's sky: degrees across its radius there, and whether it lights
    // meshes and shows in the sky ("light_and_sky"), only lights ("light_only") or only shows
    // ("sky_only").
    float light_angular_distance = 0.0F;
    std::string sky_mode = "light_and_sky";
    // Baking into a BakedLighting3D: how much it lights what bounces, whether it is left out
    // ("disabled"), baked for bounces only and lit live ("dynamic") or baked whole and not lit live
    // on lightmapped meshes ("static"), and how far its soft shadows blur.
    float light_indirect_energy = 1.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    // Clustered renderer: how much it lights volumetric fog
    float light_volumetric_fog_energy = 1.0F;
    // Clustered renderer: how far subsurface materials' transmittance moves points into its shadow
    // map.
    float shadow_transmittance_bias = 0.05F;
    // With project.json's rendering.physical_light_units: its color temperature in Kelvin, which
    // tints light_color, and its illuminance in lux, which light_energy multiplies.
    float light_temperature = 6500.0F;
    float light_intensity_lux = 100000.0F;

    friend bool operator==(const SunLight3D&, const SunLight3D&) = default;
};
SLASH_COMPONENT(SunLight3D, light_color, light_energy, light_specular, light_negative, lit_layers,
                shadow_enabled, shadow_bias, shadow_normal_bias, shadow_reverse_cull_face,
                shadow_opacity, shadow_caster_mask, directional_shadow_mode,
                directional_shadow_split_1, directional_shadow_split_2, directional_shadow_split_3,
                directional_shadow_blend_splits, directional_shadow_fade_start,
                directional_shadow_max_distance, directional_shadow_pancake_size,
                light_angular_distance, sky_mode, light_indirect_energy, light_bake_mode,
                shadow_blur, light_volumetric_fog_energy, shadow_transmittance_bias,
                light_temperature, light_intensity_lux)

// Light from a point in every direction, such as a lamp.
struct PointLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;
    std::uint32_t lit_layers = 0xFFFFFFFFU;
    float omni_range = 5.0F;       // meters
    float omni_attenuation = 1.0F; // how it falls off with distance
    // Shadows: what pushes depths away from the light and moves pixels along their normals against
    // acne, whether shadow maps draw the faces meshes cull instead, how dark the shadow is, and the
    // render layers that cast it.
    bool shadow_enabled = false;
    float shadow_bias = 0.1F;
    float shadow_normal_bias = 1.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    // Baking into a BakedLighting3D: how much it lights what bounces, its radius for soft shadows,
    // whether it is left out ("disabled"), baked for bounces only and lit live ("dynamic") or baked
    // whole and not lit live on lightmapped meshes ("static"), and how far its soft shadows blur.
    float light_indirect_energy = 1.0F;
    float light_size = 0.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    // Clustered renderer: how much it lights volumetric fog
    float light_volumetric_fog_energy = 1.0F;
    // Clustered renderer: how far subsurface materials' transmittance moves points into its shadow
    // map.
    float shadow_transmittance_bias = 0.05F;
    // With project.json's rendering.physical_light_units: its color temperature in Kelvin, which
    // tints light_color, and its luminous power in lumens, which light_energy multiplies.
    float light_temperature = 6500.0F;
    float light_intensity_lumens = 1000.0F;
    // Clustered renderer: the project path of a texture it casts, scrolled by
    // light_projector_scroll texture widths and heights a second (SlashEngine's light functions),
    // and of an IES profile whose pattern it shines in, baked into the projector.
    std::string light_projector;
    Vec2 light_projector_scroll;
    std::string light_ies;

    friend bool operator==(const PointLight3D&, const PointLight3D&) = default;
};
SLASH_COMPONENT(PointLight3D, light_color, light_energy, light_specular, light_negative, lit_layers,
                omni_range, omni_attenuation, shadow_enabled, shadow_bias, shadow_normal_bias,
                shadow_reverse_cull_face, shadow_opacity, shadow_caster_mask, light_indirect_energy,
                light_size, light_bake_mode, shadow_blur, light_volumetric_fog_energy,
                shadow_transmittance_bias, light_temperature, light_intensity_lumens,
                light_projector, light_projector_scroll, light_ies)

// Light from a point in a cone down its entity's -z, such as a torch.
struct SpotLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;
    std::uint32_t lit_layers = 0xFFFFFFFFU;
    float spot_range = 5.0F;
    float spot_attenuation = 1.0F;
    float spot_angle = 45.0F; // degrees from its axis to the cone's edge
    float spot_angle_attenuation = 1.0F;
    // Shadows: what pushes depths away from the light and moves pixels along their normals against
    // acne, whether shadow maps draw the faces meshes cull instead, how dark the shadow is, and the
    // render layers that cast it.
    bool shadow_enabled = false;
    float shadow_bias = 0.03F;
    float shadow_normal_bias = 1.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    // Baking into a BakedLighting3D: how much it lights what bounces, its radius for soft shadows,
    // whether it is left out ("disabled"), baked for bounces only and lit live ("dynamic") or baked
    // whole and not lit live on lightmapped meshes ("static"), and how far its soft shadows blur.
    float light_indirect_energy = 1.0F;
    float light_size = 0.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    // Clustered renderer: how much it lights volumetric fog
    float light_volumetric_fog_energy = 1.0F;
    // Clustered renderer: how far subsurface materials' transmittance moves points into its shadow
    // map.
    float shadow_transmittance_bias = 0.05F;
    // With project.json's rendering.physical_light_units: its color temperature in Kelvin, which
    // tints light_color, and its luminous power in lumens, which light_energy multiplies.
    float light_temperature = 6500.0F;
    float light_intensity_lumens = 1000.0F;
    // Clustered renderer: the project path of a texture it casts, scrolled by
    // light_projector_scroll texture widths and heights a second (SlashEngine's light functions),
    // and of an IES profile whose pattern it shines in, baked into the projector.
    std::string light_projector;
    Vec2 light_projector_scroll;
    std::string light_ies;

    friend bool operator==(const SpotLight3D&, const SpotLight3D&) = default;
};
SLASH_COMPONENT(SpotLight3D, light_color, light_energy, light_specular, light_negative, lit_layers,
                spot_range, spot_attenuation, spot_angle, spot_angle_attenuation, shadow_enabled,
                shadow_bias, shadow_normal_bias, shadow_reverse_cull_face, shadow_opacity,
                shadow_caster_mask, light_indirect_energy, light_size, light_bake_mode, shadow_blur,
                light_volumetric_fog_energy, shadow_transmittance_bias, light_temperature,
                light_intensity_lumens, light_projector, light_projector_scroll, light_ies)

// On an Environment3D's entity: a sky from its top through the horizon to the ground's bottom, with
// each SunLight3D's sun on it. Colors are sRGB; sky_cover is the project path of a panorama over
// the sky, or "".
struct SkyGradient {
    Vec4 sky_top_color{0.385F, 0.454F, 0.55F, 1.0F};
    Vec4 sky_horizon_color{0.6463F, 0.6558F, 0.6708F, 1.0F};
    float sky_curve = 0.15F;
    float sky_energy_multiplier = 1.0F;
    std::string sky_cover;
    Vec4 sky_cover_tint{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 ground_bottom_color{0.2F, 0.169F, 0.133F, 1.0F};
    Vec4 ground_horizon_color{0.6463F, 0.6558F, 0.6708F, 1.0F};
    float ground_curve = 0.02F;
    float ground_energy_multiplier = 1.0F;
    float sun_angle_max = 30.0F; // degrees
    float sun_curve = 0.15F;
    bool use_debanding = true;
    float energy_multiplier = 1.0F;

    friend bool operator==(const SkyGradient&, const SkyGradient&) = default;
};
SLASH_COMPONENT(SkyGradient, sky_top_color, sky_horizon_color, sky_curve, sky_energy_multiplier,
                sky_cover, sky_cover_tint, ground_bottom_color, ground_horizon_color, ground_curve,
                ground_energy_multiplier, sun_angle_max, sun_curve, use_debanding,
                energy_multiplier)

// On an Environment3D's entity: the first SunLight3D's light scattered through the air. Colors are
// sRGB; night_sky is the project path of a panorama behind it, or "".
struct SkyScattering {
    float rayleigh_coefficient = 2.0F;
    Vec4 rayleigh_color{0.3F, 0.405F, 0.6F, 1.0F};
    float mie_coefficient = 0.005F;
    float mie_eccentricity = 0.8F;
    Vec4 mie_color{0.69F, 0.729F, 0.812F, 1.0F};
    float turbidity = 10.0F;
    float sun_disk_scale = 1.0F;
    Vec4 ground_color{0.1F, 0.07F, 0.034F, 1.0F};
    float energy_multiplier = 1.0F;
    bool use_debanding = true;
    std::string night_sky;

    friend bool operator==(const SkyScattering&, const SkyScattering&) = default;
};
SLASH_COMPONENT(SkyScattering, rayleigh_coefficient, rayleigh_color, mie_coefficient,
                mie_eccentricity, mie_color, turbidity, sun_disk_scale, ground_color,
                energy_multiplier, use_debanding, night_sky)

// On an Environment3D's entity: an equirectangular texture all round, by its project path.
struct SkyPanorama {
    std::string panorama;
    bool filter = true; // samples it smoothly rather than by its nearest texel
    float energy_multiplier = 1.0F;

    friend bool operator==(const SkyPanorama&, const SkyPanorama&) = default;
};
SLASH_COMPONENT(SkyPanorama, panorama, filter, energy_multiplier)

// On an Environment3D's entity: a planet's air marched for each pixel, scattering each SunLight3D's
// light (Rayleigh and Mie scattering, ozone absorption), with sunsets, the ground below the
// horizon and the sky from high up. Lengths are kilometers and coefficients per kilometer; colors
// are linear ratios. The defaults are Earth's.
struct SkyAtmosphere {
    float planet_radius = 6360.0F;
    float atmosphere_height = 100.0F;
    float altitude = 0.0F; // kilometers the ground is below the world's y = 0
    Vec4 rayleigh_scattering{0.175287F, 0.409607F, 1.0F, 1.0F};
    float rayleigh_scale = 0.0331F;
    float rayleigh_height = 8.0F;
    float mie_scattering = 0.003996F;
    float mie_absorption = 0.000444F;
    float mie_anisotropy = 0.8F;
    float mie_height = 1.2F;
    Vec4 ozone_absorption{0.345561F, 1.0F, 0.045189F, 1.0F};
    float ozone_scale = 0.001881F;
    Vec4 ground_albedo{0.4F, 0.4F, 0.4F, 1.0F};
    float multi_scattering = 1.0F;
    float sun_disk_scale = 1.0F;
    float energy_multiplier = 1.0F;

    friend bool operator==(const SkyAtmosphere&, const SkyAtmosphere&) = default;
};
SLASH_COMPONENT(SkyAtmosphere, planet_radius, atmosphere_height, altitude, rayleigh_scattering,
                rayleigh_scale, rayleigh_height, mie_scattering, mie_absorption, mie_anisotropy,
                mie_height, ozone_absorption, ozone_scale, ground_albedo, multi_scattering,
                sun_disk_scale, energy_multiplier)

// On an Environment3D's entity: a layer of clouds over its sky, marched for each pixel through
// noise the wind carries, lit by the first SunLight3D. Heights and lengths are meters.
struct VolumetricClouds {
    float bottom = 1500.0F;
    float thickness = 2500.0F;
    float coverage = 0.5F;
    float density = 0.02F;
    Vec4 albedo{1.0F, 1.0F, 1.0F, 1.0F};
    float ambient = 1.0F;
    float anisotropy = 0.6F;
    float scale = 4000.0F;
    float detail = 0.5F;
    Vec2 wind{10.0F, 0.0F};
    float distance = 30000.0F;
    int steps = 24;
    int shadow_steps = 4;

    friend bool operator==(const VolumetricClouds&, const VolumetricClouds&) = default;
};
SLASH_COMPONENT(VolumetricClouds, bottom, thickness, coverage, density, albedo, ambient, anisotropy,
                scale, detail, wind, distance, steps, shadow_steps)

// A box that reflects its surroundings: in the clustered renderer, meshes inside it reflect a cube
// drawn from origin_offset in place of the sky's, by roughness, and may take their ambient light
// from it, fading out over blend_distance toward its sides. Where probes overlap, the smallest is
// taken first. Its scale is ignored.
struct ReflectionProbe {
    std::string update_mode = "once"; // "once" (when it or its settings change) or "always"
    float intensity = 1.0F;
    float blend_distance = 1.0F;
    float max_distance = 0.0F; // how far the cube sees, when further than the box's sides
    Vec3 size{20.0F, 20.0F, 20.0F};
    Vec3 origin_offset;          // where the cube is drawn from, inside the box
    bool box_projection = false; // aim reflections at the box's walls, as for a room
    bool interior = false;       // draw the cube without the sky, fog or ambient light
    bool enable_shadows = false;
    std::uint32_t layer_filter = 0xFFFFF;    // the layers the cube shows
    std::uint32_t reflection_mask = 0xFFFFF; // the layers whose meshes reflect it
    float mesh_lod_threshold = 1.0F;
    std::string ambient_mode = "environment"; // "disabled", "environment" or "color"
    Vec4 ambient_color{0.0F, 0.0F, 0.0F, 1.0F};
    float ambient_color_energy = 1.0F;
};
SLASH_COMPONENT(ReflectionProbe, update_mode, intensity, blend_distance, max_distance, size,
                origin_offset, box_projection, interior, enable_shadows, layer_filter,
                reflection_mask, mesh_lod_threshold, ambient_mode, ambient_color,
                ambient_color_energy)

// Light baked into lightmaps: lightmap.bake traces the light of the static MeshInstance3Ds and the
// lights that bake (light_bake_mode) under its entity's parent (the whole world for a root) into
// light_data, and lightmapped meshes then take their ambient light from it, in place of the
// environment's and reflection probes'. Its own place doesn't matter.
struct BakedLighting3D {
    std::string quality = "medium"; // "low", "medium", "high" or "ultra": rays traced a texel
    bool supersampling = false;     // bake at supersampling_factor times the texels, then shrink
    float supersampling_factor = 2.0F;
    int bounces = 3;
    float bounce_indirect_energy = 1.0F;
    bool use_texture_for_bounces = true; // bounces take direct light from the lightmap
    // Moving meshes inside its light probes take only interior lightmaps' light.
    bool interior = false;
    bool use_denoiser = true;
    float denoiser_strength = 0.1F;
    int denoiser_range = 10;
    float bias = 0.0005F;
    float texel_scale = 1.0F;
    int max_texture_size = 16384;
    // The light rays that leave the world bring: "disabled" (none), "scene" (the
    // Environment3D's, as meshes would take ambient light from it) or "custom_color".
    std::string environment_mode = "scene";
    Vec4 environment_custom_color{1.0F, 1.0F, 1.0F, 1.0F};
    float environment_custom_energy = 1.0F;
    // The entity whose CameraLens's exposure_multiplier the light is baked with,
    // or "" for 1.
    std::string camera_attributes;
    // Light probes for moving meshes: "disabled" for 8 at the bounds' corners, or "4", "8", "16" or
    // "32" cells along the longest side of an octree over the static meshes.
    std::string generate_probes_subdiv = "8";
    // The .lightmap.json file lightmap.bake writes, project path; "" before a bake.
    std::string light_data;

    friend bool operator==(const BakedLighting3D&, const BakedLighting3D&) = default;
};
SLASH_COMPONENT(BakedLighting3D, quality, supersampling, supersampling_factor, bounces,
                bounce_indirect_energy, use_texture_for_bounces, interior, use_denoiser,
                denoiser_strength, denoiser_range, bias, texel_scale, max_texture_size,
                environment_mode, environment_custom_color, environment_custom_energy,
                camera_attributes, generate_probes_subdiv, light_data)

// A place a BakedLighting3D bakes a light probe, besides those it places itself: where moving
// meshes' light changes quickly, as in a doorway. It counts under the BakedLighting3D's parent, as
// meshes do.
struct LightProbe3D {
    friend bool operator==(const LightProbe3D&, const LightProbe3D&) = default;
};
SLASH_COMPONENT(LightProbe3D)

// Light bounced around a box of the world in real time: voxel_lighting.bake voxelizes the static
// MeshInstance3Ds under its entity's parent (the whole world for a root) that touch the box of size
// centered on it into data, and the lights are then injected into those cells whenever they change,
// so lights may move while the meshes stay put. Meshes in the box take their ambient light and
// reflections from the cells, in place of the environment's, unless they are lightmapped.
struct VoxelLighting3D {
    std::string subdiv = "128"; // cells along the box's longest side: "64", "128", "256" or "512"
    Vec3 size{20.0F, 20.0F, 20.0F};
    // The entity whose CameraLens's exposure_multiplier emission is baked with,
    // or "" for 1.
    std::string camera_attributes;
    // The .voxellight.json file voxel_lighting.bake writes, project path; "" before a bake.
    std::string data;
    float dynamic_range = 2.0F; // the brightest light the cells hold
    float energy = 1.0F;
    float bias = 1.5F;        // cells a surface's cone starts out from, against self-lighting
    float normal_bias = 0.0F; // cells a surface's cones start out along its normal
    float propagation = 0.5F; // how much light spreads up into bigger cells
    bool use_two_bounces = true;
    bool interior = false; // the environment's light doesn't come in

    friend bool operator==(const VoxelLighting3D&, const VoxelLighting3D&) = default;
};
SLASH_COMPONENT(VoxelLighting3D, subdiv, size, camera_attributes, data, dynamic_range, energy, bias,
                normal_bias, propagation, use_two_bounces, interior)

// A shape that hides the meshes behind it from the camera: while project.json's
// rendering.occlusion_culling.enabled is on, a mesh whose bounds the occluders cover from the
// camera isn't drawn, though it still casts shadows. It draws nothing itself. shape is the
// occluder's: "quad" (QuadOccluder3D, size's x and y across, facing +Z), "box" (BoxOccluder3D,
// size), "sphere" (SphereOccluder3D, radius), "polygon" (PolygonOccluder3D, polygon's points in its
// XY plane) or "array" (ArrayOccluder3D, vertices and every three indices a triangle, as
// occluder.bake writes them). bake_mask and bake_simplification_distance are the bake's.
struct Occluder3D {
    std::string shape = "quad";
    Vec3 size{1.0F, 1.0F, 1.0F};
    float radius = 1.0F;
    std::vector<Vec2> polygon;
    std::vector<Vec3> vertices;
    std::vector<int> indices;
    std::uint32_t bake_mask = 0xFFFFFFFF;
    float bake_simplification_distance = 0.1F;

    friend bool operator==(const Occluder3D&, const Occluder3D&) = default;
};
SLASH_COMPONENT(Occluder3D, shape, size, radius, polygon, vertices, indices, bake_mask,
                bake_simplification_distance)

// A box that projects textures onto the meshes inside it, in the clustered renderer: down its
// -Y, its albedo texture's color mixed into theirs by albedo_mix where its alpha says, with its
// normal and ORM (ambient occlusion, roughness, metallic) textures there too, and its emission
// texture added. It fades toward its top and bottom (upper_fade, lower_fade), on surfaces that
// face away from its up (normal_fade) and, with distance_fade_enabled, away from the camera.
// Nearer decals draw over further ones, less their sorting_offset. Compatibility draws none.
struct Decal {
    Vec3 size{2.0F, 2.0F, 2.0F}; // the box, centered on the entity, in its space
    std::string texture_albedo;
    std::string texture_normal;
    std::string texture_orm;
    std::string texture_emission;
    float emission_energy = 1.0F;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F}; // sRGB, times the albedo and emission
    float albedo_mix = 1.0F;
    float normal_fade = 0.0F;
    float upper_fade = 0.3F;
    float lower_fade = 0.3F;
    bool distance_fade_enabled = false;
    float distance_fade_begin = 40.0F;
    float distance_fade_length = 10.0F;
    std::uint32_t layer_filter = 0xFFFFF; // the layers of the meshes it draws on
    std::uint32_t layers = 1;             // as Model3D's: the cameras that see it
    float sorting_offset = 0.0F;

    friend bool operator==(const Decal&, const Decal&) = default;
};
SLASH_COMPONENT(Decal, size, texture_albedo, texture_normal, texture_orm, texture_emission,
                emission_energy, tint, albedo_mix, normal_fade, upper_fade, lower_fade,
                distance_fade_enabled, distance_fade_begin, distance_fade_length, layer_filter,
                layers, sorting_offset)

// A cloud of 3D Gaussians captured from a real place or thing, from a 3D Gaussian Splatting .ply
// file, placed by the entity's Transform3D and blended over the opaque meshes in the clustered
// renderer (a research spike: the software device draws them).
struct Splat3D {
    std::string splats;         // project path of the .ply file
    std::int32_t sh_degree = 3; // the most spherical harmonics degree its colors use, 0 to 3
    float opacity = 1.0F;       // times each splat's
    std::uint32_t layers = 1;   // as Model3D's: the cameras that see it

    friend bool operator==(const Splat3D&, const Splat3D&) = default;
};
SLASH_COMPONENT(Splat3D, splats, sh_degree, opacity, layers)

// Clustered renderer: a place where the volumetric fog is thicker, thinner or glows: a shape of
// size centered on the entity, in its space, or the whole fog ("world"), filled as the
// FogVolumeLook on the same entity says (with none, a density of 1 and white light scattered). It
// shows only while the Environment3D has volumetric fog.
struct FogVolume {
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string shape = "box"; // "ellipsoid", "cone", "cylinder", "box" or "world"
    std::uint32_t layers = 1;  // as Model3D's: the cameras that see it

    friend bool operator==(const FogVolume&, const FogVolume&) = default;
};
SLASH_COMPONENT(FogVolume, size, shape, layers)

// How a FogVolume on the same entity fills its shape: its density, faded toward the shape's edges
// and with height, and the colors it scatters light with and glows.
struct FogVolumeLook {
    float density = 1.0F;                  // added to the fog's own; below 0 takes fog away
    Vec4 albedo{1.0F, 1.0F, 1.0F, 1.0F};   // sRGB
    Vec4 emission{0.0F, 0.0F, 0.0F, 1.0F}; // sRGB
    float height_falloff = 0.0F;           // how fast it thins above the entity
    float edge_fade = 0.1F; // how far in from the shape's edges it fades: the curve's power

    friend bool operator==(const FogVolumeLook&, const FogVolumeLook&) = default;
};
SLASH_COMPONENT(FogVolumeLook, density, albedo, emission, height_falloff, edge_fade)

// The 3D world's background, ambient light, tonemap, reflections, ambient occlusion, glow, fog,
// volumetric fog and adjustments. The first one made applies; without one the background is the
// project's clear color, there is no ambient light and colors are left as they are. A "sky"
// background is the sky material on the same entity: a SkyGradient, SkyScattering or SkyPanorama,
// or a default gradient sky with none. That sky also lights and is reflected in lit surfaces, by
// ambient_light_source and reflected_light_source, whatever the background.
struct Environment3D {
    std::string background_mode = "clear_color"; // "clear_color", "color" or "sky"
    Vec4 background_color{0.0F, 0.0F, 0.0F, 1.0F};
    float background_energy_multiplier = 1.0F;
    // Nits, which background_energy_multiplier multiplies with physical light units.
    float background_intensity = 30000.0F;
    float sky_custom_fov = 0.0F; // degrees the sky is seen across; 0 for the camera's
    Vec3 sky_rotation;           // radians about x, y and z, turned as Transform3D's rotation
    // Texels across each face of the cube the sky's light is drawn into, as Sky.radiance_size:
    // 32, 64, 128, 256, 512, 1024 or 2048.
    std::uint32_t sky_radiance_size = 256;
    // "background" (the background's color, or the sky's light), "disabled", "color"
    // (ambient_light_color) or "sky" (the sky's light, mixed with ambient_light_color)
    std::string ambient_light_source = "background";
    Vec4 ambient_light_color{0.0F, 0.0F, 0.0F, 1.0F};
    float ambient_light_sky_contribution = 1.0F; // how much of the sky's light, over the color
    float ambient_light_energy = 1.0F;
    // What lit surfaces reflect: "background" (the sky, if it is the background), "disabled" or
    // "sky"
    std::string reflected_light_source = "background";
    std::string tonemap_mode = "linear"; // "linear", "reinhard", "filmic", "aces" or "agx"
    float tonemap_exposure = 1.0F;
    float tonemap_white = 1.0F;
    float tonemap_agx_white = 16.29F;   // agx's white with the clustered renderer, as Blender's AgX
    float tonemap_agx_contrast = 1.25F; // how steep agx's curve is with the clustered renderer
    // Clustered renderer: screen-space reflections, which reflect what is on the screen in shiny
    // surfaces.
    bool ssr_enabled = false;
    std::uint32_t ssr_max_steps = 64;
    float ssr_fade_in = 0.15F;
    float ssr_fade_out = 2.0F;
    float ssr_depth_tolerance = 0.5F;
    // Clustered renderer: screen-space ambient occlusion, which darkens creases, corners and what
    // is close to a surface.
    bool ssao_enabled = false;
    float ssao_radius = 1.0F;
    float ssao_intensity = 2.0F;
    float ssao_power = 1.5F;
    float ssao_detail = 0.5F;
    float ssao_horizon = 0.06F;
    float ssao_sharpness = 0.98F;
    float ssao_light_affect = 0.0F;
    float ssao_ao_channel_affect = 0.0F;
    bool glow_enabled = false;
    // Clustered renderer: how much each of glow's seven levels adds, from the sharpest.
    std::vector<float> glow_levels{0.0F, 0.8F, 0.4F, 0.1F, 0.0F, 0.0F, 0.0F};
    bool glow_normalized = false; // Clustered renderer: the levels are divided by their sum
    float glow_intensity = 0.3F;
    float glow_strength = 1.0F; // Clustered renderer
    float glow_mix = 0.05F;     // Clustered renderer, with the "mix" blend mode
    // Clustered renderer: "additive", "screen", "softlight", "replace" or "mix"
    std::string glow_blend_mode = "screen";
    float glow_bloom = 0.0F;
    float glow_hdr_threshold = 1.0F;
    float glow_hdr_scale = 2.0F;
    float glow_hdr_luminance_cap = 12.0F;
    bool fog_enabled = false;
    // Clustered renderer: volumetric fog, which fills the view up to volumetric_fog_length meters
    // with fog the lights shine through and the shadows fall in (its fields are below).
    bool volumetric_fog_enabled = false;
    // Whether each frame keeps volumetric_fog_temporal_reprojection_amount of the frame before's
    // fog, to smooth it.
    bool volumetric_fog_temporal_reprojection_enabled = true;
    std::string fog_mode = "exponential"; // "exponential" or "depth"
    Vec4 fog_light_color{0.518F, 0.553F, 0.608F, 1.0F};
    float fog_light_energy = 1.0F;
    float fog_sun_scatter = 0.0F;
    float fog_density = 0.01F;
    float fog_aerial_perspective = 0.0F;
    float fog_sky_affect = 1.0F;
    float fog_height = 0.0F;
    float fog_height_density = 0.0F;
    float fog_depth_curve = 1.0F;
    float fog_depth_begin = 10.0F;
    float fog_depth_end = 100.0F;
    float volumetric_fog_density = 0.05F;
    Vec4 volumetric_fog_albedo{1.0F, 1.0F, 1.0F, 1.0F}; // the color it scatters light with
    Vec4 volumetric_fog_emission{0.0F, 0.0F, 0.0F, 1.0F};
    float volumetric_fog_emission_energy = 1.0F;
    // -1 scatters light back toward it, 0 every way and 1 on, as through a haze.
    float volumetric_fog_anisotropy = 0.2F;
    float volumetric_fog_length = 64.0F;
    float volumetric_fog_detail_spread = 2.0F;  // above 1, more detail near the camera
    float volumetric_fog_ambient_inject = 0.0F; // how much it is lit by the ambient light
    float volumetric_fog_gi_inject = 1.0F;      // how much it is lit by VoxelGIs' light
    float volumetric_fog_sky_affect = 1.0F;     // how much it covers the sky
    float volumetric_fog_temporal_reprojection_amount = 0.9F;
    // Clustered renderer: field lighting, fully dynamic global illumination (a research spike: only
    // the software device draws it). Cascades around the camera bounce the lights and the sky off
    // the meshes, which need no baking.
    std::string field_lighting_y_scale =
        "75_percent"; // "50_percent", "75_percent" or "100_percent"
    float field_lighting_bounce_feedback = 0.5F;
    std::uint32_t field_lighting_cascades = 4;
    float field_lighting_min_cell_size = 0.2F;
    float field_lighting_energy = 1.0F;
    float field_lighting_normal_bias = 1.1F;
    float field_lighting_probe_bias = 1.1F;
    bool field_lighting_enabled = false;
    bool field_lighting_use_occlusion = false;
    bool field_lighting_read_sky_light = true;
    bool adjustment_enabled = false;
    float adjustment_brightness = 1.0F;
    float adjustment_contrast = 1.0F;
    float adjustment_saturation = 1.0F;
    std::string adjustment_color_correction; // project path of a lookup texture; "" for none
    // A .pipeline.json file's project path: the passes it turns off and the effects it draws. ""
    // for none.
    std::string compositor{}; // NOLINT(readability-redundant-member-init)

    friend bool operator==(const Environment3D&, const Environment3D&) = default;
};
SLASH_COMPONENT(
    Environment3D, background_mode, background_color, background_energy_multiplier,
    background_intensity, sky_custom_fov, sky_rotation, sky_radiance_size, ambient_light_source,
    ambient_light_color, ambient_light_sky_contribution, ambient_light_energy,
    reflected_light_source, tonemap_mode, tonemap_exposure, tonemap_white, tonemap_agx_white,
    tonemap_agx_contrast, ssr_enabled, ssr_max_steps, ssr_fade_in, ssr_fade_out,
    ssr_depth_tolerance, ssao_enabled, ssao_radius, ssao_intensity, ssao_power, ssao_detail,
    ssao_horizon, ssao_sharpness, ssao_light_affect, ssao_ao_channel_affect, glow_enabled,
    glow_levels, glow_normalized, glow_intensity, glow_strength, glow_mix, glow_blend_mode,
    glow_bloom, glow_hdr_threshold, glow_hdr_scale, glow_hdr_luminance_cap, fog_enabled, fog_mode,
    fog_light_color, fog_light_energy, fog_sun_scatter, fog_density, fog_aerial_perspective,
    fog_sky_affect, fog_height, fog_height_density, fog_depth_curve, fog_depth_begin, fog_depth_end,
    volumetric_fog_enabled, volumetric_fog_density, volumetric_fog_albedo, volumetric_fog_emission,
    volumetric_fog_emission_energy, volumetric_fog_anisotropy, volumetric_fog_length,
    volumetric_fog_detail_spread, volumetric_fog_ambient_inject, volumetric_fog_gi_inject,
    volumetric_fog_sky_affect, volumetric_fog_temporal_reprojection_enabled,
    volumetric_fog_temporal_reprojection_amount, field_lighting_enabled,
    field_lighting_use_occlusion, field_lighting_read_sky_light, field_lighting_bounce_feedback,
    field_lighting_cascades, field_lighting_min_cell_size, field_lighting_y_scale,
    field_lighting_energy, field_lighting_normal_bias, field_lighting_probe_bias,
    adjustment_enabled, adjustment_brightness, adjustment_contrast, adjustment_saturation,
    adjustment_color_correction, compositor)

// How the 3D world is exposed and focused: on a Camera3D's entity for that camera, or on the
// Environment3D's entity for cameras without their own. exposure_multiplier brightens the lights,
// emission, background and the sky's light. With auto exposure, the clustered renderer measures
// each frame's brightness and exposes it so that brightness comes out at auto_exposure_scale,
// moving toward it as an eye adapts, at auto_exposure_speed. With far or near blur, the clustered
// renderer blurs what is past dof_blur_far_distance or nearer than dof_blur_near_distance, up to
// dof_blur_amount times 64 pixels. Its lens effects, in the clustered renderer: chromatic
// aberration splits red and blue toward the frame's edges, lens flares mirror the environment's
// glow through the frame's middle as ghosts and a halo, a vignette darkens the corners and film
// grain adds a new pattern of noise each frame. Motion blur smears what moved since the frame
// before along its move, the camera's own turns and moves included.
struct CameraLens {
    float exposure_sensitivity = 100.0F; // ISO; the auto exposure sensitivities are over it
    float exposure_multiplier = 1.0F;
    bool auto_exposure_enabled = false;
    float auto_exposure_scale = 0.4F;
    float auto_exposure_speed = 0.5F;
    // The darkest and brightest scenes it adapts to, in ISO: a brightness of
    // sensitivity * 0.125 / exposure_sensitivity.
    float auto_exposure_min_sensitivity = 0.0F;
    float auto_exposure_max_sensitivity = 800.0F;
    // How a frame's brightness is measured: "average" averages it; "log_average" (SlashEngine's
    // own) averages its logarithm, as Unreal's auto exposure does, so a few bright spots don't
    // darken the rest.
    std::string auto_exposure_metering = "average";
    // Blur grows over the transition (in meters; below 0, the physical way) from the distance on.
    bool dof_blur_far_enabled = false;
    float dof_blur_far_distance = 10.0F;
    float dof_blur_far_transition = 5.0F;
    bool dof_blur_near_enabled = false;
    float dof_blur_near_distance = 2.0F;
    float dof_blur_near_transition = 1.0F;
    float dof_blur_amount = 0.1F;
    float chromatic_aberration = 0.0F; // of the frame's size, at the corners; 0 for none
    float lens_flare = 0.0F;           // how strong; 0 for none; needs the environment's glow
    int lens_flare_ghosts = 4;
    float lens_flare_dispersal = 0.3F; // how far apart the ghosts are, toward the middle
    float lens_flare_halo = 0.45F;     // the halo's distance from the middle, of the frame
    float vignette = 0.0F;             // how dark the corners get, 0 to 1
    float film_grain = 0.0F;           // how much noise; 0 for none
    float motion_blur = 0.0F;          // how much of a frame's move is blurred; 0 for none
    float motion_blur_max = 0.05F;     // the longest blur, as a share of the frame's width

    friend bool operator==(const CameraLens&, const CameraLens&) = default;
};
SLASH_COMPONENT(CameraLens, exposure_sensitivity, exposure_multiplier, auto_exposure_enabled,
                auto_exposure_scale, auto_exposure_speed, auto_exposure_min_sensitivity,
                auto_exposure_max_sensitivity, auto_exposure_metering, dof_blur_far_enabled,
                dof_blur_far_distance, dof_blur_far_transition, dof_blur_near_enabled,
                dof_blur_near_distance, dof_blur_near_transition, dof_blur_amount,
                chromatic_aberration, lens_flare, lens_flare_ghosts, lens_flare_dispersal,
                lens_flare_halo, vignette, film_grain, motion_blur, motion_blur_max)

// ---- Splines (path.hpp) ----
// A spline is a curve of Bézier segments from each point to the next in the entity's space: each
// point has control handles before (in) and after (out) it, relative to it, and both zero make
// the segments straight lines. A SplineFollower2D or SplineFollower3D child is placed on its
// parent's curve each tick by the path_follow system.

// A point of a Spline2D's curve.
struct CurvePoint2D {
    Vec2 position;
    Vec2 in;
    Vec2 out;

    friend bool operator==(const CurvePoint2D&, const CurvePoint2D&) = default;
};
SLASH_REFLECT(CurvePoint2D, position, in, out)

// A curve of points in the entity's Transform2D space.
struct Spline2D {
    std::vector<CurvePoint2D> points;
    float bake_interval = 5.0F; // pixels between the points it is baked into

    friend bool operator==(const Spline2D&, const Spline2D&) = default;
};
SLASH_COMPONENT(Spline2D, points, bake_interval)

// Places the entity's Transform2D on its parent's Spline2D curve.
struct SplineFollower2D {
    float progress = 0.0F; // pixels along the curve
    float h_offset = 0.0F; // along the curve
    float v_offset = 0.0F; // across it
    bool rotates = true;
    bool cubic_interp = true;
    bool loop = true;

    friend bool operator==(const SplineFollower2D&, const SplineFollower2D&) = default;
};
SLASH_COMPONENT(SplineFollower2D, progress, h_offset, v_offset, rotates, cubic_interp, loop)

// A point of a Spline3D's curve, with its tilt in radians.
struct CurvePoint3D {
    Vec3 position;
    Vec3 in;
    Vec3 out;
    float tilt = 0.0F;

    friend bool operator==(const CurvePoint3D&, const CurvePoint3D&) = default;
};
SLASH_REFLECT(CurvePoint3D, position, in, out, tilt)

// A curve of points in the entity's Transform3D space.
struct Spline3D {
    std::vector<CurvePoint3D> points;
    bool closed = false;        // a segment from the last point back to the first
    float bake_interval = 0.2F; // meters between the points it is baked into
    bool up_vector_enabled = true;

    friend bool operator==(const Spline3D&, const Spline3D&) = default;
};
SLASH_COMPONENT(Spline3D, points, closed, bake_interval, up_vector_enabled)

// Places the entity's Transform3D on its parent's Spline3D curve.
struct SplineFollower3D {
    float progress = 0.0F;             // meters along the curve
    float h_offset = 0.0F;             // to the side
    float v_offset = 0.0F;             // up
    std::string rotation_mode = "xyz"; // "none", "y", "xy", "xyz" or "oriented"
    bool use_model_front = false;
    bool cubic_interp = true;
    bool loop = true;
    bool tilt_enabled = true;

    friend bool operator==(const SplineFollower3D&, const SplineFollower3D&) = default;
};
SLASH_COMPONENT(SplineFollower3D, progress, h_offset, v_offset, rotation_mode, use_model_front,
                cubic_interp, loop, tilt_enabled)

// A model bent along a Spline3D's curve, as Unreal's SplineMeshComponent: its forward_axis laid
// along the curve from start to end meters, in copies end to end ("tile") or one copy ("stretch"),
// its cross-section scaled and rolled from the start's values to the end's. It draws in the path's
// space, where the path is; its own Transform3D isn't used.
struct SplineMesh3D {
    std::string mesh;               // the model file it bends
    entt::entity path{entt::null};  // the Spline3D; none: its own, else its parent's
    std::string forward_axis = "z"; // "x", "y" or "z": the model's axis laid along the curve
    std::string mode = "tile";      // "tile" or "stretch"
    float start = 0.0F;             // meters along the curve
    float end = -1.0F;              // meters along the curve; below 0, the curve's end
    Vec2 start_scale{1.0F, 1.0F};   // across and up, at start
    Vec2 end_scale{1.0F, 1.0F};     // at end
    float start_roll = 0.0F;        // radians about the curve, added to its tilt, at start
    float end_roll = 0.0F;          // at end
    std::uint32_t layers = 1;       // render layers, as Model3D's
    std::string cast_shadow = "on"; // "off", "on", "double_sided" or "shadows_only"

    friend bool operator==(const SplineMesh3D&, const SplineMesh3D&) = default;
};
SLASH_COMPONENT(SplineMesh3D, mesh, path, forward_axis, mode, start, end, start_scale, end_scale,
                start_roll, end_roll, layers, cast_shadow)

// ---- Solid shapes (engine/scene3d/src/csg.cpp) ----
// An entity with one of the components below is a CSG shape. A shape whose Transform3D parent is
// a CSG shape too is combined into it, and the outermost one, the root, draws the result. Each
// child, in its parent's children order and placed by its own Transform3D, is added to what
// comes before it (union), keeps only where they overlap (intersection) or is cut out of it
// (subtraction); hidden children are left out. A shape's Surface3D colors its faces, wherever
// they end up. Every solid shape component ends with the same fields: operation,
// calculate_tangents (tangents for normal maps), use_collision, collision_layer and
// collision_mask (the root is a static body of its triangles), and Model3D's layers and
// cast_shadow; only the root's collision and drawing fields count.

// No shape of its own, only its children's.
struct SolidGroup3D {
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidGroup3D&, const SolidGroup3D&) = default;
};
SLASH_COMPONENT(SolidGroup3D, operation, calculate_tangents, use_collision, collision_layer,
                collision_mask, layers, cast_shadow)

// A box of size centered on the entity.
struct SolidBox3D {
    Vec3 size{1.0F, 1.0F, 1.0F};
    bool flip_faces = false; // its faces point in
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidBox3D&, const SolidBox3D&) = default;
};
SLASH_COMPONENT(SolidBox3D, size, flip_faces, operation, calculate_tangents, use_collision,
                collision_layer, collision_mask, layers, cast_shadow)

// A sphere around the entity, radial_segments around y and rings from pole to pole.
struct SolidSphere3D {
    float radius = 0.5F;
    int radial_segments = 12;
    int rings = 6;
    bool smooth_faces = true;
    bool flip_faces = false;
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidSphere3D&, const SolidSphere3D&) = default;
};
SLASH_COMPONENT(SolidSphere3D, radius, radial_segments, rings, smooth_faces, flip_faces, operation,
                calculate_tangents, use_collision, collision_layer, collision_mask, layers,
                cast_shadow)

// A cylinder of height along y centered on the entity, or a cone with its point up.
struct SolidCylinder3D {
    float radius = 0.5F;
    float height = 2.0F;
    int sides = 8;
    bool cone = false;
    bool smooth_faces = true;
    bool flip_faces = false;
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidCylinder3D&, const SolidCylinder3D&) = default;
};
SLASH_COMPONENT(SolidCylinder3D, radius, height, sides, cone, smooth_faces, flip_faces, operation,
                calculate_tangents, use_collision, collision_layer, collision_mask, layers,
                cast_shadow)

// A ring around y between inner_radius and outer_radius.
struct SolidTorus3D {
    float inner_radius = 0.5F;
    float outer_radius = 1.0F;
    int sides = 8;
    int ring_sides = 6;
    bool smooth_faces = true;
    bool flip_faces = false;
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidTorus3D&, const SolidTorus3D&) = default;
};
SLASH_COMPONENT(SolidTorus3D, inner_radius, outer_radius, sides, ring_sides, smooth_faces,
                flip_faces, operation, calculate_tangents, use_collision, collision_layer,
                collision_mask, layers, cast_shadow)

// A polygon in the entity's xy plane, pushed depth along -z ("depth"), turned spin_degrees around y
// in spin_sides steps ("spin") or pushed along a Spline3D's curve ("path"), where the path's place
// in the world is where it starts unless path_local.
struct SolidExtrusion3D {
    std::vector<Vec2> polygon{{0.0F, 0.0F}, {0.0F, 1.0F}, {1.0F, 1.0F}, {1.0F, 0.0F}};
    std::string mode = "depth"; // "depth", "spin" or "path"
    float depth = 1.0F;
    float spin_degrees = 360.0F;
    int spin_sides = 8;
    entt::entity path{entt::null};               // the Spline3D it is pushed along, in path mode
    std::string path_interval_type = "distance"; // or "subdivide"
    float path_interval = 1.0F;
    float path_simplify_angle = 0.0F;
    std::string path_rotation = "path_follow"; // "polygon", "path" or "path_follow"
    bool path_rotation_accurate = false;
    bool path_local = false;
    bool path_continuous_u = true;
    float path_u_distance = 1.0F;
    bool path_joined = false;
    bool smooth_faces = false;
    bool flip_faces = false;
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidExtrusion3D&, const SolidExtrusion3D&) = default;
};
SLASH_COMPONENT(SolidExtrusion3D, polygon, mode, depth, spin_degrees, spin_sides, path,
                path_interval_type, path_interval, path_simplify_angle, path_rotation,
                path_rotation_accurate, path_local, path_continuous_u, path_u_distance, path_joined,
                smooth_faces, flip_faces, operation, calculate_tangents, use_collision,
                collision_layer, collision_mask, layers, cast_shadow)

// A closed mesh as a shape, a model's meshes or the entity's primitive mesh.
struct SolidMesh3D {
    // A .gltf, .glb, .obj, .fbx, .blend or .model.json file's meshes, placed as its nodes place
    // them at rest;
    // "" for the entity's BoxGeometry, SphereGeometry, CylinderGeometry, CapsuleGeometry,
    // PrismGeometry or TorusGeometry.
    std::string mesh;
    bool flip_faces = false;
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SolidMesh3D&, const SolidMesh3D&) = default;
};
SLASH_COMPONENT(SolidMesh3D, mesh, flip_faces, operation, calculate_tangents, use_collision,
                collision_layer, collision_mask, layers, cast_shadow)

// ---- Block maps (engine/scene3d/src/gridmap.cpp) ----

// One floor of a BlockMap3D's cells: the rows of legend keys at height y, as TileLayer2D's rows.
// Each row is a string of keys for the cells from origin's x toward +x, and each row after the
// first is one cell further toward +z.
struct GridFloor {
    int y = 0;
    Vec2i origin; // [x, z] of the cell the first key of the first row stands for
    std::vector<std::string> rows;

    friend bool operator==(const GridFloor&, const GridFloor&) = default;
};
SLASH_REFLECT(GridFloor, y, origin, rows)

// Items of a .blocks.json mesh library placed in a grid of cells in the entity's Transform3D space,
// one item per cell, each turned one of the 24 ways a block can face. Cells draw their items'
// meshes, collide as a static body of their shapes and, with bake_navigation, are navigation
// regions of their items' navigation meshes. A cell's center is cell_size times the cell, moved
// half a cell along the axes cell_center_* name.
struct BlockMap3D {
    std::string blocks; // project path of a .blocks.json file
    Vec3 cell_size{2.0F, 2.0F, 2.0F};
    int cell_octant_size = 8; // cells along each side of the blocks drawn and rebuilt together
    bool cell_center_x = true;
    bool cell_center_y = true;
    bool cell_center_z = true;
    float cell_scale = 1.0F; // scales each cell's item
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F; // its physics material's
    float bounce = 0.0F;
    bool bake_navigation = false;
    // key -> item: the item's name, then ":orientation" (0 to 23) if it is turned
    std::map<std::string, std::string> legend;
    std::vector<GridFloor> floors;

    friend bool operator==(const BlockMap3D&, const BlockMap3D&) = default;
};
SLASH_COMPONENT(BlockMap3D, blocks, cell_size, cell_octant_size, cell_center_x, cell_center_y,
                cell_center_z, cell_scale, collision_layer, collision_mask, friction, bounce,
                bake_navigation, legend, floors)

// One of an Terrain3D's four ground textures, as the Terrain3D plugin's texture set: an albedo with
// a bump (its height, for depth blending) in alpha, a normal map with roughness in alpha, how many
// cells one repeat covers and how much the terrain's color map tints it.
struct TerrainTexture {
    std::string albedo_bump;      // project path of an image, sRGB; "" is white
    std::string normal_roughness; // project path of an image, OpenGL style; "" is flat, rough
    float uv_scale = 20.0F;
    float colormap_opacity = 1.0F;

    friend bool operator==(const TerrainTexture&, const TerrainTexture&) = default;
};
SLASH_REFLECT(TerrainTexture, albedo_bump, normal_roughness, uv_scale, colormap_opacity)

// A crater an explosion left in an Terrain3D (slash/world/damage.hpp's carve): a bowl around a
// place on the map, its rim thrown up around it, over the heightmap's heights.
struct TerrainCrater {
    Vec2 center;         // cells along x and z from the map's corner
    float radius = 4.0F; // cells
    float depth = 1.0F;  // meters at its middle, before map_scale's y

    friend bool operator==(const TerrainCrater&, const TerrainCrater&) = default;
};
SLASH_REFLECT(TerrainCrater, center, radius, depth)

// A heightmap terrain: resolution x resolution heights, one a cell apart, in the entity's
// Transform3D space from its origin toward +X and +Z (or around it, centered), scaled by map_scale.
// The heightmap is a 16-bit gray PNG whose 0 and 65535 are height_range's ends; the splat map
// weighs the four textures in its RGBA channels and the color map tints them, its alpha under 0.5
// cutting holes. A map file that doesn't exist yet reads as flat at height_range's low end, the
// first texture everywhere and white. It draws in chunks of chunk_size cells, coarser with distance
// in a quad tree, collides as a static height field and is walked on by navigation bakes.
struct Terrain3D {
    std::string heightmap; // project path of a .height.png file
    int resolution = 513;  // heights along each side: a power of two plus one, 65 to 4097
    Vec2 height_range{0.0F, 100.0F};
    std::string splatmap;                 // project path of a PNG file
    std::string colormap;                 // project path of a PNG file
    std::vector<TerrainTexture> textures; // up to 4
    bool depth_blending = true;
    float specular = 0.5F;
    Vec3 map_scale{1.0F, 1.0F, 1.0F};
    bool centered = false;
    int chunk_size = 32;    // cells along each side of a chunk: 16, 32 or 64
    float lod_scale = 2.0F; // how far each level of detail reaches, in chunks
    bool collision_enabled = true;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F; // its physics material's
    float bounce = 0.0F;
    std::uint32_t render_layers = 1;    // as Model3D's layers
    std::string cast_shadow = "on";     // as Model3D's
    std::vector<TerrainCrater> craters; // cut into its heights, oldest first

    friend bool operator==(const Terrain3D&, const Terrain3D&) = default;
};
SLASH_COMPONENT(Terrain3D, heightmap, resolution, height_range, splatmap, colormap, textures,
                depth_blending, specular, map_scale, centered, chunk_size, lod_scale,
                collision_enabled, collision_layer, collision_mask, friction, bounce, render_layers,
                cast_shadow, craters)

// A runtime virtual texture: caches the ground of an area drawn from above in tiles, finer near
// the camera, which terrains on its layers then draw from in place of blending their layers each
// pixel. The area is size meters along x and z, centered on the entity's global origin and never
// turned. Decals under the entity are drawn into its tiles, and only there, as roads and paths
// painted on the ground.
struct VirtualTexture3D {
    Vec2 size{256.0F, 256.0F};
    int resolution = 4096;    // texels across its finest level: a power of two, 256 to 65536
    int tile_size = 128;      // texels across a tile: 64, 128 or 256
    int max_tiles = 256;      // tiles kept baked; the least recently drawn go first
    int tiles_per_frame = 16; // the most it bakes in a frame; 0 bakes all it needs
    std::uint32_t layers = 1; // terrains whose render_layers share a bit draw from it

    friend bool operator==(const VirtualTexture3D&, const VirtualTexture3D&) = default;
};
SLASH_COMPONENT(VirtualTexture3D, size, resolution, tile_size, max_tiles, tiles_per_frame, layers)

// Ties an entity to the storyboard entries it stands for, such as the character it plays or the
// place it is, so a brief for the scene includes them and checks catch a misspelled ID.
struct StoryRef {
    std::vector<std::string> ids;
};
SLASH_COMPONENT(StoryRef, ids)

// A texture drawn at the entity's Transform2D. A texture can be a sprite sheet of hframes x vframes
// equal frames, of which frame is drawn, and region picks a part of it first. Sprites draw in order
// of z_index, then in the order their entities were made. 2D lights shade them, with normal and
// specular maps laid out as the texture.
struct Sprite2D {
    std::string texture; // project path of a PNG, BMP or KTX2 file; "" draws nothing
    bool centered = true;
    Vec2 offset;
    bool flip_h = false;
    bool flip_v = false;
    int columns = 1;
    int rows = 1;
    int frame = 0;
    Vec4 region; // [x, y, width, height] in pixels; a zero size uses the whole texture
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int sort_order = 0;
    bool sort_order_relative = true; // z_index adds to its parents'; false makes it the whole of it
    bool visible = true;
    std::string filter = "inherit"; // "inherit", "linear" or "nearest"
    std::string material;           // project path of a .material.json file; "" for none
    std::map<std::string, json::Value> material_params; // values for the material's params
    int light_layers = 1;                               // lit by lights sharing a bit
    std::string normal_texture;   // project path of a normal map; "" faces the viewer
    std::string specular_texture; // project path of a specular map; "" has no highlights
    Vec4 specular_color{1.0F, 1.0F, 1.0F, 1.0F};
    float specular_shininess = 1.0F;
};
SLASH_COMPONENT(Sprite2D, texture, centered, offset, flip_h, flip_v, columns, rows, frame, region,
                tint, sort_order, sort_order_relative, visible, filter, material, material_params,
                light_layers, normal_texture, specular_texture, specular_color, specular_shininess)

// Plays animations from a .frames.json file on the entity's Sprite2D: each tick it sets the
// sprite's texture, sheet and frame.
struct Flipbook2D {
    std::string sprite_frames; // project path of a .frames.json file
    std::string animation = "default";
    bool playing = true;
    float speed_scale = 1.0F;
    int frame = 0;               // the animation's current frame
    float frame_progress = 0.0F; // how far through the current frame, from 0 to 1
};
SLASH_COMPONENT(Flipbook2D, sprite_frames, animation, playing, speed_scale, frame, frame_progress)

// Plays keyframe animations from a .anim.json file: each tick it moves the time on and sets every
// field the animation's tracks name, on the entity's own components or, for a track with a target,
// on the entity targets maps that name to. A model file's animations, played from the file or from
// a .anim.json file that names them, pose the skeleton of the model the entity's Model3D draws.
struct Animator {
    std::string library; // project path of a .anim.json file, or a model file
    std::string animation;
    bool playing = true;
    float speed_scale = 1.0F;
    double time = 0.0;      // seconds into the animation
    bool backwards = false; // play toward the start; pingpong loops flip it at each end
    // The entities tracks' targets stand for, by target name; null leaves a target's tracks
    // unplayed.
    std::map<std::string, entt::entity> targets;
    // How many streams its audio tracks play at once on each audio player.audio_max_polyphony (1 to
    // 128).
    int audio_max_polyphony = 32;
};
SLASH_COMPONENT(Animator, library, animation, playing, speed_scale, time, backwards, targets,
                audio_max_polyphony)

// An animation an AnimationGraph played on its last tick: how far in it was and how much it
// counted, as the most any of its tracks did, and the model nodes that counted otherwise, as
// filters leave them.
struct TreeAnimation {
    std::string animation; // its name in the tree: "Walk", or "library/Walk"
    double time = 0.0;
    float weight = 0.0F;
    std::map<std::string, float> node_weights{}; // NOLINT(readability-redundant-member-init)
};
SLASH_REFLECT(TreeAnimation, animation, time, weight, node_weights)

// Blends animations as a .animtree.json file's tree of animation nodes says: each tick it works out
// how much each animation of its libraries counts, track by track, and mixes them into the
// components their tracks name and the pose of the model the entity's Model3D draws. Games set its
// parameters (a Blend2's blend_amount, a OneShot's request); the tree keeps the rest of what it
// needs as it plays in state.
struct AnimationGraph {
    std::string root; // project path of a .animtree.json file
    // The .anim.json files or models its animations come from, by library name. The tree names
    // the animations of the library named "" by themselves and others' as "library/animation".
    std::map<std::string, std::string> libraries;
    std::map<std::string, entt::entity> targets; // as Animator's
    bool active = true;
    // Tracks no animation plays go back to their RESET values; otherwise each track's weights are
    // scaled to add up to 1.
    bool deterministic = true;
    // A model node whose motion is reported in root_motion_* rather than posed.
    std::string root_motion_track;
    bool root_motion_local = false; // report root motion position in the node's own frame
    int audio_max_polyphony = 32;   // as Animator's
    // Parameters set by the game, by their names in the tree, as "speed/blend_amount"; the tree
    // sets requests back to their defaults once it has acted on them.
    json::Object parameters;
    // Parameters the tree keeps as it plays: times, fades, the current input. Empty starts the
    // tree over.
    json::Object state;
    std::vector<TreeAnimation> playing; // what the last tick played
    std::string invalid;                // why the last tick played nothing; "" when it played
    // The root motion track's motion on the last tick, and where its animations put the node.
    Vec3 root_motion_position;
    Quat root_motion_rotation;
    Vec3 root_motion_scale; // the change from 1
    Vec3 root_motion_position_accumulator;
    Quat root_motion_rotation_accumulator;
    Vec3 root_motion_scale_accumulator{1.0F, 1.0F, 1.0F};
};
SLASH_COMPONENT(AnimationGraph, root, libraries, targets, active, deterministic, root_motion_track,
                root_motion_local, audio_max_polyphony, parameters, state, playing, invalid,
                root_motion_position, root_motion_rotation, root_motion_scale,
                root_motion_position_accumulator, root_motion_rotation_accumulator,
                root_motion_scale_accumulator)

// Plays a model file's animations by motion matching, as Unreal's Motion Matching: every
// search_interval it finds the frame of its library's animations whose pose and coming path
// best match the pose it is in and the path the game asks for (velocity and facing), and blends
// to it. The root node carries the motion: its path along the ground in the animations is what
// is matched, and it stays at rest in the pose, its motion reported in root_motion_* for the game
// to move the entity by. The model's root faces its +z.
struct MotionMatcher3D {
    std::string library;                 // a model file whose animations it plays
    std::vector<std::string> animations; // the ones it picks from; empty for all
    std::string root;                    // the node that carries the motion
    std::vector<std::string> bones;      // nodes whose places and speeds match poses
    // Seconds ahead where the path is matched.
    std::vector<float> trajectory_times{0.2F, 0.4F, 0.6F};
    float pose_weight = 1.0F;       // how much the pose counts
    float trajectory_weight = 1.0F; // how much the path counts
    Vec3 velocity;                  // the motion the game asks for, meters a second, on x and z
    Vec3 facing;                    // the way to face, on x and z; zero: the way of velocity
    float search_interval = 0.1F;   // seconds between searches
    float blend_time = 0.2F;        // seconds a change of animation blends over
    bool active = true;
    // What it plays, set as it plays: the animation and time, the one it blends from, how far
    // the blend is and how well the last search matched.
    std::string animation;
    double time = 0.0;
    std::string previous;
    double previous_time = 0.0;
    float blend = 1.0F;
    float since_search = 0.0F;
    float cost = 0.0F;
    // The root's motion in the last tick, in the entity's space.
    Vec3 root_motion_position;
    Quat root_motion_rotation;
    std::string invalid; // why it plays nothing; "" when it plays
};
SLASH_COMPONENT(MotionMatcher3D, library, animations, root, bones, trajectory_times, pose_weight,
                trajectory_weight, velocity, facing, search_interval, blend_time, active, animation,
                time, previous, previous_time, blend, since_search, cost, root_motion_position,
                root_motion_rotation, invalid)

// A grid of tiles from a .tileset.json file, drawn at the entity's Transform2D with cell [0, 0]'s
// top left corner there. Its cells are text: each row is a string of keys, each key standing for
// the tile the legend names, and "." for an empty cell. The tilemap commands keep them in canonical
// form, so most edits go through them.
struct TileLayer2D {
    std::string tile_set; // project path of a .tileset.json file
    Vec2i origin;         // the cell the first key of the first row stands for
    // key -> tile: a tile's name or "source:x,y", then ":alternative" and ":turns" if any
    std::map<std::string, std::string> legend;
    std::vector<std::string> rows;
    int sort_order = 0;
    bool sort_order_relative = true; // as Sprite2D's
    bool visible = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    std::string filter = "inherit"; // "linear", "nearest" or "inherit"
    int light_layers = 1;           // lit by lights sharing a bit
    bool collision_enabled = true;  // its tiles' collision polygons are solid
    bool occlusion_enabled = true;  // its tiles' occluders cast shadows
    bool navigation_enabled = true; // each cell is a region of its tile's navigation polygons
};
SLASH_COMPONENT(TileLayer2D, tile_set, origin, legend, rows, sort_order, sort_order_relative,
                visible, tint, filter, light_layers, collision_enabled, occlusion_enabled,
                navigation_enabled)

// A light shining from the entity's Transform2D (or the origin) through a texture. It lights the
// sprites and tile map layers whose light_mask shares a bit with range_item_cull_mask, whose
// z_index is in its range and whose canvas's layer is in its layer range, and with shadow_enabled,
// the Occluder2D polygons whose occluder_light_mask shares a bit with shadow_item_cull_mask cast
// shadows from it, as do tiles' occluders whose occlusion layer's light_mask does. In a
// ScreenLayer, it shines from where its canvas puts it on the screen.
struct PointLight2D {
    bool enabled = true;
    std::string texture; // project path of a PNG, BMP or KTX2 file; "" is a soft round light
    float texture_scale = 1.0F;
    Vec2 offset; // moves the texture from the light, in pixels
    // Scrolls the texture by this much of its size a second, wrapping, in whole texels.
    Vec2 texture_scroll;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    std::string blend_mode = "add"; // "add", "sub" or "mix"
    float height = 0.0F;            // pixels above the plane, for normal maps
    int range_z_min = -1024;
    int range_z_max = 1024;
    int range_layer_min = 0; // the canvas layers it lights: the world is 0, a ScreenLayer its layer
    int range_layer_max = 0;
    int lit_layers = 1;
    bool shadow_enabled = false;
    Vec4 shadow_color{0.0F, 0.0F, 0.0F, 0.0F};
    std::string shadow_filter = "none"; // "none", "pcf5" or "pcf13"
    float shadow_filter_smooth = 0.0F;
    int shadow_layers = 1;
    float temperature = 0.0F; // Kelvin that tints color, as a 3D light's; 0 keeps color as it is
};
SLASH_COMPONENT(PointLight2D, enabled, texture, texture_scale, offset, color, energy, blend_mode,
                height, range_z_min, range_z_max, range_layer_min, range_layer_max, lit_layers,
                shadow_enabled, shadow_color, shadow_filter, shadow_filter_smooth, shadow_layers,
                temperature, texture_scroll)

// Light from one direction over everything, such as the sun or the moon. It shines down the screen,
// turned by the entity's Transform2D rotation if it has one. Masks, ranges and shadows work as
// PointLight2D's.
struct SunLight2D {
    bool enabled = true;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    std::string blend_mode = "add"; // "add", "sub" or "mix"
    float height = 0.0F;            // from 0, along the plane, to 1, straight down, for normal maps
    float max_distance = 10000.0F;  // how far shadows reach past their occluders, in pixels
    int range_z_min = -1024;
    int range_z_max = 1024;
    int range_layer_min = 0; // the canvas layers it lights: the world is 0, a ScreenLayer its layer
    int range_layer_max = 0;
    int lit_layers = 1;
    bool shadow_enabled = false;
    Vec4 shadow_color{0.0F, 0.0F, 0.0F, 0.0F};
    std::string shadow_filter = "none"; // "none", "pcf5" or "pcf13"
    float shadow_filter_smooth = 0.0F;
    int shadow_layers = 1;
    float temperature = 0.0F; // Kelvin that tints color, as a 3D light's; 0 keeps color as it is
};
SLASH_COMPONENT(SunLight2D, enabled, color, energy, blend_mode, height, max_distance, range_z_min,
                range_z_max, range_layer_min, range_layer_max, lit_layers, shadow_enabled,
                shadow_color, shadow_filter, shadow_filter_smooth, shadow_layers, temperature)

// A polygon that casts shadows from 2D lights, placed by the entity's Transform2D if it has one.
struct Occluder2D {
    std::vector<Vec2> polygon;          // points in pixels
    bool closed = true;                 // the last point joins the first
    std::string cull_mode = "disabled"; // "disabled", "clockwise" or "counter_clockwise"
    bool sdf_collision = true;          // GPU particles collide with it
    int light_layers = 1;
};
SLASH_COMPONENT(Occluder2D, polygon, closed, cull_mode, sdf_collision, light_layers)

// Tints everything lit in its canvas: the light the world, or a ScreenLayer it is in, has where no
// light reaches. One per canvas.
struct AmbientTint2D {
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
};
SLASH_COMPONENT(AmbientTint2D, color)

// A 2D reflection: a rect whose top edge, at the entity's Transform2D, is a mirror line, showing
// what its canvas drew before it above the line turned upside down below it, as water or a polished
// floor does. Rippled sideways in waves down the rect, faded with depth and tinted.
struct Reflection2D {
    Vec2 size{128.0F, 64.0F}; // across and down from the line, in the canvas's pixels
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    float opacity = 0.6F;            // how much of the reflection shows at the line
    float fade = 1.0F;               // how much of that it loses by the bottom, from 0 to 1
    float ripple_amplitude = 0.0F;   // pixels the reflection shifts sideways at most
    float ripple_wavelength = 16.0F; // pixels down the rect from one wave to the next
    float ripple_speed = 1.0F;       // waves a second that pass down it
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
};
SLASH_COMPONENT(Reflection2D, size, tint, opacity, fade, ripple_amplitude, ripple_wavelength,
                ripple_speed, sort_order, sort_order_relative, visible)

// The part of the 2D world the window shows, from where its Transform2D places it (see
// camera2d.hpp). The first enabled one in drawing order is current; with none, the window shows
// world pixels from [0, 0]. Controls stay put on the screen.
struct Camera2D {
    bool enabled = true;
    std::string anchor_mode = "drag_center"; // or "fixed_top_left"
    bool ignore_rotation = true;
    Vec2 offset;
    Vec2 zoom{1.0F, 1.0F};
    bool limit_enabled = true;
    int limit_left = -10000000;
    int limit_top = -10000000;
    int limit_right = 10000000;
    int limit_bottom = 10000000;
    bool limit_smoothed = false;
    bool position_smoothing_enabled = false;
    float position_smoothing_speed = 5.0F;
    bool rotation_smoothing_enabled = false;
    float rotation_smoothing_speed = 5.0F;
    bool drag_horizontal_enabled = false;
    bool drag_vertical_enabled = false;
    float drag_horizontal_offset = 0.0F;
    float drag_vertical_offset = 0.0F;
    float drag_left_margin = 0.2F;
    float drag_top_margin = 0.2F;
    float drag_right_margin = 0.2F;
    float drag_bottom_margin = 0.2F;
};
SLASH_COMPONENT(Camera2D, enabled, anchor_mode, ignore_rotation, offset, zoom, limit_enabled,
                limit_left, limit_top, limit_right, limit_bottom, limit_smoothed,
                position_smoothing_enabled, position_smoothing_speed, rotation_smoothing_enabled,
                rotation_smoothing_speed, drag_horizontal_enabled, drag_vertical_enabled,
                drag_horizontal_offset, drag_vertical_offset, drag_left_margin, drag_top_margin,
                drag_right_margin, drag_bottom_margin)

// A canvas of its own over or under the world (see canvas_layer.hpp): the entities in its children,
// and theirs, draw in it, moved by its offset, rotation and scale instead of the camera, and
// controls in it lay out in the viewport. Canvases draw in order of layer; the world is layer 0,
// under any ScreenLayer of layer 0. Lights whose layer range holds its layer shade it, and a
// AmbientTint2D in it tints only it.
struct ScreenLayer {
    std::vector<entt::entity> children;
    Vec2 offset;
    Vec2 scale{1.0F, 1.0F};
    float rotation = 0.0F;
    float follow_viewport_scale = 1.0F;
    int layer = 1;
    bool visible = true;
    // Seen through the camera too, as a layer of the world in front of it or behind it, scaled by
    // follow_viewport_scale around the middle of the screen.
    bool follow_viewport_enabled = false;
};
SLASH_COMPONENT(ScreenLayer, layer, visible, offset, rotation, scale, follow_viewport_enabled,
                follow_viewport_scale, children)

// Scrolls the entity's children at a different speed from the camera: each tick the "parallax_2d"
// system sets its Transform2D position from the camera's view, and with a repeat_size its children
// draw again every repeat_size, so a background goes on forever.
struct Parallax2D {
    Vec2 scroll_scale{1.0F, 1.0F}; // how fast it scrolls with the camera: 0 stays, 1 moves with it
    Vec2 scroll_offset;            // where it starts, in pixels
    Vec2 repeat_size;              // draw the children again every this many pixels; 0 for none
    Vec2 autoscroll;               // pixels a second scroll_offset moves, with a repeat_size
    Vec2 limit_begin{-10000000.0F, -10000000.0F};
    Vec2 limit_end{10000000.0F, 10000000.0F};
    // The camera's view: the middle of the screen in the world less half the screen.
    Vec2 screen_offset;
    int repeat_times = 1; // copies drawn each way past the first, half of them before it
    // Off for one in a ScreenLayer that doesn't follow the viewport, so the camera doesn't move it.
    bool follow_viewport = true;
    bool ignore_camera_scroll = false; // leave screen_offset as it is
};
SLASH_COMPONENT(Parallax2D, scroll_scale, scroll_offset, repeat_size, autoscroll, repeat_times,
                limit_begin, limit_end, follow_viewport, ignore_camera_scroll, screen_offset)

// ---- 2D physics: a body component makes its entity a physics body, placed by its
// Transform2D, and the entity's Collider2D and PolygonCollider2D give it shapes. Units are
// pixels, seconds, radians and kilograms; layers and masks are 32 physics layers, and two
// objects collide when either one's collision_mask shares a bit with the other's collision_layer.

// A shape of the entity's body or area, moved and turned from the entity's Transform2D by position
// and rotation, and scaled by its scale.
struct Collider2D {
    std::string shape = "rectangle"; // "rectangle", "circle", "capsule", "segment" or "polygon"
    Vec2 size{20.0F, 20.0F};         // rectangle
    float radius = 10.0F;            // circle and capsule
    float height = 30.0F;            // capsule, end to end along y
    Vec2 a;                          // segment
    Vec2 b{0.0F, 10.0F};             // segment
    std::vector<Vec2> points;        // polygon: its convex hull is the shape
    Vec2 position;
    float rotation = 0.0F;
    bool disabled = false;
    bool one_way_collision = false; // collide only with what comes from the shape's -y side
    float one_way_collision_margin = 1.0F;

    friend bool operator==(const Collider2D&, const Collider2D&) = default;
};
SLASH_COMPONENT(Collider2D, shape, size, radius, height, a, b, points, position, rotation, disabled,
                one_way_collision, one_way_collision_margin)

// A polygon shape of the entity's body or area: any simple polygon, filled ("solids", split into
// convex parts) or only its edges ("segments").
struct PolygonCollider2D {
    std::vector<Vec2> polygon;         // points in pixels, from the entity
    std::string build_mode = "solids"; // "solids" or "segments"
    bool disabled = false;
    bool one_way_collision = false;
    float one_way_collision_margin = 1.0F;

    friend bool operator==(const PolygonCollider2D&, const PolygonCollider2D&) = default;
};
SLASH_COMPONENT(PolygonCollider2D, polygon, build_mode, disabled, one_way_collision,
                one_way_collision_margin)

// A body that doesn't move on its own, such as a wall or the ground. Changing its Transform2D moves
// it there at once. Its constant velocities don't move it but carry what touches it as if it moved,
// as a conveyor belt or a turntable.
struct StaticBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;           // a .physics_material.json file; its values win
    Vec2 constant_linear_velocity;          // pixels per second
    float constant_angular_velocity = 0.0F; // radians per second, clockwise
};
SLASH_COMPONENT(StaticBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity)

// A body that goes where its Transform2D says: moving platforms and doors that gameplay code or an
// Animator moves. With sync_to_physics it moves there during the physics step, pushing bodies in
// its way and carrying those on it.
struct MovingBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;  // a .physics_material.json file; its values win
    Vec2 constant_linear_velocity; // added to how it moves, as StaticBody2D's
    float constant_angular_velocity = 0.0F;
    bool sync_to_physics = true;
};
SLASH_COMPONENT(MovingBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity, sync_to_physics)

// A body that gravity, collisions, forces and joints move. The physics step writes its Transform2D,
// velocities and sleeping back each tick.
struct RigidBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material; // a .physics_material.json file; its values win
    float mass = 1.0F;
    float inertia = 0.0F;                     // 0 computes it from the shapes and the mass
    std::string center_of_mass_mode = "auto"; // "auto": the shapes'; "custom": center_of_mass
    Vec2 center_of_mass;                      // pixels, in the body's space
    float gravity_scale = 1.0F;
    Vec2 linear_velocity;
    float angular_velocity = 0.0F;
    std::string linear_damp_mode = "combine"; // "combine" adds to the project's; "replace"
    float linear_damp = 0.0F;
    std::string angular_damp_mode = "combine";
    float angular_damp = 0.0F;
    Vec2 constant_force;
    float constant_torque = 0.0F;
    bool lock_rotation = false;
    bool frozen = false;
    std::string frozen_mode = "static";     // "static" or "kinematic"
    std::string continuous_cd = "disabled"; // "disabled", "cast_ray" or "cast_shape"
    bool can_sleep = true;
    bool sleeping = false;
    bool report_contacts = false; // emit body_entered and body_exited
};
SLASH_COMPONENT(RigidBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                mass, inertia, center_of_mass_mode, center_of_mass, gravity_scale, linear_velocity,
                angular_velocity, linear_damp_mode, linear_damp, angular_damp_mode, angular_damp,
                constant_force, constant_torque, lock_rotation, frozen, frozen_mode, continuous_cd,
                can_sleep, sleeping, report_contacts)

// A body that gameplay code moves by setting its velocity: each tick the physics step runs
// move_and_slide, sliding it along what it hits, then writes its Transform2D, velocity and what it
// touches. It moves as its Collider2D (a polygon as its convex hull, with corners rounded by a
// pixel), else as its PolygonCollider2D's convex hull.
struct CharacterMover2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::string movement = "grounded"; // "grounded" (floors, walls, ceilings) or "floating"
    Vec2 up{0.0F, -1.0F};
    Vec2 velocity;
    int max_slides = 4;
    bool slide_on_ceiling = true;
    float wall_min_slide_angle = 0.261799F; // radians; floating characters
    bool floor_stop_on_slope = true;
    bool floor_constant_speed = false;
    bool floor_block_on_wall = true;
    float floor_max_angle = 0.785398F; // radians from up_direction
    float floor_snap_length = 1.0F;
    std::string platform_on_leave = "add_velocity"; // or "add_upward_velocity", "do_nothing"
    std::uint32_t platform_floor_layers = 0xFFFFFFFFU;
    std::uint32_t platform_wall_layers = 0;
    float safe_margin = 0.08F; // pixels
    // What the last move found.
    bool on_floor = false;
    bool on_wall = false;
    bool on_ceiling = false;
    Vec2 floor_normal;
    Vec2 wall_normal;
    Vec2 platform_velocity; // of the moving body it stands on
};
SLASH_COMPONENT(CharacterMover2D, collision_layer, collision_mask, movement, up, velocity,
                max_slides, slide_on_ceiling, wall_min_slide_angle, floor_stop_on_slope,
                floor_constant_speed, floor_block_on_wall, floor_max_angle, floor_snap_length,
                platform_on_leave, platform_floor_layers, platform_wall_layers, safe_margin,
                on_floor, on_wall, on_ceiling, floor_normal, wall_normal, platform_velocity)

// A region that reports bodies and areas entering and leaving its shapes: body_entered,
// body_exited, area_entered and area_exited events. It goes where its Transform2D says and nothing
// collides with it. Its space overrides change the gravity and damping of the rigid bodies in it,
// going from the highest priority down: "combine" adds its own and lets lower areas and the project
// add theirs, "replace" uses only its own, "combine_replace" adds its own and stops there, and
// "replace_combine" drops what higher areas gave and lets lower ones add.
struct Zone2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    bool detects = true;    // report what enters
    bool detectable = true; // other areas see it
    int priority = 0;       // higher overrides first
    std::string gravity_mode = "disabled";
    bool gravity_point = false;               // pull toward gravity_point_center
    float gravity_point_unit_distance = 0.0F; // pixels; above 0, weakens with distance squared
    Vec2 gravity_point_center{0.0F, 1.0F};    // in the area's space
    Vec2 gravity_direction{0.0F, 1.0F};
    float gravity = 980.0F; // pixels per second squared
    std::string linear_damp_mode = "disabled";
    float linear_damp = 0.1F;
    std::string angular_damp_mode = "disabled";
    float angular_damp = 1.0F;
    bool bus_override = false;             // SoundPlayer2D sounds in it play through:
    std::string audio_bus_name = "Master"; // this bus
};
SLASH_COMPONENT(Zone2D, collision_layer, collision_mask, detects, detectable, priority,
                gravity_mode, gravity_point, gravity_point_unit_distance, gravity_point_center,
                gravity_direction, gravity, linear_damp_mode, linear_damp, angular_damp_mode,
                angular_damp, bus_override, audio_bus_name)

// Pins two bodies together at the entity's Transform2D, letting them turn. A missing node_a pins
// node_b to the world. Every joint is made where its entity is once both bodies exist and stays
// there when a parent carries the entity away.
struct PinJoint2D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool disable_collision = true;
    bool angular_limit_enabled = false;
    float angular_limit_lower = 0.0F;
    float angular_limit_upper = 0.0F;
    bool motor_enabled = false;
    float motor_target_velocity = 0.0F;

    friend bool operator==(const PinJoint2D&, const PinJoint2D&) = default;
};
SLASH_COMPONENT(PinJoint2D, body_a, body_b, disable_collision, angular_limit_enabled,
                angular_limit_lower, angular_limit_upper, motor_enabled, motor_target_velocity)

// A spring from node_a at the entity's Transform2D to node_b, length of the entity's pixels along
// its y axis (so its scale stretches it).
struct SpringJoint2D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool disable_collision = true;
    float length = 50.0F;
    float rest_length = 0.0F; // 0 rests at length
    float stiffness = 20.0F;
    float damping = 1.0F;

    friend bool operator==(const SpringJoint2D&, const SpringJoint2D&) = default;
};
SLASH_COMPONENT(SpringJoint2D, body_a, body_b, disable_collision, length, rest_length, stiffness,
                damping)

// Keeps node_b on a groove of node_a's, from the entity's Transform2D length of its pixels along
// its y axis; node_b slides along it and turns freely.
struct TrackJoint2D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool disable_collision = true;
    float length = 50.0F;
    float initial_offset = 25.0F; // where node_b starts along the groove

    friend bool operator==(const TrackJoint2D&, const TrackJoint2D&) = default;
};
SLASH_COMPONENT(TrackJoint2D, body_a, body_b, disable_collision, length, initial_offset)

// ---- 3D physics (engine/physics3d, on Jolt Physics): a
// body component makes its entity a physics body, placed by its Transform3D, and the entity's
// Collider3D gives it a shape, as do those of the entities under it that are no body or
// area themselves. Units are meters, seconds, radians and kilograms; layers and masks are as in
// 2D.

// A shape of the entity's body or area, moved and turned from the entity by position and rotation
// and scaled by its Transform3D's scale.
struct Collider3D {
    // "box", "sphere", "capsule", "cylinder", "convex_polygon", "concave_polygon" or
    // "world_boundary".
    std::string shape = "box";
    Vec3 size{1.0F, 1.0F, 1.0F};     // box
    float radius = 0.5F;             // sphere, capsule and cylinder
    float height = 2.0F;             // capsule (end to end) and cylinder, along y
    std::vector<Vec3> points;        // convex_polygon: its convex hull is the shape
    std::vector<Vec3> faces;         // concave_polygon: triangles, three points each
    bool backface_collision = false; // concave_polygon: its faces are solid from behind too
    // world_boundary: the plane [x, y, z, d], its normal and how far along it from the entity;
    // everything below it is solid. Static bodies only.
    Vec4 plane{0.0F, 1.0F, 0.0F, 0.0F};
    float margin = 0.04F; // how much of a box, cylinder or convex polygon is rounded
    Vec3 position;
    Vec3 rotation; // radians, as Transform3D's
    bool disabled = false;

    friend bool operator==(const Collider3D&, const Collider3D&) = default;
};
SLASH_COMPONENT(Collider3D, shape, size, radius, height, points, faces, backface_collision, plane,
                margin, position, rotation, disabled)

// A body that doesn't move on its own. Changing its Transform3D moves it there at once. Its
// constant velocities don't move it but carry what touches it as if it moved.
struct StaticBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;   // a .physics_material.json file; its values win
    Vec3 constant_linear_velocity;  // meters per second
    Vec3 constant_angular_velocity; // radians per second, about each axis
};
SLASH_COMPONENT(StaticBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity)

// A body that goes where its Transform3D says. With sync_to_physics it moves there during the
// physics step, pushing rigid bodies in its way and carrying those on it.
struct MovingBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;  // a .physics_material.json file; its values win
    Vec3 constant_linear_velocity; // carries what touches it, as StaticBody3D's
    Vec3 constant_angular_velocity;
    bool sync_to_physics = true;
};
SLASH_COMPONENT(MovingBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity, sync_to_physics)

// A body that gravity, collisions and forces move. The physics step writes its Transform3D,
// velocities and sleeping back each tick.
struct RigidBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material; // a .physics_material.json file; its values win
    float mass = 1.0F;
    Vec3 inertia; // about each axis; 0 computes that axis's from the shapes and the mass
    std::string center_of_mass_mode = "auto"; // "auto": the shapes'; "custom": center_of_mass
    Vec3 center_of_mass;                      // meters, in the body's space
    float gravity_scale = 1.0F;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    std::string linear_damp_mode = "combine"; // "combine" adds to the project's; "replace"
    float linear_damp = 0.0F;
    std::string angular_damp_mode = "combine";
    float angular_damp = 0.0F;
    Vec3 constant_force;
    Vec3 constant_torque;
    bool lock_rotation = false;
    bool axis_lock_linear_x = false;
    bool axis_lock_linear_y = false;
    bool axis_lock_linear_z = false;
    bool axis_lock_angular_x = false;
    bool axis_lock_angular_y = false;
    bool axis_lock_angular_z = false;
    bool frozen = false;
    std::string frozen_mode = "static"; // "static" or "kinematic"
    bool continuous_cd = false;
    bool can_sleep = true;
    bool sleeping = false;
    bool report_contacts = false; // emit body_entered and body_exited
};
SLASH_COMPONENT(RigidBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                mass, inertia, center_of_mass_mode, center_of_mass, gravity_scale, linear_velocity,
                angular_velocity, linear_damp_mode, linear_damp, angular_damp_mode, angular_damp,
                constant_force, constant_torque, lock_rotation, axis_lock_linear_x,
                axis_lock_linear_y, axis_lock_linear_z, axis_lock_angular_x, axis_lock_angular_y,
                axis_lock_angular_z, frozen, frozen_mode, continuous_cd, can_sleep, sleeping,
                report_contacts)

// A body that gameplay code moves by setting its velocity: each tick the physics step runs
// move_and_slide, sliding it along what it hits, then writes its Transform3D, velocity and what it
// touches.
struct CharacterMover3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::string movement = "grounded"; // "grounded" (floors, walls, ceilings) or "floating"
    Vec3 up{0.0F, 1.0F, 0.0F};
    Vec3 velocity;
    int max_slides = 6;
    bool slide_on_ceiling = true;
    float wall_min_slide_angle = 0.261799F; // radians
    bool floor_stop_on_slope = true;
    bool floor_constant_speed = false;
    bool floor_block_on_wall = true;
    float floor_max_angle = 0.785398F; // radians from up_direction
    float floor_snap_length = 0.1F;
    std::string platform_on_leave = "add_velocity"; // or "add_upward_velocity", "do_nothing"
    std::uint32_t platform_floor_layers = 0xFFFFFFFFU;
    std::uint32_t platform_wall_layers = 0;
    float safe_margin = 0.001F; // meters
    // What the last move found.
    bool on_floor = false;
    bool on_wall = false;
    bool on_ceiling = false;
    Vec3 floor_normal;
    Vec3 wall_normal;
    Vec3 platform_velocity; // of the moving body it stands on
};
SLASH_COMPONENT(CharacterMover3D, collision_layer, collision_mask, movement, up, velocity,
                max_slides, slide_on_ceiling, wall_min_slide_angle, floor_stop_on_slope,
                floor_constant_speed, floor_block_on_wall, floor_max_angle, floor_snap_length,
                platform_on_leave, platform_floor_layers, platform_wall_layers, safe_margin,
                on_floor, on_wall, on_ceiling, floor_normal, wall_normal, platform_velocity)

// A region that reports bodies and areas entering and leaving its shapes, and whose space overrides
// change the gravity and damping of rigid bodies in it, as Zone2D's.
struct Zone3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    bool detects = true;    // report what enters
    bool detectable = true; // other areas see it
    int priority = 0;       // higher overrides first
    std::string gravity_mode = "disabled";
    bool gravity_point = false;                   // pull toward gravity_point_center
    float gravity_point_unit_distance = 0.0F;     // meters; above 0, weakens with distance squared
    Vec3 gravity_point_center{0.0F, -1.0F, 0.0F}; // in the area's space
    Vec3 gravity_direction{0.0F, -1.0F, 0.0F};
    float gravity = 9.8F; // meters per second squared
    std::string linear_damp_mode = "disabled";
    float linear_damp = 0.1F;
    std::string angular_damp_mode = "disabled";
    float angular_damp = 0.1F;
    // Wind that pushes on the faces of SoftBody3Ds in it: wind_force_magnitude along
    // wind_source_path's -Z from its origin, weakening by wind_attenuation_factor with distance.
    // With no source it blows nowhere.
    float wind_force_magnitude = 0.0F;
    float wind_attenuation_factor = 0.0F;
    entt::entity wind_source_path{entt::null};
    // What happens to SoundPlayer3D sounds in it: they play through audio_bus_name and send to
    // reverb_bus_name.
    bool bus_override = false;
    std::string audio_bus_name = "Master";
    bool reverb_bus_enabled = false;
    std::string reverb_bus_name = "Master";
    float reverb_bus_amount = 0.0F;
    float reverb_bus_uniformity = 0.0F;
};
SLASH_COMPONENT(Zone3D, collision_layer, collision_mask, detects, detectable, priority,
                gravity_mode, gravity_point, gravity_point_unit_distance, gravity_point_center,
                gravity_direction, gravity, linear_damp_mode, linear_damp, angular_damp_mode,
                angular_damp, wind_force_magnitude, wind_attenuation_factor, wind_source_path,
                bus_override, audio_bus_name, reverb_bus_enabled, reverb_bus_name,
                reverb_bus_amount, reverb_bus_uniformity)

// 3D joints: body_a and body_b name two bodies, and a missing one is the world. The joint is made
// at the entity's Transform3D, after its parents', once both bodies exist, and stays there when a
// parent carries the entity away; changing the entity's own Transform3D or bodies makes it again.
// Parameters the physics ignores (bias, softness, relaxation and the like) are left out.

// Pins two bodies together at a point, letting them turn every way.
struct PinJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;

    friend bool operator==(const PinJoint3D&, const PinJoint3D&) = default;
};
SLASH_COMPONENT(PinJoint3D, body_a, body_b, exclude_nodes_from_collision)

// Lets two bodies turn about the entity's z axis only, as a door's hinge.
struct HingeJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    bool angular_limit_enabled = false;
    float angular_limit_upper = 1.5707964F;  // radians
    float angular_limit_lower = -1.5707964F; // radians
    bool motor_enabled = false;
    float motor_target_velocity = 1.0F; // radians per second
    float motor_max_impulse = 1.0F;     // per tick

    friend bool operator==(const HingeJoint3D&, const HingeJoint3D&) = default;
};
SLASH_COMPONENT(HingeJoint3D, body_a, body_b, exclude_nodes_from_collision, angular_limit_enabled,
                angular_limit_upper, angular_limit_lower, motor_enabled, motor_target_velocity,
                motor_max_impulse)

// Lets two bodies slide along the entity's x axis only.
struct SlideJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    float linear_limit_upper = 1.0F;  // meters
    float linear_limit_lower = -1.0F; // meters

    friend bool operator==(const SlideJoint3D&, const SlideJoint3D&) = default;
};
SLASH_COMPONENT(SlideJoint3D, body_a, body_b, exclude_nodes_from_collision, linear_limit_upper,
                linear_limit_lower)

// Lets two bodies swing in a cone about the entity's x axis and twist about it, as a shoulder.
struct ConeJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    float swing_span = 0.7853982F;                // radians
    float twist_span = std::numbers::pi_v<float>; // radians

    friend bool operator==(const ConeJoint3D&, const ConeJoint3D&) = default;
};
SLASH_COMPONENT(ConeJoint3D, body_a, body_b, exclude_nodes_from_collision, swing_span, twist_span)

// One axis of a SixAxisJoint3D along which the bodies move.
struct Joint3DLinearAxis {
    bool limit_enabled = true;
    float limit_upper = 0.0F; // meters
    float limit_lower = 0.0F; // meters
    bool motor_enabled = false;
    float motor_target_velocity = 0.0F; // meters per second
    float motor_force_limit = 0.0F;     // newtons
    bool spring_enabled = false;
    float spring_stiffness = 0.01F;
    float spring_damping = 0.01F;
    float spring_equilibrium_point = 0.0F; // meters

    friend bool operator==(const Joint3DLinearAxis&, const Joint3DLinearAxis&) = default;
};
SLASH_REFLECT(Joint3DLinearAxis, limit_enabled, limit_upper, limit_lower, motor_enabled,
              motor_target_velocity, motor_force_limit, spring_enabled, spring_stiffness,
              spring_damping, spring_equilibrium_point)

// One axis of a SixAxisJoint3D about which the bodies turn.
struct Joint3DAngularAxis {
    bool limit_enabled = true;
    float limit_upper = 0.0F; // radians
    float limit_lower = 0.0F; // radians
    bool motor_enabled = false;
    float motor_target_velocity = 0.0F; // radians per second
    float motor_force_limit = 300.0F;   // newton-meters
    bool spring_enabled = false;
    float spring_stiffness = 0.0F;
    float spring_damping = 0.0F;
    float spring_equilibrium_point = 0.0F; // radians

    friend bool operator==(const Joint3DAngularAxis&, const Joint3DAngularAxis&) = default;
};
SLASH_REFLECT(Joint3DAngularAxis, limit_enabled, limit_upper, limit_lower, motor_enabled,
              motor_target_velocity, motor_force_limit, spring_enabled, spring_stiffness,
              spring_damping, spring_equilibrium_point)

// Limits, drives or springs each of the six ways two bodies move apart, along and about the
// entity's axes. By default every axis is locked.
struct SixAxisJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    Joint3DLinearAxis linear_x;
    Joint3DLinearAxis linear_y;
    Joint3DLinearAxis linear_z;
    Joint3DAngularAxis angular_x;
    Joint3DAngularAxis angular_y;
    Joint3DAngularAxis angular_z;

    friend bool operator==(const SixAxisJoint3D&, const SixAxisJoint3D&) = default;
};
SLASH_COMPONENT(SixAxisJoint3D, body_a, body_b, exclude_nodes_from_collision, linear_x, linear_y,
                linear_z, angular_x, angular_y, angular_z)

// A car: the RigidBody3D on the same entity rolls on the Wheel3D entities right under it. Its
// engine force, brake and steering go to its wheels when they change. It is a rigid body of 40
// kilograms.
struct WheeledBody3D {
    float engine_force = 0.0F; // newtons, to the wheels used as traction
    float brake = 0.0F;        // to every wheel
    float steering = 0.0F;     // radians, to the wheels used as steering; positive turns left
};
SLASH_COMPONENT(WheeledBody3D, engine_force, brake, steering)

// A wheel of the WheeledBody3D its entity is right under: a ray cast down its y axis is its
// suspension, and its x axis is its axle. The physics step rolls, steers and lifts it from where it
// is mounted, writing its Transform3D, and writes what it found.
struct Wheel3D {
    float engine_force = 0.0F; // newtons
    float brake = 0.0F;
    float steering = 0.0F; // radians
    bool use_as_traction = false;
    bool use_as_steering = false;
    float wheel_roll_influence = 0.1F;
    float wheel_radius = 0.5F;       // meters
    float wheel_rest_length = 0.15F; // meters
    float wheel_friction_slip = 10.5F;
    float suspension_travel = 0.2F; // meters
    float suspension_stiffness = 5.88F;
    float suspension_max_force = 6000.0F; // newtons
    float damping_compression = 0.83F;
    float damping_relaxation = 0.88F;
    // What the last step found.
    bool in_contact = false;
    Vec3 contact_point;
    Vec3 contact_normal;
    entt::entity contact_body{entt::null};
    float suspension_length = 0.0F; // meters
    float rotation = 0.0F;          // radians it has rolled
    float rpm = 0.0F;
    float skid_info = 0.0F; // 1 grips, toward 0 skids
};
SLASH_COMPONENT(Wheel3D, engine_force, brake, steering, use_as_traction, use_as_steering,
                wheel_roll_influence, wheel_radius, wheel_rest_length, wheel_friction_slip,
                suspension_travel, suspension_stiffness, suspension_max_force, damping_compression,
                damping_relaxation, in_contact, contact_point, contact_normal, contact_body,
                suspension_length, rotation, rpm, skid_info)

// The ragdoll of a model: a skeleton modifier on the entity that draws the model or on one of its
// Transform3D children, whose SimulatedBone3D children are bodies for the model's bones. While it
// simulates, physics moves the bones it names (and those under them, or every bone when it names
// none) and they pose the model; the other bones' bodies follow the model's pose as kinematic
// bodies, while it is active.
struct BoneSimulation3D {
    bool active = true;
    float influence = 1.0F; // how far simulated bones replace the pose, 0 to 1
    // Set to start or stop the simulation.
    bool simulating = false;
    std::vector<std::string> simulated_bones;       // with the bones under them; empty for all
    std::vector<entt::entity> collision_exceptions; // bodies its bones never collide with

    friend bool operator==(const BoneSimulation3D&, const BoneSimulation3D&) = default;
};
SLASH_COMPONENT(BoneSimulation3D, active, influence, simulating, simulated_bones,
                collision_exceptions)

// One axis of a SimulatedBone3D's "6dof" joint, along and about which the bodies move.
struct PhysicalBone3DAxis {
    bool linear_limit_enabled = true;
    float linear_limit_upper = 0.0F; // meters
    float linear_limit_lower = 0.0F; // meters
    bool linear_spring_enabled = false;
    float linear_spring_stiffness = 0.0F;
    float linear_spring_damping = 0.0F;
    float linear_equilibrium_point = 0.0F; // meters
    bool angular_limit_enabled = true;
    float angular_limit_upper = 0.0F; // radians
    float angular_limit_lower = 0.0F; // radians
    bool angular_spring_enabled = false;
    float angular_spring_stiffness = 0.0F;
    float angular_spring_damping = 0.0F;
    float angular_equilibrium_point = 0.0F; // radians

    friend bool operator==(const PhysicalBone3DAxis&, const PhysicalBone3DAxis&) = default;
};
SLASH_REFLECT(PhysicalBone3DAxis, linear_limit_enabled, linear_limit_upper, linear_limit_lower,
              linear_spring_enabled, linear_spring_stiffness, linear_spring_damping,
              linear_equilibrium_point, angular_limit_enabled, angular_limit_upper,
              angular_limit_lower, angular_spring_enabled, angular_spring_stiffness,
              angular_spring_damping, angular_equilibrium_point)

// The muscle of a SimulatedBone3D, SlashEngine's own after Unreal's physical animation drives and
// PuppetMaster's pins: while the body simulates, it turns toward where the animated pose puts it
// (in its parent bone's body, pushing the parent back, or in the world) and is pinned to that
// place in the world, as springs that take effect as acceleration, so a body's mass doesn't
// change how it moves.
struct PhysicalBoneDrive {
    std::string space = "off";              // "off", "local" or "world"
    float orientation_strength = 0.0F;      // per second squared
    float angular_velocity_strength = 0.0F; // per second
    float position_strength = 0.0F;         // the pin, per second squared
    float velocity_strength = 0.0F;         // the pin's damping, per second
    float max_angular_acceleration = 0.0F;  // radians a second squared; 0 no limit
    float max_linear_acceleration = 0.0F;   // meters a second squared; 0 no limit

    friend bool operator==(const PhysicalBoneDrive&, const PhysicalBoneDrive&) = default;
};
SLASH_REFLECT(PhysicalBoneDrive, space, orientation_strength, angular_velocity_strength,
              position_strength, velocity_strength, max_angular_acceleration,
              max_linear_acceleration)

// A body for one bone of a model: a Transform3D child of a BoneSimulation3D's entity, shaped by its
// Collider3D or those of entities under it, placed at the bone times body_offset. Its joint holds
// it to the body of the nearest bone above its own that has one, at its bone's origin. The physics
// step writes its Transform3D (top_level while it simulates) and velocities, and the
// skeleton_modifiers system its Transform3D while it follows the pose. Joint parameters the physics
// ignores are left out.
struct SimulatedBone3D {
    std::string bone_name;
    Vec3 body_offset_position;       // where the body is in the bone's space
    Vec3 body_offset_rotation;       // radians, as Transform3D's
    std::string joint_type = "none"; // "none", "pin", "cone", "hinge", "slider" or "6dof"
    Vec3 joint_rotation;             // the joint's axes in the body's space, radians
    float swing_span = 0.7853982F;   // cone, radians
    float twist_span = std::numbers::pi_v<float>; // cone, radians
    bool angular_limit_enabled = false;           // hinge
    float angular_limit_upper = 1.5707964F;       // hinge, radians
    float angular_limit_lower = -1.5707964F;      // hinge, radians
    float linear_limit_upper = 1.0F;              // slider, meters
    float linear_limit_lower = -1.0F;             // slider, meters
    PhysicalBone3DAxis x;                         // 6dof
    PhysicalBone3DAxis y;                         // 6dof
    PhysicalBone3DAxis z;                         // 6dof
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float mass = 1.0F;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material; // a .physics_material.json file; its values win
    float gravity_scale = 1.0F;
    std::string linear_damp_mode = "combine"; // "combine" adds to the project's; "replace"
    float linear_damp = 0.0F;
    std::string angular_damp_mode = "combine";
    float angular_damp = 0.0F;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    bool can_sleep = true;
    PhysicalBoneDrive drive;

    friend bool operator==(const SimulatedBone3D&, const SimulatedBone3D&) = default;
};
SLASH_COMPONENT(SimulatedBone3D, bone_name, body_offset_position, body_offset_rotation, joint_type,
                joint_rotation, swing_span, twist_span, angular_limit_enabled, angular_limit_upper,
                angular_limit_lower, linear_limit_upper, linear_limit_lower, x, y, z,
                collision_layer, collision_mask, mass, friction, bounce, physics_material,
                gravity_scale, linear_damp_mode, linear_damp, angular_damp_mode, angular_damp,
                linear_velocity, angular_velocity, can_sleep, drive)

// A character's or creature's own ragdoll from a .ragdoll.json profile, SlashEngine's own after
// Unreal's physics assets and Physical Animation component, on the entity whose Model3D
// draws the model: the ragdoll system keeps a BoneSimulation3D on it and a SimulatedBone3D
// child (made as "<id>_<bone>") for each bone the profile names, set as the profile and
// overrides say. Its state is "animated" (the bodies follow the animation, so cloth, hair and
// hits find them), "active" (the bodies simulate and their muscles drive them toward the
// animation), "limp" (they simulate with no muscles) or "getting_up" (the animation takes over
// again). Hits weaken muscles and can knock it down; a fall or a knockdown makes it limp, and once
// it lies still it gets up into rest_state.
struct Ragdoll3D {
    std::string profile;                 // project path of a .ragdoll.json file
    json::Value overrides;               // a merge patch over the profile for this one
    std::string state = "animated";      // "animated", "active", "limp" or "getting_up"
    std::string rest_state = "animated"; // what getting up and hit reactions end in
    float strength = 1.0F;               // a multiplier on every muscle
    // Kept as it plays: how much strength hits took from each bone (0 to 1), seconds a hit
    // reaction has left, seconds the bodies have lain still and seconds into getting up.
    std::map<std::string, float> weakness;
    float reaction = 0.0F;
    float still = 0.0F;
    float rising = 0.0F;

    friend bool operator==(const Ragdoll3D&, const Ragdoll3D&) = default;
};
SLASH_COMPONENT(Ragdoll3D, profile, overrides, state, rest_state, strength, weakness, reaction,
                still, rising)

// A 2D character's or creature's own ragdoll from a .ragdoll.json profile (in pixels), on the
// root of a cut-out character's Transform2D tree: each profile bone is an entity under it, which
// the ragdoll system makes a RigidBody2D with a Collider2D joined to the bone above by a
// PinJoint2D ("<bone>_joint"). The same states, hits and getting up as Ragdoll3D's.
struct Ragdoll2D {
    std::string profile;                 // project path of a .ragdoll.json file
    json::Value overrides;               // a merge patch over the profile for this one
    std::string state = "animated";      // "animated", "active", "limp" or "getting_up"
    std::string rest_state = "animated"; // what getting up and hit reactions end in
    float strength = 1.0F;               // a multiplier on every muscle
    std::map<std::string, float> weakness;
    float reaction = 0.0F;
    float still = 0.0F;
    float rising = 0.0F;

    friend bool operator==(const Ragdoll2D&, const Ragdoll2D&) = default;
};
SLASH_COMPONENT(Ragdoll2D, profile, overrides, state, rest_state, strength, weakness, reaction,
                still, rising)

// A cut-out character's cloth, as Unreal's Chaos Cloth on a 2D sheet: a grid of columns by rows
// points hanging down its entity's y from offset, size pixels across and down, drawn with texture
// over it. Its entity's global transform carries the points along, each free to move up to its
// share of max_distance from where the transform puts it ("uniform" all of it; "gradient" from 0
// where the sheet is farthest back along gradient to 1 where it is farthest along it, so a cape's
// top row is held and its hem swings). Points with no share are held exactly. Edges, bends and
// tethers to the held points keep its shape; it is pushed out of the 2D bodies its mask meets and
// feels gravity, PhysicsField2Ds and WindSource2Ds' wind.
struct Cloth2D {
    std::string texture; // project path of an image drawn over the sheet; "" draws it in color
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};        // multiplies the texture, as a modulate
    Vec2 size{48.0F, 96.0F};                   // pixels across and down
    Vec2 offset;                               // where its top edge's middle is, in its space
    int columns = 4;                           // points across, 2 to 64
    int rows = 8;                              // points down, 2 to 64
    float max_distance = 48.0F;                // pixels, at a share of 1
    std::string max_distance_map = "gradient"; // "uniform" or "gradient"
    Vec2 gradient{0.0F, 1.0F};                 // in its own space: down by default
    float stiffness = 0.9F;                    // 0 to 1: how hard edges keep their length
    float bend_stiffness = 0.2F;       // 0 to 1: how hard it keeps from folding and shearing
    bool long_range_attachment = true; // tethers points to the held ones nearest
    float total_mass = 1.0F;           // kilograms, shared by the free points
    float gravity_scale = 1.0F;
    float damping_coefficient = 0.5F;
    float drag_coefficient = 0.0F; // how hard WindSource2Ds' wind carries it, 0 to 1
    int simulation_precision = 5;  // small steps per tick
    std::uint32_t collision_mask = 1;
    float point_radius = 2.0F; // pixels each point keeps from what it collides with
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit"; // "inherit", "linear" or "nearest"
    // How many times its length an edge stretches before it tears; 0 never.
    float tear_stretch = 0.0F;
    // The edges torn, by number (world::cloth_grid_2d's order), lowest first.
    std::vector<int> torn;

    friend bool operator==(const Cloth2D&, const Cloth2D&) = default;
};
SLASH_COMPONENT(Cloth2D, texture, color, size, offset, columns, rows, max_distance,
                max_distance_map, gradient, stiffness, bend_stiffness, long_range_attachment,
                total_mass, gravity_scale, damping_coefficient, drag_coefficient,
                simulation_precision, collision_mask, point_radius, sort_order, sort_order_relative,
                visible, light_layers, filter, tear_stretch, torn)

// Hair grown along a line in its entity's space, for sprites and Skeleton2D bones: groom names a
// 2D .groom.json file. Its guide strands are carried by the entity's global transform and
// stepped by 2D physics; the rest follow them.
struct Hair2D {
    std::string groom;                                        // a 2D .groom.json file
    std::vector<Vec2> root_line{{-8.0F, 0.0F}, {8.0F, 0.0F}}; // where roots grow, in its space
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};                        // multiplies the strands' colors
    bool simulate = true;
    bool collide = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit"; // "inherit", "linear" or "nearest"

    friend bool operator==(const Hair2D&, const Hair2D&) = default;
};
SLASH_COMPONENT(Hair2D, groom, root_line, tint, simulate, collide, sort_order, sort_order_relative,
                visible, light_layers, filter)

// A filled polygon: polygon's points in the entity's space after offset, filled with color times
// vertex_colors (one per point, else white), or, when polygons lists index lists into polygon, each
// of those in turn, later ones over earlier ones. A texture samples at uv (one per point, in
// pixels) or else at the points themselves.
// One bone a Polygon2D's points follow, with a weight for each point (missing ones are 0).
struct BoneWeights2D {
    entt::entity bone{entt::null};
    std::vector<float> weights;

    friend bool operator==(const BoneWeights2D&, const BoneWeights2D&) = default;
};
SLASH_REFLECT(BoneWeights2D, bone, weights)

struct Polygon2D {
    std::vector<Vec2> polygon;
    std::vector<std::vector<int>> polygons;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    std::vector<Vec4> vertex_colors;
    Vec2 offset;
    std::string texture;
    std::vector<Vec2> uv;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit"; // "inherit", "linear" or "nearest"
    // Skinning (slash/world/skeleton2d.hpp): each point moves with the bones of this Skeleton2D
    // that weigh it, by how far each has moved from its rest, blended by weight.
    entt::entity skeleton{entt::null};
    std::vector<BoneWeights2D> bone_weights;

    friend bool operator==(const Polygon2D&, const Polygon2D&) = default;
};
SLASH_COMPONENT(Polygon2D, polygon, polygons, color, vertex_colors, offset, texture, uv, tint,
                sort_order, sort_order_relative, visible, light_layers, filter, skeleton,
                bone_weights)

// The root of a 2D skeleton: the Bone2D entities in its Transform2D tree are its bones, and
// Polygon2Ds whose skeleton is this entity bend with them (slash/world/skeleton2d.hpp).
struct Skeleton2D {
    // Draws its polygons as they were weighted, leaving out how the bones have moved.
    bool show_rest_only = false;

    friend bool operator==(const Skeleton2D&, const Skeleton2D&) = default;
};
SLASH_COMPONENT(Skeleton2D, show_rest_only)

// One bone of a Skeleton2D, anywhere in its Transform2D tree: its Transform2D is its pose, and
// rest_* the Transform2D it had when polygons were weighted to it (in the same parent's space).
// A point weighted to it moves by the way from its rest to its pose.
struct Bone2D {
    Vec2 rest_position;
    float rest_rotation = 0.0F; // radians, clockwise
    Vec2 rest_scale{1.0F, 1.0F};
    // Pixels along its x axis, for weighting points to it; 0 reaches to its first child bone (16
    // pixels with none).
    float length = 0.0F;

    friend bool operator==(const Bone2D&, const Bone2D&) = default;
};
SLASH_COMPONENT(Bone2D, rest_position, rest_rotation, rest_scale, length)

// A 2D character from a .character.json recipe (slash/world/character.hpp): the character_2d
// system keeps its cut-out's bones as children, <id>_<bone>, each a Transform2D and a Polygon2D,
// pixels_per_meter big, facing right or (flip_h) left. While set, look_at turns its eye toward an
// entity, jaw_open opens its jaw (0 to 1) and hand_front and hand_back pose its hands ("open",
// "relaxed", "grip", "fist" or "point"); left unset, animations pose them.
struct Character2D {
    std::string recipe;
    float pixels_per_meter = 100.0F;
    bool flip_h = false;
    entt::entity look_at{entt::null};
    float jaw_open = 0.0F;
    std::string hand_front;
    std::string hand_back;
    std::map<std::string, float> expressions; // ARKit's expression shapes by name, 0 to 1

    friend bool operator==(const Character2D&, const Character2D&) = default;
};
SLASH_COMPONENT(Character2D, recipe, pixels_per_meter, flip_h, look_at, jaw_open, hand_front,
                hand_back, expressions)

// A character's muscles simulated as flesh, after Unreal's Chaos Flesh (slash/world/flesh.hpp):
// on the .character.json model its entity's Model3D draws, its muscles bulge as they
// shorten or are activated and jiggle as it moves, and its skin follows them. The same fields
// as Flesh2D.
struct Flesh3D {
    bool enabled = true;
    float stiffness = 0.5F;               // 0 soft to 1 firm
    float damping = 0.5F;                 // 0 to 1: how soon jiggling stops
    float jiggle = 0.5F;                  // 0 held tight to 1 loose
    float activation = 0.0F;              // added to every muscle's, 0 to 1
    bool automatic = true;                // muscles activate as their joints bend them shorter
    std::map<std::string, float> muscles; // activations by a muscle's name, kind or group
    int substeps = 4;

    friend bool operator==(const Flesh3D&, const Flesh3D&) = default;
};
SLASH_COMPONENT(Flesh3D, enabled, stiffness, damping, jiggle, activation, automatic, muscles,
                substeps)

// A Character2D's muscles simulated as flesh, as Flesh3D's, moving its cut-out's points; view
// shows its muscles or its skeleton over the body.
struct Flesh2D {
    bool enabled = true;
    float stiffness = 0.5F;
    float damping = 0.5F;
    float jiggle = 0.5F;
    float activation = 0.0F;
    bool automatic = true;
    std::map<std::string, float> muscles;
    int substeps = 4;
    std::string view = "skin"; // "skin", "muscles" or "skeleton"

    friend bool operator==(const Flesh2D&, const Flesh2D&) = default;
};
SLASH_COMPONENT(Flesh2D, enabled, stiffness, damping, jiggle, activation, automatic, muscles,
                substeps, view)

// What an animal is doing and has learned, which the fauna system keeps (slash/npc/fauna.hpp):
// its mode ("idle", "grazing", "wandering", "fleeing", "hunting", "attacking", "following",
// "ridden" or "caught"), what it flees, hunts, attacks or follows, the person it is tamed by and
// the one riding it, how often it has been fed and how hungry it is. Places are in its world's
// units (meters in 3D, pixels in 2D).
struct CreatureMind {
    std::string mode = "idle";
    entt::entity target{entt::null};
    entt::entity owner{entt::null};
    entt::entity rider{entt::null};
    int fed = 0;
    float hunger = 0.0F;
    float timer = 0.0F; // seconds left of a pause or until it may attack again
    bool homed = false; // home is set: where it was first seen, unless placed with one
    Vec3 home;
    Vec3 goal; // where it is wandering to
    Vec3 velocity;
    Vec3 steer;        // ridden: where its rider steers it, each axis -1 to 1
    float gait = 0.0F; // its walk cycle's phase, 0 to 1

    friend bool operator==(const CreatureMind&, const CreatureMind&) = default;
};
SLASH_REFLECT(CreatureMind, mode, target, owner, rider, fed, hunger, timer, homed, home, goal,
              velocity, steer, gait)

// An animal in 3D, behaving as its .creature.json recipe says. Its Model3D draws the
// recipe and its Animator plays the recipe's animations, which the fauna system picks by
// what it is doing; it moves its Transform3D, or a CharacterMover3D's velocity when it has one.
struct Creature3D {
    std::string recipe;
    bool enabled = true;
    json::Value motion; // a merge patch over the recipe's motion block, for this one
    CreatureMind mind;

    friend bool operator==(const Creature3D&, const Creature3D&) = default;
};
SLASH_COMPONENT(Creature3D, recipe, enabled, motion, mind)

// An animal in 2D, seen from the side: the character_2d system keeps its cut-out as children
// <id>_<bone> with Polygon2Ds, which the fauna system poses as it walks, runs, flies or swims.
struct Creature2D {
    std::string recipe;
    float pixels_per_meter = 100.0F;
    bool flip_h = false;
    bool enabled = true;
    json::Value motion; // a merge patch over the recipe's motion block, for this one
    CreatureMind mind;

    friend bool operator==(const Creature2D&, const Creature2D&) = default;
};
SLASH_COMPONENT(Creature2D, recipe, pixels_per_meter, flip_h, enabled, motion, mind)

// What drives a vehicle this tick, as slash/world/vehicle.hpp's DriveInput: throttle from -1
// (reverse) to 1, brake and handbrake from 0 to 1, steer from -1 (right) to 1 (left) and, for
// aircraft, pitch from -1 (nose down) to 1 (up). Its driver, gameplay code or vehicle.control
// sets it.
struct VehicleControls {
    float throttle = 0.0F;
    float brake = 0.0F;
    float handbrake = 0.0F;
    float steer = 0.0F;
    float pitch = 0.0F;

    friend bool operator==(const VehicleControls&, const VehicleControls&) = default;
};
SLASH_REFLECT(VehicleControls, throttle, brake, handbrake, steer, pitch)

// The drivetrain's state, which the vehicles system keeps: the gear (-1 reverse, 0 neutral, 1
// up), the engine's rpm, seconds left of a shift, the steered wheels' angle (radians) and the
// speed forward (meters a second).
struct VehicleDrive {
    int gear = 1;
    float rpm = 0.0F;
    float shift_timer = 0.0F;
    float steer = 0.0F;
    float speed = 0.0F;

    friend bool operator==(const VehicleDrive&, const VehicleDrive&) = default;
};
SLASH_REFLECT(VehicleDrive, gear, rpm, shift_timer, steer, speed)

// A vehicle in 3D from a .vehicle.json recipe (slash/world/vehicle.hpp), on a RigidBody3D whose
// Model3D draws the recipe: the vehicles system gives the body the recipe's mass, center
// of mass and (rolling kinds) a WheeledBody3D with a wheel child <id>_wheel_<n> per wheel, then
// drives it from controls each tick, floats boats and flies aircraft. Who sits in it has a
// VehicleRider naming it; the driver's seat drives.
struct Vehicle3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides; // a merge patch over the recipe's physics, damage and design
    VehicleControls controls;
    VehicleDrive drive;

    friend bool operator==(const Vehicle3D&, const Vehicle3D&) = default;
};
SLASH_COMPONENT(Vehicle3D, recipe, enabled, overrides, controls, drive)

// A vehicle in 2D, seen from the side with its nose toward +x (or -x with flip_h), on a
// RigidBody2D: the vehicles system gives it a collision box and Polygon2D pieces as children
// <id>_<piece>, and each wheel a RigidBody2D child <id>_wheel_<n> on a TrackJoint2D and a
// SpringJoint2D, pixels_per_meter big, and drives the wheels from controls.
struct Vehicle2D {
    std::string recipe;
    float pixels_per_meter = 50.0F;
    bool flip_h = false;
    bool enabled = true;
    json::Value overrides;
    VehicleControls controls;
    VehicleDrive drive;

    friend bool operator==(const Vehicle2D&, const Vehicle2D&) = default;
};
SLASH_COMPONENT(Vehicle2D, recipe, pixels_per_meter, flip_h, enabled, overrides, controls, drive)

// Someone sitting in a Vehicle3D's or Vehicle2D's seat, which the vehicles systems carry with
// it: their collision layer and mask are 0 while they ride, and come back from here when they get
// out (physics3d::exit_vehicle, physics2d::exit_vehicle or vehicle.control).
struct VehicleRider {
    entt::entity vehicle{entt::null};
    std::string seat;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;

    friend bool operator==(const VehicleRider&, const VehicleRider&) = default;
};
SLASH_COMPONENT(VehicleRider, vehicle, seat, collision_layer, collision_mask)

// The instances painted of one 2D foliage type: type names a .foliage.json file whose space is
// "2d" and instances holds four numbers each, x, y, rotation (radians) and scale, a negative
// scale mirroring it, in the Foliage2D's space.
struct FoliageGroup2D {
    std::string type;
    std::vector<float> instances;

    friend bool operator==(const FoliageGroup2D&, const FoliageGroup2D&) = default;
};
SLASH_REFLECT(FoliageGroup2D, type, instances)

// Painted 2D plants and rocks: each group's instances draw their type's texture standing on its
// origin, bend in the wind, part for characters and block them as the type says.
struct Foliage2D {
    std::vector<FoliageGroup2D> groups;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit"; // "inherit", "linear" or "nearest"

    friend bool operator==(const Foliage2D&, const Foliage2D&) = default;
};
SLASH_COMPONENT(Foliage2D, groups, tint, collision_layer, collision_mask, sort_order,
                sort_order_relative, visible, light_layers, filter)

// A point of a SoftBody3D's mesh held in place: with an attachment, it follows the attachment's
// Transform3D at offset in its space; without, it stays where it is.
struct SoftBodyPin {
    int point = 0; // the mesh vertex's index
    entt::entity attachment{entt::null};
    Vec3 offset;

    friend bool operator==(const SoftBodyPin&, const SoftBodyPin&) = default;
};
SLASH_REFLECT(SoftBodyPin, point, attachment, offset)

// Makes the mesh its entity draws a soft body: its vertices are points that gravity and collisions
// move and its edges springs between them, as cloth, or a ball when pressure_coefficient pushes its
// closed mesh out. The mesh is one of the entity's primitive mesh components; the physics step
// keeps the points in world space, where the mesh draws, and the entity's Transform3D (without its
// scale) only places the points when the body is made and moves them all when it changes. Areas
// don't see soft bodies.
struct SoftBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    entt::entity parent_collision_ignore{entt::null}; // a body it never collides with
    int simulation_precision = 5;                     // iterations per step
    float total_mass = 1.0F;                          // kilograms, shared by the points
    float linear_stiffness = 0.5F;                    // 0 to 1
    float shrinking_factor = 0.0F;                    // shortens each edge by this share
    float pressure_coefficient = 0.0F;
    float damping_coefficient = 0.01F;
    float drag_coefficient = 0.0F; // how hard WindSource3Ds' wind pushes its faces
    bool ray_pickable = true;
    std::vector<SoftBodyPin> pinned_points;
    // How many times its length an edge stretches before the faces along it tear; 0 never.
    float tear_stretch = 0.0F;
    // The mesh's triangles torn away, by number in its index order, lowest first.
    std::vector<int> torn;

    friend bool operator==(const SoftBody3D&, const SoftBody3D&) = default;
};
SLASH_COMPONENT(SoftBody3D, collision_layer, collision_mask, parent_collision_ignore,
                simulation_precision, total_mass, linear_stiffness, shrinking_factor,
                pressure_coefficient, damping_coefficient, drag_coefficient, ray_pickable,
                pinned_points, tear_stretch, torn)

// Simulates part of the model its entity's Model3D draws as cloth on its skin, as Unreal's Chaos
// Cloth: the surfaces drawn with the material named section become a Jolt soft body whose points
// the model's skin (its skeleton as animated, or its nodes) carries along, each free to move up to
// its share of max_distance from where the skin puts it and kept out of a backstop sphere behind
// it, as Chaos's painted max distance and backstop maps. The map gives each point its share:
// "uniform" all of it, "gradient" from 0 where the section is farthest back along gradient to 1
// where it is farthest along it (a cape's top to its hem), and "vertex_color" a channel of the
// vertices' colors, as an artist painted it. A point with no share is skinned exactly. It collides
// with the bodies its mask meets, a character's PhysicalBone3Ds included, and feels gravity, fields
// and WindSource3Ds' wind.
struct Cloth3D {
    std::string section;                       // the material's name; "" for every surface
    float max_distance = 0.1F;                 // meters, at a share of 1
    std::string max_distance_map = "gradient"; // "uniform", "gradient" or "vertex_color"
    Vec3 gradient{0.0F, -1.0F, 0.0F};          // in the model's space, at rest
    std::string vertex_color_channel = "r";    // "r", "g", "b" or "a"
    float backstop_distance = 0.0F;            // meters behind the skin the sphere starts
    float backstop_radius = 0.0F;              // meters; 0 for no backstop
    float stiffness = 0.9F;                    // 0 to 1: how hard edges keep their length
    float bend_stiffness = 0.2F;               // 0 to 1: how hard it keeps its folds
    bool long_range_attachment = true;         // tethers points to the skinned ones nearest
    float total_mass = 1.0F;                   // kilograms, shared by the free points
    float gravity_scale = 1.0F;
    float damping_coefficient = 0.01F;
    float drag_coefficient = 0.0F; // how hard WindSource3Ds' wind pushes its faces
    int simulation_precision = 5;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    // How many times its length an edge stretches before the faces along it tear; 0 never.
    float tear_stretch = 0.0F;
    // The section's triangles torn away, by number in its surfaces' index order, lowest first.
    std::vector<int> torn;

    friend bool operator==(const Cloth3D&, const Cloth3D&) = default;
};
SLASH_COMPONENT(Cloth3D, section, max_distance, max_distance_map, gradient, vertex_color_channel,
                backstop_distance, backstop_radius, stiffness, bend_stiffness,
                long_range_attachment, total_mass, gravity_scale, damping_coefficient,
                drag_coefficient, simulation_precision, collision_layer, collision_mask,
                tear_stretch, torn)

// Hair or fur grown over the model its entity's Model3D draws, as Unreal's Groom
// component: groom names a .groom.json file saying how its strands grow, draw and move. A few
// guide strands follow the model's skin and are stepped by 3D physics; the rest are drawn
// following them.
struct Hair3D {
    std::string groom;   // a .groom.json file
    std::string section; // the model's material it grows on; "" every surface
    bool visible = true;
    bool simulate = true;           // off keeps the groomed shape on the skin
    bool collide = true;            // with its body's spheres, capsules and boxes
    std::string cast_shadow = "on"; // "off", "on", "double_sided" or "shadows_only"

    friend bool operator==(const Hair3D&, const Hair3D&) = default;
};
SLASH_COMPONENT(Hair3D, groom, section, visible, simulate, collide, cast_shadow)

// A dent pushed into a Destructible3D's mesh, in the mesh's space: the surface within radius of
// at goes in along direction, depth at the middle and smoothly less to nothing at the edge.
struct MeshDent {
    Vec3 at;
    Vec3 direction{0.0F, 0.0F, -1.0F};
    float radius = 0.25F;
    float depth = 0.0F;

    friend bool operator==(const MeshDent&, const MeshDent&) = default;
};
SLASH_REFLECT(MeshDent, at, direction, radius, depth)

// What a hole or blast took out of a Destructible3D's mesh, in the mesh's space: everything
// within radius of the line from `from` to `to`, a sphere where they are the same.
struct MeshCarve {
    Vec3 from;
    Vec3 to;
    float radius = 0.1F;

    friend bool operator==(const MeshCarve&, const MeshCarve&) = default;
};
SLASH_REFLECT(MeshCarve, from, to, radius)

// One cut of a fracture (slash/world/damage.hpp's fracture_sites): cells grown around points
// a pattern places in the bounds of what is cut, and which of its pieces is meant (a piece's
// own cut, or the one a later cut cuts again).
struct FractureCut {
    // "voronoi" (points anywhere), "impact" (fine near at, coarse away), "radial" (rings and
    // spokes around at, as glass), "splinters" (long along the longest axis, as wood), "slices"
    // (slabs across it) or "clusters" (chunks of small cells, as stone crumbles)
    std::string pattern = "voronoi";
    int cells = 8;
    std::uint32_t seed = 0;
    Vec3 at;           // where it was hit, in the mesh's space (2D: the body's, in pixels)
    float fine = 0.0F; // how far from at the fine pieces reach; 0: a quarter of the size
    int index = 0;     // which of its pieces
    // What damage did to what it cut before it was cut, in the mesh's space.
    std::vector<MeshDent> dents;
    std::vector<MeshCarve> carves;

    friend bool operator==(const FractureCut&, const FractureCut&) = default;
};
SLASH_REFLECT(FractureCut, pattern, cells, seed, at, fine, index, dents, carves)

// A piece of a broken body joined to another, as Chaos's connection graph: what it shares with
// it holds until the load through it is more than its profile's strength times area.
struct FractureLink {
    std::string piece; // the other piece's ID
    float area = 0.0F; // square meters of the face they share (2D: pixels of the edge)

    friend bool operator==(const FractureLink&, const FractureLink&) = default;
};
SLASH_REFLECT(FractureLink, piece, area)

// Breaks a body into pieces, as Unreal's geometry collections: the mesh its entity's Model3D draws
// is cut into cells, and when its health runs out (an impact, damage.apply, a strain field) or
// physics.break says so, the entity is replaced by a rigid body per piece (FracturePiece3D) moving
// as it moved. With a profile (a .damage.json file, slash/world/damage.hpp) it takes damage as its
// material does, changes its looks by its damage states, breaks where it was hit by its fracture
// pattern, breaks again into smaller pieces and, when connected, stands as linked pieces that fall
// when what holds them goes. Its entity is a StaticBody3D or a RigidBody3D.
struct Destructible3D {
    int pieces = 8;                // cells the mesh is cut into; empty ones are left out
    std::uint32_t seed = 0;        // picks the cells' points
    float damage_threshold = 0.0F; // kilogram-meters per second of one impact; 0: never by impact
    float mass = 1.0F;             // kilograms the pieces share when the entity isn't a RigidBody3D
    float debris_lifetime = 0.0F;  // seconds the pieces stay; 0 keeps them
    std::string profile;           // a .damage.json file; "" breaks as the fields above say
    json::Value overrides;         // a JSON Merge Patch over the profile
    float health = -1.0F;          // what is left; below 0: the profile's full health
    int state = 0;                 // the damage state it has reached (0: none)
    int level = 0;                 // how many times what it is a piece of has broken
    // What damage did to its mesh before it broke, oldest first; its pieces are cut from the
    // mesh as they leave it.
    std::vector<MeshDent> dents;
    std::vector<MeshCarve> carves;

    friend bool operator==(const Destructible3D&, const Destructible3D&) = default;
};
SLASH_COMPONENT(Destructible3D, pieces, seed, damage_threshold, mass, debris_lifetime, profile,
                overrides, health, state, level, dents, carves)

// One piece of a broken Destructible3D: the entity's Model3D draws only this cell of its
// mesh's fracture, and its Collider3D is the cell's hull.
struct FracturePiece3D {
    int pieces = 8; // the Destructible3D's pieces and seed, which made the cells
    std::uint32_t seed = 0;
    int index = 0;         // which cell
    float lifetime = 0.0F; // seconds before it goes; 0 keeps it
    // The cuts that made it, first to last, each naming the piece the next one cut (the last
    // names this one); empty: one voronoi cut of pieces cells by seed, piece index.
    std::vector<FractureCut> cuts;
    std::string group;               // the body it broke from, whose linked pieces stand together
    std::vector<FractureLink> links; // the pieces it is joined to, while it stands
    bool anchored = false;           // held in place, as the ground holds what stands on it

    friend bool operator==(const FracturePiece3D&, const FracturePiece3D&) = default;
};
SLASH_COMPONENT(FracturePiece3D, pieces, seed, index, lifetime, cuts, group, links, anchored)

// Breaks a 2D body into pieces, as Destructible3D does in 3D: its outline (a PolygonCollider2D,
// else its Collider2D, else its Sprite2D's rectangle) is cut into cells, and each piece is
// a RigidBody2D with a PolygonCollider2D and a Polygon2D drawing that part of its texture
// (FracturePiece2D). Its entity is a StaticBody2D or a RigidBody2D.
struct Destructible2D {
    int pieces = 8;
    std::uint32_t seed = 0;
    float damage_threshold = 0.0F; // kilogram-pixels per second of one impact; 0: never by impact
    float mass = 1.0F;             // kilograms the pieces share when the entity isn't a RigidBody2D
    float debris_lifetime = 0.0F;
    std::string profile; // a .damage.json file
    json::Value overrides;
    float health = -1.0F;
    int state = 0;
    int level = 0;

    friend bool operator==(const Destructible2D&, const Destructible2D&) = default;
};
SLASH_COMPONENT(Destructible2D, pieces, seed, damage_threshold, mass, debris_lifetime, profile,
                overrides, health, state, level)

// One piece of a broken Destructible2D: its PolygonCollider2D and Polygon2D hold its outline.
struct FracturePiece2D {
    float lifetime = 0.0F;
    std::string group;
    std::vector<FractureLink> links;
    bool anchored = false;

    friend bool operator==(const FracturePiece2D&, const FracturePiece2D&) = default;
};
SLASH_COMPONENT(FracturePiece2D, lifetime, group, links, anchored)

// Something a hit, a break, a death or a wreck left, made from a .damage.json profile's effects:
// debris or dust (a one-shot Emitter3D or Emitter2D), a decal (a Decal or a Sprite2D)
// or a sound (an SoundPlayer3D or SoundPlayer2D). It goes when its lifetime runs out.
struct DamageEffect {
    float lifetime = 0.0F; // seconds left; 0 keeps it
    std::string body;      // the body it came from

    friend bool operator==(const DamageEffect&, const DamageEffect&) = default;
};
SLASH_COMPONENT(DamageEffect, lifetime, body)

// A visual effect playing a .vfx.json recipe at the entity's Transform3D, after Unreal's Niagara
// components. The "vfx" system makes each layer an entity "<id>_<layer>" under it while the layer
// plays. Under a model, with a BoneSocket3D, it follows a bone or an attachment point.
struct VisualEffect3D {
    std::string recipe;     // a .vfx.json file
    json::Value parameters; // values for the recipe's parameters by name, over its defaults
    bool playing = true;
    float time = 0.0F; // seconds into the effect, which the system moves on while it plays
    float speed_scale = 1.0F;
    float lod_bias = 1.0F;       // the camera's distance is divided by this before picking detail
    int seed = 0;                // added to its particles' seeds
    bool free_on_finish = false; // destroyed when it has finished, as a one-shot

    friend bool operator==(const VisualEffect3D&, const VisualEffect3D&) = default;
};
SLASH_COMPONENT(VisualEffect3D, recipe, parameters, playing, time, speed_scale, lod_bias, seed,
                free_on_finish)

// A visual effect playing a .vfx.json recipe made for 2D at the entity's Transform2D: the same
// as VisualEffect3D, in pixels.
struct VisualEffect2D {
    std::string recipe;
    json::Value parameters;
    bool playing = true;
    float time = 0.0F;
    float speed_scale = 1.0F;
    float lod_bias = 1.0F;
    int seed = 0;
    bool free_on_finish = false;

    friend bool operator==(const VisualEffect2D&, const VisualEffect2D&) = default;
};
SLASH_COMPONENT(VisualEffect2D, recipe, parameters, playing, time, speed_scale, lod_bias, seed,
                free_on_finish)

// A layer of a playing visual effect: which effect and layer it is, the cycle of a looping one,
// and, once its time is over, how long it lingers for its particles to finish.
struct VfxPart {
    std::string effect;
    std::string layer;
    int cycle = 0;
    float linger = -1.0F; // seconds left once over; below 0 while it plays

    friend bool operator==(const VfxPart&, const VfxPart&) = default;
};
SLASH_COMPONENT(VfxPart, effect, layer, cycle, linger)

// Shakes the current camera while enabled, as a camera shake in Unreal: by strength (meters at a
// Camera3D's h_offset and v_offset, pixels at a Camera2D's offset) at frequency, weaker with the
// camera's distance out to radius (0 reaches everywhere). Shakes add up. Smooth noise of whole
// numbers moves it, so it repeats everywhere.
struct CameraShake {
    float strength = 0.1F;
    float frequency = 12.0F; // shakes a second
    float radius = 0.0F;
    bool enabled = true;

    friend bool operator==(const CameraShake&, const CameraShake&) = default;
};
SLASH_COMPONENT(CameraShake, strength, frequency, radius, enabled)

// Bends what the screen shows round a place, as the distortion of Unreal's Niagara effects: the
// picture under radius moves by up to strength pixels, as heat shimmer ("heat", waves that rise at
// speed), a ring that spreads ("shockwave", at progress of the radius, width wide), rings that run
// out ("ripple") or a bulging lens ("lens", or pulled in with a negative strength). The world and
// the canvases below it bend; the world's controls and the canvases above don't. Smooth noise of
// whole numbers moves heat, so it repeats everywhere.
struct ScreenDistortion {
    std::string mode = "heat"; // "heat", "shockwave", "ripple" or "lens"
    float radius = 1.0F;       // meters in 3D, pixels of its canvas in 2D
    float strength = 6.0F;     // the most the picture moves, in screen pixels
    float progress = 0.5F;     // shockwave: where its ring is, as a share of radius
    float width = 0.25F;       // shockwave: the ring's width, as a share of radius
    float frequency = 3.0F;    // heat and ripple: waves across the radius
    float speed = 1.0F;        // heat and ripple: waves a second
    bool enabled = true;

    friend bool operator==(const ScreenDistortion&, const ScreenDistortion&) = default;
};
SLASH_REFLECT(ScreenDistortion, mode, radius, strength, progress, width, frequency, speed, enabled)

// A ScreenDistortion at the entity's Transform3D, its radius in meters seen by the current
// Camera3D.
struct ScreenDistortion3D : ScreenDistortion {
    friend bool operator==(const ScreenDistortion3D&, const ScreenDistortion3D&) = default;
};
SLASH_COMPONENT(ScreenDistortion3D, mode, radius, strength, progress, width, frequency, speed,
                enabled)

// A ScreenDistortion at the entity's Transform2D, its radius in its canvas's pixels.
struct ScreenDistortion2D : ScreenDistortion {
    ScreenDistortion2D() { radius = 48.0F; }
    friend bool operator==(const ScreenDistortion2D&, const ScreenDistortion2D&) = default;
};
SLASH_COMPONENT(ScreenDistortion2D, mode, radius, strength, progress, width, frequency, speed,
                enabled)

// A body of fluid from a .fluid.json recipe (slash/world/fluid.hpp): liquid or gas particles
// in the world, stepped by the fluids system with no grid. fill_size fills a box centered on
// the entity once; bounds_size, when not zero, is a box at the entity they stay in.
struct Fluid3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides; // a merge patch over the recipe
    Vec3 fill_size;
    Vec3 fill_velocity;
    Vec3 bounds_size;
    bool visible = true;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const Fluid3D&, const Fluid3D&) = default;
};
SLASH_COMPONENT(Fluid3D, recipe, enabled, overrides, fill_size, fill_velocity, bounds_size, visible,
                layers, cast_shadow)

// A fluid seen from the side in 2D, in pixels with y down.
struct Fluid2D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
    Vec2 fill_size;
    Vec2 fill_velocity;
    Vec2 bounds_size;
    bool visible = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int light_layers = 1;

    friend bool operator==(const Fluid2D&, const Fluid2D&) = default;
};
SLASH_COMPONENT(Fluid2D, recipe, enabled, overrides, fill_size, fill_velocity, bounds_size, visible,
                sort_order, sort_order_relative, tint, light_layers)

// A body of grains from a .grains.json recipe (slash/world/grains.hpp): sand, mud, snow, rubble
// or flesh as glued grains, stepped by the grains system. shape ("box" or "sphere") fills
// fill_size (a sphere fill_size.x across) centered on the entity once; bounds_size, when not
// zero, is a box at the entity they stay in. Dormant and attached grains hold to their place on
// attach_to's entity, or on this one when it is empty.
struct Grains3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides; // a merge patch over the recipe
    std::string shape = "box";
    Vec3 fill_size;
    Vec3 fill_velocity;
    Vec3 bounds_size;
    std::string attach_to;
    std::string model; // shape "model": the model whose volume it fills
    bool visible = true;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const Grains3D&, const Grains3D&) = default;
};
SLASH_COMPONENT(Grains3D, recipe, enabled, overrides, shape, fill_size, fill_velocity, bounds_size,
                attach_to, model, visible, layers, cast_shadow)

// Grains seen from the side in 2D, in pixels with y down.
struct Grains2D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
    std::string shape = "box";
    Vec2 fill_size;
    Vec2 fill_velocity;
    Vec2 bounds_size;
    std::string attach_to;
    std::vector<Vec2> polygon; // shape "polygon": the outline it fills, in pixels
    bool visible = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int light_layers = 1;

    friend bool operator==(const Grains2D&, const Grains2D&) = default;
};
SLASH_COMPONENT(Grains2D, recipe, enabled, overrides, shape, fill_size, fill_velocity, bounds_size,
                attach_to, polygon, visible, sort_order, sort_order_relative, tint, light_layers)

// Wakes the grains of the Grains3D named by grains (every one when empty) inside a sphere of
// radius, or a box of size, at the entity, each tick it is enabled: to phase ("attached" or
// "free"), pushed away from its middle at push. Moving one sweeps a wall into rubble.
struct GrainsActivator3D {
    std::string grains;
    std::string shape = "sphere";
    real_t radius = 0.5F;
    Vec3 size{1.0F, 1.0F, 1.0F};
    std::string phase = "free";
    float push = 0.0F;
    bool enabled = true;

    friend bool operator==(const GrainsActivator3D&, const GrainsActivator3D&) = default;
};
SLASH_COMPONENT(GrainsActivator3D, grains, shape, radius, size, phase, push, enabled)

// The same for Grains2D, in pixels.
struct GrainsActivator2D {
    std::string grains;
    std::string shape = "sphere";
    real_t radius = 32.0F;
    Vec2 size{64.0F, 64.0F};
    std::string phase = "free";
    float push = 0.0F;
    bool enabled = true;

    friend bool operator==(const GrainsActivator2D&, const GrainsActivator2D&) = default;
};
SLASH_COMPONENT(GrainsActivator2D, grains, shape, radius, size, phase, push, enabled)

// Pours particles into the fluid entity named by fluid (with none, the Fluid on the entity or
// the nearest above it) at rate a second, from a disc of radius at the entity, along direction
// (in its space) at speed plus inherit_velocity of the entity's own velocity, spread up to
// spread radians; gases start at temperature with smoke and fuel.
struct FluidEmitter {
    std::string fluid;
    float rate = 200.0F;
    float speed = 2.0F;
    float spread = 0.1F;
    float radius = 0.05F;
    float temperature = 20.0F;
    float smoke = 0.0F;
    float fuel = 0.0F;
    bool enabled = true;
    float inherit_velocity = 1.0F;

    friend bool operator==(const FluidEmitter&, const FluidEmitter&) = default;
};
SLASH_REFLECT(FluidEmitter, fluid, rate, speed, spread, radius, temperature, smoke, fuel, enabled,
              inherit_velocity)

struct FluidEmitter3D : FluidEmitter {
    Vec3 direction{0.0F, -1.0F, 0.0F};

    friend bool operator==(const FluidEmitter3D&, const FluidEmitter3D&) = default;
};
SLASH_COMPONENT(FluidEmitter3D, fluid, rate, speed, spread, radius, temperature, smoke, fuel,
                enabled, inherit_velocity, direction)

struct FluidEmitter2D : FluidEmitter {
    Vec2 direction{0.0F, 1.0F};
    FluidEmitter2D() {
        speed = 120.0F;
        radius = 4.0F;
    }

    friend bool operator==(const FluidEmitter2D&, const FluidEmitter2D&) = default;
};
SLASH_COMPONENT(FluidEmitter2D, fluid, rate, speed, spread, radius, temperature, smoke, fuel,
                enabled, inherit_velocity, direction)

// Drains the fluid entity named by fluid (every fluid when empty) of the particles in a box of
// size at the entity.
struct FluidSink3D {
    std::string fluid;
    Vec3 size{1.0F, 1.0F, 1.0F};
    bool enabled = true;

    friend bool operator==(const FluidSink3D&, const FluidSink3D&) = default;
};
SLASH_COMPONENT(FluidSink3D, fluid, size, enabled)

struct FluidSink2D {
    std::string fluid;
    Vec2 size{32.0F, 32.0F};
    bool enabled = true;

    friend bool operator==(const FluidSink2D&, const FluidSink2D&) = default;
};
SLASH_COMPONENT(FluidSink2D, fluid, size, enabled)

// A lake, ocean or river from a .water.json recipe (slash/world/water.hpp): a surface of
// Gerstner waves at the entity's Transform3D, at rest on its x-z plane, size wide (x, z; an
// ocean's size bounds only where its shore is measured, its surface drawing round the camera),
// or a river width wide along the Spline3D entity path names. Bodies float and drift in it.
struct Water3D {
    std::string recipe;
    json::Value overrides; // a merge patch over the recipe
    Vec2 size{20.0F, 20.0F};
    std::string path;
    float width = 4.0F;
    bool visible = true;
    std::uint32_t layers = 1;

    friend bool operator==(const Water3D&, const Water3D&) = default;
};
SLASH_COMPONENT(Water3D, recipe, overrides, size, path, width, visible, layers)

// Water seen from the side in 2D: width pixels across centered on the entity, its surface at
// rest at the entity's y and depth pixels deep below it.
struct Water2D {
    std::string recipe;
    json::Value overrides;
    float width = 640.0F;
    float depth = 200.0F;
    bool visible = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int light_layers = 1;

    friend bool operator==(const Water2D&, const Water2D&) = default;
};
SLASH_COMPONENT(Water2D, recipe, overrides, width, depth, visible, sort_order, sort_order_relative,
                tint, light_layers)

// A value each particle of a simulation carries, as Niagara's particle attributes: an Expression
// over the particle (age, life, lifetime, speed, x, y, z, vx, vy, vz, neighbors, collided,
// index, random, time and the attributes before it), worked out when the particle starts or,
// with every_tick, each tick. "size" scales the particle, "alpha" fades it and "kill" above 0.5
// ends it.
struct ParticleAttribute {
    std::string name;
    std::string value; // an Expression, without the "="
    bool every_tick = false;

    friend bool operator==(const ParticleAttribute&, const ParticleAttribute&) = default;
};
SLASH_REFLECT(ParticleAttribute, name, value, every_tick)

// What a simulation does when something happens to a particle, as Niagara's event handlers: on
// "collision", "death" or "location" (being in the region, a box in 3D or a rect in 2D, in the
// world), it starts count particles (each at chance) in the CPU particles emitter named by
// spawn, where the particle is, with inherit_velocity of its velocity and a push of speed in
// any direction, ends the particle with kill and, with a name, emits a "particle_event" world
// event (at most 8 an emitter a tick).
struct ParticleEventRule {
    std::string on = "death";
    std::string spawn;
    std::string name;
    Vec3 region_position;
    Vec3 region_size;
    int count = 1;
    float chance = 1.0F;
    float inherit_velocity = 0.0F;
    float speed = 0.0F;
    bool kill = false;

    friend bool operator==(const ParticleEventRule&, const ParticleEventRule&) = default;
};
SLASH_REFLECT(ParticleEventRule, on, spawn, name, region_position, region_size, count, chance,
              inherit_velocity, speed, kill)

// Simulation stages over a CPU particles emitter on the same entity, after Unreal's Niagara: the
// particles flock by their neighbors (found by sorting them along a Morton curve, no grid), swirl
// in curl noise, slow by drag, keep between speed limits, collide with the scene, carry attributes
// and start other particles by events. The same stages run in 2D and 3D.
struct ParticleSimulation {
    std::string collide = "none";
    std::string response = "bounce";
    std::vector<ParticleAttribute> attributes;
    std::vector<ParticleEventRule> events;
    float neighbor_radius = 0.0F; // 0: no neighbor stage
    float separation = 0.0F;
    float cohesion = 0.0F;
    float alignment = 0.0F;
    float min_speed = 0.0F;
    float max_speed = 0.0F; // 0: no limit
    float drag = 0.0F;
    float curl_strength = 0.0F;
    float curl_scale = 1.0F;
    float curl_speed = 0.0F;
    float collision_radius = 0.05F;
    float bounce = 0.3F;
    float friction = 0.2F;
    float depth_thickness = 0.5F;
    float attractors = 0.0F; // 3D: how much GPUParticlesAttractor3Ds push the particles
    int max_neighbors = 16;
    bool enabled = true;

    friend bool operator==(const ParticleSimulation&, const ParticleSimulation&) = default;
};

// Simulation stages over the entity's Emitter3D, in meters: it collides with
// GPUParticlesCollision3Ds ("colliders"), with what the current Camera3D sees ("depth") or both.
// Beside a GpuEmitter3D, its neighbor, curl noise, drag and speed stages run on the device after
// each step (scene3d::gpu_stages); attributes, events and collide are the CPU stages' alone.
struct ParticleSimulation3D : ParticleSimulation {
    friend bool operator==(const ParticleSimulation3D&, const ParticleSimulation3D&) = default;
};
SLASH_COMPONENT(ParticleSimulation3D, enabled, neighbor_radius, max_neighbors, separation, cohesion,
                alignment, min_speed, max_speed, drag, curl_strength, curl_scale, curl_speed,
                attractors, collide, response, collision_radius, bounce, friction, depth_thickness,
                attributes, events)

// Simulation stages over the entity's Emitter2D, in pixels: it collides with
// LightOccluder2Ds and tile occluders with sdf_collision ("occluders").
struct ParticleSimulation2D : ParticleSimulation {
    ParticleSimulation2D() {
        collision_radius = 2.0F;
        curl_scale = 64.0F;
    }

    friend bool operator==(const ParticleSimulation2D&, const ParticleSimulation2D&) = default;
};
SLASH_COMPONENT(ParticleSimulation2D, enabled, neighbor_radius, max_neighbors, separation, cohesion,
                alignment, min_speed, max_speed, drag, curl_strength, curl_scale, curl_speed,
                collide, response, collision_radius, bounce, friction, attributes, events)

// A part of a large world kept in a scene file of its own, loaded while a StreamingSource3D is near
// it and unloaded when they have all gone, as Unreal's World Partition streams its cells. The
// scene's root becomes the entity "<id>_scene", placed under this one.
struct StreamedScene3D {
    std::string scene;           // a .scene.json file that names its root
    Vec3 size;                   // the box it covers in the world's axes, centered on the entity
    float load_radius = 100.0F;  // meters from a source to the box at which it loads
    float unload_margin = 10.0F; // and how much farther the sources must go before it unloads
};
SLASH_COMPONENT(StreamedScene3D, scene, size, load_radius, unload_margin)

// Where the world is streamed in around: a player or camera, as Unreal's streaming sources.
struct StreamingSource3D {
    bool enabled = true;
};
SLASH_COMPONENT(StreamingSource3D, enabled)

// Wind, after Unreal's WindDirectionalSource: it blows along its entity's -Z, or out from its
// entity with point_wind, at strength meters a second, with gusts that sweep along with it and
// turbulence across it. world::WindField sums every enabled source; spatial shaders read the wind
// as WIND, soft bodies feel it by their drag_coefficient and 3D particles by their wind_influence.
struct WindSource3D {
    bool enabled = true;
    bool point_wind = false;      // blows out from the entity, dying away at radius
    float strength = 5.0F;        // meters per second
    float min_gust_amount = 0.1F; // share of strength the gusts add at least
    float max_gust_amount = 0.4F; // and at most
    float gust_frequency = 0.25F; // gusts a second passing a point
    float turbulence = 0.1F;      // share of strength that wanders across the wind
    float radius = 10.0F;         // meters; point_wind only

    friend bool operator==(const WindSource3D&, const WindSource3D&) = default;
};
SLASH_COMPONENT(WindSource3D, enabled, strength, min_gust_amount, max_gust_amount, gust_frequency,
                turbulence, point_wind, radius)

// WindSource3D's wind in a 2D world: it blows along its entity's global x axis (the way its
// rotation points), or out from it with point_wind, in pixels a second. world::WindField2D sums
// every enabled source; canvas shaders read it as WIND and 2D particles by their wind_influence.
struct WindSource2D {
    bool enabled = true;
    bool point_wind = false;
    float strength = 320.0F; // pixels per second
    float min_gust_amount = 0.1F;
    float max_gust_amount = 0.4F;
    float gust_frequency = 0.25F;
    float turbulence = 0.1F;
    float radius = 640.0F; // pixels; point_wind only

    friend bool operator==(const WindSource2D&, const WindSource2D&) = default;
};
SLASH_COMPONENT(WindSource2D, enabled, strength, min_gust_amount, max_gust_amount, gust_frequency,
                turbulence, point_wind, radius)

// A field that acts on every body and particle in its reach at once, as Unreal's Chaos Fields:
// pushes and sets velocities, shakes with noise, breaks Destructible3Ds by strain, holds bodies
// still, puts them to sleep or removes them. It reaches what its shape holds, around its entity's
// global transform, weakened toward the edge by its falloff, and acts on bodies in the layers its
// collision_mask names. world::PhysicsFields3D samples it.
struct PhysicsField3D {
    bool enabled = true;
    // "radial_force", "directional_force", "radial_velocity", "directional_velocity",
    // "noise_force", "strain", "anchor", "kill" or "sleep"
    std::string type = "radial_force";
    // Newtons for forces, meters per second for velocities, kilogram-meters per second of
    // impact for strain and the speed below which bodies sleep for sleep
    float magnitude = 10.0F;
    std::string shape = "sphere";   // "sphere", "box", "plane" (below its xz plane) or "everywhere"
    float radius = 5.0F;            // meters: a sphere's, and how far a plane's falloff reaches
    Vec3 size{10.0F, 10.0F, 10.0F}; // a box's, in the entity's space
    std::string falloff = "none";   // "none", "linear" or "squared", toward the shape's edge
    std::uint32_t collision_mask = 0xFFFFFFFFU;
    float noise_frequency = 2.0F; // noise_force: times a second its push turns
    bool particles = true;        // forces also push Emitter3D

    friend bool operator==(const PhysicsField3D&, const PhysicsField3D&) = default;
};
SLASH_COMPONENT(PhysicsField3D, enabled, type, magnitude, shape, radius, size, falloff,
                collision_mask, noise_frequency, particles)

// PhysicsField3D in a 2D world: directional types act along its entity's global x axis, sizes
// are pixels, forces kilogram-pixels per second squared and velocities pixels per second. 2D has
// no destruction yet, so strain does nothing.
struct PhysicsField2D {
    bool enabled = true;
    std::string type = "radial_force";
    float magnitude = 640.0F;
    std::string shape =
        "sphere"; // "sphere" (a circle), "box", "plane" (below its x axis) or "everywhere"
    float radius = 320.0F;
    Vec2 size{640.0F, 640.0F};
    std::string falloff = "none";
    std::uint32_t collision_mask = 0xFFFFFFFFU;
    float noise_frequency = 2.0F;
    bool particles = true; // forces also push Emitter2D

    friend bool operator==(const PhysicsField2D&, const PhysicsField2D&) = default;
};
SLASH_COMPONENT(PhysicsField2D, enabled, type, magnitude, shape, radius, size, falloff,
                collision_mask, noise_frequency, particles)

// ---- Navigation (engine/navigation): regions of navigation mesh, links between
// places and agents that follow paths over them, on one 2D and one 3D map per world.

// Places a .navmesh2d.json navigation polygon on the 2D map at the entity's Transform2D. Regions
// join where their edges meet or come within the map's edge_connection_margin.
struct NavArea2D {
    std::string navmesh; // a .navmesh2d.json file
    bool enabled = true;
    bool use_edge_connections = true; // join edges near other regions' edges
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;  // added to a path that enters it from another region
    float travel_cost = 1.0F; // what each unit of distance in it costs

    friend bool operator==(const NavArea2D&, const NavArea2D&) = default;
};
SLASH_COMPONENT(NavArea2D, navmesh, enabled, use_edge_connections, navigation_layers, enter_cost,
                travel_cost)

// Places a .navmesh.json navigation mesh on the 3D map at the entity's Transform3D.
struct NavArea3D {
    std::string navmesh; // a .navmesh.json file
    bool enabled = true;
    bool use_edge_connections = true;
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavArea3D&, const NavArea3D&) = default;
};
SLASH_COMPONENT(NavArea3D, navmesh, enabled, use_edge_connections, navigation_layers, enter_cost,
                travel_cost)

// A way between two places on the 2D map that the regions don't join, such as a jump or a ladder:
// start_position and end_position are in the entity's Transform2D space, and each end joins the
// closest region polygon within the map's link_connection_radius.
struct NavLink2D {
    bool enabled = true;
    bool bidirectional = true; // false: only from start to end
    std::uint32_t navigation_layers = 1;
    Vec2 start_position;
    Vec2 end_position;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavLink2D&, const NavLink2D&) = default;
};
SLASH_COMPONENT(NavLink2D, enabled, bidirectional, navigation_layers, start_position, end_position,
                enter_cost, travel_cost)

// The same on the 3D map.
struct NavLink3D {
    bool enabled = true;
    bool bidirectional = true;
    std::uint32_t navigation_layers = 1;
    Vec3 start_position;
    Vec3 end_position;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavLink3D&, const NavLink3D&) = default;
};
SLASH_COMPONENT(NavLink3D, enabled, bidirectional, navigation_layers, start_position, end_position,
                enter_cost, travel_cost)

// Finds a path on the 2D map from the entity's Transform2D to target_position and follows its
// progress. Setting target_position asks for a path; gameplay code
// moves the entity toward navigation::next_path_position and the agent emits path_changed,
// waypoint_reached, link_reached, target_reached and navigation_finished events as it goes. It
// moves nothing itself.
// With avoidance_enabled, each tick the navigation system turns velocity, the velocity gameplay
// code wants it to move at, into a safe velocity that keeps it clear of other agents and of
// obstacles, with RVO2, and emits it as velocity_computed (also
// navigation::safe_velocity_2d). velocity counts only while the agent follows a path.
struct NavAgent2D {
    Vec2 target_position;
    Vec2 velocity;
    float path_desired_distance = 20.0F;   // how near a waypoint counts as reaching it
    float target_desired_distance = 10.0F; // how near target_position counts as reaching it
    float path_max_distance = 100.0F;      // how far off the path before it is found again
    std::uint32_t navigation_layers = 1;
    std::string path_postprocessing = "corridorfunnel"; // "corridorfunnel", "edgecentered", "none"
    bool simplify_path = false;
    bool avoidance_enabled = false;
    float simplify_epsilon = 0.0F;
    float path_return_max_length = 0.0F;   // 0: no limit
    float path_return_max_radius = 0.0F;   // 0: no limit
    int path_search_max_polygons = 4096;   // 0: no limit
    float path_search_max_distance = 0.0F; // 0: no limit
    float radius = 10.0F;
    float neighbor_distance = 500.0F;    // how far it looks for other agents
    int max_neighbors = 10;              // how many of them it avoids at most
    float time_horizon_agents = 1.0F;    // how many seconds ahead it avoids other agents
    float time_horizon_obstacles = 0.0F; // and obstacles' outlines
    float max_speed = 100.0F;
    std::uint32_t avoidance_layers = 1; // the layers it is on, for others' avoidance_mask
    std::uint32_t avoidance_mask = 1;   // the layers of what it avoids
    float avoidance_priority = 1.0F;    // from 0 to 1: it leaves agents of higher ones alone

    friend bool operator==(const NavAgent2D&, const NavAgent2D&) = default;
};
SLASH_COMPONENT(NavAgent2D, target_position, path_desired_distance, target_desired_distance,
                path_max_distance, navigation_layers, path_postprocessing, simplify_path,
                simplify_epsilon, path_return_max_length, path_return_max_radius,
                path_search_max_polygons, path_search_max_distance, avoidance_enabled, velocity,
                radius, neighbor_distance, max_neighbors, time_horizon_agents,
                time_horizon_obstacles, max_speed, avoidance_layers, avoidance_mask,
                avoidance_priority)

// The same on the 3D map from the entity's Transform3D. Its avoidance is on the ground (x and z)
// unless use_3d_avoidance: there it is kept from what is below or above it by height, and with
// keep_y_velocity the safe velocity keeps velocity's y.
struct NavAgent3D {
    Vec3 target_position;
    Vec3 velocity;
    float path_desired_distance = 1.0F;
    float target_desired_distance = 1.0F;
    float path_height_offset = 0.0F; // how far the entity's origin is above the mesh
    float path_max_distance = 5.0F;
    std::uint32_t navigation_layers = 1;
    std::string path_postprocessing = "corridorfunnel";
    bool simplify_path = false;
    bool avoidance_enabled = false;
    bool use_3d_avoidance = false;
    bool keep_y_velocity = true;
    float simplify_epsilon = 0.0F;
    float path_return_max_length = 0.0F;
    float path_return_max_radius = 0.0F;
    int path_search_max_polygons = 4096;
    float path_search_max_distance = 0.0F;
    float height = 1.0F;
    float radius = 0.5F;
    float neighbor_distance = 50.0F;
    int max_neighbors = 10;
    float time_horizon_agents = 1.0F;
    float time_horizon_obstacles = 0.0F;
    float max_speed = 10.0F;
    std::uint32_t avoidance_layers = 1;
    std::uint32_t avoidance_mask = 1;
    float avoidance_priority = 1.0F;

    friend bool operator==(const NavAgent3D&, const NavAgent3D&) = default;
};
SLASH_COMPONENT(NavAgent3D, target_position, path_desired_distance, target_desired_distance,
                path_height_offset, path_max_distance, navigation_layers, path_postprocessing,
                simplify_path, simplify_epsilon, path_return_max_length, path_return_max_radius,
                path_search_max_polygons, path_search_max_distance, avoidance_enabled, velocity,
                height, radius, neighbor_distance, max_neighbors, time_horizon_agents,
                time_horizon_obstacles, max_speed, use_3d_avoidance, keep_y_velocity,
                avoidance_layers, avoidance_mask, avoidance_priority)

// Something agents keep clear of on the 2D map, at the entity's Transform2D: a circle of radius
// that moves at velocity, avoided as an agent that doesn't avoid back, and an outline of vertices
// that agents keep out of (or, wound the other way, in). With affect_navigation_mesh,
// navigation.bake also takes it out of the regions it is under: shrunk around by their
// agent_radius, or exactly as it is with carve_navigation_mesh.
struct NavObstacle2D {
    std::vector<Vec2> vertices;
    Vec2 velocity;
    float radius = 0.0F;
    std::uint32_t avoidance_layers = 1;
    bool avoidance_enabled = true;
    bool affect_navigation_mesh = false;
    bool carve_navigation_mesh = false;

    friend bool operator==(const NavObstacle2D&, const NavObstacle2D&) = default;
};
SLASH_COMPONENT(NavObstacle2D, radius, vertices, avoidance_enabled, velocity, avoidance_layers,
                affect_navigation_mesh, carve_navigation_mesh)

// The same on the 3D map. Its outline is on the ground: the vertices' y is not used, only the
// entity's turn about y counts, and it reaches height up from the entity. The circle is a sphere
// with use_3d_avoidance, for agents that use it too.
struct NavObstacle3D {
    std::vector<Vec3> vertices;
    Vec3 velocity;
    float radius = 0.0F;
    float height = 1.0F;
    std::uint32_t avoidance_layers = 1;
    bool avoidance_enabled = true;
    bool use_3d_avoidance = false;
    bool affect_navigation_mesh = false;
    bool carve_navigation_mesh = false;

    friend bool operator==(const NavObstacle3D&, const NavObstacle3D&) = default;
};
SLASH_COMPONENT(NavObstacle3D, radius, height, vertices, avoidance_enabled, velocity,
                avoidance_layers, use_3d_avoidance, affect_navigation_mesh, carve_navigation_mesh)

// An NPC that plans, as F.E.A.R.'s goal-oriented action planning: its .npc.json brain names
// facts, goals and actions, and the npc system picks the first goal by priority it can reach and
// runs the cheapest chain of actions to it (slash/npc/npc.hpp). facts holds the values that differ
// from the brain's defaults; goal, plan and the times are the system's, saved with the rest.
struct NpcAgent {
    std::string brain;                // project path of a .npc.json file
    std::map<std::string, int> facts; // fact values over the brain's defaults
    std::string goal;                 // the goal it is pursuing, or ""
    std::vector<std::string> plan;    // the actions left, the running one first
    float action_time = 0.0F;         // seconds the running action has run
    float think_interval = 0.5F;      // seconds between thinking again
    float think_in = 0.0F;            // seconds until it thinks again
    float speed = 2.0F;               // units a second a go_to action walks
    float arrive_distance = 0.5F;     // how near a go_to action's target counts as there
    int waypoint = 0;                 // the route point a follow_route walks to next
    entt::entity story = entt::null;  // whose QuestLog its story.<name> facts are; null: the first
    bool enabled = true;

    friend bool operator==(const NpcAgent&, const NpcAgent&) = default;
};
SLASH_COMPONENT(NpcAgent, brain, facts, goal, plan, action_time, think_interval, think_in, speed,
                arrive_distance, waypoint, story, enabled)

// Something a Perceiver senses now or remembers.
struct Perceived {
    entt::entity entity = entt::null; // what it sensed; null for a noise nothing made
    std::string sense = "sight";      // "sight" or "hearing"
    std::string group;                // the PerceptionSource's group, or the noise's
    Vec3 position;                    // where it was sensed last, (x, y, 0) in 2D
    float age = 0.0F;                 // seconds since it was last sensed; 0 while it is
    float strength = 1.0F;            // 1 for a sight, a noise's loudness

    friend bool operator==(const Perceived&, const Perceived&) = default;
};
SLASH_REFLECT(Perceived, entity, sense, group, position, age, strength)

// An NPC's senses, after Unreal's AI Perception: it sees PerceptionSources in front of it (-z in
// 3D, +x in 2D, turned with the entity) within its sight, unless a physics body is in the way, and
// hears noises within reach. What it senses, and remembers for memory seconds after, is in known;
// an NpcAgent's brain gets it as the facts sees and hears, and go_to "$seen" and "$heard" walk to
// it. The perception system emits perception_seen, perception_lost and perception_heard.
struct Perceiver {
    float sight_radius = 15.0F;      // how far it notices what it sees
    float lose_sight_radius = 18.0F; // how far it keeps seeing what it noticed
    float sight_angle = 60.0F;       // degrees either side of forward it sees
    float eye_height = 1.6F;         // in 3D, how far above its origin its eyes are
    bool line_of_sight = true;       // physics bodies in between hide what is behind them
    float hearing_range = 20.0F;     // how far it hears a noise of loudness 1
    float memory = 5.0F;             // seconds it remembers what it no longer senses
    std::vector<std::string> groups; // the groups it notices; empty for every group
    std::vector<Perceived> known;    // what it senses or remembers, most recent first
    bool enabled = true;

    friend bool operator==(const Perceiver&, const Perceiver&) = default;
};
SLASH_COMPONENT(Perceiver, sight_radius, lose_sight_radius, sight_angle, eye_height, line_of_sight,
                hearing_range, memory, groups, known, enabled)

// Something Perceivers can see, such as the player, and whose noises carry its group.
struct PerceptionSource {
    std::string group;   // such as "player" or "intruder"; Perceivers' groups pick by it
    bool visible = true; // false hides it from sight; its noises are still heard
    float height = 1.0F; // in 3D, how far above its origin perceivers look at it

    friend bool operator==(const PerceptionSource&, const PerceptionSource&) = default;
};
SLASH_COMPONENT(PerceptionSource, group, visible, height)

// Many lightweight agents walking at once, as Unreal's Mass: not entities, but numbers the crowds
// system moves, each agent walking to a goal (one of goals, or a random place in its box) along
// the navigation map's paths where there is one, keeping apart from those near it. Agents near
// the viewer move every tick; farther ones every 4th or 16th tick, and those past the cull
// distance aren't drawn. A ModelInstances3D on the entity draws one instance per agent shown.
// Places are in the entity's space.
struct Crowd3D {
    int count = 100;
    std::uint32_t seed = 0;
    Vec3 extents{10.0F, 0.0F, 10.0F}; // half sizes of the box they start and wander in
    std::vector<Vec3> goals;          // places they walk between; empty: random ones in the box
    float speed = 1.4F;               // meters a second
    float speed_variation = 0.2F;     // share each agent's speed differs, either way
    float radius = 0.3F;
    float separation = 1.0F; // how hard they steer apart; 0 not at all
    float arrive_distance = 0.5F;
    bool use_navigation = true; // walk the navigation map's paths, where there is one
    std::uint32_t navigation_layers = 1;
    Vec3 lod_distances{20.0F, 60.0F, 150.0F}; // near, far and cull distances from the viewer
    entt::entity viewer = entt::null;         // null: the current Camera3D
    // 11 numbers an agent: position x, y, z, velocity x, z, goal x, y, z, the next corner of its
    // path x, y, z. The system fills it.
    std::vector<float> agents;
    std::int64_t arrived = 0; // goals reached in all
    bool enabled = true;

    friend bool operator==(const Crowd3D&, const Crowd3D&) = default;
};
SLASH_COMPONENT(Crowd3D, count, seed, extents, goals, speed, speed_variation, radius, separation,
                arrive_distance, use_navigation, navigation_layers, lod_distances, viewer, agents,
                arrived, enabled)

// Where one quest of a QuestLog is.
struct QuestProgress {
    std::string state = "waiting";    // "waiting", "active", "succeeded" or "failed"
    std::string stage;                // the stage it is at; "" while it waits
    std::vector<std::string> reached; // the stages it has reached, in order, for the journal
    std::vector<std::string> done;    // the current stage's objectives met, by id

    friend bool operator==(const QuestProgress&, const QuestProgress&) = default;
};
SLASH_REFLECT(QuestProgress, state, stage, reached, done)

// The story's facts and the quests started, usually on the player: .quest.json questlines move
// on as its facts change, dialogue changes them, and NPC brains read and change them as
// story.<name> facts.
struct QuestLog {
    std::map<std::string, QuestProgress> quests; // by .quest.json path
    std::map<std::string, int> facts;            // the story's facts; missing ones are 0
    bool enabled = true;

    friend bool operator==(const QuestLog&, const QuestLog&) = default;
};
SLASH_COMPONENT(QuestLog, quests, facts, enabled)

// Where a conversation from a .dialogue.json file is, on the entity hearing it.
struct Conversation {
    std::string dialogue;              // the .dialogue.json file; "" when not talking
    std::string line;                  // the line being said
    entt::entity speaker = entt::null; // who says it: its NpcAgent's facts are self.<name>
    std::vector<std::string> said;     // the lines said so far, in order

    friend bool operator==(const Conversation&, const Conversation&) = default;
};
SLASH_COMPONENT(Conversation, dialogue, line, speaker, said)

// ---- Abilities (slash/npc/abilities.hpp).

// A gameplay effect working on an AbilitySystem: one with a duration or none (infinite) while it
// lasts, as the .abilities.json file it is from says.
struct ActiveEffect {
    std::string set;                  // the .abilities.json file it is from
    std::string effect;               // its name there
    float remaining = -1.0F;          // seconds it has left; below 0: until it is removed
    float period = 0.0F;              // seconds to its next tick, for a periodic effect
    int stacks = 1;                   // how many times it is applied, for a stacking one
    entt::entity source = entt::null; // who applied it

    friend bool operator==(const ActiveEffect&, const ActiveEffect&) = default;
};
SLASH_REFLECT(ActiveEffect, set, effect, remaining, period, stacks, source)

// Attributes, gameplay tags, effects and abilities, as Unreal's Gameplay Ability System: a
// .abilities.json file (set) names attributes such as health and mana, effects that change them
// at once, for a while or every period and grant tags, and abilities that cost attributes, cool
// down, need and are blocked by tags and apply effects to their user and target. base holds each
// attribute's base value; effects that last change what attributes reads on top of it.
struct AbilitySystem {
    std::string set;                         // the .abilities.json file
    std::vector<std::string> abilities;      // those it may use; empty: every one in the set
    std::map<std::string, float> base;       // base values by attribute; missing ones the set's
    std::vector<std::string> tags;           // tags it has of its own, such as "faction.goblin"
    std::vector<ActiveEffect> effects;       // the effects working on it, oldest first
    std::map<std::string, float> cooldowns;  // seconds each ability has left to cool down
    std::map<std::string, float> attributes; // each attribute's value now; set by the system
    std::vector<std::string> owned;          // its tags, effects' and emptied attributes' included
    std::string invalid;                     // why the set doesn't load, if it doesn't
    bool enabled = true;

    friend bool operator==(const AbilitySystem&, const AbilitySystem&) = default;
};
SLASH_COMPONENT(AbilitySystem, set, abilities, base, tags, effects, cooldowns, attributes, owned,
                invalid, enabled)

// ---- Particles.

// A color at a point of a gradient.
struct GradientPoint {
    float offset = 0.0F; // from 0 to 1
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const GradientPoint&, const GradientPoint&) = default;
};
SLASH_REFLECT(GradientPoint, offset, color)

// Emits and moves particles from the entity's Transform2D and draws them. Each particle takes a
// random value between a parameter's _min and _max when it is emitted, and the parameter's _curve,
// points [offset, value] over the particle's life from 0 to 1, multiplies it as it ages (no points:
// 1). Angles are in degrees. The particles themselves are not saved.
struct Emitter2D {
    // Fields are grouped by type so the struct packs tightly; SLASH_COMPONENT lists them in
    // groups.
    std::vector<Vec2> emission_points;
    std::vector<Vec2> emission_normals;
    std::vector<Vec4> emission_colors;
    std::vector<Vec2> angular_velocity_curve;
    std::vector<Vec2> orbit_velocity_curve;
    std::vector<Vec2> linear_accel_curve;
    std::vector<Vec2> radial_accel_curve;
    std::vector<Vec2> tangential_accel_curve;
    std::vector<Vec2> damping_curve;
    std::vector<Vec2> angle_curve;
    std::vector<Vec2> scale_amount_curve;
    std::vector<Vec2> hue_variation_curve;
    std::vector<Vec2> anim_speed_curve;
    std::vector<Vec2> anim_offset_curve;
    std::vector<GradientPoint> color_ramp;
    std::vector<GradientPoint> color_initial_ramp;
    std::string draw_order = "index"; // "index" or "lifetime"
    std::string texture;              // project path of a PNG, BMP or KTX2 file; "" draws pixels
    std::string filter = "inherit";
    std::string material;
    // "point", "sphere", "sphere_surface", "rectangle", "ring", "points" or "directed_points"
    std::string emission_shape = "point";
    std::map<std::string, json::Value> material_params;
    int amount = 8;
    int seed = 0;
    int columns = 1; // the texture's frames
    int rows = 1;
    int sort_order = 0;
    bool sort_order_relative = true; // as Sprite2D's
    int light_layers = 1;
    float lifetime = 1.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float lifetime_randomness = 0.0F;
    float emission_sphere_radius = 1.0F;
    float emission_ring_radius = 1.0F;
    float emission_ring_inner_radius = 0.0F;
    float spread = 45.0F;
    float initial_velocity_min = 0.0F;
    float initial_velocity_max = 0.0F;
    float angular_velocity_min = 0.0F;
    float angular_velocity_max = 0.0F;
    float orbit_velocity_min = 0.0F;
    float orbit_velocity_max = 0.0F;
    float linear_accel_min = 0.0F;
    float linear_accel_max = 0.0F;
    float radial_accel_min = 0.0F;
    float radial_accel_max = 0.0F;
    float tangential_accel_min = 0.0F;
    float tangential_accel_max = 0.0F;
    float damping_min = 0.0F;
    float damping_max = 0.0F;
    float angle_min = 0.0F;
    float angle_max = 0.0F;
    float scale_amount_min = 1.0F;
    float scale_amount_max = 1.0F;
    float hue_variation_min = 0.0F;
    float hue_variation_max = 0.0F;
    float anim_speed_min = 0.0F;
    float anim_speed_max = 0.0F;
    float anim_offset_min = 0.0F;
    float anim_offset_max = 0.0F;
    Vec2 emission_rect_extents{1.0F, 1.0F};
    Vec2 direction{1.0F, 0.0F};
    Vec2 gravity{0.0F, 980.0F};
    float wind_influence = 0.0F; // per second: pushes particles by the wind times this
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    bool emitting = true;
    bool one_shot = false;
    bool local_space = false;
    bool anim_loop = false;
    bool visible = true;
    bool particle_flag_align_y = false;

    friend bool operator==(const Emitter2D&, const Emitter2D&) = default;
};
SLASH_COMPONENT(Emitter2D, emitting, amount, lifetime, one_shot, preprocess, speed_scale, burst,
                randomness, lifetime_randomness, seed, local_space, draw_order, texture, filter,
                columns, rows, anim_loop, sort_order, sort_order_relative, visible, material,
                material_params, light_layers, emission_shape, emission_sphere_radius,
                emission_rect_extents, emission_ring_radius, emission_ring_inner_radius,
                emission_points, emission_normals, emission_colors, particle_flag_align_y,
                direction, spread, gravity, wind_influence, initial_velocity_min,
                initial_velocity_max, angular_velocity_min, angular_velocity_max,
                angular_velocity_curve, orbit_velocity_min, orbit_velocity_max,
                orbit_velocity_curve, linear_accel_min, linear_accel_max, linear_accel_curve,
                radial_accel_min, radial_accel_max, radial_accel_curve, tangential_accel_min,
                tangential_accel_max, tangential_accel_curve, damping_min, damping_max,
                damping_curve, angle_min, angle_max, angle_curve, scale_amount_min,
                scale_amount_max, scale_amount_curve, color, color_ramp, color_initial_ramp,
                hue_variation_min, hue_variation_max, hue_variation_curve, anim_speed_min,
                anim_speed_max, anim_speed_curve, anim_offset_min, anim_offset_max,
                anim_offset_curve)

// Emits particles from the entity's Transform3D, moves them and draws its mesh at each. The mesh is
// the entity's primitive mesh component (a QuadGeometry, say) or the model file mesh names, made of
// its Surface3D or the model's materials; a material with billboard_mode "particles" turns each to
// face the camera, rotated by its angle. Lengths are in meters and angles in degrees. Each particle
// takes a random value between a parameter's _min and _max when it is emitted, and the parameter's
// _curve multiplies it as it ages, as Emitter2D's. The particles themselves are not saved.
struct Emitter3D {
    // Fields are grouped by type so the struct packs tightly; SLASH_COMPONENT lists them in
    // groups.
    std::vector<Vec3> emission_points;
    std::vector<Vec3> emission_normals;
    std::vector<Vec4> emission_colors;
    std::vector<Vec2> angular_velocity_curve;
    std::vector<Vec2> orbit_velocity_curve;
    std::vector<Vec2> linear_accel_curve;
    std::vector<Vec2> radial_accel_curve;
    std::vector<Vec2> tangential_accel_curve;
    std::vector<Vec2> damping_curve;
    std::vector<Vec2> angle_curve;
    std::vector<Vec2> scale_amount_curve;
    std::vector<Vec2> scale_curve_x;
    std::vector<Vec2> scale_curve_y;
    std::vector<Vec2> scale_curve_z;
    std::vector<Vec2> hue_variation_curve;
    std::vector<Vec2> anim_speed_curve;
    std::vector<Vec2> anim_offset_curve;
    std::vector<GradientPoint> color_ramp;
    std::vector<GradientPoint> color_initial_ramp;
    std::string draw_order = "index"; // "index", "lifetime" or "view_depth"
    // A .gltf, .glb, .obj, .fbx, .blend or .model.json file's meshes, drawn at each particle in
    // place of a primitive mesh component; "" for none.
    std::string mesh;
    std::string cast_shadow = "on"; // as Model3D's
    // "point", "sphere", "sphere_surface", "box", "points", "directed_points" or "ring"
    std::string emission_shape = "point";
    std::uint32_t layers = 1; // as Model3D's
    int amount = 8;
    int seed = 0;
    float lifetime = 1.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float lifetime_randomness = 0.0F;
    float wind_influence = 0.0F; // per second: pushes particles by the wind times this
    float emission_sphere_radius = 1.0F;
    float emission_ring_height = 1.0F;
    float emission_ring_radius = 1.0F;
    float emission_ring_inner_radius = 0.0F;
    float emission_ring_cone_angle = 90.0F;
    float spread = 45.0F;
    float flatness = 0.0F;
    float initial_velocity_min = 0.0F;
    float initial_velocity_max = 0.0F;
    float angular_velocity_min = 0.0F;
    float angular_velocity_max = 0.0F;
    float orbit_velocity_min = 0.0F;
    float orbit_velocity_max = 0.0F;
    float linear_accel_min = 0.0F;
    float linear_accel_max = 0.0F;
    float radial_accel_min = 0.0F;
    float radial_accel_max = 0.0F;
    float tangential_accel_min = 0.0F;
    float tangential_accel_max = 0.0F;
    float damping_min = 0.0F;
    float damping_max = 0.0F;
    float angle_min = 0.0F;
    float angle_max = 0.0F;
    float scale_amount_min = 1.0F;
    float scale_amount_max = 1.0F;
    float hue_variation_min = 0.0F;
    float hue_variation_max = 0.0F;
    float anim_speed_min = 0.0F;
    float anim_speed_max = 0.0F;
    float anim_offset_min = 0.0F;
    float anim_offset_max = 0.0F;
    Vec3 emission_box_extents{1.0F, 1.0F, 1.0F};
    Vec3 emission_ring_axis{0.0F, 0.0F, 1.0F};
    Vec3 direction{1.0F, 0.0F, 0.0F};
    Vec3 gravity{0.0F, -9.8F, 0.0F};
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    bool emitting = true;
    bool one_shot = false;
    bool local_space = false;
    bool particle_flag_align_y = false;
    bool particle_flag_rotate_y = false;
    bool particle_flag_disable_z = false;
    bool split_scale = false;

    friend bool operator==(const Emitter3D&, const Emitter3D&) = default;
};
SLASH_COMPONENT(Emitter3D, emitting, amount, lifetime, one_shot, preprocess, speed_scale, burst,
                randomness, lifetime_randomness, seed, local_space, draw_order, mesh, layers,
                cast_shadow, emission_shape, emission_sphere_radius, emission_box_extents,
                emission_points, emission_normals, emission_colors, emission_ring_axis,
                emission_ring_height, emission_ring_radius, emission_ring_inner_radius,
                emission_ring_cone_angle, particle_flag_align_y, particle_flag_rotate_y,
                particle_flag_disable_z, direction, spread, flatness, gravity, wind_influence,
                initial_velocity_min, initial_velocity_max, angular_velocity_min,
                angular_velocity_max, angular_velocity_curve, orbit_velocity_min,
                orbit_velocity_max, orbit_velocity_curve, linear_accel_min, linear_accel_max,
                linear_accel_curve, radial_accel_min, radial_accel_max, radial_accel_curve,
                tangential_accel_min, tangential_accel_max, tangential_accel_curve, damping_min,
                damping_max, damping_curve, angle_min, angle_max, angle_curve, scale_amount_min,
                scale_amount_max, scale_amount_curve, split_scale, scale_curve_x, scale_curve_y,
                scale_curve_z, color, color_ramp, color_initial_ramp, hue_variation_min,
                hue_variation_max, hue_variation_curve, anim_speed_min, anim_speed_max,
                anim_speed_curve, anim_offset_min, anim_offset_max, anim_offset_curve)

// Emits particles from the entity's Transform2D and moves them on the GPU: particle_rules names a
// .particles.json file that says how they start and move. The
// gpu_particles_2d system steps each emitter's emission cycle every tick; renderers run the steps
// on their device and draw the particles, the same on every device. The particles themselves are
// not saved.
struct GpuEmitter2D {
    // Fields are grouped by type so the struct packs tightly; SLASH_COMPONENT lists them in
    // groups.
    std::string particle_rules; // project path of a .particles.json file
    std::string texture;        // project path of a PNG, BMP or KTX2 file; "" draws pixels
    std::string filter = "inherit";
    std::string material;
    std::string draw_order = "lifetime"; // "index", "lifetime" or "reverse_lifetime"
    std::map<std::string, json::Value> material_params;
    int amount = 8;
    int seed = 0;
    int fixed_rate = 30;
    int columns = 1; // the texture's frames
    int rows = 1;
    int sort_order = 0;
    bool sort_order_relative = true; // as Sprite2D's
    int light_layers = 1;
    int trail_sections = 8; // a trail draws as a ribbon through this many sections
    int trail_section_subdivisions = 4;
    entt::entity sub_emitter{entt::null}; // the GpuEmitter2D its particles start particles in
    float amount_ratio = 1.0F;
    float lifetime = 1.0F;
    float interp_to_end = 0.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float collision_size = 1.0F;
    float trail_lifetime = 0.3F; // seconds of each particle's path its trail shows
    bool emitting = true;
    bool one_shot = false;
    bool use_fixed_seed = false;
    bool interpolate = true;
    bool smooth_emission = true;
    bool local_space = false;
    bool anim_loop = false;
    bool visible = true;
    bool trail_enabled = false;

    friend bool operator==(const GpuEmitter2D&, const GpuEmitter2D&) = default;
};
SLASH_COMPONENT(GpuEmitter2D, emitting, amount, amount_ratio, sub_emitter, particle_rules, texture,
                lifetime, interp_to_end, one_shot, preprocess, speed_scale, burst, randomness,
                use_fixed_seed, seed, fixed_rate, interpolate, smooth_emission, collision_size,
                local_space, draw_order, trail_enabled, trail_lifetime, trail_sections,
                trail_section_subdivisions, filter, columns, rows, anim_loop, sort_order,
                sort_order_relative, visible, material, material_params, light_layers)

// Emits particles from the entity's Transform3D and moves them on the device: particle_rules
// names a .particles.json file that says how they start and move.
// The gpu_particles_3d system steps each emitter's emission cycle every tick; renderers run the
// steps on their device and draw each draw pass's mesh at every particle, the same on every device.
// The particles themselves are not saved.
struct GpuEmitter3D {
    // Fields are grouped by type so the struct packs tightly; SLASH_COMPONENT lists them in
    // groups.
    std::string particle_rules; // project path of a .particles.json file
    // The mesh each draw pass draws at every particle, in order: a .gltf, .glb, .obj, .fbx,
    // .blend or .model.json file's meshes, or for draw_pass_1 "" the entity's primitive mesh.
    std::string mesh_1;
    std::string mesh_2;
    std::string mesh_3;
    std::string mesh_4;
    std::string draw_order = "index"; // "index", "lifetime", "reverse_lifetime" or "view_depth"
    // "disabled", "z_billboard", "y_to_velocity" or "z_billboard_y_to_velocity"
    std::string transform_align = "disabled";
    std::string cast_shadow = "on"; // as Model3D's
    std::uint32_t layers = 1;       // as Model3D's
    int amount = 8;
    int mesh_count = 1; // 1 to 4
    int seed = 0;
    int fixed_rate = 30;
    float amount_ratio = 1.0F;
    float lifetime = 1.0F;
    float interp_to_end = 0.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    // How near a particle comes to a GPUParticlesCollision3D before it touches, in meters.
    float collision_size = 0.01F;
    float wind_influence = 0.0F; // per second: pushes particles by the wind times this
    // The box particles are drawn in, in the entity's space: none is drawn when it is out of view.
    Vec3 visibility_aabb_position{-4.0F, -4.0F, -4.0F};
    Vec3 visibility_aabb_size{8.0F, 8.0F, 8.0F};
    bool emitting = true;
    bool one_shot = false;
    bool use_fixed_seed = false;
    bool interpolate = true;
    bool smooth_emission = true;
    bool local_space = false;

    friend bool operator==(const GpuEmitter3D&, const GpuEmitter3D&) = default;
};
SLASH_COMPONENT(GpuEmitter3D, emitting, amount, amount_ratio, particle_rules, lifetime,
                interp_to_end, one_shot, preprocess, speed_scale, burst, randomness, use_fixed_seed,
                seed, fixed_rate, interpolate, smooth_emission, collision_size, wind_influence,
                visibility_aabb_position, visibility_aabb_size, local_space, draw_order,
                transform_align, mesh_count, mesh_1, mesh_2, mesh_3, mesh_4, layers, cast_shadow)

// Pulls the particles of GPUParticles3Ds inside a sphere toward its center (a negative strength
// pushes them away). Each tick the gpu_particles_3d system pairs it with the emitters whose
// visibility box its bounds touch and whose layers share a bit with its cull_mask, at most 32 an
// emitter, when it is visible in the tree.
struct ParticleAttractorSphere3D {
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    float radius = 1.0F;

    friend bool operator==(const ParticleAttractorSphere3D&,
                           const ParticleAttractorSphere3D&) = default;
};
SLASH_COMPONENT(ParticleAttractorSphere3D, strength, attenuation, directionality, layer_filter,
                radius)

// As ParticleAttractorSphere3D, in a box.
struct ParticleAttractorBox3D {
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    Vec3 size{2.0F, 2.0F, 2.0F};

    friend bool operator==(const ParticleAttractorBox3D&, const ParticleAttractorBox3D&) = default;
};
SLASH_COMPONENT(ParticleAttractorBox3D, strength, attenuation, directionality, layer_filter, size)

// Pushes particles inside a box along a field of directions: texture is an image cut into
// slices_horizontal by slices_vertical slices, left to right then top to bottom, stacked front to
// back; each texel's color c pushes along c * 2 - 1, in the box's space. Without a texture every
// texel is white.
struct ParticleFlowField3D {
    std::string texture; // project path of a .png, .jpg or .bmp file; "" for none
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    Vec3 size{2.0F, 2.0F, 2.0F};
    int slices_horizontal = 8;
    int slices_vertical = 8;

    friend bool operator==(const ParticleFlowField3D&, const ParticleFlowField3D&) = default;
};
SLASH_COMPONENT(ParticleFlowField3D, strength, attenuation, directionality, layer_filter, size,
                texture, slices_horizontal, slices_vertical)

// A sphere the particles of GPUParticles3Ds collide with: what they do on touching it is their
// process material's collision_mode. Each tick the gpu_particles_3d system pairs it with emitters
// as it pairs attractors, at most 32 colliders an emitter.
struct ParticleColliderSphere3D {
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    float radius = 1.0F;

    friend bool operator==(const ParticleColliderSphere3D&,
                           const ParticleColliderSphere3D&) = default;
};
SLASH_COMPONENT(ParticleColliderSphere3D, layer_filter, radius)

// As ParticleColliderSphere3D, a box.
struct ParticleColliderBox3D {
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    Vec3 size{2.0F, 2.0F, 2.0F};

    friend bool operator==(const ParticleColliderBox3D&, const ParticleColliderBox3D&) = default;
};
SLASH_COMPONENT(ParticleColliderBox3D, layer_filter, size)

// As ParticleColliderSphere3D, the shape of the meshes in a box: particles.bake_sdf writes the
// distance from each of resolution cells along the box's longest side to the nearest surface of the
// meshes on a layer of bake_mask into texture, a .sdf.png file whose slices_vertical slices are the
// cells' depth. Particles read the distances, so they collide with any shape, from outside or
// within thickness cells behind a face.
struct ParticleColliderSdf3D {
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string resolution = "64"; // "16", "32", "64", "128", "256" or "512"
    float thickness = 1.0F;
    std::uint32_t bake_mask = 0xFFFFFFFFU;
    std::string texture; // project path of a .sdf.png file; "" until baked
    int slices_horizontal = 1;
    int slices_vertical = 1;

    friend bool operator==(const ParticleColliderSdf3D&, const ParticleColliderSdf3D&) = default;
};
SLASH_COMPONENT(ParticleColliderSdf3D, layer_filter, size, resolution, thickness, bake_mask,
                texture, slices_horizontal, slices_vertical)

// As ParticleColliderSphere3D, the ground under a box: the gpu_particles_3d system draws the
// highest surface of the meshes on a layer of heightfield_mask in the box from above, resolution
// texels along its longer side, when it moves (update_mode "when_moved") or every tick ("always"),
// and with follow_camera_enabled steps it after the current Camera3D, by the length of its x and z
// axes (a meter unscaled). One height field acts on an emitter.
struct ParticleColliderHeight3D {
    std::uint32_t layer_filter = 0xFFFFFU; // every layer
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string resolution = "1024"; // "256", "512" or "1024"
    std::string update_mode = "when_moved";
    bool follow_camera_enabled = false;
    std::uint32_t heightfield_mask = 0xFFFFFU;

    friend bool operator==(const ParticleColliderHeight3D&,
                           const ParticleColliderHeight3D&) = default;
};
SLASH_COMPONENT(ParticleColliderHeight3D, layer_filter, size, resolution, update_mode,
                follow_camera_enabled, heightfield_mask)

// ---- Audio.

// Plays a sound through a bus: the same wherever the entity is. Setting playing starts or stops it,
// and the audio system sets it back to false when the sound ends, emitting finished.
struct SoundPlayer {
    std::string stream; // project path of a .wav, .ogg, .mp3 or .audio.json file
    float volume_db = 0.0F;
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;      // play once the audio system first sees it
    bool stream_paused = false; // hold the sound where it is
    int max_polyphony = 1;      // sounds it may play at once
    std::string bus = "Master";
    // Which speakers play it in surround: "stereo" (the front pair), "surround" (every speaker) or
    // "center".
    std::string mix_target = "stereo";
    // The stream's parameters: "switch_to_clip" for interactive music.
    std::map<std::string, json::Value> parameters;

    friend bool operator==(const SoundPlayer&, const SoundPlayer&) = default;
};
SLASH_COMPONENT(SoundPlayer, stream, volume_db, pitch, playing, autoplay, stream_paused,
                max_polyphony, bus, mix_target, parameters)

// Plays a sound at the entity's Transform2D: quieter with distance from the listener and panned by
// where it is on screen.
struct SoundPlayer2D {
    std::string stream; // project path of a .wav, .ogg, .mp3 or .audio.json file
    float volume_db = 0.0F;
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;
    bool stream_paused = false;
    float max_distance = 2000.0F; // pixels; silent beyond
    float attenuation = 1.0F;     // how fast it fades with distance, as an easing curve
    int max_polyphony = 1;
    float panning_strength = 1.0F;
    std::string bus = "Master";
    std::uint32_t zone_mask = 1; // Zone2D layers whose audio_bus_override applies; 0 for none
    std::map<std::string, json::Value> parameters;

    friend bool operator==(const SoundPlayer2D&, const SoundPlayer2D&) = default;
};
SLASH_COMPONENT(SoundPlayer2D, stream, volume_db, pitch, playing, autoplay, stream_paused,
                max_distance, attenuation, max_polyphony, panning_strength, bus, zone_mask,
                parameters)

// Where 2D sounds are heard from, while current; with none, the middle of the screen.
struct Listener2D {
    bool current = false;

    friend bool operator==(const Listener2D&, const Listener2D&) = default;
};
SLASH_COMPONENT(Listener2D, current)

// Plays a sound at the entity's Transform3D: quieter with distance from the listener, panned by
// where it is around it, muffled with distance and outside its emission cone, pitched by doppler,
// and sent to the buses of an Zone3D it is in.
struct SoundPlayer3D {
    std::string stream; // project path of a .wav, .ogg, .mp3 or .audio.json file
    // "inverse_distance", "inverse_square_distance", "logarithmic" or "disabled".
    std::string attenuation_model = "inverse_distance";
    float volume_db = 0.0F;
    float reference_distance = 10.0F; // meters at which it is at volume_db
    float max_volume_db = 3.0F;       // the loudest it gets, however close
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;
    bool stream_paused = false;
    float max_distance = 0.0F; // meters; silent beyond; 0 for no limit
    int max_polyphony = 1;
    float panning_strength = 1.0F;
    std::string bus = "Master";
    std::uint32_t zone_mask = 1; // Zone3D layers whose bus override and reverb apply; 0 for none
    bool emission_angle_enabled = false;
    float emission_angle_degrees = 45.0F; // half the cone it faces down its -z
    float emission_angle_filter_attenuation_db = -12.0F;
    float attenuation_filter_cutoff_hz = 5000.0F;
    float attenuation_filter_db = -24.0F;
    std::string doppler_tracking = "disabled"; // "disabled", "idle_step" or "physics_step"
    std::map<std::string, json::Value> parameters;
    // Occlusion: physics bodies between it and the listener make it quieter and muffled.
    bool occlusion_enabled = false;
    std::uint32_t occlusion_mask = 1;    // physics layers whose bodies block it
    float occlusion_volume_db = -6.0F;   // how much quieter while blocked
    float occlusion_filter_db = -18.0F;  // how much more the high shelf takes off while blocked
    float occlusion_fade_seconds = 0.1F; // how long it takes to become blocked or clear

    friend bool operator==(const SoundPlayer3D&, const SoundPlayer3D&) = default;
};
SLASH_COMPONENT(SoundPlayer3D, stream, attenuation_model, volume_db, reference_distance,
                max_volume_db, pitch, playing, autoplay, stream_paused, max_distance, max_polyphony,
                panning_strength, bus, zone_mask, emission_angle_enabled, emission_angle_degrees,
                emission_angle_filter_attenuation_db, attenuation_filter_cutoff_hz,
                attenuation_filter_db, doppler_tracking, parameters, occlusion_enabled,
                occlusion_mask, occlusion_volume_db, occlusion_filter_db, occlusion_fade_seconds)

// Where 3D sounds are heard from, in place of the current Camera3D.
struct Listener3D {
    bool current = false;
    std::string doppler_tracking = "disabled"; // "disabled", "idle_step" or "physics_step"

    friend bool operator==(const Listener3D&, const Listener3D&) = default;
};
SLASH_COMPONENT(Listener3D, current, doppler_tracking)

// Subtitles for what a SoundPlayer, SoundPlayer2D, SoundPlayer3D or Video on the same entity
// plays: a .subtitles.json, .srt or .vtt file whose lines show on each SubtitleDisplay while the
// sound is at their times.
struct Subtitles {
    std::string file; // project path; "" for none

    friend bool operator==(const Subtitles&, const Subtitles&) = default;
};
SLASH_COMPONENT(Subtitles, file)

// Shows the subtitle lines playing in the entity's Label, oldest first, translated into the
// world's language.
struct SubtitleDisplay {
    bool captions = false;     // also show captions, the lines that describe sounds
    bool speaker_names = true; // put the speaker's name before a line: "Mara: Get down!"
    int max_lines = 2;         // the newest lines shown at once

    friend bool operator==(const SubtitleDisplay&, const SubtitleDisplay&) = default;
};
SLASH_COMPONENT(SubtitleDisplay, captions, speaker_names, max_lines)

// Registers the components above, with their docs.
void register_builtin_components(ComponentRegistry& registry);

// ---- UI.

// A UI element: a rect placed in its parent's by anchors and offsets, and children, which lay out
// in its rect and draw over it in order. Label, ColorFill and the other UI components draw in the
// rect; an entity with one of them and no Widget lays out with Widget's defaults. A control in no
// Widget's children is placed in the viewport. Controls draw above sprites, tile maps and
// particles.
struct Widget {
    // Fields are grouped by type so the struct packs tightly; SLASH_COMPONENT lists them in
    // groups.
    std::vector<entt::entity> children;
    std::string grow_horizontal = "end"; // "begin", "end" or "both"
    std::string grow_vertical = "end";
    // How a container sizes and places it: "fill", "expand_fill", "shrink_center" and so on.
    std::string sizing_horizontal = "fill";
    std::string sizing_vertical = "fill";
    std::string filter = "inherit";   // "inherit", "linear" or "nearest"
    std::string theme;                // project path of a .theme.json file; "" for none
    std::string theme_type_variation; // a theme type to look items up in first
    // Shown in a box beside the pointer once it rests on the control.
    std::string tooltip_text;
    // Whether the pointer stops at it ("stop"), goes on to its parent too ("pass") or passes it by
    // ("ignore"); "" takes its type's: ignore for Label and NineSlice, pass for containers and
    // Picture, stop for the rest.
    std::string pointer_mode;
    // Whether it takes focus from clicks and the keyboard ("all"), clicks only ("click"), only
    // while a screen reader is in use ("accessibility") or never ("none"); "" takes its type's:
    // all for buttons, accessibility for MenuButtons and ScrollBars, none for the rest.
    std::string focus_mode;
    // Which way it lays out: "inherited" (its parent's; at the root, as project.json's
    // localization.layout_direction says), "application_locale" (as the game's locale writes),
    // "ltr", "rtl" or "system_locale" (as the player's machine's locale writes). Right to left
    // mirrors its anchors, offsets and grow directions, its children's order in containers and its
    // text's alignment.
    std::string layout_direction = "inherited";
    // Whether its text shows translated into the game's locale (l10n::tr): "inherit" (as its
    // parent; always at the root), "always" or "disabled".
    std::string auto_translate_mode = "inherit";
    // The same for its tooltip_text; "inherit" takes auto_translate_mode's.
    std::string tooltip_auto_translate_mode = "inherit";
    // What a screen reader calls it and says about it; translated as its text is. Buttons, Labels
    // and text fields add their own text.
    std::string accessibility_name;
    std::string accessibility_description;
    // Whether a screen reader reads changes to it out: "off", "polite" (when it's done speaking) or
    // "assertive" (at once).
    std::string accessibility_live = "off";
    // Controls this one changes, the ones that describe it, the ones that name it and the one a
    // screen reader goes to after it.
    std::vector<entt::entity> accessibility_controls_nodes;
    std::vector<entt::entity> accessibility_described_by_nodes;
    std::vector<entt::entity> accessibility_labeled_by_nodes;
    std::vector<entt::entity> accessibility_flow_to_nodes;
    std::map<std::string, Vec4> theme_colors;
    std::map<std::string, int> theme_constants;
    std::map<std::string, std::string> theme_fonts;
    std::map<std::string, int> theme_font_sizes;
    std::map<std::string, std::string> theme_icons;  // as in a theme
    std::map<std::string, json::Value> theme_styles; // style boxes, as in a theme
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 own_tint{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2 min_size;
    Vec2 scale{1.0F, 1.0F};
    Vec2 pivot;
    float anchor_left = 0.0F; // from 0 (the parent's left edge) to 1 (its right edge)
    float anchor_top = 0.0F;
    float anchor_right = 0.0F;
    float anchor_bottom = 0.0F;
    float offset_left = 0.0F; // pixels from the anchor
    float offset_top = 0.0F;
    float offset_right = 0.0F;
    float offset_bottom = 0.0F;
    float rotation = 0.0F; // radians, around pivot_offset
    float stretch_ratio = 1.0F;
    int sort_order = 0;
    bool sort_order_relative = true; // z_index adds to its parent's; false makes it the whole of it
    // Placed in the viewport instead of its parent's rect: containers leave it out, it takes none
    // of its parent's transform, modulate, z_index or clip, and it draws after its parent's tree,
    // getting the pointer before it. Its parent still hides it.
    bool top_level = false;
    // The controls focus moves to with ui_left, ui_up, ui_right and ui_down, and with
    // ui_focus_next and ui_focus_prev (Tab and Shift+Tab); null finds the closest one that way.
    entt::entity focus_left = entt::null;
    entt::entity focus_top = entt::null;
    entt::entity focus_right = entt::null;
    entt::entity focus_bottom = entt::null;
    entt::entity focus_next = entt::null;
    entt::entity focus_previous = entt::null;
    bool visible = true;
    // Cut off its drawing and its children's at its rect, and let the pointer reach only the part
    // of its children inside it. A ScrollBox always does.
    bool clip_children = false;

    friend bool operator==(const Widget&, const Widget&) = default;
};
SLASH_COMPONENT(Widget, children, anchor_left, anchor_top, anchor_right, anchor_bottom, offset_left,
                offset_top, offset_right, offset_bottom, grow_horizontal, grow_vertical,
                clip_children, min_size, rotation, scale, pivot, sizing_horizontal, sizing_vertical,
                stretch_ratio, focus_left, focus_top, focus_right, focus_bottom, focus_next,
                focus_previous, focus_mode, pointer_mode, tooltip_text, tooltip_auto_translate_mode,
                layout_direction, auto_translate_mode, visible, tint, own_tint, top_level,
                sort_order, sort_order_relative, filter, theme, theme_type_variation, theme_colors,
                theme_constants, theme_fonts, theme_font_sizes, theme_icons, theme_styles,
                accessibility_name, accessibility_description, accessibility_live,
                accessibility_controls_nodes, accessibility_described_by_nodes,
                accessibility_labeled_by_nodes, accessibility_flow_to_nodes)

// Lets a control be dragged and take what is dropped on it. Moving the mouse past the drag
// threshold with the left button held on it starts a drag that carries drag_data; letting go over a
// control whose can_drop takes the data drops it there, which emits drop_data from that control
// (data {"data", "from", "position"}). The control dragged emits drag_begin and drag_end (data
// {"successful"}).
struct DragAndDrop {
    json::Value drag_data; // what a drag from it carries; null: it can't be dragged
    // What it takes: data matching one of these, where an object needs only the members given
    // and anything else must be equal; empty takes nothing.
    std::vector<json::Value> can_drop;
    // A control shown at the pointer while a drag from it goes on, even if hidden; it must have
    // no parent. null shows nothing.
    entt::entity drag_preview = entt::null;

    friend bool operator==(const DragAndDrop&, const DragAndDrop&) = default;
};
SLASH_COMPONENT(DragAndDrop, drag_data, can_drop, drag_preview)

// Text in a control's rect. Its font, size, colors, outline and shadow are theme items, set per
// label with Widget's theme_override_* fields.
struct Label {
    std::string text;
    std::string horizontal_alignment = "left"; // "left", "center", "right" or "fill"
    std::string vertical_alignment = "top";    // "top", "center", "bottom" or "fill"
    std::string wrap = "off";                  // "off", "arbitrary", "word" or "word_smart"
    // "no_trimming", "trim_char", "trim_word", "trim_ellipsis" or "trim_word_ellipsis"
    std::string overflow = "no_trimming";
    std::string ellipsis_char = "\u2026";
    std::string visible_characters_behavior = "chars_before_shaping";
    // The text's base direction: "auto" (from its first strong character), "ltr", "rtl" or
    // "inherited" (the control's layout direction).
    std::string text_direction = "auto";
    // BCP 47, such as "ar" or "zh-Hant"; "" for none.
    std::string language{}; // NOLINT(readability-redundant-member-init)
    int lines_skipped = 0;
    int max_lines_visible = -1;  // -1 for all
    int visible_characters = -1; // -1 for all
    bool clip_text = false;
    bool uppercase = false;

    friend bool operator==(const Label&, const Label&) = default;
};
SLASH_COMPONENT(Label, text, horizontal_alignment, vertical_alignment, wrap, clip_text, overflow,
                ellipsis_char, uppercase, lines_skipped, max_lines_visible, visible_characters,
                visible_characters_behavior, text_direction, language)

// A rect of one color.
struct ColorFill {
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const ColorFill&, const ColorFill&) = default;
};
SLASH_COMPONENT(ColorFill, color)

// Draws the theme's "panel" style box in the control's rect.
struct Panel {
    friend bool operator==(const Panel&, const Panel&) = default;
};
SLASH_COMPONENT(Panel)

// A texture in the control's rect.
struct Picture {
    std::string texture; // project path of a PNG, BMP or KTX2 file; "" draws nothing
    std::string expand_mode = "keep_size"; // how the texture sets the minimum size
    std::string stretch_mode = "scale";    // how the texture fills the rect
    bool flip_h = false;
    bool flip_v = false;

    friend bool operator==(const Picture&, const Picture&) = default;
};
SLASH_COMPONENT(Picture, texture, expand_mode, stretch_mode, flip_h, flip_v)

// Plays an AV1 video in the control's rect. Setting playing starts it from stream_position, and the
// video system sets it back to false at the end, emitting finished, unless it loops. Stopped or
// paused, it shows the frame at stream_position.
struct Video {
    std::string
        stream; // project path of an .ivf, .webm or .mkv file of AV1 video; "" plays nothing
    bool playing = false;
    bool autoplay = false; // play from the start once the video system first sees it
    bool paused = false;
    bool loop = false;
    bool expand = false;          // stretch to the rect, else drawn at the video's size
    float speed_scale = 1.0F;     // how fast it plays
    double stream_position = 0.0; // seconds into the video
    std::string bus = "Master";   // the audio bus its sound plays on
    float volume_db = 0.0F;
    int audio_track = 0; // which of the video's audio tracks plays

    friend bool operator==(const Video&, const Video&) = default;
};
SLASH_COMPONENT(Video, stream, playing, autoplay, paused, loop, expand, speed_scale,
                stream_position, volume_db, bus, audio_track)

// A texture cut into nine parts that stretch to the control's rect without stretching its corners.
struct NineSlice {
    std::string texture;
    std::string stretch_horizontal = "stretch"; // "stretch", "tile" or "tile_fit"
    std::string stretch_vertical = "stretch";
    Vec4 region; // [x, y, width, height] in pixels; a zero size uses the whole texture
    int border_left = 0;
    int border_top = 0;
    int border_right = 0;
    int border_bottom = 0;
    bool fill_center = true;

    friend bool operator==(const NineSlice&, const NineSlice&) = default;
};
SLASH_COMPONENT(NineSlice, texture, fill_center, region, border_left, border_top, border_right,
                border_bottom, stretch_horizontal, stretch_vertical)

// A bar filled to show a value between a minimum and a maximum.
struct ProgressBar {
    std::string fill_mode = "begin_to_end"; // "begin_to_end", "end_to_begin", "top_to_bottom"
                                            // or "bottom_to_top"
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 0.01; // the value is rounded to a multiple of this; 0 for none
    double value = 0.0;
    bool allow_greater = false;
    bool allow_lesser = false;
    bool show_percentage = true;

    friend bool operator==(const ProgressBar&, const ProgressBar&) = default;
};
SLASH_COMPONENT(ProgressBar, min_value, max_value, step, value, allow_greater, allow_lesser,
                fill_mode, show_percentage)

// A grabber dragged along a track to pick a value between a minimum and a maximum, or VSlider when
// vertical. Clicking the track moves the grabber there, the mouse wheel steps it, and so do the
// ui_* actions while it has focus. It emits value_changed (data {"value"}), drag_started and
// drag_ended (data {"value_changed": bool}).
struct Slider {
    std::string ticks_position = "bottom_right"; // "bottom_right", "top_left", "both" or "center"
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 1.0; // the value is rounded to a multiple of this from min_value; 0 for none
    double page = 0.0; // the value stays this far below max_value
    double value = 0.0;
    int tick_count = 0;
    bool rounded = false; // round the value to a whole number
    bool allow_greater = false;
    bool allow_lesser = false;
    bool editable = true;   // the pointer and keys move it
    bool scrollable = true; // the mouse wheel moves it
    bool ticks_on_borders = false;
    bool vertical = false;

    friend bool operator==(const Slider&, const Slider&) = default;
};
SLASH_COMPONENT(Slider, min_value, max_value, step, page, value, rounded, allow_greater,
                allow_lesser, editable, scrollable, tick_count, ticks_on_borders, ticks_position,
                vertical)

// A bar with a grabber that shows how far along a value is and moves it, or VScrollBar when
// vertical: the grabber's length is page's share of the range. A click before or after the grabber
// moves the value a page, dragging the grabber moves it with the pointer, and the wheel moves it an
// eighth of a page; with focus, the ui_* actions step it. It emits value_changed (data {"value"})
// and scrolling, when the pointer or keys move it.
struct ScrollBar {
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 0.0; // the value is rounded to a multiple of this from min_value; 0 for none
    double page = 0.0; // the part of the range in view: the grabber's length
    double value = 0.0;
    float custom_step = -1.0F; // what the ui_* actions and its arrows step by; -1 for step
    bool rounded = false;
    bool allow_greater = false;
    bool allow_lesser = false;
    bool vertical = false;

    friend bool operator==(const ScrollBar&, const ScrollBar&) = default;
};
SLASH_COMPONENT(ScrollBar, min_value, max_value, step, page, value, rounded, allow_greater,
                allow_lesser, custom_step, vertical)

// Buttons: pressed by a click or tap released over them (or as the press starts, with action_mode
// "press"), by ui_accept while focused, or by a shortcut. They emit world events: pressed, toggled
// (data {"toggled_on": bool}), button_down and button_up.

// A button with text and an icon. Its style boxes, font colors and icon colors per state (normal,
// hover, pressed, disabled, focus) are theme items.
struct Button {
    std::vector<std::string> button_mask{"left"}; // mouse buttons that press it
    std::vector<json::Value> shortcut;            // bindings or actions that press it
    std::string text;
    std::string icon;                 // project path of a PNG, BMP or KTX2 file; "" for none
    std::string alignment = "center"; // the text's: "left", "center" or "right"
    std::string overflow = "no_trimming";
    std::string wrap = "off";
    std::string icon_alignment = "left";            // "left", "center" or "right"
    std::string vertical_icon_alignment = "center"; // "top", "center" or "bottom"
    std::string press_on = "release";               // "press" or "release"
    std::string button_group; // toggle buttons with the same group name: at most one is pressed
    std::string text_direction = "auto"; // as Label's
    std::string language{};              // NOLINT(readability-redundant-member-init)
    bool flat = false;                   // draw no style box, only the text and icon
    bool clip_text = false;
    bool expand_icon = false;
    bool disabled = false;
    bool toggles = false;
    bool pressed = false; // toggled on, for toggle buttons
    bool hold_outside = false;
    bool shortcut_feedback = true;

    friend bool operator==(const Button&, const Button&) = default;
};
SLASH_COMPONENT(Button, text, icon, flat, alignment, overflow, wrap, clip_text, icon_alignment,
                vertical_icon_alignment, expand_icon, disabled, toggles, pressed, press_on,
                button_mask, hold_outside, button_group, shortcut, shortcut_feedback,
                text_direction, language)

// A toggle button with a box beside its text that shows whether it is on: a round one when it is in
// a button_group, as a radio button. Its icons (checked, unchecked, radio_checked, radio_unchecked
// and their _disabled ones) are theme items.
struct CheckBox : Button {
    CheckBox() {
        toggles = true;
        alignment = "left";
    }

    friend bool operator==(const CheckBox&, const CheckBox&) = default;
};
SLASH_COMPONENT(CheckBox, text, icon, flat, alignment, overflow, wrap, clip_text, icon_alignment,
                vertical_icon_alignment, expand_icon, disabled, toggles, pressed, press_on,
                button_mask, hold_outside, button_group, shortcut, shortcut_feedback,
                text_direction, language)

// A toggle button with a switch at its end that shows whether it is on. Its icons (checked,
// unchecked, their _disabled ones and _mirrored ones for right to left) are theme items.
struct ToggleSwitch : Button {
    ToggleSwitch() {
        toggles = true;
        alignment = "left";
    }

    friend bool operator==(const ToggleSwitch&, const ToggleSwitch&) = default;
};
SLASH_COMPONENT(ToggleSwitch, text, icon, flat, alignment, overflow, wrap, clip_text,
                icon_alignment, vertical_icon_alignment, expand_icon, disabled, toggles, pressed,
                press_on, button_mask, hold_outside, button_group, shortcut, shortcut_feedback,
                text_direction, language)

// One item of a PopupList or MenuButton: text with an icon, a check box or radio button beside it,
// or a separator line.
struct PopupMenuItem {
    std::string text;
    std::string icon;               // project path of a PNG, BMP or KTX2 file; "" for none
    std::string checkable = "none"; // "none", "check" (a check box) or "radio" (a radio button)
    std::string tooltip;            // shown once the pointer rests on the item
    int id = -1;                    // what id_pressed reports; -1 for the item's index
    int indent = 0;                 // indented this many times the theme's indent
    bool checked = false;
    bool disabled = false;
    bool separator = false; // a line across the menu, around the text if it has some
    // Whether its text shows translated: "inherit" (as its menu), "always" or "disabled".
    std::string auto_translate_mode = "inherit";

    friend bool operator==(const PopupMenuItem&, const PopupMenuItem&) = default;
};
SLASH_REFLECT(PopupMenuItem, text, icon, checkable, checked, id, disabled, separator, indent,
              tooltip, auto_translate_mode)

// One option of a Dropdown.
struct OptionButtonItem {
    std::string text;
    std::string icon;    // project path of a PNG, BMP or KTX2 file; "" for none
    std::string tooltip; // shown once the pointer rests on the option in the list
    int id = -1;         // what the option is known by; -1 for its index
    bool disabled = false;
    bool separator = false; // a line between options, around the text if it has some
    // Whether its text shows translated: "inherit" (as its button), "always" or "disabled".
    std::string auto_translate_mode = "inherit";

    friend bool operator==(const OptionButtonItem&, const OptionButtonItem&) = default;
};
SLASH_REFLECT(OptionButtonItem, text, icon, id, disabled, separator, tooltip, auto_translate_mode)

// A list of items shown over everything at a point of the viewport: picked with a click, the arrow
// keys and ui_accept, or by typing the start of one. It shows while visible, which closes it again
// when an item is picked (as the hide_on_* fields say), a click lands outside it or ui_cancel is
// pressed. It emits about_to_popup, popup_hide, id_pressed and index_pressed (data {"id", "index"})
// and id_focused (data {"id"}), when the keys move to an item. Its theme items are PopupList's in
// the project's theme or its own.
struct PopupList {
    std::vector<PopupMenuItem> items;
    std::string theme; // project path of a .theme.json file; "" for none
    // "inherited", "application_locale", "ltr", "rtl" or "system_locale", as a Widget's
    std::string layout_direction = "inherited";
    Vec2 position; // its top left corner in the viewport, in pixels
    bool visible = false;
    bool hide_on_item_selection = true;
    bool hide_on_checkable_item_selection = true;
    bool allow_search = true; // typing the start of an item's text moves to it

    friend bool operator==(const PopupList&, const PopupList&) = default;
};
SLASH_COMPONENT(PopupList, items, position, visible, hide_on_item_selection,
                hide_on_checkable_item_selection, allow_search, theme, layout_direction)

// A button that shows the option picked and opens a list of them below it when pressed. Its text
// and icon are the selected option's. Picking one sets selected and emits item_selected (data
// {"index"}); moving to one with the keys emits item_focused.
struct Dropdown : Button {
    Dropdown() {
        toggles = true;
        alignment = "left";
        press_on = "press";
    }

    std::vector<OptionButtonItem> items;
    int selected = -1;               // the option shown, by index; -1 for none
    bool fit_to_longest_item = true; // as wide as its widest option, not only the one shown
    bool allow_reselect = false;     // picking the option already shown emits item_selected

    friend bool operator==(const Dropdown&, const Dropdown&) = default;
};
SLASH_COMPONENT(Dropdown, items, selected, fit_to_longest_item, allow_reselect, flat, alignment,
                overflow, wrap, clip_text, icon_alignment, vertical_icon_alignment, expand_icon,
                disabled, toggles, pressed, press_on, button_mask, hold_outside, button_group,
                shortcut, shortcut_feedback, text_direction, language)

// A flat button that opens a menu of items below it when pressed. Picking an item emits id_pressed
// and index_pressed (data {"id", "index"}) from the button; it emits about_to_popup and popup_hide
// as the menu opens and closes, and id_focused (data {"id"}) when the keys move to an item. With
// switch_on_hover, moving onto it while another MenuButton's menu is open opens its menu instead,
// as a menu bar does.
struct MenuButton : Button {
    MenuButton() {
        flat = true;
        toggles = true;
        press_on = "press";
    }

    std::vector<PopupMenuItem> items;
    bool switch_on_hover = false;

    friend bool operator==(const MenuButton&, const MenuButton&) = default;
};
SLASH_COMPONENT(MenuButton, items, switch_on_hover, text, icon, flat, alignment, overflow, wrap,
                clip_text, icon_alignment, vertical_icon_alignment, expand_icon, disabled, toggles,
                pressed, press_on, button_mask, hold_outside, button_group, shortcut,
                shortcut_feedback, text_direction, language)

// A button drawn with a texture per state.
struct ImageButton {
    std::vector<std::string> button_mask{"left"};
    std::vector<json::Value> shortcut;
    std::string texture_normal; // project paths of PNG, BMP or KTX2 files; "" for none
    std::string texture_pressed;
    std::string texture_hover;
    std::string texture_disabled;
    std::string texture_focused; // drawn over the others while it has focus
    std::string stretch_mode = "keep";
    std::string press_on = "release";
    std::string button_group;
    bool ignore_image_size = false;
    bool flip_h = false;
    bool flip_v = false;
    bool disabled = false;
    bool toggles = false;
    bool pressed = false;
    bool hold_outside = false;
    bool shortcut_feedback = true;

    friend bool operator==(const ImageButton&, const ImageButton&) = default;
};
SLASH_COMPONENT(ImageButton, texture_normal, texture_pressed, texture_hover, texture_disabled,
                texture_focused, ignore_image_size, stretch_mode, flip_h, flip_v, disabled, toggles,
                pressed, press_on, button_mask, hold_outside, button_group, shortcut,
                shortcut_feedback)

// A one-line text field: typed into while it has focus, with a caret, selection, undo, the
// clipboard, an input method's composition and the on-screen keyboard.
struct TextField {
    std::string text;
    std::string placeholder_text;   // shown, dimmed, while the text is empty
    std::string alignment = "left"; // "left", "center", "right" or "fill"
    int max_length = 0;             // characters; 0 for no limit
    bool editable = true;
    bool keep_editing_on_text_submit = false;
    bool expand_to_text_length = false; // its minimum width grows with the text
    bool backspace_deletes_composite_character_enabled = false;
    bool virtual_keyboard_enabled = true;
    bool virtual_keyboard_show_on_focus = true;
    std::string virtual_keyboard_type = "default";
    bool clear_button_enabled = false;
    bool shortcut_keys_enabled = true;
    bool selecting_enabled = true;
    bool deselect_on_focus_loss_enabled = true;
    bool drag_and_drop_selection_enabled = true; // the selection can be dragged elsewhere
    std::string right_icon; // project path of a PNG, BMP or KTX2 file; "" for none
    std::string icon_expand_mode = "original_size";
    float right_icon_scale = 1.0F;
    bool flat = false;
    bool select_all_on_focus = false;
    bool caret_blink = false;
    float caret_blink_interval = 0.65F;
    int caret_column = 0; // characters before the caret
    bool caret_force_displayed = false;
    bool caret_mid_grapheme = false;
    bool secret = false; // show each character as secret_character
    std::string secret_character = "\u2022";
    std::string text_direction = "auto"; // as Label's
    std::string language{};              // NOLINT(readability-redundant-member-init)

    friend bool operator==(const TextField&, const TextField&) = default;
};
SLASH_COMPONENT(TextField, text, placeholder_text, alignment, max_length, editable,
                keep_editing_on_text_submit, expand_to_text_length,
                backspace_deletes_composite_character_enabled, virtual_keyboard_enabled,
                virtual_keyboard_show_on_focus, virtual_keyboard_type, clear_button_enabled,
                shortcut_keys_enabled, selecting_enabled, deselect_on_focus_loss_enabled,
                drag_and_drop_selection_enabled, right_icon, icon_expand_mode, right_icon_scale,
                flat, select_all_on_focus, caret_blink, caret_blink_interval, caret_column,
                caret_force_displayed, caret_mid_grapheme, secret, secret_character, text_direction,
                language)

// One line's entry in a TextArea gutter: its text, icon and item color.
struct TextEditGutterLine {
    int line = 0;
    std::string text; // what a "string" gutter shows on the line
    std::string icon; // what an "icon" gutter shows: a PNG, BMP or KTX2 file, or a built-in icon
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const TextEditGutterLine&, const TextEditGutterLine&) = default;
};
SLASH_REFLECT(TextEditGutterLine, line, text, icon, color)

// A column left of a TextArea's text: text or an icon per line, kept with their lines as the text
// is edited.
struct TextEditGutter {
    std::string name;
    std::string type = "string"; // "string" or "icon"
    int width = 24;
    bool draw = true;
    std::vector<TextEditGutterLine> lines;

    friend bool operator==(const TextEditGutter&, const TextEditGutter&) = default;
};
SLASH_REFLECT(TextEditGutter, name, type, width, draw, lines)

// A text field of several lines: typed into while it has focus, with one caret, selection, undo,
// the clipboard, line wrapping and scrolling.
struct TextArea {
    std::string text;
    std::string placeholder_text; // shown, dimmed, while the text is empty
    bool editable = true;
    bool backspace_deletes_composite_character_enabled = false;
    bool shortcut_keys_enabled = true;
    bool selecting_enabled = true;
    bool deselect_on_focus_loss_enabled = true;
    bool drag_and_drop_selection_enabled = true;   // the selection can be dragged elsewhere
    bool empty_selection_clipboard_enabled = true; // cut and copy take the line
    std::string wrap_mode = "none";                // "none" or "boundary"
    std::string wrap = "word_smart";               // "arbitrary", "word" or "word_smart"
    bool tab_input_mode = true;                    // Tab types a tab instead of moving focus
    bool virtual_keyboard_enabled = true;
    bool virtual_keyboard_show_on_focus = true;
    bool scroll_past_end_of_file = false;
    double scroll_vertical = 0.0; // lines scrolled down, wrapped rows counted
    int scroll_horizontal = 0;    // pixels scrolled right
    bool scroll_fit_content_height = false;
    bool scroll_fit_content_width = false;
    std::string caret_type = "line"; // "line" or "block"
    bool caret_blink = false;
    float caret_blink_interval = 0.65F;
    bool caret_draw_when_editable_disabled = false;
    bool caret_move_on_right_click = true;
    bool caret_mid_grapheme = false;
    int caret_line = 0;   // the caret's line, from 0
    int caret_column = 0; // characters before the caret in its line
    bool highlight_current_line = false;
    bool draw_tabs = false;
    bool draw_spaces = false;
    bool highlight_all_occurrences = false; // mark the other copies of the selected text
    std::string search_text;                // marked wherever it occurs in view
    std::vector<std::string> search_flags;  // "match_case", "whole_words"
    std::string text_direction = "auto";    // as Label's
    std::string language{};                 // NOLINT(readability-redundant-member-init)
    std::vector<TextEditGutter> gutters;    // after a CodeEditor's, left to right

    friend bool operator==(const TextArea&, const TextArea&) = default;
};
SLASH_COMPONENT(TextArea, text, placeholder_text, editable,
                backspace_deletes_composite_character_enabled, shortcut_keys_enabled,
                selecting_enabled, deselect_on_focus_loss_enabled, drag_and_drop_selection_enabled,
                empty_selection_clipboard_enabled, wrap_mode, wrap, tab_input_mode,
                virtual_keyboard_enabled, virtual_keyboard_show_on_focus, scroll_past_end_of_file,
                scroll_vertical, scroll_horizontal, scroll_fit_content_height,
                scroll_fit_content_width, caret_type, caret_blink, caret_blink_interval,
                caret_draw_when_editable_disabled, caret_move_on_right_click, caret_mid_grapheme,
                caret_line, caret_column, highlight_current_line, draw_tabs, draw_spaces,
                highlight_all_occurrences, search_text, search_flags, text_direction, language,
                gutters)

// Colors the text of the TextArea on its entity as code: keywords, numbers, symbols, function
// names, members after a '.', and regions such as strings and comments that may run over several
// lines.
struct SyntaxColors {
    Vec4 number_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 symbol_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 function_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 member_variable_color{0.0F, 0.0F, 0.0F, 1.0F};
    std::map<std::string, Vec4> keyword_colors;
    std::map<std::string, Vec4> member_keyword_colors; // not after a '.'
    std::map<std::string, Vec4> color_regions;         // "start end", or "start" to the line's end

    friend bool operator==(const SyntaxColors&, const SyntaxColors&) = default;
};
SLASH_COMPONENT(SyntaxColors, number_color, symbol_color, function_color, member_variable_color,
                keyword_colors, member_keyword_colors, color_regions)

// Makes the TextArea on its entity a code editor: line numbers, and a gutter of breakpoints,
// bookmarks and executing lines, kept with their lines as the text is edited, and lines marking
// columns. Clicking the gutter toggles a breakpoint (a bookmark with Shift); clicking a line number
// selects the line.
struct CodeEditor {
    bool gutters_draw_breakpoints_gutter = false;
    bool gutters_draw_bookmarks = false;
    bool gutters_draw_executing_lines = false;
    bool gutters_draw_line_numbers = false;
    bool gutters_zero_pad_line_numbers = false;
    int gutters_line_numbers_min_digits = 3;
    std::vector<int> line_length_guidelines; // columns, the first drawn brighter
    std::vector<int> breakpointed_lines;
    std::vector<int> bookmarked_lines;
    std::vector<int> executing_lines;

    friend bool operator==(const CodeEditor&, const CodeEditor&) = default;
};
SLASH_COMPONENT(CodeEditor, gutters_draw_breakpoints_gutter, gutters_draw_bookmarks,
                gutters_draw_executing_lines, gutters_draw_line_numbers,
                gutters_zero_pad_line_numbers, gutters_line_numbers_min_digits,
                line_length_guidelines, breakpointed_lines, bookmarked_lines, executing_lines)

// Containers place the controls in their children lists, which ignore their anchors and
// offsets and are sized by their minimum sizes and size flags. An entity has at most one.

// Lays out its children in a row, or a column when vertical.
struct StackBox {
    std::string alignment = "begin"; // "begin", "center" or "end"
    bool vertical = false;

    friend bool operator==(const StackBox&, const StackBox&) = default;
};
SLASH_COMPONENT(StackBox, alignment, vertical)

// Lays out its children in a grid, left to right then top to bottom.
struct GridBox {
    int columns = 1;

    friend bool operator==(const GridBox&, const GridBox&) = default;
};
SLASH_COMPONENT(GridBox, columns)

// Fits its children in its rect less the theme's margins.
struct MarginBox {
    friend bool operator==(const MarginBox&, const MarginBox&) = default;
};
SLASH_COMPONENT(MarginBox)

// Centers its children at their minimum sizes.
struct CenterBox {
    bool use_top_left = false; // center them on its top-left corner instead

    friend bool operator==(const CenterBox&, const CenterBox&) = default;
};
SLASH_COMPONENT(CenterBox, use_top_left)

// Lays out its children in rows that wrap to its width, or columns that wrap to its height when
// vertical.
struct FlowBox {
    std::string alignment = "begin";             // "begin", "center" or "end"
    std::string last_wrap_alignment = "inherit"; // "inherit", "begin", "center" or "end"
    bool vertical = false;
    bool reverse_fill = false; // rows from the bottom up, or columns from the right

    friend bool operator==(const FlowBox&, const FlowBox&) = default;
};
SLASH_COMPONENT(FlowBox, alignment, last_wrap_alignment, vertical, reverse_fill)

// Draws the theme's "panel" style box and fits its children inside the style's margins.
struct PanelBox {
    friend bool operator==(const PanelBox&, const PanelBox&) = default;
};
SLASH_COMPONENT(PanelBox)

// Shows its children through its rect, scrolled, with scroll bars when they don't fit. Each child
// takes its minimum size, or the whole visible width or height on an axis its size flags expand.
// The wheel, the scroll bars and touch drags scroll it; it always clips its children. It emits
// scroll_started and scroll_ended around a drag.
struct ScrollBox {
    // Each axis's: "disabled" (no scrolling: it is as wide as its children), "auto" (a scroll
    // bar when they don't fit), "always", "never" (scrolls, with no bar) or "reserve" (as auto,
    // with room kept for the bar).
    std::string horizontal_scroll_mode = "auto";
    std::string vertical_scroll_mode = "auto";
    int scroll_horizontal = 0;                   // pixels scrolled right
    int scroll_vertical = 0;                     // pixels scrolled down
    float scroll_horizontal_custom_step = -1.0F; // what its bars' arrows step by; -1 for none
    float scroll_vertical_custom_step = -1.0F;
    int scroll_deadzone = 0;                   // pixels a touch moves before it scrolls
    bool follow_focus = false;                 // scroll to show a control inside it that gets focus
    bool scroll_horizontal_by_default = false; // the wheel scrolls across, and Shift+wheel down
    bool draw_focus_border = false;            // draw the focus style while it or a child has focus

    friend bool operator==(const ScrollBox&, const ScrollBox&) = default;
};
SLASH_COMPONENT(ScrollBox, follow_focus, draw_focus_border, scroll_horizontal, scroll_vertical,
                scroll_horizontal_custom_step, scroll_vertical_custom_step, horizontal_scroll_mode,
                vertical_scroll_mode, scroll_horizontal_by_default, scroll_deadzone)

// A property a NetSync replicates.
struct ReplicationProperty {
    // "Component/field", or part of one ("Transform2D/position/x"), on the synchronizer's root.
    std::string path;
    bool spawn = true; // sent with the entity when a NetSpawner spawns it
    // "never", "always" (in every sync, unreliably) or "on_change" (reliably, when it changes).
    std::string replication_mode = "always";

    friend bool operator==(const ReplicationProperty&, const ReplicationProperty&) = default;
};
SLASH_REFLECT(ReplicationProperty, path, spawn, replication_mode)

// Spawns, on every peer, the entities its multiplayer authority places under spawn_path that extend
// one of its spawnable scenes, and despawns them when they go.
struct NetSpawner {
    std::vector<std::string> spawnable_scenes;
    entt::entity spawn_path{entt::null}; // the entity whose Transform2D or 3D children it watches
    int spawn_limit = 0;                 // 0 for none

    friend bool operator==(const NetSpawner&, const NetSpawner&) = default;
};
SLASH_COMPONENT(NetSpawner, spawnable_scenes, spawn_path, spawn_limit)

// Replicates its root entity's properties from its multiplayer authority to the other peers.
struct NetSync {
    entt::entity root_path{entt::null}; // the entity it replicates; null for its own
    double replication_interval = 0.0;  // seconds between syncs; 0 for every tick
    double delta_interval = 0.0;        // seconds between looks for changes; 0 for every tick
    bool public_visibility = true;
    std::string visibility_update_mode = "idle"; // "idle", "physics" or "none"
    std::vector<ReplicationProperty> properties;

    friend bool operator==(const NetSync&, const NetSync&) = default;
};
SLASH_COMPONENT(NetSync, root_path, replication_interval, delta_interval, public_visibility,
                visibility_update_mode, properties)

// Client-side prediction, as Unreal's predicted character movement: the server owns the entity,
// a client (its controller) drives it with inputs. The controller runs each input through the
// prediction function at once and sends it to the server, which runs it too and sends back its
// state, the fields named in state, with the last input it ran. The controller compares that with
// what it had predicted then and, when they differ by more than tolerance, takes the server's
// state and runs the inputs since again. Other peers show the server's states interpolation
// seconds behind, blended between them. net::Multiplayer::add_prediction names the functions.
struct NetPredict {
    std::string function;           // the prediction function, as add_prediction named it
    int controller = 0;             // the peer whose inputs drive it; 0 for the server's own
    std::vector<std::string> state; // what the server sends: "Component/field" paths
    float tolerance = 0.01F;        // the largest difference taken as a right prediction
    int history = 64;               // the most inputs kept waiting for the server
    float interpolation = 0.1F;     // seconds other peers show it behind the server
    bool enabled = true;

    friend bool operator==(const NetPredict&, const NetPredict&) = default;
};
SLASH_COMPONENT(NetPredict, function, controller, state, tolerance, history, interpolation, enabled)

// Lag compensation: the server keeps where the entity was over the last seconds, so
// net::Multiplayer::rewind can put it back where a client saw it when checking that client's
// shot.
struct NetRewind {
    float seconds = 1.0F; // how far back the server keeps its place

    friend bool operator==(const NetRewind&, const NetRewind&) = default;
};
SLASH_COMPONENT(NetRewind, seconds)

// The components' C++ names before they were renamed (November 2026;
// slash/world/aliases.hpp), so games' code keeps compiling, with a warning that names
// the new one.
using AnimatableBody2D [[deprecated("renamed MovingBody2D")]] = MovingBody2D;
using AnimatableBody3D [[deprecated("renamed MovingBody3D")]] = MovingBody3D;
using AnimatedSprite2D [[deprecated("renamed Flipbook2D")]] = Flipbook2D;
using AnimationPlayer [[deprecated("renamed Animator")]] = Animator;
using AnimationTree [[deprecated("renamed AnimationGraph")]] = AnimationGraph;
using Area2D [[deprecated("renamed Zone2D")]] = Zone2D;
using Area3D [[deprecated("renamed Zone3D")]] = Zone3D;
using AudioListener2D [[deprecated("renamed Listener2D")]] = Listener2D;
using AudioListener3D [[deprecated("renamed Listener3D")]] = Listener3D;
using AudioStreamPlayer [[deprecated("renamed SoundPlayer")]] = SoundPlayer;
using AudioStreamPlayer2D [[deprecated("renamed SoundPlayer2D")]] = SoundPlayer2D;
using AudioStreamPlayer3D [[deprecated("renamed SoundPlayer3D")]] = SoundPlayer3D;
using BoneAttachment3D [[deprecated("renamed BoneSocket3D")]] = BoneSocket3D;
using BoxContainer [[deprecated("renamed StackBox")]] = StackBox;
using BoxMesh [[deprecated("renamed BoxGeometry")]] = BoxGeometry;
using CCDIK3D [[deprecated("renamed CcdIK3D")]] = CcdIK3D;
using CPUParticles2D [[deprecated("renamed Emitter2D")]] = Emitter2D;
using CPUParticles3D [[deprecated("renamed Emitter3D")]] = Emitter3D;
using CSGBox3D [[deprecated("renamed SolidBox3D")]] = SolidBox3D;
using CSGCombiner3D [[deprecated("renamed SolidGroup3D")]] = SolidGroup3D;
using CSGCylinder3D [[deprecated("renamed SolidCylinder3D")]] = SolidCylinder3D;
using CSGMesh3D [[deprecated("renamed SolidMesh3D")]] = SolidMesh3D;
using CSGPolygon3D [[deprecated("renamed SolidExtrusion3D")]] = SolidExtrusion3D;
using CSGSphere3D [[deprecated("renamed SolidSphere3D")]] = SolidSphere3D;
using CSGTorus3D [[deprecated("renamed SolidTorus3D")]] = SolidTorus3D;
using CameraAttributesPractical [[deprecated("renamed CameraLens")]] = CameraLens;
using CanvasLayer [[deprecated("renamed ScreenLayer")]] = ScreenLayer;
using CanvasModulate [[deprecated("renamed AmbientTint2D")]] = AmbientTint2D;
using CapsuleMesh [[deprecated("renamed CapsuleGeometry")]] = CapsuleGeometry;
using CenterContainer [[deprecated("renamed CenterBox")]] = CenterBox;
using CharacterBody2D [[deprecated("renamed CharacterMover2D")]] = CharacterMover2D;
using CharacterBody3D [[deprecated("renamed CharacterMover3D")]] = CharacterMover3D;
using CheckButton [[deprecated("renamed ToggleSwitch")]] = ToggleSwitch;
using CodeEdit [[deprecated("renamed CodeEditor")]] = CodeEditor;
using CodeHighlighter [[deprecated("renamed SyntaxColors")]] = SyntaxColors;
using CollisionPolygon2D [[deprecated("renamed PolygonCollider2D")]] = PolygonCollider2D;
using CollisionShape2D [[deprecated("renamed Collider2D")]] = Collider2D;
using CollisionShape3D [[deprecated("renamed Collider3D")]] = Collider3D;
using ColorRect [[deprecated("renamed ColorFill")]] = ColorFill;
using ConeTwistJoint3D [[deprecated("renamed ConeJoint3D")]] = ConeJoint3D;
using Control [[deprecated("renamed Widget")]] = Widget;
using CopyTransformModifier3D [[deprecated("renamed BoneCopy3D")]] = BoneCopy3D;
using CylinderMesh [[deprecated("renamed CylinderGeometry")]] = CylinderGeometry;
using DampedSpringJoint2D [[deprecated("renamed SpringJoint2D")]] = SpringJoint2D;
using DirectionalLight2D [[deprecated("renamed SunLight2D")]] = SunLight2D;
using DirectionalLight3D [[deprecated("renamed SunLight3D")]] = SunLight3D;
using FABRIK3D [[deprecated("renamed FabrikIK3D")]] = FabrikIK3D;
using FlowContainer [[deprecated("renamed FlowBox")]] = FlowBox;
using FogMaterial [[deprecated("renamed FogVolumeLook")]] = FogVolumeLook;
using GPUParticles2D [[deprecated("renamed GpuEmitter2D")]] = GpuEmitter2D;
using GPUParticles3D [[deprecated("renamed GpuEmitter3D")]] = GpuEmitter3D;
using GPUParticlesAttractorBox3D [[deprecated("renamed ParticleAttractorBox3D")]] =
    ParticleAttractorBox3D;
using GPUParticlesAttractorSphere3D [[deprecated("renamed ParticleAttractorSphere3D")]] =
    ParticleAttractorSphere3D;
using GPUParticlesAttractorVectorField3D [[deprecated("renamed ParticleFlowField3D")]] =
    ParticleFlowField3D;
using GPUParticlesCollisionBox3D [[deprecated("renamed ParticleColliderBox3D")]] =
    ParticleColliderBox3D;
using GPUParticlesCollisionHeightField3D [[deprecated("renamed ParticleColliderHeight3D")]] =
    ParticleColliderHeight3D;
using GPUParticlesCollisionSDF3D [[deprecated("renamed ParticleColliderSdf3D")]] =
    ParticleColliderSdf3D;
using GPUParticlesCollisionSphere3D [[deprecated("renamed ParticleColliderSphere3D")]] =
    ParticleColliderSphere3D;
using GaussianSplat3D [[deprecated("renamed Splat3D")]] = Splat3D;
using Generic6DOFJoint3D [[deprecated("renamed SixAxisJoint3D")]] = SixAxisJoint3D;
using GridContainer [[deprecated("renamed GridBox")]] = GridBox;
using GridMap [[deprecated("renamed BlockMap3D")]] = BlockMap3D;
using GrooveJoint2D [[deprecated("renamed TrackJoint2D")]] = TrackJoint2D;
using HTerrain [[deprecated("renamed Terrain3D")]] = Terrain3D;
using HairInstance3D [[deprecated("renamed Hair3D")]] = Hair3D;
using LightOccluder2D [[deprecated("renamed Occluder2D")]] = Occluder2D;
using LightmapGI [[deprecated("renamed BakedLighting3D")]] = BakedLighting3D;
using LightmapProbe [[deprecated("renamed LightProbe3D")]] = LightProbe3D;
using LineEdit [[deprecated("renamed TextField")]] = TextField;
using LookAtModifier3D [[deprecated("renamed BoneLookAt3D")]] = BoneLookAt3D;
using MarginContainer [[deprecated("renamed MarginBox")]] = MarginBox;
using MeshInstance3D [[deprecated("renamed Model3D")]] = Model3D;
using MultiMeshInstance3D [[deprecated("renamed ModelInstances3D")]] = ModelInstances3D;
using MultiplayerSpawner [[deprecated("renamed NetSpawner")]] = NetSpawner;
using MultiplayerSynchronizer [[deprecated("renamed NetSync")]] = NetSync;
using NavigationAgent2D [[deprecated("renamed NavAgent2D")]] = NavAgent2D;
using NavigationAgent3D [[deprecated("renamed NavAgent3D")]] = NavAgent3D;
using NavigationLink2D [[deprecated("renamed NavLink2D")]] = NavLink2D;
using NavigationLink3D [[deprecated("renamed NavLink3D")]] = NavLink3D;
using NavigationObstacle2D [[deprecated("renamed NavObstacle2D")]] = NavObstacle2D;
using NavigationObstacle3D [[deprecated("renamed NavObstacle3D")]] = NavObstacle3D;
using NavigationRegion2D [[deprecated("renamed NavArea2D")]] = NavArea2D;
using NavigationRegion3D [[deprecated("renamed NavArea3D")]] = NavArea3D;
using NinePatchRect [[deprecated("renamed NineSlice")]] = NineSlice;
using OccluderInstance3D [[deprecated("renamed Occluder3D")]] = Occluder3D;
using OmniLight3D [[deprecated("renamed PointLight3D")]] = PointLight3D;
using OptionButton [[deprecated("renamed Dropdown")]] = Dropdown;
using PanelContainer [[deprecated("renamed PanelBox")]] = PanelBox;
using PanoramaSkyMaterial [[deprecated("renamed SkyPanorama")]] = SkyPanorama;
using Path2D [[deprecated("renamed Spline2D")]] = Spline2D;
using Path3D [[deprecated("renamed Spline3D")]] = Spline3D;
using PathFollow2D [[deprecated("renamed SplineFollower2D")]] = SplineFollower2D;
using PathFollow3D [[deprecated("renamed SplineFollower3D")]] = SplineFollower3D;
using PhysicalBone3D [[deprecated("renamed SimulatedBone3D")]] = SimulatedBone3D;
using PhysicalBoneSimulator3D [[deprecated("renamed BoneSimulation3D")]] = BoneSimulation3D;
using PhysicalSkyMaterial [[deprecated("renamed SkyScattering")]] = SkyScattering;
using PlaneMesh [[deprecated("renamed PlaneGeometry")]] = PlaneGeometry;
using PopupMenu [[deprecated("renamed PopupList")]] = PopupList;
using PrismMesh [[deprecated("renamed PrismGeometry")]] = PrismGeometry;
using ProceduralSkyMaterial [[deprecated("renamed SkyGradient")]] = SkyGradient;
using QuadMesh [[deprecated("renamed QuadGeometry")]] = QuadGeometry;
using ScrollContainer [[deprecated("renamed ScrollBox")]] = ScrollBox;
using SliderJoint3D [[deprecated("renamed SlideJoint3D")]] = SlideJoint3D;
using SphereMesh [[deprecated("renamed SphereGeometry")]] = SphereGeometry;
using StandardMaterial3D [[deprecated("renamed Surface3D")]] = Surface3D;
using TextEdit [[deprecated("renamed TextArea")]] = TextArea;
using TextureButton [[deprecated("renamed ImageButton")]] = ImageButton;
using TextureRect [[deprecated("renamed Picture")]] = Picture;
using TileMapLayer [[deprecated("renamed TileLayer2D")]] = TileLayer2D;
using TorusMesh [[deprecated("renamed TorusGeometry")]] = TorusGeometry;
using VehicleBody3D [[deprecated("renamed WheeledBody3D")]] = WheeledBody3D;
using VehicleWheel3D [[deprecated("renamed Wheel3D")]] = Wheel3D;
using VideoStreamPlayer [[deprecated("renamed Video")]] = Video;
using VoxelGI [[deprecated("renamed VoxelLighting3D")]] = VoxelLighting3D;
using WorldEnvironment [[deprecated("renamed Environment3D")]] = Environment3D;
using XRFaceModifier3D [[deprecated("renamed XRFace3D")]] = XRFace3D;

} // namespace slash::world
