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

namespace slash::world {

class ComponentRegistry;

struct Transform2D {
    Vec2 position;
    float rotation = 0.0F;
    Vec2 scale{1.0F, 1.0F};
    float skew = 0.0F;
    bool top_level = false;
    std::vector<entt::entity> children;
};
SLASH_COMPONENT(Transform2D, position, rotation, scale, skew, top_level, children)

struct Transform3D {
    Vec3 position;
    Vec3 rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};
    bool visible = true;
    bool top_level = false;
    std::vector<entt::entity> children;

    friend bool operator==(const Transform3D&, const Transform3D&) = default;
};
SLASH_COMPONENT(Transform3D, position, rotation, scale, visible, top_level, children)

struct Model3D {
    std::string mesh;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";
    std::string lighting_mode = "static";
    float lightmap_texel_scale = 1.0F;
    float lod_bias = 1.0F;
    bool virtualized = false;
    bool skip_occlusion = false;
    std::string material;
    std::map<std::string, json::Value> material_params;
    std::map<std::string, float> blend_shapes;

    friend bool operator==(const Model3D&, const Model3D&) = default;
};
SLASH_COMPONENT(Model3D, mesh, layers, cast_shadow, lighting_mode, lightmap_texel_scale, lod_bias,
                virtualized, skip_occlusion, material, material_params, blend_shapes)

struct VisibilityRange3D {
    float begin = 0.0F;
    float end = 0.0F;
    entt::entity parent = entt::null;

    friend bool operator==(const VisibilityRange3D&, const VisibilityRange3D&) = default;
};
SLASH_COMPONENT(VisibilityRange3D, begin, end, parent)

struct MeshBlend3D {
    bool enabled = true;
    std::string profile = "medium";
    float size = 0.0F;
    float sharpness = 0.0F;
    float noise = -1.0F;
    float bias = 0.0F;
    float strength = 1.0F;
    std::uint32_t group = 0;
    std::uint32_t blend_layers = 1;
    std::uint32_t blend_mask = 0xFFFFFFFFU;

    friend bool operator==(const MeshBlend3D&, const MeshBlend3D&) = default;
};
SLASH_COMPONENT(MeshBlend3D, enabled, profile, size, sharpness, noise, bias, strength, group,
                blend_layers, blend_mask)

struct MultiMeshInstance {
    Vec3 position;
    Vec3 rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};

    friend bool operator==(const MultiMeshInstance&, const MultiMeshInstance&) = default;
};
SLASH_REFLECT(MultiMeshInstance, position, rotation, scale)

struct ModelInstances3D {
    std::string mesh;
    std::vector<MultiMeshInstance> instances;
    int visible_instance_count = -1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";
    float lod_bias = 1.0F;

    friend bool operator==(const ModelInstances3D&, const ModelInstances3D&) = default;
};
SLASH_COMPONENT(ModelInstances3D, mesh, instances, visible_instance_count, layers, cast_shadow,
                lod_bias)

struct FoliageGroup3D {
    std::string type;
    std::vector<float> instances;

    friend bool operator==(const FoliageGroup3D&, const FoliageGroup3D&) = default;
};
SLASH_REFLECT(FoliageGroup3D, type, instances)

struct Foliage3D {
    std::vector<FoliageGroup3D> groups;
    std::uint32_t layers = 1;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float lod_bias = 1.0F;

    friend bool operator==(const Foliage3D&, const Foliage3D&) = default;
};
SLASH_COMPONENT(Foliage3D, groups, layers, collision_layer, collision_mask, lod_bias)

struct Skeleton3D {
    std::map<std::string, Vec3> bone_positions;
    std::map<std::string, Vec3> bone_rotations;
    std::map<std::string, Vec3> bone_scales;
    bool show_rest_only = false;

    friend bool operator==(const Skeleton3D&, const Skeleton3D&) = default;
};
SLASH_COMPONENT(Skeleton3D, bone_positions, bone_rotations, bone_scales, show_rest_only)

struct TwoBoneIKSetting {
    std::string root_bone;
    std::string middle_bone;
    std::string end_bone;
    std::string end_bone_direction = "from_parent";
    std::string pole_direction = "none";
    Vec3 pole_direction_vector;
    float end_bone_length = 0.0F;
    entt::entity target{entt::null};
    entt::entity pole{entt::null};
    bool use_virtual_end = false;
    bool extend_end_bone = false;

    friend bool operator==(const TwoBoneIKSetting&, const TwoBoneIKSetting&) = default;
};
SLASH_REFLECT(TwoBoneIKSetting, root_bone, middle_bone, end_bone, use_virtual_end, extend_end_bone,
              end_bone_direction, end_bone_length, target, pole, pole_direction,
              pole_direction_vector)

struct TwoBoneIK3D {
    std::vector<TwoBoneIKSetting> settings;
    float influence = 1.0F;
    bool active = true;
    bool mutable_bone_axes = true;

    friend bool operator==(const TwoBoneIK3D&, const TwoBoneIK3D&) = default;
};
SLASH_COMPONENT(TwoBoneIK3D, settings, active, influence, mutable_bone_axes)

struct ChainIKJoint {
    std::string rotation_axis = "all";
    std::string limitation;
    std::string limitation_right_axis = "none";
    Vec3 rotation_axis_vector{1.0F, 0.0F, 0.0F};
    Vec3 limitation_right_axis_vector{1.0F, 0.0F, 0.0F};
    Vec3 limitation_rotation_offset;
    float limitation_angle = 1.5707964F;

    friend bool operator==(const ChainIKJoint&, const ChainIKJoint&) = default;
};
SLASH_REFLECT(ChainIKJoint, rotation_axis, rotation_axis_vector, limitation, limitation_angle,
              limitation_right_axis, limitation_right_axis_vector, limitation_rotation_offset)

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

struct IterativeIK3D {
    std::vector<ChainIKSetting> settings;
    double min_distance = 0.001;
    double angular_delta_limit = 0.03490658503988659;
    int max_iterations = 4;
    float influence = 1.0F;
    bool active = true;
    bool mutable_bone_axes = true;
    bool deterministic = false;

    friend bool operator==(const IterativeIK3D&, const IterativeIK3D&) = default;
};

