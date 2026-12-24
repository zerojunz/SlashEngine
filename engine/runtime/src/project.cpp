#include "slash/runtime/project.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/log.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/run.hpp"
#include "slash/render/device.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/aliases.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <utility>

namespace slash::runtime {
namespace {

constexpr int kMaxWindowSide = 16384;
constexpr double kMaxTickHz = 1000.0;

template <typename Names>
json::Value enum_property(const Names& names, std::size_t default_index,
                          std::string_view description) {
    json::Array choices;
    for (const std::string_view name : names) {
        choices.emplace_back(std::string(name));
    }
    json::Value out;
    out["enum"] = std::move(choices);
    out["default"] = std::string(names.at(default_index));
    out["description"] = std::string(description);
    return out;
}

json::Value number_property(double value, double min, double max, std::string_view description) {
    json::Value out;
    out["type"] = "number";
    out["minimum"] = min;
    out["maximum"] = max;
    out["default"] = value;
    out["description"] = std::string(description);
    return out;
}

void check_project_path(std::vector<json::ValidationError>& errors, std::string pointer,
                        std::string_view value, std::string_view suffix = {}) {
    if (!is_project_path(value)) {
        errors.push_back({std::move(pointer), "expected a path inside the project folder, "
                                              "separated by '/', with no \".\" or \"..\" parts"});
    } else if (!suffix.empty() && !value.ends_with(suffix)) {
        errors.push_back({std::move(pointer), "expected a " + std::string(suffix) + " file"});
    }
}

json::Value integer_property(std::string_view description, int fallback) {
    json::Value property;
    property["type"] = "integer";
    property["minimum"] = 1;
    property["maximum"] = kMaxWindowSide;
    property["default"] = fallback;
    property["description"] = description;
    return property;
}

json::Value string_property(std::string_view description) {
    json::Value property;
    property["type"] = "string";
    property["description"] = description;
    return property;
}

bool is_ascii_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool valid_id(std::string_view id) {
    std::size_t parts = 0;
    std::size_t start = 0;
    while (start <= id.size()) {
        std::size_t end = id.find('.', start);
        if (end == std::string_view::npos) {
            end = id.size();
        }
        const std::string_view part = id.substr(start, end - start);
        if (part.empty()) {
            return false;
        }
        for (const char c : part) {
            if (!is_ascii_alnum(c) && c != '-' && c != '_') {
                return false;
            }
        }
        ++parts;
        start = end + 1;
    }
    return parts >= 2;
}

bool valid_version(std::string_view version) {
    std::size_t parts = 0;
    std::size_t digits = 0;
    for (const char c : version) {
        if (c == '.') {
            if (digits == 0) {
                return false;
            }
            ++parts;
            digits = 0;
        } else if (c >= '0' && c <= '9' && digits < 5) {
            ++digits;
        } else {
            return false;
        }
    }
    return digits > 0 && parts == 2;
}

json::Value scaling_schema() {
    const render::Scaling defaults;
    json::Value mode;
    mode["type"] = "string";
    mode["default"] = defaults.mode;
    mode["description"] =
        "How the world scales to the screen: bilinear stretches it, fsr is AMD's FidelityFX Super "
        "Resolution 1, which finds edges and sharpens, fsr2 is FSR 2, which builds the 3D world "
        "from jittered frames in the clustered renderer, and fsr3 is FSR 3.1's upscaler, which "
        "does the same with AMD's later passes.";
    json::Value scale;
    scale["type"] = "number";
    scale["minimum"] = render::kMinRenderScale;
    scale["maximum"] = render::kMaxRenderScale;
    scale["default"] = defaults.scale;
    scale["description"] = "The world's size over the screen's: below 1 draws fewer pixels and "
                           "scales up, above 1 draws more and scales down.";
    json::Value sharpness;
    sharpness["type"] = "number";
    sharpness["minimum"] = 0;
    sharpness["maximum"] = render::kMaxFsrSharpness;
    sharpness["default"] = defaults.fsr_sharpness;
    sharpness["description"] = "FSR's sharpening in stops: 0 is the sharpest, 2 the softest.";
    json::Value upscaler;
    upscaler["type"] = "string";
    upscaler["pattern"] = "^[a-z0-9_]*$";
    upscaler["description"] =
        "An upscaler the game adds from an SDK package (render::add_upscaler), used instead of "
        "mode where it runs.";
    json::Value scaling;
    scaling["type"] = "object";
    scaling["additionalProperties"] = false;
    scaling["description"] =
        "Draw the world at another size and scale it to the screen under the UI.";
    scaling["properties"]["mode"] = std::move(mode);
    scaling["properties"]["scale"] = std::move(scale);
    scaling["properties"]["sharpness"] = std::move(sharpness);
    scaling["properties"]["upscaler"] = std::move(upscaler);
    return scaling;
}

json::Value depth_of_field_schema() {
    const render::DepthOfFieldSettings defaults;
    json::Value jitter;
    jitter["type"] = "boolean";
    jitter["default"] = defaults.use_jitter;
    jitter["description"] = "Moves each pixel's samples by a random part of a step, which turns "
                            "banding into noise.";
    json::Value dof;
    dof["type"] = "object";
    dof["additionalProperties"] = false;
    dof["description"] = "Depth of field's blur, for every camera's CameraLens.";
    dof["properties"]["bokeh_shape"] =
        enum_property(render::kBokehShapeNames, static_cast<std::size_t>(defaults.bokeh_shape),
                      "The blur's shape: box is fastest, then hexagon, then circle.");
    dof["properties"]["bokeh_quality"] =
        enum_property(render::kBokehQualityNames, static_cast<std::size_t>(defaults.bokeh_quality),
                      "How many samples the blur takes: very_low and low blur at half size.");
    dof["properties"]["jitter"] = std::move(jitter);
    return dof;
}

json::Value effects_schema() {
    const render::SsaoSettings defaults;
    json::Value quality =
        enum_property(render::kSsaoQualityNames, static_cast<std::size_t>(defaults.quality),
                      "How many samples it takes: very_low 3 in half its slices, low 5, "
                      "medium 12, high 12 with depth mipmaps, ultra up to 32 where they "
                      "help most.");
    json::Value half_size;
    half_size["type"] = "boolean";
    half_size["default"] = defaults.half_size;
    half_size["description"] = "Works at a quarter of the frame's resolution rather than half.";
    json::Value blur_passes;
    blur_passes["type"] = "integer";
    blur_passes["minimum"] = 0;
    blur_passes["maximum"] = 6;
    blur_passes["default"] = defaults.blur_passes;
    blur_passes["description"] = "How many times it is blurred; very_low always blurs once.";
    json::Value ssao;
    ssao["type"] = "object";
    ssao["additionalProperties"] = false;
    ssao["description"] =
        "Screen-space ambient occlusion, for every Environment3D with ssao_enabled.";
    ssao["properties"]["quality"] = std::move(quality);
    ssao["properties"]["half_size"] = std::move(half_size);
    ssao["properties"]["adaptive_target"] = number_property(
        defaults.adaptive_target, 0, 1, "Ultra: how many of the extra samples it takes.");
    ssao["properties"]["blur_passes"] = std::move(blur_passes);
    ssao["properties"]["fadeout_from"] = number_property(
        defaults.fadeout_from, 0, 1e6, "Meters from the camera where it starts to fade.");
    ssao["properties"]["fadeout_to"] =
        number_property(defaults.fadeout_to, 0, 1e6, "Meters from the camera where it is gone.");
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["properties"]["ssao"] = std::move(ssao);
    json::Value ssr_half_size;
    ssr_half_size["type"] = "boolean";
    ssr_half_size["default"] = render::SsrSettings{}.half_size;
    ssr_half_size["description"] =
        "Traces at half the frame's resolution, then resolves to its size along the depths.";
    json::Value ssr;
    ssr["type"] = "object";
    ssr["additionalProperties"] = false;
    ssr["description"] = "Screen-space reflections, for every Environment3D with ssr_enabled.";
    ssr["properties"]["half_size"] = std::move(ssr_half_size);
    out["properties"]["ssr"] = std::move(ssr);
    const render::VolumetricFogSettings fog_defaults;
    const auto froxels = [](std::uint32_t value, std::string_view description) {
        json::Value size;
        size["type"] = "integer";
        size["minimum"] = 16;
        size["maximum"] = 512;
        size["default"] = static_cast<std::int64_t>(value);
        size["description"] = std::string(description);
        return size;
    };
    json::Value use_filter;
    use_filter["type"] = "boolean";
    use_filter["default"] = fog_defaults.use_filter;
    use_filter["description"] = "Blurs the fog across and down, smoothing it.";
    json::Value fog;
    fog["type"] = "object";
    fog["additionalProperties"] = false;
    fog["description"] = "The clustered renderer's volumetric fog, for every Environment3D with "
                         "volumetric_fog_enabled.";
    fog["properties"]["volume_size"] =
        froxels(fog_defaults.volume_size, "Froxels across and down, for a square frame.");
    fog["properties"]["volume_depth"] =
        froxels(fog_defaults.volume_depth, "Froxels from the camera to the fog's length.");
    fog["properties"]["use_filter"] = std::move(use_filter);
    out["properties"]["volumetric_fog"] = std::move(fog);
    const render::SubsurfaceSettings subsurface_defaults;
    json::Value subsurface_quality = enum_property(
        render::kSubsurfaceQualityNames, static_cast<std::size_t>(subsurface_defaults.quality),
        "How many samples the blur takes across and down: 11 (low), 17 (medium) or 25 (high), or "
        "none.");
    const auto share = [](float value, std::string_view description) {
        json::Value field;
        field["type"] = "number";
        field["minimum"] = 0;
        field["maximum"] = 1;
        field["default"] = static_cast<double>(value);
        field["description"] = std::string(description);
        return field;
    };
    json::Value subsurface;
    subsurface["type"] = "object";
    subsurface["additionalProperties"] = false;
    subsurface["description"] = "The clustered renderer's subsurface scattering, for "
                                "StandardMaterial3Ds with subsurf_scatter_enabled.";
    subsurface["properties"]["quality"] = std::move(subsurface_quality);
    subsurface["properties"]["scale"] =
        share(subsurface_defaults.scale, "How wide the blur is at full strength, as a share of "
                                         "the screen.");
    subsurface["properties"]["depth_scale"] =
        share(subsurface_defaults.depth_scale, "How much the blur narrows with distance.");
    out["properties"]["subsurface"] = std::move(subsurface);
    return out;
}

json::Value mesh_blend_schema() {
    const render::MeshBlendSettings defaults;
    const auto count = [](std::uint32_t value, std::uint32_t max, std::string_view description) {
        json::Value out;
        out["type"] = "integer";
        out["minimum"] = 0;
        out["maximum"] = static_cast<std::int64_t>(max);
        out["default"] = static_cast<std::int64_t>(value);
        out["description"] = std::string(description);
        return out;
    };
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "The clustered renderer's mesh blending, for entities with a MeshBlend3D: "
                         "where two meet on screen, each one's surface fades into the other's "
                         "across the seam.";
    json::Value& properties = out["properties"];
    properties["quality"] = enum_property(
        render::kMeshBlendQualityNames, static_cast<std::size_t>(defaults.quality),
        "How far around each pixel the blend searches: 4 directions of 4 steps (low), 8 of 6 "
        "(medium), 12 of 8 (high) or 16 of 12 (ultra), or none.");
    properties["directions"] = count(defaults.directions, render::kMaxMeshBlendDirections,
                                     "Directions searched in place of the quality's; 0 keeps "
                                     "the quality's.");
    properties["steps"] = count(defaults.steps, render::kMaxMeshBlendSteps,
                                "Steps along each direction in place of the quality's; 0 keeps "
                                "the quality's.");
    properties["refine"] = count(defaults.refine, render::kMaxMeshBlendRefine,
                                 "Halvings that place a seam found between two steps.");
    properties["strength"] =
        number_property(defaults.strength, 0, 1, "Times every blend's weight.");
    properties["slope_factor"] = number_property(
        defaults.slope_factor, 1, 16,
        "How much a seam between surfaces at an angle narrows: a right-angled one blends "
        "over 1 / slope_factor of a flat one's size; 1 for none.");
    properties["min_pixels"] =
        number_property(defaults.min_pixels, 0, 256,
                        "The blend is never narrower than this on screen, so far "
                        "seams don't vanish.");
    properties["max_pixels"] =
        number_property(defaults.max_pixels, 1, 512,
                        "The blend is never wider than this on screen, which bounds "
                        "the search.");
    properties["noise_tile"] =
        number_property(defaults.noise_tile, 0.001, 1000,
                        "Meters between the cells of the world-space noise that "
                        "breaks a seam's line up.");
    properties["noise_offset"] = number_property(defaults.noise_offset, -1, 1,
                                                 "Shifts the noise toward one side of the seam.");
    properties["noise_fade"] =
        number_property(defaults.noise_fade, 0, 1,
                        "How much the noise fades toward the blend's edge; 0 for "
                        "none.");
    properties["fade_start"] = number_property(
        defaults.fade_start, 0, 1.0e6, "Meters from the camera where blending starts fading out.");
    properties["fade_end"] =
        number_property(defaults.fade_end, 0, 1.0e6,
                        "Meters from the camera where blending is gone; 0 never "
                        "fades.");
    properties["depth_tolerance"] = number_property(
        defaults.depth_tolerance, 0, 16,
        "How far past the size, in sizes, a pixel on the other mesh may be and still count "
        "as where the two meet, not an edge in front or behind.");
    properties["size_rule"] =
        enum_property(render::kMeshBlendSizeRuleNames, static_cast<std::size_t>(defaults.size_rule),
                      "Which of the two meshes' sizes a seam takes: the smaller, "
                      "the larger or their average.");
    properties["curve"] =
        enum_property(render::kMeshBlendCurveNames, static_cast<std::size_t>(defaults.curve),
                      "The blend's shape across a seam: a straight ramp or an S curve.");
    json::Value frame_dither;
    frame_dither["type"] = "boolean";
    frame_dither["default"] = defaults.frame_dither;
    frame_dither["description"] =
        "Turns each pixel's search a little every frame, which TAA averages into a smoother seam.";
    properties["frame_dither"] = std::move(frame_dither);
    properties["debug"] = enum_property(
        render::kMeshBlendDebugNames, static_cast<std::size_t>(defaults.debug),
        "Draws, to tune by: the blend (none), its seams' reach in white, each blending mesh's "
        "slot in a color, each pixel's size, or the blend's weight in gray.");
    json::Value profile;
    profile["type"] = "object";
    profile["additionalProperties"] = false;
    profile["properties"]["size"] =
        number_property(0.1, 0, 1000, "How far each side of a seam the blend reaches, in meters.");
    profile["properties"]["sharpness"] = number_property(
        1, 0.01, 100, "How steep the blend is: 1 across the whole size, 2 across half.");
    profile["properties"]["noise"] =
        number_property(0.3, 0, 1, "How much world-space noise breaks up the seam.");
    profile["properties"]["bias"] = number_property(
        0, -1, 1, "Which side the blend leans to: the higher spreads onto the other.");
    profile["properties"]["strength"] = number_property(1, 0, 1, "Times the blend.");
    json::Value profiles;
    profiles["type"] = "object";
    profiles["description"] =
        "Profiles MeshBlend3D picks by name; small, medium, large and extra_large (0.06, 0.1, "
        "0.2 and 0.3 meters) are there unless changed here, and a field left out keeps the "
        "profile's.";
    profiles["additionalProperties"] = std::move(profile);
    properties["profiles"] = std::move(profiles);
    return out;
}

json::Value reflections_schema() {
    const render::ReflectionAtlasSettings defaults;
    json::Value size;
    size["type"] = "integer";
    size["enum"] = json::Array{32, 64, 128, 256, 512, 1024, 2048};
    size["default"] = static_cast<std::int64_t>(defaults.reflection_size);
    size["description"] = "Texels across each face of a reflection probe's cube.";
    json::Value count;
    count["type"] = "integer";
    count["minimum"] = 1;
    count["maximum"] = 4096;
    count["default"] = static_cast<std::int64_t>(defaults.reflection_count);
    count["description"] = "How many probes a frame reflects at most (42 are drawn at most).";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Reflection probes' cubes and the sky's reflections.";
    out["properties"]["probe_size"] = std::move(size);
    out["properties"]["probe_count"] = std::move(count);
    json::Value ggx;
    ggx["type"] = "integer";
    ggx["minimum"] = 1;
    ggx["maximum"] = 32;
    ggx["default"] = 32;
    ggx["description"] =
        "GGX samples the sky's radiance and reflection probes are blurred with: fewer are faster "
        "to filter, more are smoother on rough surfaces.";
    out["properties"]["sky_samples"] = std::move(ggx);
    return out;
}

json::Value global_illumination_schema() {
    json::Value quality;
    quality["enum"] = json::Array{"low", "high"};
    quality["default"] = "low";
    quality["description"] =
        "How VoxelGIs trace ambient light: four wide cones, or six narrower ones for high.";
    json::Value voxel_gi;
    voxel_gi["type"] = "object";
    voxel_gi["additionalProperties"] = false;
    voxel_gi["properties"]["quality"] = std::move(quality);
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["properties"]["voxel_lighting"] = std::move(voxel_gi);
    const render::SdfgiSettings sdfgi_defaults;
    const auto choice = [](json::Array choices, std::uint32_t value, std::string_view description) {
        json::Value field;
        field["type"] = "integer";
        field["enum"] = std::move(choices);
        field["default"] = static_cast<std::int64_t>(value);
        field["description"] = std::string(description);
        return field;
    };
    json::Value sdfgi;
    sdfgi["type"] = "object";
    sdfgi["additionalProperties"] = false;
    sdfgi["description"] = "SDFGI's probes and light, for every Environment3D with sdfgi_enabled.";
    sdfgi["properties"]["probe_ray_count"] =
        choice(json::Array{4, 8, 16, 32, 64, 96, 128}, sdfgi_defaults.probe_ray_count,
               "Rays each probe traces a frame: more for less noise, at more cost.");
    sdfgi["properties"]["frames_to_converge"] =
        choice(json::Array{5, 10, 15, 20, 25, 30}, sdfgi_defaults.frames_to_converge,
               "Frames a probe averages: fewer to follow changes sooner, with more noise.");
    sdfgi["properties"]["frames_to_update_lights"] =
        choice(json::Array{1, 2, 4, 8, 16}, sdfgi_defaults.frames_to_update_lights,
               "Frames over which the cells' light is updated: fewer to follow lights sooner, at "
               "more cost a frame.");
    out["properties"]["field_lighting"] = std::move(sdfgi);
    return out;
}

json::Value anti_aliasing_schema() {
    json::Value use_taa;
    use_taa["type"] = "boolean";
    use_taa["default"] = false;
    use_taa["description"] =
        "Temporal antialiasing of the 3D world in the clustered renderer: each frame is drawn with "
        "the camera moved within a pixel and blended with the frames before it.";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Antialiasing.";
    out["properties"]["taa"] = std::move(use_taa);
    return out;
}

json::Value virtual_geometry_schema() {
    json::Value pool;
    pool["type"] = "integer";
    pool["minimum"] = 0;
    pool["default"] = 0;
    pool["description"] =
        "Kilobytes of virtualized surfaces' cluster pages kept loaded in the shared global pool: "
        "their clusters' triangles load as the camera's cuts need them and the least recently used "
        "are dropped for room. 0 keeps every page loaded.";
    json::Value loads;
    loads["type"] = "integer";
    loads["minimum"] = 1;
    loads["default"] = 32;
    loads["description"] =
        "How many cluster pages are loaded at most in a frame across all virtualized surfaces.";
    json::Value async_reads;
    async_reads["type"] = "boolean";
    async_reads["default"] = false;
    async_reads["description"] =
        "Read and decode cluster pages and read back GPU feedback asynchronously during "
        "interactive frames. Headless captures force synchronous reads for determinism.";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Virtualized geometry's cluster streaming.";
    out["properties"]["streaming_pool_kb"] = std::move(pool);
    out["properties"]["max_page_loads_per_frame"] = std::move(loads);
    out["properties"]["async_reads"] = std::move(async_reads);
    return out;
}

json::Value lod_schema() {
    json::Value threshold;
    threshold["type"] = "number";
    threshold["minimum"] = 0;
    threshold["default"] = 1;
    threshold["description"] =
        "How many pixels a coarser LOD of a model's surface may be off by where it is drawn: "
        "higher draws coarser LODs nearer. 0 draws every mesh in full.";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Mesh LODs.";
    out["properties"]["threshold_pixels"] = std::move(threshold);
    return out;
}

json::Value ray_tracing_schema() {
    json::Value shadows;
    shadows["type"] = "boolean";
    shadows["default"] = false;
    shadows["description"] =
        "Opaque meshes take their lights' shadows from rays through every mesh, in the clustered "
        "renderer, on devices that trace rays; others use shadow maps.";
    json::Value samples;
    samples["type"] = "integer";
    samples["minimum"] = 1;
    samples["maximum"] = render::kMaxRayShadowSamples;
    samples["default"] = render::RayTracing3D{}.shadow_samples;
    samples["description"] =
        "Rays a pixel sends toward each light, spread across its size (light_size, "
        "light_angular_distance): more makes soft shadows less noisy and costs more.";
    json::Value occlusion;
    occlusion["type"] = "boolean";
    occlusion["default"] = false;
    occlusion["description"] =
        "The environment's SSAO is traced by rays over each opaque pixel's half of the sphere, up "
        "to ssao_radius, in the clustered renderer, on devices that trace rays; others draw SSAO.";
    json::Value occlusion_samples;
    occlusion_samples["type"] = "integer";
    occlusion_samples["minimum"] = 1;
    occlusion_samples["maximum"] = render::kMaxRayShadowSamples;
    occlusion_samples["default"] = render::RayTracing3D{}.ambient_occlusion_samples;
    occlusion_samples["description"] =
        "Rays a pixel sends for its ambient occlusion: more is less noisy and costs more.";
    json::Value reflections;
    reflections["type"] = "boolean";
    reflections["default"] = false;
    reflections["description"] =
        "The environment's SSR is traced by rays reflected off each opaque pixel, through every "
        "mesh, in the clustered renderer, on devices that trace reflections; others draw SSR.";
    json::Value reflection_samples;
    reflection_samples["type"] = "integer";
    reflection_samples["minimum"] = 1;
    reflection_samples["maximum"] = render::kMaxRayShadowSamples;
    reflection_samples["default"] = render::RayTracing3D{}.reflection_samples;
    reflection_samples["description"] =
        "Rays a pixel reflects: more make rough reflections less noisy and cost more.";
    json::Value gi;
    gi["type"] = "boolean";
    gi["default"] = false;
    gi["description"] =
        "Each opaque pixel's ambient light is traced by rays bouncing off what is near it, in the "
        "clustered renderer, on devices that trace it; others light it as before.";
    json::Value gi_samples;
    gi_samples["type"] = "integer";
    gi_samples["minimum"] = 1;
    gi_samples["maximum"] = render::kMaxRayShadowSamples;
    gi_samples["default"] = render::RayTracing3D{}.global_illumination_samples;
    gi_samples["description"] =
        "Rays a pixel sends for its ambient light: more is less noisy and costs more.";
    json::Value many;
    many["type"] = "boolean";
    many["default"] = false;
    many["description"] =
        "Omni and spot lights are lit by ReSTIR: a few lights a pixel resampled from its "
        "cluster's, last frame's and its neighbors', each with a shadow ray (a research spike: the "
        "software device draws it, others light every light as before).";
    json::Value many_candidates;
    many_candidates["type"] = "integer";
    many_candidates["minimum"] = 1;
    many_candidates["maximum"] = 32;
    many_candidates["default"] = render::RayTracing3D{}.many_light_candidates;
    many_candidates["description"] = "Lights a pixel draws from its cluster each frame.";
    json::Value many_samples;
    many_samples["type"] = "integer";
    many_samples["minimum"] = 1;
    many_samples["maximum"] = 4;
    many_samples["default"] = render::RayTracing3D{}.many_light_samples;
    many_samples["description"] =
        "Reservoirs a pixel keeps, each a light and a shadow ray: more is less noisy.";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Ray-traced effects, drawn by devices that trace rays.";
    out["properties"]["shadows"] = std::move(shadows);
    out["properties"]["shadow_samples"] = std::move(samples);
    out["properties"]["ambient_occlusion"] = std::move(occlusion);
    out["properties"]["ambient_occlusion_samples"] = std::move(occlusion_samples);
    out["properties"]["reflections"] = std::move(reflections);
    out["properties"]["reflection_samples"] = std::move(reflection_samples);
    out["properties"]["global_illumination"] = std::move(gi);
    out["properties"]["global_illumination_samples"] = std::move(gi_samples);
    out["properties"]["many_lights"] = std::move(many);
    out["properties"]["many_light_candidates"] = std::move(many_candidates);
    out["properties"]["many_light_samples"] = std::move(many_samples);
    json::Value denoiser;
    denoiser["type"] = "string";
    denoiser["pattern"] = "^[a-z0-9_]*$";
    denoiser["default"] = "";
    denoiser["description"] =
        "A denoiser a game's SDK package adds (DLSS Ray Reconstruction, NRD, FidelityFX), by "
        "name, for the shadows, occlusion, reflections and ambient light the rays trace, where it "
        "runs; none, or one that isn't added or doesn't run, keeps the engine's own smoothing.";
    out["properties"]["denoiser"] = std::move(denoiser);
    return out;
}

json::Value occlusion_culling_schema() {
    json::Value use;
    use["type"] = "boolean";
    use["default"] = false;
    use["description"] = "OccluderInstance3Ds hide the meshes behind them from the camera.";
    json::Value rays;
    rays["type"] = "integer";
    rays["minimum"] = 1;
    rays["maximum"] = 65536;
    rays["default"] = 512;
    rays["description"] =
        "Rays cast into the occluders per thread, for 8 threads: more culls more exactly and "
        "costs more.";
    json::Value jitter;
    jitter["type"] = "boolean";
    jitter["default"] = true;
    jitter["description"] =
        "Moves the rays a little each frame, so thin gaps between occluders show.";
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "Occlusion culling.";
    out["properties"]["enabled"] = std::move(use);
    out["properties"]["rays_per_thread"] = std::move(rays);
    out["properties"]["jitter_projection"] = std::move(jitter);
    return out;
}

json::Value shadows_schema() {
    const render::ShadowSettings defaults;
    json::Array qualities;
    for (const std::string_view name : render::kShadowQualityNames) {
        qualities.emplace_back(std::string(name));
    }
    const auto texels = [](std::uint32_t size, std::string description) {
        json::Value out;
        out["type"] = "integer";
        out["minimum"] = 256;
        out["maximum"] = 16384;
        out["default"] = size;
        out["description"] = std::move(description) +
                             ", in texels across, a power of two; devices draw it at most as "
                             "large as their largest texture.";
        return out;
    };
    const auto softness = [&](render::ShadowQuality quality, std::string description) {
        json::Value out;
        out["enum"] = qualities;
        out["default"] =
            std::string(render::kShadowQualityNames.at(static_cast<std::size_t>(quality)));
        out["description"] =
            std::move(description) + " are filtered: hard takes one sample, the soft ones more.";
        return out;
    };
    json::Value out;
    out["type"] = "object";
    out["additionalProperties"] = false;
    out["description"] = "The 3D shadow maps.";
    out["properties"]["directional_size"] =
        texels(defaults.directional_size, "The atlas directional lights' shadow cascades share");
    out["properties"]["directional_softness"] =
        softness(defaults.directional_quality, "How directional lights' shadow edges");
    out["properties"]["positional_atlas_size"] =
        texels(defaults.positional_size, "The atlas omni and spot lights' shadow maps share");
    out["properties"]["positional_softness"] =
        softness(defaults.positional_quality, "How omni and spot lights' shadow edges");
    return out;
}

json::Value physical_light_units_schema() {
    json::Value units;
    units["type"] = "boolean";
    units["default"] = false;
    units["description"] =
        "Lights shine by their light_intensity_lux and light_intensity_lumens, tinted by their "
        "light_temperature, and backgrounds and emission by their nits, scaled by the camera's "
        "exposure_sensitivity.";
    return units;
}

}

std::string Project::binary_name() const {
    std::string binary;
    for (const char c : name) {
        if (is_ascii_alnum(c)) {
            binary += c;
        }
    }
    return binary.empty() ? std::string("Game") : binary;
}

std::string_view TextureImport::mode_for(std::string_view path) const {
    std::string_view mode = compress_mode;
    std::size_t matched = 0;
    for (const auto& [prefix, prefix_mode] : paths) {
        const bool holds = prefix.ends_with('/') ? path.starts_with(prefix) : path == prefix;
        if (holds && prefix.size() > matched) {
            mode = prefix_mode;
            matched = prefix.size();
        }
    }
    return mode;
}

std::string Project::bundle_id() const {
    if (!id.empty()) {
        return id;
    }
    std::string lowered = binary_name();
    for (char& c : lowered) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return "com.example." + lowered;
}

json::Value project_schema() {
    json::Value window;
    window["type"] = "object";
    window["additionalProperties"] = false;
    window["description"] = "The window: its initial size in pixels and how it is shown.";
    window["properties"]["width"] = integer_property("Window width.", Project{}.window_width);
    window["properties"]["height"] = integer_property("Window height.", Project{}.window_height);
    json::Value vsync_mode;
    vsync_mode["enum"] = json::Array{"disabled", "enabled", "adaptive", "mailbox"};
    vsync_mode["default"] = Project{}.vsync_mode;
    vsync_mode["description"] =
        "How frames wait for the display: enabled waits for each refresh; disabled presents at "
        "once and may tear; mailbox shows the newest frame each refresh; adaptive waits unless "
        "a frame is late. Unsupported modes fall back to enabled.";
    window["properties"]["vsync"] = std::move(vsync_mode);
    json::Value linux_display_driver;
    linux_display_driver["enum"] = json::Array{"x11", "wayland"};
    linux_display_driver["default"] = Project{}.linux_display_driver;
    linux_display_driver["description"] =
        "The display server a game tries first on Linux, falling back to the other: x11 (through "
        "XWayland on Wayland desktops) or wayland.";
    window["properties"]["linux_display_driver"] = std::move(linux_display_driver);

    json::Value tick_hz;
    tick_hz["type"] = "number";
    tick_hz["exclusiveMinimum"] = 0;
    tick_hz["maximum"] = kMaxTickHz;
    tick_hz["default"] = Project{}.tick_hz;
    tick_hz["description"] = "Fixed simulation ticks per second.";

    json::Value max_fps;
    max_fps["type"] = "integer";
    max_fps["minimum"] = 0;
    max_fps["maximum"] = platform::kMaxFps;
    max_fps["default"] = Project{}.max_fps;
    max_fps["description"] = "Frames per second at most, e.g. 30, 60, 120 or 240; 0 means no cap.";

    json::Value clear_color;
    clear_color["type"] = "array";
    clear_color["items"]["type"] = "number";
    clear_color["items"]["minimum"] = 0;
    clear_color["items"]["maximum"] = 1;
    clear_color["minItems"] = 4;
    clear_color["maxItems"] = 4;
    clear_color["default"] = json::Array{0.3, 0.3, 0.3, 1.0};
    clear_color["description"] =
        "What the window shows behind everything, as [r, g, b, a] from 0 to 1.";
    json::Value driver;
    driver["enum"] =
        json::Array{"auto", "vulkan", "metal", "d3d12", "opengl", "opengl_es", "webgpu", "null"};
    driver["default"] = Project{}.rendering_driver;
    driver["description"] =
        "The GPU backend. auto picks the best one on each machine (on the web, WebGPU where the "
        "browser has it, else WebGL 2); opengl is OpenGL 3.3, or OpenGL ES 3.0 where that is what "
        "the system has; opengl_es is OpenGL ES 3.0; webgpu is the browser's WebGPU, on the web "
        "only; null draws nothing.";
    json::Value fallback;
    fallback["type"] = "boolean";
    fallback["default"] = Project{}.fallback_to_opengl;
    fallback["description"] = "Draw with opengl where the driver's GPU backend (Vulkan, Metal, "
                              "Direct3D 12 or WebGPU) doesn't work.";
    json::Value rendering;
    rendering["type"] = "object";
    rendering["additionalProperties"] = false;
    rendering["description"] = "How the game draws.";
    rendering["properties"]["clear_color"] = std::move(clear_color);
    rendering["properties"]["driver"] = std::move(driver);
    rendering["properties"]["fallback_to_opengl"] = std::move(fallback);
    json::Value method;
    method["enum"] = json::Array{"clustered", "compatibility"};
    method["default"] = "clustered";
    method["description"] =
        "How 3D meshes are lit: clustered sorts up to 8 directional and 512 omni and spot lights "
        "into clusters of the screen; compatibility shades every pixel with the first 64 lights, "
        "as the OpenGL drivers always do. The old names forward_plus and gl_compatibility load "
        "as these.";
    rendering["properties"]["renderer"] = std::move(method);
    json::Value texture_filter;
    texture_filter["enum"] = json::Array{"linear", "nearest"};
    texture_filter["default"] = Project{}.texture_filter;
    texture_filter["description"] =
        "How sprites whose texture_filter is \"inherit\" are sampled when scaled: linear is "
        "smooth, nearest keeps pixel art sharp.";
    rendering["properties"]["texture_filter"] = std::move(texture_filter);
    json::Value max_anisotropy;
    max_anisotropy["type"] = "integer";
    max_anisotropy["minimum"] = 1;
    max_anisotropy["maximum"] = 16;
    max_anisotropy["default"] = Project{}.max_anisotropy;
    max_anisotropy["description"] =
        "Maximum anisotropic filtering level (1 to 16) for mipmapped linear 3D textures; 1 "
        "disables anisotropic filtering.";
    rendering["properties"]["max_anisotropy"] = std::move(max_anisotropy);
    json::Value interpolation;
    interpolation["type"] = "boolean";
    interpolation["default"] = Project{}.interpolation;
    interpolation["description"] =
        "Draw sprites part of the way between fixed ticks, so motion looks smooth when the "
        "display refreshes faster than the game ticks.";
    rendering["properties"]["interpolation"] = std::move(interpolation);
    rendering["properties"]["scaling"] = scaling_schema();
    rendering["properties"]["shadows"] = shadows_schema();
    rendering["properties"]["physical_light_units"] = physical_light_units_schema();
    rendering["properties"]["depth_of_field"] = depth_of_field_schema();
    json::Value effects = effects_schema();
    for (auto& [name, effect] : effects["properties"].as_object()) {
        rendering["properties"][name] = std::move(effect);
    }
    rendering["properties"]["reflections"] = reflections_schema();
    rendering["properties"]["mesh_blend"] = mesh_blend_schema();
    json::Value lighting_settings = global_illumination_schema();
    for (auto& [name, lighting] : lighting_settings["properties"].as_object()) {
        rendering["properties"][name] = std::move(lighting);
    }
    rendering["properties"]["lightmaps"] = scene3d::lightmapping_schema();
    rendering["properties"]["anti_aliasing"] = anti_aliasing_schema();
    rendering["properties"]["lod"] = lod_schema();
    rendering["properties"]["virtual_geometry"] = virtual_geometry_schema();
    rendering["properties"]["occlusion_culling"] = occlusion_culling_schema();
    rendering["properties"]["ray_tracing"] = ray_tracing_schema();
    json::Value frame_generation;
    frame_generation["type"] = "boolean";
    frame_generation["default"] = false;
    frame_generation["description"] =
        "Show a frame made between each two drawn ones, as AMD's FSR 3 frame generation: from the "
        "3D world's motion vectors and depth in the clustered renderer and the optical flow of the "
        "pictures. The UI draws over both. Windowed games on the GPU devices; not on the web or "
        "OpenGL.";
    rendering["properties"]["frame_generation"] = std::move(frame_generation);
    json::Value frame_generator;
    frame_generator["type"] = "string";
    frame_generator["pattern"] = "^[a-z0-9_]*$";
    frame_generator["default"] = "";
    frame_generator["description"] =
        "With frame_generation, the frame generator that makes the frames: one a game's SDK "
        "package "
        "adds, such as DLSS Frame Generation, where it runs (the GPU device on Vulkan, Direct3D 12 "
        "and Metal), else the engine's own. \"\" or \"fsr3\" for the engine's own.";
    rendering["properties"]["frame_generator"] = std::move(frame_generator);
    json::Value generated_frames;
    generated_frames["type"] = "integer";
    generated_frames["minimum"] = 1;
    generated_frames["maximum"] = 3;
    generated_frames["default"] = 1;
    generated_frames["description"] =
        "How many frames frame_generator makes between each two drawn ones, as DLSS's Multi Frame "
        "Generation, at most as many as it can. The engine's own makes one.";
    rendering["properties"]["generated_frames"] = std::move(generated_frames);
    json::Value latency_reduction;
    latency_reduction["type"] = "string";
    latency_reduction["pattern"] = "^[a-z0-9_]*$";
    latency_reduction["default"] = "";
    latency_reduction["description"] =
        "The latency reduction a game's SDK package adds from a vendor's SDK, such as NVIDIA "
        "Reflex, AMD Anti-Lag 2 or Intel XeLL: each frame waits as it says, and marks where its "
        "simulation, input, drawing and present are. \"\" for none; where it doesn't run, the "
        "game logs a warning and runs without it.";
    rendering["properties"]["latency_reduction"] = std::move(latency_reduction);
    json::Value warm_up;
    warm_up["type"] = "string";
    warm_up["default"] = "";
    warm_up["description"] =
        "A .warmup.json file of the GPU pipelines to make before the first frame, as Unreal's "
        "PSO caches, so no frame stalls making one: `slash-cli run --record-warmup` writes it. "
        "\"\" for none.";
    rendering["properties"]["warm_up"] = std::move(warm_up);
    json::Value compress_mode;
    compress_mode["enum"] = json::Array{"lossless", "vram_compressed", "vram_uncompressed"};
    compress_mode["description"] =
        "How exports ship textures: lossless as the file is; vram_compressed as BC7 (desktop, web) "
        "or ASTC 4x4 (phones, web) blocks, a quarter of the GPU memory; vram_uncompressed as RGBA8 "
        "texels ready for the GPU.";
    json::Value decal_filter;
    decal_filter["enum"] = json::Array{};
    for (const std::string_view filter : render::kDecalFilterNames) {
        decal_filter["enum"].push_back(std::string(filter));
    }
    decal_filter["default"] = "linear_mipmaps";
    decal_filter["description"] = "How Decals' textures are sampled: by the nearest texel or "
                                  "linearly, and with mipmaps, blending smaller copies further "
                                  "away. Anisotropic filters are drawn as the plain mipmap ones.";
    json::Value decals;
    decals["type"] = "object";
    decals["additionalProperties"] = false;
    decals["properties"]["filter"] = std::move(decal_filter);
    json::Value textures;
    textures["type"] = "object";
    textures["additionalProperties"] = false;
    textures["description"] = "How exports ship textures, and how decals sample theirs.";
    textures["properties"]["decals"] = std::move(decals);
    textures["properties"]["compress_mode"] = compress_mode;
    textures["properties"]["compress_mode"]["default"] = TextureImport{}.compress_mode;
    textures["properties"]["paths"]["type"] = "object";
    textures["properties"]["paths"]["additionalProperties"] = std::move(compress_mode);
    textures["properties"]["paths"]["description"] =
        "Modes for folders (\"ui/\") and files, e.g. {\"ui/\": \"lossless\"}; the longest match "
        "wins.";
    rendering["properties"]["textures"] = std::move(textures);

    json::Value name = string_property("The game's name, shown in its title bar. Exported files "
                                       "use it with only letters and digits kept.");
    name["minLength"] = 1;
    name["maxLength"] = 100;

    json::Value version = string_property("Version as major.minor.patch, e.g. \"1.2.0\".");
    version["default"] = Project{}.version;

    json::Value format;
    format["const"] = kProjectFormat;

    json::Value schema;
    schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
    schema["title"] = "SlashEngine project";
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"format", "name", "main_scene"};
    json::Value& properties = schema["properties"];
    properties["format"] = std::move(format);
    properties["name"] = std::move(name);
    properties["id"] = string_property("Reverse-DNS identifier for bundles and app stores, e.g. "
                                       "\"com.example.pong\". Default: com.example.<name>.");
    properties["version"] = std::move(version);
    properties["main_scene"] =
        string_property("The scene loaded at startup, relative to the project folder, e.g. "
                        "\"scenes/main.scene.json\".");
    properties["icon"] = string_property(
        "A square image, 1024x1024 or larger, that every platform's icons are made from and the "
        "window shows, relative to the project folder. Default: the engine's icon.");
    properties["window"] = std::move(window);
    properties["tick_hz"] = std::move(tick_hz);
    properties["max_fps"] = std::move(max_fps);
    properties["rendering"] = std::move(rendering);
    properties["physics_2d"] = physics2d::settings_schema();
    properties["physics_3d"] = physics3d::settings_schema();
    properties["navigation_2d"] = navigation::settings_schema(navigation::Map::TwoD);
    properties["navigation_3d"] = navigation::settings_schema(navigation::Map::ThreeD);
    properties["npc"] = npc::settings_schema();
    json::Value gui;
    gui["type"] = "object";
    gui["additionalProperties"] = false;
    gui["description"] = "UI settings.";
    gui["properties"]["theme"] =
        string_property("A .theme.json file every control uses after its own and its parents' "
                        "themes, before the default theme, e.g. \"ui/game.theme.json\".");
    gui["properties"]["system_font_fallback"]["type"] = "boolean";
    gui["properties"]["system_font_fallback"]["default"] = true;
    gui["properties"]["system_font_fallback"]["description"] =
        "Use fonts installed on the machine for characters the project's fonts lack. Off, text "
        "lays out the same everywhere, as on the web, which has none.";
    gui["properties"]["tooltip_delay_seconds"]["type"] = "number";
    gui["properties"]["tooltip_delay_seconds"]["minimum"] = 0;
    gui["properties"]["tooltip_delay_seconds"]["default"] = 0.5;
    gui["properties"]["tooltip_delay_seconds"]["description"] =
        "Seconds the mouse rests on a control before its tooltip_text shows.";
    json::Value offset;
    offset["type"] = "array";
    offset["items"]["type"] = "number";
    offset["minItems"] = 2;
    offset["maxItems"] = 2;
    offset["default"] = json::Array{10, 10};
    offset["description"] = "Where a tooltip shows from the pointer, [x, y] pixels.";
    gui["properties"]["tooltip_offset"] = std::move(offset);
    gui["properties"]["drag_threshold"]["type"] = "integer";
    gui["properties"]["drag_threshold"]["minimum"] = 0;
    gui["properties"]["drag_threshold"]["default"] = 10;
    gui["properties"]["drag_threshold"]["description"] =
        "Pixels the mouse moves with the left button held before a drag and drop starts.";
    const auto timer = [&](std::string_view key, std::string_view type, double low, double value,
                           std::string description) {
        json::Value& field = gui["properties"][std::string(key)];
        field["type"] = std::string(type);
        if (type == "integer") {
            field["minimum"] = static_cast<std::int64_t>(low);
            field["default"] = static_cast<std::int64_t>(value);
        } else {
            field["minimum"] = low;
            field["default"] = value;
        }
        field["description"] = std::move(description);
    };
    timer("text_edit_merge_seconds", "number", 0, 3,
          "Seconds after the last edit before typing in a TextArea starts a new undo step.");
    timer("text_edit_undo_limit", "integer", 1, 1024, "The undo steps a TextArea keeps.");
    timer("type_search_ms", "integer", 0, 2000,
          "Milliseconds between the letters typed to search a popup menu's items.");
    timer("shortcut_flash_seconds", "number", 0, 0.2,
          "Seconds a button pressed by its shortcut shows pressed.");
    gui["properties"]["accessibility_support"]["enum"] = json::Array{"auto", "always", "disabled"};
    gui["properties"]["accessibility_support"]["default"] = "auto";
    gui["properties"]["accessibility_support"]["description"] =
        "When controls serve a screen reader: while one is in use (auto), always, or never "
        "(disabled). "
        "Serving one, controls with focus_mode accessibility take focus.";
    properties["ui"] = std::move(gui);
    properties["input"] = input::map_schema();
    properties["pointer"] = input::settings_schema();
    properties["audio"] = audio::settings_schema();
    properties["services"] = services::settings_schema();
    properties["localization"] = l10n::settings_schema();
    properties["xr"] = xr::settings_schema();
    json::Value gameplay;
    gameplay["type"] = "object";
    gameplay["additionalProperties"] = false;
    gameplay["required"] = json::Array{"sources"};
    gameplay["description"] = "The game's own C++ code: its components and systems.";
    json::Value& sources = gameplay["properties"]["sources"];
    sources["type"] = "array";
    sources["minItems"] = 1;
    sources["items"]["type"] = "string";
    sources["description"] =
        "Folders and .cpp files of the code, relative to the project; a folder means every .cpp "
        "file in it and its subfolders. gameplay.build makes the library the tools load, and "
        "exports link the code in.";
    properties["gameplay"] = std::move(gameplay);
    json::Value& plugins = properties["plugins"];
    plugins["type"] = "array";
    plugins["items"]["type"] = "string";
    plugins["description"] = "Plugin files, relative to the project: each names a library built "
                             "against slash_plugin.h (\"slash-cli schema plugin\") that adds "
                             "components and systems. They load before scenes open.";
    json::Value& sdks = properties["sdks"];
    sdks["type"] = "array";
    sdks["items"]["type"] = "string";
    sdks["description"] =
        "Folders of SDK packages, relative to the project: closed vendor SDKs, each with an "
        "sdk.json (\"slash-cli schema sdk\"), that exports link into the game.";
    properties["threading"] = jobs::settings_schema();
    json::Value work;
    work["type"] = "object";
    work["additionalProperties"] = false;
    work["description"] =
        "The work journal: what agents' sessions did, so a person can watch them work "
        "(\"slash-cli watch\", work.feed, work.digest).";
    json::Value& journal = work["properties"]["journal"];
    journal["type"] = "boolean";
    journal["default"] = true;
    journal["description"] =
        "Whether sessions write a line per command to .slash/work/<session>.jsonl.";
    json::Value& serve = work["properties"]["serve"];
    serve["type"] = "boolean";
    serve["default"] = true;
    serve["description"] = "Whether sessions serve themselves read-only on the loopback "
                           "interface, so watchers can ask them what they see.";
    json::Value& checkpoints = work["properties"]["checkpoints"];
    checkpoints["type"] = "boolean";
    checkpoints["default"] = true;
    checkpoints["description"] =
        "Whether sessions take checkpoints at each scene.save, each passing test.run and each "
        "work.checkpoint, to compare and go back to (slash-cli work restore).";
    json::Value& max_mb = work["properties"]["max_mb"];
    max_mb["type"] = "integer";
    max_mb["minimum"] = 1;
    max_mb["default"] = 64;
    max_mb["description"] =
        "The most the project's journals and checkpoints hold together, in MiB; the oldest "
        "sessions' go first.";
    properties["work"] = std::move(work);
    json::Value history;
    history["type"] = "object";
    history["additionalProperties"] = false;
    history["description"] =
        "Project history: a field-level log of the edits that changed the project, kept per "
        "project or shared with a team.";
    json::Value& mode = history["properties"]["mode"];
    mode["type"] = "string";
    mode["enum"] = json::Array{"local", "shared", "off"};
    mode["default"] = "local";
    mode["description"] =
        "Where history is kept: in this project's .slash/history (local), in the shared folder "
        "or server (shared), or not recorded (off).";
    json::Value& dir = history["properties"]["dir"];
    dir["type"] = "string";
    dir["description"] =
        "Folder the history store is kept in, relative to the project; .slash/history for local "
        "and history for shared unless set.";
    json::Value& ignore = history["properties"]["ignore"];
    ignore["type"] = "array";
    ignore["items"]["type"] = "string";
    ignore["description"] =
        "Project path prefixes whose files history does not track, such as .slash/, build/ and "
        ".git/.";
    json::Value& history_max_mb = history["properties"]["max_mb"];
    history_max_mb["type"] = "integer";
    history_max_mb["minimum"] = 1;
    history_max_mb["default"] = 1024;
    history_max_mb["description"] = "The most the history store holds, in MiB.";
    json::Value& server = history["properties"]["server"];
    server["type"] = "string";
    server["description"] =
        "URL of the shared history server, when shared history is kept on one; empty for a "
        "shared folder.";
    json::Value& token_env = history["properties"]["token_env"];
    token_env["type"] = "string";
    token_env["default"] = "SLASH_HISTORY_TOKEN";
    token_env["description"] =
        "Name of the environment variable that holds the shared history server's bearer token.";
    properties["history"] = std::move(history);
    return schema;
}

