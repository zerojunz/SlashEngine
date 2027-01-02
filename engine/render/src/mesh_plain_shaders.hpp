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
    vec4 _313 = vec4(input_position, 1.0) * spvWorkaroundRowMajor(_36.model);
    v_world = _313.xyz;
    v_normal = normalize(input_normal * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_tangent = normalize(input_tangent.xyz * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_binormal = normalize(normalize(cross(input_normal, input_tangent.xyz) * input_tangent.w) * mat3(spvWorkaroundRowMajor(_36.normal_model)[0].xyz, spvWorkaroundRowMajor(_36.normal_model)[1].xyz, spvWorkaroundRowMajor(_36.normal_model)[2].xyz));
    v_uv = (input_uv * _36.uv1.xy) + _36.uv1.zw;
    v_color = input_color;
    v_uv2 = (input_uv2 * _36.lightmap_uv.zw) + _36.lightmap_uv.xy;
    gl_Position = _313 * spvWorkaroundRowMajor(_50.view_projection);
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

const vec2 _1507[13] = vec2[](vec2(0.0), vec2(2.0, 0.0), vec2(-2.0, 0.0), vec2(0.0, 2.0), vec2(0.0, -2.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0), vec2(1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0));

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

float _9066;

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
} _572;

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
    highp vec4 look;
    highp vec4 look_detail;
} _723;

layout(std140) uniform Shadows
{
    highp vec4 camera_z;
    highp vec4 filters;
    layout(row_major) DirectionalShadow directional_shadows[4];
    layout(row_major) PositionalShadow positional_shadows[16];
    highp vec4 virtual_shadow;
    uvec4 virtual_mask[8];
    uvec4 virtual_first[4];
} _1600;

