cmake_minimum_required(VERSION 3.25)

project(SlashGame LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

foreach(variable SLASH_GAME_NAME SLASH_GAME_BINARY SLASH_GAME_ID SLASH_GAME_VERSION
        SLASH_GAME_DATA)
    if(NOT ${variable})
        message(FATAL_ERROR "${variable} is not set. Use \"slash-cli export\" to build a game.")
    endif()
endforeach()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    set(CMAKE_C_CREATE_WIN32_EXE "/subsystem:windows,10.00")
    set(CMAKE_CXX_CREATE_WIN32_EXE "/subsystem:windows,10.00")
endif()

function(slash_escape_xml out text)
    string(REPLACE "&" "&amp;" text "${text}")
    string(REPLACE "<" "&lt;" text "${text}")
    string(REPLACE ">" "&gt;" text "${text}")
    string(REPLACE "\"" "&quot;" text "${text}")
    string(REPLACE "'" "&apos;" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
endfunction()
slash_escape_xml(SLASH_GAME_NAME_XML "${SLASH_GAME_NAME}")

set(SLASH_MICROPHONE_PLIST "")
set(SLASH_ANDROID_PERMISSIONS "")
if(SLASH_GAME_MICROPHONE)
    if(NOT SLASH_GAME_MICROPHONE_USAGE)
        set(SLASH_GAME_MICROPHONE_USAGE "${SLASH_GAME_NAME} listens to the microphone.")
    endif()
    slash_escape_xml(usage_xml "${SLASH_GAME_MICROPHONE_USAGE}")
    set(SLASH_MICROPHONE_PLIST
        "<key>NSMicrophoneUsageDescription</key>\n    <string>${usage_xml}</string>")
    set(SLASH_ANDROID_PERMISSIONS
        "<uses-permission android:name=\"android.permission.RECORD_AUDIO\" />")
endif()

set(SLASH_ANDROID_XR_CATEGORIES "")
if(SLASH_GAME_XR)
    string(APPEND SLASH_ANDROID_PERMISSIONS
        "\n    <uses-permission android:name=\"org.khronos.openxr.permission.OPENXR\" />"
        "\n    <uses-permission android:name=\"org.khronos.openxr.permission.OPENXR_SYSTEM\" />"
        "\n    <uses-feature android:name=\"android.hardware.vr.headtracking\" android:required=\"true\" android:version=\"1\" />"
        "\n    <queries>"
        "\n        <provider android:authorities=\"org.khronos.openxr.runtime_broker;org.khronos.openxr.system_runtime_broker\" />"
        "\n        <intent><action android:name=\"org.khronos.openxr.OpenXRRuntimeService\" /></intent>"
        "\n        <intent><action android:name=\"org.khronos.openxr.OpenXRApiLayerService\" /></intent>"
        "\n    </queries>")
    set(SLASH_ANDROID_XR_CATEGORIES
        "<category android:name=\"org.khronos.openxr.intent.category.IMMERSIVE_HMD\" />\n                <category android:name=\"com.oculus.intent.category.VR\" />")
endif()

set(SLASH_TRACKING_PLIST "")
if(SLASH_GAME_TRACKING_USAGE)
    slash_escape_xml(tracking_xml "${SLASH_GAME_TRACKING_USAGE}")
    set(SLASH_TRACKING_PLIST
        "<key>NSUserTrackingUsageDescription</key>\n    <string>${tracking_xml}</string>")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSROOT)
    if(WAYLAND_SCANNER)
        set(SDL_WAYLAND ON CACHE BOOL "" FORCE)
    else()
        set(SDL_WAYLAND OFF CACHE BOOL "" FORCE)
    endif()
endif()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/.. slashengine EXCLUDE_FROM_ALL)

# The engine's notices ship in the game's data, in licenses/slashengine/: its license,
# THIRD_PARTY.md and each fetched dependency's license file.
get_property(slash_dependency_sources GLOBAL PROPERTY SLASH_DEPENDENCY_SOURCES)
list(JOIN slash_dependency_sources "|" slash_dependency_sources)
execute_process(
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_LIST_DIR}/..
        -DOUT=${SLASH_GAME_DATA}/licenses/slashengine "-DSOURCES=${slash_dependency_sources}"
        -P ${CMAKE_CURRENT_LIST_DIR}/../cmake/stage_notices.cmake
    RESULT_VARIABLE slash_notices_result)
