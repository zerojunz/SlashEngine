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

const vec2 _1562[13] = vec2[](vec2(0.0), vec2(2.0, 0.0), vec2(-2.0, 0.0), vec2(0.0, 2.0), vec2(0.0, -2.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0), vec2(1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0));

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

float _11113;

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
} _592;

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
} _743;

layout(std140) uniform Shadows
{
    highp vec4 camera_z;
    highp vec4 filters;
    layout(row_major) DirectionalShadow directional_shadows[4];
    layout(row_major) PositionalShadow positional_shadows[16];
    highp vec4 virtual_shadow;
    uvec4 virtual_mask[8];
    uvec4 virtual_first[4];
} _1655;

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
    bool _5103 = (_743.options.w & 1u) != 0u;
    bool _5117 = (((!_5103) && (_743.look.x > 1.5)) && (_743.look.x < 2.5)) && (_743.look_detail.w < 0.5);
    highp vec2 _10613;
    highp vec2 _10614;
    highp float _10658;
    highp float _10690;
    highp vec3 _10708;
    if (_5117)
    {
        highp vec2 _6065;
        highp float _10608;
        highp float _10609;
        highp vec3 _10610;
        highp vec2 _10611;
        do
        {
            _6065 = vec2(clamp(v_uv.x, 0.0, 1.0) * 0.5, clamp(v_uv.y, 0.0, 1.0));
            highp float _6072 = clamp(_743.look_detail.x, 0.0500000007450580596923828125, 0.949999988079071044921875);
            if (_743.look_detail.w > 0.5)
            {
                highp float _6079 = v_uv.x - 0.75;
                highp float _6083 = v_uv.y - 0.5;
                _10611 = v_uv;
                _10610 = normalize(v_normal);
                _10609 = 0.0;
                _10608 = 1.0 - smoothstep(_6072 - 0.0199999995529651641845703125, _6072 + 0.0199999995529651641845703125, sqrt((17.361114501953125 * (_6079 * _6079)) + (4.34027862548828125 * (_6083 * _6083))));
                break;
            }
            highp float _6108 = max(_743.look_detail.z, 0.00200000009499490261077880859375);
            highp float _6111 = max(_743.look.z, 0.0005000000237487256526947021484375);
            highp float _6117 = max(_743.look_detail.y, 4.9999998736893758177757263183594e-05);
            highp vec2 _6123 = (v_uv - vec2(0.5)) * (4.0 * _6108);
            highp vec2 _6017 = _6123;
            highp float _6125 = length(_6123);
            highp vec3 _6138 = normalize(v_normal);
            highp vec3 _6142 = normalize(_592.camera.xyz - v_world);
            highp float _6145 = max(_743.look.y, 1.00010001659393310546875);
            highp float _6150 = clamp(dot(_6142, _6138), 0.0, 1.0);
            highp vec3 _6175 = (_6142 * ((-1.0) / _6145)) + (_6138 * (((1.0 / _6145) * _6150) - sqrt(max(0.0, 1.0 - ((1.0 / (_6145 * _6145)) * max(0.0, 1.0 - (_6150 * _6150)))))));
            highp float _6177 = 1.2999999523162841796875 * _6111;
            highp float _6181 = min(_6125, _6111 * 1.2869999408721923828125);
            highp vec3 _6199 = normalize(v_tangent - (_6138 * dot(v_tangent, _6138)));
            highp vec3 _6221 = normalize(((_6138 * sqrt(max(0.00999999977648258209228515625, 1.0 - ((_6181 * _6181) / (1.6899998188018798828125 * (_6111 * _6111)))))) - (_6199 * (_6017.x / _6177))) - (normalize(cross(_6138, _6199)) * (_6017.y / _6177)));
            highp vec3 _6229 = normalize(_6199 - (_6221 * dot(_6199, _6221)));
            highp float _6255 = sqrt(max((_6108 * _6108) - (_6111 * _6111), 0.0)) - sqrt(max((1.6899998188018798828125 * (_6111 * _6111)) - (_6111 * _6111), 0.0));
            highp float _6258 = _6255 + _6177;
            highp float _6261 = max(0.0005000000237487256526947021484375, _6111 - 0.00025000001187436282634735107421875);
            highp float _6267 = max(_6108 - 0.0003000000142492353916168212890625, _6261 + 4.9999998736893758177757263183594e-05);
            highp float _6273 = max(_6177 - 0.0003000000142492353916168212890625, _6261 + 4.9999998736893758177757263183594e-05);
            highp float _6301 = min(min((_6258 - max(_743.look.w, 0.00019999999494757503271102905273438)) - 0.0003000000142492353916168212890625, sqrt(max((_6267 * _6267) - (_6261 * _6261), 0.0))), _6255 + sqrt(max((_6273 * _6273) - (_6261 * _6261), 0.0)));
            highp float _6307 = min(_6301 + 0.0003000000142492353916168212890625, _6258 - 0.0003000000142492353916168212890625);
            highp float _6340 = max(0.00019999999494757503271102905273438, (_6255 + sqrt(max(0.0, (1.6899998188018798828125 * (_6111 * _6111)) - (_6181 * _6181)))) - (_6307 + ((_6301 - _6307) * min(_6125 / _6261, 1.0)))) / max(-dot(_6175, _6221), 0.20000000298023223876953125);
            highp float _6359 = (_6017.x + (dot(_6175, _6229) * _6340)) / _6111;
            highp float _6362 = (_6017.y + (dot(_6175, normalize(cross(_6221, _6229))) * _6340)) / _6111;
            _10611 = vec2(clamp(0.75 + (0.23999999463558197021484375 * _6359), 0.50499999523162841796875, 0.99500000476837158203125), clamp(0.5 + (0.4799999892711639404296875 * _6362), 0.004999999888241291046142578125, 0.99500000476837158203125));
            _10610 = _6221;
            _10609 = smoothstep(_6111 - (0.5 * _6117), _6111 + (0.5 * _6117), _6125);
            _10608 = 1.0 - smoothstep(_6072 - 0.0199999995529651641845703125, _6072 + 0.0199999995529651641845703125, sqrt((_6359 * _6359) + (_6362 * _6362)));
            break;
        } while(false);
        _10708 = _10610;
        _10690 = _10609;
        _10658 = _10608;
        _10614 = _10611;
        _10613 = _6065;
    }
    else
    {
        _10708 = normalize(v_normal);
        _10690 = 0.0;
        _10658 = 0.0;
        _10614 = v_uv;
        _10613 = v_uv;
    }
    highp vec4 _5148 = texture(albedo_texture, v_uv);
    highp vec4 _5152 = textureLod(albedo_texture, _10613, 0.0);
    bvec4 _5156 = bvec4(_5117);
    highp vec4 _5157 = vec4(_5156.x ? _5152.x : _5148.x, _5156.y ? _5152.y : _5148.y, _5156.z ? _5152.z : _5148.z, _5156.w ? _5152.w : _5148.w);
    highp vec4 _5161 = textureLod(albedo_texture, _10614, 0.0);
    highp vec4 _5165 = texture(metallic_texture, v_uv);
    highp vec4 _5169 = texture(roughness_texture, v_uv);
    highp vec2 _5176 = v_uv * _743.terrain_uv.x;
    bvec2 _5179 = bvec2(_5103);
    highp vec4 _5181 = texture(emission_texture, vec2(_5179.x ? _5176.x : v_uv.x, _5179.y ? _5176.y : v_uv.y));
    highp vec2 _5188 = v_uv * _743.terrain_uv.y;
    bvec2 _5191 = bvec2(_5103);
    highp vec4 _5193 = texture(normal_texture, vec2(_5191.x ? _5188.x : v_uv.x, _5191.y ? _5188.y : v_uv.y));
    highp vec4 _5200 = texture(ground_texture_2, v_uv * _743.terrain_uv.z);
    highp vec2 _5207 = v_uv * _743.terrain_uv.w;
    bvec2 _5210 = bvec2(_5103);
    highp vec4 _5212 = texture(ground_texture_3, vec2(_5210.x ? _5207.x : v_uv.x, _5210.y ? _5207.y : v_uv.y));
    highp vec2 _5219 = v_uv * _743.terrain_uv.x;
    bvec2 _5222 = bvec2(_5103);
    highp vec4 _5224 = texture(ground_normal_0, vec2(_5222.x ? _5219.x : v_uv.x, _5222.y ? _5219.y : v_uv.y));
    highp vec4 _4983 = _5224;
    highp vec2 _5231 = v_uv * _743.terrain_uv.y;
    highp vec2 _5236 = v_uv * _743.look_detail.y;
    bvec2 _5237 = bvec2(_5103);
    highp vec4 _5239 = texture(ground_normal_1, vec2(_5237.x ? _5231.x : _5236.x, _5237.y ? _5231.y : _5236.y));
    highp vec4 _5246 = texture(ground_normal_2, v_uv * _743.terrain_uv.z);
    highp vec4 _5253 = texture(ground_normal_3, v_uv * _743.terrain_uv.w);
    highp vec4 _4988 = _743.albedo * _5157;
    if ((_743.options.x & 2u) != 0u)
    {
        _4988 *= v_color;
    }
    highp float _5274 = ((_743.options.x & 64u) != 0u) ? _4988.w : 1.0;
    highp float _10849;
    if ((_743.options.x & 4u) != 0u)
    {
        if (_5274 < uintBitsToFloat(_743.options.y))
        {
            discard;
        }
        _10849 = 1.0;
    }
    else
    {
        _10849 = _5274;
    }
    highp vec3 _4991 = vec3(0.0);
    highp vec3 _4992 = vec3(0.0);
    highp vec3 _10674;
    highp float _10740;
    highp float _10756;
    if (_5103)
    {
        highp vec4 _5001[4] = vec4[](_5224, _5239, _5246, _5253);
        highp vec4 _5002[4] = vec4[](_5181, _5193, _5200, _5212);
        highp vec4 _6440 = (vec4(_5002[0].w, _5002[1].w, _5002[2].w, _5002[3].w) + _5165) * smoothstep(vec4(0.0), vec4(0.0500000007450580596923828125), _5165);
        highp vec4 _6430 = _6440;
        highp vec4 _6431 = _6440 + vec4(0.20000000298023223876953125);
        _6431.x -= max(_6430.y, max(_6430.z, _6430.w));
        _6431.y -= max(_6430.x, max(_6430.z, _6430.w));
        _6431.z -= max(_6430.y, max(_6430.x, _6430.w));
        _6431.w -= max(_6430.y, max(_6430.z, _6430.x));
        highp vec4 _6496 = clamp(_6431, vec4(0.0), vec4(1.0));
        bvec4 _5355 = bvec4((_743.options.w & 2u) != 0u);
        highp vec4 _5004 = vec4(_5355.x ? _6496.x : _5165.x, _5355.y ? _6496.y : _5165.y, _5355.z ? _6496.z : _5165.z, _5355.w ? _6496.w : _5165.w);
        highp float _5368 = max(((_5004.x + _5004.y) + _5004.z) + _5004.w, 9.9999999747524270787835121154785e-07);
        bvec4 _5382 = bvec4((_743.options.w & 16u) != 0u);
        highp vec4 _5383 = vec4(_5382.x ? _5001[0u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _5382.y ? _5001[0u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _5382.z ? _5001[0u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _5382.w ? _5001[0u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        highp vec4 _5011 = _5383;
        highp float _5388 = _5004.x / _5368;
        highp vec3 _6508 = _5002[0u].xyz * ((_5002[0u].xyz * ((_5002[0u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _5403 = bvec3((_743.options.w & 256u) != 0u);
)glsl",
R"glsl(        highp float _5419 = _5011.w;
        highp vec3 _6509 = (_5383.xzy * 2.0) - vec3(1.0);
        _6509.z = -_6509.z;
        _4992 += (_6509 * _5388);
        bvec4 _11380 = bvec4((_743.options.w & 32u) != 0u);
        highp vec4 _11381 = vec4(_11380.x ? _5001[1u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _11380.y ? _5001[1u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _11380.z ? _5001[1u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _11380.w ? _5001[1u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _5011 = _11381;
        highp float _11384 = _5004.y / _5368;
        highp vec3 _11400 = _5002[1u].xyz * ((_5002[1u].xyz * ((_5002[1u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _11401 = bvec3((_743.options.w & 512u) != 0u);
        highp float _11412 = _5011.w;
        _6509 = (_11381.xzy * 2.0) - vec3(1.0);
        _6509.z = -_6509.z;
        _4992 += (_6509 * _11384);
        bvec4 _11441 = bvec4((_743.options.w & 64u) != 0u);
        highp vec4 _11442 = vec4(_11441.x ? _5001[2u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _11441.y ? _5001[2u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _11441.z ? _5001[2u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _11441.w ? _5001[2u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _5011 = _11442;
        highp float _11445 = _5004.z / _5368;
        highp vec3 _11461 = _5002[2u].xyz * ((_5002[2u].xyz * ((_5002[2u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _11462 = bvec3((_743.options.w & 1024u) != 0u);
        highp float _11473 = _5011.w;
        _6509 = (_11442.xzy * 2.0) - vec3(1.0);
        _6509.z = -_6509.z;
        _4992 += (_6509 * _11445);
        bvec4 _11502 = bvec4((_743.options.w & 128u) != 0u);
        highp vec4 _11503 = vec4(_11502.x ? _5001[3u].x : vec4(0.5, 0.5, 1.0, 1.0).x, _11502.y ? _5001[3u].y : vec4(0.5, 0.5, 1.0, 1.0).y, _11502.z ? _5001[3u].z : vec4(0.5, 0.5, 1.0, 1.0).z, _11502.w ? _5001[3u].w : vec4(0.5, 0.5, 1.0, 1.0).w);
        _5011 = _11503;
        highp float _11506 = _5004.w / _5368;
        highp vec3 _11522 = _5002[3u].xyz * ((_5002[3u].xyz * ((_5002[3u].xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        bvec3 _11523 = bvec3((_743.options.w & 2048u) != 0u);
        _6509 = (_11503.xzy * 2.0) - vec3(1.0);
        _6509.z = -_6509.z;
        _4992 += (_6509 * _11506);
        _4991 = normalize((_5169.xyz * 2.0) - vec3(1.0));
        _10756 = _743.surface.y * ((((_5419 * _5388) + (_11412 * _11384)) + (_11473 * _11445)) + (_5011.w * _11506));
        _10740 = _743.surface.x;
        _10674 = (_743.albedo.xyz * ((_743.albedo.xyz * ((_743.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * (((((vec3(_5403.x ? _5002[0u].xyz.x : _6508.x, _5403.y ? _5002[0u].xyz.y : _6508.y, _5403.z ? _5002[0u].xyz.z : _6508.z) * mix(vec3(1.0), _5157.xyz, vec3(_743.terrain_opacity.x))) * _5388) + ((vec3(_11401.x ? _5002[1u].xyz.x : _11400.x, _11401.y ? _5002[1u].xyz.y : _11400.y, _11401.z ? _5002[1u].xyz.z : _11400.z) * mix(vec3(1.0), _5157.xyz, vec3(_743.terrain_opacity.y))) * _11384)) + ((vec3(_11462.x ? _5002[2u].xyz.x : _11461.x, _11462.y ? _5002[2u].xyz.y : _11461.y, _11462.z ? _5002[2u].xyz.z : _11461.z) * mix(vec3(1.0), _5157.xyz, vec3(_743.terrain_opacity.z))) * _11445)) + ((vec3(_11523.x ? _5002[3u].xyz.x : _11522.x, _11523.y ? _5002[3u].xyz.y : _11522.y, _11523.z ? _5002[3u].xyz.z : _11522.z) * mix(vec3(1.0), _5157.xyz, vec3(_743.terrain_opacity.w))) * _11506));
    }
    else
    {
        highp vec3 _10675;
        if ((_743.options.x & 2048u) != 0u)
        {
            highp vec3 _5463 = (_743.albedo.xyz * ((_743.albedo.xyz * ((_743.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5157.xyz;
            highp vec3 _10676;
            if ((_743.options.x & 2u) != 0u)
            {
                _10676 = _5463 * (v_color.xyz * ((v_color.xyz * ((v_color.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125)));
            }
            else
            {
                _10676 = _5463;
            }
            _10675 = _10676;
        }
        else
        {
            _10675 = _4988.xyz * ((_4988.xyz * ((_4988.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
        }
        _10756 = _743.surface.y * dot(_5169, _743.roughness_channel);
        _10740 = _743.surface.x * dot(_5165, _743.metallic_channel);
        _10674 = _10675;
    }
    highp vec3 _5022 = normalize(vec3(_4991.x + _4992.x, _4991.y, _4991.z + _4992.z));
    highp vec3 _6589 = normalize(((v_tangent * _5022.x) + (v_normal * _5022.y)) - (v_binormal * _5022.z));
    bvec3 _5515 = bvec3(_5103);
    highp vec3 _5516 = vec3(_5515.x ? _6589.x : v_normal.x, _5515.y ? _6589.y : v_normal.y, _5515.z ? _6589.z : v_normal.z);
    highp vec3 _10620;
    if (((_743.options.x & 32u) != 0u) && (!gl_FrontFacing))
    {
        _10620 = -_5516;
    }
    else
    {
        _10620 = _5516;
    }
    bool _5536 = ((!_5103) && (_743.look.x > 0.5)) && (_743.look.x < 1.5);
    highp float _10618;
    if ((_5536 && ((_743.options.x & 262144u) != 0u)) && (_743.look_detail.x > 0.0))
    {
        highp float _5556 = max(_743.look_detail.z, 9.9999997473787516355514526367188e-05);
        _10618 = _743.look_detail.x * (1.0 - clamp((length(_592.camera.xyz - v_world) - _5556) / _5556, 0.0, 1.0));
    }
    else
    {
        _10618 = 0.0;
    }
    highp vec3 _10627;
    if (_10618 > 0.0)
    {
        highp vec3 _10622;
        if ((_743.options.x & 16u) != 0u)
        {
            highp vec3 _5029 = _5193.xyz;
            highp vec2 _5582 = (_5193.xy * 2.0) - vec2(1.0);
            _5029.x = _5582.x;
            _5029.y = _5582.y;
            _5029.z = sqrt(max(0.0, 1.0 - dot(_5029.xy, _5029.xy)));
            _10622 = normalize(mix(vec3(0.0, 0.0, 1.0), _5029, vec3(_743.surface.w)));
        }
        else
        {
            _10622 = vec3(0.0, 0.0, 1.0);
        }
        highp vec3 _5030 = _5239.xyz;
        highp vec2 _5610 = (_5239.xy * 2.0) - vec2(1.0);
        _5030.x = _5610.x;
        _5030.y = _5610.y;
        _5030.z = sqrt(max(0.0, 1.0 - dot(_5030.xy, _5030.xy)));
        highp vec3 _5636 = _10622 + vec3(0.0, 0.0, 1.0);
        highp vec3 _5032 = _5636;
        highp vec3 _5638 = normalize(vec3(_5030.xy * _10618, max(_5030.z, 9.9999997473787516355514526367188e-05))) * vec3(-1.0, -1.0, 1.0);
        highp vec3 _5034 = normalize((_5636 * dot(_5636, _5638)) - (_5638 * _5032.z));
        _10627 = normalize(((v_tangent * _5034.x) + (v_binormal * _5034.y)) + (normalize(_10620) * _5034.z));
    }
    else
    {
        highp vec3 _10628;
        if ((_743.options.x & 16u) != 0u)
        {
            highp vec3 _5036 = _5193.xyz;
            highp vec2 _5680 = (_5193.xy * 2.0) - vec2(1.0);
            _5036.x = _5680.x;
            _5036.y = _5680.y;
            _5036.z = sqrt(max(0.0, 1.0 - dot(_5036.xy, _5036.xy)));
            _10628 = normalize(mix(_10620, ((v_tangent * _5036.x) + (v_binormal * _5036.y)) + (_10620 * _5036.z), vec3(_743.surface.w)));
        }
        else
        {
            _10628 = normalize(_10620);
        }
        _10627 = _10628;
    }
    highp vec3 _10764;
    if ((_743.options.x & 1u) == 0u)
    {
        highp vec3 _10765;
        if ((_743.options.x & 4096u) != 0u)
        {
            highp vec3 _6601 = _743.emission.xyz * ((_743.emission.xyz * ((_743.emission.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
            highp vec3 _10625;
            if ((_743.options.x & 8u) != 0u)
            {
                _10625 = _6601 + _5181.xyz;
            }
            else
            {
                _10625 = _6601;
            }
            _10765 = _10625 * _743.emission.w;
        }
        else
        {
            highp vec3 _10624;
            if ((_743.options.x & 8u) != 0u)
            {
                _10624 = _743.emission.xyz + _5181.xyz;
            }
            else
            {
                _10624 = _743.emission.xyz;
            }
            _10765 = (_10624 * ((_10624 * ((_10624 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _743.emission.w;
        }
        _10764 = _10765;
    }
    else
    {
        _10764 = vec3(0.0);
    }
    highp vec3 _5042 = _4991;
    highp vec3 _6633 = normalize(((v_tangent * _5042.x) + (v_normal * _5042.y)) - (v_binormal * _5042.z));
    highp vec3 _5772 = normalize(v_normal);
    bvec3 _5773 = bvec3(_5103);
    highp vec3 _5774 = vec3(_5773.x ? _6633.x : _5772.x, _5773.y ? _6633.y : _5772.y, _5773.z ? _6633.z : _5772.z);
    bool _5800 = ((!_5103) && (_743.look.x > 2.5)) && (_743.look.x < 3.5);
    highp float _5821 = _5536 ? (1.0 - (_743.look.w * (1.0 - ((_5536 && ((_743.options.x & 131072u) != 0u)) ? _4983.x : 1.0)))) : 1.0;
    highp vec3 _10724;
    highp float _10747;
    bool _10768;
    highp float _10771;
    highp float _10774;
    highp float _10777;
    bool _10780;
    highp vec3 _10784;
    if (((!_5103) && (_743.look.x > 1.5)) && (_743.look.x < 2.5))
    {
        highp vec3 _10725;
        highp float _10748;
        highp float _10772;
        highp float _10775;
        highp float _10778;
        bool _10781;
        highp vec3 _10785;
        if (_743.look_detail.w > 0.5)
        {
            highp float _10718;
            do
            {
                highp float _6700 = clamp(_743.look_detail.x, 0.0500000007450580596923828125, 0.949999988079071044921875);
                if (_743.look_detail.w > 0.5)
                {
                    highp float _6707 = v_uv.x - 0.75;
                    highp float _6711 = v_uv.y - 0.5;
                    _10718 = 1.0 - smoothstep(_6700 - 0.0199999995529651641845703125, _6700 + 0.0199999995529651641845703125, sqrt((17.361114501953125 * (_6707 * _6707)) + (4.34027862548828125 * (_6711 * _6711))));
                    break;
                }
                highp float _6736 = max(_743.look_detail.z, 0.00200000009499490261077880859375);
                highp float _6739 = max(_743.look.z, 0.0005000000237487256526947021484375);
                highp vec2 _6751 = (v_uv - vec2(0.5)) * (4.0 * _6736);
                highp vec2 _6645 = _6751;
                highp float _6753 = length(_6751);
                highp vec3 _6766 = normalize(v_normal);
                highp vec3 _6770 = normalize(_592.camera.xyz - v_world);
                highp float _6773 = max(_743.look.y, 1.00010001659393310546875);
                highp float _6778 = clamp(dot(_6770, _6766), 0.0, 1.0);
                highp vec3 _6803 = (_6770 * ((-1.0) / _6773)) + (_6766 * (((1.0 / _6773) * _6778) - sqrt(max(0.0, 1.0 - ((1.0 / (_6773 * _6773)) * max(0.0, 1.0 - (_6778 * _6778)))))));
                highp float _6805 = 1.2999999523162841796875 * _6739;
                highp float _6809 = min(_6753, _6739 * 1.2869999408721923828125);
                highp vec3 _6827 = normalize(v_tangent - (_6766 * dot(v_tangent, _6766)));
                highp vec3 _6849 = normalize(((_6766 * sqrt(max(0.00999999977648258209228515625, 1.0 - ((_6809 * _6809) / (1.6899998188018798828125 * (_6739 * _6739)))))) - (_6827 * (_6645.x / _6805))) - (normalize(cross(_6766, _6827)) * (_6645.y / _6805)));
                highp vec3 _6857 = normalize(_6827 - (_6849 * dot(_6827, _6849)));
                highp float _6883 = sqrt(max((_6736 * _6736) - (_6739 * _6739), 0.0)) - sqrt(max((1.6899998188018798828125 * (_6739 * _6739)) - (_6739 * _6739), 0.0));
                highp float _6886 = _6883 + _6805;
                highp float _6889 = max(0.0005000000237487256526947021484375, _6739 - 0.00025000001187436282634735107421875);
)glsl",
R"glsl(                highp float _6895 = max(_6736 - 0.0003000000142492353916168212890625, _6889 + 4.9999998736893758177757263183594e-05);
                highp float _6901 = max(_6805 - 0.0003000000142492353916168212890625, _6889 + 4.9999998736893758177757263183594e-05);
                highp float _6929 = min(min((_6886 - max(_743.look.w, 0.00019999999494757503271102905273438)) - 0.0003000000142492353916168212890625, sqrt(max((_6895 * _6895) - (_6889 * _6889), 0.0))), _6883 + sqrt(max((_6901 * _6901) - (_6889 * _6889), 0.0)));
                highp float _6935 = min(_6929 + 0.0003000000142492353916168212890625, _6886 - 0.0003000000142492353916168212890625);
                highp float _6968 = max(0.00019999999494757503271102905273438, (_6883 + sqrt(max(0.0, (1.6899998188018798828125 * (_6739 * _6739)) - (_6809 * _6809)))) - (_6935 + ((_6929 - _6935) * min(_6753 / _6889, 1.0)))) / max(-dot(_6803, _6849), 0.20000000298023223876953125);
                highp float _6987 = (_6645.x + (dot(_6803, _6857) * _6968)) / _6739;
                highp float _6990 = (_6645.y + (dot(_6803, normalize(cross(_6849, _6857))) * _6968)) / _6739;
                _10718 = 1.0 - smoothstep(_6700 - 0.0199999995529651641845703125, _6700 + 0.0199999995529651641845703125, sqrt((_6987 * _6987) + (_6990 * _6990)));
                break;
            } while(false);
            _10785 = _10627;
            _10781 = false;
            _10778 = 0.85000002384185791015625;
            _10775 = 0.4199999868869781494140625;
            _10772 = 0.0280000008642673492431640625;
            _10748 = 0.2199999988079071044921875;
            _10725 = mix(_10674, vec3(0.0199999995529651641845703125), vec3(_10718));
        }
        else
        {
            highp vec3 _5864 = (_743.albedo.xyz * ((_743.albedo.xyz * ((_743.albedo.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _5161.xyz;
            highp vec3 _5870 = _743.albedo.xyz * _5161.xyz;
            highp vec3 _7043 = _5870 * ((_5870 * ((_5870 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125));
            bvec3 _5872 = bvec3((_743.options.x & 2048u) != 0u);
            highp vec3 _5873 = vec3(_5872.x ? _5864.x : _7043.x, _5872.y ? _5864.y : _7043.y, _5872.z ? _5864.z : _7043.z);
            highp vec3 _10648;
            if ((_743.options.x & 2u) != 0u)
            {
                _10648 = _5873 * (v_color.xyz * ((v_color.xyz * ((v_color.xyz * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125)));
            }
            else
            {
                _10648 = _5873;
            }
            highp float _5898 = max(_743.look.y, 1.00010001659393310546875);
            highp float _5903 = (_5898 - 1.0) / (_5898 + 1.0);
            _10785 = normalize(mix(_10708, _10627, vec3(_10690)));
            _10781 = _10690 < 1.0;
            _10778 = 0.85000002384185791015625 * _10690;
            _10775 = mix(0.0199999995529651641845703125, 0.4199999868869781494140625, _10690);
            _10772 = mix(_5903 * _5903, 0.0280000008642673492431640625, _10690);
            _10748 = mix(0.0199999995529651641845703125, 0.180000007152557373046875, _10690);
            _10725 = mix(mix(_10648, vec3(0.0199999995529651641845703125), vec3(_10658)), _10674, vec3(_10690));
        }
        _10784 = _10785;
        _10780 = _10781;
        _10777 = _10778;
        _10774 = _10775;
        _10771 = _10772;
        _10768 = true;
        _10747 = _10748;
        _10724 = _10725;
    }
    else
    {
        highp float _10749;
        highp float _10773;
        if (_5800)
        {
            _10773 = 0.04500000178813934326171875;
            _10749 = 0.2199999988079071044921875;
        }
        else
        {
            _10773 = _5536 ? 0.0280000008642673492431640625 : ((0.1599999964237213134765625 * _743.surface.z) * _743.surface.z);
            _10749 = _10756;
        }
        _10784 = _10627;
        _10780 = false;
        _10777 = _743.look.z;
        _10774 = _743.look.y;
        _10771 = _10773;
        _10768 = _5536;
        _10747 = _10749;
        _10724 = _10674;
    }
    highp vec3 _10838;
    if ((_743.options.x & 1u) == 0u)
    {
        bool _7151 = (_743.options.x & 256u) != 0u;
        bool _7155 = (_743.options.x & 512u) != 0u;
        highp vec3 _7162 = normalize(_592.camera.xyz - v_world);
        highp vec3 _7168 = mix(vec3(_10771), _10724, vec3(_10740));
        bool _7645 = (!_5800) && (_743.sss_params.x < 0.0);
        highp vec4 _7661 = vec4(_743.sss_transmittance.xyz, _743.sss_transmittance.w * abs(_743.sss_params.x));
        highp vec3 _10788;
        highp vec3 _10790;
        if (_743.voxel_gi.w != 0.0)
        {
            highp vec3 _7687 = normalize(v_tangent);
            highp vec3 _7690 = normalize(v_binormal);
            highp vec3 _10789;
            highp vec3 _10791;
            if (_743.voxel_gi.w > 0.00999999977648258209228515625)
            {
                highp vec2 _7615 = vec2(1.0, 0.0039215688593685626983642578125);
                _10791 = normalize((_7687 * _7615.x) + (_7690 * _7615.y));
                _10789 = normalize((_7687 * (-_7615.y)) + (_7690 * _7615.x));
            }
            else
            {
                _10791 = _7687;
                _10789 = _7690;
            }
            _10790 = _10791;
            _10788 = _10789;
        }
        else
        {
            _10790 = vec3(0.0);
            _10788 = vec3(0.0);
        }
        uint _7182 = uint(_592.camera.w);
        highp vec3 _10822;
        highp vec3 _10833;
        _10833 = vec3(0.0);
        _10822 = vec3(0.0);
        highp vec3 _11145;
        highp vec3 _11146;
        highp float _11334;
        highp float _11099;
        for (uint _10792 = 0u; _10792 < _7182; _11099 = _11334, _10833 = _11146, _10822 = _11145, _10792++)
        {
            highp vec4 _10396 = _592.lights[_10792].position;
            highp vec4 _10397 = _592.lights[_10792].direction;
            highp vec4 _10398 = _592.lights[_10792].color;
            highp vec4 _10399 = _592.lights[_10792].params;
            highp vec4 _10400 = _592.lights[_10792].shadow;
            do
            {
                if ((uint(_10399.w) & _743.options.z) == 0u)
                {
                    _11334 = _11099;
                    _11146 = _10833;
                    _11145 = _10822;
                    break;
                }
                if (((uint(_10400.y) & 1u) != 0u) && ((_743.options.x & 256u) != 0u))
                {
                    _11334 = _11099;
                    _11146 = _10833;
                    _11145 = _10822;
                    break;
                }
                bool _7794 = _10397.w == 0.0;
                highp vec3 _7799 = _592.lights[_10792].position.xyz - v_world;
                highp vec3 _7804 = normalize(_592.lights[_10792].direction.xyz);
                highp vec3 _7806 = normalize(_7799);
                bvec3 _7807 = bvec3(_7794);
                highp vec3 _7808 = vec3(_7807.x ? _7804.x : _7806.x, _7807.y ? _7804.y : _7806.y, _7807.z ? _7804.z : _7806.z);
                highp float _10889;
                if (!_7794)
                {
                    highp float _7813 = length(_7799);
                    highp float _7897 = _7813 * _10396.w;
                    highp float _7900 = _7897 * _7897;
                    highp float _7906 = max(1.0 - (_7900 * _7900), 0.0);
                    highp float _7916 = (_7906 * _7906) * pow(max(_7813, 9.9999997473787516355514526367188e-05), -_10399.x);
                    highp float _10890;
                    if (_10397.w == 2.0)
                    {
                        _10890 = _7916 * (1.0 - pow(max(9.9999997473787516355514526367188e-05, (1.0 - max(dot(-normalize(_7799), _592.lights[_10792].direction.xyz), _10399.y)) / (1.0 - _10399.y)), _10399.z));
                    }
                    else
                    {
                        _10890 = _7916;
                    }
                    _10889 = _10890;
                }
                else
                {
                    _10889 = 1.0;
                }
                highp float _7852 = _743.lightmap.z * _10889;
                highp float _10943;
                highp float _11343;
                if ((_10400.w >= 0.0) && (_10400.x >= 0.0))
                {
                    uint _7865 = uint(_10400.x);
                    highp float _10929;
                    highp float _11095;
                    do
                    {
                        uint _10897;
                        highp float _10908;
                        highp float _10919;
                        uint _11022;
                        highp vec3 _11032;
                        uint _11042;
                        highp vec3 _11051;
                        highp float _11068;
                        if (_7794)
                        {
                            highp float _7980 = dot(v_world, _1655.camera_z.xyz) + _1655.camera_z.w;
                            highp vec4 _7930 = _1655.directional_shadows[_7865].splits;
                            uint _7995 = uint(_1655.directional_shadows[_7865].params.w);
                            highp float _7997 = -_7980;
                            uint _10898;
                            highp float _10909;
                            uint _11043;
                            if (_7995 > 1u)
                            {
                                uint _10899;
                                highp float _10910;
                                uint _11044;
                                if (!(_7997 < _7930[_7995 - 1u]))
                                {
                                    _11044 = 0u;
                                    _10910 = 0.0;
                                    _10899 = 0u;
                                }
                                else
                                {
                                    uint _10893;
                                    _10893 = 0u;
                                    uint _8027;
                                    for (; ((_10893 + 1u) < _7995) && (!(_7997 < _7930[_10893])); _10893 = _8027)
                                    {
                                        _8027 = _10893 + uint(1);
                                    }
                                    uint _10900;
                                    highp float _10911;
                                    if ((_1655.directional_shadows[_7865].options.x != 0.0) && ((_10893 + 1u) < _7995))
                                    {
                                        highp float _8046 = (_10893 == 0u) ? 0.0 : _7930[_10893 - 1u];
                                        highp float _10894;
                                        do
                                        {
                                            if (_8046 == _7930[_10893])
                                            {
                                                _10894 = (_7997 < _8046) ? 0.0 : 1.0;
                                                break;
                                            }
                                            highp float _8284 = clamp((_7997 - _8046) / (_7930[_10893] - _8046), 0.0, 1.0);
                                            _10894 = (_8284 * _8284) * (3.0 - (2.0 * _8284));
                                            break;
                                        } while(false);
                                        _10911 = _10894;
                                        _10900 = 2u;
                                    }
                                    else
                                    {
                                        _10911 = 0.0;
                                        _10900 = 1u;
                                    }
)glsl",
R"glsl(                                    _11044 = _10893;
                                    _10910 = _10911;
                                    _10899 = _10900;
                                }
                                _11043 = _11044;
                                _10909 = _10910;
                                _10898 = _10899;
                            }
                            else
                            {
                                _11043 = 0u;
                                _10909 = 0.0;
                                _10898 = 1u;
                            }
                            _11068 = _1655.filters.x;
                            _11051 = _5774 * (1.0 - max(0.0, -dot(_7808, _5774)));
                            _11042 = _11043;
                            _11032 = v_world;
                            _11022 = 0u;
                            _10919 = _7980;
                            _10908 = _10909;
                            _10897 = _10898;
                        }
                        else
                        {
                            highp vec4 _7937 = _1655.positional_shadows[_7865].params;
                            highp vec3 _8065 = _1655.positional_shadows[_7865].position.xyz - v_world;
                            highp float _8067 = length(_8065);
                            highp vec3 _8085 = v_world + (_5774 * (((1.0 - abs(dot(_5774, _8065 / vec3(_8067)))) * _7937.x) * _8067));
                            uint _11028;
                            if (_7937.w > 1.5)
                            {
                                highp vec3 _8099 = (vec4(_8085, 1.0) * spvWorkaroundRowMajor(_1655.positional_shadows[_7865].light)).xyz;
                                highp vec3 _7941 = _8099;
                                highp vec3 _7942 = abs(_8099);
                                uint _11029;
                                if ((_7942.x >= _7942.y) && (_7942.x >= _7942.z))
                                {
                                    _11029 = (_7941.x > 0.0) ? 0u : 1u;
                                }
                                else
                                {
                                    uint _11030;
                                    if (_7942.y >= _7942.z)
                                    {
                                        _11030 = (_7941.y < 0.0) ? 2u : 3u;
                                    }
                                    else
                                    {
                                        _11030 = (_7941.z > 0.0) ? 4u : 5u;
                                    }
                                    _11029 = _11030;
                                }
                                _11028 = _11029;
                            }
                            else
                            {
                                _11028 = 0u;
                            }
                            _11068 = _1655.filters.y;
                            _11051 = vec3(0.0);
                            _11042 = 0u;
                            _11032 = _8085;
                            _11022 = _11028;
                            _10919 = 0.0;
                            _10908 = 0.0;
                            _10897 = 1u;
                        }
                        highp float _10905;
                        highp float _10906;
                        _11095 = _11099;
                        _10906 = 1.0;
                        _10905 = 1.0;
                        highp float _11091;
                        highp float _11231;
                        highp float _11239;
                        for (uint _10895 = 0u; _10895 < _10897; _11095 = _11091, _10906 = _11239, _10905 = _11231, _10895++)
                        {
                            highp vec3 _11060;
                            highp mat4 _11061;
                            highp float _11065;
                            highp vec4 _11079;
                            if (_7794)
                            {
                                uint _8159 = _11042 + _10895;
                                _11079 = vec4(-2.0, -2.0, 3.0, 3.0);
                                _11065 = _1655.directional_shadows[_7865].options.y;
                                _11061 = spvWorkaroundRowMajor(_1655.directional_shadows[_7865].matrices[_8159]);
                                _11060 = v_world + (_11051 * _1655.directional_shadows[_7865].normal_bias[_8159]);
                            }
                            else
                            {
                                _11079 = _1655.positional_shadows[_7865].rects[_11022];
                                _11065 = _1655.positional_shadows[_7865].params.z;
                                _11061 = spvWorkaroundRowMajor(_1655.positional_shadows[_7865].faces[_11022]);
                                _11060 = _11032;
                            }
                            highp vec4 _8195 = vec4(_11060, 1.0) * _11061;
                            highp vec4 _7953 = _8195;
                            highp vec2 _8201 = _8195.xy / vec2(_7953.w);
                            highp float _8207 = clamp(_7953.z / _7953.w, 0.0, 1.0);
                            bool _8210 = !_7794;
                            do
                            {
                                uint _8312 = (_11068 > 12.0) ? 13u : ((_11068 > 4.0) ? 5u : 1u);
                                uint _11080;
                                highp float _11083;
                                _11083 = 0.0;
                                _11080 = 0u;
                                highp float _8344;
                                bool _11086;
                                highp float _11090;
                                highp float _11092;
                                for (;;)
                                {
                                    if (_11080 < _8312)
                                    {
                                        highp vec2 _8339 = clamp(_8201 + (_1562[((_8312 == 5u) && (_11080 > 0u)) ? (_11080 + 4u) : _11080] * _11065), _11079.xy, _11079.zw);
                                        highp float _11081;
                                        do
                                        {
                                            if (_8210)
                                            {
                                                _11081 = textureLod(positional_atlas, vec3(vec3(_8339, _8207).xy, _8207), 0.0);
                                                break;
                                            }
                                            _11081 = textureLod(directional_atlas, vec3(vec3(_8339, _8207).xy, _8207), 0.0);
                                            break;
                                        } while(false);
                                        _8344 = _11083 + _11081;
                                        if ((_8312 == 13u) && (_11080 == 4u))
                                        {
                                            if (_8344 <= 9.9999999747524270787835121154785e-07)
                                            {
                                                _11092 = 0.0;
                                                _11090 = _8344;
                                                _11086 = true;
                                                break;
                                            }
                                            if (_8344 >= 4.99999904632568359375)
                                            {
                                                _11092 = 1.0;
                                                _11090 = _8344;
                                                _11086 = true;
                                                break;
                                            }
                                        }
                                        _11083 = _8344;
                                        _11080++;
                                        continue;
                                    }
                                    else
                                    {
                                        _11092 = _11095;
                                        _11090 = _11083;
                                        _11086 = false;
                                        break;
                                    }
                                }
                                if (_11086)
                                {
                                    _11091 = _11092;
                                    break;
                                }
                                _11091 = (_8312 == 13u) ? (_11090 * 0.076923079788684844970703125) : ((_8312 == 5u) ? (_11090 * 0.20000000298023223876953125) : _11090);
                                break;
                            } while(false);
                            if (_10895 == 0u)
                            {
                                _11239 = _10906;
                                _11231 = _11091;
                            }
                            else
                            {
                                _11239 = _11091;
                                _11231 = _10905;
                            }
                        }
                        if (!_7794)
                        {
                            _10929 = mix(1.0, _10905, _1655.positional_shadows[_7865].params.y);
                            break;
                        }
                        highp float _10916;
                        if (_10897 == 2u)
                        {
                            _10916 = mix(_10905, _10906, _10908);
                        }
                        else
                        {
                            _10916 = _10905;
                        }
                        highp vec4 _7961 = _1655.directional_shadows[_7865].params;
                        highp float _10928;
                        do
                        {
                            if (_7961.x == _7961.y)
                            {
                                _10928 = (_10919 < _7961.x) ? 0.0 : 1.0;
                                break;
                            }
                            highp float _8427 = clamp((_10919 - _7961.x) / (_7961.y - _7961.x), 0.0, 1.0);
                            _10928 = (_8427 * _8427) * (3.0 - (2.0 * _8427));
                            break;
                        } while(false);
                        _10929 = mix(1.0, mix(_10916, 1.0, _10928), _7961.z);
                        break;
                    } while(false);
                    _11343 = _11095;
                    _10943 = _10889 * _10929;
                }
                else
                {
                    _11343 = _11099;
                    _10943 = _10889;
                }
                highp vec3 _7754 = _7168;
                highp vec4 _10295 = _7661;
                highp float _8518 = min(dot(_10627, _7808), 1.0);
                highp float _8520 = max(_8518, 0.0);
                highp float _8524 = max(dot(_10627, _7162), 9.9999997473787516355514526367188e-05);
                highp vec3 _10994;
                if (false)
                {
                    highp float _8533 = (8.25 / _743.sss_params.y) * abs(_743.sss_params.y);
                    highp float _8537 = (-_8533) * _8533;
                    highp vec3 _10990;
                    if (_7645)
                    {
)glsl",
R"glsl(                        _10990 = (((((vec3(0.23299999535083770751953125, 0.4550000131130218505859375, 0.648999989032745361328125) * exp(_8537 * 156.25)) + (vec3(0.100000001490116119384765625, 0.3359999954700469970703125, 0.3440000116825103759765625) * exp(_8537 * 20.6611576080322265625))) + (vec3(0.1180000007152557373046875, 0.19799999892711639404296875, 0.0) * exp(_8537 * 5.3475933074951171875))) + (vec3(0.112999998033046722412109375, 0.007000000216066837310791015625, 0.007000000216066837310791015625) * exp(_8537 * 1.763668537139892578125))) + (vec3(0.3580000102519989013671875, 0.0040000001899898052215576171875, 0.0) * exp(_8537 * 0.50251257419586181640625))) + (vec3(0.078000001609325408935546875, 0.0, 0.0) * exp(_8537 * 0.13495276868343353271484375));
                    }
                    else
                    {
                        highp vec3 _10991;
                        if (_5800)
                        {
                            _10991 = _7661.xyz * exp(_8537 * 0.25);
                        }
                        else
                        {
                            _10991 = _7661.xyz * exp(_8537);
                        }
                        _10990 = _10991;
                    }
                    _10994 = _10822 + ((((_10990 * _10295.w) * _592.lights[_10792].color.xyz) * clamp(_743.sss_params.z - _8518, 0.0, 1.0)) * 0.3183098733425140380859375);
                }
                else
                {
                    _10994 = _10822;
                }
                highp vec3 _11000;
                if (_7852 > 0.0)
                {
                    _11000 = _10994 + ((mix(vec3(1.0), _10724, vec3(_743.lightmap.w)) * (pow(max(9.9999997473787516355514526367188e-05, 1.0 - _8524), max(0.0, (1.0 - _10747) * 16.0)) * _7852)) * _592.lights[_10792].color.xyz);
                }
                else
                {
                    _11000 = _10994;
                }
                highp vec3 _8637 = normalize(_7162 + _7808);
                highp float _8641 = clamp(dot(_10627, _8637), 0.0, 1.0);
                highp float _8645 = clamp(dot(_7808, _8637), 0.0, 1.0);
                highp vec3 _11005;
                if ((!_10768) && (_743.voxel_gi.y > 0.0))
                {
                    highp float _8658 = clamp(dot(_5774, _8637), 0.0, 1.0);
                    highp float _8661 = mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, _743.voxel_gi.z);
                    highp float _8921 = _8658 * _8661;
                    highp float _8931 = _8661 / ((1.0 - (_8658 * _8658)) + (_8921 * _8921));
                    highp float _8941 = 1.0 - _8645;
                    highp float _8944 = _8941 * _8941;
                    _11005 = _10833 + (((_592.lights[_10792].color.xyz * ((((_743.voxel_gi.y * (0.25 / ((_8645 * _8645) + 9.9999997473787516355514526367188e-05))) * mix(0.039999999105930328369140625, 1.0, (_8944 * _8944) * _8941)) * ((_8931 * _8931) * 0.3183098733425140380859375)) * _8520)) * _10943) * _10398.w);
                }
                else
                {
                    _11005 = _10833;
                }
                highp vec3 _11015;
                if (_10740 < 1.0)
                {
                    highp float _8704 = _10780 ? max(min(dot(_10784, _7808), 1.0), 0.0) : _8520;
                    highp float _8720 = (((2.0 * _8645) * _8645) * _10747) - 0.5;
                    highp float _8955 = 1.0 - (_10780 ? max(dot(_10784, _7162), 9.9999997473787516355514526367188e-05) : _8524);
                    highp float _8958 = _8955 * _8955;
                    highp float _8969 = 1.0 - _8704;
                    highp float _8972 = _8969 * _8969;
                    _11015 = _11000 + ((_592.lights[_10792].color.xyz * (((0.3183098733425140380859375 * (1.0 + (_8720 * ((_8958 * _8958) * _8955)))) * (1.0 + (_8720 * ((_8972 * _8972) * _8969)))) * _8704)) * _10943);
                }
                else
                {
                    _11015 = _11000;
                }
                highp vec3 _11018;
                if (_10768)
                {
                    highp float _11007;
                    if (_10747 > 0.0)
                    {
                        highp float _8753 = _10747 * _10747;
                        highp float _8984 = _8641 * _8753;
                        highp float _8994 = _8753 / ((1.0 - (_8641 * _8641)) + (_8984 * _8984));
                        _11007 = 0.15915493667125701904296875 * ((_8994 * _8994) / mix((2.0 * _8520) * _8524, _8520 + _8524, _8753));
                    }
                    else
                    {
                        _11007 = 0.0;
                    }
                    highp float _11008;
                    if (_10774 > 0.0)
                    {
                        highp float _8771 = _10774 * _10774;
                        highp float _9017 = _8641 * _8771;
                        highp float _9027 = _8771 / ((1.0 - (_8641 * _8641)) + (_9017 * _9017));
                        _11008 = 0.15915493667125701904296875 * ((_9027 * _9027) / mix((2.0 * _8520) * _8524, _8520 + _8524, _8771));
                    }
                    else
                    {
                        _11008 = 0.0;
                    }
                    highp float _8788 = mix(_11007, _11008, _10777) * _5821;
                    highp vec3 _11019;
                    if (_8788 > 0.0)
                    {
                        highp float _9049 = 1.0 - _8645;
                        highp float _9052 = _9049 * _9049;
                        _11019 = _11005 + (((((_7168 + ((vec3(clamp(50.0 * _7754.y, 0.0, 1.0)) - _7168) * ((_9052 * _9052) * _9049))) * (_8520 * _8788)) * _592.lights[_10792].color.xyz) * _10943) * _10398.w);
                    }
                    else
                    {
                        _11019 = _11005;
                    }
                    _11018 = _11019;
                }
                else
                {
                    highp vec3 _11020;
                    if (_10747 > 0.0)
                    {
                        highp float _8827 = _10747 * _10747;
                        highp float _11001;
                        highp float _11002;
                        if (_743.voxel_gi.w != 0.0)
                        {
                            highp float _8836 = sqrt(1.0 - (_743.voxel_gi.w * 0.89999997615814208984375));
                            highp float _8839 = _8827 / _8836;
                            highp float _8842 = _8827 * _8836;
                            highp float _9066 = _8839 * _8842;
                            highp vec3 _9076 = vec3(_8842 * dot(_10790, _8637), _8839 * dot(_10788, _8637), _9066 * _8641);
                            highp float _9082 = _9066 / dot(_9076, _9076);
                            _11002 = clamp(0.5 / ((_8520 * length(vec3(_8839 * dot(_10790, _7162), _8842 * dot(_10788, _7162), _8524))) + (_8524 * length(vec3(_8839 * dot(_10790, _7808), _8842 * dot(_10788, _7808), _8520)))), 0.0, 1.0);
                            _11001 = ((_9066 * _9082) * _9082) * 0.3183098733425140380859375;
                        }
                        else
                        {
                            highp float _9126 = _8641 * _8827;
                            highp float _9136 = _8827 / ((1.0 - (_8641 * _8641)) + (_9126 * _9126));
                            _11002 = 0.5 / mix((2.0 * _8520) * _8524, _8520 + _8524, _8827);
                            _11001 = (_9136 * _9136) * 0.3183098733425140380859375;
                        }
                        highp float _9158 = 1.0 - _8645;
                        highp float _9161 = _9158 * _9158;
                        _11020 = _11005 + ((((((_7168 + ((vec3(clamp(50.0 * _7754.y, 0.0, 1.0)) - _7168) * ((_9161 * _9161) * _9158))) * (_8520 * _11001)) * _11002) * _592.lights[_10792].color.xyz) * _10943) * _10398.w);
                    }
                    else
                    {
                        _11020 = _11005;
                    }
                    _11018 = _11020;
                }
                _11334 = _11343;
                _11146 = _11018;
                _11145 = _11015;
                break;
            } while(false);
        }
        highp vec3 _10793;
        if (_743.lightmap.y != 0.0)
        {
            uvec2 _9167 = uvec2(textureSize(ground_normal_3, 0));
            highp vec2 _9213 = vec2(float(_9167.x), float(_9167.y));
            highp vec2 _9216 = vec2(1.0) / _9213;
            highp vec2 _9221 = (v_uv2 * _9213) + vec2(0.5);
            highp vec2 _9223 = floor(_9221);
            highp vec2 _9174 = _9221 - _9223;
            highp vec2 _9240 = vec2(0.16666667163372039794921875 * (((_9174.x * _9174.x) * ((3.0 * _9174.x) - 6.0)) + 4.0), 0.16666667163372039794921875 * (((_9174.y * _9174.y) * ((3.0 * _9174.y) - 6.0)) + 4.0));
            highp vec2 _9254 = vec2(0.16666667163372039794921875 * ((_9174.x * _9174.x) * _9174.x), 0.16666667163372039794921875 * ((_9174.y * _9174.y) * _9174.y));
            highp vec2 _9257 = vec2(0.16666667163372039794921875 * ((_9174.x * ((_9174.x * (3.0 - _9174.x)) - 3.0)) + 1.0), 0.16666667163372039794921875 * ((_9174.y * ((_9174.y * (3.0 - _9174.y)) - 3.0)) + 1.0)) + _9240;
            highp vec2 _9187 = _9257;
            highp vec2 _9260 = vec2(0.16666667163372039794921875 * ((_9174.x * ((_9174.x * (((-3.0) * _9174.x) + 3.0)) + 3.0)) + 1.0), 0.16666667163372039794921875 * ((_9174.y * ((_9174.y * (((-3.0) * _9174.y) + 3.0)) + 3.0)) + 1.0)) + _9254;
            highp vec2 _9188 = _9260;
            highp vec2 _9189 = vec2(-1.0) + (_9240 / _9257);
            highp vec2 _9190 = vec2(1.0) + (_9254 / _9260);
            _10793 = (((textureLod(ground_normal_3, ((_9223 + vec2(_9189.x, _9189.y)) - vec2(0.5)) * _9216, 0.0).xyz * _9187.x) + (textureLod(ground_normal_3, ((_9223 + vec2(_9190.x, _9189.y)) - vec2(0.5)) * _9216, 0.0).xyz * _9188.x)) * _9187.y) + (((textureLod(ground_normal_3, ((_9223 + vec2(_9189.x, _9190.y)) - vec2(0.5)) * _9216, 0.0).xyz * _9187.x) + (textureLod(ground_normal_3, ((_9223 + vec2(_9190.x, _9190.y)) - vec2(0.5)) * _9216, 0.0).xyz * _9188.x)) * _9188.y);
        }
        else
        {
            _10793 = textureLod(ground_normal_3, v_uv2, 0.0).xyz;
        }
        highp vec3 _9361 = _10793 * _743.lightmap.x;
        highp vec3 _7089 = _10627;
        highp vec3 _9540 = ((((((((_743.capture[0].xyz * 0.88622701168060302734375) + ((_743.capture[1].xyz * 1.02332699298858642578125) * _7089.y)) + ((_743.capture[2].xyz * 1.02332699298858642578125) * _7089.z)) + ((_743.capture[3].xyz * 1.02332699298858642578125) * _7089.x)) + ((_743.capture[4].xyz * 0.85808598995208740234375) * (_7089.x * _7089.y))) + ((_743.capture[5].xyz * 0.85808598995208740234375) * (_7089.y * _7089.z))) + ((_743.capture[6].xyz * 0.2477079927921295166015625) * (((3.0 * _7089.z) * _7089.z) - 1.0))) + ((_743.capture[7].xyz * 0.85808598995208740234375) * (_7089.x * _7089.z))) + ((_743.capture[8].xyz * 0.429042994976043701171875) * ((_7089.x * _7089.x) - (_7089.y * _7089.y)));
        bvec3 _7231 = bvec3(_7155);
        highp vec3 _7232 = vec3(_7231.x ? _9540.x : _592.ambient.xyz.x, _7231.y ? _9540.y : _592.ambient.xyz.y, _7231.z ? _9540.z : _592.ambient.xyz.z);
        bvec3 _7233 = bvec3(_7151);
        highp vec3 _7087 = vec3(_7233.x ? _9361.x : _7232.x, _7233.y ? _9361.y : _7232.y, _7233.z ? _9361.z : _7232.z);
        highp vec3 _10796;
        bool _10804;
        highp vec3 _10810;
        if (_592.sky.y != 0.0)
        {
            highp vec3 _10794;
            if (_743.voxel_gi.w != 0.0)
            {
                bvec3 _7251 = bvec3(_743.voxel_gi.w >= 0.0);
                highp vec3 _7252 = vec3(_7251.x ? _10788.x : _10790.x, _7251.y ? _10788.y : _10790.y, _7251.z ? _10788.z : _10790.z);
)glsl",
R"glsl(                _10794 = normalize(mix(_10627, cross(cross(_7252, _7162), _7252), vec3(abs(_743.voxel_gi.w) * clamp(5.0 * _10747, 0.0, 1.0))));
            }
            else
            {
                _10794 = _10627;
            }
            highp vec3 _7282 = mix(reflect(-_7162, _10794), _10794, vec3(_10747 * _10747));
            highp float _7287 = min(1.0 + dot(_7282, _10627), 1.0);
            highp vec3 _7310 = textureLod(radiance_map, vec3(dot(_592.sky_rows[0].xyz, _7282), dot(_592.sky_rows[1].xyz, _7282), dot(_592.sky_rows[2].xyz, _7282)), sqrt(_10747) * 5.0).xyz;
            bool _10805;
            highp vec3 _10811;
            if (_10768)
            {
                highp vec3 _7335 = mix(reflect(-_7162, _10627), _10627, vec3(_10774 * _10774));
                highp float _7340 = min(1.0 + dot(_7335, _10627), 1.0);
                highp vec3 _7363 = textureLod(radiance_map, vec3(dot(_592.sky_rows[0].xyz, _7335), dot(_592.sky_rows[1].xyz, _7335), dot(_592.sky_rows[2].xyz, _7335)), sqrt(_10774) * 5.0).xyz;
                _10811 = (((_7363 * ((_7363 * ((_7363 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _7340) * _7340) * _592.sky.z;
                _10805 = true;
            }
            else
            {
                _10811 = vec3(0.0);
                _10805 = false;
            }
            _10810 = _10811;
            _10804 = _10805;
            _10796 = (((_7310 * ((_7310 * ((_7310 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _7287) * _7287) * _592.sky.z;
        }
        else
        {
            _10810 = vec3(0.0);
            _10804 = false;
            _10796 = vec3(0.0);
        }
        if (((_592.sky.x != 0.0) && (!_7151)) && (!_7155))
        {
            highp vec3 _7404 = textureLod(radiance_map, vec3(dot(_592.sky_rows[0].xyz, _10627), dot(_592.sky_rows[1].xyz, _10627), dot(_592.sky_rows[2].xyz, _10627)), 5.0).xyz;
            _7087 = mix(_7087, (_7404 * ((_7404 * ((_7404 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _592.sky.z, vec3(_592.sky.w));
        }
        highp vec3 _10798;
        if (((_592.sky.y != 0.0) && (!_10768)) && (_743.voxel_gi.y > 0.0))
        {
            highp vec3 _7444 = mix(reflect(-_7162, _5774), _5774, vec3(_743.voxel_gi.z * _743.voxel_gi.z));
            highp float _9582 = 1.0 - max(dot(_5774, _7162), 9.9999997473787516355514526367188e-05);
            highp float _9585 = _9582 * _9582;
            highp float _7451 = _743.voxel_gi.y * (0.039999999105930328369140625 + (0.959999978542327880859375 * ((_9585 * _9585) * _9582)));
            _7087 *= (1.0 - _7451);
            highp float _7464 = min(1.0 + dot(_7444, _10627), 1.0);
            highp vec3 _7490 = textureLod(radiance_map, vec3(dot(_592.sky_rows[0].xyz, _7444), dot(_592.sky_rows[1].xyz, _7444), dot(_592.sky_rows[2].xyz, _7444)), mix(0.001000000047497451305389404296875, 0.100000001490116119384765625, sqrt(_743.voxel_gi.z)) * 5.0).xyz;
            _10798 = (_10796 * (1.0 - _7451)) + (((((_7490 * ((_7490 * ((_7490 * 0.305306017398834228515625) + vec3(0.6821711063385009765625))) + vec3(0.01252287812530994415283203125))) * _7464) * _7464) * _7451) * _592.sky.z);
        }
        else
        {
            _10798 = _10796;
        }
        _7087 *= 1.0;
        highp float _7522 = min((((_7087.x * 0.300000011920928955078125) + (_7087.y * 0.589999973773956298828125)) + (_7087.z * 0.10999999940395355224609375)) * 8.0, 1.0);
        highp float _7533 = max(min((((1.0 - _10747) * _10740) * _7522) * 10.0, 1.0), _7522);
        highp float _7537 = clamp(dot(_10627, _7162), 0.0, 1.0);
        highp vec3 _10837;
        if (_10768)
        {
            highp vec4 _7130 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _10800;
            do
            {
                highp vec3 _9608 = _7168;
                highp vec4 _9660 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _10747) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _9653 = _9660;
                highp vec2 _9655 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_9653.x * _9653.x, exp2((-9.27999973297119140625) * _7537)) * _9653.x) + _9653.y)) + _9660.zw;
                highp vec3 _9694 = (_7168 * _9655.x) + vec3(_9655.y * clamp(50.0 * _9608.y, _10740, 1.0));
                if (_7130.w < 0.0)
                {
                    _10800 = (_10798 * _7533) * _9694;
                    break;
                }
                highp vec4 _9639 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_10747 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _9610 = _9639;
                _10800 = (((_10798 * _7533) * (1.0 - _9610.w)) + _9639.xyz) * _9694;
                break;
            } while(false);
            bvec3 _7552 = bvec3(_10804);
            highp vec3 _7553 = vec3(_7552.x ? _10810.x : _10798.x, _7552.y ? _10810.y : _10798.y, _7552.z ? _10810.z : _10798.z);
            highp vec4 _7138 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _10814;
            do
            {
                highp vec3 _9700 = _7168;
                highp vec4 _9752 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _10774) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _9745 = _9752;
                highp vec2 _9747 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_9745.x * _9745.x, exp2((-9.27999973297119140625) * _7537)) * _9745.x) + _9745.y)) + _9752.zw;
                highp vec3 _9786 = (_7168 * _9747.x) + vec3(_9747.y * clamp(50.0 * _9700.y, _10740, 1.0));
                if (_7138.w < 0.0)
                {
                    _10814 = (_7553 * _7533) * _9786;
                    break;
                }
                highp vec4 _9731 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_10774 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _9702 = _9731;
                _10814 = (((_7553 * _7533) * (1.0 - _9702.w)) + _9731.xyz) * _9786;
                break;
            } while(false);
            _10837 = mix(_10800, _10814, vec3(_10777)) * _5821;
        }
        else
        {
            highp vec4 _7145 = vec4(0.0, 0.0, 0.0, -1.0);
            highp vec3 _10799;
            do
            {
                highp vec3 _9792 = _7168;
                highp vec4 _9844 = (vec4(-1.0, -0.0274999998509883880615234375, -0.572000026702880859375, 0.02199999988079071044921875) * _10747) + vec4(1.0, 0.0425000004470348358154296875, 1.03999996185302734375, -0.039999999105930328369140625);
                highp vec4 _9837 = _9844;
                highp vec2 _9839 = (vec2(-1.03999996185302734375, 1.03999996185302734375) * ((min(_9837.x * _9837.x, exp2((-9.27999973297119140625) * _7537)) * _9837.x) + _9837.y)) + _9844.zw;
                highp vec3 _9878 = (_7168 * _9839.x) + vec3(_9839.y * clamp(50.0 * _9792.y, _10740, 1.0));
                if (_7145.w < 0.0)
                {
                    _10799 = (_10798 * _7533) * _9878;
                    break;
                }
                highp vec4 _9823 = vec4(0.0, 0.0, 0.0, -1.0) * smoothstep(0.0, 1.0, 1.0 - clamp((_10747 - 0.60000002384185791015625) * 10.0, 0.0, 1.0));
                highp vec4 _9794 = _9823;
                _10799 = (((_10798 * _7533) * (1.0 - _9794.w)) + _9823.xyz) * _9878;
                break;
            } while(false);
            _10837 = _10799;
        }
        highp vec3 _7585 = _7087;
        highp vec3 _7586 = _7585 * (_10724 * (1.0 - _10740));
        _7087 = _7586;
        _10838 = ((((_10822 * ((_10724 * 1.0) * (1.0 - _10740))) + (_10833 * 1.0)) + _10837) + _10764) + _7586;
    }
    else
    {
        _10838 = _10724;
    }
    highp vec4 _10887;
    do
    {
        highp vec3 _10884;
        if ((_592.fog_color.w != 0.0) && ((_743.options.x & 128u) == 0u))
        {
            highp vec3 _9962 = v_world - _592.camera.xyz;
            highp float _9964 = length(_9962);
            highp vec3 _10877;
            if (_592.fog.y > 0.001000000047497451305389404296875)
            {
                highp vec3 _9977 = _9962 / vec3(_9964);
                bvec3 _9978 = bvec3(_9964 > 0.0);
                highp vec3 _9979 = vec3(_9978.x ? _9977.x : vec3(0.0).x, _9978.y ? _9977.y : vec3(0.0).y, _9978.z ? _9977.z : vec3(0.0).z);
                uint _9982 = uint(_592.camera.w);
                highp vec3 _10878;
                _10878 = _592.fog_color.xyz;
                highp vec3 _11221;
                for (uint _10873 = 0u; _10873 < _9982; _10878 = _11221, _10873++)
                {
                    if (_592.lights[_10873].direction.w == 0.0)
                    {
                        _11221 = _10878 + ((_592.lights[_10873].color.xyz * pow(max(dot(_9979, normalize(_592.lights[_10873].direction.xyz)), 0.0), 8.0)) * _592.fog.y);
                    }
                    else
                    {
                        _11221 = _10878;
                    }
                }
                _10877 = _10878;
            }
            else
            {
                _10877 = _592.fog_color.xyz;
            }
            highp float _10874;
            if (_592.fog_color.w == 2.0)
            {
                _10874 = pow(smoothstep(_592.fog_depth.x, _592.fog_depth.y, _9964), _592.fog_depth.z) * _592.fog.x;
            }
            else
            {
                _10874 = 1.0 - exp(min(0.0, (-_9964) * _592.fog.x));
            }
            highp float _10879;
            if (abs(_592.fog.w) >= 9.9999997473787516355514526367188e-05)
            {
                _10879 = max(_10874, 1.0 - exp(min(0.0, (v_world.y - _592.fog.z) * _592.fog.w)));
            }
            else
            {
                _10879 = _10874;
            }
            highp vec4 _10071 = vec4(_10877, _10879);
            highp vec4 _9882 = _10071;
            _10884 = mix(_10838, _10071.xyz, vec3(_9882.w));
        }
        else
        {
            _10884 = _10838;
        }
        if (_592.tonemap.w == 2.0)
        {
            _10887 = vec4(_10884, _10849);
            break;
        }
        highp vec3 _9925 = _10884 * _592.tonemap.x;
        highp vec3 _10886;
        if (_592.tonemap.w != 0.0)
        {
            uint _9932 = uint(_592.tonemap.z);
            highp vec3 _10885;
            do
            {
                if (_9932 == 0u)
                {
                    _10885 = _9925;
                    break;
                }
                if (_9932 == 1u)
                {
                    highp vec3 _10093 = max(_9925, vec3(0.0));
                    highp float _10123 = _592.tonemap.y * _592.tonemap.y;
                    highp vec3 _10126 = _10093 * _10123;
                    _10885 = (_10126 + (_10093 * _10093)) / (_10126 + vec3(_10123));
                    break;
                }
                if (_9932 == 2u)
                {
                    highp vec3 _10101 = max(_9925, vec3(0.0));
)glsl",
R"glsl(                    _10885 = ((((_10101 * ((_10101 * 0.87999999523162841796875) + vec3(0.0599999986588954925537109375))) + vec3(0.00200000009499490261077880859375)) / ((_10101 * ((_10101 * 0.87999999523162841796875) + vec3(0.60000002384185791015625))) + vec3(0.0599999986588954925537109375))) - vec3(0.0333333350718021392822265625)) / vec3((((_592.tonemap.y * ((0.87999999523162841796875 * _592.tonemap.y) + 0.0599999986588954925537109375)) + 0.00200000009499490261077880859375) / ((_592.tonemap.y * ((0.87999999523162841796875 * _592.tonemap.y) + 0.60000002384185791015625)) + 0.0599999986588954925537109375)) - 0.0333333350718021392822265625);
                    break;
                }
                if (_9932 == 3u)
                {
                    highp vec3 _10183 = max(_9925, vec3(0.0)) * mat3(vec3(1.07494199275970458984375, 0.638243973255157470703125, 0.08681400120258331298828125), vec3(0.13680000603199005126953125, 1.63501203060150146484375, 0.02818799950182437896728515625), vec3(0.0511200018227100372314453125, 0.24089400470256805419921875, 1.50798594951629638671875));
                    highp float _10203 = _592.tonemap.y * 1.7999999523162841796875;
                    _10885 = ((((_10183 * (_10183 + vec3(0.02457859925925731658935546875))) - vec3(9.0537003416102379560470581054688e-05)) / ((_10183 * ((_10183 * 0.98372900485992431640625) + vec3(0.4329510033130645751953125))) + vec3(0.23808099329471588134765625))) * mat3(vec3(1.60475003719329833984375, -0.5310800075531005859375, -0.0736699998378753662109375), vec3(-0.10208000242710113525390625, 1.108129978179931640625, -0.00604999996721744537353515625), vec3(-0.00326999998651444911956787109375, -0.07276000082492828369140625, 1.0760200023651123046875))) / vec3(((_10203 * (_10203 + 0.02457859925925731658935546875)) - 9.0537003416102379560470581054688e-05) / ((_10203 * ((_592.tonemap.y * 1.7707121372222900390625) + 0.4329510033130645751953125)) + 0.23808099329471588134765625));
                    break;
                }
                highp vec3 _10232 = clamp(log2(mat3(vec3(0.54490816593170166015625, 0.14044006168842315673828125, 0.088827408850193023681640625), vec3(0.3737794458866119384765625, 0.7541096210479736328125, 0.17887713015079498291015625), vec3(0.081384979188442230224609375, 0.10543358325958251953125, 0.7322499752044677734375)) * max(_9925, vec3(2.0000000267028639200361794792116e-10))), vec3(-12.47393131256103515625), vec3(4.02606868743896484375)) - vec3(-12.47393131256103515625);
                highp vec3 _10234 = _10232 * vec3(0.060606062412261962890625);
                highp vec3 _11575 = _10232 * _10232;
                highp vec3 _10247 = vec3(0.0036730947904288768768310546875) * _11575;
                highp vec3 _10250 = vec3(1.3491625395545270293951034545898e-05) * (_11575 * _11575);
                _10885 = mat3(vec3(1.96455097198486328125, -0.299322426319122314453125, -0.164368331432342529296875), vec3(-0.85585844516754150390625, 1.3264510631561279296875, -0.23822464048862457275390625), vec3(-0.108867108821868896484375, -0.02708402089774608612060546875, 1.4026653766632080078125)) * pow((((((_10234 * 0.02099999971687793731689453125) + (_10247 * 4.01109981536865234375)) - ((_10247 * 25.68199920654296875) * _10234)) + (_10250 * 70.35900115966796875)) - ((_10250 * 74.7779998779296875) * _10234)) + ((_10250 * 27.069000244140625) * _10247), vec3(2.400000095367431640625));
                break;
            } while(false);
            _10886 = _10885;
        }
        else
        {
            _10886 = _9925;
        }
        _10887 = vec4(max((pow(max(_10886, vec3(0.0)), vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875), vec3(0.0)), _10849);
        break;
    } while(false);
    _entryPointOutput = _10887;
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
    bool enamel;
    float4 transmittance_color;
    float transmittance_depth;
    float transmittance_boost;
    bool skin_look;
    float skin_roughness_2;
    float skin_lobe_mix;
    float cavity_factor;
    bool separate_diffuse_normal;
    float3 diffuse_normal;
)hlsl",
R"hlsl(};

void light_compute(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0,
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
        } else if (layers.enamel) {
            through = exp(dd * 0.25) * layers.transmittance_color.rgb;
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
        float dn_dot_l = layers.separate_diffuse_normal
                             ? max(min(dot(layers.diffuse_normal, l), 1.0), 0.0)
                             : c_n_dot_l;
        float dn_dot_v = layers.separate_diffuse_normal
                             ? max(dot(layers.diffuse_normal, v), 1e-4)
                             : c_n_dot_v;
        float fd90_minus_1 = 2.0 * c_l_dot_h * c_l_dot_h * roughness - 0.5;
        float fd_v = 1.0 + fd90_minus_1 * schlick_fresnel(dn_dot_v);
        float fd_l = 1.0 + fd90_minus_1 * schlick_fresnel(dn_dot_l);
        float diffuse_brdf_nl = (1.0 / kPi) * fd_v * fd_l * dn_dot_l;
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
)hlsl",
R"hlsl(                to_atlas = directional_shadows[slot].matrices[i];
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
)hlsl",
R"hlsl(            transmittance_z = shadow_thickness(directional, (uint)slot, world, normal, geometry,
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
)hlsl",
R"hlsl(        if (any(abs(uvw - 0.5) > 0.5 + radius * cell_size)) {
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

struct EyeRefract {
    float2 sclera_uv;
    float2 iris_uv;
    float3 iris_normal;
    float limbus_t;
    float pupil_mask;
};

EyeRefract eye_refract_uvs(float3 cam_pos, float3 world, float3 normal, float3 tangent,
                           float2 uv) {
    EyeRefract out_er;
    out_er.sclera_uv = float2(saturate(uv.x) * 0.5, saturate(uv.y));
    out_er.iris_normal = normalize(normal);
    float pupil_r = clamp(look_detail.x, 0.05, 0.95);
    if (look_detail.w > 0.5) {
        float ix = (uv.x - 0.75) / 0.24;
        float iy = (uv.y - 0.5) / 0.48;
        float iris_r = sqrt(ix * ix + iy * iy);
        out_er.iris_uv = uv;
        out_er.limbus_t = 0.0;
        out_er.pupil_mask = 1.0 - smoothstep(pupil_r - 0.02, pupil_r + 0.02, iris_r);
        return out_er;
    }
    float r_eye = max(look_detail.z, 0.002);
    float r_iris = max(look.z, 0.0005);
    float iris_depth = max(look.w, 0.0002);
    float limbus = max(look_detail.y, 0.00005);
    float2 xy = (uv - 0.5) * (4.0 * r_eye);
    float rho = length(xy);
    out_er.limbus_t = smoothstep(r_iris - 0.5 * limbus, r_iris + 0.5 * limbus, rho);

    float3 geom_n = normalize(normal);
    float3 view_v = normalize(cam_pos - world);
    float eta = 1.0 / max(look.y, 1.0001);
    float cos_i = saturate(dot(view_v, geom_n));
    float sin2_t = eta * eta * max(0.0, 1.0 - cos_i * cos_i);
    float cos_t = sqrt(max(0.0, 1.0 - sin2_t));
    float3 r_in = (-eta * view_v) + ((eta * cos_i - cos_t) * geom_n);

    float r_c = (7.8 / 6.0) * r_iris;
    float rho_clamped = min(rho, r_c * 0.99);
    float cos_a = sqrt(max(0.01, 1.0 - (rho_clamped * rho_clamped) / (r_c * r_c)));
    float3 t_eye = normalize(tangent - geom_n * dot(tangent, geom_n));
    float3 b_eye = normalize(cross(geom_n, t_eye));
    float3 z_eye = normalize(geom_n * cos_a - t_eye * (xy.x / r_c) - b_eye * (xy.y / r_c));
    float3 x_eye = normalize(t_eye - z_eye * dot(t_eye, z_eye));
    float3 y_eye = normalize(cross(z_eye, x_eye));
    out_er.iris_normal = z_eye;

    float z_join = sqrt(max(r_eye * r_eye - r_iris * r_iris, 0.0));
    float z_c = z_join - sqrt(max(r_c * r_c - r_iris * r_iris, 0.0));
    float z_apex = z_c + r_c;
    float r_iris_out = max(0.0005, r_iris - 0.00025);
    float margin = 0.0003;
    float r_s_safe = max(r_eye - margin, r_iris_out + 0.00005);
    float r_c_safe = max(r_c - margin, r_iris_out + 0.00005);
    float z_max_s = sqrt(max(r_s_safe * r_s_safe - r_iris_out * r_iris_out, 0.0));
    float z_max_c = z_c + sqrt(max(r_c_safe * r_c_safe - r_iris_out * r_iris_out, 0.0));
    float z_rim = min(min(z_apex - iris_depth - 0.0003, z_max_s), z_max_c);
    float z_center = min(z_rim + 0.0003, z_apex - margin);
    float z_surf = z_c + sqrt(max(0.0, r_c * r_c - rho_clamped * rho_clamped));
    float frac_r = min(rho / r_iris_out, 1.0);
    float z_iris_here = z_center + (z_rim - z_center) * frac_r;
    float z_local = max(0.0002, z_surf - z_iris_here);

    float step_t = z_local / max(-dot(r_in, z_eye), 0.2);
    float iris_x = xy.x + dot(r_in, x_eye) * step_t;
    float iris_y = xy.y + dot(r_in, y_eye) * step_t;
    float nx = iris_x / r_iris;
    float ny = iris_y / r_iris;
    float iris_r = sqrt(nx * nx + ny * ny);
    out_er.pupil_mask = 1.0 - smoothstep(pupil_r - 0.02, pupil_r + 0.02, iris_r);
    out_er.iris_uv = float2(clamp(0.75 + 0.24 * nx, 0.505, 0.995),
                            clamp(0.5 + 0.48 * ny, 0.005, 0.995));
    return out_er;
}

Layers material_layers(VertexOutput input, float3 albedo, float3 geometry, bool two_lobe,
                       bool is_enamel_look, float rough2, float lobe_mix, float cavity_factor,
                       bool separate_diffuse_normal, float3 diffuse_normal) {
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
    layers.skin = !is_enamel_look && sss_params.x < 0.0;
    layers.enamel = is_enamel_look;
    layers.transmittance_color =
        float4(sss_transmittance.rgb, sss_transmittance.a * abs(sss_params.x));
    layers.transmittance_depth = sss_params.y;
    layers.transmittance_boost = sss_params.z;
    layers.skin_look = two_lobe;
    layers.skin_roughness_2 = rough2;
    layers.skin_lobe_mix = lobe_mix;
    layers.cavity_factor = cavity_factor;
    layers.separate_diffuse_normal = separate_diffuse_normal;
    layers.diffuse_normal = diffuse_normal;
    if (layers.anisotropy != 0.0) {
        float3 tangent = normalize(input.tangent);
        float3 binormal = normalize(input.binormal);
        if (layers.anisotropy > 0.01) {
            float2 flow = float2(1.0, 128.0 / 255.0 * 2.0 - 1.0);
            layers.tangent = normalize(tangent * flow.x + binormal * flow.y);
)hlsl",
R"hlsl(            layers.binormal = normalize(tangent * -flow.y + binormal * flow.x);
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
                 RayShadows rays, bool two_lobe, bool is_enamel_look, float dielectric,
                 float rough2, float lobe_mix, float cavity_factor, bool separate_diffuse_normal,
                 float3 diffuse_normal) {
    bool lightmapped = (options.x & kLightmap) != 0u;
    bool captured = (options.x & kLightmapCapture) != 0u;
#ifdef GAME_LIGHT
    game_albedo = base;
#endif
    float3 view = normalize(camera.xyz - input.world);
    float3 f0 = lerp((float3)dielectric, base, metallic);
    Layers layers = material_layers(input, base, geometry, two_lobe, is_enamel_look, rough2,
                                    lobe_mix, cavity_factor, separate_diffuse_normal,
                                    diffuse_normal);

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
        float3 ray = reflect(-view, bent);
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
)hlsl",
R"hlsl(    float3 shape = (float3)0.0;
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
    bool is_eye_shell = !terrain && look.x > 1.5 && look.x < 2.5 && look_detail.w < 0.5;
    EyeRefract eye_refract;
    eye_refract.sclera_uv = input.uv;
    eye_refract.iris_uv = input.uv;
    eye_refract.iris_normal = normalize(input.normal);
    eye_refract.limbus_t = 0.0;
    eye_refract.pupil_mask = 0.0;
    float4 eye_iris_texel = float4(1.0, 1.0, 1.0, 1.0);
    if (is_eye_shell) {
        eye_refract = eye_refract_uvs(camera.xyz, input.world, input.normal, input.tangent,
                                      input.uv);
    }
#ifdef SLASH_GLSL
    bool virtual_ground = false;
#define FIRST_UV (input.uv * terrain_uv.x)
    float4 texel_raw = albedo_texture.Sample(albedo_sampler, input.uv);
    float4 texel_sclera = albedo_texture.SampleLevel(albedo_sampler, eye_refract.sclera_uv, 0.0);
    float4 texel = is_eye_shell ? texel_sclera : texel_raw;
    eye_iris_texel = albedo_texture.SampleLevel(albedo_sampler, eye_refract.iris_uv, 0.0);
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
            uint terrain_flags = options.w;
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
            if (is_eye_shell) {
                texel = albedo_texture.SampleLevel(albedo_sampler, eye_refract.sclera_uv, 0.0);
                eye_iris_texel = albedo_texture.SampleLevel(albedo_sampler, eye_refract.iris_uv, 0.0);
            } else {
                texel = albedo_texture.Sample(albedo_sampler, input.uv);
            }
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
)hlsl",
R"hlsl(            mapped.z = sqrt(max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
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
    bool two_lobe = false;
    bool is_enamel_look = false;
    float dielectric = 0.16 * game_specular * game_specular;
    float rough2 = look.y;
    float lobe_mix = look.z;
    float cavity_factor = 1.0;
    bool separate_diffuse_normal = false;
    float3 diffuse_normal = normal;
    float sss_alpha = sss_params.x;
#else
    bool is_eye_look = !terrain && look.x > 1.5 && look.x < 2.5;
    bool is_enamel_look = !terrain && look.x > 2.5 && look.x < 3.5;
    bool two_lobe = is_skin_look;
    float rough2 = look.y;
    float lobe_mix = look.z;
    float cavity = (is_skin_look && (flags & kCavityTexture) != 0u) ? normal_0.r : 1.0;
    float cavity_factor = is_skin_look ? (1.0 - look.w * (1.0 - cavity)) : 1.0;
    float dielectric = is_skin_look ? 0.028 : (0.16 * surface.z * surface.z);
    bool separate_diffuse_normal = false;
    float3 diffuse_normal = normal;
#ifndef VIS_BUFFER
    if (is_eye_look) {
        if (look_detail.w > 0.5) {
            EyeRefract er_iris = eye_refract_uvs(camera.xyz, input.world, input.normal,
                                                 input.tangent, input.uv);
            base = lerp(base, float3(0.02, 0.02, 0.02), er_iris.pupil_mask);
            roughness = 0.22;
            dielectric = 0.028;
            two_lobe = true;
            rough2 = 0.42;
            lobe_mix = 0.85;
        } else {
            float3 iris_rgb = (flags & kAlbedoTextureSrgb) != 0u
                                  ? srgb_to_linear(albedo.rgb) * eye_iris_texel.rgb
                                  : srgb_to_linear(albedo.rgb * eye_iris_texel.rgb);
            if ((flags & kVertexColorAlbedo) != 0u) {
                iris_rgb *= srgb_to_linear(input.color.rgb);
            }
            iris_rgb = lerp(iris_rgb, float3(0.02, 0.02, 0.02), eye_refract.pupil_mask);
            base = lerp(iris_rgb, base, eye_refract.limbus_t);
            float ior = max(look.y, 1.0001);
            float r0 = (ior - 1.0) / (ior + 1.0);
            float cornea_f0 = r0 * r0;
            dielectric = lerp(cornea_f0, 0.028, eye_refract.limbus_t);
            roughness = lerp(0.02, 0.18, eye_refract.limbus_t);
            two_lobe = true;
            rough2 = lerp(0.02, 0.42, eye_refract.limbus_t);
            lobe_mix = 0.85 * eye_refract.limbus_t;
            separate_diffuse_normal = eye_refract.limbus_t < 1.0;
            diffuse_normal = normalize(lerp(eye_refract.iris_normal, normal, eye_refract.limbus_t));
        }
    } else if (is_enamel_look) {
        dielectric = 0.045;
        roughness = 0.22;
    }
#else
    if (is_enamel_look) {
        dielectric = 0.045;
        roughness = 0.22;
    }
#endif
    float sss_alpha = sss_params.x;
    if ((is_skin_look || is_enamel_look) && sss_params.x != 0.0 && look_detail.w > 0.0) {
        float scatter_scale = (is_skin_look && (flags & kScatterTexture) != 0u) ? ground_3.r : 1.0;
        float d_mm = look_detail.w * 1000.0 * scatter_scale;
        sss_alpha = d_mm > 0.0 ? -(2.0 + d_mm) : 0.0;
    }
#endif
    float3 lit = base;
    if ((flags & kUnshaded) == 0u) {
        lit = lit_color(input, base, normal, geometry, metallic, roughness, emitted, ao,
                        ao_direct, ssr, rays, two_lobe, is_enamel_look, dielectric, rough2,
                        lobe_mix, cavity_factor, separate_diffuse_normal, diffuse_normal);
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
