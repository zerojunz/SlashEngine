# Compressed textures (src/texture_codec.cpp) through bc7enc_rdo and astc-encoder. Both decode
# exactly as the formats specify, so pixels are the same on every platform. Games only decode,
# so their builds leave the encoders out; slash-cli, slash-mcp and the tests compress too, with
# slash::texture_encoder. astc-encoder is built without SIMD, so it makes the same blocks on
# every machine.
set(slash_texture_encoders OFF)
if(SLASH_BUILD_TOOLS OR SLASH_BUILD_TESTS)
    set(slash_texture_encoders ON)
endif()
add_library(slash_bc7 STATIC ${bc7enc_rdo_SOURCE_DIR}/bc7decomp.cpp)
if(slash_texture_encoders)
    target_sources(slash_bc7 PRIVATE ${bc7enc_rdo_SOURCE_DIR}/bc7enc.cpp)
endif()
target_include_directories(slash_bc7 SYSTEM PUBLIC ${bc7enc_rdo_SOURCE_DIR})
target_compile_options(slash_bc7 PRIVATE "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")
set(slash_astc_sources "")
foreach(file averages_and_directions block_sizes color_quantize color_unquantize
        compress_symbolic compute_variance decompress_symbolic diagnostic_trace entry
        find_best_partitioning ideal_endpoints_and_weights image integer_sequence mathlib
        mathlib_softfloat partition_tables percentile_tables pick_best_endpoint_format
        quantization symbolic_physical weight_align weight_quant_xfer_tables)
    list(APPEND slash_astc_sources ${astc-encoder_SOURCE_DIR}/Source/astcenc_${file}.cpp)