std::vector<json::ValidationError> validate_project(const json::Value& given) {
    json::Value upgraded;
    const json::Value& project = world::current_settings(given, upgraded);
    std::vector<json::ValidationError> errors = json::validate(project, project_schema());
    if (!errors.empty()) {
        return errors;
    }
    if (const json::Value* id = project.find("id"); id != nullptr && !valid_id(id->as_string())) {
        errors.push_back({"/id", "expected a reverse-DNS identifier such as "
                                 "\"com.example.pong\": letters, digits, '-' and '_' in two or "
                                 "more parts separated by dots"});
    }
    if (const json::Value* version = project.find("version");
        version != nullptr && !valid_version(version->as_string())) {
        errors.push_back({"/version", "expected major.minor.patch, e.g. \"1.2.0\""});
    }
    const std::string& main_scene = project.find("main_scene")->as_string();
    check_project_path(errors, "/main_scene", main_scene, ".scene.json");
    if (const json::Value* icon = project.find("icon");
        icon != nullptr && !icon->as_string().empty()) {
        check_project_path(errors, "/icon", icon->as_string());
    }
    if (const json::Value* gui = project.find("ui"); gui != nullptr) {
        if (const json::Value* theme = gui->find("theme");
            theme != nullptr && !theme->as_string().empty()) {
            check_project_path(errors, "/ui/theme", theme->as_string(), ".theme.json");
        }
    }
    if (const json::Value* rendering = project.find("rendering"); rendering != nullptr) {
        if (const json::Value* cache = rendering->find("warm_up");
            cache != nullptr && cache->is_string() && !cache->as_string().empty()) {
            check_project_path(errors, "/rendering/warm_up", cache->as_string(), ".warmup.json");
        }
        if (const json::Value* textures = rendering->find("textures"); textures != nullptr) {
            if (const json::Value* paths = textures->find("paths"); paths != nullptr) {
                for (const auto& [path, mode] : paths->as_object()) {
                    const std::string_view folder =
                        path.ends_with('/') ? std::string_view(path).substr(0, path.size() - 1)
                                            : std::string_view(path);
                    if (!is_project_path(folder)) {
                        errors.push_back({"/rendering/textures/paths/" + json::pointer_escape(path),
                                          "expected a folder ending in '/' or a file inside the "
                                          "project, separated by '/', with no \".\" or \"..\" "
                                          "parts"});
                    }
                }
            }
        }
        if (const json::Value* scaling = rendering->find("scaling"); scaling != nullptr) {
            if (const json::Value* mode = scaling->find("mode"); mode != nullptr) {
                if (std::string problem = render::scaling_mode_problem(mode->as_string());
                    !problem.empty()) {
                    errors.push_back({"/rendering/scaling/mode", std::move(problem)});
                }
            }
            if (const json::Value* upscaler = scaling->find("upscaler");
                upscaler != nullptr && !std::ranges::all_of(upscaler->as_string(), [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
                })) {
                errors.push_back({"/rendering/scaling/upscaler",
                                  "expected lowercase letters, digits and underscores, as "
                                  "render::add_upscaler names upscalers"});
            }
        }
        if (const json::Value* shadows = rendering->find("shadows"); shadows != nullptr) {
            for (const std::string_view key : {"directional_size", "positional_atlas_size"}) {
                const json::Value* size = shadows->find(key);
                if (size != nullptr &&
                    !render::valid_shadow_atlas_size(static_cast<std::uint32_t>(size->as_int()))) {
                    errors.push_back({"/rendering/shadows/" + std::string(key),
                                      "expected a power of two from 256 to 16384"});
                }
            }
        }
        if (const json::Value* virtual_geometry = rendering->find("virtual_geometry");
            virtual_geometry != nullptr) {
            const auto fits_size = [](const json::Value& value, std::size_t min_value,
                                      std::size_t max_value) {
                if (!value.is_integral()) {
                    return false;
                }
                if (value.is_int()) {
                    const std::int64_t signed_value = value.as_int();
                    if (signed_value < 0) {
                        return false;
                    }
                    const auto unsigned_value = static_cast<std::uint64_t>(signed_value);
                    return unsigned_value >= min_value && unsigned_value <= max_value;
                }
                const double number = value.as_double();
                constexpr double kTwoTo64 = 18446744073709551616.0;
                if (!std::isfinite(number) || number < static_cast<double>(min_value) ||
                    number >= kTwoTo64) {
                    return false;
                }
                const auto unsigned_value = static_cast<std::uint64_t>(number);
                return unsigned_value >= min_value && unsigned_value <= max_value;
            };
            constexpr std::size_t kMaxPoolKb = std::numeric_limits<std::size_t>::max() / 1024U;
            constexpr std::size_t kMaxPageLoads = std::numeric_limits<std::size_t>::max();
            if (const json::Value* pool = virtual_geometry->find("streaming_pool_kb");
                pool != nullptr && !fits_size(*pool, 0U, kMaxPoolKb)) {
                errors.push_back({"/rendering/virtual_geometry/streaming_pool_kb",
                                  "expected an integer from 0 to " + std::to_string(kMaxPoolKb)});
            }
            if (const json::Value* loads = virtual_geometry->find("max_page_loads_per_frame");
                loads != nullptr && !fits_size(*loads, 1U, kMaxPageLoads)) {
                errors.push_back(
                    {"/rendering/virtual_geometry/max_page_loads_per_frame",
                     "expected an integer from 1 to " + std::to_string(kMaxPageLoads)});
            }
            if (const json::Value* async_reads = virtual_geometry->find("async_reads");
                async_reads != nullptr && !async_reads->is_bool()) {
                errors.push_back({"/rendering/virtual_geometry/async_reads", "expected a boolean"});
            }
        }
    }
    if (const json::Value* gameplay = project.find("gameplay"); gameplay != nullptr) {
        const json::Array& sources = gameplay->find("sources")->as_array();
        for (std::size_t i = 0; i < sources.size(); ++i) {
            check_project_path(errors, "/gameplay/sources/" + std::to_string(i),
                               sources[i].as_string());
        }
    }
    if (const json::Value* plugins = project.find("plugins"); plugins != nullptr) {
        const json::Array& files = plugins->as_array();
        for (std::size_t i = 0; i < files.size(); ++i) {
            check_project_path(errors, "/plugins/" + std::to_string(i), files[i].as_string(),
                               ".plugin.json");
        }
    }
    if (const json::Value* sdks = project.find("sdks"); sdks != nullptr) {
        const json::Array& folders = sdks->as_array();
        for (std::size_t i = 0; i < folders.size(); ++i) {
            if (!is_project_path(folders[i].as_string())) {
                errors.push_back({"/sdks/" + std::to_string(i),
                                  "expected a folder inside the project, separated by '/', with "
                                  "no \".\" or \"..\" parts"});
            }
        }
    }
    if (const json::Value* input = project.find("input"); input != nullptr) {
        auto found = input::validate_map(*input, "/input");
        errors.insert(errors.end(), std::make_move_iterator(found.begin()),
                      std::make_move_iterator(found.end()));
    }
    if (const json::Value* audio = project.find("audio"); audio != nullptr) {
        auto found = audio::validate_settings(*audio, "/audio");
        errors.insert(errors.end(), std::make_move_iterator(found.begin()),
                      std::make_move_iterator(found.end()));
    }
    if (const json::Value* services = project.find("services"); services != nullptr) {
        auto found = services::validate_settings(*services, "/services");
        errors.insert(errors.end(), std::make_move_iterator(found.begin()),
                      std::make_move_iterator(found.end()));
    }
    if (const json::Value* settings = project.find("localization"); settings != nullptr) {
        auto found = l10n::validate_settings(*settings, "/localization");
        errors.insert(errors.end(), std::make_move_iterator(found.begin()),
                      std::make_move_iterator(found.end()));
    }
    if (const json::Value* settings = project.find("xr"); settings != nullptr) {
        auto found = xr::validate_settings(*settings, "/xr");
        errors.insert(errors.end(), std::make_move_iterator(found.begin()),
                      std::make_move_iterator(found.end()));
    }
    return errors;
}

