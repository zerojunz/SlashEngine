add_library(slash_physics3d
    src/character.cpp
    src/debug.cpp
    src/destruction.cpp
    src/drives.cpp
    src/fields.cpp
    src/fluid.cpp
    src/fracture_cook.cpp
    src/joints.cpp
    src/motion.cpp
    src/physics3d.cpp
    src/shapes.cpp
    src/cloth.cpp
    src/hair.cpp
    src/soft_body.cpp
    src/space.cpp
    src/vehicle.cpp
    src/vehicle_tool.cpp
    src/water.cpp)
add_library(slash::physics3d ALIAS slash_physics3d)

target_include_directories(slash_physics3d PUBLIC include)
target_link_libraries(slash_physics3d
    PUBLIC slash::core slash::world
    PRIVATE Jolt::Jolt slash::asset slash::scene3d)
if(SLASH_PHYSICS_DETERMINISTIC)
    target_compile_options(slash_physics3d PRIVATE
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
    target_compile_definitions(slash_physics3d PUBLIC SLASH_PHYSICS_DETERMINISTIC=1)
else()
    target_compile_definitions(slash_physics3d PUBLIC SLASH_PHYSICS_DETERMINISTIC=0)
endif()
slash_engine_target(slash_physics3d)