struct FabrikIK3D : IterativeIK3D {
    friend bool operator==(const FabrikIK3D&, const FabrikIK3D&) = default;
};
SLASH_COMPONENT(FabrikIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

struct CcdIK3D : IterativeIK3D {
    friend bool operator==(const CcdIK3D&, const CcdIK3D&) = default;
};
SLASH_COMPONENT(CcdIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

struct JacobianIK3D : IterativeIK3D {
    friend bool operator==(const JacobianIK3D&, const JacobianIK3D&) = default;
};
SLASH_COMPONENT(JacobianIK3D, settings, active, influence, mutable_bone_axes, max_iterations,
                min_distance, angular_delta_limit, deterministic)

struct BoneLookAt3D {
    std::string bone;
    entt::entity target{entt::null};
    std::string forward_axis = "plus_z";
    std::string primary_rotation_axis = "y";
    bool use_secondary_rotation = true;
    bool relative = true;
    std::string origin_from = "self";
    std::string origin_bone;
    entt::entity origin_entity{entt::null};
    Vec3 origin_offset;
    float origin_safe_margin = 0.1F;
    float duration = 0.0F;
    std::string transition_type = "linear";
    std::string ease_type = "in";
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

struct CopyTransformSetting {
    float amount = 1.0F;
    std::string apply_bone;
    std::string reference_type = "bone";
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
    bool relative = true;
    bool additive = false;

    friend bool operator==(const CopyTransformSetting&, const CopyTransformSetting&) = default;
};
SLASH_REFLECT(CopyTransformSetting, amount, apply_bone, reference_type, reference_bone,
              reference_node, copy_position, copy_rotation, copy_scale, axis_x_enabled,
              axis_y_enabled, axis_z_enabled, axis_x_inverted, axis_y_inverted, axis_z_inverted,
              relative, additive)

struct BoneCopy3D {
    std::vector<CopyTransformSetting> settings;
    float influence = 1.0F;
    bool active = true;

    friend bool operator==(const BoneCopy3D&, const BoneCopy3D&) = default;
};
SLASH_COMPONENT(BoneCopy3D, settings, influence, active)

struct BoneSocket3D {
    std::string bone_name;
    entt::entity skeleton_entity{entt::null};

    friend bool operator==(const BoneSocket3D&, const BoneSocket3D&) = default;
};
SLASH_COMPONENT(BoneSocket3D, bone_name, skeleton_entity)

struct BoxGeometry {
    Vec3 size{1.0F, 1.0F, 1.0F};
    int subdivide_width = 0;
    int subdivide_height = 0;
    int subdivide_depth = 0;
    bool flip_faces = false;

    friend bool operator==(const BoxGeometry&, const BoxGeometry&) = default;
};
SLASH_COMPONENT(BoxGeometry, size, subdivide_width, subdivide_height, subdivide_depth, flip_faces)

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

struct CapsuleGeometry {
    float radius = 0.5F;
    float height = 2.0F;
    int radial_segments = 64;
    int rings = 8;
    bool flip_faces = false;

    friend bool operator==(const CapsuleGeometry&, const CapsuleGeometry&) = default;
};
SLASH_COMPONENT(CapsuleGeometry, radius, height, radial_segments, rings, flip_faces)

struct PlaneGeometry {
    Vec2 size{2.0F, 2.0F};
    int subdivide_width = 0;
    int subdivide_depth = 0;
    Vec3 center_offset;
    std::string orientation = "y";
    bool flip_faces = false;

    friend bool operator==(const PlaneGeometry&, const PlaneGeometry&) = default;
};
SLASH_COMPONENT(PlaneGeometry, size, subdivide_width, subdivide_depth, center_offset, orientation,
                flip_faces)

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

struct TorusGeometry {
    float inner_radius = 0.5F;
    float outer_radius = 1.0F;
    int rings = 64;
    int ring_segments = 32;
    bool flip_faces = false;

    friend bool operator==(const TorusGeometry&, const TorusGeometry&) = default;
};
SLASH_COMPONENT(TorusGeometry, inner_radius, outer_radius, rings, ring_segments, flip_faces)

struct Surface3D {
    std::string transparency = "disabled";
    float alpha_scissor_threshold = 0.5F;
    float alpha_hash_scale = 1.0F;
    std::string blend_mode = "mix";
    std::string cull_mode = "back";
    std::string shading = "per_pixel";
    bool vertex_color_use_as_albedo = false;
    Vec4 albedo_color{1.0F, 1.0F, 1.0F, 1.0F};
    std::string albedo_texture;
    float metallic = 0.0F;
    float metallic_specular = 0.5F;
    std::string metallic_texture;
    std::string metallic_texture_channel = "red";
    float roughness = 1.0F;
    std::string roughness_texture;
    std::string roughness_texture_channel = "red";
    bool emission_enabled = false;
    Vec4 emission{0.0F, 0.0F, 0.0F, 1.0F};
    float emission_energy_multiplier = 1.0F;
    float emission_intensity = 1000.0F;
    std::string emission_texture;
    bool normal_enabled = false;
    float normal_scale = 1.0F;
    float rim = 1.0F;
    float rim_tint = 0.5F;
    float clearcoat = 1.0F;
    float clearcoat_roughness = 0.5F;
    float anisotropy = 0.0F;
    float subsurface_strength = 0.0F;
    Vec4 subsurface_transmittance_color{1.0F, 1.0F, 1.0F, 1.0F};
    float subsurface_transmittance_depth = 0.1F;
    float subsurface_transmittance_boost = 0.0F;
    int particles_anim_h_frames = 1;
    int particles_anim_v_frames = 1;
    std::string normal_texture;
    Vec3 uv_scale{1.0F, 1.0F, 1.0F};
    Vec3 uv_offset;
    std::string filter = "linear_with_mipmaps";
    std::string billboard = "disabled";
    std::string look = "standard";
    std::string scatter_texture;
    std::string cavity_texture;
    std::string detail_normal_texture;
    float skin_roughness_2 = 0.25F;
    float skin_lobe_mix = 0.85F;
    float scatter_distance_mm = 3.6F;
    float cavity_strength = 0.6F;
    float detail_normal_scale = 0.4F;
    float detail_uv_scale = 40.0F;
    float detail_fade_m = 0.5F;
    float eye_ior = 1.376F;
    float eye_iris_radius_mm = 6.0F;
    float eye_iris_depth_mm = 2.5F;
    float eye_pupil = 0.35F;
    float eye_limbus_mm = 0.5F;
    float eye_radius_mm = 12.0F;
    bool repeat = true;
    bool disable_fog = false;
    bool billboard_keep_scale = false;
    bool particles_anim_loop = false;
    bool rim_enabled = false;
    bool clearcoat_enabled = false;
    bool anisotropy_enabled = false;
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
                subsurface_transmittance_boost, look, skin_roughness_2, skin_lobe_mix,
                scatter_distance_mm, scatter_texture, cavity_texture, cavity_strength,
                detail_normal_texture, detail_normal_scale, detail_uv_scale, detail_fade_m, eye_ior,
                eye_iris_radius_mm, eye_iris_depth_mm, eye_pupil, eye_limbus_mm, eye_radius_mm)

struct Camera3D {
    std::string projection = "perspective";
    std::string keep_aspect = "height";
    float fov = 75.0F;
    float size = 1.0F;
    float near = 0.05F;
    float far = 4000.0F;
    float h_offset = 0.0F;
    float v_offset = 0.0F;
    bool current = false;
    std::uint32_t layer_filter = 0xFFFFFU;
    std::string doppler_tracking = "disabled";
    std::string compositor{}; // NOLINT(readability-redundant-member-init)

    friend bool operator==(const Camera3D&, const Camera3D&) = default;
};
SLASH_COMPONENT(Camera3D, projection, keep_aspect, fov, size, near, far, h_offset, v_offset,
                current, layer_filter, doppler_tracking, compositor)

struct XROrigin3D {
    float world_scale = 1.0F;
    bool current = false;

    friend bool operator==(const XROrigin3D&, const XROrigin3D&) = default;
};
SLASH_COMPONENT(XROrigin3D, world_scale, current)

struct XRNode3D {
    std::string tracker;
    std::string pose = "default";
    bool show_when_tracked = false;

    friend bool operator==(const XRNode3D&, const XRNode3D&) = default;
};

struct XRController3D : XRNode3D {
    friend bool operator==(const XRController3D&, const XRController3D&) = default;
};
SLASH_COMPONENT(XRController3D, tracker, pose, show_when_tracked)

struct XRAnchor3D : XRNode3D {
    friend bool operator==(const XRAnchor3D&, const XRAnchor3D&) = default;
};
SLASH_COMPONENT(XRAnchor3D, tracker, pose, show_when_tracked)

struct XRCamera3D {
    friend bool operator==(const XRCamera3D&, const XRCamera3D&) = default;
};
SLASH_COMPONENT(XRCamera3D)

struct XRFace3D {
    std::string face_tracker = "/user/face_tracker";
    std::string target;

    friend bool operator==(const XRFace3D&, const XRFace3D&) = default;
};
SLASH_COMPONENT(XRFace3D, face_tracker, target)

struct SunLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;
    std::uint32_t lit_layers = 0xFFFFFFFFU;
    bool shadow_enabled = false;
    float shadow_bias = 0.1F;
    float shadow_normal_bias = 2.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    std::string directional_shadow_mode = "parallel_4_splits";
    float directional_shadow_split_1 = 0.1F;
    float directional_shadow_split_2 = 0.2F;
    float directional_shadow_split_3 = 0.5F;
    bool directional_shadow_blend_splits = false;
    float directional_shadow_fade_start = 0.8F;
    float directional_shadow_max_distance = 100.0F;
    float directional_shadow_pancake_size = 20.0F;
    float light_angular_distance = 0.0F;
    std::string sky_mode = "light_and_sky";
    float light_indirect_energy = 1.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    float light_volumetric_fog_energy = 1.0F;
    float shadow_transmittance_bias = 0.05F;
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

struct PointLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;
    std::uint32_t lit_layers = 0xFFFFFFFFU;
    float omni_range = 5.0F;
    float omni_attenuation = 1.0F;
    bool shadow_enabled = false;
    float shadow_bias = 0.1F;
    float shadow_normal_bias = 1.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    float light_indirect_energy = 1.0F;
    float light_size = 0.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    float light_volumetric_fog_energy = 1.0F;
    float shadow_transmittance_bias = 0.05F;
    float light_temperature = 6500.0F;
    float light_intensity_lumens = 1000.0F;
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

struct SpotLight3D {
    Vec4 light_color{1.0F, 1.0F, 1.0F, 1.0F};
    float light_energy = 1.0F;
    float light_specular = 0.5F;
    bool light_negative = false;
    std::uint32_t lit_layers = 0xFFFFFFFFU;
    float spot_range = 5.0F;
    float spot_attenuation = 1.0F;
    float spot_angle = 45.0F;
    float spot_angle_attenuation = 1.0F;
    bool shadow_enabled = false;
    float shadow_bias = 0.03F;
    float shadow_normal_bias = 1.0F;
    bool shadow_reverse_cull_face = false;
    float shadow_opacity = 1.0F;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    float light_indirect_energy = 1.0F;
    float light_size = 0.0F;
    std::string light_bake_mode = "dynamic";
    float shadow_blur = 1.0F;
    float light_volumetric_fog_energy = 1.0F;
    float shadow_transmittance_bias = 0.05F;
    float light_temperature = 6500.0F;
    float light_intensity_lumens = 1000.0F;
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
    float sun_angle_max = 30.0F;
    float sun_curve = 0.15F;
    bool use_debanding = true;
    float energy_multiplier = 1.0F;

    friend bool operator==(const SkyGradient&, const SkyGradient&) = default;
};
SLASH_COMPONENT(SkyGradient, sky_top_color, sky_horizon_color, sky_curve, sky_energy_multiplier,
                sky_cover, sky_cover_tint, ground_bottom_color, ground_horizon_color, ground_curve,
                ground_energy_multiplier, sun_angle_max, sun_curve, use_debanding,
                energy_multiplier)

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

struct SkyPanorama {
    std::string panorama;
    bool filter = true;
    float energy_multiplier = 1.0F;

    friend bool operator==(const SkyPanorama&, const SkyPanorama&) = default;
};
SLASH_COMPONENT(SkyPanorama, panorama, filter, energy_multiplier)

struct SkyAtmosphere {
    float planet_radius = 6360.0F;
    float atmosphere_height = 100.0F;
    float altitude = 0.0F;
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

struct ReflectionProbe {
    std::string update_mode = "once";
    float intensity = 1.0F;
    float blend_distance = 1.0F;
    float max_distance = 0.0F;
    Vec3 size{20.0F, 20.0F, 20.0F};
    Vec3 origin_offset;
    bool box_projection = false;
    bool interior = false;
    bool enable_shadows = false;
    std::uint32_t layer_filter = 0xFFFFF;
    std::uint32_t reflection_mask = 0xFFFFF;
    float mesh_lod_threshold = 1.0F;
    std::string ambient_mode = "environment";
    Vec4 ambient_color{0.0F, 0.0F, 0.0F, 1.0F};
    float ambient_color_energy = 1.0F;
};
SLASH_COMPONENT(ReflectionProbe, update_mode, intensity, blend_distance, max_distance, size,
                origin_offset, box_projection, interior, enable_shadows, layer_filter,
                reflection_mask, mesh_lod_threshold, ambient_mode, ambient_color,
                ambient_color_energy)

struct BakedLighting3D {
    std::string quality = "medium";
    bool supersampling = false;
    float supersampling_factor = 2.0F;
    int bounces = 3;
    float bounce_indirect_energy = 1.0F;
    bool use_texture_for_bounces = true;
    bool interior = false;
    bool use_denoiser = true;
    float denoiser_strength = 0.1F;
    int denoiser_range = 10;
    float bias = 0.0005F;
    float texel_scale = 1.0F;
    int max_texture_size = 16384;
    std::string environment_mode = "scene";
    Vec4 environment_custom_color{1.0F, 1.0F, 1.0F, 1.0F};
    float environment_custom_energy = 1.0F;
    std::string camera_attributes;
    std::string generate_probes_subdiv = "8";
    std::string light_data;

    friend bool operator==(const BakedLighting3D&, const BakedLighting3D&) = default;
};
SLASH_COMPONENT(BakedLighting3D, quality, supersampling, supersampling_factor, bounces,
                bounce_indirect_energy, use_texture_for_bounces, interior, use_denoiser,
                denoiser_strength, denoiser_range, bias, texel_scale, max_texture_size,
                environment_mode, environment_custom_color, environment_custom_energy,
                camera_attributes, generate_probes_subdiv, light_data)

struct LightProbe3D {
    friend bool operator==(const LightProbe3D&, const LightProbe3D&) = default;
};
SLASH_COMPONENT(LightProbe3D)

struct VoxelLighting3D {
    std::string subdiv = "128";
    Vec3 size{20.0F, 20.0F, 20.0F};
    std::string camera_attributes;
    std::string data;
    float dynamic_range = 2.0F;
    float energy = 1.0F;
    float bias = 1.5F;
    float normal_bias = 0.0F;
    float propagation = 0.5F;
    bool use_two_bounces = true;
    bool interior = false;

    friend bool operator==(const VoxelLighting3D&, const VoxelLighting3D&) = default;
};
SLASH_COMPONENT(VoxelLighting3D, subdiv, size, camera_attributes, data, dynamic_range, energy, bias,
                normal_bias, propagation, use_two_bounces, interior)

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

struct Decal {
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string texture_albedo;
    std::string texture_normal;
    std::string texture_orm;
    std::string texture_emission;
    float emission_energy = 1.0F;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    float albedo_mix = 1.0F;
    float normal_fade = 0.0F;
    float upper_fade = 0.3F;
    float lower_fade = 0.3F;
    bool distance_fade_enabled = false;
    float distance_fade_begin = 40.0F;
    float distance_fade_length = 10.0F;
    std::uint32_t layer_filter = 0xFFFFF;
    std::uint32_t layers = 1;
    float sorting_offset = 0.0F;

    friend bool operator==(const Decal&, const Decal&) = default;
};
SLASH_COMPONENT(Decal, size, texture_albedo, texture_normal, texture_orm, texture_emission,
                emission_energy, tint, albedo_mix, normal_fade, upper_fade, lower_fade,
                distance_fade_enabled, distance_fade_begin, distance_fade_length, layer_filter,
                layers, sorting_offset)

struct Splat3D {
    std::string splats;
    std::int32_t sh_degree = 3;
    float opacity = 1.0F;
    std::uint32_t layers = 1;

    friend bool operator==(const Splat3D&, const Splat3D&) = default;
};
SLASH_COMPONENT(Splat3D, splats, sh_degree, opacity, layers)

struct FogVolume {
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string shape = "box";
    std::uint32_t layers = 1;

    friend bool operator==(const FogVolume&, const FogVolume&) = default;
};
SLASH_COMPONENT(FogVolume, size, shape, layers)

struct FogVolumeLook {
    float density = 1.0F;
    Vec4 albedo{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 emission{0.0F, 0.0F, 0.0F, 1.0F};
    float height_falloff = 0.0F;
    float edge_fade = 0.1F;

    friend bool operator==(const FogVolumeLook&, const FogVolumeLook&) = default;
};
SLASH_COMPONENT(FogVolumeLook, density, albedo, emission, height_falloff, edge_fade)

struct Environment3D {
    std::string background_mode = "clear_color";
    Vec4 background_color{0.0F, 0.0F, 0.0F, 1.0F};
    float background_energy_multiplier = 1.0F;
    float background_intensity = 30000.0F;
    float sky_custom_fov = 0.0F;
    Vec3 sky_rotation;
    std::uint32_t sky_radiance_size = 256;
    std::string ambient_light_source = "background";
    Vec4 ambient_light_color{0.0F, 0.0F, 0.0F, 1.0F};
    float ambient_light_sky_contribution = 1.0F;
    float ambient_light_energy = 1.0F;
    std::string reflected_light_source = "background";
    std::string tonemap_mode = "linear";
    float tonemap_exposure = 1.0F;
    float tonemap_white = 1.0F;
    float tonemap_agx_white = 16.29F;
    float tonemap_agx_contrast = 1.25F;
    bool ssr_enabled = false;
    std::uint32_t ssr_max_steps = 64;
    float ssr_fade_in = 0.15F;
    float ssr_fade_out = 2.0F;
    float ssr_depth_tolerance = 0.5F;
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
    std::vector<float> glow_levels{0.0F, 0.8F, 0.4F, 0.1F, 0.0F, 0.0F, 0.0F};
    bool glow_normalized = false;
    float glow_intensity = 0.3F;
    float glow_strength = 1.0F;
    float glow_mix = 0.05F;
    std::string glow_blend_mode = "screen";
    float glow_bloom = 0.0F;
    float glow_hdr_threshold = 1.0F;
    float glow_hdr_scale = 2.0F;
    float glow_hdr_luminance_cap = 12.0F;
    bool fog_enabled = false;
    bool volumetric_fog_enabled = false;
    bool volumetric_fog_temporal_reprojection_enabled = true;
    std::string fog_mode = "exponential";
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
    Vec4 volumetric_fog_albedo{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 volumetric_fog_emission{0.0F, 0.0F, 0.0F, 1.0F};
    float volumetric_fog_emission_energy = 1.0F;
    float volumetric_fog_anisotropy = 0.2F;
    float volumetric_fog_length = 64.0F;
    float volumetric_fog_detail_spread = 2.0F;
    float volumetric_fog_ambient_inject = 0.0F;
    float volumetric_fog_gi_inject = 1.0F;
    float volumetric_fog_sky_affect = 1.0F;
    float volumetric_fog_temporal_reprojection_amount = 0.9F;
    std::string field_lighting_y_scale = "75_percent";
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
    std::string adjustment_color_correction;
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

struct CameraLens {
    float exposure_sensitivity = 100.0F;
    float exposure_multiplier = 1.0F;
    bool auto_exposure_enabled = false;
    float auto_exposure_scale = 0.4F;
    float auto_exposure_speed = 0.5F;
    float auto_exposure_min_sensitivity = 0.0F;
    float auto_exposure_max_sensitivity = 800.0F;
    std::string auto_exposure_metering = "average";
    bool dof_blur_far_enabled = false;
    float dof_blur_far_distance = 10.0F;
    float dof_blur_far_transition = 5.0F;
    bool dof_blur_near_enabled = false;
    float dof_blur_near_distance = 2.0F;
    float dof_blur_near_transition = 1.0F;
    float dof_blur_amount = 0.1F;
    float chromatic_aberration = 0.0F;
    float lens_flare = 0.0F;
    int lens_flare_ghosts = 4;
    float lens_flare_dispersal = 0.3F;
    float lens_flare_halo = 0.45F;
    float vignette = 0.0F;
    float film_grain = 0.0F;
    float motion_blur = 0.0F;
    float motion_blur_max = 0.05F;

    friend bool operator==(const CameraLens&, const CameraLens&) = default;
};
SLASH_COMPONENT(CameraLens, exposure_sensitivity, exposure_multiplier, auto_exposure_enabled,
                auto_exposure_scale, auto_exposure_speed, auto_exposure_min_sensitivity,
                auto_exposure_max_sensitivity, auto_exposure_metering, dof_blur_far_enabled,
                dof_blur_far_distance, dof_blur_far_transition, dof_blur_near_enabled,
                dof_blur_near_distance, dof_blur_near_transition, dof_blur_amount,
                chromatic_aberration, lens_flare, lens_flare_ghosts, lens_flare_dispersal,
                lens_flare_halo, vignette, film_grain, motion_blur, motion_blur_max)

struct CurvePoint2D {
    Vec2 position;
    Vec2 in;
    Vec2 out;

    friend bool operator==(const CurvePoint2D&, const CurvePoint2D&) = default;
};
SLASH_REFLECT(CurvePoint2D, position, in, out)

struct Spline2D {
    std::vector<CurvePoint2D> points;
    float bake_interval = 5.0F;

    friend bool operator==(const Spline2D&, const Spline2D&) = default;
};
SLASH_COMPONENT(Spline2D, points, bake_interval)

struct SplineFollower2D {
    float progress = 0.0F;
    float h_offset = 0.0F;
    float v_offset = 0.0F;
    bool rotates = true;
    bool cubic_interp = true;
    bool loop = true;

    friend bool operator==(const SplineFollower2D&, const SplineFollower2D&) = default;
};
SLASH_COMPONENT(SplineFollower2D, progress, h_offset, v_offset, rotates, cubic_interp, loop)

struct CurvePoint3D {
    Vec3 position;
    Vec3 in;
    Vec3 out;
    float tilt = 0.0F;

    friend bool operator==(const CurvePoint3D&, const CurvePoint3D&) = default;
};
SLASH_REFLECT(CurvePoint3D, position, in, out, tilt)

struct Spline3D {
    std::vector<CurvePoint3D> points;
    bool closed = false;
    float bake_interval = 0.2F;
    bool up_vector_enabled = true;

    friend bool operator==(const Spline3D&, const Spline3D&) = default;
};
SLASH_COMPONENT(Spline3D, points, closed, bake_interval, up_vector_enabled)

struct SplineFollower3D {
    float progress = 0.0F;
    float h_offset = 0.0F;
    float v_offset = 0.0F;
    std::string rotation_mode = "xyz";
    bool use_model_front = false;
    bool cubic_interp = true;
    bool loop = true;
    bool tilt_enabled = true;

    friend bool operator==(const SplineFollower3D&, const SplineFollower3D&) = default;
};
SLASH_COMPONENT(SplineFollower3D, progress, h_offset, v_offset, rotation_mode, use_model_front,
                cubic_interp, loop, tilt_enabled)

struct SplineMesh3D {
    std::string mesh;
    entt::entity path{entt::null};
    std::string forward_axis = "z";
    std::string mode = "tile";
    float start = 0.0F;
    float end = -1.0F;
    Vec2 start_scale{1.0F, 1.0F};
    Vec2 end_scale{1.0F, 1.0F};
    float start_roll = 0.0F;
    float end_roll = 0.0F;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const SplineMesh3D&, const SplineMesh3D&) = default;
};
SLASH_COMPONENT(SplineMesh3D, mesh, path, forward_axis, mode, start, end, start_scale, end_scale,
                start_roll, end_roll, layers, cast_shadow)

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

struct SolidBox3D {
    Vec3 size{1.0F, 1.0F, 1.0F};
    bool flip_faces = false;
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

struct SolidExtrusion3D {
    std::vector<Vec2> polygon{{0.0F, 0.0F}, {0.0F, 1.0F}, {1.0F, 1.0F}, {1.0F, 0.0F}};
    std::string mode = "depth";
    float depth = 1.0F;
    float spin_degrees = 360.0F;
    int spin_sides = 8;
    entt::entity path{entt::null};
    std::string path_interval_type = "distance";
    float path_interval = 1.0F;
    float path_simplify_angle = 0.0F;
    std::string path_rotation = "path_follow";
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

struct SolidMesh3D {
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

struct GridFloor {
    int y = 0;
    Vec2i origin;
    std::vector<std::string> rows;

    friend bool operator==(const GridFloor&, const GridFloor&) = default;
};
SLASH_REFLECT(GridFloor, y, origin, rows)

struct BlockMap3D {
    std::string blocks;
    Vec3 cell_size{2.0F, 2.0F, 2.0F};
    int cell_octant_size = 8;
    bool cell_center_x = true;
    bool cell_center_y = true;
    bool cell_center_z = true;
    float cell_scale = 1.0F;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    bool bake_navigation = false;
    std::map<std::string, std::string> legend;
    std::vector<GridFloor> floors;

    friend bool operator==(const BlockMap3D&, const BlockMap3D&) = default;
};
SLASH_COMPONENT(BlockMap3D, blocks, cell_size, cell_octant_size, cell_center_x, cell_center_y,
                cell_center_z, cell_scale, collision_layer, collision_mask, friction, bounce,
                bake_navigation, legend, floors)

struct TerrainTexture {
    std::string albedo_bump;
    std::string normal_roughness;
    float uv_scale = 20.0F;
    float colormap_opacity = 1.0F;

    friend bool operator==(const TerrainTexture&, const TerrainTexture&) = default;
};
SLASH_REFLECT(TerrainTexture, albedo_bump, normal_roughness, uv_scale, colormap_opacity)

struct TerrainCrater {
    Vec2 center;
    float radius = 4.0F;
    float depth = 1.0F;

    friend bool operator==(const TerrainCrater&, const TerrainCrater&) = default;
};
SLASH_REFLECT(TerrainCrater, center, radius, depth)

struct Terrain3D {
    std::string heightmap;
    int resolution = 513;
    Vec2 height_range{0.0F, 100.0F};
    std::string splatmap;
    std::string colormap;
    std::vector<TerrainTexture> textures;
    bool depth_blending = true;
    float specular = 0.5F;
    Vec3 map_scale{1.0F, 1.0F, 1.0F};
    bool centered = false;
    int chunk_size = 32;
    float lod_scale = 2.0F;
    bool collision_enabled = true;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::uint32_t render_layers = 1;
    std::string cast_shadow = "on";
    std::vector<TerrainCrater> craters;

    friend bool operator==(const Terrain3D&, const Terrain3D&) = default;
};
SLASH_COMPONENT(Terrain3D, heightmap, resolution, height_range, splatmap, colormap, textures,
                depth_blending, specular, map_scale, centered, chunk_size, lod_scale,
                collision_enabled, collision_layer, collision_mask, friction, bounce, render_layers,
                cast_shadow, craters)

struct VirtualTexture3D {
    Vec2 size{256.0F, 256.0F};
    int resolution = 4096;
    int tile_size = 128;
    int max_tiles = 256;
    int tiles_per_frame = 16;
    std::uint32_t layers = 1;

    friend bool operator==(const VirtualTexture3D&, const VirtualTexture3D&) = default;
};
SLASH_COMPONENT(VirtualTexture3D, size, resolution, tile_size, max_tiles, tiles_per_frame, layers)

struct StoryRef {
    std::vector<std::string> ids;
};
SLASH_COMPONENT(StoryRef, ids)

struct Sprite2D {
    std::string texture;
    bool centered = true;
    Vec2 offset;
    bool flip_h = false;
    bool flip_v = false;
    int columns = 1;
    int rows = 1;
    int frame = 0;
    Vec4 region;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    std::string filter = "inherit";
    std::string material;
    std::map<std::string, json::Value> material_params;
    int light_layers = 1;
    std::string normal_texture;
    std::string specular_texture;
    Vec4 specular_color{1.0F, 1.0F, 1.0F, 1.0F};
    float specular_shininess = 1.0F;
};
SLASH_COMPONENT(Sprite2D, texture, centered, offset, flip_h, flip_v, columns, rows, frame, region,
                tint, sort_order, sort_order_relative, visible, filter, material, material_params,
                light_layers, normal_texture, specular_texture, specular_color, specular_shininess)

struct Flipbook2D {
    std::string sprite_frames;
    std::string animation = "default";
    bool playing = true;
    float speed_scale = 1.0F;
    int frame = 0;
    float frame_progress = 0.0F;
};
SLASH_COMPONENT(Flipbook2D, sprite_frames, animation, playing, speed_scale, frame, frame_progress)

struct Animator {
    std::string library;
    std::string animation;
    bool playing = true;
    float speed_scale = 1.0F;
    double time = 0.0;
    bool backwards = false;
    std::map<std::string, entt::entity> targets;
    int audio_max_polyphony = 32;
};
SLASH_COMPONENT(Animator, library, animation, playing, speed_scale, time, backwards, targets,
                audio_max_polyphony)

struct TreeAnimation {
    std::string animation;
    double time = 0.0;
    float weight = 0.0F;
    std::map<std::string, float> node_weights{}; // NOLINT(readability-redundant-member-init)
};
SLASH_REFLECT(TreeAnimation, animation, time, weight, node_weights)

struct AnimationGraph {
    std::string root;
    std::map<std::string, std::string> libraries;
    std::map<std::string, entt::entity> targets;
    bool active = true;
    bool deterministic = true;
    std::string root_motion_track;
    bool root_motion_local = false;
    int audio_max_polyphony = 32;
    json::Object parameters;
    json::Object state;
    std::vector<TreeAnimation> playing;
    std::string invalid;
    Vec3 root_motion_position;
    Quat root_motion_rotation;
    Vec3 root_motion_scale;
    Vec3 root_motion_position_accumulator;
    Quat root_motion_rotation_accumulator;
    Vec3 root_motion_scale_accumulator{1.0F, 1.0F, 1.0F};
};
SLASH_COMPONENT(AnimationGraph, root, libraries, targets, active, deterministic, root_motion_track,
                root_motion_local, audio_max_polyphony, parameters, state, playing, invalid,
                root_motion_position, root_motion_rotation, root_motion_scale,
                root_motion_position_accumulator, root_motion_rotation_accumulator,
                root_motion_scale_accumulator)

struct MotionMatcher3D {
    std::string library;
    std::vector<std::string> animations;
    std::string root;
    std::vector<std::string> bones;
    std::vector<float> trajectory_times{0.2F, 0.4F, 0.6F};
    float pose_weight = 1.0F;
    float trajectory_weight = 1.0F;
    Vec3 velocity;
    Vec3 facing;
    float search_interval = 0.1F;
    float blend_time = 0.2F;
    bool active = true;
    std::string animation;
    double time = 0.0;
    std::string previous;
    double previous_time = 0.0;
    float blend = 1.0F;
    float since_search = 0.0F;
    float cost = 0.0F;
    Vec3 root_motion_position;
    Quat root_motion_rotation;
    std::string invalid;
};
SLASH_COMPONENT(MotionMatcher3D, library, animations, root, bones, trajectory_times, pose_weight,
                trajectory_weight, velocity, facing, search_interval, blend_time, active, animation,
                time, previous, previous_time, blend, since_search, cost, root_motion_position,
                root_motion_rotation, invalid)

struct TileLayer2D {
    std::string tile_set;
    Vec2i origin;
    std::map<std::string, std::string> legend;
    std::vector<std::string> rows;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    std::string filter = "inherit";
    int light_layers = 1;
    bool collision_enabled = true;
    bool occlusion_enabled = true;
    bool navigation_enabled = true;
};
SLASH_COMPONENT(TileLayer2D, tile_set, origin, legend, rows, sort_order, sort_order_relative,
                visible, tint, filter, light_layers, collision_enabled, occlusion_enabled,
                navigation_enabled)

struct PointLight2D {
    bool enabled = true;
    std::string texture;
    float texture_scale = 1.0F;
    Vec2 offset;
    Vec2 texture_scroll;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    std::string blend_mode = "add";
    float height = 0.0F;
    int range_z_min = -1024;
    int range_z_max = 1024;
    int range_layer_min = 0;
    int range_layer_max = 0;
    int lit_layers = 1;
    bool shadow_enabled = false;
    Vec4 shadow_color{0.0F, 0.0F, 0.0F, 0.0F};
    std::string shadow_filter = "none";
    float shadow_filter_smooth = 0.0F;
    int shadow_layers = 1;
    float temperature = 0.0F;
};
SLASH_COMPONENT(PointLight2D, enabled, texture, texture_scale, offset, color, energy, blend_mode,
                height, range_z_min, range_z_max, range_layer_min, range_layer_max, lit_layers,
                shadow_enabled, shadow_color, shadow_filter, shadow_filter_smooth, shadow_layers,
                temperature, texture_scroll)

struct SunLight2D {
    bool enabled = true;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    std::string blend_mode = "add";
    float height = 0.0F;
    float max_distance = 10000.0F;
    int range_z_min = -1024;
    int range_z_max = 1024;
    int range_layer_min = 0;
    int range_layer_max = 0;
    int lit_layers = 1;
    bool shadow_enabled = false;
    Vec4 shadow_color{0.0F, 0.0F, 0.0F, 0.0F};
    std::string shadow_filter = "none";
    float shadow_filter_smooth = 0.0F;
    int shadow_layers = 1;
    float temperature = 0.0F;
};
SLASH_COMPONENT(SunLight2D, enabled, color, energy, blend_mode, height, max_distance, range_z_min,
                range_z_max, range_layer_min, range_layer_max, lit_layers, shadow_enabled,
                shadow_color, shadow_filter, shadow_filter_smooth, shadow_layers, temperature)

struct Occluder2D {
    std::vector<Vec2> polygon;
    bool closed = true;
    std::string cull_mode = "disabled";
    bool sdf_collision = true;
    int light_layers = 1;
};
SLASH_COMPONENT(Occluder2D, polygon, closed, cull_mode, sdf_collision, light_layers)

struct AmbientTint2D {
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
};
SLASH_COMPONENT(AmbientTint2D, color)

struct Reflection2D {
    Vec2 size{128.0F, 64.0F};
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    float opacity = 0.6F;
    float fade = 1.0F;
    float ripple_amplitude = 0.0F;
    float ripple_wavelength = 16.0F;
    float ripple_speed = 1.0F;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
};
SLASH_COMPONENT(Reflection2D, size, tint, opacity, fade, ripple_amplitude, ripple_wavelength,
                ripple_speed, sort_order, sort_order_relative, visible)

struct Camera2D {
    bool enabled = true;
    std::string anchor_mode = "drag_center";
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

struct ScreenLayer {
    std::vector<entt::entity> children;
    Vec2 offset;
    Vec2 scale{1.0F, 1.0F};
    float rotation = 0.0F;
    float follow_viewport_scale = 1.0F;
    int layer = 1;
    bool visible = true;
    bool follow_viewport_enabled = false;
};
SLASH_COMPONENT(ScreenLayer, layer, visible, offset, rotation, scale, follow_viewport_enabled,
                follow_viewport_scale, children)

struct Parallax2D {
    Vec2 scroll_scale{1.0F, 1.0F};
    Vec2 scroll_offset;
    Vec2 repeat_size;
    Vec2 autoscroll;
    Vec2 limit_begin{-10000000.0F, -10000000.0F};
    Vec2 limit_end{10000000.0F, 10000000.0F};
    Vec2 screen_offset;
    int repeat_times = 1;
    bool follow_viewport = true;
    bool ignore_camera_scroll = false;
};
SLASH_COMPONENT(Parallax2D, scroll_scale, scroll_offset, repeat_size, autoscroll, repeat_times,
                limit_begin, limit_end, follow_viewport, ignore_camera_scroll, screen_offset)

struct Collider2D {
    std::string shape = "rectangle";
    Vec2 size{20.0F, 20.0F};
    float radius = 10.0F;
    float height = 30.0F;
    Vec2 a;
    Vec2 b{0.0F, 10.0F};
    std::vector<Vec2> points;
    Vec2 position;
    float rotation = 0.0F;
    bool disabled = false;
    bool one_way_collision = false;
    float one_way_collision_margin = 1.0F;

    friend bool operator==(const Collider2D&, const Collider2D&) = default;
};
SLASH_COMPONENT(Collider2D, shape, size, radius, height, a, b, points, position, rotation, disabled,
                one_way_collision, one_way_collision_margin)

struct PolygonCollider2D {
    std::vector<Vec2> polygon;
    std::string build_mode = "solids";
    bool disabled = false;
    bool one_way_collision = false;
    float one_way_collision_margin = 1.0F;

    friend bool operator==(const PolygonCollider2D&, const PolygonCollider2D&) = default;
};
SLASH_COMPONENT(PolygonCollider2D, polygon, build_mode, disabled, one_way_collision,
                one_way_collision_margin)

struct StaticBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    Vec2 constant_linear_velocity;
    float constant_angular_velocity = 0.0F;
};
SLASH_COMPONENT(StaticBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity)

struct MovingBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    Vec2 constant_linear_velocity;
    float constant_angular_velocity = 0.0F;
    bool sync_to_physics = true;
};
SLASH_COMPONENT(MovingBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity, sync_to_physics)

struct RigidBody2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    float mass = 1.0F;
    float inertia = 0.0F;
    std::string center_of_mass_mode = "auto";
    Vec2 center_of_mass;
    float gravity_scale = 1.0F;
    Vec2 linear_velocity;
    float angular_velocity = 0.0F;
    std::string linear_damp_mode = "combine";
    float linear_damp = 0.0F;
    std::string angular_damp_mode = "combine";
    float angular_damp = 0.0F;
    Vec2 constant_force;
    float constant_torque = 0.0F;
    bool lock_rotation = false;
    bool frozen = false;
    std::string frozen_mode = "static";
    std::string continuous_cd = "disabled";
    bool can_sleep = true;
    bool sleeping = false;
    bool report_contacts = false;
};
SLASH_COMPONENT(RigidBody2D, collision_layer, collision_mask, friction, bounce, physics_material,
                mass, inertia, center_of_mass_mode, center_of_mass, gravity_scale, linear_velocity,
                angular_velocity, linear_damp_mode, linear_damp, angular_damp_mode, angular_damp,
                constant_force, constant_torque, lock_rotation, frozen, frozen_mode, continuous_cd,
                can_sleep, sleeping, report_contacts)

struct CharacterMover2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::string movement = "grounded";
    Vec2 up{0.0F, -1.0F};
    Vec2 velocity;
    int max_slides = 4;
    bool slide_on_ceiling = true;
    float wall_min_slide_angle = 0.261799F;
    bool floor_stop_on_slope = true;
    bool floor_constant_speed = false;
    bool floor_block_on_wall = true;
    float floor_max_angle = 0.785398F;
    float floor_snap_length = 1.0F;
    std::string platform_on_leave = "add_velocity";
    std::uint32_t platform_floor_layers = 0xFFFFFFFFU;
    std::uint32_t platform_wall_layers = 0;
    float safe_margin = 0.08F;
    bool on_floor = false;
    bool on_wall = false;
    bool on_ceiling = false;
    Vec2 floor_normal;
    Vec2 wall_normal;
    Vec2 platform_velocity;
};
SLASH_COMPONENT(CharacterMover2D, collision_layer, collision_mask, movement, up, velocity,
                max_slides, slide_on_ceiling, wall_min_slide_angle, floor_stop_on_slope,
                floor_constant_speed, floor_block_on_wall, floor_max_angle, floor_snap_length,
                platform_on_leave, platform_floor_layers, platform_wall_layers, safe_margin,
                on_floor, on_wall, on_ceiling, floor_normal, wall_normal, platform_velocity)

struct Zone2D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    bool detects = true;
    bool detectable = true;
    int priority = 0;
    std::string gravity_mode = "disabled";
    bool gravity_point = false;
    float gravity_point_unit_distance = 0.0F;
    Vec2 gravity_point_center{0.0F, 1.0F};
    Vec2 gravity_direction{0.0F, 1.0F};
    float gravity = 980.0F;
    std::string linear_damp_mode = "disabled";
    float linear_damp = 0.1F;
    std::string angular_damp_mode = "disabled";
    float angular_damp = 1.0F;
    bool bus_override = false;
    std::string audio_bus_name = "Master";
};
SLASH_COMPONENT(Zone2D, collision_layer, collision_mask, detects, detectable, priority,
                gravity_mode, gravity_point, gravity_point_unit_distance, gravity_point_center,
                gravity_direction, gravity, linear_damp_mode, linear_damp, angular_damp_mode,
                angular_damp, bus_override, audio_bus_name)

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

struct SpringJoint2D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool disable_collision = true;
    float length = 50.0F;
    float rest_length = 0.0F;
    float stiffness = 20.0F;
    float damping = 1.0F;

    friend bool operator==(const SpringJoint2D&, const SpringJoint2D&) = default;
};
SLASH_COMPONENT(SpringJoint2D, body_a, body_b, disable_collision, length, rest_length, stiffness,
                damping)

struct TrackJoint2D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool disable_collision = true;
    float length = 50.0F;
    float initial_offset = 25.0F;

    friend bool operator==(const TrackJoint2D&, const TrackJoint2D&) = default;
};
SLASH_COMPONENT(TrackJoint2D, body_a, body_b, disable_collision, length, initial_offset)

struct Collider3D {
    std::string shape = "box";
    Vec3 size{1.0F, 1.0F, 1.0F};
    float radius = 0.5F;
    float height = 2.0F;
    std::vector<Vec3> points;
    std::vector<Vec3> faces;
    bool backface_collision = false;
    Vec4 plane{0.0F, 1.0F, 0.0F, 0.0F};
    float margin = 0.04F;
    Vec3 position;
    Vec3 rotation;
    bool disabled = false;

    friend bool operator==(const Collider3D&, const Collider3D&) = default;
};
SLASH_COMPONENT(Collider3D, shape, size, radius, height, points, faces, backface_collision, plane,
                margin, position, rotation, disabled)

struct StaticBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    Vec3 constant_linear_velocity;
    Vec3 constant_angular_velocity;
};
SLASH_COMPONENT(StaticBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity)

struct MovingBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    Vec3 constant_linear_velocity;
    Vec3 constant_angular_velocity;
    bool sync_to_physics = true;
};
SLASH_COMPONENT(MovingBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                constant_linear_velocity, constant_angular_velocity, sync_to_physics)

struct RigidBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    float mass = 1.0F;
    Vec3 inertia;
    std::string center_of_mass_mode = "auto";
    Vec3 center_of_mass;
    float gravity_scale = 1.0F;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    std::string linear_damp_mode = "combine";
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
    std::string frozen_mode = "static";
    bool continuous_cd = false;
    bool can_sleep = true;
    bool sleeping = false;
    bool report_contacts = false;
};
SLASH_COMPONENT(RigidBody3D, collision_layer, collision_mask, friction, bounce, physics_material,
                mass, inertia, center_of_mass_mode, center_of_mass, gravity_scale, linear_velocity,
                angular_velocity, linear_damp_mode, linear_damp, angular_damp_mode, angular_damp,
                constant_force, constant_torque, lock_rotation, axis_lock_linear_x,
                axis_lock_linear_y, axis_lock_linear_z, axis_lock_angular_x, axis_lock_angular_y,
                axis_lock_angular_z, frozen, frozen_mode, continuous_cd, can_sleep, sleeping,
                report_contacts)