Result<Project> parse_project(const json::Value& given) {
    json::Value upgraded;
    const json::Value& project = world::current_settings(given, upgraded);
    if (const auto errors = validate_project(project); !errors.empty()) {
        const json::ValidationError& first = errors.front();
        return make_error(ErrorCode::InvalidArgument,
                          std::string(kProjectFile) + " " +
                              (first.path.empty() ? std::string("root") : first.path) + ": " +
                              first.message);
    }
    Project out;
    out.name = project.find("name")->as_string();
    out.main_scene = project.find("main_scene")->as_string();
    if (const json::Value* id = project.find("id"); id != nullptr) {
        out.id = id->as_string();
    }
    if (const json::Value* version = project.find("version"); version != nullptr) {
        out.version = version->as_string();
    }
    if (const json::Value* icon = project.find("icon"); icon != nullptr) {
        out.icon = icon->as_string();
    }
    if (const json::Value* settings = project.find("npc"); settings != nullptr) {
        out.npc = npc::parse_settings(*settings);
    }
    if (const json::Value* window = project.find("window"); window != nullptr) {
        if (const json::Value* width = window->find("width"); width != nullptr) {
            out.window_width = static_cast<int>(width->as_int());
        }
        if (const json::Value* height = window->find("height"); height != nullptr) {
            out.window_height = static_cast<int>(height->as_int());
        }
        if (const json::Value* vsync = window->find("vsync"); vsync != nullptr) {
            out.vsync_mode = vsync->as_string();
        }
        if (const json::Value* driver = window->find("linux_display_driver"); driver != nullptr) {
            out.linux_display_driver = driver->as_string();
        }
    }
    if (const json::Value* tick_hz = project.find("tick_hz"); tick_hz != nullptr) {
        out.tick_hz = tick_hz->as_double();
    }
    if (const json::Value* max_fps = project.find("max_fps"); max_fps != nullptr) {
        out.max_fps = static_cast<int>(max_fps->as_int());
    }
    if (const json::Value* rendering = project.find("rendering"); rendering != nullptr) {
        if (const json::Value* color = rendering->find("clear_color"); color != nullptr) {
            const json::Array& channels = color->as_array();
            for (std::size_t i = 0; i < out.clear_color.size(); ++i) {
                out.clear_color.at(i) = static_cast<float>(channels.at(i).as_double());
            }
        }
        if (const json::Value* driver = rendering->find("driver"); driver != nullptr) {
            out.rendering_driver = driver->as_string();
        }
        if (const json::Value* fallback = rendering->find("fallback_to_opengl");
            fallback != nullptr) {
            out.fallback_to_opengl = fallback->as_bool();
        }
        if (const json::Value* method = rendering->find("renderer"); method != nullptr) {
            out.rendering_method = render::parse_render_method(method->as_string())
                                       .value_or(render::RenderMethod::ForwardPlus);
        }
        if (const json::Value* filter = rendering->find("texture_filter"); filter != nullptr) {
            out.texture_filter = filter->as_string();
        }
        if (const json::Value* max_anisotropy = rendering->find("max_anisotropy");
            max_anisotropy != nullptr) {
            out.max_anisotropy = static_cast<int>(max_anisotropy->as_int());
        }
        if (const json::Value* interpolation = rendering->find("interpolation");
            interpolation != nullptr) {
            out.interpolation = interpolation->as_bool();
        }
        if (const json::Value* scaling = rendering->find("scaling"); scaling != nullptr) {
            out.scaling = render::scaling_from_json(*scaling);
        }
        out.shadows = render::shadow_settings_from_json(*rendering);
        if (const json::Value* dof = rendering->find("depth_of_field"); dof != nullptr) {
            out.depth_of_field = render::depth_of_field_settings_from_json(*dof);
        }
        if (const json::Value* ssao = rendering->find("ssao"); ssao != nullptr) {
            out.ssao = render::ssao_settings_from_json(*ssao);
        }
        if (const json::Value* ssr = rendering->find("ssr"); ssr != nullptr) {
            out.ssr = render::ssr_settings_from_json(*ssr);
        }
        if (const json::Value* fog = rendering->find("volumetric_fog"); fog != nullptr) {
            out.volumetric_fog = render::volumetric_fog_settings_from_json(*fog);
        }
        if (const json::Value* subsurface = rendering->find("subsurface"); subsurface != nullptr) {
            out.subsurface = render::subsurface_settings_from_json(*subsurface);
        }
        if (const json::Value* mesh_blend = rendering->find("mesh_blend"); mesh_blend != nullptr) {
            out.mesh_blend = render::mesh_blend_settings_from_json(*mesh_blend);
        }
        if (const json::Value* reflections = rendering->find("reflections");
            reflections != nullptr) {
            out.reflection_atlas = render::reflection_atlas_settings_from_json(*reflections);
        }
        out.voxel_gi_high_quality = render::voxel_gi_high_quality(*rendering);
        out.sdfgi = render::sdfgi_settings_from_json(*rendering);
        out.use_taa = render::use_taa(*rendering);
        out.frame_generation = render::frame_generation(*rendering);
        out.frame_generator = render::frame_generator(*rendering);
        out.generated_frames = render::generated_frames(*rendering);
        if (const json::Value* latency = rendering->find("latency_reduction");
            latency != nullptr && latency->is_string()) {
            out.latency_reduction = latency->as_string();
        }
        if (const json::Value* cache = rendering->find("warm_up");
            cache != nullptr && cache->is_string()) {
            out.warm_up = cache->as_string();
        }
        out.decal_filter = render::decal_filter(*rendering);
        out.mesh_lod_threshold = render::mesh_lod_threshold(*rendering);
        out.cluster_streaming = scene3d::cluster_streaming_settings(*rendering);
        out.ggx_samples = render::sky_ggx_samples(*rendering);
        out.probe_update_speed = scene3d::lightmapping_settings(*rendering).probe_update_speed;
        out.occlusion_culling = render::occlusion_culling(*rendering);
        out.ray_tracing = render::ray_tracing(*rendering);
        if (const json::Value* textures = rendering->find("textures"); textures != nullptr) {
            if (const json::Value* mode = textures->find("compress_mode"); mode != nullptr) {
                out.texture_import.compress_mode = mode->as_string();
            }
            if (const json::Value* paths = textures->find("paths"); paths != nullptr) {
                for (const auto& [path, mode] : paths->as_object()) {
                    out.texture_import.paths.emplace(path, mode.as_string());
                }
            }
        }
    }
    if (const json::Value* physics = project.find("physics_2d"); physics != nullptr) {
        out.physics_2d = physics2d::parse_settings(*physics);
    }
    if (const json::Value* physics = project.find("physics_3d"); physics != nullptr) {
        out.physics_3d = physics3d::parse_settings(*physics);
    }
    if (const json::Value* map = project.find("navigation_2d"); map != nullptr) {
        out.navigation.map_2d = navigation::parse_settings(navigation::Map::TwoD, *map);
    }
    if (const json::Value* map = project.find("navigation_3d"); map != nullptr) {
        out.navigation.map_3d = navigation::parse_settings(navigation::Map::ThreeD, *map);
    }
    if (const json::Value* gui = project.find("ui"); gui != nullptr) {
        ui::Settings timers;
        ui::read_settings(*gui, timers);
        out.gui_theme = std::move(timers.theme);
        out.allow_system_fallback = timers.allow_system_fallback;
        out.tooltip_delay_sec = timers.tooltip_delay_sec;
        out.tooltip_position_offset = timers.tooltip_position_offset;
        out.drag_threshold = timers.drag_threshold;
        out.accessibility_support = std::move(timers.accessibility_support);
        out.text_edit_idle_detect_sec = timers.text_edit_idle_detect_sec;
        out.text_edit_undo_stack_max_size = timers.text_edit_undo_stack_max_size;
        out.incremental_search_max_interval_msec = timers.incremental_search_max_interval_msec;
        out.button_shortcut_feedback_highlight_time =
            timers.button_shortcut_feedback_highlight_time;
    }
    if (const json::Value* input = project.find("input"); input != nullptr) {
        auto map = input::parse_map(*input);
        if (!map) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(kProjectFile) + " /input" + map.error().message);
        }
        out.input = std::move(map).value();
    }
    if (const json::Value* devices = project.find("pointer"); devices != nullptr) {
        out.input_devices = input::parse_settings(*devices);
    }
    if (const json::Value* audio = project.find("audio"); audio != nullptr) {
        out.audio = audio::parse_settings(*audio);
    }
    if (const json::Value* services = project.find("services"); services != nullptr) {
        out.services = services::parse_settings(*services);
    }
    if (const json::Value* settings = project.find("localization"); settings != nullptr) {
        out.internationalization = l10n::parse_settings(*settings);
    }
    if (const json::Value* settings = project.find("xr"); settings != nullptr) {
        out.xr = xr::parse_settings(*settings);
    }
    if (const json::Value* gameplay = project.find("gameplay"); gameplay != nullptr) {
        for (const json::Value& source : gameplay->find("sources")->as_array()) {
            out.gameplay_sources.push_back(source.as_string());
        }
    }
    if (const json::Value* plugins = project.find("plugins"); plugins != nullptr) {
        for (const json::Value& file : plugins->as_array()) {
            out.plugins.push_back(file.as_string());
        }
    }
    if (const json::Value* sdks = project.find("sdks"); sdks != nullptr) {
        for (const json::Value& folder : sdks->as_array()) {
            out.sdks.push_back(folder.as_string());
        }
    }
    if (const json::Value* threading = project.find("threading"); threading != nullptr) {
        out.max_threads = jobs::parse_max_threads(*threading);
    }
    return out;
}

