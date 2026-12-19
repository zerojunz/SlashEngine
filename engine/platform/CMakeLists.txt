add_library(slash_platform
    src/certificates.cpp
    src/crash.cpp
    src/file.cpp
    src/fonts.cpp
    src/library.cpp
    src/locale.cpp
    src/memory.cpp
    src/platform.cpp
    src/process.cpp
    src/run.cpp
    src/save_data.cpp)
add_library(slash::platform ALIAS slash_platform)

target_include_directories(slash_platform PUBLIC include)
target_link_libraries(slash_platform
    PUBLIC slash::core
    PRIVATE SDL3::SDL3-static)
slash_engine_target(slash_platform)
if(APPLE)
    target_link_libraries(slash_platform PRIVATE "-framework CoreText" "-framework CoreFoundation"
        "-framework Security")
elseif(WIN32)
    target_link_libraries(slash_platform PRIVATE dwrite crypt32)
elseif(NOT EMSCRIPTEN AND NOT ANDROID)
    target_link_libraries(slash_platform PRIVATE ${CMAKE_DL_LIBS})
endif()
if(ANDROID)
    target_link_libraries(slash_platform PRIVATE dl)
endif()
if(EMSCRIPTEN)
    target_link_options(slash_platform PUBLIC -lidbfs.js)
endif()