struct CharacterMover3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::string movement = "grounded";
    Vec3 up{0.0F, 1.0F, 0.0F};
    Vec3 velocity;
    int max_slides = 6;
    bool slide_on_ceiling = true;
    float wall_min_slide_angle = 0.261799F;
    bool floor_stop_on_slope = true;
    bool floor_constant_speed = false;
    bool floor_block_on_wall = true;
    float floor_max_angle = 0.785398F;
    float floor_snap_length = 0.1F;
    std::string platform_on_leave = "add_velocity";
    std::uint32_t platform_floor_layers = 0xFFFFFFFFU;
    std::uint32_t platform_wall_layers = 0;
    float safe_margin = 0.001F;
    bool on_floor = false;
    bool on_wall = false;
    bool on_ceiling = false;
    Vec3 floor_normal;
    Vec3 wall_normal;
    Vec3 platform_velocity;
};
SLASH_COMPONENT(CharacterMover3D, collision_layer, collision_mask, movement, up, velocity,
                max_slides, slide_on_ceiling, wall_min_slide_angle, floor_stop_on_slope,
                floor_constant_speed, floor_block_on_wall, floor_max_angle, floor_snap_length,
                platform_on_leave, platform_floor_layers, platform_wall_layers, safe_margin,
                on_floor, on_wall, on_ceiling, floor_normal, wall_normal, platform_velocity)