Result<Project> load_project(std::string_view folder) {
    const std::string path = join_path(folder, kProjectFile);
    auto text = platform::read_file(path);
    if (!text) {
        return make_error(ErrorCode::NotFound, "no " + std::string(kProjectFile) + " in \"" +
                                                   std::string(folder) +
                                                   R"("; run "slash-cli init" to create one)");
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(kProjectFile) + ": " + parsed.error().message);
    }
    return parse_project(parsed.value());
}

json::Value new_project(std::string_view name, std::string_view main_scene) {
    json::Value project;
    project["format"] = kProjectFormat;
    project["name"] = name;
    project["main_scene"] = main_scene;
    project["version"] = Project{}.version;
    return project;
}

std::string join_path(std::string_view folder, std::string_view relative) {
    std::string path(folder);
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    path += relative;
    return path;
}

Result<render::WarmUp> warm_up_pipelines(render::RenderDevice& device, const Project& project,
                                         std::string_view folder) {
    if (project.warm_up.empty()) {
        return render::WarmUp{};
    }
    auto text = platform::read_file(join_path(folder, project.warm_up));
    if (!text) {
        return make_error(text.error().code,
                          "rendering.warm_up " + project.warm_up + ": " + text.error().message);
    }
    auto document = json::parse(text.value());
    if (!document) {
        return make_error(ErrorCode::InvalidArgument,
                          project.warm_up + ": " + document.error().message);
    }
    auto keys = render::parse_pipelines(document.value());
    if (!keys) {
        return make_error(ErrorCode::InvalidArgument, project.warm_up + keys.error().message);
    }
    auto warmed = device.warm_up(keys.value());
    if (warmed) {
        log::info("pipelines warmed", {{"file", project.warm_up},
                                       {"made", warmed.value().made},
                                       {"waiting", warmed.value().waiting},
                                       {"failed", warmed.value().failed}});
    }
    return warmed;
}

Result<std::size_t> save_pipelines(const render::RenderDevice& device, std::string_view folder,
                                   std::string_view path) {
    const std::string file = join_path(folder, path);
    std::vector<render::PipelineKey> keys;
    if (platform::exists(file)) {
        auto text = platform::read_file(file);
        if (!text) {
            return text.error();
        }
        auto document = json::parse(text.value());
        if (!document) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(path) + ": " + document.error().message);
        }
        auto listed = render::parse_pipelines(document.value());
        if (!listed) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(path) + listed.error().message);
        }
        keys = std::move(listed).value();
    }
    keys = render::merge_pipelines(std::move(keys), device.pipelines());
    if (auto written =
            platform::write_file(file, json::write(render::pipelines_document(keys)) + "\n");
        !written) {
        return written.error();
    }
    return keys.size();
}

world::FileReader folder_reader(std::string folder) {
    return [folder = std::move(folder)](std::string_view path) -> Result<std::string> {
        if (!is_project_path(path)) {
            return make_error(ErrorCode::PermissionDenied,
                              "path \"" + std::string(path) +
                                  "\" is not inside the project folder");
        }
        return platform::read_file_in(folder, path);
    };
}

}