if(NOT slash_notices_result EQUAL 0)
    message(FATAL_ERROR "Could not copy the engine's notices into ${SLASH_GAME_DATA}")
endif()

if(ANDROID)
    add_library(game SHARED)
    set_target_properties(game PROPERTIES OUTPUT_NAME main)
else()
    add_executable(game)
    set_target_properties(game PROPERTIES OUTPUT_NAME ${SLASH_GAME_BINARY})
endif()
target_link_libraries(game PRIVATE slash::game_main)
target_link_libraries(game PRIVATE slash::ai)
if(SLASH_GAME_AI)
    target_compile_definitions(game PRIVATE SLASH_GAME_AI)
endif()
if(SLASH_GAME_ANALYTICS)
    target_compile_definitions(game PRIVATE SLASH_GAME_ANALYTICS)
endif()
if(SLASH_GAME_SERVER)
    target_compile_definitions(game PRIVATE SLASH_GAME_SERVER)
endif()
slash_engine_target(game)

set(game_sources "")
foreach(source IN LISTS SLASH_GAME_SOURCES)
    if(IS_DIRECTORY "${source}")
        file(GLOB_RECURSE found CONFIGURE_DEPENDS "${source}/*.cpp")
        list(APPEND game_sources ${found})
        target_include_directories(game PRIVATE "${source}")
    elseif(source MATCHES "\\.cpp$")
        list(APPEND game_sources "${source}")
    elseif(EXISTS "${source}")
        get_filename_component(folder "${source}" DIRECTORY)
        target_include_directories(game PRIVATE "${folder}")
    else()
        message(FATAL_ERROR "SLASH_GAME_SOURCES names ${source}, which does not exist")
    endif()
endforeach()
if(SLASH_GAME_SOURCES AND NOT game_sources)
    message(FATAL_ERROR "the game's gameplay sources have no .cpp files")
endif()
if(game_sources)
    target_sources(game PRIVATE ${game_sources})
    target_compile_definitions(game PRIVATE SLASH_GAMEPLAY_LINKED)
endif()