struct Zone3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    bool detects = true;
    bool detectable = true;
    int priority = 0;
    std::string gravity_mode = "disabled";
    bool gravity_point = false;
    float gravity_point_unit_distance = 0.0F;
    Vec3 gravity_point_center{0.0F, -1.0F, 0.0F};
    Vec3 gravity_direction{0.0F, -1.0F, 0.0F};
    float gravity = 9.8F;
    std::string linear_damp_mode = "disabled";
    float linear_damp = 0.1F;
    std::string angular_damp_mode = "disabled";
    float angular_damp = 0.1F;
    float wind_force_magnitude = 0.0F;
    float wind_attenuation_factor = 0.0F;
    entt::entity wind_source_path{entt::null};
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

struct PinJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;

    friend bool operator==(const PinJoint3D&, const PinJoint3D&) = default;
};
SLASH_COMPONENT(PinJoint3D, body_a, body_b, exclude_nodes_from_collision)

struct HingeJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    bool angular_limit_enabled = false;
    float angular_limit_upper = 1.5707964F;
    float angular_limit_lower = -1.5707964F;
    bool motor_enabled = false;
    float motor_target_velocity = 1.0F;
    float motor_max_impulse = 1.0F;

    friend bool operator==(const HingeJoint3D&, const HingeJoint3D&) = default;
};
SLASH_COMPONENT(HingeJoint3D, body_a, body_b, exclude_nodes_from_collision, angular_limit_enabled,
                angular_limit_upper, angular_limit_lower, motor_enabled, motor_target_velocity,
                motor_max_impulse)

struct SlideJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    float linear_limit_upper = 1.0F;
    float linear_limit_lower = -1.0F;

    friend bool operator==(const SlideJoint3D&, const SlideJoint3D&) = default;
};
SLASH_COMPONENT(SlideJoint3D, body_a, body_b, exclude_nodes_from_collision, linear_limit_upper,
                linear_limit_lower)

struct ConeJoint3D {
    entt::entity body_a{entt::null};
    entt::entity body_b{entt::null};
    bool exclude_nodes_from_collision = true;
    float swing_span = 0.7853982F;
    float twist_span = std::numbers::pi_v<float>;

    friend bool operator==(const ConeJoint3D&, const ConeJoint3D&) = default;
};
SLASH_COMPONENT(ConeJoint3D, body_a, body_b, exclude_nodes_from_collision, swing_span, twist_span)

struct Joint3DLinearAxis {
    bool limit_enabled = true;
    float limit_upper = 0.0F;
    float limit_lower = 0.0F;
    bool motor_enabled = false;
    float motor_target_velocity = 0.0F;
    float motor_force_limit = 0.0F;
    bool spring_enabled = false;
    float spring_stiffness = 0.01F;
    float spring_damping = 0.01F;
    float spring_equilibrium_point = 0.0F;

    friend bool operator==(const Joint3DLinearAxis&, const Joint3DLinearAxis&) = default;
};
SLASH_REFLECT(Joint3DLinearAxis, limit_enabled, limit_upper, limit_lower, motor_enabled,
              motor_target_velocity, motor_force_limit, spring_enabled, spring_stiffness,
              spring_damping, spring_equilibrium_point)

struct Joint3DAngularAxis {
    bool limit_enabled = true;
    float limit_upper = 0.0F;
    float limit_lower = 0.0F;
    bool motor_enabled = false;
    float motor_target_velocity = 0.0F;
    float motor_force_limit = 300.0F;
    bool spring_enabled = false;
    float spring_stiffness = 0.0F;
    float spring_damping = 0.0F;
    float spring_equilibrium_point = 0.0F;

    friend bool operator==(const Joint3DAngularAxis&, const Joint3DAngularAxis&) = default;
};
SLASH_REFLECT(Joint3DAngularAxis, limit_enabled, limit_upper, limit_lower, motor_enabled,
              motor_target_velocity, motor_force_limit, spring_enabled, spring_stiffness,
              spring_damping, spring_equilibrium_point)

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

struct WheeledBody3D {
    float engine_force = 0.0F;
    float brake = 0.0F;
    float steering = 0.0F;
};
SLASH_COMPONENT(WheeledBody3D, engine_force, brake, steering)

struct Wheel3D {
    float engine_force = 0.0F;
    float brake = 0.0F;
    float steering = 0.0F;
    bool use_as_traction = false;
    bool use_as_steering = false;
    float wheel_roll_influence = 0.1F;
    float wheel_radius = 0.5F;
    float wheel_rest_length = 0.15F;
    float wheel_friction_slip = 10.5F;
    float suspension_travel = 0.2F;
    float suspension_stiffness = 5.88F;
    float suspension_max_force = 6000.0F;
    float damping_compression = 0.83F;
    float damping_relaxation = 0.88F;
    bool in_contact = false;
    Vec3 contact_point;
    Vec3 contact_normal;
    entt::entity contact_body{entt::null};
    float suspension_length = 0.0F;
    float rotation = 0.0F;
    float rpm = 0.0F;
    float skid_info = 0.0F;
};
SLASH_COMPONENT(Wheel3D, engine_force, brake, steering, use_as_traction, use_as_steering,
                wheel_roll_influence, wheel_radius, wheel_rest_length, wheel_friction_slip,
                suspension_travel, suspension_stiffness, suspension_max_force, damping_compression,
                damping_relaxation, in_contact, contact_point, contact_normal, contact_body,
                suspension_length, rotation, rpm, skid_info)

struct BoneSimulation3D {
    bool active = true;
    float influence = 1.0F;
    bool simulating = false;
    std::vector<std::string> simulated_bones;
    std::vector<entt::entity> collision_exceptions;

    friend bool operator==(const BoneSimulation3D&, const BoneSimulation3D&) = default;
};
SLASH_COMPONENT(BoneSimulation3D, active, influence, simulating, simulated_bones,
                collision_exceptions)

struct PhysicalBone3DAxis {
    bool linear_limit_enabled = true;
    float linear_limit_upper = 0.0F;
    float linear_limit_lower = 0.0F;
    bool linear_spring_enabled = false;
    float linear_spring_stiffness = 0.0F;
    float linear_spring_damping = 0.0F;
    float linear_equilibrium_point = 0.0F;
    bool angular_limit_enabled = true;
    float angular_limit_upper = 0.0F;
    float angular_limit_lower = 0.0F;
    bool angular_spring_enabled = false;
    float angular_spring_stiffness = 0.0F;
    float angular_spring_damping = 0.0F;
    float angular_equilibrium_point = 0.0F;

    friend bool operator==(const PhysicalBone3DAxis&, const PhysicalBone3DAxis&) = default;
};
SLASH_REFLECT(PhysicalBone3DAxis, linear_limit_enabled, linear_limit_upper, linear_limit_lower,
              linear_spring_enabled, linear_spring_stiffness, linear_spring_damping,
              linear_equilibrium_point, angular_limit_enabled, angular_limit_upper,
              angular_limit_lower, angular_spring_enabled, angular_spring_stiffness,
              angular_spring_damping, angular_equilibrium_point)

