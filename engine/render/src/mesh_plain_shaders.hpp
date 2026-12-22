// clang-format off
#pragma once

namespace slash::render::shaders {

inline constexpr const char* kMeshPlainVertexGlsl[] = {
R"glsl(#version 300 es

layout(std140) uniform Instance
{
    layout(row_major) mat4 model;
    layout(row_major) mat4 normal_model;
    vec4 uv1;
    vec4 lightmap_uv;
    layout(row_major) mat4 previous_model;
} _36;

layout(std140) uniform Camera
{
    layout(row_major) mat4 view_projection;
    layout(row_major) mat4 previous_view_projection;
    vec4 jitter;
} _50;

layout(location = 0) in vec3 input_position;
layout(location = 1) in vec3 input_normal;
layout(location = 2) in vec4 input_tangent;
layout(location = 3) in vec2 input_uv;
layout(location = 4) in vec4 input_color;
layout(location = 5) in vec2 input_uv2;
out vec3 v_world;
out vec3 v_normal;
out vec3 v_tangent;
out vec3 v_binormal;
out vec2 v_uv;
out vec4 v_color;
out vec2 v_uv2;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec4 _310 = vec4(input_position, 1.0) * spvWorkaroundRowMajor(_36.model);
    v_world = _310.xyz;
    v_normal = normalize(input_normal * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_tangent = normalize(input_tangent.xyz * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_binormal = normalize(normalize(cross(input_normal, input_tangent.xyz) * input_tangent.w) * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_uv = (input_uv * _36.uv1.xy) + _36.uv1.zw;
    v_color = input_color;
    v_uv2 = (input_uv2 * _36.lightmap_uv.zw) + _36.lightmap_uv.xy;
    gl_Position = _310 * spvWorkaroundRowMajor(_50.view_projection);
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
}

)glsl"};

inline constexpr const char* kMeshPlainFragmentGlsl[] = {
R"glsl(#version 300 es
precision highp float;
precision highp int;

struct Light
{
    highp vec4 position;
    highp vec4 direction;
    highp vec4 color;
    highp vec4 params;
    highp vec4 shadow;
};

struct VoxelLighting3D
{
    highp vec4 rows[3];
    highp vec4 size;
    highp vec4 params;
    highp vec4 levels[10];
};

const vec2 _1380[13] = vec2[](vec2(0.0), vec2(2.0, 0.0), vec2(-2.0, 0.0), vec2(0.0, 2.0), vec2(0.0, -2.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0), vec2(1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0));

struct DirectionalShadow
{
    highp mat4 matrices[4];
    highp vec4 splits;
    highp vec4 normal_bias;
    highp vec4 params;
    highp vec4 options;
};

struct PositionalShadow
{
    highp mat4 light;
    highp mat4 faces[6];
    highp vec4 rects[6];
    highp vec4 params;
    highp vec4 position;
};

float _7970;

layout(std140) uniform Scene
{
    highp vec4 camera;
    highp vec4 ambient;
    highp vec4 tonemap;
    highp vec4 fog_color;
    highp vec4 fog;
    highp vec4 fog_depth;
    highp vec4 sky;
    highp vec4 sky_rows[3];
    highp vec4 cluster;
    highp vec4 ssao;
    highp vec4 view_rows[3];
    highp vec4 reflections;
    highp vec4 scene_voxel_gi;
    highp vec4 decal_info;
    highp vec4 screen;
    highp vec4 clip_rows[3];
    highp vec4 volumetric_fog;
    highp vec4 fog_volume;
    Light lights[64];
} _551;

layout(std140) uniform Surface
{
    highp vec4 albedo;
    highp vec4 emission;
    highp vec4 surface;
    highp vec4 metallic_channel;
    highp vec4 roughness_channel;
    uvec4 options;
    highp vec4 terrain_uv;
    highp vec4 terrain_opacity;
    highp vec4 lightmap;
    highp vec4 capture[9];
    highp vec4 voxel_gi;
    VoxelLighting3D voxel_gis[2];
    highp vec4 sss_params;
    highp vec4 sss_transmittance;
} _702;

layout(std140) uniform Shadows
{
    highp vec4 camera_z;
    highp vec4 filters;
    layout(row_major) DirectionalShadow directional_shadows[4];
    layout(row_major) PositionalShadow positional_shadows[16];
    highp vec4 virtual_shadow;
    uvec4 virtual_mask[8];
    uvec4 virtual_first[4];
} _1473;

uniform highp sampler2DShadow positional_atlas;
uniform highp sampler2DShadow directional_atlas;
uniform highp sampler2D ground_normal_3;
uniform highp samplerCube radiance_map;
uniform highp sampler2D albedo_texture;
uniform highp sampler2D roughness_texture;
uniform highp sampler2D emission_texture;
uniform highp sampler2D ground_normal_0;
uniform highp sampler2D metallic_texture;
uniform highp sampler2D normal_texture;
uniform highp sampler2D ground_texture_2;
uniform highp sampler2D ground_texture_3;
uniform highp sampler2D ground_normal_1;
uniform highp sampler2D ground_normal_2;

in highp vec3 v_world;
in highp vec3 v_normal;
in highp vec3 v_tangent;
in highp vec3 v_binormal;
in highp vec2 v_uv;
in highp vec4 v_color;
in highp vec2 v_uv2;
layout(location = 0) out highp vec4 _entryPointOutput;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    bool _3883 = (_702.options.w & 1u) != 0u;
    highp vec4 _3805 = vec4(1.0);
    highp vec4 _7519;
    highp vec4 _7536;
    highp vec4 _7551;
    highp vec4 _7564;
    highp vec4 _7577;
    highp vec4 _7590;
    highp vec4 _7603;
    highp vec4 _7616;
    highp vec4 _7629;
    highp vec4 _7642;
    if (_3883)
    {
        highp vec4 _3891 = texture(albedo_texture, v_uv);
        highp vec4 _3895 = texture(roughness_texture, v_uv);
        _3805 = texture(emission_texture, v_uv * _702.terrain_uv.x);
        highp vec4 _3918 = texture(metallic_texture, v_uv);
        highp vec4 _3925 = texture(normal_texture, v_uv * _702.terrain_uv.y);
        highp vec4 _3932 = texture(ground_texture_2, v_uv * _702.terrain_uv.z);
        highp vec4 _3939 = texture(ground_texture_3, v_uv * _702.terrain_uv.w);
        highp vec4 _7569;
        if ((_702.options.w & 16u) != 0u)
        {
            _7569 = texture(ground_normal_0, v_uv * _702.terrain_uv.x);
        }
        else
        {
            _7569 = vec4(1.0);
        }
        highp vec4 _7581;
        if ((_702.options.w & 32u) != 0u)
        {
            _7581 = texture(ground_normal_1, v_uv * _702.terrain_uv.y);
        }
        else
        {
            _7581 = vec4(1.0);
        }
        highp vec4 _7593;
        if ((_702.options.w & 64u) != 0u)
        {
            _7593 = texture(ground_normal_2, v_uv * _702.terrain_uv.z);
        }
        else
        {
            _7593 = vec4(1.0);
        }
        highp vec4 _7605;
        if ((_702.options.w & 128u) != 0u)
        {
            _7605 = texture(ground_normal_3, v_uv * _702.terrain_uv.w);
        }
        else
        {
            _7605 = vec4(1.0);
        }
        _7642 = _3939;
        _7629 = _3932;
        _7616 = _3925;
        _7603 = _7605;
        _7590 = _7593;
        _7577 = _7581;
        _7564 = _7569;
        _7551 = _3895;
        _7536 = _3918;
        _7519 = _3891;
    }
    else
    {
        highp vec4 _7529;
        if ((_702.options.x & 8192u) != 0u)
        {
            _7529 = texture(albedo_texture, v_uv);
        }
        else
        {
            _7529 = vec4(1.0);
        }
        highp vec4 _7545;
        if ((_702.options.x & 16384u) != 0u)
        {
            _7545 = texture(metallic_texture, v_uv);
        }
        else
        {
            _7545 = vec4(1.0);
        }
        highp vec4 _7559;
        if ((_702.options.x & 32768u) != 0u)
        {
            _7559 = texture(roughness_texture, v_uv);
        }
        else
        {
            _7559 = vec4(1.0);
        }
        if ((_702.options.x & 8u) != 0u)
        {
            _3805 = texture(emission_texture, v_uv);
        }
        highp vec4 _7622;
        if ((_702.options.x & 16u) != 0u)
        {
            _7622 = texture(normal_texture, v_uv);
        }
        else
        {
            _7622 = vec4(1.0);
        }
        _7642 = vec4(1.0);
        _7629 = vec4(1.0);
        _7616 = _7622;
        _7603 = vec4(1.0);
        _7590 = vec4(1.0);
        _7577 = vec4(1.0);
        _7564 = vec4(1.0);
        _7551 = _7559;
        _7536 = _7545;
        _7519 = _7529;
    }
    highp vec4 _3815 = _702.albedo * _7519;
    if ((_702.options.x & 2u) != 0u)
    {
        _3815 *= v_color;
    }
    highp float _4054 = ((_702.options.x & 64u) != 0u) ? _3815.w : 1.0;
    highp float _7731;
    if ((_702.options.x & 4u) != 0u)
    {
        if (_4054 < uintBitsToFloat(_702.options.y))
        {
            discard;
        }
        _7731 = 1.0;
    }
    else
    {
        _7731 = _4054;
    }
    highp vec3 _3818 = vec3(0.0);
    highp vec3 _3819 = vec3(0.0);
    highp vec3 _7671;
    highp float _7686;
    highp float _7694;
    if (_3883)
    {
        highp vec4 _3828[4] = vec4[](_7564, _7577, _7590, _7603);
        highp vec4 _3829[4] = vec4[](_3805, _7616, _7629, _7642);
        highp vec4 _4492 = (vec4(_3829[0].w, _3829[1].w, _3829[2].w, _3829[3].w) + _7536) * smoothstep(vec4(0.0), vec4(0.0500000007450580596923828125), _7536);
        highp vec4 _4482 = _4492;
        highp vec4 _4483 = _4492 + vec4(0.20000000298023223876953125);
        _4483.x -= max(_4482.y, max(_4482.z, _4482.w));
        _4483.y -= max(_4482.x, max(_4482.z, _4482.w));
        _4483.z -= max(_4482.y, max(_4482.x, _4482.w));
        _4483.w -= max(_4482.y, max(_4482.z, _4482.x));
        highp vec4 _4548 = clamp(_4483, vec4(0.0), vec4(1.0));
        bvec4 _4135 = bvec4((_702.options.w & 2u) != 0u);
        highp vec4 _3831 = vec4(_4135.x ? _4548.x : _7536.x, _4135.y ? _4548.y : _7536.y, _4135.z ? _4548.z : _7536.z, _4135.w ? _4548.w : _7536.w);
        highp float _4148 = max(((_3831.x + _3831.y) + _3831.z) + _3831.w, 9.9999999747524270787835121154785e-07);
        bvec4 _4162 = bvec4((_702.options.w & 16u) != 0u);
        highp vec4 _4163 = vec4(_4162.x ? _3828[0u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _4162.y ? _3828[0u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _4162.z ? _3828[0u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _4162.w ? _3828[0u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        highp vec4 _3838 = _4163;
        highp float _4168 = _3831.x / _4148;
        highp vec3 _4560 = _3829[0u].xyz * ((_3829[0u].xyz * ((_3829[0u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _4183 = bvec3((_702.options.w & 256u) != 0u);
        highp float _4199 = _3838.w;
        highp vec3 _4561 = (_4163.xzy * 2.0) - vec3(1.0);
        _4561.z = -_4561.z;
        _3819 += (_4561 * _4168);
        bvec4 _8226 = bvec4((_702.options.w & 32u) != 0u);
        highp vec4 _8227 = vec4(_8226.x ? _3828[1u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _8226.y ? _3828[1u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _8226.z ? _3828[1u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _8226.w ? _3828[1u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _3838 = _8227;
        highp float _8230 = _3831.y / _4148;
        highp vec3 _8246 = _3829[1u].xyz * ((_3829[1u].xyz * ((_3829[1u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _8247 = bvec3((_702.options.w & 512u) != 0u);
        highp float _8258 = _3838.w;
        _4561 = (_8227.xzy * 2.0) - vec3(1.0);
        _4561.z = -_4561.z;
        _3819 += (_4561 * _8230);
        bvec4 _8287 = bvec4((_702.options.w & 64u) != 0u);
        highp vec4 _8288 = vec4(_8287.x ? _3828[2u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _8287.y ? _3828[2u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _8287.z ? _3828[2u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _8287.w ? _3828[2u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _3838 = _8288;
        highp float _8291 = _3831.z / _4148;
        highp vec3 _8307 = _3829[2u].xyz * ((_3829[2u].xyz * ((_3829[2u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _8308 = bvec3((_702.options.w & 1024u) != 0u);
        highp float _8319 = _3838.w;
        _4561 = (_8288.xzy * 2.0) - vec3(1.0);
        _4561.z = -_4561.z;
        _3819 += (_4561 * _8291);
        bvec4 _8348 = bvec4((_702.options.w & 128u) != 0u);
        highp vec4 _8349 = vec4(_8348.x ? _3828[3u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _8348.y ? _3828[3u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _8348.z ? _3828[3u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _8348.w ? _3828[3u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _3838 = _8349;
        highp float _8352 = _3831.w / _4148;
        highp vec3 _8368 = _3829[3u].xyz * ((_3829[3u].xyz * ((_3829[3u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _8369 = bvec3((_702.options.w & 2048u) != 0u);
        _4561 = (_8349.xzy * 2.0) - vec3(1.0);
        _4561.z = -_4561.z;
        _3819 += (_4561 * _8352);
        _3818 = normalize((_7551.xyz * 2.0) - vec3(1.0));
        _7694 = _702.surface.y * ((((_4199 * _4168) + (_8258 * _8230)) + (_8319 * _8291)) + (_3838.w * _8352));
        _7686 = _702.surface.x;
)glsl",
R"glsl(        _7671 = (_702.albedo.xyz * ((_702.albedo.xyz * ((_702.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * (((((vec3(_4183.x ? _3829[0u].xyz.x : _4560.x, _4183.y ? _3829[0u].xyz.y : _4560.y, _4183.z ? _3829[0u].xyz.z : _4560.z) * mix(vec3(1.0), _7519.xyz, vec3(_702.terrain_opacity.x))) * _4168) + ((vec3(_8247.x ? _3829[1u].xyz.x : _8246.x, _8247.y ? _3829[1u].xyz.y : _8246.y, _8247.z ? _3829[1u].xyz.z : _8246.z) * mix(vec3(1.0), _7519.xyz, vec3(_702.terrain_opacity.y))) * _8230)) + ((vec3(_8308.x ? _3829[2u].xyz.x : _8307.x, _8308.y ? _3829[2u].xyz.y : _8307.y, _8308.z ? _3829[2u].xyz.z : _8307.z) * mix(vec3(1.0), _7519.xyz, vec3(_702.terrain_opacity.z))) * _8291)) + ((vec3(_8369.x ? _3829[3u].xyz.x : _8368.x, _8369.y ? _3829[3u].xyz.y : _8368.y, _8369.z ? _3829[3u].xyz.z : _8368.z) * mix(vec3(1.0), _7519.xyz, vec3(_702.terrain_opacity.w))) * _8352));
    }
    else
    {
        highp vec3 _7672;
        if ((_702.options.x & 2048u) != 0u)
        {
            highp vec3 _4243 = (_702.albedo.xyz * ((_702.albedo.xyz * ((_702.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _7519.xyz;
            highp vec3 _7673;
            if ((_702.options.x & 2u) != 0u)
            {
                _7673 = _4243 * (v_color.xyz * ((v_color.xyz * ((v_color.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125)));
            }
            else
            {
                _7673 = _4243;
            }
            _7672 = _7673;
        }
        else
        {
            _7672 = _3815.xyz * ((_3815.xyz * ((_3815.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        }
        _7694 = _702.surface.y * dot(_7551, _702.roughness_channel);
        _7686 = _702.surface.x * dot(_7536, _702.metallic_channel);
        _7671 = _7672;
    }
    highp vec3 _3849 = normalize(vec3(_3818.x + _3819.x, _3818.y, _3818.z + _3819.z));
    highp vec3 _4641 = normalize(((v_tangent * _3849.x) + (v_normal * _3849.y)) - (v_binormal * _3849.z));
    bvec3 _4295 = bvec3(_3883);
    highp vec3 _4296 = vec3(_4295.x ? _4641.x : v_normal.x, _4295.y ? _4641.y : v_normal.y, _4295.z ? _4641.z : v_normal.z);
    highp vec3 _7658;
    if (((_702.options.x & 32u) != 0u) && (!gl_FrontFacing))
    {
        _7658 = -_4296;
    }
    else
    {
        _7658 = _4296;
    }
    highp vec3 _7678;
    if ((_702.options.x & 16u) != 0u)
    {
        highp vec3 _3850 = _7616.xyz;
        highp vec2 _4317 = (_7616.xy * 2.0) - vec2(1.0);
        _3850.x = _4317.x;
        _3850.y = _4317.y;
        _3850.z = sqrt(max(0.0, 1.0 - dot(_3850.xy, _3850.xy)));
        _7678 = normalize(mix(_7658, ((v_tangent * _3850.x) + (v_binormal * _3850.y)) + (_7658 * _3850.z), vec3(_702.surface.w)));
    }
    else
    {
        _7678 = normalize(_7658);
    }
    highp vec3 _7698;
    if ((_702.options.x & 1u) == 0u)
    {
        highp vec3 _7699;
        if ((_702.options.x & 4096u) != 0u)
        {
            highp vec3 _4653 = _702.emission.xyz * ((_702.emission.xyz * ((_702.emission.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
            highp vec3 _7666;
            if ((_702.options.x & 8u) != 0u)
            {
                _7666 = _4653 + _3805.xyz;
            }
            else
            {
                _7666 = _4653;
            }
            _7699 = _7666 * _702.emission.w;
        }
        else
        {
            highp vec3 _7665;
            if ((_702.options.x & 8u) != 0u)
            {
                _7665 = _702.emission.xyz + _3805.xyz;
            }
            else
            {
                _7665 = _702.emission.xyz;
            }
            _7699 = (_7665 * ((_7665 * ((_7665 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _702.emission.w;
        }
        _7698 = _7699;
    }
    else
    {
        _7698 = vec3(0.0);
    }
    highp vec3 _3856 = _3818;
    highp vec3 _4685 = normalize(((v_tangent * _3856.x) + (v_normal * _3856.y)) - (v_binormal * _3856.z));
    highp vec3 _4408 = normalize(v_normal);
    bvec3 _4409 = bvec3(_3883);
    highp vec3 _4410 = vec3(_4409.x ? _4685.x : _4408.x, _4409.y ? _4685.y : _4408.y, _4409.z ? _4685.z : _4408.z);
    highp vec3 _7725;
    if ((_702.options.x & 1u) == 0u)
    {
        highp vec4 _3872 = vec4(0.0, 0.0, 0.0, -1.0);
        bool _4748 = (_702.options.x & 256u) != 0u;
        bool _4752 = (_702.options.x & 512u) != 0u;
        highp vec3 _4761 = normalize(_551.camera.xyz - v_world);
        highp vec3 _4770 = mix(vec3((0.1599999964237213134765625 * _702.surface.z) * _702.surface.z), _7671, vec3(_7686));
        highp vec3 _4690 = _4770;
        bool _5218 = _702.sss_params.x < 0.0;
        highp vec4 _5232 = vec4(_702.sss_transmittance.xyz, _702.sss_transmittance.w * abs(_702.sss_params.x));
        highp vec3 _7700;
        highp vec3 _7702;
        if (_702.voxel_gi.w != 0.0)
        {
            highp vec3 _5246 = normalize(v_tangent);
            highp vec3 _5249 = normalize(v_binormal);
            highp vec3 _7701;
            highp vec3 _7703;
            if (_702.voxel_gi.w > 0.00999999977648258209228515625)
            {
                highp vec2 _5191 = vec2(1.0, 0.0039215688593685626983642578125);
                _7703 = normalize((_5246 * _5191.x) + (_5249 * _5191.y));
                _7701 = normalize((_5246 * (-_5191.y)) + (_5249 * _5191.x));
            }
            else
            {
                _7703 = _5246;
                _7701 = _5249;
            }
            _7702 = _7703;
            _7700 = _7701;
        }
        else
        {
            _7702 = vec3(0.0);
            _7700 = vec3(0.0);
        }
        uint _4777 = uint(_551.camera.w);
        highp vec3 _7715;
        highp vec3 _7722;
        _7722 = vec3(0.0);
        _7715 = vec3(0.0);
        highp vec3 _8007;
        highp vec3 _8008;
        highp float _8186;
        highp float _7960;
        for (uint _7704 = 0u; _7704 < _4777; _7960 = _8186, _7722 = _8008, _7715 = _8007, _7704++)
        {
            highp vec4 _7416 = _551.lights[_7704].position;
            highp vec4 _7417 = _551.lights[_7704].direction;
            highp vec4 _7418 = _551.lights[_7704].color;
            highp vec4 _7419 = _551.lights[_7704].params;
            highp vec4 _7420 = _551.lights[_7704].shadow;
            do
            {
                if ((uint(_7419.w) & _702.options.z) == 0u)
                {
                    _8186 = _7960;
                    _8008 = _7722;
                    _8007 = _7715;
                    break;
                }
                if (((uint(_7420.y) & 1u) != 0u) && ((_702.options.x & 256u) != 0u))
                {
                    _8186 = _7960;
                    _8008 = _7722;
                    _8007 = _7715;
                    break;
                }
                bool _5353 = _7417.w == 0.0;
                highp vec3 _5358 = _551.lights[_7704].position.xyz - v_world;
                highp vec3 _5363 = normalize(_551.lights[_7704].direction.xyz);
                highp vec3 _5365 = normalize(_5358);
                bvec3 _5366 = bvec3(_5353);
                highp vec3 _5367 = vec3(_5366.x ? _5363.x : _5365.x, _5366.y ? _5363.y : _5365.y, _5366.z ? _5363.z : _5365.z);
                highp float _7764;
                if (!_5353)
                {
                    highp float _5372 = length(_5358);
                    highp float _5456 = _5372 * _7416.w;
                    highp float _5459 = _5456 * _5456;
                    highp float _5465 = max(1.0 - (_5459 * _5459), 0.0);
                    highp float _5475 = (_5465 * _5465) * pow(max(_5372, 9.9999997473787516355514526367188e-05), -_7419.x);
                    highp float _7765;
                    if (_7417.w == 2.0)
                    {
                        _7765 = _5475 * (1.0 - pow(max(9.9999997473787516355514526367188e-05, (1.0 - max(dot(-normalize(_5358), _551.lights[_7704].direction.xyz), _7419.y)) / (1.0 - _7419.y)), _7419.z));
                    }
                    else
                    {
                        _7765 = _5475;
                    }
                    _7764 = _7765;
                }
                else
                {
                    _7764 = 1.0;
                }
                highp float _5411 = _702.lightmap.z * _7764;
                highp float _7818;
                highp float _8192;
                if ((_7420.w >= 0.0) && (_7420.x >= 0.0))
                {
                    uint _5424 = uint(_7420.x);
                    highp float _7804;
                    highp float _7956;
                    do
                    {
                        uint _7772;
                        highp float _7783;
                        highp float _7794;
                        uint _7883;
                        highp vec3 _7893;
                        uint _7903;
                        highp vec3 _7912;
                        highp float _7929;
                        if (_5353)
                        {
                            highp float _5539 = dot(v_world, _1473.camera_z.xyz) + _1473.camera_z.w;
                            highp vec4 _5489 = _1473.directional_shadows[_5424].splits;
                            uint _5554 = uint(_1473.directional_shadows[_5424].params.w);
                            highp float _5556 = -_5539;
                            uint _7773;
                            highp float _7784;
                            uint _7904;
                            if (_5554 > 1u)
                            {
                                uint _7774;
                                highp float _7785;
                                uint _7905;
                                if (!(_5556 < _5489[_5554 - 1u]))
                                {
                                    _7905 = 0u;
                                    _7785 = 0.0;
                                    _7774 = 0u;
                                }
                                else
                                {
                                    uint _7768;
                                    _7768 = 0u;
                                    uint _5586;
                                    for (; ((_7768 + 1u) < _5554) && (!(_5556 < _5489[_7768])); _7768 = _5586)
                                    {
                                        _5586 = _7768 + uint(1);
                                    }
                                    uint _7775;
                                    highp float _7786;
                                    if ((_1473.directional_shadows[_5424].options.x != 0.0) && ((_7768 + 1u) < _5554))
                                    {
                                        highp float _5605 = (_7768 == 0u) ? 0.0 : _5489[_7768 - 1u];
                                        highp float _7769;
                                        do
                                        {
                                            if (_5605 == _5489[_7768])
                                            {
                                                _7769 = (_5556 < _5605) ? 0.0 : 1.0;
                                                break;
                                            }
                                            highp float _5843 = clamp((_5556 - _5605) / (_5489[_7768] - _5605), 0.0, 1.0);
                                            _7769 = (_5843 * _5843) * (3.0 - (2.0 * _5843));
                                            break;
                                        } while(false);
                                        _7786 = _7769;
                                        _7775 = 2u;
)glsl",
R"glsl(                                    }
                                    else
                                    {
                                        _7786 = 0.0;
                                        _7775 = 1u;
                                    }
                                    _7905 = _7768;
                                    _7785 = _7786;
                                    _7774 = _7775;
                                }
                                _7904 = _7905;
                                _7784 = _7785;
                                _7773 = _7774;
                            }
                            else
                            {
                                _7904 = 0u;
                                _7784 = 0.0;
                                _7773 = 1u;
                            }
                            _7929 = _1473.filters.x;
                            _7912 = _4410 * (1.0 - max(0.0, -dot(_5367, _4410)));
                            _7903 = _7904;
                            _7893 = v_world;
                            _7883 = 0u;
                            _7794 = _5539;
                            _7783 = _7784;
                            _7772 = _7773;
                        }
                        else
                        {
                            highp vec4 _5496 = _1473.positional_shadows[_5424].params;
                            highp vec3 _5624 = _1473.positional_shadows[_5424].position.xyz - v_world;
                            highp float _5626 = length(_5624);
                            highp vec3 _5644 = v_world + (_4410 * (((1.0 - abs(dot(_4410, _5624 / vec3(_5626)))) * _5496.x) * _5626));
                            uint _7889;
                            if (_5496.w > 1.5)
                            {
                                highp vec3 _5658 = (vec4(_5644, 1.0) * spvWorkaroundRowMajor(_1473.positional_shadows[_5424].light)).xyz;
                                highp vec3 _5500 = _5658;
                                highp vec3 _5501 = abs(_5658);
                                uint _7890;
                                if ((_5501.x >= _5501.y) && (_5501.x >= _5501.z))
                                {
                                    _7890 = (_5500.x > 0.0) ? 0u : 1u;
                                }
                                else
                                {
                                    uint _7891;
                                    if (_5501.y >= _5501.z)
                                    {
                                        _7891 = (_5500.y < 0.0) ? 2u : 3u;
                                    }
                                    else
                                    {
                                        _7891 = (_5500.z > 0.0) ? 4u : 5u;
                                    }
                                    _7890 = _7891;
                                }
                                _7889 = _7890;
                            }
                            else
                            {
                                _7889 = 0u;
                            }
                            _7929 = _1473.filters.y;
                            _7912 = vec3(0.0);
                            _7903 = 0u;
                            _7893 = _5644;
                            _7883 = _7889;
                            _7794 = 0.0;
                            _7783 = 0.0;
                            _7772 = 1u;
                        }
                        highp float _7780;
                        highp float _7781;
                        _7956 = _7960;
                        _7781 = 1.0;
                        _7780 = 1.0;
                        highp float _7952;
                        highp float _8083;
                        highp float _8091;
                        for (uint _7770 = 0u; _7770 < _7772; _7956 = _7952, _7781 = _8091, _7780 = _8083, _7770++)
                        {
                            highp vec3 _7921;
                            highp mat4 _7922;
                            highp float _7926;
                            highp vec4 _7940;
                            if (_5353)
                            {
                                uint _5718 = _7903 + _7770;
                                _7940 = vec4(-2.0, -2.0, 3.0, 3.0);
                                _7926 = _1473.directional_shadows[_5424].options.y;
                                _7922 = spvWorkaroundRowMajor(_1473.directional_shadows[_5424].matrices[_5718]);
                                _7921 = v_world + (_7912 * _1473.directional_shadows[_5424].normal_bias[_5718]);
                            }
                            else
                            {
                                _7940 = _1473.positional_shadows[_5424].rects[_7883];
                                _7926 = _1473.positional_shadows[_5424].params.z;
                                _7922 = spvWorkaroundRowMajor(_1473.positional_shadows[_5424].faces[_7883]);
                                _7921 = _7893;
                            }
                            highp vec4 _5754 = vec4(_7921, 1.0) * _7922;
                            highp vec4 _5512 = _5754;
                            highp vec2 _5760 = _5754.xy / vec2(_5512.w);
                            highp float _5766 = clamp(_5512.z / _5512.w, 0.0, 1.0);
                            bool _5769 = !_5353;
                            do
                            {
                                uint _5871 = (_7929 > 12.0) ? 13u : ((_7929 > 4.0) ? 5u : 1u);
                                uint _7941;
                                highp float _7944;
                                _7944 = 0.0;
                                _7941 = 0u;
                                highp float _5903;
                                bool _7947;
                                highp float _7951;
                                highp float _7953;
                                for (;;)
                                {
                                    if (_7941 < _5871)
                                    {
                                        highp vec2 _5898 = clamp(_5760 + (_1380[((_5871 == 5u) && (_7941 > 0u)) ? (_7941 + 4u) : _7941] * _7926), _7940.xy, _7940.zw);
                                        highp float _7942;
                                        do
                                        {
                                            if (_5769)
                                            {
                                                _7942 = textureLod(positional_atlas, vec3(vec3(_5898, _5766).xy, _5766), 0.0);
                                                break;
                                            }
                                            _7942 = textureLod(directional_atlas, vec3(vec3(_5898, _5766).xy, _5766), 0.0);
                                            break;
                                        } while(false);
                                        _5903 = _7944 + _7942;
                                        if ((_5871 == 13u) && (_7941 == 4u))
                                        {
                                            if (_5903 <= 9.9999999747524270787835121154785e-07)
                                            {
                                                _7953 = 0.0;
                                                _7951 = _5903;
                                                _7947 = true;
                                                break;
                                            }
                                            if (_5903 >= 4.99999904632568359375)
                                            {
                                                _7953 = 1.0;
                                                _7951 = _5903;
                                                _7947 = true;
                                                break;
                                            }
                                        }
                                        _7944 = _5903;
                                        _7941++;
                                        continue;
                                    }
                                    else
                                    {
                                        _7953 = _7956;
                                        _7951 = _7944;
                                        _7947 = false;
                                        break;
                                    }
                                }
                                if (_7947)
                                {
                                    _7952 = _7953;
                                    break;
                                }
                                _7952 = (_5871 == 13u) ? (_7951 * 0.076923079788684844970703125) : ((_5871 == 5u) ? (_7951 * 0.20000000298023223876953125) : _7951);
                                break;
                            } while(false);
                            if (_7770 == 0u)
                            {
                                _8091 = _7781;
                                _8083 = _7952;
                            }
                            else
                            {
                                _8091 = _7952;
                                _8083 = _7780;
                            }
                        }
                        if (!_5353)
                        {
                            _7804 = mix(1.0, _7780, _1473.positional_shadows[_5424].params.y);
                            break;
                        }
                        highp float _7791;
                        if (_7772 == 2u)
                        {
                            _7791 = mix(_7780, _7781, _7783);
                        }
                        else
                        {
                            _7791 = _7780;
                        }
                        highp vec4 _5520 = _1473.directional_shadows[_5424].params;
                        highp float _7803;
                        do
                        {
                            if (_5520.x == _5520.y)
                            {
                                _7803 = (_7794 < _5520.x) ? 0.0 : 1.0;
                                break;
                            }
                            highp float _5986 = clamp((_7794 - _5520.x) / (_5520.y - _5520.x), 0.0, 1.0);
                            _7803 = (_5986 * _5986) * (3.0 - (2.0 * _5986));
                            break;
                        } while(false);
                        _7804 = mix(1.0, mix(_7791, 1.0, _7803), _5520.z);
                        break;
                    } while(false);
                    _8192 = _7956;
                    _7818 = _7764 * _7804;
                }
                else
                {
                    _8192 = _7960;
                    _7818 = _7764;
                }
                highp vec3 _5313 = _4770;
                highp vec4 _7350 = _5232;
                highp float _6055 = min(dot(_7678, _5367), 1.0);
                highp float _6057 = max(_6055, 0.0);
                highp float _6061 = max(dot(_7678, _4761), 9.9999997473787516355514526367188e-05);
                highp vec3 _7867;
                if (false)
                {
                    highp float _6070 = (8.25 / _702.sss_params.y) * abs(_702.sss_params.y);
                    highp float _6074 = (-_6070) * _6070;
                    highp vec3 _7865;
                    if (_5218)
                    {
)glsl",
R"glsl(                        _7865 = (((((vec3(0.23299999535083770751953125, 0.4550000131130218505859375, 0.648999989032745361328125) * exp(_6074 * 156.25)) + (vec3(0.100000001490116119384765625, 0.3359999954700469970703125, 0.3440000116825103759765625) * exp(_6074 * 20.6611576080322265625))) + (vec3(0.1180000007152557373046875, 0.19799999892711639404296875, 0.0) * exp(_6074 * 5.3475933074951171875))) + (vec3(0.112999998033046722412109375, 0.007000000216066837310791015625, 0.007000000216066837310791015625) * exp(_6074 * 1.763668537139892578125))) + (vec3(0.3580000102519989013671875, 0.0040000001899898052215576171875, 0.0) * exp(_6074 * 0.50251257419586181640625))) + (vec3(0.078000001609325408935546875, 0.0, 0.0) * exp(_6074 * 0.13495276868343353271484375));
                    }
                    else
                    {
                        _7865 = _5232.xyz * exp(_6074);
                    }
                    _7867 = _7715 + ((((_7865 * _7350.w) * _551.lights[_7704].color.xyz) * clamp(_702.sss_params.z - _6055, 0.0, 1.0)) * 0.3183098733425140380859375);
                }
                else
                {
                    _7867 = _7715;
                }
                highp vec3 _7872;
                if (_5411 > 0.0)
                {
                    _7872 = _7867 + ((mix(vec3(1.0), _7671, vec3(_702.lightmap.w)) * (pow(max(9.9999997473787516355514526367188e-05, 1.0 - _6061), max(0.0, (1.0 - _7694) * 16.0)) * _5411)) * _551.lights[_7704].color.xyz);
                }
                else
                {
                    _7872 = _7867;
                }
                highp vec3 _6162 = normalize(_4761 + _5367);
                highp float _6166 = clamp(dot(_7678, _6162), 0.0, 1.0);
                highp float _6170 = clamp(dot(_5367, _6162), 0.0, 1.0);
                highp vec3 _7877;
                if (_702.voxel_gi.y > 0.0)
                {
                    highp float _6179 = clamp(dot(_4410, _6162), 0.0, 1.0);
                    highp float _6182 = mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, _702.voxel_gi.z);
                    highp float _6345 = _6179 * _6182;
                    highp float _6355 = _6182 / ((1.0 - (_6179 * _6179)) + (_6345 * _6345));
                    highp float _6365 = 1.0 - _6170;
                    highp float _6368 = _6365 * _6365;
                    _7877 = _7722 + (((_551.lights[_7704].color.xyz * ((((_702.voxel_gi.y * (0.25 / ((_6170 * _6170) + 9.9999997473787516355514526367188e-05))) * mix(0.039999999105930328369140625, 1.0, (_6368 * _6368) * _6365)) * ((_6355 * _6355) * 0.3183098733425140380859375)) * _6057)) * _7818) * _7418.w);
                }
                else
                {
                    _7877 = _7722;
                }
                highp vec3 _7879;
                if (_7686 < 1.0)
                {
                    highp float _6222 = (((2.0 * _6170) * _6170) * _7694) - 0.5;
                    highp float _6379 = 1.0 - _6061;
                    highp float _6382 = _6379 * _6379;
                    highp float _6393 = 1.0 - _6057;
                    highp float _6396 = _6393 * _6393;
                    _7879 = _7872 + ((_551.lights[_7704].color.xyz * (((0.3183098733425140380859375 * (1.0 + (_6222 * ((_6382 * _6382) * _6379)))) * (1.0 + (_6222 * ((_6396 * _6396) * _6393)))) * _6057)) * _7818);
                }
                else
                {
                    _7879 = _7872;
                }
                highp vec3 _7881;
                if (_7694 > 0.0)
                {
                    highp float _6252 = _7694 * _7694;
                    highp float _7873;
                    highp float _7874;
                    if (_702.voxel_gi.w != 0.0)
                    {
                        highp float _6261 = sqrt(1.0 - (_702.voxel_gi.w * 0.89999997615814208984375));
                        highp float _6264 = _6252 / _6261;
                        highp float _6267 = _6252 * _6261;
                        highp float _6410 = _6264 * _6267;
                        highp vec3 _6420 = vec3(_6267 * dot(_7702, _6162), _6264 * dot(_7700, _6162), _6410 * _6166);
                        highp float _6426 = _6410 / dot(_6420, _6420);
                        _7874 = clamp(0.5 / ((_6057 * length(vec3(_6264 * dot(_7702, _4761), _6267 * dot(_7700, _4761), _6061))) + (_6061 * length(vec3(_6264 * dot(_7702, _5367), _6267 * dot(_7700, _5367), _6057)))), 0.0, 1.0);
                        _7873 = ((_6410 * _6426) * _6426) * 0.3183098733425140380859375;
                    }
                    else
                    {
                        highp float _6470 = _6166 * _6252;
                        highp float _6480 = _6252 / ((1.0 - (_6166 * _6166)) + (_6470 * _6470));
                        _7874 = 0.5 / mix((2.0 * _6057) * _6061, _6057 + _6061, _6252);
                        _7873 = (_6480 * _6480) * 0.3183098733425140380859375;
                    }
                    highp float _6502 = 1.0 - _6170;
                    highp float _6505 = _6502 * _6502;
                    _7881 = _7877 + ((((((_4770 + ((vec3(clamp(50.0 * _5313.y, 0.0, 1.0)) - _4770) * ((_6505 * _6505) * _6502))) * (_6057 * _7873)) * _7874) * _551.lights[_7704].color.xyz) * _7818) * _7418.w);
                }
                else
                {
                    _7881 = _7877;
                }
                _8186 = _8192;
                _8008 = _7881;
                _8007 = _7879;
                break;
            } while(false);
        }
        highp vec3 _7705;
        if (_702.lightmap.y != 0.0)
        {
            uvec2 _6511 = uvec2(textureSize(ground_normal_3, 0));
            highp vec2 _6557 = vec2(float(_6511.x), float(_6511.y));
            highp vec2 _6560 = vec2(1.0) / _6557;
            highp vec2 _6565 = (v_uv2 * _6557) + vec2(0.5);
            highp vec2 _6567 = floor(_6565);
            highp vec2 _6518 = _6565 - _6567;
            highp vec2 _6584 = vec2(0.16666667163372039794921875 * (((_6518.x * _6518.x) * ((3.0 * _6518.x) - 6.0)) + 4.0), 0.16666667163372039794921875 * (((_6518.y * _6518.y) * ((3.0 * _6518.y) - 6.0)) + 4.0));
            highp vec2 _6598 = vec2(0.16666667163372039794921875 * ((_6518.x * _6518.x) * _6518.x), 0.16666667163372039794921875 * ((_6518.y * _6518.y) * _6518.y));
            highp vec2 _6601 = vec2(0.16666667163372039794921875 * ((_6518.x * ((_6518.x * (3.0 - _6518.x)) - 3.0)) + 1.0), 0.16666667163372039794921875 * ((_6518.y * ((_6518.y * (3.0 - _6518.y)) - 3.0)) + 1.0)) + _6584;
            highp vec2 _6531 = _6601;
            highp vec2 _6604 = vec2(0.16666667163372039794921875 * ((_6518.x * ((_6518.x * (((-3.0) * _6518.x) + 3.0)) + 3.0)) + 1.0), 0.16666667163372039794921875 * ((_6518.y * ((_6518.y * (((-3.0) * _6518.y) + 3.0)) + 3.0)) + 1.0)) + _6598;
            highp vec2 _6532 = _6604;
            highp vec2 _6533 = vec2(-1.0) + (_6584 / _6601);
            highp vec2 _6534 = vec2(1.0) + (_6598 / _6604);
            _7705 = (((textureLod(ground_normal_3, ((_6567 + vec2(_6533.x, _6533.y)) - vec2(0.5)) * _6560, 0.0).xyz * _6531.x) + (textureLod(ground_normal_3, ((_6567 + vec2(_6534.x, _6533.y)) - vec2(0.5)) * _6560, 0.0).xyz * _6532.x)) * _6531.y) + (((textureLod(ground_normal_3, ((_6567 + vec2(_6533.x, _6534.y)) - vec2(0.5)) * _6560, 0.0).xyz * _6531.x) + (textureLod(ground_normal_3, ((_6567 + vec2(_6534.x, _6534.y)) - vec2(0.5)) * _6560, 0.0).xyz * _6532.x)) * _6532.y);
        }
        else
        {
            _7705 = textureLod(ground_normal_3, v_uv2, 0.0).xyz;
        }
        highp vec3 _6705 = _7705 * _702.lightmap.x;
        highp vec3 _4713 = _7678;
        highp vec3 _6884 = ((((((((_702.capture[0].xyz * 0.88622701168060302734375) + ((_702.capture[1].xyz * 1.02332699298858642578125) * _4713.y)) + ((_702.capture[2].xyz * 1.02332699298858642578125) * _4713.z)) + ((_702.capture[3].xyz * 1.02332699298858642578125) * _4713.x)) + ((_702.capture[4].xyz * 0.85808598995208740234375) * (_4713.x * _4713.y))) + ((_702.capture[5].xyz * 0.85808598995208740234375) * (_4713.y * _4713.z))) + ((_702.capture[6].xyz * 0.2477079927921295166015625) * (((3.0 * _4713.z) * _4713.z) - 1.0))) + ((_702.capture[7].xyz * 0.85808598995208740234375) * (_4713.x * _4713.z))) + ((_702.capture[8].xyz * 0.429042994976043701171875) * ((_4713.x * _4713.x) - (_4713.y * _4713.y)));
        bvec3 _4826 = bvec3(_4752);
        highp vec3 _4827 = vec3(_4826.x ? _6884.x : _551.ambient.xyz.x, _4826.y ? _6884.y : _551.ambient.xyz.y, _4826.z ? _6884.z : _551.ambient.xyz.z);
        bvec3 _4828 = bvec3(_4748);
        highp vec3 _4711 = vec3(_4828.x ? _6705.x : _4827.x, _4828.y ? _6705.y : _4827.y, _4828.z ? _6705.z : _4827.z);
        highp vec3 _7708;
        if (_551.sky.y != 0.0)
        {
            highp vec3 _7706;
            if (_702.voxel_gi.w != 0.0)
            {
                bvec3 _4846 = bvec3(_702.voxel_gi.w >= 0.0);
                highp vec3 _4847 = vec3(_4846.x ? _7700.x : _7702.x, _4846.y ? _7700.y : _7702.y, _4846.z ? _7700.z : _7702.z);
                _7706 = normalize(mix(_7678, cross(cross(_4847, _4761), _4847), vec3(abs(_702.voxel_gi.w) * clamp(5.0 * _7694, 0.0, 1.0))));
            }
            else
            {
                _7706 = _7678;
            }
            highp vec3 _4877 = mix(reflect(-_4761, _7706), _7706, vec3(_7694 * _7694));
            highp float _4882 = min(1.0 + dot(_4877, _7678), 1.0);
            highp vec3 _4905 = textureLod(radiance_map, vec3(dot(_551.sky_rows[0].xyz, _4877), dot(_551.sky_rows[1].xyz, _4877), dot(_551.sky_rows[2].xyz, _4877)), sqrt(_7694) * 5.0).xyz;
            _7708 = (((_4905 * ((_4905 * ((_4905 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _4882) * _4882) * _551.sky.z;
        }
        else
        {
            _7708 = vec3(0.0);
        }
        if (((_551.sky.x != 0.0) && (!_4748)) && (!_4752))
        {
            highp vec3 _4945 = textureLod(radiance_map, vec3(dot(_551.sky_rows[0].xyz, _7678), dot(_551.sky_rows[1].xyz, _7678), dot(_551.sky_rows[2].xyz, _7678)), 5.0).xyz;
            _4711 = mix(_4711, (_4945 * ((_4945 * ((_4945 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _551.sky.z, vec3(_551.sky.w));
        }
        highp vec3 _7709;
        if ((_551.sky.y != 0.0) && (_702.voxel_gi.y > 0.0))
        {
            highp vec3 _4981 = mix(reflect(-_4761, _4410), _4410, vec3(_702.voxel_gi.z * _702.voxel_gi.z));
            highp float _6914 = 1.0 - max(dot(_4410, _4761), 9.9999997473787516355514526367188e-05);
            highp float _6917 = _6914 * _6914;
            highp float _4988 = _702.voxel_gi.y * (0.039999999105930328369140625 + (0.959999978542327880859375 * ((_6917 * _6917) * _6914)));
            _4711 *= (1.0 - _4988);
            highp float _5001 = min(1.0 + dot(_4981, _7678), 1.0);
            highp vec3 _5027 = textureLod(radiance_map, vec3(dot(_551.sky_rows[0].xyz, _4981), dot(_551.sky_rows[1].xyz, _4981), dot(_551.sky_rows[2].xyz, _4981)), mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, sqrt(_702.voxel_gi.z)) * 5.0).xyz;
            _7709 = (_7708 * (1.0 - _4988)) + (((((_5027 * ((_5027 * ((_5027 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5001) * _5001) * _4988) * _551.sky.z);
        }
        else
        {
            _7709 = _7708;
        }
        _4711 *= 1.0;
        highp float _5059 = min((((_4711.x * 0.300000011920928955078125) + (_4711.y * 0.589999973773956298828125)) + (_4711.z * 0.10999999940395355224609375)) * 8.0, 1.0);
        highp float _5070 = max(min((((1.0 - _7694) * _7686) * _5059) * 10.0, 1.0), _5059);
)glsl",
R"glsl(        highp vec4 _5077 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _7694) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
        highp vec4 _4739 = _5077;
        highp vec2 _4741 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_4739.x * _4739.x, exp2((-9.27999973297119140625) * clamp(dot(_7678, _4761), 0.0, 1.0))) * _4739.x) + _4739.y)) + _5077.zw;
        highp vec3 _7724;
        if (_3872.w < 0.0)
        {
            _7724 = _7709 * (((_4770 * _4741.x) + vec3(_4741.y * clamp(50.0 * _4690.y, _7686, 1.0))) * _5070);
        }
        else
        {
            highp vec4 _5131 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_7694 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
            highp vec4 _4742 = _5131;
            _7724 = (((_7709 * _5070) * (1.0 - _4742.w)) + _5131.xyz) * ((_4770 * _4741.x) + vec3(_4741.y * clamp(50.0 * _4690.y, _7686, 1.0)));
        }
        highp vec3 _5161 = _4711;
        highp vec3 _5162 = _5161 * (_7671 * (1.0 - _7686));
        _4711 = _5162;
        _7725 = ((((_7715 * ((_7671 * 1.0) * (1.0 - _7686))) + (_7722 * 1.0)) + _7724) + _7698) + _5162;
    }
    else
    {
        _7725 = _7671;
    }
    highp vec4 _7762;
    do
    {
        highp vec3 _7759;
        if ((_551.fog_color.w != 0.0) && ((_702.options.x & 128u) == 0u))
        {
            highp vec3 _7018 = v_world - _551.camera.xyz;
            highp float _7020 = length(_7018);
            highp vec3 _7752;
            if (_551.fog.y > 0.001000000047497451305389404296875)
            {
                highp vec3 _7033 = _7018 / vec3(_7020);
                bvec3 _7034 = bvec3(_7020 > 0.0);
                highp vec3 _7035 = vec3(_7034.x ? _7033.x : vec3(0.0).x, _7034.y ? _7033.y : vec3(0.0).y, _7034.z ? _7033.z : vec3(0.0).z);
                uint _7038 = uint(_551.camera.w);
                highp vec3 _7753;
                _7753 = _551.fog_color.xyz;
                highp vec3 _8073;
                for (uint _7748 = 0u; _7748 < _7038; _7753 = _8073, _7748++)
                {
                    if (_551.lights[_7748].direction.w == 0.0)
                    {
                        _8073 = _7753 + ((_551.lights[_7748].color.xyz * pow(max(dot(_7035, normalize(_551.lights[_7748].direction.xyz)), 0.0), 8.0)) * _551.fog.y);
                    }
                    else
                    {
                        _8073 = _7753;
                    }
                }
                _7752 = _7753;
            }
            else
            {
                _7752 = _551.fog_color.xyz;
            }
            highp float _7749;
            if (_551.fog_color.w == 2.0)
            {
                _7749 = pow(smoothstep(_551.fog_depth.x, _551.fog_depth.y, _7020), _551.fog_depth.z) * _551.fog.x;
            }
            else
            {
                _7749 = 1.0 - exp(min(0.0, (-_7020) * _551.fog.x));
            }
            highp float _7754;
            if (abs(_551.fog.w) >= 9.9999997473787516355514526367188e-05)
            {
                _7754 = max(_7749, 1.0 - exp(min(0.0, (v_world.y - _551.fog.z) * _551.fog.w)));
            }
            else
            {
                _7754 = _7749;
            }
            highp vec4 _7127 = vec4(_7752, _7754);
            highp vec4 _6938 = _7127;
            _7759 = mix(_7725, _7127.xyz, vec3(_6938.w));
        }
        else
        {
            _7759 = _7725;
        }
        if (_551.tonemap.w == 2.0)
        {
            _7762 = vec4(_7759, _7731);
            break;
        }
        highp vec3 _6981 = _7759 * _551.tonemap.x;
        highp vec3 _7761;
        if (_551.tonemap.w != 0.0)
        {
            uint _6988 = uint(_551.tonemap.z);
            highp vec3 _7760;
            do
            {
                if (_6988 == 0u)
                {
                    _7760 = _6981;
                    break;
                }
                if (_6988 == 1u)
                {
                    highp vec3 _7149 = max(_6981, vec3(0.0));
                    highp float _7179 = _551.tonemap.y * _551.tonemap.y;
                    highp vec3 _7182 = _7149 * _7179;
                    _7760 = (_7182 + (_7149 * _7149)) / (_7182 + vec3(_7179));
                    break;
                }
                if (_6988 == 2u)
                {
                    highp vec3 _7157 = max(_6981, vec3(0.0));
                    _7760 = ((((_7157 * ((_7157 * 0.87999999523162841796875) + vec3(0.0599999986588954925537109375))) + vec3(0.00200000009499490261077880859375)) / ((_7157 * ((_7157 * 0.87999999523162841796875) + vec3(0.60000002384185791015625))) + vec3(0.0599999986588954925537109375))) - vec3(0.0333333350718021392822265625)) / vec3((((_551.tonemap.y * ((0.87999999523162841796875 * _551.tonemap.y) + 0.0599999986588954925537109375)) + 0.00200000009499490261077880859375) / ((_551.tonemap.y * ((0.87999999523162841796875 * _551.tonemap.y) + 0.60000002384185791015625)) + 0.0599999986588954925537109375)) - 0.0333333350718021392822265625);
                    break;
                }
                if (_6988 == 3u)
                {
                    highp vec3 _7239 = max(_6981, vec3(0.0)) * mat3(vec3(1.07494199275970458984375, 0.638243973255157470703125, 0.08681400120258331298828125), vec3(0.13680000603199005126953125, 1.63501203060150146484375, 0.02818799950182437896728515625), vec3(0.0511200018227100372314453125, 0.24089400470256805419921875, 1.50798594951629638671875));
                    highp float _7259 = _551.tonemap.y * 1.7999999523162841796875;
                    _7760 = ((((_7239 * (_7239 + vec3(0.02457859925925731658935546875))) - vec3(9.0537003416102379560470581054688e-05)) / ((_7239 * ((_7239 * 0.98372900485992431640625) + vec3(0.4329510033130645751953125))) + vec3(0.23808099329471588134765625))) * mat3(vec3(1.60475003719329833984375, -0.5310800075531005859375, -0.0736699998378753662109375), vec3(-0.10208000242710113525390625, 1.108129978179931640625, -0.00604999996721744537353515625), vec3(-0.00326999998651444911956787109375, -0.07276000082492828369140625, 1.0760200023651123046875))) / vec3(((_7259 * (_7259 + 0.02457859925925731658935546875)) - 9.0537003416102379560470581054688e-05) / ((_7259 * ((_551.tonemap.y * 1.7707121372222900390625) + 0.4329510033130645751953125)) + 0.23808099329471588134765625));
                    break;
                }
                highp vec3 _7288 = clamp(log2(mat3(vec3(0.54490816593170166015625, 0.14044006168842315673828125, 0.088827408850193023681640625), vec3(0.3737794458866119384765625, 0.7541096210479736328125, 0.17887713015079498291015625), vec3(0.081384979188442230224609375, 0.10543358325958251953125, 0.7322499752044677734375)) * max(_6981, vec3(2.0000000267028639200361794792116e-10))), vec3(-12.47393131256103515625), vec3(4.02606868743896484375)) - vec3(-12.47393131256103515625);
                highp vec3 _7290 = _7288 * vec3(0.060606062412261962890625);
                highp vec3 _8403 = _7288 * _7288;
                highp vec3 _7303 = vec3(0.0036730947904288768768310546875) * _8403;
                highp vec3 _7306 = vec3(1.3491625395545270293951034545898e-05) * (_8403 * _8403);
                _7760 = mat3(vec3(1.96455097198486328125, -0.299322426319122314453125, -0.164368331432342529296875), vec3(-0.85585844516754150390625, 1.3264510631561279296875, -0.23822464048862457275390625), vec3(-0.108867108821868896484375, -0.02708402089774608612060546875, 1.4026653766632080078125)) * pow((((((_7290 * 0.02099999971687793731689453125) + (_7303 * 4.01109981536865234375)) - ((_7303 * 25.68199920654296875) * _7290)) + (_7306 * 70.35900115966796875)) - ((_7306 * 74.7779998779296875) * _7290)) + ((_7306 * 27.069000244140625) * _7303), vec3(2.400000095367431640625));
                break;
            } while(false);
            _7761 = _7760;
        }
        else
        {
            _7761 = _6981;
        }
        _7762 = vec4(max((pow(max(_7761, vec3(0.0)), vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875), vec3(0.0)), _7731);
        break;
    } while(false);
    _entryPointOutput = _7762;
}

)glsl"};

inline constexpr const char* kMeshPlainHlsl[] = {
R"hlsl(#define NO_ALPHA_HASH
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// The 3D shader: meshes lit by a frame's lights as the compatibility renderer lights them, with a
// Surface3D's albedo, metallic, roughness, specular, emission and normal map, or a terrain's
// splat-mapped ground as the Terrain3D plugin's Classic4 shader blends it, shadowed by the lights'
// shadow maps (shadow.hlsl draws them) and lit by the sky's radiance (radiance.hlsl filters it) or
// a baked lightmap, then fogged. Colors are worked in linear, tonemapped (tonemap.hlsl) and written
// as sRGB, with approximations of the two, or for the clustered renderer written linear for
// forward_post.hlsl. Keep it in step with shade_mesh in src/mesh.cpp, its CPU twin. Registers
// follow SDL's GPU conventions: vertex uniforms in space1, fragment textures and samplers in
// space2, fragment uniforms in space3. mesh_clustered.hlsl defines CLUSTERED and includes this file
// for the clustered renderer, whose omni and spot lights and decals come from clusters of the
// screen instead of the scene's uniforms, and which reads screen-space ambient occlusion and
// reflections (ssao.hlsl and ssr.hlsl draw them). mesh_normal.hlsl defines NORMAL_ROUGHNESS for the
// clustered renderer's prepass, which draws the normals and roughness that ssao.hlsl and ssr.hlsl
// read, and mesh_motion.hlsl MOTION_VECTORS too for the prepass of a frame with TAA, which draws
// each pixel's motion vector into a second target. With GAME_SHADER defined, a game's spatial
// shader gives each pixel's surface: the shader tools (tools/shader_compiler) put its code before
// this file's, with GameSurface, game_surface and game_specular, and its texture params in the
// Surface3D's slots. With GAME_VERTEX too, its vertex() places the corners, through GameVertex and
// game_vertex, with its texture params in the vertex stage's slots 0 to 4. With GAME_LIGHT, its
// light() lights the pixel once a light through game_light, with game_albedo the surface's albedo,
// and may change ALPHA. mesh_plain.hlsl defines NO_ALPHA_HASH, which leaves alpha hash out, for the
// OpenGL devices' draws that don't use it. SLASH_GLSL, which the OpenGL devices' GLSL ES is
// compiled with, leaves virtual shadow maps out: those devices draw them as four cascades, and
// Apple's software OpenGL renderer doesn't finish compiling the mesh shader with them in it. It
// leaves a runtime virtual texture's ground out too: those devices blend a terrain's layers.

cbuffer Camera : register(b0, space1) {
    float4x4 view_projection;
    float4x4 previous_view_projection;
    float4 jitter;
};

#ifdef INSTANCED
cbuffer InstanceBase : register(b1, space1) {
    uint4 instance_base;
};
#if defined(SLASH_MSL)
StructuredBuffer<float4> instance_data : register(t2, space0);
StructuredBuffer<uint> instance_draws : register(t3, space0);
#elif defined(SLASH_WGSL)
StructuredBuffer<float4> instance_data : register(t6, space0);
StructuredBuffer<uint> instance_draws : register(t7, space0);
#else
StructuredBuffer<float4> instance_data : register(t0, space0);
StructuredBuffer<uint> instance_draws : register(t1, space0);
#endif
static float4x4 model;
static float4x4 normal_model;
static float4 uv1;
static float4 lightmap_uv;
static float4x4 previous_model;

float4x4 instance_matrix(uint at) {
    return transpose(float4x4(instance_data[at], instance_data[at + 1u], instance_data[at + 2u],
                              instance_data[at + 3u]));
}
#else
cbuffer Instance : register(b1, space1) {
    float4x4 model;
    float4x4 normal_model;
    float4 uv1;
    float4 lightmap_uv;
    float4x4 previous_model;
};
#endif

struct VertexInput {
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 color : TEXCOORD4;
    float2 uv2 : TEXCOORD5;
#ifdef MOTION_VECTORS
    float3 previous : TEXCOORD6;
#endif
};

struct VertexOutput {
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 tangent : TEXCOORD2;
    float3 binormal : TEXCOORD3;
    float2 uv : TEXCOORD4;
    float4 color : TEXCOORD5;
    float2 uv2 : TEXCOORD6;
#ifndef NO_ALPHA_HASH
    float3 object : TEXCOORD9;
#endif
#ifdef MOTION_VECTORS
    float4 motion_clip : TEXCOORD7;
    float4 previous_clip : TEXCOORD8;
#endif
    float4 position : SV_Position;
};

#ifdef INSTANCED
VertexOutput vs_main(VertexInput input, uint instance : SV_InstanceID) {
    uint at = instance_draws[instance_base.x + instance] * 14u;
    model = instance_matrix(at);
    normal_model = instance_matrix(at + 4u);
    uv1 = instance_data[at + 8u];
    lightmap_uv = instance_data[at + 9u];
    previous_model = instance_matrix(at + 10u);
#else
VertexOutput vs_main(VertexInput input) {
#endif
    VertexOutput output;
#ifdef GAME_VERTEX
    GameVertex moved = game_vertex(input.position, input.normal, input.tangent, input.uv,
                                   input.uv2, input.color, false);
    float4 world = float4(moved.world, 1.0);
    output.world = world.xyz;
    output.position = mul(view_projection, world);
    output.normal = normalize(moved.normal);
    output.tangent = normalize(moved.tangent);
    output.binormal = normalize(moved.binormal);
    output.uv = moved.uv;
    output.color = moved.color;
    output.uv2 = moved.uv2 * lightmap_uv.zw + lightmap_uv.xy;
#ifndef NO_ALPHA_HASH
    output.object = input.position;
#endif
#else
    float4 world = mul(model, float4(input.position, 1.0));
    output.world = world.xyz;
    output.position = mul(view_projection, world);
    float3 binormal = normalize(cross(input.normal, input.tangent.xyz) * input.tangent.w);
    output.normal = normalize(mul((float3x3)normal_model, input.normal));
    output.tangent = normalize(mul((float3x3)normal_model, input.tangent.xyz));
    output.binormal = normalize(mul((float3x3)normal_model, binormal));
    output.uv = input.uv * uv1.xy + uv1.zw;
    output.color = input.color;
    output.uv2 = input.uv2 * lightmap_uv.zw + lightmap_uv.xy;
#ifndef NO_ALPHA_HASH
    output.object = input.position;
#endif
#endif
#ifdef MOTION_VECTORS
    output.motion_clip = output.position;
    output.motion_clip.xy -= jitter.xy * output.position.w;
#ifdef GAME_VERTEX
    GameVertex before = game_vertex(input.previous, input.normal, input.tangent, input.uv,
                                    input.uv2, input.color, true);
    output.previous_clip = mul(previous_view_projection, float4(before.world, 1.0));
#else
    output.previous_clip =
        mul(previous_view_projection, mul(previous_model, float4(input.previous, 1.0)));
#endif
#endif
    return output;
}

#ifndef GAME_SHADER
Texture2D<float4> albedo_texture : register(t0, space2);
Texture2D<float4> metallic_texture : register(t1, space2);
Texture2D<float4> roughness_texture : register(t2, space2);
Texture2D<float4> emission_texture : register(t3, space2);
Texture2D<float4> normal_texture : register(t4, space2);
#endif
Texture2D<float4> ground_texture_2 : register(t5, space2);
Texture2D<float4> ground_texture_3 : register(t6, space2);
Texture2D<float4> ground_normal_0 : register(t7, space2);
Texture2D<float4> ground_normal_1 : register(t8, space2);
Texture2D<float4> ground_normal_2 : register(t9, space2);
Texture2D<float4> ground_normal_3 : register(t10, space2);
#ifndef GAME_SHADER
SamplerState albedo_sampler : register(s0, space2);
SamplerState metallic_sampler : register(s1, space2);
SamplerState roughness_sampler : register(s2, space2);
SamplerState emission_sampler : register(s3, space2);
SamplerState normal_sampler : register(s4, space2);
#endif
SamplerState ground_sampler_2 : register(s5, space2);
SamplerState ground_sampler_3 : register(s6, space2);
SamplerState ground_normal_sampler_0 : register(s7, space2);
SamplerState ground_normal_sampler_1 : register(s8, space2);
SamplerState ground_normal_sampler_2 : register(s9, space2);
SamplerState ground_normal_sampler_3 : register(s10, space2);
Texture2D directional_atlas : register(t11, space2);
Texture2D positional_atlas : register(t12, space2);
SamplerComparisonState directional_sampler : register(s11, space2);
SamplerComparisonState positional_sampler : register(s12, space2);
TextureCube<float4> radiance_map : register(t13, space2);
SamplerState radiance_sampler : register(s13, space2);

static const uint kUnshaded = 1u;
static const uint kVertexColorAlbedo = 2u;
static const uint kAlphaScissor = 4u;
static const uint kEmissionTexture = 8u;
static const uint kNormalMap = 16u;
static const uint kSideCheck = 32u;
static const uint kHasAlpha = 64u;
static const uint kDisableFog = 128u;
static const uint kLightmap = 256u;
static const uint kLightmapCapture = 512u;
static const uint kAlphaHash = 1024u;
static const uint kAlbedoTextureSrgb = 2048u;
static const uint kEmissionTextureSrgb = 4096u;
static const uint kAlbedoTexture = 8192u;
static const uint kMetallicTexture = 16384u;
static const uint kRoughnessTexture = 32768u;
static const uint kTerrain = 1u;
static const uint kTerrainDepthBlending = 2u;
static const uint kTerrainVirtual = 4u;
static const uint kTerrainNormals = 16u;
static const uint kTerrainAlbedoSrgb = 256u;

#ifndef NO_ALPHA_HASH
float alpha_hash_value(float3 cell) {
    uint3 v = uint3(int3(clamp(cell, -1073741824.0, 1073741824.0))) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float(v.x >> 8u) * (1.0 / 16777216.0);
}

float alpha_hash_threshold(float3 pos, float3 dx, float3 dy, float hash_scale) {
    float delta_max = max(length(dx), length(dy));
    float level = clamp(log2(1.0 / (hash_scale * delta_max)), -64.0, 64.0);
    float low = floor(level);
    float lerp_factor = level - low;
    float high = lerp_factor > 0.0 ? low + 1.0 : low;
    float a_low = alpha_hash_value(floor(exp2(low) * pos));
    float a_high = alpha_hash_value(floor(exp2(high) * pos));
    float a_interp = (1.0 - lerp_factor) * a_low + lerp_factor * a_high;
    float min_lerp = min(lerp_factor, 1.0 - lerp_factor);
    float threshold;
    if (a_interp < 1.0 - min_lerp) {
        threshold = a_interp < min_lerp
                        ? a_interp * a_interp / (2.0 * min_lerp * (1.0 - min_lerp))
                        : (a_interp - 0.5 * min_lerp) / (1.0 - min_lerp);
    } else {
        threshold = 1.0 - ((1.0 - a_interp) * (1.0 - a_interp) / (2.0 * min_lerp * (1.0 - min_lerp)));
    }
    return clamp(threshold, 0.00001, 1.0);
}
#endif

struct VoxelLighting3D {
    float4 rows[3];
    float4 size;
    float4 params;
    float4 levels[10];
};

cbuffer Surface : register(b0, space3) {
    float4 albedo;
    float4 emission;
    float4 surface;
    float4 metallic_channel;
    float4 roughness_channel;
    uint4 options;
    float4 terrain_uv;
    float4 terrain_opacity;
    float4 lightmap;
    float4 capture[9];
    float4 voxel_gi;
    VoxelLighting3D voxel_gis[2];
    float4 sss_params;
    float4 sss_transmittance;
};

struct Light {
    float4 position;
    float4 direction;
    float4 color;
    float4 params;
    float4 shadow;
};

static const float kDirectional = 0.0;
static const float kOmni = 1.0;
static const float kSpot = 2.0;
static const float kPi = 3.14159265358979323;
static const float kRadianceMaxLevel = 5.0;

cbuffer Scene : register(b1, space3) {
    float4 camera;
    float4 ambient;
    float4 tonemap;
    float4 fog_color;
    float4 fog;
    float4 fog_depth;
    float4 sky;
    float4 sky_rows[3];
    float4 cluster;
    float4 ssao;
    float4 view_rows[3];
    float4 reflections;
    float4 scene_voxel_gi;
    float4 decal_info;
    float4 screen;
    float4 clip_rows[3];
    float4 volumetric_fog;
    float4 fog_volume;
    Light lights[64];
};

struct DirectionalShadow {
    float4x4 matrices[4];
    float4 splits;
    float4 normal_bias;
    float4 params;
    float4 options;
};

)hlsl",
R"hlsl(static const uint kVirtualShadowLevels = 4u;
static const uint kVirtualShadowPages = 16u;
static const float kVirtualShadowBorder = 4.0;

struct PositionalShadow {
    float4x4 light;
    float4x4 faces[6];
    float4 rects[6];
    float4 params;
    float4 position;
};

cbuffer Shadows : register(b2, space3) {
    float4 camera_z;
    float4 filters;
    DirectionalShadow directional_shadows[4];
    PositionalShadow positional_shadows[16];
    float4 virtual_shadow;
    uint4 virtual_mask[8];
    uint4 virtual_first[4];
};

#ifdef CLUSTERED
Texture2DArray<float4> screen_texture : register(t14, space2);
TextureCubeArray<float4> probe_atlas : register(t15, space2);
SamplerState screen_sampler : register(s14, space2);
SamplerState probe_sampler : register(s15, space2);
struct Probe {
    float4 rows[3];
    float4 extents;
    float4 offset;
    float4 ambient;
    float4 options;
};
struct Decal {
    float4 rows[3];
    float4 rects[4];
    float4 modulate;
    float4 normal;
    float4 normal_rows[3];
    float4 params;
    uint4 options;
};
#if defined(SLASH_MSL) && defined(GAME_SHADER)
StructuredBuffer<Light> clustered_lights : register(t4, space2);
StructuredBuffer<uint> clusters : register(t5, space2);
StructuredBuffer<Probe> probes : register(t6, space2);
StructuredBuffer<Decal> decals : register(t7, space2);
StructuredBuffer<uint> decal_atlas : register(t8, space2);
StructuredBuffer<float4> fog_froxels : register(t9, space2);
#elif defined(SLASH_MSL)
StructuredBuffer<Light> clustered_lights : register(t3, space2);
StructuredBuffer<uint> clusters : register(t4, space2);
StructuredBuffer<Probe> probes : register(t5, space2);
StructuredBuffer<Decal> decals : register(t6, space2);
StructuredBuffer<uint> decal_atlas : register(t7, space2);
StructuredBuffer<float4> fog_froxels : register(t8, space2);
#elif defined(SLASH_WGSL)
StructuredBuffer<Light> clustered_lights : register(t0, space0);
StructuredBuffer<uint> clusters : register(t1, space0);
StructuredBuffer<Probe> probes : register(t2, space0);
StructuredBuffer<Decal> decals : register(t3, space0);
StructuredBuffer<uint> decal_atlas : register(t4, space0);
StructuredBuffer<float4> fog_froxels : register(t5, space0);
#else
StructuredBuffer<Light> clustered_lights : register(t16, space2);
StructuredBuffer<uint> clusters : register(t17, space2);
StructuredBuffer<Probe> probes : register(t18, space2);
StructuredBuffer<Decal> decals : register(t19, space2);
StructuredBuffer<uint> decal_atlas : register(t20, space2);
StructuredBuffer<float4> fog_froxels : register(t21, space2);
#endif
static const uint kClusterSize = 32u;
static const uint kClusterSlices = 32u;
#endif

// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// Color conversions and tonemappers, which mesh.hlsl and post.hlsl share. Keep it in step with
// tonemap in src/post.cpp, its CPU twin.

float3 srgb_to_linear(float3 color) {
    return color * (color * (color * 0.305306011 + 0.682171111) + 0.012522878);
}

float3 linear_to_srgb(float3 color) {
    return max(1.055 * pow(max(color, 0.0), 0.416666667) - 0.055, 0.0);
}

static const uint kTonemapLinear = 0u;
static const uint kTonemapReinhard = 1u;
static const uint kTonemapFilmic = 2u;
static const uint kTonemapAces = 3u;

// Reinhard's extended formula, equation 4 in https://doi.org/cjbgrt.
float3 tonemap_reinhard(float3 color, float white) {
    float white_squared = white * white;
    float3 white_squared_color = white_squared * color;
    return (white_squared_color + color * color) / (white_squared_color + white_squared);
}

float3 tonemap_filmic(float3 color, float white) {
    const float A = 0.22 * 2.0 * 2.0;
    const float B = 0.30 * 2.0;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.01;
    const float F = 0.30;
    float3 mapped = ((color * (A * color + C * B) + D * E) / (color * (A * color + B) + D * F)) -
                    E / F;
    float mapped_white =
        ((white * (A * white + C * B) + D * E) / (white * (A * white + B) + D * F)) - E / F;
    return mapped / mapped_white;
}

// From https://github.com/TheRealMJP/BakingLab/blob/master/BakingLab/ACES.hlsl (MIT License), as
// adapted here, with an exposure bias of 1.8 in the first matrix.
float3 tonemap_aces(float3 color, float white) {
    const float bias = 1.8;
    const float A = 0.0245786;
    const float B = 0.000090537;
    const float C = 0.983729;
    const float D = 0.432951;
    const float E = 0.238081;
    const float3x3 rgb_to_rrt = float3x3(
        float3(0.59719 * bias, 0.35458 * bias, 0.04823 * bias),
        float3(0.07600 * bias, 0.90834 * bias, 0.01566 * bias),
        float3(0.02840 * bias, 0.13383 * bias, 0.83777 * bias));
    const float3x3 odt_to_rgb = float3x3(float3(1.60475, -0.53108, -0.07367),
                                         float3(-0.10208, 1.10813, -0.00605),
                                         float3(-0.00327, -0.07276, 1.07602));
    color = mul(rgb_to_rrt, color);
    float3 mapped = (color * (color + A) - B) / (color * (C * color + D) + E);
    mapped = mul(odt_to_rgb, mapped);
    white *= bias;
    float mapped_white = (white * (white + A) - B) / (white * (C * white + D) + E);
    return mapped / mapped_white;
}

float3 agx_contrast_approx(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 0.021 * x + 4.0111 * x2 - 25.682 * x2 * x + 70.359 * x4 - 74.778 * x4 * x +
           27.069 * x4 * x2;
}

// (https://github.com/EaryChow/AgX_LUT_Gen/blob/main/AgXBasesRGB.py).
float3 tonemap_agx(float3 color) {
    const float3x3 inset = float3x3(
        float3(0.54490813676363087053, 0.14044005884001287035, 0.088827411851915368603),
        float3(0.37377945959812267119, 0.75410959864013760045, 0.17887712465043811023),
        float3(0.081384976686407536266, 0.10543358536857773485, 0.73224999956948382528));
    const float3x3 outset = float3x3(
        float3(1.9645509602733325934, -0.29932243390911083839, -0.16436833806080403409),
        float3(-0.85585845117807513559, 1.3264510741502356555, -0.23822464068860595117),
        float3(-0.10886710826831608324, -0.027084020983874825605, 1.402665347143271889));
    const float min_ev = -12.4739311883324;
    const float max_ev = 4.02606881166759;
    color = max(color, 2e-10);
    color = mul(color, inset);
    color = clamp(log2(color), min_ev, max_ev);
    color = (color - min_ev) / (max_ev - min_ev);
    color = agx_contrast_approx(color);
    color = pow(color, 2.4);
    return mul(color, outset);
}

float3 apply_tonemapping(float3 color, float white, uint tonemapper) {
    if (tonemapper == kTonemapLinear) {
        return color;
    }
    if (tonemapper == kTonemapReinhard) {
        return tonemap_reinhard(max(color, 0.0), white);
    }
    if (tonemapper == kTonemapFilmic) {
        return tonemap_filmic(max(color, 0.0), white);
    }
    if (tonemapper == kTonemapAces) {
        return tonemap_aces(max(color, 0.0), white);
    }
    return tonemap_agx(color);
}

float4 fog_process(float3 world) {
    float3 to_point = world - camera.xyz;
    float distance = length(to_point);
    float3 color = fog_color.rgb;
    if (fog.y > 0.001) {
        float3 view = distance > 0.0 ? to_point / distance : (float3)0.0;
        uint count = (uint)camera.w;
        for (uint i = 0u; i < count; ++i) {
            if (lights[i].direction.w == kDirectional) {
                float amount = pow(max(dot(view, normalize(lights[i].direction.xyz)), 0.0), 8.0);
                color += lights[i].color.rgb * amount * fog.y;
            }
        }
    }
    float amount;
    if (fog_color.w == 2.0) {
        float z = smoothstep(fog_depth.x, fog_depth.y, distance);
        amount = pow(z, fog_depth.z) * fog.x;
    } else {
        amount = 1.0 - exp(min(0.0, -distance * fog.x));
    }
    if (abs(fog.w) >= 0.0001) {
        amount = max(amount, 1.0 - exp(min(0.0, (world.y - fog.z) * fog.w)));
    }
    return float4(color, amount);
}

#ifdef CLUSTERED
float4 sample_fog_froxels(float3 uvw) {
    uint3 size = (uint3)fog_volume.xyz;
    float3 n = (float3)size;
    float3 p = clamp(uvw * n - 0.5, 0.0, n - 1.0);
    float3 base = floor(p);
    uint3 low = (uint3)base;
    uint3 high = min(low + 1u, size - 1u);
    float3 t = p - base;
    float4 a = lerp(fog_froxels[(low.z * size.y + low.y) * size.x + low.x],
                    fog_froxels[(low.z * size.y + low.y) * size.x + high.x], t.x);
    float4 b = lerp(fog_froxels[(low.z * size.y + high.y) * size.x + low.x],
                    fog_froxels[(low.z * size.y + high.y) * size.x + high.x], t.x);
    float4 c = lerp(fog_froxels[(high.z * size.y + low.y) * size.x + low.x],
                    fog_froxels[(high.z * size.y + low.y) * size.x + high.x], t.x);
    float4 d = lerp(fog_froxels[(high.z * size.y + high.y) * size.x + low.x],
                    fog_froxels[(high.z * size.y + high.y) * size.x + high.x], t.x);
    return lerp(lerp(a, b, t.y), lerp(c, d, t.y), t.z);
}

float4 volumetric_fog_process(float2 uv, float view_depth) {
    float z = view_depth * volumetric_fog.y;
    if (z < 0.0) {
        return (float4)0.0;
    }
    if (z < 1.0) {
        z = pow(z, volumetric_fog.z);
    }
    return sample_fog_froxels(float3(uv, z));
}
#endif

float4 finish(float3 color, float alpha, float3 world, float2 pixel) {
    bool fog_on = (options.x & kDisableFog) == 0u;
#ifdef CLUSTERED
    [branch] if (volumetric_fog.x != 0.0 && fog_on) {
        float4 fog = float4(0.0, 0.0, 0.0, 1.0);
        if (fog_color.w != 0.0) {
            float4 plain = fog_process(world);
            fog = float4(plain.rgb * plain.a, 1.0 - plain.a);
        }
        float depth = -dot(camera_z, float4(world, 1.0));
        float4 volume = volumetric_fog_process(pixel / screen.xy, depth);
        fog = float4(fog.rgb * volume.a + volume.rgb, fog.a * volume.a);
        color = color * fog.a + fog.rgb;
    } else
#endif
    if (fog_color.w != 0.0 && fog_on) {
        float4 fogged = fog_process(world);
        color = lerp(color, fogged.rgb, fogged.a);
    }
    [branch] if (tonemap.w == 2.0) {
        return float4(color, alpha);
    }
    color *= tonemap.x;
    [branch] if (tonemap.w != 0.0) {
        color = apply_tonemapping(color, tonemap.y, (uint)tonemap.z);
    }
    return float4(linear_to_srgb(color), alpha);
}

float schlick_fresnel(float u) {
    float m = 1.0 - u;
    float m2 = m * m;
    return m2 * m2 * m;
}

float d_ggx(float cos_theta_m, float alpha) {
    float a = cos_theta_m * alpha;
    float k = alpha / (1.0 - cos_theta_m * cos_theta_m + a * a);
    return k * k * (1.0 / kPi);
}

float v_ggx(float n_dot_l, float n_dot_v, float alpha) {
    return 0.5 / lerp(2.0 * n_dot_l * n_dot_v, n_dot_l + n_dot_v, alpha);
}

float d_ggx_anisotropic(float cos_theta_m, float alpha_x, float alpha_y, float cos_phi,
                        float sin_phi) {
    float alpha2 = alpha_x * alpha_y;
    float3 v = float3(alpha_y * cos_phi, alpha_x * sin_phi, alpha2 * cos_theta_m);
    float v2 = dot(v, v);
    float w2 = alpha2 / v2;
    return alpha2 * w2 * w2 * (1.0 / kPi);
}

float v_ggx_anisotropic(float alpha_x, float alpha_y, float t_dot_v, float t_dot_l, float b_dot_v,
                        float b_dot_l, float n_dot_v, float n_dot_l) {
    float lambda_v = n_dot_l * length(float3(alpha_x * t_dot_v, alpha_y * b_dot_v, n_dot_v));
    float lambda_l = n_dot_v * length(float3(alpha_x * t_dot_l, alpha_y * b_dot_l, n_dot_l));
    return saturate(0.5 / (lambda_v + lambda_l));
}

struct Layers {
    float rim;
    float rim_tint;
    float clearcoat;
    float clearcoat_roughness;
    float anisotropy;
    float3 albedo;
    float3 geometry;
    float3 tangent;
    float3 binormal;
    bool transmittance;
    bool skin;
    float4 transmittance_color;
    float transmittance_depth;
    float transmittance_boost;
};

void light_compute(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0,
)hlsl",
R"hlsl(                   float roughness, float metallic, float specular_amount, Layers layers,
                   float transmittance_z, inout float3 diffuse_light,
                   inout float3 specular_light) {
    float n_dot_l = min(dot(n, l), 1.0);
    float c_n_dot_l = max(n_dot_l, 0.0);
    float c_n_dot_v = max(dot(n, v), 1e-4);
    [branch] if (layers.transmittance) {
        float d = 8.25 / layers.transmittance_depth * abs(transmittance_z);
        float dd = -d * d;
        float3 through;
        [branch] if (layers.skin) {
            through = float3(0.233, 0.455, 0.649) * exp(dd / 0.0064) +
                      float3(0.1, 0.336, 0.344) * exp(dd / 0.0484) +
                      float3(0.118, 0.198, 0.0) * exp(dd / 0.187) +
                      float3(0.113, 0.007, 0.007) * exp(dd / 0.567) +
                      float3(0.358, 0.004, 0.0) * exp(dd / 1.99) +
                      float3(0.078, 0.0, 0.0) * exp(dd / 7.41);
        } else {
            through = exp(dd) * layers.transmittance_color.rgb;
        }
        diffuse_light += through * layers.transmittance_color.a * light_color *
                         clamp(layers.transmittance_boost - n_dot_l, 0.0, 1.0) * (1.0 / kPi);
    }
    if (layers.rim > 0.0) {
        float rim_light = pow(max(1e-4, 1.0 - c_n_dot_v), max(0.0, (1.0 - roughness) * 16.0));
        diffuse_light += rim_light * layers.rim *
                         lerp((float3)1.0, layers.albedo, layers.rim_tint) * light_color;
    }
    float3 h = normalize(v + l);
    float c_n_dot_h = clamp(dot(n, h), 0.0, 1.0);
    float c_l_dot_h = clamp(dot(l, h), 0.0, 1.0);
    if (layers.clearcoat > 0.0) {
        float cc_n_dot_h = clamp(dot(layers.geometry, h), 0.0, 1.0);
        float dr = d_ggx(cc_n_dot_h, lerp(0.001, 0.1, layers.clearcoat_roughness));
        float gr = 0.25 / (c_l_dot_h * c_l_dot_h + 1e-4);
        float fr = lerp(0.04, 1.0, schlick_fresnel(c_l_dot_h));
        float clearcoat_brdf_nl = layers.clearcoat * gr * fr * dr * c_n_dot_l;
        specular_light += clearcoat_brdf_nl * light_color * attenuation * specular_amount;
    }
    if (metallic < 1.0) {
        float fd90_minus_1 = 2.0 * c_l_dot_h * c_l_dot_h * roughness - 0.5;
        float fd_v = 1.0 + fd90_minus_1 * schlick_fresnel(c_n_dot_v);
        float fd_l = 1.0 + fd90_minus_1 * schlick_fresnel(c_n_dot_l);
        float diffuse_brdf_nl = (1.0 / kPi) * fd_v * fd_l * c_n_dot_l;
        diffuse_light += light_color * diffuse_brdf_nl * attenuation;
    }
    if (roughness > 0.0) {
        float alpha_ggx = roughness * roughness;
        float d;
        float g;
        if (layers.anisotropy != 0.0) {
            float aspect = sqrt(1.0 - layers.anisotropy * 0.9);
            float ax = alpha_ggx / aspect;
            float ay = alpha_ggx * aspect;
            float3 t = layers.tangent;
            float3 b = layers.binormal;
            d = d_ggx_anisotropic(c_n_dot_h, ax, ay, dot(t, h), dot(b, h));
            g = v_ggx_anisotropic(ax, ay, dot(t, v), dot(t, l), dot(b, v), dot(b, l), c_n_dot_v,
                                  c_n_dot_l);
        } else {
            d = d_ggx(c_n_dot_h, alpha_ggx);
            g = v_ggx(c_n_dot_l, c_n_dot_v, alpha_ggx);
        }
        float c_l_dot_h5 = schlick_fresnel(c_l_dot_h);
        float f90 = clamp(50.0 * f0.g, 0.0, 1.0);
        float3 f = f0 + (f90 - f0) * c_l_dot_h5;
        float3 specular_brdf_nl = c_n_dot_l * d * f * g;
        specular_light += specular_brdf_nl * light_color * attenuation * specular_amount;
    }
}

float omni_attenuation(float distance, float inv_range, float decay) {
    float nd = distance * inv_range;
    nd *= nd;
    nd *= nd;
    nd = max(1.0 - nd, 0.0);
    nd *= nd;
    return nd * pow(max(distance, 0.0001), -decay);
}

float smooth(float edge0, float edge1, float x) {
    if (edge0 == edge1) {
        return x < edge0 ? 0.0 : 1.0;
    }
    float t = saturate((x - edge0) / (edge1 - edge0));
    return t * t * (3.0 - 2.0 * t);
}

float compare_atlas(bool positional, float2 uv, float reference) {
    if (positional) {
        return positional_atlas.SampleCmpLevelZero(positional_sampler, uv, reference);
    }
    return directional_atlas.SampleCmpLevelZero(directional_sampler, uv, reference);
}

static const float2 kTaps[13] = {float2(0.0, 0.0),  float2(2.0, 0.0),   float2(-2.0, 0.0),
                                 float2(0.0, 2.0),  float2(0.0, -2.0),  float2(1.0, 0.0),
                                 float2(-1.0, 0.0), float2(0.0, 1.0),   float2(0.0, -1.0),
                                 float2(1.0, 1.0),  float2(-1.0, 1.0),  float2(1.0, -1.0),
                                 float2(-1.0, -1.0)};

float filter_shadow(bool positional, float2 uv, float reference, float texel, float taps,
                    float4 clamp_rect) {
    uint count = taps > 12.0 ? 13u : (taps > 4.0 ? 5u : 1u);
    float sum = 0.0;
    [loop] for (uint i = 0u; i < count; ++i) {
        float2 offset = kTaps[count == 5u && i > 0u ? i + 4u : i];
        sum += compare_atlas(positional, clamp(uv + offset * texel, clamp_rect.xy, clamp_rect.zw),
                             reference);
        if (count == 13u && i == 4u) {
            if (sum <= 0.000001) {
                return 0.0;
            }
            if (sum >= 4.999999) {
                return 1.0;
            }
        }
    }
    return count == 13u ? sum * (1.0 / 13.0) : (count == 5u ? sum * (1.0 / 5.0) : sum);
}

#ifndef SLASH_GLSL
uint count_bits(uint x) {
    x = x - ((x >> 1u) & 0x55555555u);
    x = (x & 0x33333333u) + ((x >> 2u) & 0x33333333u);
    x = (x + (x >> 4u)) & 0x0F0F0F0Fu;
    return (x * 0x01010101u) >> 24u;
}

uint word_of(uint4 words, uint lane) {
    return lane == 0u ? words.x : (lane == 1u ? words.y : (lane == 2u ? words.z : words.w));
}

bool virtual_shadow_at(uint slot, float3 world, float3 bias, out float4 hit, out float4 rect) {
    hit = (float4)0.0;
    rect = (float4)0.0;
    float tile = virtual_shadow.y;
    float texel = directional_shadows[slot].options.y;
    float border = kVirtualShadowBorder * texel / tile;
    uint columns = (uint)virtual_shadow.z;
    uint first = (uint)virtual_shadow.w;
    [loop] for (uint level = 0u; level < kVirtualShadowLevels; ++level) {
        float3 p = world + bias * directional_shadows[slot].normal_bias[level];
        float4 at = mul(directional_shadows[slot].matrices[level], float4(p, 1.0));
        float2 uv = at.xy / at.w;
        if (!(uv.x >= 0.0 && uv.x < 1.0 && uv.y >= 0.0 && uv.y < 1.0)) {
            continue;
        }
        float2 page = floor(uv * (float)kVirtualShadowPages);
        uint entry = level * kVirtualShadowPages * kVirtualShadowPages +
                     (uint)page.y * kVirtualShadowPages + (uint)page.x;
        uint word = entry / 32u;
        uint mask = word_of(virtual_mask[word / 4u], word % 4u);
        uint bit = 1u << (entry % 32u);
        if ((mask & bit) == 0u) {
            continue;
        }
        uint t = ((word_of(virtual_first[word / 8u], (word % 8u) / 2u) >> (16u * (word % 2u))) &
                  0xFFFFu) +
                 count_bits(mask & (bit - 1u));
        float2 corner = float2((float)((first & 0xFFu) + t % columns),
                               (float)((first >> 8u) + t / columns));
        float2 f = uv * (float)kVirtualShadowPages - page;
        hit = float4((corner + border + f * (1.0 - 2.0 * border)) * tile, saturate(at.z / at.w),
                     (float)level);
        rect = float4(corner * tile + 0.5 * texel, (corner + 1.0) * tile - 0.5 * texel);
        return true;
    }
    return false;
}
#endif

static const float4 kNoClamp = float4(-2.0, -2.0, 3.0, 3.0);

float light_shadow(bool directional, uint slot, float3 world, float3 normal, float3 toward_light) {
    uint lookups = 1u;
    uint cascade = 0u;
    float blend = 0.0;
    float view_z = 0.0;
    float3 base_bias = (float3)0.0;
    float3 p = world;
    uint face = 0u;
    float taps = filters.y;
    bool virtual_light = false;
    float4 virtual_hit = (float4)0.0;
    float4 virtual_rect = (float4)0.0;
    if (directional) {
        view_z = dot(world, camera_z.xyz) + camera_z.w;
        base_bias = normal * (1.0 - max(0.0, -dot(toward_light, normal)));
        float4 splits = directional_shadows[slot].splits;
        uint count = (uint)directional_shadows[slot].params.w;
        float depth_z = -view_z;
        taps = filters.x;
#ifndef SLASH_GLSL
        virtual_light = virtual_shadow.x == (float)(slot + 1u);
        [branch] if (virtual_light) {
            lookups = virtual_shadow_at(slot, world, base_bias, virtual_hit, virtual_rect) ? 1u : 0u;
        } else
#endif
        if (count > 1u) {
            if (!(depth_z < splits[count - 1u])) {
                lookups = 0u;
            } else {
                while (cascade + 1u < count && !(depth_z < splits[cascade])) {
                    ++cascade;
                }
                if (directional_shadows[slot].options.x != 0.0 && cascade + 1u < count) {
                    float from = cascade == 0u ? 0.0 : splits[cascade - 1u];
                    blend = smooth(from, splits[cascade], depth_z);
                    lookups = 2u;
                }
            }
        }
    } else {
        float4 params = positional_shadows[slot].params;
        float3 to_light = positional_shadows[slot].position.xyz - world;
        float light_length = length(to_light);
        float a_n_dot_l = abs(dot(normal, to_light / light_length));
        p = world + normal * ((1.0 - a_n_dot_l) * params.x * light_length);
        if (params.w > 1.5) {
            float3 local = mul(positional_shadows[slot].light, float4(p, 1.0)).xyz;
            float3 a = abs(local);
            if (a.x >= a.y && a.x >= a.z) {
                face = local.x > 0.0 ? 0u : 1u;
            } else if (a.y >= a.z) {
                face = local.y < 0.0 ? 2u : 3u;
            } else {
                face = local.z > 0.0 ? 4u : 5u;
            }
        }
    }
    float shadow = 1.0;
    float next = 1.0;
    [loop] for (uint k = 0u; k < lookups; ++k) {
        float2 uv;
        float reference;
        float texel;
        float4 clamp_rect;
        if (virtual_light) {
            uv = virtual_hit.xy;
            reference = virtual_hit.z;
            texel = directional_shadows[slot].options.y;
            clamp_rect = virtual_rect;
        } else {
            float4x4 to_atlas;
            float3 at;
            if (directional) {
                uint i = cascade + k;
                to_atlas = directional_shadows[slot].matrices[i];
                at = world + base_bias * directional_shadows[slot].normal_bias[i];
                texel = directional_shadows[slot].options.y;
                clamp_rect = kNoClamp;
            } else {
                to_atlas = positional_shadows[slot].faces[face];
                at = p;
                texel = positional_shadows[slot].params.z;
                clamp_rect = positional_shadows[slot].rects[face];
            }
            float4 projected = mul(to_atlas, float4(at, 1.0));
            uv = projected.xy / projected.w;
            reference = saturate(projected.z / projected.w);
        }
        float sampled = filter_shadow(!directional, uv, reference, texel, taps, clamp_rect);
        if (k == 0u) {
            shadow = sampled;
        } else {
            next = sampled;
        }
    }
    if (!directional) {
        return lerp(1.0, shadow, positional_shadows[slot].params.y);
    }
    if (lookups == 2u) {
        shadow = lerp(shadow, next, blend);
    }
    float4 params = directional_shadows[slot].params;
    shadow = lerp(shadow, 1.0, smooth(params.x, params.y, view_z));
    return lerp(1.0, shadow, params.z);
}

#ifdef CLUSTERED
float atlas_depth(bool positional, float2 uv, float texel) {
    float size = round(1.0 / texel);
    float2 p = clamp(uv, -1.0, 2.0) * size - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    int last = (int)size - 1;
)hlsl",
R"hlsl(    int2 low = clamp((int2)base, int2(0, 0), int2(last, last));
    int2 high = clamp((int2)base + int2(1, 1), int2(0, 0), int2(last, last));
    float4 d;
    [branch] if (positional) {
        d = float4(positional_atlas.Load(int3(low.x, low.y, 0)).r,
                   positional_atlas.Load(int3(high.x, low.y, 0)).r,
                   positional_atlas.Load(int3(low.x, high.y, 0)).r,
                   positional_atlas.Load(int3(high.x, high.y, 0)).r);
    } else {
        d = float4(directional_atlas.Load(int3(low.x, low.y, 0)).r,
                   directional_atlas.Load(int3(high.x, low.y, 0)).r,
                   directional_atlas.Load(int3(low.x, high.y, 0)).r,
                   directional_atlas.Load(int3(high.x, high.y, 0)).r);
    }
    return lerp(lerp(d.x, d.y, f.x), lerp(d.z, d.w, f.x), f.y);
}

float shadow_thickness(bool directional, uint slot, float3 world, float3 normal, float3 geometry,
                       float fallback) {
    [branch] if (directional) {
        if (!(directional_shadows[slot].params.z > 0.001)) {
            return fallback;
        }
        float depth_z = -(dot(world, camera_z.xyz) + camera_z.w);
        uint count = (uint)directional_shadows[slot].params.w;
        uint cascade = 0u;
        while (cascade + 1u < count && !(depth_z < directional_shadows[slot].splits[cascade])) {
            ++cascade;
        }
        float4x4 m = directional_shadows[slot].matrices[cascade];
        float range = 1.0 / length(m[2].xyz);
        float2 uv;
        float reference;
#ifndef SLASH_GLSL
        [branch] if (virtual_shadow.x == (float)(slot + 1u)) {
            float4 hit = (float4)0.0;
            float4 rect;
            float3 q = world;
            float level = 0.0;
            [loop] for (uint look = 0u; look < 2u; ++look) {
                if (!virtual_shadow_at(slot, q, (float3)0.0, hit, rect) ||
                    (look == 1u && hit.w != level)) {
                    return fallback;
                }
                if (look == 0u) {
                    level = hit.w;
                    float4x4 held = directional_shadows[slot].matrices[(uint)hit.w];
                    range = 1.0 / length(held[2].xyz);
                    q = world - geometry * (directional_shadows[slot].options.z * range);
                }
            }
            uv = hit.xy;
            reference = hit.z;
        } else
#endif
        {
            float3 p = world - geometry * (directional_shadows[slot].options.z * range);
            float4 at = mul(m, float4(p, 1.0));
            uv = at.xy / at.w;
            reference = at.z / at.w;
        }
        float caster = atlas_depth(false, uv, directional_shadows[slot].options.y);
        return (reference - caster) * range;
    }
    if (!(positional_shadows[slot].params.y > 0.001)) {
        return fallback;
    }
    float3 p = world - normal * positional_shadows[slot].light[3].x;
    uint face = 0u;
    if (positional_shadows[slot].params.w > 1.5) {
        float3 local = mul(positional_shadows[slot].light, float4(p, 1.0)).xyz;
        float3 a = abs(local);
        if (a.x >= a.y && a.x >= a.z) {
            face = local.x > 0.0 ? 0u : 1u;
        } else if (a.y >= a.z) {
            face = local.y < 0.0 ? 2u : 3u;
        } else {
            face = local.z > 0.0 ? 4u : 5u;
        }
    }
    float4x4 m = positional_shadows[slot].faces[face];
    float4 at = mul(m, float4(p, 1.0));
    float4 rect = positional_shadows[slot].rects[face];
    float caster =
        atlas_depth(true, clamp(at.xy / at.w, rect.xy, rect.zw), positional_shadows[slot].params.z);
    float a = dot(m[2].xyz, m[3].xyz) / dot(m[3].xyz, m[3].xyz);
    float b = m[2].w - a * m[3].w;
    return at.w - b / (caster - a);
}
#endif

float4 depth_blended_weights(float4 splat, float4 bumps) {
    float dh = 0.2;
    float4 h = bumps + splat;
    h *= smoothstep((float4)0.0, (float4)0.05, splat);
    float4 d = h + dh;
    d.r -= max(h.g, max(h.b, h.a));
    d.g -= max(h.r, max(h.b, h.a));
    d.b -= max(h.g, max(h.r, h.a));
    d.a -= max(h.g, max(h.b, h.r));
    return saturate(d);
}

float3 unpack_ground_normal(float4 texel) {
    float3 n = texel.xzy * 2.0 - 1.0;
    n.z = -n.z;
    return n;
}

float3 frame_direction(VertexOutput input, float3 v) {
    return normalize(input.tangent * v.x + input.normal * v.y - input.binormal * v.z);
}

#ifdef CLUSTERED
uint range_mask(uint word, uint first, uint end) {
    int low = clamp((int)first - (int)(word * 32u), 0, 32);
    int high = clamp((int)end - (int)(word * 32u), 0, 32);
    uint below_high = high >= 32 ? 0xFFFFFFFFu : (1u << (uint)high) - 1u;
    uint below_low = low >= 32 ? 0xFFFFFFFFu : (1u << (uint)low) - 1u;
    return below_high & ~below_low;
}

uint cluster_stride() {
    uint decal_words = (uint)cluster.w;
    return (uint)cluster.y + kClusterSlices + (decal_words > 0u ? decal_words + kClusterSlices : 0u);
}

float4 decal_texel(uint offset, uint width, uint height, int2 at, bool srgb) {
    at = clamp(at, int2(0, 0), int2((int)width - 1, (int)height - 1));
    uint word = decal_atlas[offset + (uint)at.y * width + (uint)at.x];
    float4 texel = float4((float)(word & 0xFFu), (float)((word >> 8u) & 0xFFu),
                          (float)((word >> 16u) & 0xFFu), (float)(word >> 24u)) /
                   255.0;
    if (srgb) {
        texel.rgb = srgb_to_linear(texel.rgb);
    }
    return texel;
}

float4 decal_level(uint level, float2 uv, bool linear_filter, bool srgb) {
    uint atlas_width = (uint)decal_info.z;
    uint atlas_height = (uint)decal_info.w;
    uint offset = 0u;
    for (uint i = 0u; i < level; ++i) {
        offset += max(atlas_width >> i, 1u) * max(atlas_height >> i, 1u);
    }
    uint width = max(atlas_width >> level, 1u);
    uint height = max(atlas_height >> level, 1u);
    float2 size = float2((float)width, (float)height);
    float2 at = linear_filter ? uv * size - 0.5 : uv * size;
    float2 low = floor(at);
    float2 f = at - low;
    int2 corner = (int2)clamp(low, -2.0, size + 1.0);
    uint taps = linear_filter ? 4u : 1u;
    float4 texels[4];
    [loop] for (uint i = 0u; i < taps; ++i) {
        texels[i] = decal_texel(offset, width, height, corner + int2(i & 1u, i >> 1u), srgb);
    }
    if (!linear_filter) {
        return texels[0];
    }
    return lerp(lerp(texels[0], texels[1], f.x), lerp(texels[2], texels[3], f.x), f.y);
}

float4 decal_sample(float2 uv, float2 dx, float2 dy, bool srgb) {
    uint filter = (uint)decal_info.y;
    bool linear_filter = filter == 1u || filter == 3u || filter == 5u;
    uint level = 0u;
    float blend = 0.0;
    if (filter >= 2u) {
        float2 size = decal_info.zw;
        float rho = max(length(dx * size), length(dy * size));
        float lambda = rho >= 16.0 ? 4.0 : log2(rho);
        if (lambda > 0.0) {
            lambda = min(lambda, 4.0);
            float low = floor(lambda);
            level = (uint)low;
            blend = lambda - low;
        }
    }
    float4 color = (float4)0.0;
    uint levels = blend > 0.0 ? 2u : 1u;
    [loop] for (uint i = 0u; i < levels; ++i) {
        float4 sampled = decal_level(level + i, uv, linear_filter, srgb);
        color = i == 0u ? sampled : lerp(color, sampled, blend);
    }
    return color;
}

float3 projector_light(uint projector, bool spot, float3 world) {
    Decal record = decals[(uint)decal_info.x + projector - 1u];
    float3 local = float3(dot(record.rows[0], float4(world, 1.0)),
                          dot(record.rows[1], float4(world, 1.0)),
                          dot(record.rows[2], float4(world, 1.0)));
    float4 rect = record.rects[0];
    float2 uv;
    if (spot) {
        float depth = max(-local.z, 0.00001);
        uv = local.xy * (record.params.y / depth) * 0.5 + 0.5;
        uv.y = 1.0 - uv.y;
    } else {
        float3 d = normalize(local);
        if (d.z >= 0.0) {
            rect.y += rect.w * 0.5;
        }
        rect.w *= 0.5;
        uv = d.xy / (1.0 + abs(d.z)) * 0.5 + 0.5;
    }
    uv = frac(uv + record.params.zw);
    uv = uv * rect.zw + rect.xy;
    uint width = (uint)decal_info.z;
    uint height = (uint)decal_info.w;
    float2 at = uv * float2((float)width, (float)height) - 0.5;
    float2 low = floor(at);
    float2 f = at - low;
    int2 corner = (int2)clamp(low, -2.0, float2((float)width, (float)height) + 1.0);
    float4 a = decal_texel(0u, width, height, corner, true);
    float4 b = decal_texel(0u, width, height, corner + int2(1, 0), true);
    float4 c = decal_texel(0u, width, height, corner + int2(0, 1), true);
    float4 e = decal_texel(0u, width, height, corner + int2(1, 1), true);
    float4 texel = lerp(lerp(a, b, f.x), lerp(c, e, f.x), f.y);
    return texel.rgb * texel.a;
}
#endif

struct RayShadows {
    bool on;
    float4 low;
    float4 high;
};

void add_light(Light light, float3 world, float3 normal, float3 geometry, float3 view, float3 f0,
               float roughness, float metallic, Layers layers, RayShadows rays,
               inout float3 diffuse_light, inout float3 specular_light) {
    if (((uint)light.params.w & options.z) == 0u) {
        return;
    }
    uint light_bits = (uint)light.shadow.y;
    if ((light_bits & 1u) != 0u && (options.x & kLightmap) != 0u) {
        return;
    }
    float type = light.direction.w;
    float3 color = light.color.rgb;
#ifdef CLUSTERED
    [branch] if ((light_bits >> 1u) != 0u) {
        color *= projector_light(light_bits >> 1u, type == kSpot, world);
    }
#endif
    float slot = light.shadow.x;
    bool directional = type == kDirectional;
    float3 to_light = light.position.xyz - world;
    float3 toward = directional ? normalize(light.direction.xyz) : normalize(to_light);
    float attenuation = 1.0;
    if (!directional) {
        float distance = length(to_light);
        attenuation = omni_attenuation(distance, light.position.w, light.params.x);
        if (type == kSpot) {
            float cone = light.params.y;
            float scos = max(dot(-normalize(to_light), light.direction.xyz), cone);
            float rim = max(0.0001, (1.0 - scos) / (1.0 - cone));
            attenuation *= 1.0 - pow(rim, light.params.z);
        }
    }
    layers.rim *= attenuation;
    float transmittance_z = layers.transmittance_depth;
#ifdef CLUSTERED
    [branch] if (layers.transmittance) {
        layers.transmittance_color.a *= attenuation;
        [branch] if (slot >= 0.0) {
            transmittance_z = shadow_thickness(directional, (uint)slot, world, normal, geometry,
                                               transmittance_z);
        }
    }
#endif
    float ray = light.shadow.w;
#ifdef CLUSTERED
    if (rays.on && ray > 0.0) {
        uint k = (uint)ray - 1u;
        uint lane = k & 3u;
        attenuation *= dot(k < 4u ? rays.low : rays.high,
                           float4(lane == 0u, lane == 1u, lane == 2u, lane == 3u));
        ray = -1.0;
    }
#endif
    if (ray >= 0.0 && slot >= 0.0) {
        attenuation *= light_shadow(directional, (uint)slot, world, geometry, toward);
    }
#ifdef GAME_LIGHT
    game_light(normal, toward, view, color, directional, attenuation, light.color.w,
               game_albedo, metallic, roughness, diffuse_light, specular_light);
#else
    light_compute(normal, toward, view, color, attenuation, f0, roughness, metallic,
                  light.color.w, layers, transmittance_z, diffuse_light, specular_light);
#endif
}

#ifdef CLUSTERED

void surface_steps(float3 world, float3 geometry, out float3 dx, out float3 dy) {
    float3 helper = abs(geometry.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 t1 = normalize(cross(helper, geometry));
    float3 t2 = cross(geometry, t1);
    float4 p = float4(world, 1.0);
    float x = dot(clip_rows[0], p);
    float y = dot(clip_rows[1], p);
    float w = dot(clip_rows[2], p);
    float dw1 = dot(clip_rows[2].xyz, t1);
    float dw2 = dot(clip_rows[2].xyz, t2);
)hlsl",
R"hlsl(    float2 s1 = float2((dot(clip_rows[0].xyz, t1) * w - x * dw1) / (w * w) * (0.5 * screen.x),
                       -((dot(clip_rows[1].xyz, t1) * w - y * dw1) / (w * w)) * (0.5 * screen.y));
    float2 s2 = float2((dot(clip_rows[0].xyz, t2) * w - x * dw2) / (w * w) * (0.5 * screen.x),
                       -((dot(clip_rows[1].xyz, t2) * w - y * dw2) / (w * w)) * (0.5 * screen.y));
    float det = s1.x * s2.y - s2.x * s1.y;
    if (!(abs(det) > 1.0e-20)) {
        dx = t1 * 1.0e10;
        dy = t2 * 1.0e10;
        return;
    }
    dx = (t1 * s2.y - t2 * s1.y) / det;
    dy = (t2 * s1.x - t1 * s2.x) / det;
}

float decal_fade(float x, float y) {
    if (y == 0.0) {
        return 1.0;
    }
    return x > 0.0 ? pow(x, y) : 0.0;
}

bool has_rect(float4 rect) {
    return any(rect != (float4)0.0);
}

void apply_decal(Decal decal, float3 world, float3 geometry, float3 dx, float3 dy,
                 inout float3 base, inout float3 normal, inout float ao, inout float roughness,
                 inout float metallic, inout float3 emitted) {
    float4 p = float4(world, 1.0);
    float3 local = float3(dot(decal.rows[0], p), dot(decal.rows[1], p), dot(decal.rows[2], p));
    if (local.x < 0.0 || local.y < -1.0 || local.z < 0.0 || local.x > 1.0 || local.y > 1.0 ||
        local.z > 1.0) {
        return;
    }
    float fade = decal_fade(1.0 - abs(local.y), local.y > 0.0 ? decal.params.z : decal.params.w);
    if (decal.normal.w > 0.0) {
        fade *= smoothstep(decal.normal.w, 1.0, dot(geometry, decal.normal.xyz) * 0.5 + 0.5);
    }
    float2 uv_dx = float2(dot(decal.rows[0].xyz, dx), dot(decal.rows[2].xyz, dx));
    float2 uv_dy = float2(dot(decal.rows[0].xyz, dy), dot(decal.rows[2].xyz, dy));
    bool albedo_used = has_rect(decal.rects[0]);
    float4 texels[4];
    [loop] for (uint k = 0u; k < 4u; ++k) {
        float4 rect = decal.rects[k];
        texels[k] = (float4)0.0;
        if (has_rect(rect) && (albedo_used || k == 3u)) {
            texels[k] = decal_sample(local.xz * rect.zw + rect.xy, uv_dx * rect.zw,
                                     uv_dy * rect.zw, k == 0u || k == 3u);
        }
    }
    if (albedo_used) {
        float4 albedo = texels[0] * decal.modulate;
        albedo.a *= fade;
        base = lerp(base, albedo.rgb, albedo.a * decal.params.y);
        if (has_rect(decal.rects[1])) {
            float3 n = texels[1].xyz;
            n.xy = n.xy * float2(2.0, -2.0) - float2(1.0, -1.0);
            n.z = sqrt(max(0.0, 1.0 - dot(n.xy, n.xy)));
            float3 turned = float3(dot(decal.normal_rows[0].xyz, n.xzy),
                                   dot(decal.normal_rows[1].xyz, n.xzy),
                                   dot(decal.normal_rows[2].xyz, n.xzy));
            normal = normalize(lerp(normal, turned, albedo.a));
        }
        if (has_rect(decal.rects[2])) {
            float3 orm = texels[2].xyz;
            ao = lerp(ao, orm.r, albedo.a);
            roughness = lerp(roughness, orm.g, albedo.a);
            metallic = lerp(metallic, orm.b, albedo.a);
        }
    }
    if (has_rect(decal.rects[3])) {
        emitted += texels[3].rgb * decal.modulate.rgb * (decal.params.x * fade);
    }
}

void apply_decals(VertexOutput input, float3 geometry, inout float3 base, inout float3 normal,
                  inout float ao, inout float roughness, inout float metallic,
                  inout float3 emitted) {
    uint2 tile = (uint2)input.position.xy / kClusterSize;
    uint words = (uint)cluster.y;
    uint decal_words = (uint)cluster.w;
    uint cell = (tile.y * (uint)cluster.x + tile.x) * cluster_stride() + words + kClusterSlices;
    float depth = -(dot(input.world, camera_z.xyz) + camera_z.w);
    uint slice = (uint)clamp(depth * cluster.z, 0.0, (float)(kClusterSlices - 1u));
    uint range = clusters[cell + decal_words + slice];
    uint first = range & 0xFFFFu;
    uint end = range >> 16u;
    float3 geo = normalize(geometry);
    float3 dx;
    float3 dy;
    surface_steps(input.world, geo, dx, dy);
    for (uint word = first >> 5u; word < (end + 31u) >> 5u; ++word) {
        uint mask = clusters[cell + word] & range_mask(word, first, end);
        while (mask != 0u) {
            uint bit = firstbithigh(mask);
            mask &= ~(1u << bit);
            Decal decal = decals[word * 32u + bit];
            if ((decal.options.x & options.z) != 0u) {
                apply_decal(decal, input.world, geo, dx, dy, base, normal, ao, roughness,
                            metallic, emitted);
            }
        }
    }
}
#endif

#ifdef CLUSTERED
float3 sample_probe(Probe probe, float3 direction, float level) {
    return probe_atlas
        .SampleLevel(probe_sampler, float4(direction.xy, -direction.z, probe.options.y), level)
        .rgb;
}

void reflect_probes(float3 world, float3 ray, float3 normal, float roughness,
                    inout float4 reflection_accum, inout float4 ambient_accum) {
    uint count = (uint)reflections.x;
    for (uint index = 0u; index < ((count + 31u) / 32u) * 32u; ++index) {
        uint at = (index / 32u) * 32u + (31u - index % 32u);
        if (at >= count) {
            continue;
        }
        Probe probe = probes[at];
        if (((uint)probe.options.z & options.z) == 0u) {
            continue;
        }
        if (reflection_accum.a >= 1.0 && ambient_accum.a >= 1.0) {
            break;
        }
        float3 extents = probe.extents.xyz;
        float3 local_pos = float3(dot(probe.rows[0], float4(world, 1.0)),
                                  dot(probe.rows[1], float4(world, 1.0)),
                                  dot(probe.rows[2], float4(world, 1.0)));
        if (any(abs(local_pos) > extents)) {
            continue;
        }
        float blend = 1.0;
        if (probe.offset.w != 0.0) {
            float3 axis = min((float3)probe.offset.w, extents);
            float3 axes = saturate(1.0 - (abs(local_pos) - extents + axis) / axis);
            float product = axes.x * axes.y * axes.z;
            blend = product * product;
        }
        if (probe.extents.w > 0.0 && reflection_accum.a < 1.0) {
            float3 local_ray = float3(dot(probe.rows[0].xyz, ray), dot(probe.rows[1].xyz, ray),
                                      dot(probe.rows[2].xyz, ray));
            if (probe.options.x != 0.0) {
                float3 nrdir = normalize(local_ray);
                float3 rbmax = (extents - local_pos) / nrdir;
                float3 rbmin = (-extents - local_pos) / nrdir;
                float3 rbminmax = nrdir > 0.0 ? rbmax : rbmin;
                rbminmax = nrdir == 0.0 ? 3.402823e38 : rbminmax;
                float fa = min(min(rbminmax.x, rbminmax.y), rbminmax.z);
                local_ray = local_pos + nrdir * fa - probe.offset.xyz;
            }
            float weight = max(0.0, blend - reflection_accum.a);
            float3 texel = sample_probe(probe, local_ray, sqrt(roughness) * reflections.y);
            reflection_accum += float4(texel * reflections.z * probe.extents.w * weight, weight);
        }
        if (ambient_accum.a >= 1.0) {
            continue;
        }
        float weight = max(0.0, blend - ambient_accum.a);
        if (probe.ambient.w == 1.0) {
            float3 local_normal =
                float3(dot(probe.rows[0].xyz, normal), dot(probe.rows[1].xyz, normal),
                       dot(probe.rows[2].xyz, normal));
            float3 texel = sample_probe(probe, local_normal, reflections.y);
            ambient_accum += float4(texel * reflections.z * weight, weight);
        } else if (probe.ambient.w == 2.0) {
            ambient_accum += float4(probe.ambient.rgb * weight, weight);
        }
    }
}
#endif

#ifdef CLUSTERED

float4 voxel_gi_level(uint index, uint level, float3 uvw) {
    float3 extent = max(floor(voxel_gis[index].size.xyz / (float)(1u << level)), 1.0);
    float4 place = voxel_gis[index].levels[level];
    uint columns = (uint)place.z;
    float x = clamp(uvw.x * extent.x, 0.5, extent.x - 0.5);
    float y = clamp(uvw.y * extent.y, 0.5, extent.y - 0.5);
    float z = clamp(uvw.z * extent.z - 0.5, 0.0, extent.z - 1.0);
    float z0 = floor(z);
    uint width;
    uint height;
    ground_texture_2.GetDimensions(width, height);
    float2 size = float2((float)width, (float)height);
    uint low = (uint)z0;
    uint high = (uint)min(z0 + 1.0, extent.z - 1.0);
    float2 at_low = float2(place.x + (float)(low % columns) * extent.x + x,
                           place.y + (float)(low / columns) * extent.y + y);
    float2 at_high = float2(place.x + (float)(high % columns) * extent.x + x,
                            place.y + (float)(high / columns) * extent.y + y);
    float4 a = ground_texture_2.SampleLevel(ground_sampler_2, at_low / size, 0.0);
    float4 b = ground_texture_2.SampleLevel(ground_sampler_2, at_high / size, 0.0);
    return a + (b - a) * (z - z0);
}

float4 voxel_gi_sample(uint index, float3 uvw, float lod) {
    lod = clamp(lod, 0.0, voxel_gis[index].size.w - 1.0);
    float low = floor(lod);
    float4 color = voxel_gi_level(index, (uint)low, uvw);
    if (lod != low) {
        float4 next = voxel_gi_level(index, (uint)low + 1u, uvw);
        color = color + (next - color) * (lod - low);
    }
    return color;
}

float4 voxel_cone_trace(uint index, float3 cell_size, float max_distance, float3 pos,
                        float3 direction, float tan_half_angle, float bias) {
    float dist = bias;
    float4 color = (float4)0.0;
    [loop] while (dist < max_distance && color.a < 1.0) {
        float diameter = max(1.0, 2.0 * tan_half_angle * dist);
        float3 uvw = (pos + direction * dist) * cell_size;
        float half_diameter = diameter * 0.5;
        if (any(abs(uvw - 0.5) > 0.5 + half_diameter * cell_size)) {
            break;
        }
        float4 scolor = voxel_gi_sample(index, uvw, log2(diameter));
        float a = 1.0 - color.a;
        color += a * scolor;
        dist += half_diameter;
    }
    return color;
}

float4 voxel_cone_trace_45_degrees(uint index, float3 cell_size, float max_distance, float3 pos,
                                   float3 direction, float bias) {
    float dist = bias;
    float4 color = (float4)0.0;
    float radius = max(0.5, dist);
    float lod = log2(radius * 2.0);
    [loop] while (dist < max_distance && color.a < 1.0) {
        float3 uvw = (pos + direction * dist) * cell_size;
        if (any(abs(uvw - 0.5) > 0.5 + radius * cell_size)) {
            break;
        }
        float4 scolor = voxel_gi_sample(index, uvw, lod);
        lod += 1.0;
        float a = 1.0 - color.a;
        color += scolor * a;
        dist += radius;
        radius = max(0.5, dist);
    }
    return color;
}

static const float3 kHighQualityCones[6] = {
    float3(0.0, 0.0, 1.0),           float3(0.866025, 0.0, 0.5),
    float3(0.267617, 0.823639, 0.5), float3(-0.700629, 0.509037, 0.5),
    float3(-0.700629, -0.509037, 0.5), float3(0.267617, -0.823639, 0.5)};
static const float kHighQualityWeights[6] = {0.25, 0.15, 0.15, 0.15, 0.15, 0.15};
static const float3 kCones[4] = {float3(0.707107, 0.0, 0.707107), float3(0.0, 0.707107, 0.707107),
                                 float3(-0.707107, 0.0, 0.707107),
                                 float3(0.0, -0.707107, 0.707107)};

void voxel_gi_compute(uint index, float3 world, float3 normal, float3 reflection, float3 tangent,
                      float3 bitangent, float roughness, inout float4 ambient_accum,
                      inout float4 reflection_accum, inout float blend_accum) {
    VoxelLighting3D gi = voxel_gis[index];
    float3 position = float3(dot(gi.rows[0], float4(world, 1.0)),
                             dot(gi.rows[1], float4(world, 1.0)),
                             dot(gi.rows[2], float4(world, 1.0)));
    float3 ref_vec = normalize(float3(dot(gi.rows[0].xyz, reflection),
                                      dot(gi.rows[1].xyz, reflection),
                                      dot(gi.rows[2].xyz, reflection)));
)hlsl",
R"hlsl(    float3 n = normalize(float3(dot(gi.rows[0].xyz, normal), dot(gi.rows[1].xyz, normal),
                                dot(gi.rows[2].xyz, normal)));
    position += n * gi.params.z;
    float3 bounds = gi.size.xyz;
    if (any(position < 0.0) || any(position > bounds)) {
        return;
    }
    float3 blendv = abs(position / bounds * 2.0 - 1.0);
    float blend = saturate(1.0 - max(blendv.x, max(blendv.y, blendv.z)));
    float max_distance = length(bounds);
    float3 cell_size = 1.0 / bounds;
    float4 light = (float4)0.0;
    if (scene_voxel_gi.y != 0.0) {
        for (uint i = 0u; i < 6u; ++i) {
            float3 c = kHighQualityCones[i];
            float3 turned = tangent * c.x + bitangent * c.y + normal * c.z;
            float3 dir = normalize(float3(dot(gi.rows[0].xyz, turned), dot(gi.rows[1].xyz, turned),
                                          dot(gi.rows[2].xyz, turned)));
            light += kHighQualityWeights[i] * voxel_cone_trace(index, cell_size, max_distance,
                                                               position, dir, 0.577, gi.params.y);
        }
    } else {
        for (uint i = 0u; i < 4u; ++i) {
            float3 c = kCones[i];
            float3 turned = tangent * c.x + bitangent * c.y + normal * c.z;
            float3 dir = normalize(float3(dot(gi.rows[0].xyz, turned), dot(gi.rows[1].xyz, turned),
                                          dot(gi.rows[2].xyz, turned)));
            light += 0.25 * voxel_cone_trace_45_degrees(index, cell_size, max_distance, position,
                                                        dir, gi.params.y);
        }
    }
    float4 irradiance = voxel_cone_trace(index, cell_size, max_distance, position, ref_vec,
                                         tan(roughness * 0.5 * 3.14159265 * 0.99), gi.params.y);
    light.rgb *= gi.params.x;
    irradiance.rgb *= gi.params.x;
    if (gi.params.w == 0.0) {
        light.a = 1.0;
        irradiance.a = 1.0;
    }
    ambient_accum += light * blend;
    reflection_accum += irradiance * blend;
    blend_accum += blend;
}

void trace_voxel_gis(float3 world, float3 normal, float3 view, float roughness,
                     out float4 ambient_accum, out float4 reflection_accum) {
    float3 reflection = normalize(reflect(-view, normal));
    roughness *= roughness;
    float3 v0 = abs(normal.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    float3 tangent = normalize(cross(v0, normal));
    float3 bitangent = normalize(cross(tangent, normal));
    ambient_accum = (float4)0.0;
    reflection_accum = (float4)0.0;
    float blend_accum = 0.0;
    uint count = min((uint)voxel_gi.x, 2u);
    for (uint i = 0u; i < count; ++i) {
        voxel_gi_compute(i, world, normal, reflection, tangent, bitangent, roughness,
                         ambient_accum, reflection_accum, blend_accum);
    }
    if (blend_accum > 0.0) {
        ambient_accum /= blend_accum;
        reflection_accum /= blend_accum;
    }
}
#endif

float bicubic_w0(float a) {
    return (1.0 / 6.0) * (a * (a * (-a + 3.0) - 3.0) + 1.0);
}
float bicubic_w1(float a) {
    return (1.0 / 6.0) * (a * a * (3.0 * a - 6.0) + 4.0);
}
float bicubic_w2(float a) {
    return (1.0 / 6.0) * (a * (a * (-3.0 * a + 3.0) + 3.0) + 1.0);
}
float bicubic_w3(float a) {
    return (1.0 / 6.0) * (a * a * a);
}

float3 lightmap_light(float2 uv) {
    float3 light;
    if (lightmap.y != 0.0) {
        uint width;
        uint height;
        ground_normal_3.GetDimensions(width, height);
        float2 size = float2((float)width, (float)height);
        float2 texel = 1.0 / size;
        float2 at = uv * size + 0.5;
        float2 iuv = floor(at);
        float2 fuv = at - iuv;
        float2 w0 = float2(bicubic_w0(fuv.x), bicubic_w0(fuv.y));
        float2 w1 = float2(bicubic_w1(fuv.x), bicubic_w1(fuv.y));
        float2 w2 = float2(bicubic_w2(fuv.x), bicubic_w2(fuv.y));
        float2 w3 = float2(bicubic_w3(fuv.x), bicubic_w3(fuv.y));
        float2 g0 = w0 + w1;
        float2 g1 = w2 + w3;
        float2 h0 = -1.0 + w1 / g0;
        float2 h1 = 1.0 + w3 / g1;
        float2 p0 = (iuv + float2(h0.x, h0.y) - 0.5) * texel;
        float2 p1 = (iuv + float2(h1.x, h0.y) - 0.5) * texel;
        float2 p2 = (iuv + float2(h0.x, h1.y) - 0.5) * texel;
        float2 p3 = (iuv + float2(h1.x, h1.y) - 0.5) * texel;
        light = g0.y * (g0.x * ground_normal_3.SampleLevel(ground_normal_sampler_3, p0, 0.0).rgb +
                        g1.x * ground_normal_3.SampleLevel(ground_normal_sampler_3, p1, 0.0).rgb) +
                g1.y * (g0.x * ground_normal_3.SampleLevel(ground_normal_sampler_3, p2, 0.0).rgb +
                        g1.x * ground_normal_3.SampleLevel(ground_normal_sampler_3, p3, 0.0).rgb);
    } else {
        light = ground_normal_3.SampleLevel(ground_normal_sampler_3, uv, 0.0).rgb;
    }
    return light * lightmap.x;
}

float3 capture_light(float3 n) {
    return 0.886227 * capture[0].rgb + 1.023327 * capture[1].rgb * n.y +
           1.023327 * capture[2].rgb * n.z + 1.023327 * capture[3].rgb * n.x +
           0.858086 * capture[4].rgb * (n.x * n.y) + 0.858086 * capture[5].rgb * (n.y * n.z) +
           0.247708 * capture[6].rgb * (3.0 * n.z * n.z - 1.0) +
           0.858086 * capture[7].rgb * (n.x * n.z) +
           0.429043 * capture[8].rgb * (n.x * n.x - n.y * n.y);
}

Layers material_layers(VertexOutput input, float3 albedo, float3 geometry) {
    Layers layers;
    layers.rim = lightmap.z;
    layers.rim_tint = lightmap.w;
    layers.clearcoat = voxel_gi.y;
    layers.clearcoat_roughness = voxel_gi.z;
    layers.anisotropy = voxel_gi.w;
    layers.albedo = albedo;
    layers.geometry = geometry;
    layers.tangent = (float3)0.0;
    layers.binormal = (float3)0.0;
#ifdef CLUSTERED
    layers.transmittance = sss_params.w != 0.0;
#else
    layers.transmittance = false;
#endif
    layers.skin = sss_params.x < 0.0;
    layers.transmittance_color =
        float4(sss_transmittance.rgb, sss_transmittance.a * abs(sss_params.x));
    layers.transmittance_depth = sss_params.y;
    layers.transmittance_boost = sss_params.z;
    if (layers.anisotropy != 0.0) {
        float3 tangent = normalize(input.tangent);
        float3 binormal = normalize(input.binormal);
        if (layers.anisotropy > 0.01) {
            float2 flow = float2(1.0, 128.0 / 255.0 * 2.0 - 1.0);
            layers.tangent = normalize(tangent * flow.x + binormal * flow.y);
            layers.binormal = normalize(tangent * -flow.y + binormal * flow.x);
        } else {
            layers.tangent = tangent;
            layers.binormal = binormal;
        }
    }
    return layers;
}

static float3 subsurface_light = (float3)0.0;

float3 lit_color(VertexOutput input, float3 base, float3 normal, float3 geometry, float metallic,
                 float roughness, float3 emitted, float ao, float ao_direct, float4 ssr,
                 RayShadows rays) {
    bool lightmapped = (options.x & kLightmap) != 0u;
    bool captured = (options.x & kLightmapCapture) != 0u;
#ifdef GAME_SHADER
    float specular = game_specular;
#else
    float specular = surface.z;
#endif
#ifdef GAME_LIGHT
    game_albedo = base;
#endif
    float3 view = normalize(camera.xyz - input.world);
    float3 f0 = lerp((float3)(0.16 * specular * specular), base, metallic);
    Layers layers = material_layers(input, base, geometry);

    float3 diffuse_light = (float3)0.0;
    float3 specular_light = (float3)0.0;
    uint count = (uint)camera.w;
#ifdef CLUSTERED
    uint2 tile = (uint2)input.position.xy / kClusterSize;
    uint words = (uint)cluster.y;
    uint cell = (tile.y * (uint)cluster.x + tile.x) * cluster_stride();
    float depth = -(dot(input.world, camera_z.xyz) + camera_z.w);
    uint slice = (uint)clamp(depth * cluster.z, 0.0, (float)(kClusterSlices - 1u));
    uint range = clusters[cell + words + slice];
    uint first = range & 0xFFFFu;
    uint end = range >> 16u;
    uint word = first >> 5u;
    uint last_word = (end + 31u) >> 5u;
    uint mask = word < last_word ? clusters[cell + word] & range_mask(word, first, end) : 0u;
    uint i = 0u;
    [loop] while (true) {
        Light light;
        if (i < count) {
            light = lights[i];
            ++i;
        } else {
            while (mask == 0u && word + 1u < last_word) {
                ++word;
                mask = clusters[cell + word] & range_mask(word, first, end);
            }
            if (mask == 0u) {
                break;
            }
            uint bit = firstbitlow(mask);
            mask &= mask - 1u;
            light = clustered_lights[word * 32u + bit];
        }
        add_light(light, input.world, normal, geometry, view, f0, roughness, metallic, layers,
                  rays, diffuse_light, specular_light);
    }
#else
    for (uint i = 0u; i < count; ++i) {
        add_light(lights[i], input.world, normal, geometry, view, f0, roughness, metallic,
                  layers, rays, diffuse_light, specular_light);
    }
#endif

    float3 ambient_light = lightmapped ? lightmap_light(input.uv2)
                           : captured  ? capture_light(normal)
                                       : ambient.rgb;
    float3 reflected = (float3)0.0;
    if (sky.y != 0.0) {
        float3 bent = normal;
        if (layers.anisotropy != 0.0) {
            float3 direction = layers.anisotropy >= 0.0 ? layers.binormal : layers.tangent;
            float3 across = cross(direction, view);
            float3 anisotropic_normal = cross(across, direction);
            bent = normalize(lerp(normal, anisotropic_normal,
                                  abs(layers.anisotropy) * saturate(5.0 * roughness)));
        }
        float3 ray = reflect(-view, bent);
        ray = lerp(ray, bent, roughness * roughness);
        float horizon = min(1.0 + dot(ray, normal), 1.0);
        float3 turned = float3(dot(sky_rows[0].xyz, ray), dot(sky_rows[1].xyz, ray),
                               dot(sky_rows[2].xyz, ray));
        float3 texel = radiance_map.SampleLevel(radiance_sampler, turned,
                                                sqrt(roughness) * kRadianceMaxLevel).rgb;
        reflected = srgb_to_linear(texel) * horizon * horizon * sky.z;
    }
    if (sky.x != 0.0 && !lightmapped && !captured) {
        float3 turned = float3(dot(sky_rows[0].xyz, normal), dot(sky_rows[1].xyz, normal),
                               dot(sky_rows[2].xyz, normal));
        float3 texel = radiance_map.SampleLevel(radiance_sampler, turned, kRadianceMaxLevel).rgb;
        ambient_light = lerp(ambient_light, srgb_to_linear(texel) * sky.z, sky.w);
    }
    if (sky.y != 0.0 && layers.clearcoat > 0.0) {
        float coat_n_dot_v = max(dot(geometry, view), 0.0001);
        float3 ray = reflect(-view, geometry);
        ray = lerp(ray, geometry, layers.clearcoat_roughness * layers.clearcoat_roughness);
        float fc = layers.clearcoat * (0.04 + 0.96 * schlick_fresnel(coat_n_dot_v));
        ambient_light *= 1.0 - fc;
        reflected *= 1.0 - fc;
        float horizon = min(1.0 + dot(ray, normal), 1.0);
        float3 turned = float3(dot(sky_rows[0].xyz, ray), dot(sky_rows[1].xyz, ray),
                               dot(sky_rows[2].xyz, ray));
        float level = lerp(0.001, 0.1, sqrt(layers.clearcoat_roughness)) * kRadianceMaxLevel;
        float3 texel = radiance_map.SampleLevel(radiance_sampler, turned, level).rgb;
        reflected += srgb_to_linear(texel) * horizon * horizon * fc * sky.z;
    }
#ifdef CLUSTERED
    if (scene_voxel_gi.z != 0.0 && !lightmapped && !captured &&
        ((options.x & kHasAlpha) == 0u || (options.x & kAlphaScissor) != 0u)) {
        float4 sdfgi_ambient = screen_texture.Load(int4((int2)input.position.xy, 5, 0));
        float4 sdfgi_reflection = screen_texture.Load(int4((int2)input.position.xy, 6, 0));
        ambient_light = lerp(ambient_light, sdfgi_ambient.rgb, sdfgi_ambient.a);
        reflected = lerp(reflected, sdfgi_reflection.rgb, sdfgi_reflection.a);
    }
)hlsl",
R"hlsl(    if (scene_voxel_gi.x != 0.0 && voxel_gi.x > 0.0 && !lightmapped && !captured) {
        float4 gi_ambient;
        float4 gi_reflection;
        trace_voxel_gis(input.world, normal, view, roughness, gi_ambient, gi_reflection);
        ambient_light = lerp(ambient_light, gi_ambient.rgb, gi_ambient.a);
        reflected = lerp(reflected, gi_reflection.rgb, gi_reflection.a);
    }
    if (reflections.x > 0.0) {
        float4 reflection_accum = (float4)0.0;
        float4 ambient_accum = (float4)0.0;
        float3 ray = normalize(reflect(-view, normal));
        ray = lerp(ray, normal, roughness * roughness * roughness * roughness);
        reflect_probes(input.world, ray, normal, roughness, reflection_accum, ambient_accum);
        if (reflection_accum.a > 0.0) {
            reflected = reflection_accum.a < 1.0
                            ? reflected * (1.0 - reflection_accum.a) + reflection_accum.rgb
                            : reflection_accum.rgb;
        }
        if (ambient_accum.a > 0.0 && !lightmapped && !captured) {
            ambient_light = ambient_accum.a < 1.0
                                ? ambient_light * (1.0 - ambient_accum.a) + ambient_accum.rgb
                                : ambient_accum.rgb;
        }
    }
    if (screen.w != 0.0 && !lightmapped &&
        ((options.x & kHasAlpha) == 0u || (options.x & kAlphaScissor) != 0u)) {
        ambient_light = screen_texture.Load(int4((int2)input.position.xy, 4, 0)).rgb;
    }
#endif
    ambient_light *= ao;
    float occlusion =
        (ambient_light.r * 0.3 + ambient_light.g * 0.59 + ambient_light.b * 0.11) * 2.0;
    occlusion = min(occlusion * 4.0, 1.0);
    float reflective = (1.0 - roughness) * metallic;
    occlusion = max(min(reflective * occlusion * 10.0, 1.0), occlusion);
    float n_dot_v = saturate(dot(normal, view));
    float4 r = roughness * float4(-1.0, -0.0275, -0.572, 0.022) +
               float4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * n_dot_v)) * r.x + r.y;
    float2 env = float2(-1.04, 1.04) * a004 + r.zw;
    if (ssr.a < 0.0) {
        reflected *= occlusion * (env.x * f0 + env.y * clamp(50.0 * f0.g, metallic, 1.0));
    } else {
        reflected *= occlusion;
        float4 faded = ssr * smoothstep(0.0, 1.0, 1.0 - saturate((roughness - 0.6) / 0.1));
        reflected = reflected * (1.0 - faded.a) + faded.rgb;
        reflected *= env.x * f0 + env.y * clamp(50.0 * f0.g, metallic, 1.0);
    }

    ambient_light *= base * (1.0 - metallic);
    diffuse_light *= base * ao_direct * (1.0 - metallic);
    specular_light *= ao_direct;
    subsurface_light = emitted + diffuse_light + ambient_light;
    return diffuse_light + specular_light + reflected + emitted + ambient_light;
}

#ifdef MOTION_VECTORS
struct PrepassOutput {
    float4 normal_roughness : SV_Target0;
    float4 motion : SV_Target1;
};
PrepassOutput fs_main(VertexOutput input, bool front : SV_IsFrontFace) {
#else
float4 fs_main(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target0 {
#endif
#ifdef GAME_SHADER
    uint flags = options.x;
    GameSurface game =
        game_surface(input.world, input.normal, input.tangent, input.binormal, input.uv,
                     input.uv2, input.color, float4(input.position.xyz, 1.0), front,
                     (flags & kSideCheck) != 0u && !front);
    float alpha = (flags & kHasAlpha) != 0u ? game.albedo.a : 1.0;
    if ((flags & kAlphaScissor) != 0u) {
        if (alpha < game.normal.w) {
            discard;
        }
        alpha = 1.0;
    }
    bool terrain = false;
    float3 base = game.albedo.rgb;
    float metallic = game.material.x;
    float roughness = game.material.y;
    float3 shape = (float3)0.0;
    float3 normal = game.normal.xyz;
    game_specular = game.material.z;
#else
    bool terrain = (options.w & kTerrain) != 0u;
    uint flags = options.x;
    float4 texel = float4(1.0, 1.0, 1.0, 1.0);
    float4 metallic_texel = float4(1.0, 1.0, 1.0, 1.0);
    float4 roughness_texel = float4(1.0, 1.0, 1.0, 1.0);
    float4 emission_texel = float4(1.0, 1.0, 1.0, 1.0);
    float4 mapped_texel = float4(1.0, 1.0, 1.0, 1.0);
    float4 ground_2 = float4(1.0, 1.0, 1.0, 1.0);
    float4 ground_3 = float4(1.0, 1.0, 1.0, 1.0);
    float4 normal_0 = float4(1.0, 1.0, 1.0, 1.0);
    float4 normal_1 = float4(1.0, 1.0, 1.0, 1.0);
    float4 normal_2 = float4(1.0, 1.0, 1.0, 1.0);
    float4 normal_3 = float4(1.0, 1.0, 1.0, 1.0);
#ifdef SLASH_GLSL
    bool virtual_ground = false;
#else
    bool virtual_ground = (options.w & kTerrainVirtual) != 0u;
#endif
    if (terrain) {
#ifdef SLASH_GLSL
#define FIRST_UV (input.uv * terrain_uv.x)
#else
        float2 first_uv = virtual_ground ? input.uv * terrain_uv.xy + terrain_uv.zw
                                         : input.uv * terrain_uv.x;
#define FIRST_UV first_uv
#endif
        texel = albedo_texture.Sample(albedo_sampler, input.uv);
        roughness_texel = roughness_texture.Sample(roughness_sampler, input.uv);
        emission_texel = emission_texture.Sample(emission_sampler, FIRST_UV);
        if (virtual_ground) {
            normal_0 = ground_normal_0.Sample(ground_normal_sampler_0, FIRST_UV);
        } else {
            uint terrain_flags = options.w;
            metallic_texel = metallic_texture.Sample(metallic_sampler, input.uv);
            mapped_texel = normal_texture.Sample(normal_sampler, input.uv * terrain_uv.y);
            ground_2 = ground_texture_2.Sample(ground_sampler_2, input.uv * terrain_uv.z);
            ground_3 = ground_texture_3.Sample(ground_sampler_3, input.uv * terrain_uv.w);
            if ((terrain_flags & kTerrainNormals) != 0u) {
                normal_0 = ground_normal_0.Sample(ground_normal_sampler_0, FIRST_UV);
            }
            if ((terrain_flags & (kTerrainNormals << 1u)) != 0u) {
                normal_1 =
                    ground_normal_1.Sample(ground_normal_sampler_1, input.uv * terrain_uv.y);
            }
            if ((terrain_flags & (kTerrainNormals << 2u)) != 0u) {
                normal_2 =
                    ground_normal_2.Sample(ground_normal_sampler_2, input.uv * terrain_uv.z);
            }
            if ((terrain_flags & (kTerrainNormals << 3u)) != 0u) {
                normal_3 =
                    ground_normal_3.Sample(ground_normal_sampler_3, input.uv * terrain_uv.w);
            }
        }
#undef FIRST_UV
    } else {
        if ((flags & kAlbedoTexture) != 0u) {
            texel = albedo_texture.Sample(albedo_sampler, input.uv);
        }
        if ((flags & kMetallicTexture) != 0u) {
            metallic_texel = metallic_texture.Sample(metallic_sampler, input.uv);
        }
        if ((flags & kRoughnessTexture) != 0u) {
            roughness_texel = roughness_texture.Sample(roughness_sampler, input.uv);
        }
        if ((flags & kEmissionTexture) != 0u) {
            emission_texel = emission_texture.Sample(emission_sampler, input.uv);
        }
        if ((flags & kNormalMap) != 0u) {
            mapped_texel = normal_texture.Sample(normal_sampler, input.uv);
        }
    }

    float4 color = albedo * texel;
    if ((flags & kVertexColorAlbedo) != 0u) {
        color *= input.color;
    }
    float alpha = (flags & kHasAlpha) != 0u ? color.a : 1.0;
    if ((flags & kAlphaScissor) != 0u) {
        float threshold = asfloat(options.y);
#ifndef NO_ALPHA_HASH
        if ((flags & kAlphaHash) != 0u) {
            threshold = alpha_hash_threshold(input.object, ddx(input.object), ddy(input.object),
                                             threshold);
        }
#endif
        if (alpha < threshold) {
            discard;
        }
        alpha = 1.0;
    }
    float3 base;
    float metallic;
    float roughness;
    float3 shape = (float3)0.0;
    float3 ground = (float3)0.0;
    if (terrain && virtual_ground) {
        float3 ground_rgb = (options.w & kTerrainAlbedoSrgb) != 0u
                                ? emission_texel.rgb
                                : srgb_to_linear(emission_texel.rgb);
        base = srgb_to_linear(albedo.rgb) * ground_rgb;
        metallic = surface.x;
        roughness = surface.y * emission_texel.a;
        ground = unpack_ground_normal(normal_0);
        shape = normalize(roughness_texel.xyz * 2.0 - 1.0);
    } else if (terrain) {
        uint terrain_flags = options.w;
        float4 normal_roughness[4] = {normal_0, normal_1, normal_2, normal_3};
        float4 albedo_bump[4] = {emission_texel, mapped_texel, ground_2, ground_3};
        float4 bumps = float4(albedo_bump[0].a, albedo_bump[1].a, albedo_bump[2].a,
                              albedo_bump[3].a);
        float4 weights = (terrain_flags & kTerrainDepthBlending) != 0u
                             ? depth_blended_weights(metallic_texel, bumps)
                             : metallic_texel;
        float sum = max(weights.x + weights.y + weights.z + weights.w, 1.0e-6);
        float3 blended = (float3)0.0;
        float rough = 0.0;
        [unroll] for (uint i = 0u; i < 4u; ++i) {
            float4 nr = (terrain_flags & (kTerrainNormals << i)) != 0u
                            ? normal_roughness[i]
                            : float4(0.5, 0.5, 1.0, 1.0);
            float share = weights[i] / sum;
            float3 layer_rgb = (terrain_flags & (kTerrainAlbedoSrgb << i)) != 0u
                                   ? albedo_bump[i].rgb
                                   : srgb_to_linear(albedo_bump[i].rgb);
            blended += layer_rgb * lerp((float3)1.0, texel.rgb, terrain_opacity[i]) * share;
            rough += nr.a * share;
            ground += unpack_ground_normal(nr) * share;
        }
        base = srgb_to_linear(albedo.rgb) * blended;
        metallic = surface.x;
        roughness = surface.y * rough;
        shape = normalize(roughness_texel.xyz * 2.0 - 1.0);
    } else {
        if ((flags & kAlbedoTextureSrgb) != 0u) {
            base = srgb_to_linear(albedo.rgb) * texel.rgb;
            if ((flags & kVertexColorAlbedo) != 0u) {
                base *= srgb_to_linear(input.color.rgb);
            }
        } else {
            base = srgb_to_linear(color.rgb);
        }
        metallic = surface.x * dot(metallic_texel, metallic_channel);
        roughness = surface.y * dot(roughness_texel, roughness_channel);
    }
    float3 normal = terrain ? frame_direction(input, normalize(float3(shape.x + ground.x, shape.y,
                                                                      shape.z + ground.z)))
                            : input.normal;
    if ((flags & kSideCheck) != 0u && !front) {
        normal = -normal;
    }
    if ((flags & kNormalMap) != 0u) {
        float3 mapped = mapped_texel.rgb;
        mapped.xy = mapped.xy * 2.0 - 1.0;
        mapped.z = sqrt(max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
        normal = normalize(lerp(
            normal, input.tangent * mapped.x + input.binormal * mapped.y + normal * mapped.z,
            surface.w));
    } else {
        normal = normalize(normal);
    }
#endif
#ifdef NORMAL_ROUGHNESS
    float3 view_normal =
        normalize(float3(dot(view_rows[0].xyz, normal), dot(view_rows[1].xyz, normal),
                         dot(view_rows[2].xyz, normal)));
    float4 normal_roughness = float4(view_normal * 0.5 + 0.5, roughness * (127.0 / 255.0));
#ifdef MOTION_VECTORS
    float2 position_uv = input.motion_clip.xy / input.motion_clip.w * 0.5;
    float2 previous_uv = input.previous_clip.xy / input.previous_clip.w * 0.5;
    float2 motion = previous_uv - position_uv;
    PrepassOutput output;
    output.normal_roughness = normal_roughness;
    output.motion = float4(motion.x, -motion.y, 0.0, 0.0);
    return output;
#else
    return normal_roughness;
#endif
#else
    float3 emitted = (float3)0.0;
#ifdef GAME_SHADER
    if ((flags & kUnshaded) == 0u) {
        emitted = game.emission.rgb;
    }
#else
    if ((flags & kUnshaded) == 0u) {
        if ((flags & kEmissionTextureSrgb) != 0u) {
)hlsl",
R"hlsl(            emitted = srgb_to_linear(emission.rgb);
            if ((flags & kEmissionTexture) != 0u) {
                emitted += emission_texel.rgb;
            }
            emitted *= emission.w;
        } else {
            emitted = emission.rgb;
            if ((flags & kEmissionTexture) != 0u) {
                emitted += emission_texel.rgb;
            }
            emitted = srgb_to_linear(emitted) * emission.w;
        }
    }
#endif
    float3 geometry = terrain ? frame_direction(input, shape) : normalize(input.normal);
#ifdef GAME_SHADER
    float ao = game.material.w;
    float ao_light_affect = game.emission.w;
#else
    float ao = 1.0;
    float ao_light_affect = 0.0;
#endif
    float4 ssr = float4(0.0, 0.0, 0.0, -1.0);
    RayShadows rays;
    rays.on = false;
    rays.low = float4(1.0, 1.0, 1.0, 1.0);
    rays.high = float4(1.0, 1.0, 1.0, 1.0);
#ifdef CLUSTERED
    if (decal_info.x > 0.0) {
        bool flipped = (flags & kSideCheck) != 0u && !front;
        apply_decals(input, flipped ? -geometry : geometry, base, normal, ao, roughness, metallic,
                     emitted);
    }
    bool opaque = (flags & kHasAlpha) == 0u || (flags & kAlphaScissor) != 0u;
    if (ssao.x != 0.0 && opaque) {
        ao = min(ao, screen_texture.Load(int4((int2)input.position.xy, 0, 0)).r);
        ao_light_affect = lerp(ao_light_affect, max(ao_light_affect, ssao.y), ssao.z);
    }
    if (ssao.w != 0.0 && opaque) {
        ssr = screen_texture.Load(int4((int2)input.position.xy, 1, 0));
    }
    if (screen.z != 0.0 && opaque) {
        rays.on = true;
        rays.low = screen_texture.Load(int4((int2)input.position.xy, 2, 0));
        rays.high = screen_texture.Load(int4((int2)input.position.xy, 3, 0));
    }
#endif
    float ao_direct = lerp(1.0, ao, ao_light_affect);
    float3 lit = base;
    if ((flags & kUnshaded) == 0u) {
        lit = lit_color(input, base, normal, geometry, metallic, roughness, emitted, ao,
                        ao_direct, ssr, rays);
    }
#ifdef GAME_LIGHT
    if ((flags & kHasAlpha) != 0u && (flags & kAlphaScissor) == 0u) {
        alpha = ALPHA;
    }
#endif
#ifdef SUBSURFACE
    return float4(finish(subsurface_light, 1.0, input.world, input.position.xy).rgb,
                  sss_params.x);
#else
    return finish(lit, alpha, input.world, input.position.xy);
#endif
#endif
}
)hlsl"};

}
// clang-format on