set(SLASH_SDK_PLIST "")
set(SLASH_SDK_ANDROID_MANIFEST "")
set(SLASH_SDK_ANDROID_APPLICATION "")
function(slash_game_sdk name)
    cmake_parse_arguments(PARSE_ARGV 1 sdk "" ""
        "DEFINES;INCLUDE;LIBRARIES;SHARED;FRAMEWORKS;EMBED;SYSTEM_LIBRARIES;SYSTEM_FRAMEWORKS;LINK_OPTIONS;FILES;JARS;SOURCES;JAVA")
    target_compile_definitions(game PRIVATE ${sdk_DEFINES})
    target_include_directories(game SYSTEM PRIVATE ${sdk_INCLUDE})
    target_sources(game PRIVATE ${sdk_SOURCES})
    foreach(source IN LISTS sdk_SOURCES)
        if(source MATCHES "\\.mm?$")
            set_source_files_properties("${source}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        endif()
    endforeach()
    foreach(java IN LISTS sdk_JAVA)
        if(IS_DIRECTORY "${java}")
            install(DIRECTORY "${java}/" DESTINATION java/sdks/${name} COMPONENT game
                FILES_MATCHING PATTERN "*.java")
        else()
            install(FILES "${java}" DESTINATION java/sdks/${name} COMPONENT game)
        endif()
    endforeach()
    if(APPLE)
        if(IOS)
            set(frameworks_dir ${SLASH_GAME_BINARY}.app/Frameworks)
            set(beside_dir ${SLASH_GAME_BINARY}.app)
        else()
            set(frameworks_dir ${SLASH_GAME_BINARY}.app/Contents/Frameworks)
            set(beside_dir ${SLASH_GAME_BINARY}.app/Contents/Resources)
        endif()
    elseif(ANDROID)
        set(beside_dir assets)
    else()
        set(beside_dir .)
    endif()
    foreach(library IN LISTS sdk_LIBRARIES)
        if(library IN_LIST sdk_SHARED AND (ANDROID OR (UNIX AND NOT APPLE)))
            get_filename_component(folder "${library}" DIRECTORY)
            get_filename_component(file "${library}" NAME)
            target_link_directories(game PRIVATE "${folder}")
            target_link_libraries(game PRIVATE "-l:${file}")
        else()
            target_link_libraries(game PRIVATE "${library}")
        endif()
    endforeach()
    foreach(library IN LISTS sdk_SHARED)
        if(ANDROID)
            install(FILES "${library}" DESTINATION lib/${ANDROID_ABI} COMPONENT game)
        elseif(APPLE)
            install(FILES "${library}" DESTINATION ${frameworks_dir} COMPONENT game)
        else()
            install(FILES "${library}" DESTINATION . COMPONENT game)
        endif()
    endforeach()
    foreach(framework IN LISTS sdk_FRAMEWORKS)
        get_filename_component(folder "${framework}" DIRECTORY)
        target_compile_options(game PRIVATE "-F${folder}")
        target_link_libraries(game PRIVATE "$<LINK_LIBRARY:FRAMEWORK,${framework}>")
    endforeach()
    foreach(framework IN LISTS sdk_EMBED)
        install(DIRECTORY "${framework}" DESTINATION ${frameworks_dir} USE_SOURCE_PERMISSIONS
            COMPONENT game)
    endforeach()
    target_link_libraries(game PRIVATE ${sdk_SYSTEM_LIBRARIES})
    foreach(framework IN LISTS sdk_SYSTEM_FRAMEWORKS)
        target_link_libraries(game PRIVATE "$<LINK_LIBRARY:FRAMEWORK,${framework}>")
    endforeach()
    target_link_options(game PRIVATE ${sdk_LINK_OPTIONS})
    foreach(file IN LISTS sdk_FILES)
        if(IS_DIRECTORY "${file}")
            install(DIRECTORY "${file}" DESTINATION ${beside_dir} USE_SOURCE_PERMISSIONS
                COMPONENT game)
        elseif(ANDROID AND file MATCHES "\\.so$")
            install(FILES "${file}" DESTINATION lib/${ANDROID_ABI} COMPONENT game)
        elseif(APPLE AND file MATCHES "\\.dylib$")
            install(FILES "${file}" DESTINATION ${frameworks_dir} COMPONENT game)
        else()
            install(FILES "${file}" DESTINATION ${beside_dir} COMPONENT game)
        endif()
    endforeach()
    if(sdk_JARS)
        install(FILES ${sdk_JARS} DESTINATION jars COMPONENT game)
    endif()
    set(rpath "")
    if(IOS)
        set(rpath "@executable_path/Frameworks")
    elseif(APPLE)
        set(rpath "@executable_path/../Frameworks")
    elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
        set(rpath "$ORIGIN")
    endif()
    get_target_property(rpaths game INSTALL_RPATH)
    if(rpath AND (sdk_SHARED OR sdk_EMBED OR sdk_FILES) AND NOT rpath IN_LIST rpaths)
        set_property(TARGET game APPEND PROPERTY INSTALL_RPATH "${rpath}")
    endif()
endfunction()
function(slash_game_sdk_register file)
    target_sources(game PRIVATE "${file}")
    target_compile_definitions(game PRIVATE SLASH_SDK_REGISTER)
endfunction()
if(SLASH_GAME_SDKS)
    include("${SLASH_GAME_SDKS}")
endif()

function(slash_game_plugin name)
    cmake_parse_arguments(PARSE_ARGV 1 plugin "" "" "SOURCES;STATIC;SHARED")
    target_sources(game PRIVATE ${plugin_SOURCES})
    foreach(source IN LISTS plugin_SOURCES)
        if(source MATCHES "\\.mm?$")
            set_source_files_properties("${source}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        endif()
    endforeach()
    target_link_libraries(game PRIVATE ${plugin_STATIC})
    if(plugin_SHARED AND ANDROID)
        install(FILES ${plugin_SHARED} DESTINATION lib/${ANDROID_ABI} COMPONENT game)
    elseif(plugin_SHARED AND APPLE)
        install(FILES ${plugin_SHARED} DESTINATION ${SLASH_GAME_BINARY}.app/Contents/Frameworks
            COMPONENT game)
    endif()
endfunction()
function(slash_game_plugins_register file)
    target_sources(game PRIVATE "${file}")
    target_compile_definitions(game PRIVATE SLASH_GAME_PLUGINS)
endfunction()
if(SLASH_GAME_PLUGINS)
    include("${SLASH_GAME_PLUGINS}")
endif()

if(EMSCRIPTEN)
    set_target_properties(game PROPERTIES SUFFIX ".js")
    target_link_options(game PRIVATE
        "SHELL:--preload-file ${SLASH_GAME_DATA}@/data"
        "SHELL:-s ALLOW_MEMORY_GROWTH=1"
        "SHELL:-s STACK_SIZE=1048576"
        "SHELL:-s ENVIRONMENT=web,node"
        "SHELL:-s MIN_CHROME_VERSION=85"
        "SHELL:-s MIN_FIREFOX_VERSION=79"
        "SHELL:-s MIN_SAFARI_VERSION=150000"
        "SHELL:-s MIN_WEBGL_VERSION=2"
        "SHELL:-s MAX_WEBGL_VERSION=2"
        "SHELL:--pre-js ${CMAKE_CURRENT_LIST_DIR}/web/node.js")
    set_property(TARGET game APPEND PROPERTY LINK_DEPENDS
        ${SLASH_GAME_DATA}/project.json ${CMAKE_CURRENT_LIST_DIR}/web/node.js)
    set(SLASH_WEB_ICONS "")
    if(SLASH_GAME_ICONS)
        set(SLASH_WEB_ICONS "<link rel=\"icon\" type=\"image/png\" href=\"favicon.png\">
<link rel=\"apple-touch-icon\" href=\"apple-touch-icon.png\">")
        install(FILES ${SLASH_GAME_ICONS}/favicon.png ${SLASH_GAME_ICONS}/apple-touch-icon.png
            DESTINATION . COMPONENT game)
    endif()
    configure_file(web/index.html.in index.html @ONLY)
    install(FILES
        $<TARGET_FILE:game>
        $<TARGET_FILE_DIR:game>/${SLASH_GAME_BINARY}.wasm
        $<TARGET_FILE_DIR:game>/${SLASH_GAME_BINARY}.data
        ${CMAKE_CURRENT_BINARY_DIR}/index.html
        DESTINATION . COMPONENT game)
elseif(ANDROID)
    if(NOT SLASH_ANDROID_PACKAGE)
        message(FATAL_ERROR "SLASH_ANDROID_PACKAGE is not set. Use \"slash-cli export\" to build a game.")
    endif()
    target_link_options(game PRIVATE "-Wl,-z,max-page-size=16384")
    set(SLASH_ANDROID_LABEL "${SLASH_GAME_NAME_XML}")
    if((SLASH_GAME_AI OR SLASH_GAME_ANALYTICS) AND NOT SLASH_SDK_ANDROID_MANIFEST MATCHES "\"android\\.permission\\.INTERNET\"")
        string(APPEND SLASH_ANDROID_PERMISSIONS
            "\n    <uses-permission android:name=\"android.permission.INTERNET\" />")
    endif()
    configure_file(android/AndroidManifest.xml.in AndroidManifest.xml @ONLY)
    get_target_property(sdl_source_dir SDL3-static SOURCE_DIR)
    install(TARGETS game LIBRARY DESTINATION lib/${ANDROID_ABI} COMPONENT game)
    install(DIRECTORY ${SLASH_GAME_DATA}/ DESTINATION assets/data COMPONENT game)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/AndroidManifest.xml DESTINATION . COMPONENT game)
    install(DIRECTORY ${sdl_source_dir}/android-project/app/src/main/java/
        DESTINATION java COMPONENT game)
    install(FILES android/GameActivity.java DESTINATION java/org/slashengine COMPONENT game)
    install(DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../engine/services/android/
        DESTINATION java COMPONENT game)
    install(DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../engine/accessibility/android/
        DESTINATION java COMPONENT game)
elseif(IOS)
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        set(SLASH_IOS_SDK iphonesimulator)
        set(SLASH_IOS_PLATFORM iPhoneSimulator)
    else()
        set(SLASH_IOS_SDK iphoneos)
        set(SLASH_IOS_PLATFORM iPhoneOS)
    endif()
    execute_process(COMMAND xcrun --sdk ${SLASH_IOS_SDK} --show-sdk-version
        OUTPUT_VARIABLE SLASH_IOS_SDK_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND xcrun --sdk ${SLASH_IOS_SDK} --show-sdk-build-version
        OUTPUT_VARIABLE SLASH_IOS_SDK_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND sw_vers -buildVersion
        OUTPUT_VARIABLE SLASH_IOS_HOST_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND xcodebuild -version OUTPUT_VARIABLE xcode_version)
    string(REGEX MATCH "Xcode ([0-9]+)\\.?([0-9]*)\\.?([0-9]*)" xcode_match "${xcode_version}")
    set(xcode_minor ${CMAKE_MATCH_2})
    set(xcode_patch ${CMAKE_MATCH_3})
    if(xcode_minor STREQUAL "")
        set(xcode_minor 0)
    endif()
    if(xcode_patch STREQUAL "")
        set(xcode_patch 0)
    endif()
    set(SLASH_IOS_XCODE "${CMAKE_MATCH_1}${xcode_minor}${xcode_patch}")
    string(REGEX MATCH "Build version ([0-9A-Za-z]+)" xcode_build_match "${xcode_version}")
    set(SLASH_IOS_XCODE_BUILD ${CMAKE_MATCH_1})
    if(NOT SLASH_IOS_BUILD)
        set(SLASH_IOS_BUILD ${SLASH_GAME_VERSION})
    endif()
    set(SLASH_ENCRYPTION_PLIST "<false/>")
    if(SLASH_IOS_USES_NON_EXEMPT_ENCRYPTION)
        set(SLASH_ENCRYPTION_PLIST "<true/>")
    endif()
    set_target_properties(game PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_LIST_DIR}/ios/Info.plist.in
        MACOSX_BUNDLE_BUNDLE_NAME "${SLASH_GAME_NAME_XML}"
        MACOSX_BUNDLE_GUI_IDENTIFIER ${SLASH_GAME_ID}
        MACOSX_BUNDLE_BUNDLE_VERSION ${SLASH_IOS_BUILD}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${SLASH_GAME_VERSION})
    install(TARGETS game BUNDLE DESTINATION . COMPONENT game)
    install(DIRECTORY ${SLASH_GAME_DATA}/
        DESTINATION ${SLASH_GAME_BINARY}.app/data COMPONENT game)