struct PhysicalBoneDrive {
    std::string space = "off";
    float orientation_strength = 0.0F;
    float angular_velocity_strength = 0.0F;
    float position_strength = 0.0F;
    float velocity_strength = 0.0F;
    float max_angular_acceleration = 0.0F;
    float max_linear_acceleration = 0.0F;

    friend bool operator==(const PhysicalBoneDrive&, const PhysicalBoneDrive&) = default;
};
SLASH_REFLECT(PhysicalBoneDrive, space, orientation_strength, angular_velocity_strength,
              position_strength, velocity_strength, max_angular_acceleration,
              max_linear_acceleration)

struct SimulatedBone3D {
    std::string bone_name;
    Vec3 body_offset_position;
    Vec3 body_offset_rotation;
    std::string joint_type = "none";
    Vec3 joint_rotation;
    float swing_span = 0.7853982F;
    float twist_span = std::numbers::pi_v<float>;
    bool angular_limit_enabled = false;
    float angular_limit_upper = 1.5707964F;
    float angular_limit_lower = -1.5707964F;
    float linear_limit_upper = 1.0F;
    float linear_limit_lower = -1.0F;
    PhysicalBone3DAxis x;
    PhysicalBone3DAxis y;
    PhysicalBone3DAxis z;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float mass = 1.0F;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::string physics_material;
    float gravity_scale = 1.0F;
    std::string linear_damp_mode = "combine";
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

struct Ragdoll3D {
    std::string profile;
    json::Value overrides;
    std::string state = "animated";
    std::string rest_state = "animated";
    float strength = 1.0F;
    std::map<std::string, float> weakness;
    float reaction = 0.0F;
    float still = 0.0F;
    float rising = 0.0F;

    friend bool operator==(const Ragdoll3D&, const Ragdoll3D&) = default;
};
SLASH_COMPONENT(Ragdoll3D, profile, overrides, state, rest_state, strength, weakness, reaction,
                still, rising)

struct Ragdoll2D {
    std::string profile;
    json::Value overrides;
    std::string state = "animated";
    std::string rest_state = "animated";
    float strength = 1.0F;
    std::map<std::string, float> weakness;
    float reaction = 0.0F;
    float still = 0.0F;
    float rising = 0.0F;

    friend bool operator==(const Ragdoll2D&, const Ragdoll2D&) = default;
};
SLASH_COMPONENT(Ragdoll2D, profile, overrides, state, rest_state, strength, weakness, reaction,
                still, rising)

struct Cloth2D {
    std::string texture;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2 size{48.0F, 96.0F};
    Vec2 offset;
    int columns = 4;
    int rows = 8;
    float max_distance = 48.0F;
    std::string max_distance_map = "gradient";
    Vec2 gradient{0.0F, 1.0F};
    float stiffness = 0.9F;
    float bend_stiffness = 0.2F;
    bool long_range_attachment = true;
    float total_mass = 1.0F;
    float gravity_scale = 1.0F;
    float damping_coefficient = 0.5F;
    float drag_coefficient = 0.0F;
    int simulation_precision = 5;
    std::uint32_t collision_mask = 1;
    float point_radius = 2.0F;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit";
    float tear_stretch = 0.0F;
    std::vector<int> torn;

    friend bool operator==(const Cloth2D&, const Cloth2D&) = default;
};
SLASH_COMPONENT(Cloth2D, texture, color, size, offset, columns, rows, max_distance,
                max_distance_map, gradient, stiffness, bend_stiffness, long_range_attachment,
                total_mass, gravity_scale, damping_coefficient, drag_coefficient,
                simulation_precision, collision_mask, point_radius, sort_order, sort_order_relative,
                visible, light_layers, filter, tear_stretch, torn)

struct Hair2D {
    std::string groom;
    std::vector<Vec2> root_line{{-8.0F, 0.0F}, {8.0F, 0.0F}};
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    bool simulate = true;
    bool collide = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit";

    friend bool operator==(const Hair2D&, const Hair2D&) = default;
};
SLASH_COMPONENT(Hair2D, groom, root_line, tint, simulate, collide, sort_order, sort_order_relative,
                visible, light_layers, filter)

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
    std::string filter = "inherit";
    entt::entity skeleton{entt::null};
    std::vector<BoneWeights2D> bone_weights;

    friend bool operator==(const Polygon2D&, const Polygon2D&) = default;
};
SLASH_COMPONENT(Polygon2D, polygon, polygons, color, vertex_colors, offset, texture, uv, tint,
                sort_order, sort_order_relative, visible, light_layers, filter, skeleton,
                bone_weights)

struct Skeleton2D {
    bool show_rest_only = false;

    friend bool operator==(const Skeleton2D&, const Skeleton2D&) = default;
};
SLASH_COMPONENT(Skeleton2D, show_rest_only)

struct Bone2D {
    Vec2 rest_position;
    float rest_rotation = 0.0F;
    Vec2 rest_scale{1.0F, 1.0F};
    float length = 0.0F;

    friend bool operator==(const Bone2D&, const Bone2D&) = default;
};
SLASH_COMPONENT(Bone2D, rest_position, rest_rotation, rest_scale, length)

struct Character2D {
    std::string recipe;
    float pixels_per_meter = 100.0F;
    bool flip_h = false;
    entt::entity look_at{entt::null};
    float jaw_open = 0.0F;
    std::string hand_front;
    std::string hand_back;
    std::map<std::string, float> expressions;

    friend bool operator==(const Character2D&, const Character2D&) = default;
};
SLASH_COMPONENT(Character2D, recipe, pixels_per_meter, flip_h, look_at, jaw_open, hand_front,
                hand_back, expressions)

struct Flesh3D {
    bool enabled = true;
    float stiffness = 0.5F;
    float damping = 0.5F;
    float jiggle = 0.5F;
    float activation = 0.0F;
    bool automatic = true;
    std::map<std::string, float> muscles;
    int substeps = 4;

    friend bool operator==(const Flesh3D&, const Flesh3D&) = default;
};
SLASH_COMPONENT(Flesh3D, enabled, stiffness, damping, jiggle, activation, automatic, muscles,
                substeps)

struct Flesh2D {
    bool enabled = true;
    float stiffness = 0.5F;
    float damping = 0.5F;
    float jiggle = 0.5F;
    float activation = 0.0F;
    bool automatic = true;
    std::map<std::string, float> muscles;
    int substeps = 4;
    std::string view = "skin";

    friend bool operator==(const Flesh2D&, const Flesh2D&) = default;
};
SLASH_COMPONENT(Flesh2D, enabled, stiffness, damping, jiggle, activation, automatic, muscles,
                substeps, view)

struct CreatureMind {
    std::string mode = "idle";
    entt::entity target{entt::null};
    entt::entity owner{entt::null};
    entt::entity rider{entt::null};
    int fed = 0;
    float hunger = 0.0F;
    float timer = 0.0F;
    bool homed = false;
    Vec3 home;
    Vec3 goal;
    Vec3 velocity;
    Vec3 steer;
    float gait = 0.0F;

    friend bool operator==(const CreatureMind&, const CreatureMind&) = default;
};
SLASH_REFLECT(CreatureMind, mode, target, owner, rider, fed, hunger, timer, homed, home, goal,
              velocity, steer, gait)

struct Creature3D {
    std::string recipe;
    bool enabled = true;
    json::Value motion;
    CreatureMind mind;

    friend bool operator==(const Creature3D&, const Creature3D&) = default;
};
SLASH_COMPONENT(Creature3D, recipe, enabled, motion, mind)

struct Creature2D {
    std::string recipe;
    float pixels_per_meter = 100.0F;
    bool flip_h = false;
    bool enabled = true;
    json::Value motion;
    CreatureMind mind;

    friend bool operator==(const Creature2D&, const Creature2D&) = default;
};
SLASH_COMPONENT(Creature2D, recipe, pixels_per_meter, flip_h, enabled, motion, mind)

struct VehicleControls {
    float throttle = 0.0F;
    float brake = 0.0F;
    float handbrake = 0.0F;
    float steer = 0.0F;
    float pitch = 0.0F;

    friend bool operator==(const VehicleControls&, const VehicleControls&) = default;
};
SLASH_REFLECT(VehicleControls, throttle, brake, handbrake, steer, pitch)

struct VehicleDrive {
    int gear = 1;
    float rpm = 0.0F;
    float shift_timer = 0.0F;
    float steer = 0.0F;
    float speed = 0.0F;

    friend bool operator==(const VehicleDrive&, const VehicleDrive&) = default;
};
SLASH_REFLECT(VehicleDrive, gear, rpm, shift_timer, steer, speed)

struct Vehicle3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
    VehicleControls controls;
    VehicleDrive drive;

    friend bool operator==(const Vehicle3D&, const Vehicle3D&) = default;
};
SLASH_COMPONENT(Vehicle3D, recipe, enabled, overrides, controls, drive)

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

struct VehicleRider {
    entt::entity vehicle{entt::null};
    std::string seat;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;

    friend bool operator==(const VehicleRider&, const VehicleRider&) = default;
};
SLASH_COMPONENT(VehicleRider, vehicle, seat, collision_layer, collision_mask)

struct FoliageGroup2D {
    std::string type;
    std::vector<float> instances;

    friend bool operator==(const FoliageGroup2D&, const FoliageGroup2D&) = default;
};
SLASH_REFLECT(FoliageGroup2D, type, instances)

struct Foliage2D {
    std::vector<FoliageGroup2D> groups;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool visible = true;
    int light_layers = 1;
    std::string filter = "inherit";

    friend bool operator==(const Foliage2D&, const Foliage2D&) = default;
};
SLASH_COMPONENT(Foliage2D, groups, tint, collision_layer, collision_mask, sort_order,
                sort_order_relative, visible, light_layers, filter)

struct SoftBodyPin {
    int point = 0;
    entt::entity attachment{entt::null};
    Vec3 offset;

    friend bool operator==(const SoftBodyPin&, const SoftBodyPin&) = default;
};
SLASH_REFLECT(SoftBodyPin, point, attachment, offset)

struct SoftBody3D {
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    entt::entity parent_collision_ignore{entt::null};
    int simulation_precision = 5;
    float total_mass = 1.0F;
    float linear_stiffness = 0.5F;
    float shrinking_factor = 0.0F;
    float pressure_coefficient = 0.0F;
    float damping_coefficient = 0.01F;
    float drag_coefficient = 0.0F;
    bool ray_pickable = true;
    std::vector<SoftBodyPin> pinned_points;
    float tear_stretch = 0.0F;
    std::vector<int> torn;

    friend bool operator==(const SoftBody3D&, const SoftBody3D&) = default;
};
SLASH_COMPONENT(SoftBody3D, collision_layer, collision_mask, parent_collision_ignore,
                simulation_precision, total_mass, linear_stiffness, shrinking_factor,
                pressure_coefficient, damping_coefficient, drag_coefficient, ray_pickable,
                pinned_points, tear_stretch, torn)

struct Cloth3D {
    std::string section;
    float max_distance = 0.1F;
    std::string max_distance_map = "gradient";
    Vec3 gradient{0.0F, -1.0F, 0.0F};
    std::string vertex_color_channel = "r";
    float backstop_distance = 0.0F;
    float backstop_radius = 0.0F;
    float stiffness = 0.9F;
    float bend_stiffness = 0.2F;
    bool long_range_attachment = true;
    float total_mass = 1.0F;
    float gravity_scale = 1.0F;
    float damping_coefficient = 0.01F;
    float drag_coefficient = 0.0F;
    int simulation_precision = 5;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float tear_stretch = 0.0F;
    std::vector<int> torn;

    friend bool operator==(const Cloth3D&, const Cloth3D&) = default;
};
SLASH_COMPONENT(Cloth3D, section, max_distance, max_distance_map, gradient, vertex_color_channel,
                backstop_distance, backstop_radius, stiffness, bend_stiffness,
                long_range_attachment, total_mass, gravity_scale, damping_coefficient,
                drag_coefficient, simulation_precision, collision_layer, collision_mask,
                tear_stretch, torn)

struct Hair3D {
    std::string groom;
    std::string section;
    bool visible = true;
    bool simulate = true;
    bool collide = true;
    std::string cast_shadow = "on";

    friend bool operator==(const Hair3D&, const Hair3D&) = default;
};
SLASH_COMPONENT(Hair3D, groom, section, visible, simulate, collide, cast_shadow)

struct MeshDent {
    Vec3 at;
    Vec3 direction{0.0F, 0.0F, -1.0F};
    float radius = 0.25F;
    float depth = 0.0F;

    friend bool operator==(const MeshDent&, const MeshDent&) = default;
};
SLASH_REFLECT(MeshDent, at, direction, radius, depth)

struct MeshCarve {
    Vec3 from;
    Vec3 to;
    float radius = 0.1F;

    friend bool operator==(const MeshCarve&, const MeshCarve&) = default;
};
SLASH_REFLECT(MeshCarve, from, to, radius)

struct FractureCut {
    std::string pattern = "voronoi";
    int cells = 8;
    std::uint32_t seed = 0;
    Vec3 at;
    float fine = 0.0F;
    int index = 0;
    std::vector<MeshDent> dents;
    std::vector<MeshCarve> carves;

    friend bool operator==(const FractureCut&, const FractureCut&) = default;
};
SLASH_REFLECT(FractureCut, pattern, cells, seed, at, fine, index, dents, carves)

struct FractureLink {
    std::string piece;
    float area = 0.0F;

    friend bool operator==(const FractureLink&, const FractureLink&) = default;
};
SLASH_REFLECT(FractureLink, piece, area)

struct Destructible3D {
    int pieces = 8;
    std::uint32_t seed = 0;
    float damage_threshold = 0.0F;
    float mass = 1.0F;
    float debris_lifetime = 0.0F;
    std::string profile;
    json::Value overrides;
    float health = -1.0F;
    int state = 0;
    int level = 0;
    std::vector<MeshDent> dents;
    std::vector<MeshCarve> carves;

    friend bool operator==(const Destructible3D&, const Destructible3D&) = default;
};
SLASH_COMPONENT(Destructible3D, pieces, seed, damage_threshold, mass, debris_lifetime, profile,
                overrides, health, state, level, dents, carves)

struct FracturePiece3D {
    int pieces = 8;
    std::uint32_t seed = 0;
    int index = 0;
    float lifetime = 0.0F;
    std::vector<FractureCut> cuts;
    std::string group;
    std::vector<FractureLink> links;
    bool anchored = false;

    friend bool operator==(const FracturePiece3D&, const FracturePiece3D&) = default;
};
SLASH_COMPONENT(FracturePiece3D, pieces, seed, index, lifetime, cuts, group, links, anchored)

