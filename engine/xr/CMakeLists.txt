add_library(slash_xr
    src/action_map.cpp
    src/advanced.cpp
    src/face.cpp
    src/settings.cpp
    src/test_interface.cpp
    src/xr.cpp)
add_library(slash::xr ALIAS slash_xr)

target_include_directories(slash_xr PUBLIC include)
target_link_libraries(slash_xr PUBLIC slash::core slash::render slash::world)
target_link_libraries(slash_xr PRIVATE slash::asset slash::scene3d)
slash_engine_target(slash_xr)
target_compile_options(slash_xr PRIVATE "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

if(TARGET slash_openxr)
    target_sources(slash_xr PRIVATE src/openxr.cpp src/openxr_graphics.cpp src/openxr_platform.cpp)
    target_link_libraries(slash_xr PRIVATE slash_openxr)
    if(ANDROID)
        target_link_libraries(slash_xr PRIVATE SDL3::SDL3-static)
    endif()
    target_include_directories(slash_xr SYSTEM PRIVATE ${SDL3_SOURCE_DIR}/src/video/khronos)
else()
    target_sources(slash_xr PRIVATE src/openxr_none.cpp)
endif()