elseif(APPLE)
    if(SLASH_GAME_ICONS)
        target_sources(game PRIVATE ${SLASH_GAME_ICONS}/AppIcon.icns)
        set_source_files_properties(${SLASH_GAME_ICONS}/AppIcon.icns PROPERTIES
            MACOSX_PACKAGE_LOCATION Resources)
        set_target_properties(game PROPERTIES MACOSX_BUNDLE_ICON_FILE AppIcon.icns)
    endif()
    set_target_properties(game PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_LIST_DIR}/macos/Info.plist.in
        MACOSX_BUNDLE_BUNDLE_NAME "${SLASH_GAME_NAME_XML}"
        MACOSX_BUNDLE_GUI_IDENTIFIER ${SLASH_GAME_ID}
        MACOSX_BUNDLE_BUNDLE_VERSION ${SLASH_GAME_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${SLASH_GAME_VERSION})
    install(TARGETS game BUNDLE DESTINATION . COMPONENT game)
    install(DIRECTORY ${SLASH_GAME_DATA}/
        DESTINATION ${SLASH_GAME_BINARY}.app/Contents/Resources/data COMPONENT game)
else()
    if(WIN32 AND NOT SLASH_GAME_SERVER)
        set_target_properties(game PROPERTIES WIN32_EXECUTABLE TRUE)
    endif()
    if(WIN32 AND SLASH_GAME_ICONS)
        enable_language(RC)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/icon.rc
            "SLASH_ICON ICON \"${SLASH_GAME_ICONS}/icon.ico\"\n")
        target_sources(game PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/icon.rc)
    endif()
    if(WIN32 AND NOT MSVC)
        target_link_options(game PRIVATE -static)
    endif()
    install(TARGETS game RUNTIME DESTINATION . COMPONENT game)
    install(DIRECTORY ${SLASH_GAME_DATA}/ DESTINATION data COMPONENT game)
endif()