struct Destructible2D {
    int pieces = 8;
    std::uint32_t seed = 0;
    float damage_threshold = 0.0F;
    float mass = 1.0F;
    float debris_lifetime = 0.0F;
    std::string profile;
    json::Value overrides;
    float health = -1.0F;
    int state = 0;
    int level = 0;

    friend bool operator==(const Destructible2D&, const Destructible2D&) = default;
};
SLASH_COMPONENT(Destructible2D, pieces, seed, damage_threshold, mass, debris_lifetime, profile,
                overrides, health, state, level)

struct FracturePiece2D {
    float lifetime = 0.0F;
    std::string group;
    std::vector<FractureLink> links;
    bool anchored = false;

    friend bool operator==(const FracturePiece2D&, const FracturePiece2D&) = default;
};
SLASH_COMPONENT(FracturePiece2D, lifetime, group, links, anchored)

struct DamageEffect {
    float lifetime = 0.0F;
    std::string body;

    friend bool operator==(const DamageEffect&, const DamageEffect&) = default;
};
SLASH_COMPONENT(DamageEffect, lifetime, body)

struct VisualEffect3D {
    std::string recipe;
    json::Value parameters;
    bool playing = true;
    float time = 0.0F;
    float speed_scale = 1.0F;
    float lod_bias = 1.0F;
    int seed = 0;
    bool free_on_finish = false;

    friend bool operator==(const VisualEffect3D&, const VisualEffect3D&) = default;
};
SLASH_COMPONENT(VisualEffect3D, recipe, parameters, playing, time, speed_scale, lod_bias, seed,
                free_on_finish)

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

struct VfxPart {
    std::string effect;
    std::string layer;
    int cycle = 0;
    float linger = -1.0F;

    friend bool operator==(const VfxPart&, const VfxPart&) = default;
};
SLASH_COMPONENT(VfxPart, effect, layer, cycle, linger)

struct CameraShake {
    float strength = 0.1F;
    float frequency = 12.0F;
    float radius = 0.0F;
    bool enabled = true;

    friend bool operator==(const CameraShake&, const CameraShake&) = default;
};
SLASH_COMPONENT(CameraShake, strength, frequency, radius, enabled)

struct ScreenDistortion {
    std::string mode = "heat";
    float radius = 1.0F;
    float strength = 6.0F;
    float progress = 0.5F;
    float width = 0.25F;
    float frequency = 3.0F;
    float speed = 1.0F;
    bool enabled = true;

    friend bool operator==(const ScreenDistortion&, const ScreenDistortion&) = default;
};
SLASH_REFLECT(ScreenDistortion, mode, radius, strength, progress, width, frequency, speed, enabled)

struct ScreenDistortion3D : ScreenDistortion {
    friend bool operator==(const ScreenDistortion3D&, const ScreenDistortion3D&) = default;
};
SLASH_COMPONENT(ScreenDistortion3D, mode, radius, strength, progress, width, frequency, speed,
                enabled)

struct ScreenDistortion2D : ScreenDistortion {
    ScreenDistortion2D() { radius = 48.0F; }
    friend bool operator==(const ScreenDistortion2D&, const ScreenDistortion2D&) = default;
};
SLASH_COMPONENT(ScreenDistortion2D, mode, radius, strength, progress, width, frequency, speed,
                enabled)

struct Fluid3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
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

struct Grains3D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
    std::string shape = "box";
    Vec3 fill_size;
    Vec3 fill_velocity;
    Vec3 bounds_size;
    std::string attach_to;
    std::string model;
    bool visible = true;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";

    friend bool operator==(const Grains3D&, const Grains3D&) = default;
};
SLASH_COMPONENT(Grains3D, recipe, enabled, overrides, shape, fill_size, fill_velocity, bounds_size,
                attach_to, model, visible, layers, cast_shadow)

struct Grains2D {
    std::string recipe;
    bool enabled = true;
    json::Value overrides;
    std::string shape = "box";
    Vec2 fill_size;
    Vec2 fill_velocity;
    Vec2 bounds_size;
    std::string attach_to;
    std::vector<Vec2> polygon;
    bool visible = true;
    int sort_order = 0;
    bool sort_order_relative = true;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    int light_layers = 1;

    friend bool operator==(const Grains2D&, const Grains2D&) = default;
};
SLASH_COMPONENT(Grains2D, recipe, enabled, overrides, shape, fill_size, fill_velocity, bounds_size,
                attach_to, polygon, visible, sort_order, sort_order_relative, tint, light_layers)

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

struct Water3D {
    std::string recipe;
    json::Value overrides;
    Vec2 size{20.0F, 20.0F};
    std::string path;
    float width = 4.0F;
    bool visible = true;
    std::uint32_t layers = 1;

    friend bool operator==(const Water3D&, const Water3D&) = default;
};
SLASH_COMPONENT(Water3D, recipe, overrides, size, path, width, visible, layers)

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

struct ParticleAttribute {
    std::string name;
    std::string value;
    bool every_tick = false;

    friend bool operator==(const ParticleAttribute&, const ParticleAttribute&) = default;
};
SLASH_REFLECT(ParticleAttribute, name, value, every_tick)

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

struct ParticleSimulation {
    std::string collide = "none";
    std::string response = "bounce";
    std::vector<ParticleAttribute> attributes;
    std::vector<ParticleEventRule> events;
    float neighbor_radius = 0.0F;
    float separation = 0.0F;
    float cohesion = 0.0F;
    float alignment = 0.0F;
    float min_speed = 0.0F;
    float max_speed = 0.0F;
    float drag = 0.0F;
    float curl_strength = 0.0F;
    float curl_scale = 1.0F;
    float curl_speed = 0.0F;
    float collision_radius = 0.05F;
    float bounce = 0.3F;
    float friction = 0.2F;
    float depth_thickness = 0.5F;
    float attractors = 0.0F;
    int max_neighbors = 16;
    bool enabled = true;

    friend bool operator==(const ParticleSimulation&, const ParticleSimulation&) = default;
};

struct ParticleSimulation3D : ParticleSimulation {
    friend bool operator==(const ParticleSimulation3D&, const ParticleSimulation3D&) = default;
};
SLASH_COMPONENT(ParticleSimulation3D, enabled, neighbor_radius, max_neighbors, separation, cohesion,
                alignment, min_speed, max_speed, drag, curl_strength, curl_scale, curl_speed,
                attractors, collide, response, collision_radius, bounce, friction, depth_thickness,
                attributes, events)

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

struct StreamedScene3D {
    std::string scene;
    Vec3 size;
    float load_radius = 100.0F;
    float unload_margin = 10.0F;
};
SLASH_COMPONENT(StreamedScene3D, scene, size, load_radius, unload_margin)

struct StreamingSource3D {
    bool enabled = true;
};
SLASH_COMPONENT(StreamingSource3D, enabled)

struct WindSource3D {
    bool enabled = true;
    bool point_wind = false;
    float strength = 5.0F;
    float min_gust_amount = 0.1F;
    float max_gust_amount = 0.4F;
    float gust_frequency = 0.25F;
    float turbulence = 0.1F;
    float radius = 10.0F;

    friend bool operator==(const WindSource3D&, const WindSource3D&) = default;
};
SLASH_COMPONENT(WindSource3D, enabled, strength, min_gust_amount, max_gust_amount, gust_frequency,
                turbulence, point_wind, radius)

struct WindSource2D {
    bool enabled = true;
    bool point_wind = false;
    float strength = 320.0F;
    float min_gust_amount = 0.1F;
    float max_gust_amount = 0.4F;
    float gust_frequency = 0.25F;
    float turbulence = 0.1F;
    float radius = 640.0F;

    friend bool operator==(const WindSource2D&, const WindSource2D&) = default;
};
SLASH_COMPONENT(WindSource2D, enabled, strength, min_gust_amount, max_gust_amount, gust_frequency,
                turbulence, point_wind, radius)

struct PhysicsField3D {
    bool enabled = true;
    std::string type = "radial_force";
    float magnitude = 10.0F;
    std::string shape = "sphere";
    float radius = 5.0F;
    Vec3 size{10.0F, 10.0F, 10.0F};
    std::string falloff = "none";
    std::uint32_t collision_mask = 0xFFFFFFFFU;
    float noise_frequency = 2.0F;
    bool particles = true;

    friend bool operator==(const PhysicsField3D&, const PhysicsField3D&) = default;
};
SLASH_COMPONENT(PhysicsField3D, enabled, type, magnitude, shape, radius, size, falloff,
                collision_mask, noise_frequency, particles)

struct PhysicsField2D {
    bool enabled = true;
    std::string type = "radial_force";
    float magnitude = 640.0F;
    std::string shape = "sphere";
    float radius = 320.0F;
    Vec2 size{640.0F, 640.0F};
    std::string falloff = "none";
    std::uint32_t collision_mask = 0xFFFFFFFFU;
    float noise_frequency = 2.0F;
    bool particles = true;

    friend bool operator==(const PhysicsField2D&, const PhysicsField2D&) = default;
};
SLASH_COMPONENT(PhysicsField2D, enabled, type, magnitude, shape, radius, size, falloff,
                collision_mask, noise_frequency, particles)

struct NavArea2D {
    std::string navmesh;
    bool enabled = true;
    bool use_edge_connections = true;
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavArea2D&, const NavArea2D&) = default;
};
SLASH_COMPONENT(NavArea2D, navmesh, enabled, use_edge_connections, navigation_layers, enter_cost,
                travel_cost)

struct NavArea3D {
    std::string navmesh;
    bool enabled = true;
    bool use_edge_connections = true;
    std::uint32_t navigation_layers = 1;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavArea3D&, const NavArea3D&) = default;
};
SLASH_COMPONENT(NavArea3D, navmesh, enabled, use_edge_connections, navigation_layers, enter_cost,
                travel_cost)

struct NavLink2D {
    bool enabled = true;
    bool bidirectional = true;
    std::uint32_t navigation_layers = 1;
    Vec2 start_position;
    Vec2 end_position;
    float enter_cost = 0.0F;
    float travel_cost = 1.0F;

    friend bool operator==(const NavLink2D&, const NavLink2D&) = default;
};
SLASH_COMPONENT(NavLink2D, enabled, bidirectional, navigation_layers, start_position, end_position,
                enter_cost, travel_cost)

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

struct NavAgent2D {
    Vec2 target_position;
    Vec2 velocity;
    float path_desired_distance = 20.0F;
    float target_desired_distance = 10.0F;
    float path_max_distance = 100.0F;
    std::uint32_t navigation_layers = 1;
    std::string path_postprocessing = "corridorfunnel";
    bool simplify_path = false;
    bool avoidance_enabled = false;
    float simplify_epsilon = 0.0F;
    float path_return_max_length = 0.0F;
    float path_return_max_radius = 0.0F;
    int path_search_max_polygons = 4096;
    float path_search_max_distance = 0.0F;
    float radius = 10.0F;
    float neighbor_distance = 500.0F;
    int max_neighbors = 10;
    float time_horizon_agents = 1.0F;
    float time_horizon_obstacles = 0.0F;
    float max_speed = 100.0F;
    std::uint32_t avoidance_layers = 1;
    std::uint32_t avoidance_mask = 1;
    float avoidance_priority = 1.0F;

    friend bool operator==(const NavAgent2D&, const NavAgent2D&) = default;
};
SLASH_COMPONENT(NavAgent2D, target_position, path_desired_distance, target_desired_distance,
                path_max_distance, navigation_layers, path_postprocessing, simplify_path,
                simplify_epsilon, path_return_max_length, path_return_max_radius,
                path_search_max_polygons, path_search_max_distance, avoidance_enabled, velocity,
                radius, neighbor_distance, max_neighbors, time_horizon_agents,
                time_horizon_obstacles, max_speed, avoidance_layers, avoidance_mask,
                avoidance_priority)

struct NavAgent3D {
    Vec3 target_position;
    Vec3 velocity;
    float path_desired_distance = 1.0F;
    float target_desired_distance = 1.0F;
    float path_height_offset = 0.0F;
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

struct NpcAgent {
    std::string brain;
    std::map<std::string, int> facts;
    std::string goal;
    std::vector<std::string> plan;
    float action_time = 0.0F;
    float think_interval = 0.5F;
    float think_in = 0.0F;
    float speed = 2.0F;
    float arrive_distance = 0.5F;
    int waypoint = 0;
    entt::entity story = entt::null;
    bool enabled = true;

    friend bool operator==(const NpcAgent&, const NpcAgent&) = default;
};
SLASH_COMPONENT(NpcAgent, brain, facts, goal, plan, action_time, think_interval, think_in, speed,
                arrive_distance, waypoint, story, enabled)

struct Perceived {
    entt::entity entity = entt::null;
    std::string sense = "sight";
    std::string group;
    Vec3 position;
    float age = 0.0F;
    float strength = 1.0F;

    friend bool operator==(const Perceived&, const Perceived&) = default;
};
SLASH_REFLECT(Perceived, entity, sense, group, position, age, strength)

struct Perceiver {
    float sight_radius = 15.0F;
    float lose_sight_radius = 18.0F;
    float sight_angle = 60.0F;
    float eye_height = 1.6F;
    bool line_of_sight = true;
    float hearing_range = 20.0F;
    float memory = 5.0F;
    std::vector<std::string> groups;
    std::vector<Perceived> known;
    bool enabled = true;

    friend bool operator==(const Perceiver&, const Perceiver&) = default;
};
SLASH_COMPONENT(Perceiver, sight_radius, lose_sight_radius, sight_angle, eye_height, line_of_sight,
                hearing_range, memory, groups, known, enabled)

struct PerceptionSource {
    std::string group;
    bool visible = true;
    float height = 1.0F;

    friend bool operator==(const PerceptionSource&, const PerceptionSource&) = default;
};
SLASH_COMPONENT(PerceptionSource, group, visible, height)

struct Crowd3D {
    int count = 100;
    std::uint32_t seed = 0;
    Vec3 extents{10.0F, 0.0F, 10.0F};
    std::vector<Vec3> goals;
    float speed = 1.4F;
    float speed_variation = 0.2F;
    float radius = 0.3F;
    float separation = 1.0F;
    float arrive_distance = 0.5F;
    bool use_navigation = true;
    std::uint32_t navigation_layers = 1;
    Vec3 lod_distances{20.0F, 60.0F, 150.0F};
    entt::entity viewer = entt::null;
    std::vector<float> agents;
    std::int64_t arrived = 0;
    bool enabled = true;

    friend bool operator==(const Crowd3D&, const Crowd3D&) = default;
};
SLASH_COMPONENT(Crowd3D, count, seed, extents, goals, speed, speed_variation, radius, separation,
                arrive_distance, use_navigation, navigation_layers, lod_distances, viewer, agents,
                arrived, enabled)

struct QuestProgress {
    std::string state = "waiting";
    std::string stage;
    std::vector<std::string> reached;
    std::vector<std::string> done;