uniform highp sampler2DShadow positional_atlas;
uniform highp sampler2DShadow directional_atlas;
uniform highp sampler2D ground_normal_3;
uniform highp samplerCube radiance_map;
uniform highp sampler2D albedo_texture;
uniform highp sampler2D metallic_texture;
uniform highp sampler2D roughness_texture;
uniform highp sampler2D emission_texture;
uniform highp sampler2D normal_texture;
uniform highp sampler2D ground_texture_2;
uniform highp sampler2D ground_texture_3;
uniform highp sampler2D ground_normal_0;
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
    bool _4354 = (_723.options.w & 1u) != 0u;
    highp vec4 _4358 = texture(albedo_texture, v_uv);
    highp vec4 _4362 = texture(metallic_texture, v_uv);
    highp vec4 _4366 = texture(roughness_texture, v_uv);
    highp vec2 _4373 = v_uv * _723.terrain_uv.x;
    bvec2 _4376 = bvec2(_4354);
    highp vec4 _4378 = texture(emission_texture, vec2(_4376.x ? _4373.x : v_uv.x, _4376.y ? _4373.y : v_uv.y));
    highp vec2 _4385 = v_uv * _723.terrain_uv.y;
    bvec2 _4388 = bvec2(_4354);
    highp vec4 _4390 = texture(normal_texture, vec2(_4388.x ? _4385.x : v_uv.x, _4388.y ? _4385.y : v_uv.y));
    highp vec4 _4397 = texture(ground_texture_2, v_uv * _723.terrain_uv.z);
    highp vec2 _4404 = v_uv * _723.terrain_uv.w;
    bvec2 _4407 = bvec2(_4354);
    highp vec4 _4409 = texture(ground_texture_3, vec2(_4407.x ? _4404.x : v_uv.x, _4407.y ? _4404.y : v_uv.y));
    highp vec2 _4416 = v_uv * _723.terrain_uv.x;
    bvec2 _4419 = bvec2(_4354);
    highp vec4 _4421 = texture(ground_normal_0, vec2(_4419.x ? _4416.x : v_uv.x, _4419.y ? _4416.y : v_uv.y));
    highp vec4 _4260 = _4421;
    highp vec2 _4428 = v_uv * _723.terrain_uv.y;
    highp vec2 _4433 = v_uv * _723.look_detail.y;
    bvec2 _4434 = bvec2(_4354);
    highp vec4 _4436 = texture(ground_normal_1, vec2(_4434.x ? _4428.x : _4433.x, _4434.y ? _4428.y : _4433.y));
    highp vec4 _4443 = texture(ground_normal_2, v_uv * _723.terrain_uv.z);
    highp vec4 _4450 = texture(ground_normal_3, v_uv * _723.terrain_uv.w);
    highp vec4 _4265 = _723.albedo * _4358;
    if ((_723.options.x & 2u) != 0u)
    {
        _4265 *= v_color;
    }
    highp float _4471 = ((_723.options.x & 64u) != 0u) ? _4265.w : 1.0;
    highp float _8811;
    if ((_723.options.x & 4u) != 0u)
    {
        if (_4471 < uintBitsToFloat(_723.options.y))
        {
            discard;
        }
        _8811 = 1.0;
    }
    else
    {
        _8811 = _4471;
    }
    highp vec3 _4268 = vec3(0.0);
    highp vec3 _4269 = vec3(0.0);
    highp vec3 _8716;
    highp float _8735;
    highp float _8746;
    if (_4354)
    {
        highp vec4 _4278[4] = vec4[](_4421, _4436, _4443, _4450);
        highp vec4 _4279[4] = vec4[](_4378, _4390, _4397, _4409);
        highp vec4 _5102 = (vec4(_4279[0].w, _4279[1].w, _4279[2].w, _4279[3].w) + _4362) * smoothstep(vec4(0.0), vec4(0.0500000007450580596923828125), _4362);
        highp vec4 _5092 = _5102;
        highp vec4 _5093 = _5102 + vec4(0.20000000298023223876953125);
        _5093.x -= max(_5092.y, max(_5092.z, _5092.w));
        _5093.y -= max(_5092.x, max(_5092.z, _5092.w));
        _5093.z -= max(_5092.y, max(_5092.x, _5092.w));
        _5093.w -= max(_5092.y, max(_5092.z, _5092.x));
        highp vec4 _5158 = clamp(_5093, vec4(0.0), vec4(1.0));
        bvec4 _4552 = bvec4((_723.options.w & 2u) != 0u);
        highp vec4 _4281 = vec4(_4552.x ? _5158.x : _4362.x, _4552.y ? _5158.y : _4362.y, _4552.z ? _5158.z : _4362.z, _4552.w ? _5158.w : _4362.w);
        highp float _4565 = max(((_4281.x + _4281.y) + _4281.z) + _4281.w, 9.9999999747524270787835121154785e-07);
        bvec4 _4579 = bvec4((_723.options.w & 16u) != 0u);
        highp vec4 _4580 = vec4(_4579.x ? _4278[0u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _4579.y ? _4278[0u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _4579.z ? _4278[0u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _4579.w ? _4278[0u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        highp vec4 _4288 = _4580;
        highp float _4585 = _4281.x / _4565;
        highp vec3 _5170 = _4279[0u].xyz * ((_4279[0u].xyz * ((_4279[0u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _4600 = bvec3((_723.options.w & 256u) != 0u);
        highp float _4616 = _4288.w;
        highp vec3 _5171 = (_4580.xzy * 2.0) - vec3(1.0);
        _5171.z = -_5171.z;
        _4269 += (_5171 * _4585);
        bvec4 _9327 = bvec4((_723.options.w & 32u) != 0u);
        highp vec4 _9328 = vec4(_9327.x ? _4278[1u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _9327.y ? _4278[1u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _9327.z ? _4278[1u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _9327.w ? _4278[1u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _4288 = _9328;
        highp float _9331 = _4281.y / _4565;
        highp vec3 _9347 = _4279[1u].xyz * ((_4279[1u].xyz * ((_4279[1u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _9348 = bvec3((_723.options.w & 512u) != 0u);
        highp float _9359 = _4288.w;
        _5171 = (_9328.xzy * 2.0) - vec3(1.0);
        _5171.z = -_5171.z;
        _4269 += (_5171 * _9331);
        bvec4 _9388 = bvec4((_723.options.w & 64u) != 0u);
        highp vec4 _9389 = vec4(_9388.x ? _4278[2u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _9388.y ? _4278[2u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _9388.z ? _4278[2u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _9388.w ? _4278[2u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _4288 = _9389;
        highp float _9392 = _4281.z / _4565;
        highp vec3 _9408 = _4279[2u].xyz * ((_4279[2u].xyz * ((_4279[2u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _9409 = bvec3((_723.options.w & 1024u) != 0u);
        highp float _9420 = _4288.w;
        _5171 = (_9389.xzy * 2.0) - vec3(1.0);
        _5171.z = -_5171.z;
        _4269 += (_5171 * _9392);
        bvec4 _9449 = bvec4((_723.options.w & 128u) != 0u);
        highp vec4 _9450 = vec4(_9449.x ? _4278[3u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _9449.y ? _4278[3u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _9449.z ? _4278[3u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _9449.w ? _4278[3u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _4288 = _9450;
        highp float _9453 = _4281.w / _4565;
        highp vec3 _9469 = _4279[3u].xyz * ((_4279[3u].xyz * ((_4279[3u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _9470 = bvec3((_723.options.w & 2048u) != 0u);
        _5171 = (_9450.xzy * 2.0) - vec3(1.0);
        _5171.z = -_5171.z;
        _4269 += (_5171 * _9453);
        _4268 = normalize((_4366.xyz * 2.0) - vec3(1.0));
        _8746 = _723.surface.y * ((((_4616 * _4585) + (_9359 * _9331)) + (_9420 * _9392)) + (_4288.w * _9453));
        _8735 = _723.surface.x;
        _8716 = (_723.albedo.xyz * ((_723.albedo.xyz * ((_723.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * (((((vec3(_4600.x ? _4279[0u].xyz.x : _5170.x, _4600.y ? _4279[0u].xyz.y : _5170.y, _4600.z ? _4279[0u].xyz.z : _5170.z) * mix(vec3(1.0), _4358.xyz, vec3(_723.terrain_opacity.x))) * _4585) + ((vec3(_9348.x ? _4279[1u].xyz.x : _9347.x, _9348.y ? _4279[1u].xyz.y : _9347.y, _9348.z ? _4279[1u].xyz.z : _9347.z) * mix(vec3(1.0), _4358.xyz, vec3(_723.terrain_opacity.y))) * _9331)) + ((vec3(_9409.x ? _4279[2u].xyz.x : _9408.x, _9409.y ? _4279[2u].xyz.y : _9408.y, _9409.z ? _4279[2u].xyz.z : _9408.z) * mix(vec3(1.0), _4358.xyz, vec3(_723.terrain_opacity.z))) * _9392)) + ((vec3(_9470.x ? _4279[3u].xyz.x : _9469.x, _9470.y ? _4279[3u].xyz.y : _9469.y, _9470.z ? _4279[3u].xyz.z : _9469.z) * mix(vec3(1.0), _4358.xyz, vec3(_723.terrain_opacity.w))) * _9453));
    }
    else
    {
        highp vec3 _8717;
        if ((_723.options.x & 2048u) != 0u)
        {
            highp vec3 _4660 = (_723.albedo.xyz * ((_723.albedo.xyz * ((_723.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _4358.xyz;
            highp vec3 _8718;
            if ((_723.options.x & 2u) != 0u)
            {
                _8718 = _4660 * (v_color.xyz * ((v_color.xyz * ((v_color.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125)));
            }
            else
            {
                _8718 = _4660;
            }
            _8717 = _8718;
        }
        else
        {
            _8717 = _4265.xyz * ((_4265.xyz * ((_4265.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        }
        _8746 = _723.surface.y * dot(_4366, _723.roughness_channel);
        _8735 = _723.surface.x * dot(_4362, _723.metallic_channel);
        _8716 = _8717;
    }
    highp vec3 _4299 = normalize(vec3(_4268.x + _4269.x, _4268.y, _4268.z + _4269.z));
    highp vec3 _5251 = normalize(((v_tangent * _4299.x) + (v_normal * _4299.y)) - (v_binormal * _4299.z));
    bvec3 _4712 = bvec3(_4354);
    highp vec3 _4713 = vec3(_4712.x ? _5251.x : v_normal.x, _4712.y ? _5251.y : v_normal.y, _4712.z ? _5251.z : v_normal.z);
    highp vec3 _8704;
    if (((_723.options.x & 32u) != 0u) && (!gl_FrontFacing))
    {
        _8704 = -_4713;
    }
    else
    {
        _8704 = _4713;
    }
)glsl",
R"glsl(    bool _4733 = ((!_4354) && (_723.look.x > 0.5)) && (_723.look.x < 1.5);
    highp float _8702;
    if ((_4733 && ((_723.options.x & 262144u) != 0u)) && (_723.look_detail.x > 0.0))
    {
        highp float _4753 = max(_723.look_detail.z, 9.9999997473787516355514526367188e-05);
        _8702 = _723.look_detail.x * (1.0 - clamp((length(_572.camera.xyz - v_world) - _4753) / _4753, 0.0, 1.0));
    }
    else
    {
        _8702 = 0.0;
    }
    highp vec3 _8724;
    if (_8702 > 0.0)
    {
        highp vec3 _8706;
        if ((_723.options.x & 16u) != 0u)
        {
            highp vec3 _4306 = _4390.xyz;
            highp vec2 _4779 = (_4390.xy * 2.0) - vec2(1.0);
            _4306.x = _4779.x;
            _4306.y = _4779.y;
            _4306.z = sqrt(max(0.0, 1.0 - dot(_4306.xy, _4306.xy)));
            _8706 = normalize(mix(vec3(0.0, 0.0, 1.0), _4306, vec3(_723.surface.w)));
        }
        else
        {
            _8706 = vec3(0.0, 0.0, 1.0);
        }
        highp vec3 _4307 = _4436.xyz;
        highp vec2 _4807 = (_4436.xy * 2.0) - vec2(1.0);
        _4307.x = _4807.x;
        _4307.y = _4807.y;
        _4307.z = sqrt(max(0.0, 1.0 - dot(_4307.xy, _4307.xy)));
        highp vec3 _4833 = _8706 + vec3(0.0, 0.0, 1.0);
        highp vec3 _4309 = _4833;
        highp vec3 _4835 = normalize(vec3(_4307.xy * _8702, max(_4307.z, 9.9999997473787516355514526367188e-05))) * vec3(-1.0, -1.0, 1.0);
        highp vec3 _4311 = normalize((_4833 * dot(_4833, _4835)) - (_4835 * _4309.z));
        _8724 = normalize(((v_tangent * _4311.x) + (v_binormal * _4311.y)) + (normalize(_8704) * _4311.z));
    }
    else
    {
        highp vec3 _8725;
        if ((_723.options.x & 16u) != 0u)
        {
            highp vec3 _4313 = _4390.xyz;
            highp vec2 _4877 = (_4390.xy * 2.0) - vec2(1.0);
            _4313.x = _4877.x;
            _4313.y = _4877.y;
            _4313.z = sqrt(max(0.0, 1.0 - dot(_4313.xy, _4313.xy)));
            _8725 = normalize(mix(_8704, ((v_tangent * _4313.x) + (v_binormal * _4313.y)) + (_8704 * _4313.z), vec3(_723.surface.w)));
        }
        else
        {
            _8725 = normalize(_8704);
        }
        _8724 = _8725;
    }
    highp vec3 _8751;
    if ((_723.options.x & 1u) == 0u)
    {
        highp vec3 _8752;
        if ((_723.options.x & 4096u) != 0u)
        {
            highp vec3 _5263 = _723.emission.xyz * ((_723.emission.xyz * ((_723.emission.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
            highp vec3 _8709;
            if ((_723.options.x & 8u) != 0u)
            {
                _8709 = _5263 + _4378.xyz;
            }
            else
            {
                _8709 = _5263;
            }
            _8752 = _8709 * _723.emission.w;
        }
        else
        {
            highp vec3 _8708;
            if ((_723.options.x & 8u) != 0u)
            {
                _8708 = _723.emission.xyz + _4378.xyz;
            }
            else
            {
                _8708 = _723.emission.xyz;
            }
            _8752 = (_8708 * ((_8708 * ((_8708 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _723.emission.w;
        }
        _8751 = _8752;
    }
    else
    {
        _8751 = vec3(0.0);
    }
    highp vec3 _4319 = _4268;
    highp vec3 _5295 = normalize(((v_tangent * _4319.x) + (v_normal * _4319.y)) - (v_binormal * _4319.z));
    highp vec3 _4969 = normalize(v_normal);
    bvec3 _4970 = bvec3(_4354);
    highp vec3 _4971 = vec3(_4970.x ? _5295.x : _4969.x, _4970.y ? _5295.y : _4969.y, _4970.z ? _5295.z : _4969.z);
    highp float _4994 = _4733 ? (1.0 - (_723.look.w * (1.0 - ((_4733 && ((_723.options.x & 131072u) != 0u)) ? _4260.x : 1.0)))) : 1.0;
    highp vec3 _8803;
    if ((_723.options.x & 1u) == 0u)
    {
        bool _5388 = (_723.options.x & 256u) != 0u;
        bool _5392 = (_723.options.x & 512u) != 0u;
        highp vec3 _5401 = normalize(_572.camera.xyz - v_world);
        highp vec3 _5413 = mix(vec3(_4733 ? 0.0280000008642673492431640625 : ((0.1599999964237213134765625 * _723.surface.z) * _723.surface.z)), _8716, vec3(_8735));
        bool _5882 = _723.sss_params.x < 0.0;
        highp vec4 _5896 = vec4(_723.sss_transmittance.xyz, _723.sss_transmittance.w * abs(_723.sss_params.x));
        highp vec3 _8753;
        highp vec3 _8755;
        if (_723.voxel_gi.w != 0.0)
        {
            highp vec3 _5920 = normalize(v_tangent);
            highp vec3 _5923 = normalize(v_binormal);
            highp vec3 _8754;
            highp vec3 _8756;
            if (_723.voxel_gi.w > 0.00999999977648258209228515625)
            {
                highp vec2 _5855 = vec2(1.0, 0.0039215688593685626983642578125);
                _8756 = normalize((_5920 * _5855.x) + (_5923 * _5855.y));
                _8754 = normalize((_5920 * (-_5855.y)) + (_5923 * _5855.x));
            }
            else
            {
                _8756 = _5920;
                _8754 = _5923;
            }
            _8755 = _8756;
            _8753 = _8754;
        }
        else
        {
            _8755 = vec3(0.0);
            _8753 = vec3(0.0);
        }
        uint _5422 = uint(_572.camera.w);
        highp vec3 _8787;
        highp vec3 _8798;
        _8798 = vec3(0.0);
        _8787 = vec3(0.0);
        highp vec3 _9095;
        highp vec3 _9096;
        highp float _9282;
        highp float _9056;
        for (uint _8757 = 0u; _8757 < _5422; _9056 = _9282, _8798 = _9096, _8787 = _9095, _8757++)
        {
            highp vec4 _8584 = _572.lights[_8757].position;
            highp vec4 _8585 = _572.lights[_8757].direction;
            highp vec4 _8586 = _572.lights[_8757].color;
            highp vec4 _8587 = _572.lights[_8757].params;
            highp vec4 _8588 = _572.lights[_8757].shadow;
            do
            {
                if ((uint(_8587.w) & _723.options.z) == 0u)
                {
                    _9282 = _9056;
                    _9096 = _8798;
                    _9095 = _8787;
                    break;
                }
                if (((uint(_8588.y) & 1u) != 0u) && ((_723.options.x & 256u) != 0u))
                {
                    _9282 = _9056;
                    _9096 = _8798;
                    _9095 = _8787;
                    break;
                }
                bool _6027 = _8585.w == 0.0;
                highp vec3 _6032 = _572.lights[_8757].position.xyz - v_world;
                highp vec3 _6037 = normalize(_572.lights[_8757].direction.xyz);
                highp vec3 _6039 = normalize(_6032);
                bvec3 _6040 = bvec3(_6027);
                highp vec3 _6041 = vec3(_6040.x ? _6037.x : _6039.x, _6040.y ? _6037.y : _6039.y, _6040.z ? _6037.z : _6039.z);
                highp float _8849;
                if (!_6027)
                {
                    highp float _6046 = length(_6032);
                    highp float _6130 = _6046 * _8584.w;
                    highp float _6133 = _6130 * _6130;
                    highp float _6139 = max(1.0 - (_6133 * _6133), 0.0);
                    highp float _6149 = (_6139 * _6139) * pow(max(_6046, 9.9999997473787516355514526367188e-05), -_8587.x);
                    highp float _8850;
                    if (_8585.w == 2.0)
                    {
                        _8850 = _6149 * (1.0 - pow(max(9.9999997473787516355514526367188e-05, (1.0 - max(dot(-normalize(_6032), _572.lights[_8757].direction.xyz), _8587.y)) / (1.0 - _8587.y)), _8587.z));
                    }
                    else
                    {
                        _8850 = _6149;
                    }
                    _8849 = _8850;
                }
                else
                {
                    _8849 = 1.0;
                }
                highp float _6085 = _723.lightmap.z * _8849;
                highp float _8903;
                highp float _9291;
                if ((_8588.w >= 0.0) && (_8588.x >= 0.0))
                {
                    uint _6098 = uint(_8588.x);
                    highp float _8889;
                    highp float _9052;
                    do
                    {
                        uint _8857;
                        highp float _8868;
                        highp float _8879;
                        uint _8979;
                        highp vec3 _8989;
                        uint _8999;
                        highp vec3 _9008;
                        highp float _9025;
                        if (_6027)
                        {
                            highp float _6213 = dot(v_world, _1600.camera_z.xyz) + _1600.camera_z.w;
                            highp vec4 _6163 = _1600.directional_shadows[_6098].splits;
                            uint _6228 = uint(_1600.directional_shadows[_6098].params.w);
                            highp float _6230 = -_6213;
                            uint _8858;
                            highp float _8869;
                            uint _9000;
                            if (_6228 > 1u)
                            {
                                uint _8859;
                                highp float _8870;
                                uint _9001;
                                if (!(_6230 < _6163[_6228 - 1u]))
                                {
                                    _9001 = 0u;
                                    _8870 = 0.0;
                                    _8859 = 0u;
                                }
                                else
                                {
                                    uint _8853;
                                    _8853 = 0u;
                                    uint _6260;
                                    for (; ((_8853 + 1u) < _6228) && (!(_6230 < _6163[_8853])); _8853 = _6260)
                                    {
                                        _6260 = _8853 + uint(1);
                                    }
                                    uint _8860;
                                    highp float _8871;
                                    if ((_1600.directional_shadows[_6098].options.x != 0.0) && ((_8853 + 1u) < _6228))
                                    {
                                        highp float _6279 = (_8853 == 0u) ? 0.0 : _6163[_8853 - 1u];
                                        highp float _8854;
                                        do
                                        {
                                            if (_6279 == _6163[_8853])
                                            {
                                                _8854 = (_6230 < _6279) ? 0.0 : 1.0;
                                                break;
                                            }
                                            highp float _6517 = clamp((_6230 - _6279) / (_6163[_8853] - _6279), 0.0, 1.0);
                                            _8854 = (_6517 * _6517) * (3.0 - (2.0 * _6517));
                                            break;
                                        } while(false);
                                        _8871 = _8854;
                                        _8860 = 2u;
                                    }
                                    else
                                    {
                                        _8871 = 0.0;
                                        _8860 = 1u;
                                    }
                                    _9001 = _8853;
                                    _8870 = _8871;
                                    _8859 = _8860;
                                }
                                _9000 = _9001;
                                _8869 = _8870;
                                _8858 = _8859;
                            }
                            else
                            {
                                _9000 = 0u;
)glsl",
R"glsl(                                _8869 = 0.0;
                                _8858 = 1u;
                            }
                            _9025 = _1600.filters.x;
                            _9008 = _4971 * (1.0 - max(0.0, -dot(_6041, _4971)));
                            _8999 = _9000;
                            _8989 = v_world;
                            _8979 = 0u;
                            _8879 = _6213;
                            _8868 = _8869;
                            _8857 = _8858;
                        }
                        else
                        {
                            highp vec4 _6170 = _1600.positional_shadows[_6098].params;
                            highp vec3 _6298 = _1600.positional_shadows[_6098].position.xyz - v_world;
                            highp float _6300 = length(_6298);
                            highp vec3 _6318 = v_world + (_4971 * (((1.0 - abs(dot(_4971, _6298 / vec3(_6300)))) * _6170.x) * _6300));
                            uint _8985;
                            if (_6170.w > 1.5)
                            {
                                highp vec3 _6332 = (vec4(_6318, 1.0) * spvWorkaroundRowMajor(_1600.positional_shadows[_6098].light)).xyz;
                                highp vec3 _6174 = _6332;
                                highp vec3 _6175 = abs(_6332);
                                uint _8986;
                                if ((_6175.x >= _6175.y) && (_6175.x >= _6175.z))
                                {
                                    _8986 = (_6174.x > 0.0) ? 0u : 1u;
                                }
                                else
                                {
                                    uint _8987;
                                    if (_6175.y >= _6175.z)
                                    {
                                        _8987 = (_6174.y < 0.0) ? 2u : 3u;
                                    }
                                    else
                                    {
                                        _8987 = (_6174.z > 0.0) ? 4u : 5u;
                                    }
                                    _8986 = _8987;
                                }
                                _8985 = _8986;
                            }
                            else
                            {
                                _8985 = 0u;
                            }
                            _9025 = _1600.filters.y;
                            _9008 = vec3(0.0);
                            _8999 = 0u;
                            _8989 = _6318;
                            _8979 = _8985;
                            _8879 = 0.0;
                            _8868 = 0.0;
                            _8857 = 1u;
                        }
                        highp float _8865;
                        highp float _8866;
                        _9052 = _9056;
                        _8866 = 1.0;
                        _8865 = 1.0;
                        highp float _9048;
                        highp float _9179;
                        highp float _9187;
                        for (uint _8855 = 0u; _8855 < _8857; _9052 = _9048, _8866 = _9187, _8865 = _9179, _8855++)
                        {
                            highp vec3 _9017;
                            highp mat4 _9018;
                            highp float _9022;
                            highp vec4 _9036;
                            if (_6027)
                            {
                                uint _6392 = _8999 + _8855;
                                _9036 = vec4(-2.0, -2.0, 3.0, 3.0);
                                _9022 = _1600.directional_shadows[_6098].options.y;
                                _9018 = spvWorkaroundRowMajor(_1600.directional_shadows[_6098].matrices[_6392]);
                                _9017 = v_world + (_9008 * _1600.directional_shadows[_6098].normal_bias[_6392]);
                            }
                            else
                            {
                                _9036 = _1600.positional_shadows[_6098].rects[_8979];
                                _9022 = _1600.positional_shadows[_6098].params.z;
                                _9018 = spvWorkaroundRowMajor(_1600.positional_shadows[_6098].faces[_8979]);
                                _9017 = _8989;
                            }
                            highp vec4 _6428 = vec4(_9017, 1.0) * _9018;
                            highp vec4 _6186 = _6428;
                            highp vec2 _6434 = _6428.xy / vec2(_6186.w);
                            highp float _6440 = clamp(_6186.z / _6186.w, 0.0, 1.0);
                            bool _6443 = !_6027;
                            do
                            {
                                uint _6545 = (_9025 > 12.0) ? 13u : ((_9025 > 4.0) ? 5u : 1u);
                                uint _9037;
                                highp float _9040;
                                _9040 = 0.0;
                                _9037 = 0u;
                                highp float _6577;
                                bool _9043;
                                highp float _9047;
                                highp float _9049;
                                for (;;)
                                {
                                    if (_9037 < _6545)
                                    {
                                        highp vec2 _6572 = clamp(_6434 + (_1507[((_6545 == 5u) && (_9037 > 0u)) ? (_9037 + 4u) : _9037] * _9022), _9036.xy, _9036.zw);
                                        highp float _9038;
                                        do
                                        {
                                            if (_6443)
                                            {
                                                _9038 = textureLod(positional_atlas, vec3(vec3(_6572, _6440).xy, _6440), 0.0);
                                                break;
                                            }
                                            _9038 = textureLod(directional_atlas, vec3(vec3(_6572, _6440).xy, _6440), 0.0);
                                            break;
                                        } while(false);
                                        _6577 = _9040 + _9038;
                                        if ((_6545 == 13u) && (_9037 == 4u))
                                        {
                                            if (_6577 <= 9.9999999747524270787835121154785e-07)
                                            {
                                                _9049 = 0.0;
                                                _9047 = _6577;
                                                _9043 = true;
                                                break;
                                            }
                                            if (_6577 >= 4.99999904632568359375)
                                            {
                                                _9049 = 1.0;
                                                _9047 = _6577;
                                                _9043 = true;
                                                break;
                                            }
                                        }
                                        _9040 = _6577;
                                        _9037++;
                                        continue;
                                    }
                                    else
                                    {
                                        _9049 = _9052;
                                        _9047 = _9040;
                                        _9043 = false;
                                        break;
                                    }
                                }
                                if (_9043)
                                {
                                    _9048 = _9049;
                                    break;
                                }
                                _9048 = (_6545 == 13u) ? (_9047 * 0.076923079788684844970703125) : ((_6545 == 5u) ? (_9047 * 0.20000000298023223876953125) : _9047);
                                break;
                            } while(false);
                            if (_8855 == 0u)
                            {
                                _9187 = _8866;
                                _9179 = _9048;
                            }
                            else
                            {
                                _9187 = _9048;
                                _9179 = _8865;
                            }
                        }
                        if (!_6027)
                        {
                            _8889 = mix(1.0, _8865, _1600.positional_shadows[_6098].params.y);
                            break;
                        }
                        highp float _8876;
                        if (_8857 == 2u)
                        {
                            _8876 = mix(_8865, _8866, _8868);
                        }
                        else
                        {
                            _8876 = _8865;
                        }
                        highp vec4 _6194 = _1600.directional_shadows[_6098].params;
                        highp float _8888;
                        do
                        {
                            if (_6194.x == _6194.y)
                            {
                                _8888 = (_8879 < _6194.x) ? 0.0 : 1.0;
                                break;
                            }
                            highp float _6660 = clamp((_8879 - _6194.x) / (_6194.y - _6194.x), 0.0, 1.0);
                            _8888 = (_6660 * _6660) * (3.0 - (2.0 * _6660));
                            break;
                        } while(false);
                        _8889 = mix(1.0, mix(_8876, 1.0, _8888), _6194.z);
                        break;
                    } while(false);
                    _9291 = _9052;
                    _8903 = _8849 * _8889;
                }
                else
                {
                    _9291 = _9056;
                    _8903 = _8849;
                }
                highp vec3 _5987 = _5413;
                highp vec4 _8494 = _5896;
                highp float _6749 = min(dot(_8724, _6041), 1.0);
                highp float _6751 = max(_6749, 0.0);
                highp float _6755 = max(dot(_8724, _5401), 9.9999997473787516355514526367188e-05);
                highp vec3 _8952;
                if (false)
                {
                    highp float _6764 = (8.25 / _723.sss_params.y) * abs(_723.sss_params.y);
                    highp float _6768 = (-_6764) * _6764;
                    highp vec3 _8950;
                    if (_5882)
                    {
                        _8950 = (((((vec3(0.23299999535083770751953125, 0.4550000131130218505859375, 0.648999989032745361328125) * exp(_6768 * 156.25)) + (vec3(0.100000001490116119384765625, 0.3359999954700469970703125, 0.3440000116825103759765625) * exp(_6768 * 20.6611576080322265625))) + (vec3(0.1180000007152557373046875, 0.19799999892711639404296875, 0.0) * exp(_6768 * 5.3475933074951171875))) + (vec3(0.112999998033046722412109375, 0.007000000216066837310791015625, 0.007000000216066837310791015625) * exp(_6768 * 1.763668537139892578125))) + (vec3(0.3580000102519989013671875, 0.0040000001899898052215576171875, 0.0) * exp(_6768 * 0.50251257419586181640625))) + (vec3(0.078000001609325408935546875, 0.0, 0.0) * exp(_6768 * 0.13495276868343353271484375));
                    }
                    else
                    {
                        _8950 = _5896.xyz * exp(_6768);
                    }
)glsl",
R"glsl(                    _8952 = _8787 + ((((_8950 * _8494.w) * _572.lights[_8757].color.xyz) * clamp(_723.sss_params.z - _6749, 0.0, 1.0)) * 0.3183098733425140380859375);
                }
                else
                {
                    _8952 = _8787;
                }
                highp vec3 _8957;
                if (_6085 > 0.0)
                {
                    _8957 = _8952 + ((mix(vec3(1.0), _8716, vec3(_723.lightmap.w)) * (pow(max(9.9999997473787516355514526367188e-05, 1.0 - _6755), max(0.0, (1.0 - _8746) * 16.0)) * _6085)) * _572.lights[_8757].color.xyz);
                }
                else
                {
                    _8957 = _8952;
                }
                highp vec3 _6856 = normalize(_5401 + _6041);
                highp float _6860 = clamp(dot(_8724, _6856), 0.0, 1.0);
                highp float _6864 = clamp(dot(_6041, _6856), 0.0, 1.0);
                highp vec3 _8962;
                if ((!_4733) && (_723.voxel_gi.y > 0.0))
                {
                    highp float _6877 = clamp(dot(_4971, _6856), 0.0, 1.0);
                    highp float _6880 = mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, _723.voxel_gi.z);
                    highp float _7121 = _6877 * _6880;
                    highp float _7131 = _6880 / ((1.0 - (_6877 * _6877)) + (_7121 * _7121));
                    highp float _7141 = 1.0 - _6864;
                    highp float _7144 = _7141 * _7141;
                    _8962 = _8798 + (((_572.lights[_8757].color.xyz * ((((_723.voxel_gi.y * (0.25 / ((_6864 * _6864) + 9.9999997473787516355514526367188e-05))) * mix(0.039999999105930328369140625, 1.0, (_7144 * _7144) * _7141)) * ((_7131 * _7131) * 0.3183098733425140380859375)) * _6751)) * _8903) * _8586.w);
                }
                else
                {
                    _8962 = _8798;
                }
                highp vec3 _8972;
                if (_8735 < 1.0)
                {
                    highp float _6920 = (((2.0 * _6864) * _6864) * _8746) - 0.5;
                    highp float _7155 = 1.0 - _6755;
                    highp float _7158 = _7155 * _7155;
                    highp float _7169 = 1.0 - _6751;
                    highp float _7172 = _7169 * _7169;
                    _8972 = _8957 + ((_572.lights[_8757].color.xyz * (((0.3183098733425140380859375 * (1.0 + (_6920 * ((_7158 * _7158) * _7155)))) * (1.0 + (_6920 * ((_7172 * _7172) * _7169)))) * _6751)) * _8903);
                }
                else
                {
                    _8972 = _8957;
                }
                highp vec3 _8975;
                if (_4733)
                {
                    highp float _8964;
                    if (_8746 > 0.0)
                    {
                        highp float _6953 = _8746 * _8746;
                        highp float _7184 = _6860 * _6953;
                        highp float _7194 = _6953 / ((1.0 - (_6860 * _6860)) + (_7184 * _7184));
                        _8964 = 0.15915493667125701904296875 * ((_7194 * _7194) / mix((2.0 * _6751) * _6755, _6751 + _6755, _6953));
                    }
                    else
                    {
                        _8964 = 0.0;
                    }
                    highp float _8965;
                    if (_723.look.y > 0.0)
                    {
                        highp float _6971 = _723.look.y * _723.look.y;
                        highp float _7217 = _6860 * _6971;
                        highp float _7227 = _6971 / ((1.0 - (_6860 * _6860)) + (_7217 * _7217));
                        _8965 = 0.15915493667125701904296875 * ((_7227 * _7227) / mix((2.0 * _6751) * _6755, _6751 + _6755, _6971));
                    }
                    else
                    {
                        _8965 = 0.0;
                    }
                    highp float _6988 = mix(_8964, _8965, _723.look.z) * _4994;
                    highp vec3 _8976;
                    if (_6988 > 0.0)
                    {
                        highp float _7249 = 1.0 - _6864;
                        highp float _7252 = _7249 * _7249;
                        _8976 = _8962 + (((((_5413 + ((vec3(clamp(50.0 * _5987.y, 0.0, 1.0)) - _5413) * ((_7252 * _7252) * _7249))) * (_6751 * _6988)) * _572.lights[_8757].color.xyz) * _8903) * _8586.w);
                    }
                    else
                    {
                        _8976 = _8962;
                    }
                    _8975 = _8976;
                }
                else
                {
                    highp vec3 _8977;
                    if (_8746 > 0.0)
                    {
                        highp float _7027 = _8746 * _8746;
                        highp float _8958;
                        highp float _8959;
                        if (_723.voxel_gi.w != 0.0)
                        {
                            highp float _7036 = sqrt(1.0 - (_723.voxel_gi.w * 0.89999997615814208984375));
                            highp float _7039 = _7027 / _7036;
                            highp float _7042 = _7027 * _7036;
                            highp float _7266 = _7039 * _7042;
                            highp vec3 _7276 = vec3(_7042 * dot(_8755, _6856), _7039 * dot(_8753, _6856), _7266 * _6860);
                            highp float _7282 = _7266 / dot(_7276, _7276);
                            _8959 = clamp(0.5 / ((_6751 * length(vec3(_7039 * dot(_8755, _5401), _7042 * dot(_8753, _5401), _6755))) + (_6755 * length(vec3(_7039 * dot(_8755, _6041), _7042 * dot(_8753, _6041), _6751)))), 0.0, 1.0);
                            _8958 = ((_7266 * _7282) * _7282) * 0.3183098733425140380859375;
                        }
                        else
                        {
                            highp float _7326 = _6860 * _7027;
                            highp float _7336 = _7027 / ((1.0 - (_6860 * _6860)) + (_7326 * _7326));
                            _8959 = 0.5 / mix((2.0 * _6751) * _6755, _6751 + _6755, _7027);
                            _8958 = (_7336 * _7336) * 0.3183098733425140380859375;
                        }
                        highp float _7358 = 1.0 - _6864;
                        highp float _7361 = _7358 * _7358;
                        _8977 = _8962 + ((((((_5413 + ((vec3(clamp(50.0 * _5987.y, 0.0, 1.0)) - _5413) * ((_7361 * _7361) * _7358))) * (_6751 * _8958)) * _8959) * _572.lights[_8757].color.xyz) * _8903) * _8586.w);
                    }
                    else
                    {
                        _8977 = _8962;
                    }
                    _8975 = _8977;
                }
                _9282 = _9291;
                _9096 = _8975;
                _9095 = _8972;
                break;
            } while(false);
        }
        highp vec3 _8758;
        if (_723.lightmap.y != 0.0)
        {
            uvec2 _7367 = uvec2(textureSize(ground_normal_3, 0));
            highp vec2 _7413 = vec2(float(_7367.x), float(_7367.y));
            highp vec2 _7416 = vec2(1.0) / _7413;
            highp vec2 _7421 = (v_uv2 * _7413) + vec2(0.5);
            highp vec2 _7423 = floor(_7421);
            highp vec2 _7374 = _7421 - _7423;
            highp vec2 _7440 = vec2(0.16666667163372039794921875 * (((_7374.x * _7374.x) * ((3.0 * _7374.x) - 6.0)) + 4.0), 0.16666667163372039794921875 * (((_7374.y * _7374.y) * ((3.0 * _7374.y) - 6.0)) + 4.0));
            highp vec2 _7454 = vec2(0.16666667163372039794921875 * ((_7374.x * _7374.x) * _7374.x), 0.16666667163372039794921875 * ((_7374.y * _7374.y) * _7374.y));
            highp vec2 _7457 = vec2(0.16666667163372039794921875 * ((_7374.x * ((_7374.x * (3.0 - _7374.x)) - 3.0)) + 1.0), 0.16666667163372039794921875 * ((_7374.y * ((_7374.y * (3.0 - _7374.y)) - 3.0)) + 1.0)) + _7440;
            highp vec2 _7387 = _7457;
            highp vec2 _7460 = vec2(0.16666667163372039794921875 * ((_7374.x * ((_7374.x * (((-3.0) * _7374.x) + 3.0)) + 3.0)) + 1.0), 0.16666667163372039794921875 * ((_7374.y * ((_7374.y * (((-3.0) * _7374.y) + 3.0)) + 3.0)) + 1.0)) + _7454;
            highp vec2 _7388 = _7460;
            highp vec2 _7389 = vec2(-1.0) + (_7440 / _7457);
            highp vec2 _7390 = vec2(1.0) + (_7454 / _7460);
            _8758 = (((textureLod(ground_normal_3, ((_7423 + vec2(_7389.x, _7389.y)) - vec2(0.5)) * _7416, 0.0).xyz * _7387.x) + (textureLod(ground_normal_3, ((_7423 + vec2(_7390.x, _7389.y)) - vec2(0.5)) * _7416, 0.0).xyz * _7388.x)) * _7387.y) + (((textureLod(ground_normal_3, ((_7423 + vec2(_7389.x, _7390.y)) - vec2(0.5)) * _7416, 0.0).xyz * _7387.x) + (textureLod(ground_normal_3, ((_7423 + vec2(_7390.x, _7390.y)) - vec2(0.5)) * _7416, 0.0).xyz * _7388.x)) * _7388.y);
        }
        else
        {
            _8758 = textureLod(ground_normal_3, v_uv2, 0.0).xyz;
        }
        highp vec3 _7561 = _8758 * _723.lightmap.x;
        highp vec3 _5326 = _8724;
        highp vec3 _7740 = ((((((((_723.capture[0].xyz * 0.88622701168060302734375) + ((_723.capture[1].xyz * 1.02332699298858642578125) * _5326.y)) + ((_723.capture[2].xyz * 1.02332699298858642578125) * _5326.z)) + ((_723.capture[3].xyz * 1.02332699298858642578125) * _5326.x)) + ((_723.capture[4].xyz * 0.85808598995208740234375) * (_5326.x * _5326.y))) + ((_723.capture[5].xyz * 0.85808598995208740234375) * (_5326.y * _5326.z))) + ((_723.capture[6].xyz * 0.2477079927921295166015625) * (((3.0 * _5326.z) * _5326.z) - 1.0))) + ((_723.capture[7].xyz * 0.85808598995208740234375) * (_5326.x * _5326.z))) + ((_723.capture[8].xyz * 0.429042994976043701171875) * ((_5326.x * _5326.x) - (_5326.y * _5326.y)));
        bvec3 _5471 = bvec3(_5392);
        highp vec3 _5472 = vec3(_5471.x ? _7740.x : _572.ambient.xyz.x, _5471.y ? _7740.y : _572.ambient.xyz.y, _5471.z ? _7740.z : _572.ambient.xyz.z);
        bvec3 _5473 = bvec3(_5388);
        highp vec3 _5324 = vec3(_5473.x ? _7561.x : _5472.x, _5473.y ? _7561.y : _5472.y, _5473.z ? _7561.z : _5472.z);
        highp vec3 _8761;
        bool _8769;
        highp vec3 _8775;
        if (_572.sky.y != 0.0)
        {
            highp vec3 _8759;
            if (_723.voxel_gi.w != 0.0)
            {
                bvec3 _5491 = bvec3(_723.voxel_gi.w >= 0.0);
                highp vec3 _5492 = vec3(_5491.x ? _8753.x : _8755.x, _5491.y ? _8753.y : _8755.y, _5491.z ? _8753.z : _8755.z);
                _8759 = normalize(mix(_8724, cross(cross(_5492, _5401), _5492), vec3(abs(_723.voxel_gi.w) * clamp(5.0 * _8746, 0.0, 1.0))));
            }
            else
            {
                _8759 = _8724;
            }
            highp vec3 _5522 = mix(reflect(-_5401, _8759), _8759, vec3(_8746 * _8746));
            highp float _5527 = min(1.0 + dot(_5522, _8724), 1.0);
            highp vec3 _5550 = textureLod(radiance_map, vec3(dot(_572.sky_rows[0].xyz, _5522), dot(_572.sky_rows[1].xyz, _5522), dot(_572.sky_rows[2].xyz, _5522)), sqrt(_8746) * 5.0).xyz;
            bool _8770;
            highp vec3 _8776;
            if (_4733)
            {
                highp vec3 _5575 = mix(reflect(-_5401, _8724), _8724, vec3(_723.look.y * _723.look.y));
                highp float _5580 = min(1.0 + dot(_5575, _8724), 1.0);
                highp vec3 _5603 = textureLod(radiance_map, vec3(dot(_572.sky_rows[0].xyz, _5575), dot(_572.sky_rows[1].xyz, _5575), dot(_572.sky_rows[2].xyz, _5575)), sqrt(_723.look.y) * 5.0).xyz;
                _8776 = (((_5603 * ((_5603 * ((_5603 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5580) * _5580) * _572.sky.z;
                _8770 = true;
            }
            else
            {
                _8776 = vec3(0.0);
                _8770 = false;
            }
            _8775 = _8776;
            _8769 = _8770;
            _8761 = (((_5550 * ((_5550 * ((_5550 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5527) * _5527) * _572.sky.z;
)glsl",
R"glsl(        }
        else
        {
            _8775 = vec3(0.0);
            _8769 = false;
            _8761 = vec3(0.0);
        }
        if (((_572.sky.x != 0.0) && (!_5388)) && (!_5392))
        {
            highp vec3 _5644 = textureLod(radiance_map, vec3(dot(_572.sky_rows[0].xyz, _8724), dot(_572.sky_rows[1].xyz, _8724), dot(_572.sky_rows[2].xyz, _8724)), 5.0).xyz;
            _5324 = mix(_5324, (_5644 * ((_5644 * ((_5644 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _572.sky.z, vec3(_572.sky.w));
        }
        highp vec3 _8763;
        if (((_572.sky.y != 0.0) && (!_4733)) && (_723.voxel_gi.y > 0.0))
        {
            highp vec3 _5684 = mix(reflect(-_5401, _4971), _4971, vec3(_723.voxel_gi.z * _723.voxel_gi.z));
            highp float _7782 = 1.0 - max(dot(_4971, _5401), 9.9999997473787516355514526367188e-05);
            highp float _7785 = _7782 * _7782;
            highp float _5691 = _723.voxel_gi.y * (0.039999999105930328369140625 + (0.959999978542327880859375 * ((_7785 * _7785) * _7782)));
            _5324 *= (1.0 - _5691);
            highp float _5704 = min(1.0 + dot(_5684, _8724), 1.0);
            highp vec3 _5730 = textureLod(radiance_map, vec3(dot(_572.sky_rows[0].xyz, _5684), dot(_572.sky_rows[1].xyz, _5684), dot(_572.sky_rows[2].xyz, _5684)), mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, sqrt(_723.voxel_gi.z)) * 5.0).xyz;
            _8763 = (_8761 * (1.0 - _5691)) + (((((_5730 * ((_5730 * ((_5730 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5704) * _5704) * _5691) * _572.sky.z);
        }
        else
        {
            _8763 = _8761;
        }
        _5324 *= 1.0;
        highp float _5762 = min((((_5324.x * 0.300000011920928955078125) + (_5324.y * 0.589999973773956298828125)) + (_5324.z * 0.10999999940395355224609375)) * 8.0, 1.0);
        highp float _5773 = max(min((((1.0 - _8746) * _8735) * _5762) * 10.0, 1.0), _5762);
        highp float _5777 = clamp(dot(_8724, _5401), 0.0, 1.0);
        highp vec3 _8802;
        if (_4733)
        {
            highp vec4 _5367 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _8765;
            do
            {
                highp vec3 _7808 = _5413;
                highp vec4 _7860 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _8746) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _7853 = _7860;
                highp vec2 _7855 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_7853.x * _7853.x, exp2((-9.27999973297119140625) * _5777)) * _7853.x) + _7853.y)) + _7860.zw;
                highp vec3 _7894 = (_5413 * _7855.x) + vec3(_7855.y * clamp(50.0 * _7808.y, _8735, 1.0));
                if (_5367.w < 0.0)
                {
                    _8765 = (_8763 * _5773) * _7894;
                    break;
                }
                highp vec4 _7839 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_8746 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _7810 = _7839;
                _8765 = (((_8763 * _5773) * (1.0 - _7810.w)) + _7839.xyz) * _7894;
                break;
            } while(false);
            bvec3 _5792 = bvec3(_8769);
            highp vec3 _5793 = vec3(_5792.x ? _8775.x : _8763.x, _5792.y ? _8775.y : _8763.y, _5792.z ? _8775.z : _8763.z);
            highp vec4 _5375 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _8779;
            do
            {
                highp vec3 _7900 = _5413;
                highp vec4 _7952 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _723.look.y) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _7945 = _7952;
                highp vec2 _7947 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_7945.x * _7945.x, exp2((-9.27999973297119140625) * _5777)) * _7945.x) + _7945.y)) + _7952.zw;
                highp vec3 _7986 = (_5413 * _7947.x) + vec3(_7947.y * clamp(50.0 * _7900.y, _8735, 1.0));
                if (_5375.w < 0.0)
                {
                    _8779 = (_5793 * _5773) * _7986;
                    break;
                }
                highp vec4 _7931 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_723.look.y - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _7902 = _7931;
                _8779 = (((_5793 * _5773) * (1.0 - _7902.w)) + _7931.xyz) * _7986;
                break;
            } while(false);
            _8802 = mix(_8765, _8779, vec3(_723.look.z)) * _4994;
        }
        else
        {
            highp vec4 _5382 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _8764;
            do
            {
                highp vec3 _7992 = _5413;
                highp vec4 _8044 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _8746) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _8037 = _8044;
                highp vec2 _8039 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_8037.x * _8037.x, exp2((-9.27999973297119140625) * _5777)) * _8037.x) + _8037.y)) + _8044.zw;
                highp vec3 _8078 = (_5413 * _8039.x) + vec3(_8039.y * clamp(50.0 * _7992.y, _8735, 1.0));
                if (_5382.w < 0.0)
                {
                    _8764 = (_8763 * _5773) * _8078;
                    break;
                }
                highp vec4 _8023 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_8746 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _7994 = _8023;
                _8764 = (((_8763 * _5773) * (1.0 - _7994.w)) + _8023.xyz) * _8078;
                break;
            } while(false);
            _8802 = _8764;
        }
        highp vec3 _5825 = _5324;
        highp vec3 _5826 = _5825 * (_8716 * (1.0 - _8735));
        _5324 = _5826;
        _8803 = ((((_8787 * ((_8716 * 1.0) * (1.0 - _8735))) + (_8798 * 1.0)) + _8802) + _8751) + _5826;
    }
    else
    {
        _8803 = _8716;
    }
    highp vec4 _8847;
    do
    {
        highp vec3 _8844;
        if ((_572.fog_color.w != 0.0) && ((_723.options.x & 128u) == 0u))
        {
            highp vec3 _8162 = v_world - _572.camera.xyz;
            highp float _8164 = length(_8162);
            highp vec3 _8837;
            if (_572.fog.y > 0.001000000047497451305389404296875)
            {
                highp vec3 _8177 = _8162 / vec3(_8164);
                bvec3 _8178 = bvec3(_8164 > 0.0);
                highp vec3 _8179 = vec3(_8178.x ? _8177.x : vec3(0.0).x, _8178.y ? _8177.y : vec3(0.0).y, _8178.z ? _8177.z : vec3(0.0).z);
                uint _8182 = uint(_572.camera.w);
                highp vec3 _8838;
                _8838 = _572.fog_color.xyz;
                highp vec3 _9169;
                for (uint _8833 = 0u; _8833 < _8182; _8838 = _9169, _8833++)
                {
                    if (_572.lights[_8833].direction.w == 0.0)
                    {
                        _9169 = _8838 + ((_572.lights[_8833].color.xyz * pow(max(dot(_8179, normalize(_572.lights[_8833].direction.xyz)), 0.0), 8.0)) * _572.fog.y);
                    }
                    else
                    {
                        _9169 = _8838;
                    }
                }
                _8837 = _8838;
            }
            else
            {
                _8837 = _572.fog_color.xyz;
            }
            highp float _8834;
            if (_572.fog_color.w == 2.0)
            {
                _8834 = pow(smoothstep(_572.fog_depth.x, _572.fog_depth.y, _8164), _572.fog_depth.z) * _572.fog.x;
            }
            else
            {
                _8834 = 1.0 - exp(min(0.0, (-_8164) * _572.fog.x));
            }
            highp float _8839;
            if (abs(_572.fog.w) >= 9.9999997473787516355514526367188e-05)
            {
                _8839 = max(_8834, 1.0 - exp(min(0.0, (v_world.y - _572.fog.z) * _572.fog.w)));
            }
            else
            {
                _8839 = _8834;
            }
            highp vec4 _8271 = vec4(_8837, _8839);
            highp vec4 _8082 = _8271;
            _8844 = mix(_8803, _8271.xyz, vec3(_8082.w));
        }
        else
        {
            _8844 = _8803;
        }
        if (_572.tonemap.w == 2.0)
        {
            _8847 = vec4(_8844, _8811);
            break;
        }
        highp vec3 _8125 = _8844 * _572.tonemap.x;
        highp vec3 _8846;
        if (_572.tonemap.w != 0.0)
        {
            uint _8132 = uint(_572.tonemap.z);
            highp vec3 _8845;
            do
            {
                if (_8132 == 0u)
                {
                    _8845 = _8125;
                    break;
                }
                if (_8132 == 1u)
                {
                    highp vec3 _8293 = max(_8125, vec3(0.0));
                    highp float _8323 = _572.tonemap.y * _572.tonemap.y;
                    highp vec3 _8326 = _8293 * _8323;
                    _8845 = (_8326 + (_8293 * _8293)) / (_8326 + vec3(_8323));
                    break;
                }
                if (_8132 == 2u)
                {
                    highp vec3 _8301 = max(_8125, vec3(0.0));
                    _8845 = ((((_8301 * ((_8301 * 0.87999999523162841796875) + vec3(0.0599999986588954925537109375))) + vec3(0.00200000009499490261077880859375)) / ((_8301 * ((_8301 * 0.87999999523162841796875) + vec3(0.60000002384185791015625))) + vec3(0.0599999986588954925537109375))) - vec3(0.0333333350718021392822265625)) / vec3((((_572.tonemap.y * ((0.87999999523162841796875 * _572.tonemap.y) + 0.0599999986588954925537109375)) + 0.00200000009499490261077880859375) / ((_572.tonemap.y * ((0.87999999523162841796875 * _572.tonemap.y) + 0.60000002384185791015625)) + 0.0599999986588954925537109375)) - 0.0333333350718021392822265625);
                    break;
                }
                if (_8132 == 3u)
                {
                    highp vec3 _8383 = max(_8125, vec3(0.0)) * mat3(vec3(1.07494199275970458984375, 0.638243973255157470703125, 0.08681400120258331298828125), vec3(0.13680000603199005126953125, 1.63501203060150146484375, 0.02818799950182437896728515625), vec3(0.0511200018227100372314453125, 0.24089400470256805419921875, 1.50798594951629638671875));
                    highp float _8403 = _572.tonemap.y * 1.7999999523162841796875;
                    _8845 = ((((_8383 * (_8383 + vec3(0.02457859925925731658935546875))) - vec3(9.0537003416102379560470581054688e-05)) / ((_8383 * ((_8383 * 0.98372900485992431640625) + vec3(0.4329510033130645751953125))) + vec3(0.23808099329471588134765625))) * mat3(vec3(1.60475003719329833984375, -0.5310800075531005859375, -0.0736699998378753662109375), vec3(-0.10208000242710113525390625, 1.108129978179931640625, -0.00604999996721744537353515625), vec3(-0.00326999998651444911956787109375, -0.07276000082492828369140625, 1.0760200023651123046875))) / vec3(((_8403 * (_8403 + 0.02457859925925731658935546875)) - 9.0537003416102379560470581054688e-05) / ((_8403 * ((_572.tonemap.y * 1.7707121372222900390625) + 0.4329510033130645751953125)) + 0.23808099329471588134765625));
                    break;
                }
)glsl",
R"glsl(                highp vec3 _8432 = clamp(log2(mat3(vec3(0.54490816593170166015625, 0.14044006168842315673828125, 0.088827408850193023681640625), vec3(0.3737794458866119384765625, 0.7541096210479736328125, 0.17887713015079498291015625), vec3(0.081384979188442230224609375, 0.10543358325958251953125, 0.7322499752044677734375)) * max(_8125, vec3(2.0000000267028639200361794792116e-10))), vec3(-12.47393131256103515625), vec3(4.02606868743896484375)) - vec3(-12.47393131256103515625);
                highp vec3 _8434 = _8432 * vec3(0.060606062412261962890625);
                highp vec3 _9504 = _8432 * _8432;
                highp vec3 _8447 = vec3(0.0036730947904288768768310546875) * _9504;
                highp vec3 _8450 = vec3(1.3491625395545270293951034545898e-05) * (_9504 * _9504);
                _8845 = mat3(vec3(1.96455097198486328125, -0.299322426319122314453125, -0.164368331432342529296875), vec3(-0.85585844516754150390625, 1.3264510631561279296875, -0.23822464048862457275390625), vec3(-0.108867108821868896484375, -0.02708402089774608612060546875, 1.4026653766632080078125)) * pow((((((_8434 * 0.02099999971687793731689453125) + (_8447 * 4.01109981536865234375)) - ((_8447 * 25.68199920654296875) * _8434)) + (_8450 * 70.35900115966796875)) - ((_8450 * 74.7779998779296875) * _8434)) + ((_8450 * 27.069000244140625) * _8447), vec3(2.400000095367431640625));
                break;
            } while(false);
            _8846 = _8845;
        }
        else
        {
            _8846 = _8125;
        }
        _8847 = vec4(max((pow(max(_8846, vec3(0.0)), vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875), vec3(0.0)), _8811);
        break;
    } while(false);
    _entryPointOutput = _8847;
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

#ifdef VIS_BUFFER
struct VisBarycentrics {
    float3 b;
    float3 db_dx;
    float3 db_dy;
    bool front;
    bool valid;
};

VisBarycentrics eval_vis_barycentrics(float4 c0, float4 c1, float4 c2, float2 pixel_center,
                                      float2 inv_size) {
    VisBarycentrics result;
    result.b = float3(1.0, 0.0, 0.0);
    result.db_dx = (float3)0.0;
    result.db_dy = (float3)0.0;
    result.front = true;
    result.valid = false;
    float max_w = max(abs(c0.w), max(abs(c1.w), abs(c2.w)));
    if (!(max_w > 0.0) || !(inv_size.x > 0.0) || !(inv_size.y > 0.0)) {
        return result;
    }
    float scale = 1.0 / max_w;
    float ndc_x = (pixel_center.x * inv_size.x) * 2.0 - 1.0;
    float ndc_y = 1.0 - (pixel_center.y * inv_size.y) * 2.0;

    float w0 = c0.w * scale;
    float w1 = c1.w * scale;
    float w2 = c2.w * scale;
    float3 r0 = float3(c0.x * scale - ndc_x * w0, c0.y * scale - ndc_y * w0, w0);
    float3 r1 = float3(c1.x * scale - ndc_x * w1, c1.y * scale - ndc_y * w1, w1);
    float3 r2 = float3(c2.x * scale - ndc_x * w2, c2.y * scale - ndc_y * w2, w2);

    float q0 = r1.x * r2.y - r1.y * r2.x;
    float q1 = r2.x * r0.y - r2.y * r0.x;
    float q2 = r0.x * r1.y - r0.y * r1.x;
    float sum = (q0 + q1) + q2;
    if (!(abs(sum) > 1.0e-20)) {
        return result;
    }
    float inv_sum = 1.0 / sum;
    float3 b = float3(q0, q1, q2) * inv_sum;

    float3 ex = float3(r1.y * r2.z - r1.z * r2.y, r2.y * r0.z - r2.z * r0.y,
                       r0.y * r1.z - r0.z * r1.y);
    float3 ey = float3(r1.z * r2.x - r1.x * r2.z, r2.z * r0.x - r2.x * r0.z,
                       r0.z * r1.x - r0.x * r1.z);

    float3 dq_dx = ex * (2.0 * inv_size.x);
    float3 dq_dy = ey * (-2.0 * inv_size.y);
    float ds_dx = (dq_dx.x + dq_dx.y) + dq_dx.z;
    float ds_dy = (dq_dy.x + dq_dy.y) + dq_dy.z;
    float3 db_dx = (dq_dx - b * ds_dx) * inv_sum;
    float3 db_dy = (dq_dy - b * ds_dy) * inv_sum;
    float det_j = db_dx.y * db_dy.z - db_dy.y * db_dx.z;
    if (det_j == 0.0) {
        return result;
    }
    result.b = b;
    result.db_dx = db_dx;
    result.db_dy = db_dy;
    result.front = det_j > 0.0;
    result.valid = true;
    return result;
}
struct VertexInput {
    float3 position;
    float3 normal;
    float4 tangent;
    float2 uv;
    float4 color;
    float2 uv2;
};

struct VertexOutput {
    float3 world;
    float3 normal;
    float3 tangent;
    float3 binormal;
    float2 uv;
    float4 color;
    float2 uv2;
#ifndef NO_ALPHA_HASH
    float3 object;
#endif
#ifdef MOTION_VECTORS
    float4 motion_clip;
    float4 previous_clip;
#endif
    float4 position;
};

#if defined(NORMAL_ROUGHNESS) && !defined(MOTION_VECTORS) && !defined(VIS_MESH_BLEND)
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}
#endif
#else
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
ByteAddressBuffer instance_data : register(t2, space0);
ByteAddressBuffer instance_draws : register(t3, space0);
#elif defined(SLASH_WGSL)
ByteAddressBuffer instance_data : register(t6, space0);
ByteAddressBuffer instance_draws : register(t7, space0);
#else
ByteAddressBuffer instance_data : register(t0, space0);
ByteAddressBuffer instance_draws : register(t1, space0);
#endif
static float4x4 model;
static float4x4 normal_model;
static float4 uv1;
static float4 lightmap_uv;
static float4x4 previous_model;

uint load_draw_index(uint word) {
    return instance_draws.Load(word * 4u);
}

float4 load_instance_vec4(uint index) {
    return asfloat(instance_data.Load4(index * 16u));
}

float4x4 instance_matrix(uint at) {
    return transpose(float4x4(load_instance_vec4(at), load_instance_vec4(at + 1u),
                              load_instance_vec4(at + 2u), load_instance_vec4(at + 3u)));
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
    uint at = load_draw_index(instance_base.x + instance) * 14u;
    model = instance_matrix(at);
    normal_model = instance_matrix(at + 4u);
    uv1 = load_instance_vec4(at + 8u);
    lightmap_uv = load_instance_vec4(at + 9u);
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
#endif

#ifndef GAME_SHADER
Texture2D<float4> albedo_texture : register(t0, space2);
Texture2D<float4> metallic_texture : register(t1, space2);
Texture2D<float4> roughness_texture : register(t2, space2);
Texture2D<float4> emission_texture : register(t3, space2);
Texture2D<float4> normal_texture : register(t4, space2);
#endif
Texture2D<float4> ground_texture_2 : register(t5, space2);
#ifdef VIS_BUFFER
#ifdef SLASH_WGSL
Texture2D<uint2> vis_buffer : register(t6, space2);
#else
Texture2D<uint2> vis_buffer : register(t15, space2);
#endif
#else
Texture2D<float4> ground_texture_3 : register(t6, space2);
#endif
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
#ifndef VIS_BUFFER
SamplerState ground_sampler_3 : register(s6, space2);
#endif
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
)hlsl",
R"hlsl(static const uint kLightmapCapture = 512u;
static const uint kAlphaHash = 1024u;
static const uint kAlbedoTextureSrgb = 2048u;
static const uint kEmissionTextureSrgb = 4096u;
static const uint kAlbedoTexture = 8192u;
static const uint kMetallicTexture = 16384u;
static const uint kRoughnessTexture = 32768u;
static const uint kScatterTexture = 65536u;
static const uint kCavityTexture = 131072u;
static const uint kDetailNormal = 262144u;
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
    float4 look;
    float4 look_detail;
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

static const uint kVirtualShadowLevels = 4u;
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

#ifdef VIS_BUFFER
cbuffer VisPass : register(b3, space3) {
    float4x4 view_projection;
    float4x4 previous_view_projection;
    float4 jitter;
    float4x4 model;
    float4x4 normal_model;
    float4 uv1;
    float4 lightmap_uv;
    float4x4 previous_model;
    uint4 vis_params;
    float4 vis_viewport;
    uint4 vis_extra;
};
#endif

#ifdef CLUSTERED
Texture2DArray<float4> screen_texture : register(t14, space2);
SamplerState screen_sampler : register(s14, space2);
#if defined(VIS_BUFFER) && !defined(SLASH_WGSL)
TextureCubeArray<float4> probe_atlas : register(t6, space2);
SamplerState probe_sampler : register(s6, space2);
#else
TextureCubeArray<float4> probe_atlas : register(t15, space2);
SamplerState probe_sampler : register(s15, space2);
#endif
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
#elif defined(SLASH_MSL) && defined(VIS_BUFFER)
StructuredBuffer<Light> clustered_lights : register(t4, space2);
StructuredBuffer<uint> clusters : register(t5, space2);
StructuredBuffer<Probe> probes : register(t6, space2);
StructuredBuffer<Decal> decals : register(t7, space2);
StructuredBuffer<uint> decal_atlas : register(t8, space2);
StructuredBuffer<float4> fog_froxels : register(t9, space2);
ByteAddressBuffer vis_vertices : register(t10, space2);
ByteAddressBuffer vis_indices : register(t11, space2);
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
#ifdef VIS_BUFFER
ByteAddressBuffer vis_vertices : register(t6, space0);
ByteAddressBuffer vis_indices : register(t7, space0);
#endif
#else
#ifdef SLASH_DXBC
ByteAddressBuffer clustered_lights : register(t16, space2);
ByteAddressBuffer clusters : register(t17, space2);
ByteAddressBuffer probes : register(t18, space2);
ByteAddressBuffer decals : register(t19, space2);
ByteAddressBuffer decal_atlas : register(t20, space2);
ByteAddressBuffer fog_froxels : register(t21, space2);
#else
StructuredBuffer<Light> clustered_lights : register(t16, space2);
StructuredBuffer<uint> clusters : register(t17, space2);
StructuredBuffer<Probe> probes : register(t18, space2);
StructuredBuffer<Decal> decals : register(t19, space2);
StructuredBuffer<uint> decal_atlas : register(t20, space2);
StructuredBuffer<float4> fog_froxels : register(t21, space2);
#endif
#ifdef VIS_BUFFER
ByteAddressBuffer vis_vertices : register(t22, space2);
ByteAddressBuffer vis_indices : register(t23, space2);
#endif
#endif
#ifdef SLASH_DXBC
Light load_cluster_light(uint index) {
    uint base = index * 80u;
    Light result;
    result.position = asfloat(clustered_lights.Load4(base));
    result.direction = asfloat(clustered_lights.Load4(base + 16u));
    result.color = asfloat(clustered_lights.Load4(base + 32u));
    result.params = asfloat(clustered_lights.Load4(base + 48u));
    result.shadow = asfloat(clustered_lights.Load4(base + 64u));
    return result;
}

Probe load_cluster_probe(uint index) {
    uint base = index * 112u;
    Probe result;
    result.rows[0] = asfloat(probes.Load4(base));
    result.rows[1] = asfloat(probes.Load4(base + 16u));
    result.rows[2] = asfloat(probes.Load4(base + 32u));
    result.extents = asfloat(probes.Load4(base + 48u));
    result.offset = asfloat(probes.Load4(base + 64u));
    result.ambient = asfloat(probes.Load4(base + 80u));
    result.options = asfloat(probes.Load4(base + 96u));
    return result;
}

Decal load_cluster_decal(uint index) {
    uint base = index * 224u;
    Decal result;
    result.rows[0] = asfloat(decals.Load4(base));
    result.rows[1] = asfloat(decals.Load4(base + 16u));
    result.rows[2] = asfloat(decals.Load4(base + 32u));
    result.rects[0] = asfloat(decals.Load4(base + 48u));
    result.rects[1] = asfloat(decals.Load4(base + 64u));
    result.rects[2] = asfloat(decals.Load4(base + 80u));
    result.rects[3] = asfloat(decals.Load4(base + 96u));
    result.modulate = asfloat(decals.Load4(base + 112u));
    result.normal = asfloat(decals.Load4(base + 128u));
    result.normal_rows[0] = asfloat(decals.Load4(base + 144u));
    result.normal_rows[1] = asfloat(decals.Load4(base + 160u));
    result.normal_rows[2] = asfloat(decals.Load4(base + 176u));
    result.params = asfloat(decals.Load4(base + 192u));
    result.options = decals.Load4(base + 208u);
    return result;
}

#define load_cluster_word(i) clusters.Load((i) * 4u)
#define load_decal_word(i) decal_atlas.Load((i) * 4u)
#define load_fog_froxel(i) asfloat(fog_froxels.Load4((i) * 16u))
#else
#define load_cluster_light(i) clustered_lights[i]
#define load_cluster_word(i) clusters[i]
#define load_cluster_probe(i) probes[i]
#define load_cluster_decal(i) decals[i]
#define load_decal_word(i) decal_atlas[i]
#define load_fog_froxel(i) fog_froxels[i]
#endif

static const uint kClusterSize = 32u;
static const uint kClusterSlices = 32u;
#elif defined(VIS_BUFFER)
#if defined(SLASH_MSL)
ByteAddressBuffer vis_vertices : register(t4, space2);
ByteAddressBuffer vis_indices : register(t5, space2);
#elif defined(SLASH_WGSL)
ByteAddressBuffer vis_vertices : register(t0, space0);
ByteAddressBuffer vis_indices : register(t1, space0);
#else
ByteAddressBuffer vis_vertices : register(t16, space2);
ByteAddressBuffer vis_indices : register(t17, space2);
#endif
#endif

#ifdef VIS_BUFFER
VertexInput load_vis_vertex(uint vertex_index) {
    uint base = vertex_index * 60u;
    uint4 w0 = vis_vertices.Load4(base + 0u);
    uint4 w1 = vis_vertices.Load4(base + 16u);
    uint4 w2 = vis_vertices.Load4(base + 32u);
    uint3 w3 = vis_vertices.Load3(base + 48u);
    VertexInput v;
    v.position = asfloat(w0.xyz);
    v.normal = asfloat(uint3(w0.w, w1.x, w1.y));
    v.tangent = asfloat(uint4(w1.z, w1.w, w2.x, w2.y));
    v.uv = asfloat(w2.zw);
    uint rgba = w3.x;
    v.color = float4((float)(rgba & 0xFFu), (float)((rgba >> 8u) & 0xFFu),
                     (float)((rgba >> 16u) & 0xFFu), (float)(rgba >> 24u)) *
              (1.0 / 255.0);
    v.uv2 = asfloat(w3.yz);
    return v;
}

bool decode_vis_fragment(float4 position, out VertexOutput output, out bool front,
                         out float2 uv_dx, out float2 uv_dy) {
    output = (VertexOutput)0;
    front = true;
    uv_dx = (float2)0.0;
    uv_dy = (float2)0.0;
    uint2 vis = vis_buffer.Load(int3((int2)position.xy, 0));
    if (vis.x != vis_params.x) {
        return false;
    }
    uint tri_base = vis_params.y + vis.y * 3u;
    uint i0 = vis_indices.Load(tri_base * 4u);
    uint i1 = vis_indices.Load((tri_base + 1u) * 4u);
    uint i2 = vis_indices.Load((tri_base + 2u) * 4u);
    VertexInput v0 = load_vis_vertex(i0);
    VertexInput v1 = load_vis_vertex(i1);
    VertexInput v2 = load_vis_vertex(i2);
    float4 w0 = mul(model, float4(v0.position, 1.0));
)hlsl",
R"hlsl(    float4 w1 = mul(model, float4(v1.position, 1.0));
    float4 w2 = mul(model, float4(v2.position, 1.0));
    float4 c0 = mul(view_projection, w0);
    float4 c1 = mul(view_projection, w1);
    float4 c2 = mul(view_projection, w2);
    VisBarycentrics bary = eval_vis_barycentrics(c0, c1, c2, position.xy, vis_viewport.xy);
    if (!bary.valid) {
        return false;
    }
    float3 b = bary.b;
    float3 n0 = normalize(mul((float3x3)normal_model, v0.normal));
    float3 n1 = normalize(mul((float3x3)normal_model, v1.normal));
    float3 n2 = normalize(mul((float3x3)normal_model, v2.normal));
    float3 t0 = normalize(mul((float3x3)normal_model, v0.tangent.xyz));
    float3 t1 = normalize(mul((float3x3)normal_model, v1.tangent.xyz));
    float3 t2 = normalize(mul((float3x3)normal_model, v2.tangent.xyz));
    float3 b0 = normalize(
        mul((float3x3)normal_model, normalize(cross(v0.normal, v0.tangent.xyz) * v0.tangent.w)));
    float3 b1 = normalize(
        mul((float3x3)normal_model, normalize(cross(v1.normal, v1.tangent.xyz) * v1.tangent.w)));
    float3 b2 = normalize(
        mul((float3x3)normal_model, normalize(cross(v2.normal, v2.tangent.xyz) * v2.tangent.w)));
    float2 uv0 = v0.uv * uv1.xy + uv1.zw;
    float2 uv1_t = v1.uv * uv1.xy + uv1.zw;
    float2 uv2_t = v2.uv * uv1.xy + uv1.zw;
    output.world = w0.xyz * b.x + w1.xyz * b.y + w2.xyz * b.z;
    output.normal = n0 * b.x + n1 * b.y + n2 * b.z;
    output.tangent = t0 * b.x + t1 * b.y + t2 * b.z;
    output.binormal = b0 * b.x + b1 * b.y + b2 * b.z;
    output.uv = uv0 * b.x + uv1_t * b.y + uv2_t * b.z;
    output.color = v0.color * b.x + v1.color * b.y + v2.color * b.z;
    float2 lm0 = v0.uv2 * lightmap_uv.zw + lightmap_uv.xy;
    float2 lm1 = v1.uv2 * lightmap_uv.zw + lightmap_uv.xy;
    float2 lm2 = v2.uv2 * lightmap_uv.zw + lightmap_uv.xy;
    output.uv2 = lm0 * b.x + lm1 * b.y + lm2 * b.z;
    float3 obj_pos = v0.position * b.x + v1.position * b.y + v2.position * b.z;
#ifndef NO_ALPHA_HASH
    output.object = obj_pos;
#endif
#ifdef MOTION_VECTORS
    float4 cur_clip = c0 * b.x + c1 * b.y + c2 * b.z;
    output.motion_clip = cur_clip;
    output.motion_clip.xy -= jitter.xy * cur_clip.w;
    output.previous_clip =
        mul(previous_view_projection, mul(previous_model, float4(obj_pos, 1.0)));
#endif
    output.position = position;
    uv_dx = uv0 * bary.db_dx.x + uv1_t * bary.db_dx.y + uv2_t * bary.db_dx.z;
    uv_dy = uv0 * bary.db_dy.x + uv1_t * bary.db_dy.y + uv2_t * bary.db_dy.z;
    front = bary.front;
    return true;
}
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
    float4 a = lerp(load_fog_froxel((low.z * size.y + low.y) * size.x + low.x),
                    load_fog_froxel((low.z * size.y + low.y) * size.x + high.x), t.x);
    float4 b = lerp(load_fog_froxel((low.z * size.y + high.y) * size.x + low.x),
                    load_fog_froxel((low.z * size.y + high.y) * size.x + high.x), t.x);
    float4 c = lerp(load_fog_froxel((high.z * size.y + low.y) * size.x + low.x),
                    load_fog_froxel((high.z * size.y + low.y) * size.x + high.x), t.x);
    float4 d = lerp(load_fog_froxel((high.z * size.y + high.y) * size.x + low.x),
                    load_fog_froxel((high.z * size.y + high.y) * size.x + high.x), t.x);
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
#ifdef VIS_BUFFER
    return float4(color, alpha);
#else
    [branch] if (tonemap.w == 2.0) {
        return float4(color, alpha);
    }
    color *= tonemap.x;
    [branch] if (tonemap.w != 0.0) {
        color = apply_tonemapping(color, tonemap.y, (uint)tonemap.z);
    }
    return float4(linear_to_srgb(color), alpha);
#endif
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
    bool skin_look;
    float skin_roughness_2;
    float skin_lobe_mix;
    float cavity_factor;
};

)hlsl",
R"hlsl(void light_compute(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0,
                   float roughness, float metallic, float specular_amount, Layers layers,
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
    if (!layers.skin_look && layers.clearcoat > 0.0) {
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
    if (layers.skin_look) {
        float spec1 = 0.0;
        if (roughness > 0.0) {
            float a1 = roughness * roughness;
            spec1 = d_ggx(c_n_dot_h, a1) * v_ggx(c_n_dot_l, c_n_dot_v, a1);
        }
        float spec2 = 0.0;
        if (layers.skin_roughness_2 > 0.0) {
            float a2 = layers.skin_roughness_2 * layers.skin_roughness_2;
            spec2 = d_ggx(c_n_dot_h, a2) * v_ggx(c_n_dot_l, c_n_dot_v, a2);
        }
        float dg = lerp(spec1, spec2, layers.skin_lobe_mix) * layers.cavity_factor;
        if (dg > 0.0) {
            float c_l_dot_h5 = schlick_fresnel(c_l_dot_h);
            float f90 = clamp(50.0 * f0.g, 0.0, 1.0);
            float3 f = f0 + (f90 - f0) * c_l_dot_h5;
            float3 specular_brdf_nl = c_n_dot_l * dg * f;
            specular_light += specular_brdf_nl * light_color * attenuation * specular_amount;
        }
    } else if (roughness > 0.0) {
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
)hlsl",
R"hlsl(            }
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
    int2 low = clamp((int2)base, int2(0, 0), int2(last, last));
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
    uint word = load_decal_word(offset + (uint)at.y * width + (uint)at.x);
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
    for (uint mip = 0u; mip < level; ++mip) {
        offset += max(atlas_width >> mip, 1u) * max(atlas_height >> mip, 1u);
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
    Decal record = load_cluster_decal((uint)decal_info.x + projector - 1u);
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
)hlsl",
R"hlsl(        attenuation *= light_shadow(directional, (uint)slot, world, geometry, toward);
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
    float2 s1 = float2((dot(clip_rows[0].xyz, t1) * w - x * dw1) / (w * w) * (0.5 * screen.x),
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
    uint range = load_cluster_word(cell + decal_words + slice);
    uint first = range & 0xFFFFu;
    uint end = range >> 16u;
    float3 geo = normalize(geometry);
    float3 dx;
    float3 dy;
    surface_steps(input.world, geo, dx, dy);
    for (uint word = first >> 5u; word < (end + 31u) >> 5u; ++word) {
        uint mask = load_cluster_word(cell + word) & range_mask(word, first, end);
        while (mask != 0u) {
            uint bit = firstbithigh(mask);
            mask &= ~(1u << bit);
            Decal decal = load_cluster_decal(word * 32u + bit);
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
        Probe probe = load_cluster_probe(at);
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
)hlsl",
R"hlsl(static const float kHighQualityWeights[6] = {0.25, 0.15, 0.15, 0.15, 0.15, 0.15};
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
    float3 n = normalize(float3(dot(gi.rows[0].xyz, normal), dot(gi.rows[1].xyz, normal),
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

Layers material_layers(VertexOutput input, float3 albedo, float3 geometry, bool is_skin_look,
                       float cavity_factor) {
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
    layers.skin_look = is_skin_look;
    layers.skin_roughness_2 = look.y;
    layers.skin_lobe_mix = look.z;
    layers.cavity_factor = cavity_factor;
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

float3 env_brdf(float r_val, float n_dot_v, float3 f0, float metallic) {
    float4 r = r_val * float4(-1.0, -0.0275, -0.572, 0.022) +
               float4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * n_dot_v)) * r.x + r.y;
    float2 env = float2(-1.04, 1.04) * a004 + r.zw;
    return env.x * f0 + env.y * clamp(50.0 * f0.g, metallic, 1.0);
}

float3 apply_env(float3 refl, float r_val, float occlusion, float n_dot_v, float3 f0,
                 float metallic, float4 ssr) {
    float3 brdf = env_brdf(r_val, n_dot_v, f0, metallic);
    if (ssr.a < 0.0) {
        return refl * occlusion * brdf;
    }
    refl *= occlusion;
    float4 faded = ssr * smoothstep(0.0, 1.0, 1.0 - saturate((r_val - 0.6) / 0.1));
    refl = refl * (1.0 - faded.a) + faded.rgb;
    return refl * brdf;
}

float3 lit_color(VertexOutput input, float3 base, float3 normal, float3 geometry, float metallic,
                 float roughness, float3 emitted, float ao, float ao_direct, float4 ssr,
                 RayShadows rays, bool is_skin_look, float cavity_factor) {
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
    float dielectric = is_skin_look ? 0.028 : (0.16 * specular * specular);
    float3 f0 = lerp((float3)dielectric, base, metallic);
    Layers layers = material_layers(input, base, geometry, is_skin_look, cavity_factor);

    float3 diffuse_light = (float3)0.0;
    float3 specular_light = (float3)0.0;
    uint count = (uint)camera.w;
#ifdef CLUSTERED
    uint2 tile = (uint2)input.position.xy / kClusterSize;
    uint words = (uint)cluster.y;
    uint cell = (tile.y * (uint)cluster.x + tile.x) * cluster_stride();
    float depth = -(dot(input.world, camera_z.xyz) + camera_z.w);
    uint slice = (uint)clamp(depth * cluster.z, 0.0, (float)(kClusterSlices - 1u));
    uint range = load_cluster_word(cell + words + slice);
    uint first = range & 0xFFFFu;
    uint end = range >> 16u;
    uint word = first >> 5u;
    uint last_word = (end + 31u) >> 5u;
    uint mask = word < last_word ? load_cluster_word(cell + word) & range_mask(word, first, end) : 0u;
    uint i = 0u;
    [loop] while (true) {
        Light light;
        if (i < count) {
            light = lights[i];
            ++i;
        } else {
            while (mask == 0u && word + 1u < last_word) {
                ++word;
                mask = load_cluster_word(cell + word) & range_mask(word, first, end);
            }
            if (mask == 0u) {
                break;
            }
            uint bit = firstbitlow(mask);
            mask &= mask - 1u;
            light = load_cluster_light(word * 32u + bit);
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
    float3 reflected_skin2 = (float3)0.0;
    bool has_radiance_skin2 = false;
    if (sky.y != 0.0) {
        float3 bent = normal;
        if (layers.anisotropy != 0.0) {
            float3 direction = layers.anisotropy >= 0.0 ? layers.binormal : layers.tangent;
            float3 across = cross(direction, view);
            float3 anisotropic_normal = cross(across, direction);
            bent = normalize(lerp(normal, anisotropic_normal,
                                  abs(layers.anisotropy) * saturate(5.0 * roughness)));
        }
)hlsl",
R"hlsl(        float3 ray = reflect(-view, bent);
        ray = lerp(ray, bent, roughness * roughness);
        float horizon = min(1.0 + dot(ray, normal), 1.0);
        float3 turned = float3(dot(sky_rows[0].xyz, ray), dot(sky_rows[1].xyz, ray),
                               dot(sky_rows[2].xyz, ray));
        float3 texel = radiance_map.SampleLevel(radiance_sampler, turned,
                                                sqrt(roughness) * kRadianceMaxLevel).rgb;
        reflected = srgb_to_linear(texel) * horizon * horizon * sky.z;
        if (layers.skin_look) {
            float r2 = layers.skin_roughness_2;
            float3 ray2 = reflect(-view, normal);
            ray2 = lerp(ray2, normal, r2 * r2);
            float horizon2 = min(1.0 + dot(ray2, normal), 1.0);
            float3 turned2 = float3(dot(sky_rows[0].xyz, ray2), dot(sky_rows[1].xyz, ray2),
                                    dot(sky_rows[2].xyz, ray2));
            float3 texel2 = radiance_map.SampleLevel(radiance_sampler, turned2,
                                                     sqrt(r2) * kRadianceMaxLevel).rgb;
            reflected_skin2 = srgb_to_linear(texel2) * horizon2 * horizon2 * sky.z;
            has_radiance_skin2 = true;
        }
    }
    if (sky.x != 0.0 && !lightmapped && !captured) {
        float3 turned = float3(dot(sky_rows[0].xyz, normal), dot(sky_rows[1].xyz, normal),
                               dot(sky_rows[2].xyz, normal));
        float3 texel = radiance_map.SampleLevel(radiance_sampler, turned, kRadianceMaxLevel).rgb;
        ambient_light = lerp(ambient_light, srgb_to_linear(texel) * sky.z, sky.w);
    }
    if (sky.y != 0.0 && !layers.skin_look && layers.clearcoat > 0.0) {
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
    if (scene_voxel_gi.x != 0.0 && voxel_gi.x > 0.0 && !lightmapped && !captured) {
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
    if (layers.skin_look) {
        float3 lobe1 = apply_env(reflected, roughness, occlusion, n_dot_v, f0, metallic, ssr);
        float3 lobe2 = apply_env(has_radiance_skin2 ? reflected_skin2 : reflected,
                                 layers.skin_roughness_2, occlusion, n_dot_v, f0, metallic, ssr);
        reflected = lerp(lobe1, lobe2, layers.skin_lobe_mix) * layers.cavity_factor;
    } else {
        reflected = apply_env(reflected, roughness, occlusion, n_dot_v, f0, metallic, ssr);
    }

    ambient_light *= base * (1.0 - metallic);
    diffuse_light *= base * ao_direct * (1.0 - metallic);
    specular_light *= ao_direct;
    subsurface_light = emitted + diffuse_light + ambient_light;
    return diffuse_light + specular_light + reflected + emitted + ambient_light;
}

#if defined(VIS_BUFFER) && defined(VIS_MESH_BLEND)
float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    uint2 vis = vis_buffer.Load(int3((int2)position.xy, 0));
    if (vis.x != vis_params.x) {
        discard;
    }
    uint slot = vis_extra.x;
    return float4((float)(slot & 255u) / 255.0, (float)((slot >> 8u) & 255u) / 255.0, 0.0, 1.0);
}
#else
#if defined(VIS_BUFFER) && defined(MOTION_VECTORS)
struct PrepassOutput {
    float4 normal_roughness : SV_Target0;
    float4 motion : SV_Target1;
};
PrepassOutput fs_main(float4 position : SV_Position) {
    VertexOutput input;
    bool front;
    float2 uv_dx;
    float2 uv_dy;
    if (!decode_vis_fragment(position, input, front, uv_dx, uv_dy)) {
        discard;
    }
#elif defined(VIS_BUFFER)
float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    VertexOutput input;
    bool front;
    float2 uv_dx;
    float2 uv_dy;
    if (!decode_vis_fragment(position, input, front, uv_dx, uv_dy)) {
        discard;
    }
#elif defined(MOTION_VECTORS)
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
#ifdef VIS_BUFFER
    bool terrain = false;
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
    bool virtual_ground = false;
    if ((flags & kAlbedoTexture) != 0u) {
        texel = albedo_texture.SampleGrad(albedo_sampler, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kMetallicTexture) != 0u) {
        metallic_texel = metallic_texture.SampleGrad(metallic_sampler, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kRoughnessTexture) != 0u) {
        roughness_texel = roughness_texture.SampleGrad(roughness_sampler, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kEmissionTexture) != 0u) {
        emission_texel = emission_texture.SampleGrad(emission_sampler, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kNormalMap) != 0u) {
        mapped_texel = normal_texture.SampleGrad(normal_sampler, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kCavityTexture) != 0u) {
        normal_0 = ground_normal_0.SampleGrad(ground_normal_sampler_0, input.uv, uv_dx, uv_dy);
    }
    if ((flags & kDetailNormal) != 0u) {
        normal_1 = ground_normal_1.SampleGrad(ground_normal_sampler_1, input.uv * look_detail.y,
                                              uv_dx * look_detail.y, uv_dy * look_detail.y);
    }
#else
    bool terrain = (options.w & kTerrain) != 0u;
#ifdef SLASH_GLSL
    bool virtual_ground = false;
#define FIRST_UV (input.uv * terrain_uv.x)
    float4 texel = albedo_texture.Sample(albedo_sampler, input.uv);
    float4 metallic_texel = metallic_texture.Sample(metallic_sampler, input.uv);
    float4 roughness_texel = roughness_texture.Sample(roughness_sampler, input.uv);
    float4 emission_texel =
        emission_texture.Sample(emission_sampler, terrain ? FIRST_UV : input.uv);
    float4 mapped_texel =
        normal_texture.Sample(normal_sampler, terrain ? input.uv * terrain_uv.y : input.uv);
    float4 ground_2 = ground_texture_2.Sample(ground_sampler_2, input.uv * terrain_uv.z);
    float4 ground_3 = ground_texture_3.Sample(
        ground_sampler_3, terrain ? input.uv * terrain_uv.w : input.uv);
    float4 normal_0 = ground_normal_0.Sample(
        ground_normal_sampler_0, terrain ? FIRST_UV : input.uv);
#undef FIRST_UV
    float4 normal_1 = ground_normal_1.Sample(
        ground_normal_sampler_1, terrain ? input.uv * terrain_uv.y : input.uv * look_detail.y);
    float4 normal_2 = ground_normal_2.Sample(ground_normal_sampler_2, input.uv * terrain_uv.z);
    float4 normal_3 = ground_normal_3.Sample(ground_normal_sampler_3, input.uv * terrain_uv.w);
    uint flags = options.x;
#else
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
    bool virtual_ground = (options.w & kTerrainVirtual) != 0u;
    if (terrain) {
        float2 first_uv = virtual_ground ? input.uv * terrain_uv.xy + terrain_uv.zw
                                         : input.uv * terrain_uv.x;
        texel = albedo_texture.Sample(albedo_sampler, input.uv);
        roughness_texel = roughness_texture.Sample(roughness_sampler, input.uv);
        emission_texel = emission_texture.Sample(emission_sampler, first_uv);
        if (virtual_ground) {
            normal_0 = ground_normal_0.Sample(ground_normal_sampler_0, first_uv);
        } else {
)hlsl",
R"hlsl(            uint terrain_flags = options.w;
            metallic_texel = metallic_texture.Sample(metallic_sampler, input.uv);
            mapped_texel = normal_texture.Sample(normal_sampler, input.uv * terrain_uv.y);
            ground_2 = ground_texture_2.Sample(ground_sampler_2, input.uv * terrain_uv.z);
            ground_3 = ground_texture_3.Sample(ground_sampler_3, input.uv * terrain_uv.w);
            if ((terrain_flags & kTerrainNormals) != 0u) {
                normal_0 = ground_normal_0.Sample(ground_normal_sampler_0, first_uv);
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
        if ((flags & kScatterTexture) != 0u) {
            ground_3 = ground_texture_3.Sample(ground_sampler_3, input.uv);
        }
        if ((flags & kCavityTexture) != 0u) {
            normal_0 = ground_normal_0.Sample(ground_normal_sampler_0, input.uv);
        }
        if ((flags & kDetailNormal) != 0u) {
            normal_1 = ground_normal_1.Sample(ground_normal_sampler_1, input.uv * look_detail.y);
        }
    }
#endif
#endif

    float4 color = albedo * texel;
    if ((flags & kVertexColorAlbedo) != 0u) {
        color *= input.color;
    }
    float alpha = (flags & kHasAlpha) != 0u ? color.a : 1.0;
    if ((flags & kAlphaScissor) != 0u) {
        float threshold = asfloat(options.y);
#if !defined(NO_ALPHA_HASH) && !defined(VIS_BUFFER)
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
    bool is_skin_look = !terrain && look.x > 0.5 && look.x < 1.5;
    float detail_scale = 0.0;
    if (is_skin_look && (flags & kDetailNormal) != 0u && look_detail.x > 0.0) {
        float view_distance = length(camera.xyz - input.world);
        float fade_d = max(look_detail.z, 1e-4);
        float fade = 1.0 - saturate((view_distance - fade_d) / fade_d);
        detail_scale = look_detail.x * fade;
    }
    if (detail_scale > 0.0) {
        float3 base_ts = float3(0.0, 0.0, 1.0);
        if ((flags & kNormalMap) != 0u) {
            float3 mapped = mapped_texel.rgb;
            mapped.xy = mapped.xy * 2.0 - 1.0;
            mapped.z = sqrt(max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
            base_ts = normalize(lerp(base_ts, mapped, surface.w));
        }
        float3 dn = normal_1.rgb;
        dn.xy = dn.xy * 2.0 - 1.0;
        dn.z = sqrt(max(0.0, 1.0 - dot(dn.xy, dn.xy)));
        float3 detail_ts = normalize(float3(dn.xy * detail_scale, max(dn.z, 1e-4)));
        float3 t = base_ts + float3(0.0, 0.0, 1.0);
        float3 u = detail_ts * float3(-1.0, -1.0, 1.0);
        float3 rnm = normalize(t * dot(t, u) - u * t.z);
        float3 geom_n = normalize(normal);
        normal = normalize(input.tangent * rnm.x + input.binormal * rnm.y + geom_n * rnm.z);
    } else if ((flags & kNormalMap) != 0u) {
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
            emitted = srgb_to_linear(emission.rgb);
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
#ifdef GAME_SHADER
    bool skin_look_on = false;
    float cavity_factor = 1.0;
    float sss_alpha = sss_params.x;
#else
    bool skin_look_on = is_skin_look;
    float cavity = (skin_look_on && (flags & kCavityTexture) != 0u) ? normal_0.r : 1.0;
    float cavity_factor = skin_look_on ? (1.0 - look.w * (1.0 - cavity)) : 1.0;
    float sss_alpha = sss_params.x;
    if (skin_look_on && sss_params.x != 0.0 && look_detail.w > 0.0) {
        float scatter_scale = (flags & kScatterTexture) != 0u ? ground_3.r : 1.0;
        float d_mm = look_detail.w * 1000.0 * scatter_scale;
        sss_alpha = d_mm > 0.0 ? -(2.0 + d_mm) : 0.0;
    }
#endif
    float3 lit = base;
    if ((flags & kUnshaded) == 0u) {
        lit = lit_color(input, base, normal, geometry, metallic, roughness, emitted, ao,
                        ao_direct, ssr, rays, skin_look_on, cavity_factor);
    }
#ifdef GAME_LIGHT
    if ((flags & kHasAlpha) != 0u && (flags & kAlphaScissor) == 0u) {
        alpha = ALPHA;
    }
#endif
#ifdef VIS_BUFFER
    bool scatter = vis_extra.y != 0u;
    return finish(scatter ? subsurface_light : lit, scatter ? sss_alpha : alpha,
                  input.world, input.position.xy);
#elif defined(SUBSURFACE)
    return float4(finish(subsurface_light, 1.0, input.world, input.position.xy).rgb,
                  sss_alpha);
#else
    return finish(lit, alpha, input.world, input.position.xy);
#endif
#endif
}
#endif
)hlsl"};

}
// clang-format on
