add_library(slash_bench src/bench.cpp)
add_library(slash::bench ALIAS slash_bench)

target_include_directories(slash_bench PUBLIC include)
target_link_libraries(slash_bench
    PUBLIC slash::ai slash::command slash::core
    PRIVATE slash::platform)
slash_target_warnings(slash_bench)

add_library(slash_runtime_bench src/runtime.cpp)
add_library(slash::runtime_bench ALIAS slash_runtime_bench)

target_include_directories(slash_runtime_bench PUBLIC include)
target_link_libraries(slash_runtime_bench
    PUBLIC slash::core
    PRIVATE slash::asset slash::canvas slash::physics3d slash::platform slash::procedural
            slash::render slash::scene3d slash::ui slash::world)
slash_target_warnings(slash_runtime_bench)