endforeach()
add_library(slash_astcenc STATIC ${slash_astc_sources})
target_include_directories(slash_astcenc SYSTEM PUBLIC ${astc-encoder_SOURCE_DIR}/Source)
target_compile_definitions(slash_astcenc PRIVATE ASTCENC_SSE=0 ASTCENC_AVX=0 ASTCENC_NEON=0
    ASTCENC_SVE=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
if(NOT slash_texture_encoders)
    target_compile_definitions(slash_astcenc PRIVATE ASTCENC_DECOMPRESS_ONLY)
endif()
target_compile_options(slash_astcenc PRIVATE
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

# JPEG textures and 16-bit heightmaps through stb_image and stb_image_write (src/image_codecs.c),
# with no SIMD, so a file decodes and encodes to the same bytes everywhere.
add_library(slash_image_codecs STATIC src/image_codecs.c)
target_include_directories(slash_image_codecs SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_compile_options(slash_image_codecs PRIVATE
    "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

add_library(slash_render
    src/clusters.cpp
    src/compositor.cpp
    src/d3d12_rays.cpp
    src/decal.cpp
    src/denoiser.cpp
    src/device.cpp
    src/forward_post.cpp
    src/frame_graph.cpp
    src/frame_generation.cpp
    src/frame_generator.cpp
    src/fsr2.cpp
    src/fsr3.cpp
    src/gl_device.cpp
    src/grains_solve.cpp
    src/ies.cpp
    src/gpu_device.cpp
    src/hlsl_compiler.cpp
    src/image.cpp
    src/latency.cpp
    src/light.cpp
    src/light_units.cpp
    src/material.cpp
    src/mesh.cpp
    src/mesh_blend.cpp
    src/mesh_map_trace.cpp
    src/native_copy.cpp
    src/particle_layout.cpp
    src/particles.cpp
    src/particle_layout_3d.cpp
    src/particles3d.cpp
    src/path_trace.cpp
    src/pipelines.cpp
    src/post.cpp
    src/ray_records.cpp
    src/ray_shadows.cpp
    src/restir.cpp
    src/splats.cpp
    src/resize.cpp
    src/sdfgi.cpp
    src/sdfgi_gpu.cpp
    src/mesh_cull.cpp
    src/skin_gpu.cpp
    src/shader.cpp
    src/shader_vm.cpp
    src/shadow.cpp
    src/sky.cpp
    src/software_device.cpp
    src/ssao.cpp
    src/reflection.cpp
    src/ssr.cpp
    src/subsurface.cpp
    src/taa.cpp
    src/texture_codec.cpp
    src/texture_graph.cpp
    src/uniforms.cpp
    src/upscaler.cpp
    src/volumetric_fog.cpp
    src/voxel_gi.cpp
    src/vulkan_rays.cpp)
add_library(slash::render ALIAS slash_render)
# Rays decide which triangles they meet, splats blend in order, color temperatures tint lights and
# grains' CPU twin stands for the engine's own solver, so their math is the same on every machine.
set_source_files_properties(src/grains_solve.cpp src/light_units.cpp src/path_trace.cpp
    src/ray_shadows.cpp src/restir.cpp src/splats.cpp src/texture_graph.cpp
    PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

target_include_directories(slash_render PUBLIC include)
target_link_libraries(slash_render
    PUBLIC slash::core
    PRIVATE slash_astcenc slash_bc7 slash_image_codecs SDL3::SDL3-static)
slash_engine_target(slash_render)
# Vulkan's headers, which SDL carries, for the ray queries the GPU device records itself
# (src/vulkan_rays.cpp).
target_include_directories(slash_render SYSTEM PRIVATE ${SDL3_SOURCE_DIR}/src/video/khronos)
# FastNoiseLite for texture graphs' noise passes (src/texture_graph.cpp), as engine/procedural.
target_include_directories(slash_render SYSTEM PRIVATE ${FastNoiseLite_SOURCE_DIR}/Cpp)

# Apple's MetalFX scalers (src/metalfx.mm), linked weakly so games still start on macOS 11 and
# iOS 14, where MetalFX isn't. The iOS Simulator has none.
if(APPLE AND NOT CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    target_sources(slash_render PRIVATE src/metalfx.mm)
    set_source_files_properties(src/metalfx.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(slash_render PRIVATE "-framework Metal" "-weak_framework MetalFX")
else()
    target_sources(slash_render PRIVATE src/metalfx_none.cpp)
endif()

# Copies into OpenXR swapchains' Metal textures (src/native_copy_metal.mm).
if(APPLE)
    target_sources(slash_render PRIVATE src/native_copy_metal.mm)
    set_source_files_properties(src/native_copy_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(slash_render PRIVATE "-framework Metal")
endif()

# Ray tracing on macOS's Metal (src/metal_rays.mm), on GPUs that support it from macOS 13, which
# make_metal_rays checks once for the whole file.
if(APPLE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_sources(slash_render PRIVATE src/metal_rays.mm)
    set_source_files_properties(src/metal_rays.mm PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc;-Wno-unguarded-availability-new")
else()
    target_sources(slash_render PRIVATE src/metal_rays_none.cpp)
endif()

# Web builds draw with WebGPU where the browser has it, through Dawn's webgpu.h for Emscripten
# (emdawnwebgpu), which Emscripten fetches as a port pinned to its version. web/webgpu.js asks the
# browser for the device before main() runs.
if(EMSCRIPTEN)
    target_sources(slash_render PRIVATE src/webgpu_device.cpp)
    target_compile_options(slash_render PRIVATE --use-port=emdawnwebgpu)
    target_link_options(slash_render INTERFACE --use-port=emdawnwebgpu
        "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/web/webgpu.js")
endif()

if(slash_texture_encoders)
    add_library(slash_texture_encoder STATIC src/texture_encoder.cpp)
    add_library(slash::texture_encoder ALIAS slash_texture_encoder)
    target_link_libraries(slash_texture_encoder PUBLIC slash::render PRIVATE slash_astcenc slash_bc7)
    slash_engine_target(slash_texture_encoder)
    set_source_files_properties(src/texture_encoder.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
endif()
# The software device draws the same pixels, and particles and their graphs move the same, on
# every platform: no fused multiply-adds, which arm64 compilers would otherwise emit and x86-64
# ones not.
set_source_files_properties(src/clusters.cpp src/compositor.cpp src/decal.cpp src/device.cpp src/forward_post.cpp
    src/frame_generation.cpp src/fsr2.cpp src/fsr3.cpp src/ies.cpp src/material.cpp src/mesh.cpp
    src/mesh_blend.cpp
    src/particle_layout_3d.cpp
    src/particles.cpp src/particles3d.cpp
    src/path_trace.cpp
    src/post.cpp src/resize.cpp src/shader_vm.cpp src/shadow.cpp src/reflection.cpp src/sky.cpp
    src/light.cpp src/sdfgi.cpp src/software_device.cpp
    src/ssao.cpp src/ssr.cpp src/subsurface.cpp src/taa.cpp src/upscaler.cpp
    src/volumetric_fog.cpp src/voxel_gi.cpp
    PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

# Regenerates src/*_shaders.hpp from shaders/*.hlsl. The headers are committed, so only someone
# changing a shader needs glslang, SPIRV-Cross and Tint.
find_program(SLASH_GLSLANG NAMES glslangValidator glslang)
find_program(SLASH_SPIRV_CROSS NAMES spirv-cross)
find_program(SLASH_TINT NAMES tint)
set(slash_shader_headers "")
# Each shader as file:Name, then compute for compute shaders (compute3d for the 3D particle
# shaders, which include particles_3d.hlsl), and 3d for the mesh shader and depth for the shadow
# pass shader, whose varyings GLSL names apart from the canvas shaders' and
# whose depth it maps to OpenGL's, and post for the post passes and the radiance filter, which
# have no varyings, as sky, the sky's, whose atmosphere and clouds make its code come in pieces. The mesh shader's code is long enough to come in pieces, and its fifteen
# textures put its WGSL samplers 16 bindings after them instead of 8, as the thirteen textures of
# the clustered renderer's post passes (post16) do. clustered is the mesh shader's clustered
# fragment stage, which reads storage buffers, and normal its fragment stage for the clustered
# renderer's normal-roughness
# prepass; motion is that prepass with TAA's motion vectors, whose vertex stage reads where each
# vertex was in the frame before and whose varyings carry it. The SSAO and SSR passes (ssao) are post passes with twelve and eight textures whose
# code comes in pieces; ssr_trace is the SSR trace's fragment stage, which draws with ssr's vertex
# stage. FSR 2's passes (fsr2) share fsr2.hlsl and have no GLSL ES, as the OpenGL devices upscale
# bilinearly instead; fsr2_storage is its depth clip pass, which reads a storage buffer, and
# fsr2_compute its reconstruct pass. FSR 3's (fsr3, fsr3_storage, fsr3_compute) share fsr3.hlsl
# the same way, its prepare reactivity pass reading the storage buffer. Volumetric fog's passes (fog_compute) are a compute shader
# over the shadow atlases and the sky's radiance, which takes tonemap.hlsl's colors, and fog_sky
# the pass that draws the sky through the fog, whose fragment stage reads it as a storage buffer.
# Frame generation's passes are one compute shader that includes nothing (compute_alone), and
# its draw pass reads the generated frame as fog_sky reads the fog. SDFGI's passes over its
# cascades (sdfgi_compute) include sdfgi_common.hlsl, as its gather pass (sdfgi_draw) does, whose
# fragment stage reads the cascades as storage buffers and which the OpenGL devices don't draw;
# its voxelization is a compute shader of its own. mesh_plain and shadow_plain
# (3d_plain and depth_plain) are the mesh and shadow shaders without alpha hash, GLSL ES only.
# mesh_instanced and mesh_motion_instanced (instanced) are the mesh and motion shaders' vertex
# stages that read the draws of a run as instances from storage buffers, with no GLSL ES.
# mesh_blend_id (normal_alone) is the prepass's fragment stage writing a draw's mesh blending slot,
# and mesh_blend (post_alone) the mesh blending pass, neither with GLSL ES, as the OpenGL devices
# draw with the compatibility renderer, which doesn't blend meshes.
set(slash_shaders sprite:Sprite material:Material mesh:Mesh:3d
    mesh_clustered:MeshClustered:clustered mesh_normal:MeshNormal:normal
    mesh_motion:MeshMotion:motion mesh_subsurface:MeshSubsurface:clustered
    mesh_blend_id:MeshBlendId:normal_alone shadow:Shadow:depth
    mesh_plain:MeshPlain:3d_plain shadow_plain:ShadowPlain:depth_plain
    mesh_instanced:MeshInstanced:instanced
    mesh_motion_instanced:MeshMotionInstanced:instanced
    post:Post:post sky:Sky:sky forward_post:ForwardPost:ssao ssao:Ssao:ssao ssr:Ssr:ssao
    ssr_trace:SsrTrace:ssr_trace radiance:Radiance:post taa:Taa:post subsurface:Subsurface:post
    mesh_blend:MeshBlend:post_alone
    fsr2_luma:Fsr2Luma:fsr2 fsr2_dilate:Fsr2Dilate:fsr2
    fsr2_reconstruct:Fsr2Reconstruct:fsr2_compute fsr2_depth_clip:Fsr2DepthClip:fsr2_storage
    fsr2_lock:Fsr2Lock:fsr2 fsr2_accumulate:Fsr2Accumulate:fsr2 fsr2_rcas:Fsr2Rcas:fsr2
    fsr3_prepare:Fsr3Prepare:fsr3 fsr3_reconstruct:Fsr3Reconstruct:fsr3_compute
    fsr3_pyramid:Fsr3Pyramid:fsr3 fsr3_reduce:Fsr3Reduce:fsr3
    fsr3_shading_change:Fsr3ShadingChange:fsr3 fsr3_reactivity:Fsr3Reactivity:fsr3_storage
    fsr3_lock:Fsr3Lock:fsr3 fsr3_instability:Fsr3Instability:fsr3
    fsr3_accumulate:Fsr3Accumulate:fsr3
    particles_process:ParticlesProcess:compute
    particles_emit:ParticlesEmit:compute particles_draw:ParticlesDraw:compute
    particles_process_3d:ParticlesProcess3D:compute3d particles_sort_3d:ParticlesSort3D:compute3d
    particles_mesh_3d:ParticlesMesh3D:compute3d particles_stages_3d:ParticlesStages3D:compute3d
    volumetric_fog:VolumetricFog:fog_compute volumetric_fog_sky:VolumetricFogSky:fog_sky
    frame_generation:FrameGeneration:compute_alone
    frame_generation_draw:FrameGenerationDraw:fog_sky
    sdfgi:Sdfgi:sdfgi_compute sdfgi_voxelize:SdfgiVoxelize:compute_alone
    sdfgi_gather:SdfgiGather:sdfgi_draw skin:Skin:compute_alone
    mesh_cull:MeshCull:compute_alone texture_graph:TextureGraph:compute_pieces
    grains:Grains:compute_alone)
foreach(entry IN LISTS slash_shaders)
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 shader)
    list(GET parts 1 name)
    list(LENGTH parts count)
    set(compute OFF)
    set(include canvas)
    set(interface v_uv,v_color,v_world)
    set(fixup OFF)
    set(pieces OFF)
    set(sampler_shift 8)
    set(fragment_only OFF)
    set(vertex_only OFF)
    set(storage_buffers OFF)
    set(no_glsl OFF)
    set(glsl_only OFF)
    if(count GREATER 2)
        list(GET parts 2 kind)
        if(kind STREQUAL "compute")
            set(compute ON)
            set(include particles)
        elseif(kind STREQUAL "compute3d")
            set(compute ON)
            set(include particles_3d)
        elseif(kind STREQUAL "fog_compute")
            set(compute ON)
            set(include tonemap)
        elseif(kind STREQUAL "compute_alone")
            set(compute ON)
            set(include ${shader})
        elseif(kind STREQUAL "compute_pieces")
            # The same, its HLSL too long for one literal (MSVC takes 64 KiB).
            set(compute ON)
            set(include ${shader})
            set(pieces ON)
        elseif(kind STREQUAL "sdfgi_compute")
            set(compute ON)
            set(include sdfgi_common)
        elseif(kind STREQUAL "sdfgi_draw")
            set(include sdfgi_common)
            set(interface v_uv)
            set(storage_buffers ON)
            set(no_glsl ON)
        elseif(kind STREQUAL "fog_sky")
            set(include tonemap)
            set(interface v_uv)
            set(storage_buffers ON)
        elseif(kind MATCHES "^(fsr[23])")
            set(include ${CMAKE_MATCH_1})
            set(interface v_uv)
            set(no_glsl ON)
            if(kind MATCHES "_compute$")
                set(compute ON)
            elseif(kind MATCHES "_storage$")
                set(storage_buffers ON)
            endif()
        elseif(kind STREQUAL "depth")
            set(include shadow)
            set(interface v_uv,v_color,v_object)
            set(fixup ON)
        elseif(kind STREQUAL "depth_plain")
            set(include shadow)
            set(interface v_uv,v_color)
            set(fixup ON)
            set(glsl_only ON)
        elseif(kind STREQUAL "post" OR kind STREQUAL "post16" OR kind STREQUAL "ssao"
               OR kind STREQUAL "ssr_trace" OR kind STREQUAL "sky" OR kind STREQUAL "post_alone")
            set(include tonemap)
            set(interface v_uv)
            if(kind STREQUAL "post_alone")
                set(no_glsl ON)
            elseif(NOT kind STREQUAL "post" AND NOT kind STREQUAL "sky")
                set(sampler_shift 16)
            endif()
            if(kind STREQUAL "ssao" OR kind STREQUAL "sky")
                set(pieces ON)
            elseif(kind STREQUAL "ssr_trace")
                set(include ssr)
                set(pieces ON)
                set(fragment_only ON)
            endif()
        else()
            set(include mesh)
            set(interface v_world,v_normal,v_tangent,v_binormal,v_uv,v_color,v_uv2,v_object)
            set(fixup ON)
            set(pieces ON)
            set(sampler_shift 16)
            if(kind STREQUAL "3d_plain")
                set(interface v_world,v_normal,v_tangent,v_binormal,v_uv,v_color,v_uv2)
                set(glsl_only ON)
            elseif(kind STREQUAL "clustered")
                set(fragment_only ON)
                set(storage_buffers ON)
            elseif(kind STREQUAL "normal")
                set(fragment_only ON)
            elseif(kind STREQUAL "normal_alone")
                set(fragment_only ON)
                set(no_glsl ON)
            elseif(kind STREQUAL "motion")
                set(interface ${interface},v_motion_clip,v_previous_clip)
            elseif(kind STREQUAL "instanced")
                set(vertex_only ON)
                set(storage_buffers ON)
                if(shader MATCHES "motion")
                    set(interface ${interface},v_motion_clip,v_previous_clip)
                endif()
            endif()
        endif()
    endif()
    set(header ${CMAKE_CURRENT_SOURCE_DIR}/src/${shader}_shaders.hpp)
    set(stamp ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.stamp)
    add_custom_command(
        OUTPUT ${stamp}
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.hlsl -DOUTPUT=${header}
            -DNAME=${name} -DCOMPUTE=${compute} -DINTERFACE=${interface}
            -DFIXUP_CLIPSPACE=${fixup} -DPIECES=${pieces} -DSAMPLER_SHIFT=${sampler_shift}
            -DFRAGMENT_ONLY=${fragment_only} -DVERTEX_ONLY=${vertex_only}
            -DSTORAGE_BUFFERS=${storage_buffers}
            -DNO_GLSL=${no_glsl} -DGLSL_ONLY=${glsl_only}
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/shaders
            -DGLSLANG=${SLASH_GLSLANG} -DSPIRV_CROSS=${SLASH_SPIRV_CROSS} -DTINT=${SLASH_TINT}
            -P ${PROJECT_SOURCE_DIR}/cmake/compile_shaders.cmake
        COMMAND ${CMAKE_COMMAND} -E touch ${stamp}
        DEPENDS shaders/${shader}.hlsl shaders/${include}.hlsl shaders/material_ops.hlsl
            shaders/fast_noise_lite.hlsl shaders/texture_graph_common.hlsl
            shaders/texture_graph_ops.hlsl
            shaders/tonemap.hlsl
            ${PROJECT_SOURCE_DIR}/cmake/compile_shaders.cmake
        COMMENT "Compiling ${shader}.hlsl"
        VERBATIM)
    list(APPEND slash_shader_headers ${stamp})
endforeach()
# The GLSL compute shaders that trace rays, as glslang's HLSL has none; see
# cmake/compile_ray_shaders.cmake.
foreach(entry IN ITEMS ray_shadows:RayShadows ray_light:RayLight lightmap_light:LightmapLight)
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 shader)
    list(GET parts 1 name)
    set(stamp ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.stamp)
    add_custom_command(
        OUTPUT ${stamp}
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.comp
            -DOUTPUT=${CMAKE_CURRENT_SOURCE_DIR}/src/${shader}_shaders.hpp -DNAME=${name}
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/shaders -DGLSLANG=${SLASH_GLSLANG}
            -P ${PROJECT_SOURCE_DIR}/cmake/compile_ray_shaders.cmake
        COMMAND ${CMAKE_COMMAND} -E touch ${stamp}
        DEPENDS shaders/${shader}.comp ${PROJECT_SOURCE_DIR}/cmake/compile_ray_shaders.cmake
        COMMENT "Compiling ${shader}.comp"
        VERBATIM)
    list(APPEND slash_shader_headers ${stamp})
endforeach()
add_custom_target(shaders DEPENDS ${slash_shader_headers})