    friend bool operator==(const QuestProgress&, const QuestProgress&) = default;
};
SLASH_REFLECT(QuestProgress, state, stage, reached, done)

struct QuestLog {
    std::map<std::string, QuestProgress> quests;
    std::map<std::string, int> facts;
    bool enabled = true;

    friend bool operator==(const QuestLog&, const QuestLog&) = default;
};
SLASH_COMPONENT(QuestLog, quests, facts, enabled)

struct Conversation {
    std::string dialogue;
    std::string line;
    entt::entity speaker = entt::null;
    std::vector<std::string> said;

    friend bool operator==(const Conversation&, const Conversation&) = default;
};
SLASH_COMPONENT(Conversation, dialogue, line, speaker, said)

struct ActiveEffect {
    std::string set;
    std::string effect;
    float remaining = -1.0F;
    float period = 0.0F;
    int stacks = 1;
    entt::entity source = entt::null;

    friend bool operator==(const ActiveEffect&, const ActiveEffect&) = default;
};
SLASH_REFLECT(ActiveEffect, set, effect, remaining, period, stacks, source)

struct AbilitySystem {
    std::string set;
    std::vector<std::string> abilities;
    std::map<std::string, float> base;
    std::vector<std::string> tags;
    std::vector<ActiveEffect> effects;
    std::map<std::string, float> cooldowns;
    std::map<std::string, float> attributes;
    std::vector<std::string> owned;
    std::string invalid;
    bool enabled = true;

    friend bool operator==(const AbilitySystem&, const AbilitySystem&) = default;
};
SLASH_COMPONENT(AbilitySystem, set, abilities, base, tags, effects, cooldowns, attributes, owned,
                invalid, enabled)

struct GradientPoint {
    float offset = 0.0F;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const GradientPoint&, const GradientPoint&) = default;
};
SLASH_REFLECT(GradientPoint, offset, color)

struct Emitter2D {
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
    std::string draw_order = "index";
    std::string texture;
    std::string filter = "inherit";
    std::string material;
    std::string emission_shape = "point";
    std::map<std::string, json::Value> material_params;
    int amount = 8;
    int seed = 0;
    int columns = 1;
    int rows = 1;
    int sort_order = 0;
    bool sort_order_relative = true;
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
    float wind_influence = 0.0F;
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

struct Emitter3D {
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
    std::string draw_order = "index";
    std::string mesh;
    std::string cast_shadow = "on";
    std::string emission_shape = "point";
    std::uint32_t layers = 1;
    int amount = 8;
    int seed = 0;
    float lifetime = 1.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float lifetime_randomness = 0.0F;
    float wind_influence = 0.0F;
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

struct GpuEmitter2D {
    std::string particle_rules;
    std::string texture;
    std::string filter = "inherit";
    std::string material;
    std::string draw_order = "lifetime";
    std::map<std::string, json::Value> material_params;
    int amount = 8;
    int seed = 0;
    int fixed_rate = 30;
    int columns = 1;
    int rows = 1;
    int sort_order = 0;
    bool sort_order_relative = true;
    int light_layers = 1;
    int trail_sections = 8;
    int trail_section_subdivisions = 4;
    entt::entity sub_emitter{entt::null};
    float amount_ratio = 1.0F;
    float lifetime = 1.0F;
    float interp_to_end = 0.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float collision_size = 1.0F;
    float trail_lifetime = 0.3F;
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

struct GpuEmitter3D {
    std::string particle_rules;
    std::string mesh_1;
    std::string mesh_2;
    std::string mesh_3;
    std::string mesh_4;
    std::string draw_order = "index";
    std::string transform_align = "disabled";
    std::string cast_shadow = "on";
    std::uint32_t layers = 1;
    int amount = 8;
    int mesh_count = 1;
    int seed = 0;
    int fixed_rate = 30;
    float amount_ratio = 1.0F;
    float lifetime = 1.0F;
    float interp_to_end = 0.0F;
    float preprocess = 0.0F;
    float speed_scale = 1.0F;
    float burst = 0.0F;
    float randomness = 0.0F;
    float collision_size = 0.01F;
    float wind_influence = 0.0F;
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

struct ParticleAttractorSphere3D {
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU;
    float radius = 1.0F;

    friend bool operator==(const ParticleAttractorSphere3D&,
                           const ParticleAttractorSphere3D&) = default;
};
SLASH_COMPONENT(ParticleAttractorSphere3D, strength, attenuation, directionality, layer_filter,
                radius)

struct ParticleAttractorBox3D {
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU;
    Vec3 size{2.0F, 2.0F, 2.0F};

    friend bool operator==(const ParticleAttractorBox3D&, const ParticleAttractorBox3D&) = default;
};
SLASH_COMPONENT(ParticleAttractorBox3D, strength, attenuation, directionality, layer_filter, size)

struct ParticleFlowField3D {
    std::string texture;
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::uint32_t layer_filter = 0xFFFFFU;
    Vec3 size{2.0F, 2.0F, 2.0F};
    int slices_horizontal = 8;
    int slices_vertical = 8;

    friend bool operator==(const ParticleFlowField3D&, const ParticleFlowField3D&) = default;
};
SLASH_COMPONENT(ParticleFlowField3D, strength, attenuation, directionality, layer_filter, size,
                texture, slices_horizontal, slices_vertical)

struct ParticleColliderSphere3D {
    std::uint32_t layer_filter = 0xFFFFFU;
    float radius = 1.0F;

    friend bool operator==(const ParticleColliderSphere3D&,
                           const ParticleColliderSphere3D&) = default;
};
SLASH_COMPONENT(ParticleColliderSphere3D, layer_filter, radius)

struct ParticleColliderBox3D {
    std::uint32_t layer_filter = 0xFFFFFU;
    Vec3 size{2.0F, 2.0F, 2.0F};

    friend bool operator==(const ParticleColliderBox3D&, const ParticleColliderBox3D&) = default;
};
SLASH_COMPONENT(ParticleColliderBox3D, layer_filter, size)

struct ParticleColliderSdf3D {
    std::uint32_t layer_filter = 0xFFFFFU;
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string resolution = "64";
    float thickness = 1.0F;
    std::uint32_t bake_mask = 0xFFFFFFFFU;
    std::string texture;
    int slices_horizontal = 1;
    int slices_vertical = 1;

    friend bool operator==(const ParticleColliderSdf3D&, const ParticleColliderSdf3D&) = default;
};
SLASH_COMPONENT(ParticleColliderSdf3D, layer_filter, size, resolution, thickness, bake_mask,
                texture, slices_horizontal, slices_vertical)

struct ParticleColliderHeight3D {
    std::uint32_t layer_filter = 0xFFFFFU;
    Vec3 size{2.0F, 2.0F, 2.0F};
    std::string resolution = "1024";
    std::string update_mode = "when_moved";
    bool follow_camera_enabled = false;
    std::uint32_t heightfield_mask = 0xFFFFFU;

    friend bool operator==(const ParticleColliderHeight3D&,
                           const ParticleColliderHeight3D&) = default;
};
SLASH_COMPONENT(ParticleColliderHeight3D, layer_filter, size, resolution, update_mode,
                follow_camera_enabled, heightfield_mask)

struct SoundPlayer {
    std::string stream;
    float volume_db = 0.0F;
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;
    bool stream_paused = false;
    int max_polyphony = 1;
    std::string bus = "Master";
    std::string mix_target = "stereo";
    std::map<std::string, json::Value> parameters;

    friend bool operator==(const SoundPlayer&, const SoundPlayer&) = default;
};
SLASH_COMPONENT(SoundPlayer, stream, volume_db, pitch, playing, autoplay, stream_paused,
                max_polyphony, bus, mix_target, parameters)

struct SoundPlayer2D {
    std::string stream;
    float volume_db = 0.0F;
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;
    bool stream_paused = false;
    float max_distance = 2000.0F;
    float attenuation = 1.0F;
    int max_polyphony = 1;
    float panning_strength = 1.0F;
    std::string bus = "Master";
    std::uint32_t zone_mask = 1;
    std::map<std::string, json::Value> parameters;

    friend bool operator==(const SoundPlayer2D&, const SoundPlayer2D&) = default;
};
SLASH_COMPONENT(SoundPlayer2D, stream, volume_db, pitch, playing, autoplay, stream_paused,
                max_distance, attenuation, max_polyphony, panning_strength, bus, zone_mask,
                parameters)

struct Listener2D {
    bool current = false;

    friend bool operator==(const Listener2D&, const Listener2D&) = default;
};
SLASH_COMPONENT(Listener2D, current)

struct SoundPlayer3D {
    std::string stream;
    std::string attenuation_model = "inverse_distance";
    float volume_db = 0.0F;
    float reference_distance = 10.0F;
    float max_volume_db = 3.0F;
    float pitch = 1.0F;
    bool playing = false;
    bool autoplay = false;
    bool stream_paused = false;
    float max_distance = 0.0F;
    int max_polyphony = 1;
    float panning_strength = 1.0F;
    std::string bus = "Master";
    std::uint32_t zone_mask = 1;
    bool emission_angle_enabled = false;
    float emission_angle_degrees = 45.0F;
    float emission_angle_filter_attenuation_db = -12.0F;
    float attenuation_filter_cutoff_hz = 5000.0F;
    float attenuation_filter_db = -24.0F;
    std::string doppler_tracking = "disabled";
    std::map<std::string, json::Value> parameters;
    bool occlusion_enabled = false;
    std::uint32_t occlusion_mask = 1;
    float occlusion_volume_db = -6.0F;
    float occlusion_filter_db = -18.0F;
    float occlusion_fade_seconds = 0.1F;

    friend bool operator==(const SoundPlayer3D&, const SoundPlayer3D&) = default;
};
SLASH_COMPONENT(SoundPlayer3D, stream, attenuation_model, volume_db, reference_distance,
                max_volume_db, pitch, playing, autoplay, stream_paused, max_distance, max_polyphony,
                panning_strength, bus, zone_mask, emission_angle_enabled, emission_angle_degrees,
                emission_angle_filter_attenuation_db, attenuation_filter_cutoff_hz,
                attenuation_filter_db, doppler_tracking, parameters, occlusion_enabled,
                occlusion_mask, occlusion_volume_db, occlusion_filter_db, occlusion_fade_seconds)

struct Listener3D {
    bool current = false;
    std::string doppler_tracking = "disabled";

    friend bool operator==(const Listener3D&, const Listener3D&) = default;
};
SLASH_COMPONENT(Listener3D, current, doppler_tracking)

struct Subtitles {
    std::string file;

    friend bool operator==(const Subtitles&, const Subtitles&) = default;
};
SLASH_COMPONENT(Subtitles, file)

struct SubtitleDisplay {
    bool captions = false;
    bool speaker_names = true;
    int max_lines = 2;

    friend bool operator==(const SubtitleDisplay&, const SubtitleDisplay&) = default;
};
SLASH_COMPONENT(SubtitleDisplay, captions, speaker_names, max_lines)

void register_builtin_components(ComponentRegistry& registry);

struct Widget {
    std::vector<entt::entity> children;
    std::string grow_horizontal = "end";
    std::string grow_vertical = "end";
    std::string sizing_horizontal = "fill";
    std::string sizing_vertical = "fill";
    std::string filter = "inherit";
    std::string theme;
    std::string theme_type_variation;
    std::string tooltip_text;
    std::string pointer_mode;
    std::string focus_mode;
    std::string layout_direction = "inherited";
    std::string auto_translate_mode = "inherit";
    std::string tooltip_auto_translate_mode = "inherit";
    std::string accessibility_name;
    std::string accessibility_description;
    std::string accessibility_live = "off";
    std::vector<entt::entity> accessibility_controls_nodes;
    std::vector<entt::entity> accessibility_described_by_nodes;
    std::vector<entt::entity> accessibility_labeled_by_nodes;
    std::vector<entt::entity> accessibility_flow_to_nodes;
    std::map<std::string, Vec4> theme_colors;
    std::map<std::string, int> theme_constants;
    std::map<std::string, std::string> theme_fonts;
    std::map<std::string, int> theme_font_sizes;
    std::map<std::string, std::string> theme_icons;
    std::map<std::string, json::Value> theme_styles;
    Vec4 tint{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 own_tint{1.0F, 1.0F, 1.0F, 1.0F};
    Vec2 min_size;
    Vec2 scale{1.0F, 1.0F};
    Vec2 pivot;
    float anchor_left = 0.0F;
    float anchor_top = 0.0F;
    float anchor_right = 0.0F;
    float anchor_bottom = 0.0F;
    float offset_left = 0.0F;
    float offset_top = 0.0F;
    float offset_right = 0.0F;
    float offset_bottom = 0.0F;
    float rotation = 0.0F;
    float stretch_ratio = 1.0F;
    int sort_order = 0;
    bool sort_order_relative = true;
    bool top_level = false;
    entt::entity focus_left = entt::null;
    entt::entity focus_top = entt::null;
    entt::entity focus_right = entt::null;
    entt::entity focus_bottom = entt::null;
    entt::entity focus_next = entt::null;
    entt::entity focus_previous = entt::null;
    bool visible = true;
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

struct DragAndDrop {
    json::Value drag_data;
    std::vector<json::Value> can_drop;
    entt::entity drag_preview = entt::null;

    friend bool operator==(const DragAndDrop&, const DragAndDrop&) = default;
};
SLASH_COMPONENT(DragAndDrop, drag_data, can_drop, drag_preview)

struct Label {
    std::string text;
    std::string horizontal_alignment = "left";
    std::string vertical_alignment = "top";
    std::string wrap = "off";
    std::string overflow = "no_trimming";
    std::string ellipsis_char = "\u2026";
    std::string visible_characters_behavior = "chars_before_shaping";
    std::string text_direction = "auto";
    std::string language{}; // NOLINT(readability-redundant-member-init)
    int lines_skipped = 0;
    int max_lines_visible = -1;
    int visible_characters = -1;
    bool clip_text = false;
    bool uppercase = false;

    friend bool operator==(const Label&, const Label&) = default;
};
SLASH_COMPONENT(Label, text, horizontal_alignment, vertical_alignment, wrap, clip_text, overflow,
                ellipsis_char, uppercase, lines_skipped, max_lines_visible, visible_characters,
                visible_characters_behavior, text_direction, language)

struct ColorFill {
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const ColorFill&, const ColorFill&) = default;
};
SLASH_COMPONENT(ColorFill, color)

struct Panel {
    friend bool operator==(const Panel&, const Panel&) = default;
};
SLASH_COMPONENT(Panel)

struct Picture {
    std::string texture;
    std::string expand_mode = "keep_size";
    std::string stretch_mode = "scale";
    bool flip_h = false;
    bool flip_v = false;

