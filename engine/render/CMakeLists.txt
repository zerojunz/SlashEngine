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
    src/gi_vsm_splats.cpp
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
    src/mipmap.cpp
    src/native_copy.cpp
    src/particle_layout.cpp
    src/particles.cpp
    src/particle_layout_3d.cpp
    src/particles3d.cpp
    src/path_trace.cpp
    src/perceptual.cpp
    src/pipeline_order.cpp
    src/pipelines.cpp
    src/post.cpp
    src/pso_cache.cpp
    src/ray_records.cpp
    src/ray_shadows.cpp
    src/restir.cpp
    src/rt_production.cpp
    src/splats.cpp
    src/resize.cpp
    src/sdfgi.cpp
    src/sdfgi_gpu.cpp
    src/cluster_cull.cpp
    src/cluster_shadow.cpp
    src/hzb.cpp
    src/mesh_cull.cpp
    src/skin_gpu.cpp
    src/shader.cpp
    src/shader_vm.cpp
    src/shadow.cpp
    src/sky.cpp
    src/small_triangle_support.cpp
    src/small_triangles.cpp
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
    src/visibility.cpp
    src/volumetric_fog.cpp
    src/voxel_gi.cpp
    src/vulkan_rays.cpp
    src/yuv.cpp)
add_library(slash::render ALIAS slash_render)
set_source_files_properties(src/gi_vsm_splats.cpp src/grains_solve.cpp src/light_units.cpp
    src/path_trace.cpp src/perceptual.cpp src/ray_shadows.cpp src/restir.cpp src/rt_production.cpp
    src/splats.cpp src/subsurface.cpp
    src/texture_graph.cpp
    PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

target_include_directories(slash_render PUBLIC include)
if(SLASH_BUILD_TESTS)
    target_compile_definitions(slash_render PRIVATE SLASH_RENDER_TEST_HOOKS=1)
endif()
target_link_libraries(slash_render
    PUBLIC slash::core
    PRIVATE slash::platform slash_astcenc slash_bc7 slash_image_codecs SDL3::SDL3-static)
slash_engine_target(slash_render)
target_include_directories(slash_render SYSTEM PRIVATE ${SDL3_SOURCE_DIR}/src/video/khronos)
target_include_directories(slash_render SYSTEM PRIVATE ${FastNoiseLite_SOURCE_DIR}/Cpp)

if(APPLE AND NOT CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    target_sources(slash_render PRIVATE src/metalfx.mm)
    set_source_files_properties(src/metalfx.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(slash_render PRIVATE "-framework Metal" "-weak_framework MetalFX")
else()
    target_sources(slash_render PRIVATE src/metalfx_none.cpp)
endif()

if(APPLE)
    target_sources(slash_render PRIVATE src/native_copy_metal.mm src/small_triangle_support_metal.mm)
    set_source_files_properties(src/native_copy_metal.mm src/small_triangle_support_metal.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(slash_render PRIVATE "-framework Metal")
else()
    target_sources(slash_render PRIVATE src/small_triangle_support_none.cpp)
endif()

if(WIN32)
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
        #ifndef NOMINMAX
        #define NOMINMAX
        #endif
        #include <d3d12.h>
        int main() {
            D3D12_FEATURE_DATA_SHADER_MODEL sm{};
            sm.HighestShaderModel = D3D_SHADER_MODEL_6_6;
            D3D12_FEATURE_DATA_D3D12_OPTIONS1 o1{};
            D3D12_FEATURE_DATA_D3D12_OPTIONS11 o11{};
            const int f0 = static_cast<int>(D3D12_FEATURE_SHADER_MODEL);
            const int f1 = static_cast<int>(D3D12_FEATURE_D3D12_OPTIONS1);
            const int f11 = static_cast<int>(D3D12_FEATURE_D3D12_OPTIONS11);
            return (sm.HighestShaderModel == D3D_SHADER_MODEL_6_6 &&
                    o1.Int64ShaderOps != FALSE &&
                    o11.AtomicInt64OnDescriptorHeapResourceSupported != FALSE &&
                    f0 >= 0 && f1 >= 0 && f11 >= 0) ? 0 : 1;
        }
    " SLASH_HAS_D3D12_INT64_ATOMICS_SDK)
    if(SLASH_HAS_D3D12_INT64_ATOMICS_SDK)
        target_compile_definitions(slash_render PRIVATE SLASH_HAS_D3D12_INT64_ATOMICS_SDK=1)
    else()
        target_compile_definitions(slash_render PRIVATE SLASH_HAS_D3D12_INT64_ATOMICS_SDK=0)
    endif()
endif()

if(APPLE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_sources(slash_render PRIVATE src/metal_rays.mm)
    set_source_files_properties(src/metal_rays.mm PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc;-Wno-unguarded-availability-new")
else()
    target_sources(slash_render PRIVATE src/metal_rays_none.cpp)
endif()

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
set_source_files_properties(src/cluster_cull.cpp src/cluster_shadow.cpp src/clusters.cpp src/compositor.cpp src/decal.cpp src/device.cpp src/forward_post.cpp
    src/frame_generation.cpp src/fsr2.cpp src/fsr3.cpp src/hzb.cpp src/ies.cpp src/material.cpp src/mesh.cpp
    src/mesh_blend.cpp
    src/mesh_cull.cpp
    src/mipmap.cpp
    src/particle_layout_3d.cpp
    src/particles.cpp src/particles3d.cpp
    src/path_trace.cpp
    src/post.cpp src/resize.cpp src/shader_vm.cpp src/shadow.cpp src/reflection.cpp src/sky.cpp
    src/light.cpp src/sdfgi.cpp src/small_triangles.cpp src/software_device.cpp
    src/ssao.cpp src/ssr.cpp src/subsurface.cpp src/taa.cpp src/upscaler.cpp
    src/visibility.cpp
    src/volumetric_fog.cpp src/voxel_gi.cpp
    PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

find_program(SLASH_GLSLANG NAMES glslangValidator glslang)
find_program(SLASH_SPIRV_CROSS NAMES spirv-cross)
find_program(SLASH_TINT NAMES tint)
set(slash_shader_headers "")
set(slash_shaders sprite:Sprite material:Material mesh:Mesh:3d
    mesh_clustered:MeshClustered:clustered mesh_normal:MeshNormal:normal
    mesh_motion:MeshMotion:motion mesh_subsurface:MeshSubsurface:clustered
    mesh_blend_id:MeshBlendId:normal_alone shadow:Shadow:depth
    vis_write:VisWrite:vis_write vis_resolve:VisResolve:vis_resolve
    vis_split:VisSplit:vis_write vis_merge:VisMerge:vis_write small_clear:SmallClear:compute_alone
    vis_resolve_motion:VisResolveMotion:vis_fragment
    vis_material:VisMaterial:vis_fragment
    vis_mesh_blend:VisMeshBlend:vis_fragment
    mesh_plain:MeshPlain:3d_plain shadow_plain:ShadowPlain:depth_plain
    shadow_instanced:ShadowInstanced:depth_instanced
    shadow_gl_instanced:ShadowGlInstanced:depth_gl_instanced
    shadow_plain_gl_instanced:ShadowPlainGlInstanced:depth_plain_gl_instanced
    mesh_instanced:MeshInstanced:instanced
    mesh_gl_instanced:MeshGlInstanced:3d_gl_instanced
    mesh_plain_gl_instanced:MeshPlainGlInstanced:3d_plain_gl_instanced
    mesh_motion_instanced:MeshMotionInstanced:instanced
    post:Post:post yuv_to_rgba:YuvToRgba:post yuv_mip:YuvMip:post sky:Sky:sky forward_post:ForwardPost:ssao ssao:Ssao:ssao ssr:Ssr:ssao
    ssr_trace:SsrTrace:ssr_trace radiance:Radiance:post taa:Taa:post subsurface:Subsurface:post
    mesh_blend:MeshBlend:post_alone
    compositor_copy:CompositorCopy:post_alone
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
    cluster_cull:ClusterCull:compute_alone hzb:Hzb:compute_alone mesh_cull:MeshCull:compute_alone texture_graph:TextureGraph:compute_pieces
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
        elseif(kind STREQUAL "depth_gl_instanced")
            set(include shadow_gl_instanced)
            set(interface v_uv,v_color,v_object)
            set(fixup ON)
            set(vertex_only ON)
            set(glsl_only ON)
        elseif(kind STREQUAL "depth_plain_gl_instanced")
            set(include shadow_gl_instanced)
            set(interface v_uv,v_color)
            set(fixup ON)
            set(vertex_only ON)
            set(glsl_only ON)
        elseif(kind STREQUAL "depth_instanced")
            set(include shadow)
            set(interface v_uv,v_color,v_object)
            set(fixup ON)
            set(vertex_only ON)
            set(storage_buffers ON)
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
            if(kind STREQUAL "sky")
                set(fixup ON)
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
            elseif(kind STREQUAL "3d_gl_instanced")
                set(include mesh_gl_instanced)
                set(vertex_only ON)
                set(glsl_only ON)
            elseif(kind STREQUAL "3d_plain_gl_instanced")
                set(include mesh_gl_instanced)
                set(interface v_world,v_normal,v_tangent,v_binormal,v_uv,v_color,v_uv2)
                set(vertex_only ON)
                set(glsl_only ON)
            elseif(kind STREQUAL "clustered")
                set(fragment_only ON)
                set(storage_buffers ON)
            elseif(kind STREQUAL "normal")
                set(fragment_only ON)
            elseif(kind STREQUAL "normal_alone")
                set(fragment_only ON)
                set(no_glsl ON)
            elseif(kind STREQUAL "vis_write")
                set(include vis_write)
                set(interface v_vis)
                set(fixup OFF)
                set(pieces OFF)
                set(storage_buffers ON)
                set(no_glsl ON)
            elseif(kind STREQUAL "vis_resolve")
                set(storage_buffers ON)
                set(no_glsl ON)
            elseif(kind STREQUAL "vis_fragment")
                set(fragment_only ON)
                set(storage_buffers ON)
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
            shaders/tonemap.hlsl shaders/vis_common.hlsl
            ${PROJECT_SOURCE_DIR}/cmake/compile_shaders.cmake
        COMMENT "Compiling ${shader}.hlsl"
        VERBATIM)
    list(APPEND slash_shader_headers ${stamp})
endforeach()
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
set(raster_stamp ${CMAKE_CURRENT_BINARY_DIR}/shaders/small_raster.stamp)
add_custom_command(
    OUTPUT ${raster_stamp}
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/shaders/small_raster.hlsl
        -DOUTPUT=${CMAKE_CURRENT_SOURCE_DIR}/src/small_raster_hlsl.hpp
        -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/shaders
        -DGLSLANG=${SLASH_GLSLANG}
        -P ${PROJECT_SOURCE_DIR}/cmake/compile_small_raster.cmake
    COMMAND ${CMAKE_COMMAND} -E touch ${raster_stamp}
    DEPENDS shaders/small_raster.hlsl ${PROJECT_SOURCE_DIR}/cmake/compile_small_raster.cmake
    COMMENT "Compiling small_raster.hlsl"
    VERBATIM)
add_custom_target(shaders DEPENDS ${slash_shader_headers} ${raster_stamp})
