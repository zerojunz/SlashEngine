add_library(slash_cgltf STATIC src/cgltf.c ${mikktspace_SOURCE_DIR}/mikktspace.c)
target_include_directories(slash_cgltf SYSTEM PUBLIC ${cgltf_SOURCE_DIR} ${mikktspace_SOURCE_DIR})
target_compile_options(slash_cgltf PRIVATE "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")
target_compile_definitions(slash_cgltf PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)

add_library(slash_ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
target_include_directories(slash_ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})
target_compile_options(slash_ufbx PRIVATE "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")
target_compile_definitions(slash_ufbx PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)

add_library(slash_xatlas STATIC src/xatlas_build.cpp)
target_include_directories(slash_xatlas SYSTEM PUBLIC ${xatlas_SOURCE_DIR}/source/xatlas
    ${stb_SOURCE_DIR})
target_link_libraries(slash_xatlas PRIVATE slash::core)
target_compile_options(slash_xatlas PRIVATE "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

add_library(slash_meshoptimizer STATIC ${meshoptimizer_SOURCE_DIR}/src/allocator.cpp
    ${meshoptimizer_SOURCE_DIR}/src/clusterizer.cpp
    ${meshoptimizer_SOURCE_DIR}/src/indexcodec.cpp
    ${meshoptimizer_SOURCE_DIR}/src/indexgenerator.cpp
    ${meshoptimizer_SOURCE_DIR}/src/partition.cpp
    ${meshoptimizer_SOURCE_DIR}/src/simplifier.cpp
    ${meshoptimizer_SOURCE_DIR}/src/spatialorder.cpp
    ${meshoptimizer_SOURCE_DIR}/src/vertexcodec.cpp
    src/clusterlod_build.cpp)
target_include_directories(slash_meshoptimizer SYSTEM PUBLIC ${meshoptimizer_SOURCE_DIR}/src
    ${meshoptimizer_SOURCE_DIR}/demo)
target_compile_options(slash_meshoptimizer PRIVATE
    "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

add_library(slash_vhacd STATIC src/vhacd_build.cpp)
target_include_directories(slash_vhacd SYSTEM PRIVATE ${vhacd_SOURCE_DIR}/include)
target_link_libraries(slash_vhacd PRIVATE slash::core)
target_compile_options(slash_vhacd PRIVATE "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

add_library(slash_scene3d
    src/auto_rig.cpp
    src/blend.cpp
    src/blend_shapes.cpp
    src/bone_attachment.cpp
    src/cleanup.cpp
    src/collision.cpp
    src/csg.cpp
    src/splats.cpp
    src/streaming.cpp
    src/delight.cpp
    src/face_base.cpp
    src/face_bake.cpp
    src/face_fit.cpp
    src/face_join.cpp
    src/face_sliders.cpp
    src/painted_face.cpp
    src/shape_space.cpp
    src/skin_statistics.cpp
    src/standard_head.cpp
    src/geometry.cpp
    src/fbx.cpp
    src/gltf_writer.cpp
    src/gpu_particles.cpp
    src/particle_collision.cpp
    src/foliage.cpp
    src/foliage_hism.cpp
    src/gridmap.cpp
    src/fluid.cpp
    src/grains.cpp
    src/hair.cpp
    src/hair_gpu.cpp
    src/water_gpu.cpp
    src/bone_constraints.cpp
    src/ik.cpp
    src/lightmap.cpp
    src/lightmap_probes.cpp
    src/lightmapper.cpp
    src/mesh_maps.cpp
    src/hlod.cpp
    src/lod.cpp
    src/material.cpp
    src/model.cpp
    src/model_checks.cpp
    src/model_tools.cpp
    src/obj.cpp
    src/particles.cpp
    src/occlusion.cpp
    src/physical_bones.cpp
    src/anatomy.cpp
    src/character.cpp
    src/creature.cpp
    src/flesh.cpp
    src/cloth.cpp
    src/ragdoll.cpp
    src/pipeline.cpp
    src/primitive.cpp
    src/prop.cpp
    src/prop_kinds.cpp
    src/recipe.cpp
    src/scene3d.cpp
    src/retarget.cpp
    src/humanoid.cpp
    src/skeleton.cpp
    src/skin_tool.cpp
    src/soft_body.cpp
    src/spline_mesh.cpp
    src/stand_in_face.cpp
    src/surface_tool.cpp
    src/surface_tree.cpp
    src/terrain.cpp
    src/terrain_streaming.cpp
    src/vehicle.cpp
    src/cluster_streaming.cpp
    src/virtual_geometry.cpp
    src/virtual_texture.cpp
    src/voxel_gi.cpp)
add_library(slash::scene3d ALIAS slash_scene3d)

target_include_directories(slash_scene3d PUBLIC include)
target_link_libraries(slash_scene3d PUBLIC slash::asset slash::core slash::render slash::world
    PRIVATE slash::platform slash::procedural slash_cgltf slash_manifold slash_meshoptimizer slash_ufbx slash_vhacd
    slash_xatlas)
slash_engine_target(slash_scene3d)
target_compile_options(slash_scene3d PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