    friend bool operator==(const Picture&, const Picture&) = default;
};
SLASH_COMPONENT(Picture, texture, expand_mode, stretch_mode, flip_h, flip_v)

struct Video {
    std::string stream;
    bool playing = false;
    bool autoplay = false;
    bool paused = false;
    bool loop = false;
    bool expand = false;
    float speed_scale = 1.0F;
    double stream_position = 0.0;
    std::string bus = "Master";
    float volume_db = 0.0F;
    int audio_track = 0;

    friend bool operator==(const Video&, const Video&) = default;
};
SLASH_COMPONENT(Video, stream, playing, autoplay, paused, loop, expand, speed_scale,
                stream_position, volume_db, bus, audio_track)

struct NineSlice {
    std::string texture;
    std::string stretch_horizontal = "stretch";
    std::string stretch_vertical = "stretch";
    Vec4 region;
    int border_left = 0;
    int border_top = 0;
    int border_right = 0;
    int border_bottom = 0;
    bool fill_center = true;

    friend bool operator==(const NineSlice&, const NineSlice&) = default;
};
SLASH_COMPONENT(NineSlice, texture, fill_center, region, border_left, border_top, border_right,
                border_bottom, stretch_horizontal, stretch_vertical)

struct ProgressBar {
    std::string fill_mode = "begin_to_end";
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 0.01;
    double value = 0.0;
    bool allow_greater = false;
    bool allow_lesser = false;
    bool show_percentage = true;

    friend bool operator==(const ProgressBar&, const ProgressBar&) = default;
};
SLASH_COMPONENT(ProgressBar, min_value, max_value, step, value, allow_greater, allow_lesser,
                fill_mode, show_percentage)

struct Slider {
    std::string ticks_position = "bottom_right";
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 1.0;
    double page = 0.0;
    double value = 0.0;
    int tick_count = 0;
    bool rounded = false;
    bool allow_greater = false;
    bool allow_lesser = false;
    bool editable = true;
    bool scrollable = true;
    bool ticks_on_borders = false;
    bool vertical = false;

    friend bool operator==(const Slider&, const Slider&) = default;
};
SLASH_COMPONENT(Slider, min_value, max_value, step, page, value, rounded, allow_greater,
                allow_lesser, editable, scrollable, tick_count, ticks_on_borders, ticks_position,
                vertical)

struct ScrollBar {
    double min_value = 0.0;
    double max_value = 100.0;
    double step = 0.0;
    double page = 0.0;
    double value = 0.0;
    float custom_step = -1.0F;
    bool rounded = false;
    bool allow_greater = false;
    bool allow_lesser = false;
    bool vertical = false;

    friend bool operator==(const ScrollBar&, const ScrollBar&) = default;
};
SLASH_COMPONENT(ScrollBar, min_value, max_value, step, page, value, rounded, allow_greater,
                allow_lesser, custom_step, vertical)

struct Button {
    std::vector<std::string> button_mask{"left"};
    std::vector<json::Value> shortcut;
    std::string text;
    std::string icon;
    std::string alignment = "center";
    std::string overflow = "no_trimming";
    std::string wrap = "off";
    std::string icon_alignment = "left";
    std::string vertical_icon_alignment = "center";
    std::string press_on = "release";
    std::string button_group;
    std::string text_direction = "auto";
    std::string language{}; // NOLINT(readability-redundant-member-init)
    bool flat = false;
    bool clip_text = false;
    bool expand_icon = false;
    bool disabled = false;
    bool toggles = false;
    bool pressed = false;
    bool hold_outside = false;
    bool shortcut_feedback = true;

    friend bool operator==(const Button&, const Button&) = default;
};
SLASH_COMPONENT(Button, text, icon, flat, alignment, overflow, wrap, clip_text, icon_alignment,
                vertical_icon_alignment, expand_icon, disabled, toggles, pressed, press_on,
                button_mask, hold_outside, button_group, shortcut, shortcut_feedback,
                text_direction, language)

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

struct PopupMenuItem {
    std::string text;
    std::string icon;
    std::string checkable = "none";
    std::string tooltip;
    int id = -1;
    int indent = 0;
    bool checked = false;
    bool disabled = false;
    bool separator = false;
    std::string auto_translate_mode = "inherit";

    friend bool operator==(const PopupMenuItem&, const PopupMenuItem&) = default;
};
SLASH_REFLECT(PopupMenuItem, text, icon, checkable, checked, id, disabled, separator, indent,
              tooltip, auto_translate_mode)

struct OptionButtonItem {
    std::string text;
    std::string icon;
    std::string tooltip;
    int id = -1;
    bool disabled = false;
    bool separator = false;
    std::string auto_translate_mode = "inherit";

    friend bool operator==(const OptionButtonItem&, const OptionButtonItem&) = default;
};
SLASH_REFLECT(OptionButtonItem, text, icon, id, disabled, separator, tooltip, auto_translate_mode)

struct PopupList {
    std::vector<PopupMenuItem> items;
    std::string theme;
    std::string layout_direction = "inherited";
    Vec2 position;
    bool visible = false;
    bool hide_on_item_selection = true;
    bool hide_on_checkable_item_selection = true;
    bool allow_search = true;

    friend bool operator==(const PopupList&, const PopupList&) = default;
};
SLASH_COMPONENT(PopupList, items, position, visible, hide_on_item_selection,
                hide_on_checkable_item_selection, allow_search, theme, layout_direction)

struct Dropdown : Button {
    Dropdown() {
        toggles = true;
        alignment = "left";
        press_on = "press";
    }

    std::vector<OptionButtonItem> items;
    int selected = -1;
    bool fit_to_longest_item = true;
    bool allow_reselect = false;

    friend bool operator==(const Dropdown&, const Dropdown&) = default;
};
SLASH_COMPONENT(Dropdown, items, selected, fit_to_longest_item, allow_reselect, flat, alignment,
                overflow, wrap, clip_text, icon_alignment, vertical_icon_alignment, expand_icon,
                disabled, toggles, pressed, press_on, button_mask, hold_outside, button_group,
                shortcut, shortcut_feedback, text_direction, language)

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

struct ImageButton {
    std::vector<std::string> button_mask{"left"};
    std::vector<json::Value> shortcut;
    std::string texture_normal;
    std::string texture_pressed;
    std::string texture_hover;
    std::string texture_disabled;
    std::string texture_focused;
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

struct TextField {
    std::string text;
    std::string placeholder_text;
    std::string alignment = "left";
    int max_length = 0;
    bool editable = true;
    bool keep_editing_on_text_submit = false;
    bool expand_to_text_length = false;
    bool backspace_deletes_composite_character_enabled = false;
    bool virtual_keyboard_enabled = true;
    bool virtual_keyboard_show_on_focus = true;
    std::string virtual_keyboard_type = "default";
    bool clear_button_enabled = false;
    bool shortcut_keys_enabled = true;
    bool selecting_enabled = true;
    bool deselect_on_focus_loss_enabled = true;
    bool drag_and_drop_selection_enabled = true;
    std::string right_icon;
    std::string icon_expand_mode = "original_size";
    float right_icon_scale = 1.0F;
    bool flat = false;
    bool select_all_on_focus = false;
    bool caret_blink = false;
    float caret_blink_interval = 0.65F;
    int caret_column = 0;
    bool caret_force_displayed = false;
    bool caret_mid_grapheme = false;
    bool secret = false;
    std::string secret_character = "\u2022";
    std::string text_direction = "auto";
    std::string language{}; // NOLINT(readability-redundant-member-init)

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

struct TextEditGutterLine {
    int line = 0;
    std::string text;
    std::string icon;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    friend bool operator==(const TextEditGutterLine&, const TextEditGutterLine&) = default;
};
SLASH_REFLECT(TextEditGutterLine, line, text, icon, color)

struct TextEditGutter {
    std::string name;
    std::string type = "string";
    int width = 24;
    bool draw = true;
    std::vector<TextEditGutterLine> lines;

    friend bool operator==(const TextEditGutter&, const TextEditGutter&) = default;
};
SLASH_REFLECT(TextEditGutter, name, type, width, draw, lines)

struct TextArea {
    std::string text;
    std::string placeholder_text;
    bool editable = true;
    bool backspace_deletes_composite_character_enabled = false;
    bool shortcut_keys_enabled = true;
    bool selecting_enabled = true;
    bool deselect_on_focus_loss_enabled = true;
    bool drag_and_drop_selection_enabled = true;
    bool empty_selection_clipboard_enabled = true;
    std::string wrap_mode = "none";
    std::string wrap = "word_smart";
    bool tab_input_mode = true;
    bool virtual_keyboard_enabled = true;
    bool virtual_keyboard_show_on_focus = true;
    bool scroll_past_end_of_file = false;
    double scroll_vertical = 0.0;
    int scroll_horizontal = 0;
    bool scroll_fit_content_height = false;
    bool scroll_fit_content_width = false;
    std::string caret_type = "line";
    bool caret_blink = false;
    float caret_blink_interval = 0.65F;
    bool caret_draw_when_editable_disabled = false;
    bool caret_move_on_right_click = true;
    bool caret_mid_grapheme = false;
    int caret_line = 0;
    int caret_column = 0;
    bool highlight_current_line = false;
    bool draw_tabs = false;
    bool draw_spaces = false;
    bool highlight_all_occurrences = false;
    std::string search_text;
    std::vector<std::string> search_flags;
    std::string text_direction = "auto";
    std::string language{}; // NOLINT(readability-redundant-member-init)
    std::vector<TextEditGutter> gutters;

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

struct SyntaxColors {
    Vec4 number_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 symbol_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 function_color{0.0F, 0.0F, 0.0F, 1.0F};
    Vec4 member_variable_color{0.0F, 0.0F, 0.0F, 1.0F};
    std::map<std::string, Vec4> keyword_colors;
    std::map<std::string, Vec4> member_keyword_colors;
    std::map<std::string, Vec4> color_regions;

    friend bool operator==(const SyntaxColors&, const SyntaxColors&) = default;
};
SLASH_COMPONENT(SyntaxColors, number_color, symbol_color, function_color, member_variable_color,
                keyword_colors, member_keyword_colors, color_regions)

struct CodeEditor {
    bool gutters_draw_breakpoints_gutter = false;
    bool gutters_draw_bookmarks = false;
    bool gutters_draw_executing_lines = false;
    bool gutters_draw_line_numbers = false;
    bool gutters_zero_pad_line_numbers = false;
    int gutters_line_numbers_min_digits = 3;
    std::vector<int> line_length_guidelines;
    std::vector<int> breakpointed_lines;
    std::vector<int> bookmarked_lines;
    std::vector<int> executing_lines;

    friend bool operator==(const CodeEditor&, const CodeEditor&) = default;
};
SLASH_COMPONENT(CodeEditor, gutters_draw_breakpoints_gutter, gutters_draw_bookmarks,
                gutters_draw_executing_lines, gutters_draw_line_numbers,
                gutters_zero_pad_line_numbers, gutters_line_numbers_min_digits,
                line_length_guidelines, breakpointed_lines, bookmarked_lines, executing_lines)

struct StackBox {
    std::string alignment = "begin";
    bool vertical = false;

    friend bool operator==(const StackBox&, const StackBox&) = default;
};
SLASH_COMPONENT(StackBox, alignment, vertical)

struct GridBox {
    int columns = 1;

    friend bool operator==(const GridBox&, const GridBox&) = default;
};
SLASH_COMPONENT(GridBox, columns)

struct MarginBox {
    friend bool operator==(const MarginBox&, const MarginBox&) = default;
};
SLASH_COMPONENT(MarginBox)

struct CenterBox {
    bool use_top_left = false;

    friend bool operator==(const CenterBox&, const CenterBox&) = default;
};
SLASH_COMPONENT(CenterBox, use_top_left)

struct FlowBox {
    std::string alignment = "begin";
    std::string last_wrap_alignment = "inherit";
    bool vertical = false;
    bool reverse_fill = false;

    friend bool operator==(const FlowBox&, const FlowBox&) = default;
};
SLASH_COMPONENT(FlowBox, alignment, last_wrap_alignment, vertical, reverse_fill)

struct PanelBox {
    friend bool operator==(const PanelBox&, const PanelBox&) = default;
};
SLASH_COMPONENT(PanelBox)

struct ScrollBox {
    std::string horizontal_scroll_mode = "auto";
    std::string vertical_scroll_mode = "auto";
    int scroll_horizontal = 0;
    int scroll_vertical = 0;
    float scroll_horizontal_custom_step = -1.0F;
    float scroll_vertical_custom_step = -1.0F;
    int scroll_deadzone = 0;
    bool follow_focus = false;
    bool scroll_horizontal_by_default = false;
    bool draw_focus_border = false;

    friend bool operator==(const ScrollBox&, const ScrollBox&) = default;
};
SLASH_COMPONENT(ScrollBox, follow_focus, draw_focus_border, scroll_horizontal, scroll_vertical,
                scroll_horizontal_custom_step, scroll_vertical_custom_step, horizontal_scroll_mode,
                vertical_scroll_mode, scroll_horizontal_by_default, scroll_deadzone)

struct ReplicationProperty {
    std::string path;
    bool spawn = true;
    std::string replication_mode = "always";

    friend bool operator==(const ReplicationProperty&, const ReplicationProperty&) = default;
};
SLASH_REFLECT(ReplicationProperty, path, spawn, replication_mode)

struct NetSpawner {
    std::vector<std::string> spawnable_scenes;
    entt::entity spawn_path{entt::null};
    int spawn_limit = 0;

    friend bool operator==(const NetSpawner&, const NetSpawner&) = default;
};
SLASH_COMPONENT(NetSpawner, spawnable_scenes, spawn_path, spawn_limit)

struct NetSync {
    entt::entity root_path{entt::null};
    double replication_interval = 0.0;
    double delta_interval = 0.0;
    bool public_visibility = true;
    std::string visibility_update_mode = "idle";
    std::vector<ReplicationProperty> properties;

    friend bool operator==(const NetSync&, const NetSync&) = default;
};
SLASH_COMPONENT(NetSync, root_path, replication_interval, delta_interval, public_visibility,
                visibility_update_mode, properties)

struct NetPredict {
    std::string function;
    int controller = 0;
    std::vector<std::string> state;
    float tolerance = 0.01F;
    int history = 64;
    float interpolation = 0.1F;
    bool enabled = true;

    friend bool operator==(const NetPredict&, const NetPredict&) = default;
};
SLASH_COMPONENT(NetPredict, function, controller, state, tolerance, history, interpolation, enabled)

struct NetRewind {
    float seconds = 1.0F;

    friend bool operator==(const NetRewind&, const NetRewind&) = default;
};
SLASH_COMPONENT(NetRewind, seconds)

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

}
