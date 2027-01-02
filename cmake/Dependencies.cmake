# Third-party dependencies. Each is pinned in dependencies.json, with its repository, exact tag,
# license and the hash of its license file, and listed in THIRD_PARTY.md; only permissive
# licenses are allowed (see docs/design.md). The "licenses" test checks all of that, so add a
# dependency with slash_add_dependency, never with CPMAddPackage or FetchContent directly.

include(CPM)

file(READ ${CMAKE_CURRENT_LIST_DIR}/dependencies.json SLASH_DEPENDENCY_MANIFEST)
set(SLASH_DEPENDENCIES "")

macro(slash_add_dependency name)
    string(JSON _slash_repository GET "${SLASH_DEPENDENCY_MANIFEST}" dependencies ${name}
        repository)
    string(JSON _slash_tag GET "${SLASH_DEPENDENCY_MANIFEST}" dependencies ${name} tag)
    string(LENGTH "${_slash_tag}" _slash_tag_length)
    if(_slash_tag_length EQUAL 40 AND _slash_tag MATCHES "^[0-9a-f]+$")
        set(_slash_shallow FALSE)
    else()
        set(_slash_shallow TRUE)
    endif()
    CPMAddPackage(
        NAME ${name}
        GIT_REPOSITORY ${_slash_repository}
        GIT_TAG ${_slash_tag}
        GIT_SHALLOW ${_slash_shallow}
        ${ARGN})
    list(APPEND SLASH_DEPENDENCIES ${name})
    set_property(GLOBAL APPEND PROPERTY SLASH_DEPENDENCY_SOURCES "${name}=${${name}_SOURCE_DIR}")
endmacro()

file(SHA256 ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-int64-atomics.cmake _slash_sdl_int64_patch_hash)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-int64-atomics.cmake)
if(NOT CPM_SOURCE_CACHE)
    set(_slash_fetch_base "${FETCHCONTENT_BASE_DIR}")
    string(SUBSTRING "${_slash_sdl_int64_patch_hash}" 0 16 _slash_sdl_patch_id)
    set(FETCHCONTENT_BASE_DIR "${_slash_fetch_base}/sdl-${_slash_sdl_patch_id}")
endif()
slash_add_dependency(SDL3
    SYSTEM TRUE
    PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-vulkan-uniform-range.cmake
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-native-handles.cmake
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-ray-tracing.cmake
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-openxr.cmake
        COMMAND ${CMAKE_COMMAND} -DSLASH_PATCH_SHA256=${_slash_sdl_int64_patch_hash} -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl-int64-atomics.cmake
    OPTIONS
        "SDL_SHARED OFF"
        "SDL_STATIC ON"
        "SDL_TEST_LIBRARY OFF"
        "SDL_TESTS OFF"
        "SDL_EXAMPLES OFF"
        "SDL_INSTALL OFF")
if(NOT CPM_SOURCE_CACHE)
    set(FETCHCONTENT_BASE_DIR "${_slash_fetch_base}")
    unset(_slash_fetch_base)
    unset(_slash_sdl_patch_id)
endif()

if(SLASH_BUILD_TESTS)
    slash_add_dependency(doctest
        SYSTEM TRUE
        OPTIONS
            "DOCTEST_WITH_TESTS OFF"
            "DOCTEST_NO_INSTALL ON")
endif()

slash_add_dependency(EnTT SYSTEM TRUE)

slash_add_dependency(yyjson
    SYSTEM TRUE
    OPTIONS
        "YYJSON_INSTALL OFF"
        "YYJSON_DISABLE_INCR_READER ON"
        "YYJSON_DISABLE_FILE ON"
        "YYJSON_DISABLE_UTILS ON"
        "YYJSON_DISABLE_NON_STANDARD ON"
        "YYJSON_READER_DEPTH_LIMIT 256")

if(EMSCRIPTEN)
    set(_slash_box2d_simd "BOX2D_DISABLE_SIMD ON")
else()
    set(_slash_box2d_simd "BOX2D_DISABLE_SIMD OFF")
endif()
slash_add_dependency(box2d
    SYSTEM TRUE
    OPTIONS
        "BOX2D_SAMPLES OFF"
        "BOX2D_BENCHMARKS OFF"
        "BOX2D_DOCS OFF"
        "BOX2D_PROFILE OFF"
        "BOX2D_VALIDATE OFF"
        "BOX2D_UNIT_TESTS OFF"
        "BOX2D_AVX2 OFF"
        ${_slash_box2d_simd})

option(SLASH_PHYSICS_DETERMINISTIC
    "Keep Jolt 3D physics cross-platform deterministic (disable FMA and non-baseline x86 SIMD)"
    ON)
if(SLASH_PHYSICS_DETERMINISTIC)
    set(_slash_jolt_deterministic ON)
    set(_slash_jolt_x86_simd OFF)
    set(_slash_jolt_fmadd OFF)
else()
    set(_slash_jolt_deterministic OFF)
    if(NOT EMSCRIPTEN
       AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64"
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|x86|i386)$")
        set(_slash_jolt_x86_simd ON)
        set(_slash_jolt_fmadd ON)
    elseif(NOT EMSCRIPTEN
           AND (CMAKE_OSX_ARCHITECTURES MATCHES "arm64"
                OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$"))
        set(_slash_jolt_x86_simd OFF)
        set(_slash_jolt_fmadd ON)
    else()
        set(_slash_jolt_x86_simd OFF)
        set(_slash_jolt_fmadd OFF)
    endif()
endif()
if(SLASH_PRECISION STREQUAL "double")
    set(_slash_jolt_double ON)
else()
    set(_slash_jolt_double OFF)
endif()
slash_add_dependency(JoltPhysics
    SYSTEM TRUE
    SOURCE_SUBDIR Build
    OPTIONS
        "CROSS_PLATFORM_DETERMINISTIC ${_slash_jolt_deterministic}"
        "DOUBLE_PRECISION ${_slash_jolt_double}"
        "OVERRIDE_CXX_FLAGS OFF"
        "USE_STATIC_MSVC_RUNTIME_LIBRARY OFF"
        "INTERPROCEDURAL_OPTIMIZATION OFF"
        "GENERATE_DEBUG_SYMBOLS OFF"
        "ENABLE_ALL_WARNINGS OFF"
        "ENABLE_INSTALL OFF"
        "ENABLE_OBJECT_STREAM OFF"
        "FLOATING_POINT_EXCEPTIONS_ENABLED OFF"
        "DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF"
        "PROFILER_IN_DEBUG_AND_RELEASE OFF"
        "CPP_EXCEPTIONS_ENABLED OFF"
        "CPP_RTTI_ENABLED OFF"
        "USE_SSE4_1 ${_slash_jolt_x86_simd}"
        "USE_SSE4_2 ${_slash_jolt_x86_simd}"
        "USE_AVX OFF"
        "USE_AVX2 OFF"
        "USE_AVX512 OFF"
        "USE_LZCNT ${_slash_jolt_x86_simd}"
        "USE_TZCNT ${_slash_jolt_x86_simd}"
        "USE_F16C OFF"
        "USE_FMADD ${_slash_jolt_fmadd}"
        "JPH_USE_DX12 OFF"
        "JPH_USE_VK OFF"
        "JPH_USE_MTL OFF"
        "JPH_USE_CPU_COMPUTE OFF"
        "TARGET_UNIT_TESTS OFF"
        "TARGET_HELLO_WORLD OFF"
        "TARGET_PERFORMANCE_TEST OFF"
        "TARGET_SAMPLES OFF"
        "TARGET_VIEWER OFF")

if(SLASH_PROFILER STREQUAL "tracy")
    slash_add_dependency(tracy
        SYSTEM TRUE
        OPTIONS
            "TRACY_ENABLE ON"
            "TRACY_ON_DEMAND ON"
            "TRACY_ONLY_LOCALHOST ON"
            "TRACY_NO_BROADCAST ON"
            "TRACY_STATIC ON")
endif()

if(NOT EMSCRIPTEN)
    slash_add_dependency(mbedtls DOWNLOAD_ONLY TRUE GIT_SUBMODULES "")
    if(mbedtls_ADDED)
        file(GLOB _slash_mbedtls_sources ${mbedtls_SOURCE_DIR}/library/*.c)
        add_library(slash_mbedtls STATIC ${_slash_mbedtls_sources})
        target_include_directories(slash_mbedtls SYSTEM PUBLIC ${mbedtls_SOURCE_DIR}/include)
        target_include_directories(slash_mbedtls PRIVATE ${mbedtls_SOURCE_DIR}/library)
        target_link_libraries(slash_mbedtls PRIVATE $<$<PLATFORM_ID:Windows>:bcrypt>)
    endif()
endif()

slash_add_dependency(httplib DOWNLOAD_ONLY TRUE)
if(httplib_ADDED)
    find_package(Threads REQUIRED)
    add_library(slash_httplib INTERFACE)
    target_include_directories(slash_httplib SYSTEM INTERFACE ${httplib_SOURCE_DIR})
    target_compile_definitions(slash_httplib INTERFACE CPPHTTPLIB_NO_EXCEPTIONS
        $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0A00>)
    target_link_libraries(slash_httplib INTERFACE
        Threads::Threads $<$<PLATFORM_ID:Windows>:ws2_32>)
    if(TARGET slash_mbedtls)
        target_compile_definitions(slash_httplib INTERFACE CPPHTTPLIB_MBEDTLS_SUPPORT)
        target_link_libraries(slash_httplib INTERFACE slash_mbedtls
            $<$<PLATFORM_ID:Windows>:crypt32>)
        target_compile_definitions(slash_httplib INTERFACE
            CPPHTTPLIB_DISABLE_MACOSX_AUTOMATIC_ROOT_CERTIFICATES)
    endif()
endif()

slash_add_dependency(freetype
    SYSTEM TRUE
    OPTIONS
        "FT_DISABLE_ZLIB ON"
        "FT_DISABLE_BZIP2 ON"
        "FT_DISABLE_PNG ON"
        "FT_DISABLE_HARFBUZZ ON"
        "FT_DISABLE_BROTLI ON"
        "SKIP_INSTALL_ALL ON")

slash_add_dependency(harfbuzz DOWNLOAD_ONLY TRUE)
if(harfbuzz_ADDED)
    add_library(slash_harfbuzz STATIC ${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc)
    target_include_directories(slash_harfbuzz SYSTEM PUBLIC ${harfbuzz_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(slash_harfbuzz PRIVATE /bigobj /utf-8)
    endif()
endif()

slash_add_dependency(SheenBidi DOWNLOAD_ONLY TRUE)
if(SheenBidi_ADDED)
    add_library(slash_sheenbidi STATIC ${SheenBidi_SOURCE_DIR}/Source/SheenBidi.c)
    target_include_directories(slash_sheenbidi SYSTEM PUBLIC ${SheenBidi_SOURCE_DIR}/Headers)
    target_include_directories(slash_sheenbidi PRIVATE ${SheenBidi_SOURCE_DIR}/Source)
    target_compile_definitions(slash_sheenbidi PRIVATE SB_CONFIG_UNITY)
    if(MSVC)
        target_compile_options(slash_sheenbidi PRIVATE /utf-8)
    endif()
endif()

slash_add_dependency(msdfgen DOWNLOAD_ONLY TRUE)
if(msdfgen_ADDED)
    file(GLOB _slash_msdfgen_sources ${msdfgen_SOURCE_DIR}/core/*.cpp)
    add_library(slash_msdfgen STATIC ${_slash_msdfgen_sources})
    target_include_directories(slash_msdfgen SYSTEM PUBLIC ${msdfgen_SOURCE_DIR})
    target_compile_definitions(slash_msdfgen PUBLIC MSDFGEN_PUBLIC= MSDFGEN_USE_CPP11)
endif()

slash_add_dependency(roboto DOWNLOAD_ONLY TRUE)

slash_add_dependency(miniaudio DOWNLOAD_ONLY TRUE)

slash_add_dependency(libebur128 DOWNLOAD_ONLY TRUE)

if(NOT EMSCRIPTEN)
    slash_add_dependency(enet DOWNLOAD_ONLY TRUE)
    if(enet_ADDED)
        set(_slash_enet_sources callbacks.c compress.c host.c list.c packet.c peer.c protocol.c)
        if(WIN32)
            list(APPEND _slash_enet_sources win32.c)
        else()
            list(APPEND _slash_enet_sources unix.c)
        endif()
        list(TRANSFORM _slash_enet_sources PREPEND ${enet_SOURCE_DIR}/)
        add_library(slash_enet STATIC ${_slash_enet_sources})
        target_include_directories(slash_enet SYSTEM PUBLIC ${enet_SOURCE_DIR}/include)
        if(WIN32)
            target_link_libraries(slash_enet PUBLIC ws2_32 winmm)
            target_compile_definitions(slash_enet PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS
                _CRT_SECURE_NO_WARNINGS)
        elseif(NOT APPLE)
            target_compile_definitions(slash_enet PRIVATE HAS_FCNTL=1 HAS_POLL=1
                HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1
                HAS_MSGHDR_FLAGS=1 HAS_SOCKLEN_T=1)
        endif()
    endif()
endif()

if(NOT EMSCRIPTEN)
    slash_add_dependency(wslay DOWNLOAD_ONLY TRUE)
    if(wslay_ADDED)
        set(_slash_wslay_sources wslay_event.c wslay_frame.c wslay_net.c wslay_queue.c)
        if(EXISTS ${wslay_SOURCE_DIR}/lib/wslay_stack.c)
            list(APPEND _slash_wslay_sources wslay_stack.c)
        endif()
        list(TRANSFORM _slash_wslay_sources PREPEND ${wslay_SOURCE_DIR}/lib/)
        add_library(slash_wslay STATIC ${_slash_wslay_sources})
        target_include_directories(slash_wslay SYSTEM PUBLIC ${wslay_SOURCE_DIR}/lib/includes)
        target_compile_definitions(slash_wslay PUBLIC WSLAY_VERSION="1.1.1")
        if(WIN32)
            target_compile_definitions(slash_wslay PRIVATE HAVE_WINSOCK2_H=1)
            target_link_libraries(slash_wslay PUBLIC ws2_32)
        else()
            target_compile_definitions(slash_wslay PRIVATE HAVE_ARPA_INET_H=1 HAVE_NETINET_IN_H=1)
        endif()
        if(MSVC)
            target_compile_definitions(slash_wslay PUBLIC ssize_t=ptrdiff_t)
        endif()
    endif()
endif()

if(NOT EMSCRIPTEN)
    slash_add_dependency(usrsctp
        SYSTEM TRUE
        OPTIONS
            "sctp_inet OFF"
            "sctp_inet6 OFF"
            "sctp_werror OFF"
            "sctp_debug OFF"
            "sctp_invariants OFF"
            "sctp_build_programs OFF"
            "sctp_build_shared_lib OFF"
            "sctp_build_fuzzer OFF")
endif()

if(NOT EMSCRIPTEN AND NOT IOS)
    slash_add_dependency(OpenXR-SDK DOWNLOAD_ONLY TRUE)
    if(OpenXR-SDK_ADDED)
        set(_slash_openxr ${OpenXR-SDK_SOURCE_DIR})
        add_library(slash_openxr STATIC
            ${_slash_openxr}/src/xr_generated_dispatch_table_core.c
            ${_slash_openxr}/src/common/filesystem_utils.cpp
            ${_slash_openxr}/src/common/object_info.cpp
            ${_slash_openxr}/src/loader/api_layer_interface.cpp
            ${_slash_openxr}/src/loader/loader_core.cpp
            ${_slash_openxr}/src/loader/loader_init_data.cpp
            ${_slash_openxr}/src/loader/loader_instance.cpp
            ${_slash_openxr}/src/loader/loader_logger_recorders.cpp
            ${_slash_openxr}/src/loader/loader_logger.cpp
            ${_slash_openxr}/src/loader/loader_properties.cpp
            ${_slash_openxr}/src/loader/manifest_file.cpp
            ${_slash_openxr}/src/loader/runtime_interface.cpp
            ${_slash_openxr}/src/loader/xr_generated_loader.cpp
            ${_slash_openxr}/src/external/jsoncpp/src/lib_json/json_reader.cpp
            ${_slash_openxr}/src/external/jsoncpp/src/lib_json/json_value.cpp
            ${_slash_openxr}/src/external/jsoncpp/src/lib_json/json_writer.cpp)
        target_include_directories(slash_openxr SYSTEM PUBLIC ${_slash_openxr}/include)
        target_include_directories(slash_openxr PRIVATE ${_slash_openxr}/src
            ${_slash_openxr}/src/common ${_slash_openxr}/src/loader
            ${_slash_openxr}/src/external/jsoncpp/include)
        target_compile_definitions(slash_openxr PRIVATE DISABLE_STD_FILESYSTEM
            JSON_USE_EXCEPTION=0)
        if(NOT ANDROID)
            target_compile_definitions(slash_openxr PRIVATE XRLOADER_DISABLE_EXCEPTION_HANDLING)
        endif()
        if(WIN32)
            target_compile_definitions(slash_openxr PUBLIC XR_OS_WINDOWS NOMINMAX
                XR_USE_PLATFORM_WIN32)
            target_link_libraries(slash_openxr PRIVATE advapi32)
        elseif(APPLE)
            target_compile_definitions(slash_openxr PUBLIC XR_OS_APPLE)
        elseif(ANDROID)
            target_sources(slash_openxr PRIVATE
                ${_slash_openxr}/src/loader/android_utilities.cpp
                ${_slash_openxr}/src/external/jnipp/jnipp.cpp
                ${_slash_openxr}/src/external/android-jni-wrappers/wrap/android.content.cpp
                ${_slash_openxr}/src/external/android-jni-wrappers/wrap/android.database.cpp
                ${_slash_openxr}/src/external/android-jni-wrappers/wrap/android.net.cpp)
            target_include_directories(slash_openxr PRIVATE ${_slash_openxr}/src/external/jnipp
                ${_slash_openxr}/src/external/android-jni-wrappers)
            target_compile_definitions(slash_openxr PUBLIC XR_OS_ANDROID XR_USE_PLATFORM_ANDROID)
            target_compile_options(slash_openxr PRIVATE -fexceptions)
            target_link_libraries(slash_openxr PRIVATE android log)
        else()
            target_compile_definitions(slash_openxr PUBLIC XR_OS_LINUX)
            target_compile_definitions(slash_openxr PRIVATE HAVE_SECURE_GETENV
                FALLBACK_CONFIG_DIRS="/etc/xdg" FALLBACK_DATA_DIRS="/usr/local/share:/usr/share"
                SYSCONFDIR="/etc")
            target_link_libraries(slash_openxr PRIVATE ${CMAKE_DL_LIBS})
        endif()
        find_package(Threads REQUIRED)
        target_link_libraries(slash_openxr PRIVATE Threads::Threads)
        if(NOT MSVC)
            target_compile_options(slash_openxr PRIVATE -w)
        endif()
        set_target_properties(slash_openxr PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
endif()

include(CheckCSourceCompiles)
include(CheckSymbolExists)
include(CMakePushCheckState)

option(SLASH_REQUIRE_DAV1D_ASM "Fail configuration if dav1d SIMD assembly cannot be enabled" OFF)

slash_add_dependency(dav1d DOWNLOAD_ONLY TRUE)
if(dav1d_ADDED)
    set(_slash_dav1d_config ${CMAKE_BINARY_DIR}/dav1d-config)
    file(MAKE_DIRECTORY ${_slash_dav1d_config})

    set(_slash_dav1d_osx_arch_count 0)
    set(_slash_dav1d_osx_has_arm64 FALSE)
    set(_slash_dav1d_is_universal FALSE)
    if(CMAKE_OSX_ARCHITECTURES)
        list(LENGTH CMAKE_OSX_ARCHITECTURES _slash_dav1d_osx_arch_count)
        if(_slash_dav1d_osx_arch_count GREATER 1)
            set(_slash_dav1d_is_universal TRUE)
        endif()
        if("arm64" IN_LIST CMAKE_OSX_ARCHITECTURES OR "arm64e" IN_LIST CMAKE_OSX_ARCHITECTURES)
            set(_slash_dav1d_osx_has_arm64 TRUE)
        endif()
    endif()

    set(_slash_dav1d_arm64_asm FALSE)
    if(NOT EMSCRIPTEN AND NOT WIN32)
        if(_slash_dav1d_osx_has_arm64)
            set(_slash_dav1d_arm64_asm TRUE)
        elseif(NOT CMAKE_OSX_ARCHITECTURES AND
               (CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)" OR
                ANDROID_ABI STREQUAL "arm64-v8a"))
            set(_slash_dav1d_arm64_asm TRUE)
        endif()
    endif()

    set(_slash_dav1d_x86_64_asm FALSE)
    set(_slash_dav1d_x86_64_candidate FALSE)
    if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT _slash_dav1d_is_universal)
        if(CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
            set(_slash_dav1d_x86_64_candidate TRUE)
        elseif(NOT CMAKE_OSX_ARCHITECTURES AND
               (CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)" OR
                CMAKE_VS_PLATFORM_NAME STREQUAL "x64"))
            set(_slash_dav1d_x86_64_candidate TRUE)
        endif()
    endif()

    if(_slash_dav1d_x86_64_candidate)
        find_program(_SLASH_DAV1D_NASM nasm
            HINTS
                "$ENV{ProgramFiles}/NASM"
                "$ENV{LOCALAPPDATA}/bin/NASM"
            PATHS
                "C:/Program Files/NASM"
                "C:/Program Files (x86)/NASM")
        if(_SLASH_DAV1D_NASM)
            execute_process(COMMAND "${_SLASH_DAV1D_NASM}" -v
                OUTPUT_VARIABLE _slash_dav1d_nasm_out
                ERROR_VARIABLE _slash_dav1d_nasm_err
                RESULT_VARIABLE _slash_dav1d_nasm_rc
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            set(_slash_dav1d_nasm_ver "")
            if(_slash_dav1d_nasm_rc EQUAL 0 AND
               _slash_dav1d_nasm_out MATCHES "[Nn][Aa][Ss][Mm] version ([0-9]+\\.[0-9]+(\\.[0-9]+)?)")
                set(_slash_dav1d_nasm_ver "${CMAKE_MATCH_1}")
            endif()
            if(_slash_dav1d_nasm_ver AND _slash_dav1d_nasm_ver VERSION_GREATER_EQUAL "2.14")
                set(CMAKE_ASM_NASM_COMPILER "${_SLASH_DAV1D_NASM}")
                enable_language(ASM_NASM)
                set(_slash_dav1d_x86_64_asm TRUE)
                message(STATUS "dav1d: enabling x86_64 NASM assembly (nasm ${_slash_dav1d_nasm_ver})")
            else()
                message(STATUS "dav1d: nasm >= 2.14 required (found '${_slash_dav1d_nasm_ver}'); using HAVE_ASM=0 on x86_64")
            endif()
        else()
            message(STATUS "dav1d: nasm not found; using HAVE_ASM=0 on x86_64")
        endif()
    endif()

    if(SLASH_REQUIRE_DAV1D_ASM AND NOT _slash_dav1d_arm64_asm AND NOT _slash_dav1d_x86_64_asm)
        message(FATAL_ERROR
            "SLASH_REQUIRE_DAV1D_ASM=ON, but dav1d SIMD assembly could not be enabled "
            "(processor=${CMAKE_SYSTEM_PROCESSOR}, os=${CMAKE_SYSTEM_NAME}, "
            "nasm=${_SLASH_DAV1D_NASM}, nasm_version=${_slash_dav1d_nasm_ver})")
    endif()

    set(_slash_dav1d_arm_pic "")
    set(_slash_dav1d_have_as_func 0)
    set(_slash_dav1d_have_as_arch 0)
    set(_slash_dav1d_as_arch_level "armv8-a")
    set(_slash_dav1d_have_getauxval 0)
    set(_slash_dav1d_have_elf_aux_info 0)
    set(_slash_dav1d_ext_names dotprod i8mm sve sve2)
    set(_slash_dav1d_ext_dotprod_instr "udot v0.4s, v0.16b, v0.16b")
    set(_slash_dav1d_ext_i8mm_instr "usdot v0.4s, v0.16b, v0.16b")
    set(_slash_dav1d_ext_sve_instr "whilelt p0.s, x0, x1")
    set(_slash_dav1d_ext_sve2_instr "sqrdmulh z0.s, z0.s, z0.s")
    foreach(_ext IN LISTS _slash_dav1d_ext_names)
        set(_slash_dav1d_archext_${_ext} 0)
        set(_slash_dav1d_have_${_ext} 0)
    endforeach()

    if(_slash_dav1d_arm64_asm)
        if(CMAKE_C_COMPILER_TARGET AND NOT CMAKE_ASM_COMPILER_TARGET)
            set(CMAKE_ASM_COMPILER_TARGET "${CMAKE_C_COMPILER_TARGET}")
        endif()
        enable_language(ASM)
        message(STATUS "dav1d: enabling arm64 NEON assembly")
        cmake_push_check_state(RESET)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID)
            set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
        endif()
        if(NOT APPLE)
            check_symbol_exists(getauxval "sys/auxv.h" _SLASH_DAV1D_HAS_GETAUXVAL)
            if(_SLASH_DAV1D_HAS_GETAUXVAL)
                set(_slash_dav1d_have_getauxval 1)
            endif()
            check_symbol_exists(elf_aux_info "sys/auxv.h" _SLASH_DAV1D_HAS_ELF_AUX_INFO)
            if(_SLASH_DAV1D_HAS_ELF_AUX_INFO)
                set(_slash_dav1d_have_elf_aux_info 1)
            endif()
        endif()

        function(_slash_dav1d_check_c_compiles _var _source)
            if(DEFINED ${_var})
                return()
            endif()
            set(_src_file "${_slash_dav1d_config}/probe_${_var}.c")
            file(WRITE "${_src_file}" "${_source}")
            try_compile(${_var} "${CMAKE_BINARY_DIR}" SOURCES "${_src_file}")
            set(${_var} "${${_var}}" CACHE INTERNAL "dav1d probe ${_var}")
        endfunction()

        _slash_dav1d_check_c_compiles(_SLASH_DAV1D_ARM_PIC
            "#if defined(__aarch64__) || defined(__arm64__)\n#if defined(PIC)\n#error \"PIC already defined\"\n#elif !(defined(__PIC__) || defined(__pic__))\n#error \"no pic\"\n#endif\n#endif\nint main(void) { return 0; }\n")
        if(_SLASH_DAV1D_ARM_PIC)
            set(_slash_dav1d_arm_pic "3")
        endif()

        _slash_dav1d_check_c_compiles(_SLASH_DAV1D_HAVE_AS_FUNC
            "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(\".func slash_dav1d_test\\n.endfunc\\n\");\n#endif\nint main(void) { return 0; }\n")
        if(_SLASH_DAV1D_HAVE_AS_FUNC)
            set(_slash_dav1d_have_as_func 1)
        endif()

        _slash_dav1d_check_c_compiles(_SLASH_DAV1D_HAVE_AS_ARCH
            "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(\".arch armv8-a\\n\");\n#endif\nint main(void) { return 0; }\n")
        set(_slash_dav1d_as_arch_str "")
        if(_SLASH_DAV1D_HAVE_AS_ARCH)
            set(_slash_dav1d_have_as_arch 1)
            foreach(_arch IN ITEMS armv8.2-a armv8.4-a armv8.6-a)
                string(MAKE_C_IDENTIFIER "${_arch}" _arch_id)
                _slash_dav1d_check_c_compiles(_SLASH_DAV1D_AS_ARCH_${_arch_id}
                    "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(\".arch ${_arch}\\n\");\n#endif\nint main(void) { return 0; }\n")
                if(_SLASH_DAV1D_AS_ARCH_${_arch_id})
                    set(_slash_dav1d_as_arch_level "${_arch}")
                endif()
            endforeach()
            string(MAKE_C_IDENTIFIER "${_slash_dav1d_as_arch_level}_crc" _arch_crc_id)
            _slash_dav1d_check_c_compiles(_SLASH_DAV1D_AS_ARCH_${_arch_crc_id}
                "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(\".arch ${_slash_dav1d_as_arch_level}+crc\\n\");\n#endif\nint main(void) { return 0; }\n")
            if(_SLASH_DAV1D_AS_ARCH_${_arch_crc_id})
                set(_slash_dav1d_as_arch_level "${_slash_dav1d_as_arch_level}+crc")
            endif()
            set(_slash_dav1d_as_arch_str "\".arch ${_slash_dav1d_as_arch_level}\\n\"")
        endif()

        foreach(_ext IN LISTS _slash_dav1d_ext_names)
            string(TOUPPER "${_ext}" _ext_upper)
            _slash_dav1d_check_c_compiles(_SLASH_DAV1D_ARCHEXT_${_ext_upper}
                "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(${_slash_dav1d_as_arch_str}\".arch_extension ${_ext}\\n\");\n#endif\nint main(void) { return 0; }\n")
            set(_slash_dav1d_ext_directive "")
            if(_SLASH_DAV1D_ARCHEXT_${_ext_upper})
                set(_slash_dav1d_archext_${_ext} 1)
                set(_slash_dav1d_ext_directive "\".arch_extension ${_ext}\\n\"")
            endif()
            _slash_dav1d_check_c_compiles(_SLASH_DAV1D_HAS_${_ext_upper}
                "#if defined(__aarch64__) || defined(__arm64__)\n__asm__(${_slash_dav1d_as_arch_str}${_slash_dav1d_ext_directive}\"${_slash_dav1d_ext_${_ext}_instr}\\n\");\n#endif\nint main(void) { return 0; }\n")
            if(_SLASH_DAV1D_HAS_${_ext_upper})
                set(_slash_dav1d_have_${_ext} 1)
            endif()
        endforeach()
        cmake_pop_check_state()
    endif()

    set(_slash_dav1d_arm64_asm_int 0)
    if(_slash_dav1d_arm64_asm)
        set(_slash_dav1d_arm64_asm_int 1)
    endif()
    set(SLASH_DAV1D_X86_64_ASM ${_slash_dav1d_x86_64_asm} CACHE INTERNAL "")
    set(_slash_dav1d_x86_64_asm_int 0)
    if(_slash_dav1d_x86_64_asm)
        set(_slash_dav1d_x86_64_asm_int 1)
    endif()

    set(_slash_dav1d_config_h "/* Written by cmake/Dependencies.cmake, as dav1d's Meson build would. */\n#pragma once\n")
    foreach(define IN ITEMS
            ARCH_ARM=0 ARCH_LOONGARCH=0 ARCH_LOONGARCH32=0 ARCH_LOONGARCH64=0
            ARCH_PPC64LE=0 ARCH_RISCV=0 ARCH_RV32=0 ARCH_RV64=0
            CONFIG_16BPC=1 CONFIG_8BPC=1 CONFIG_LOG=0 CONFIG_MACOS_KPERF=0
            ENDIANNESS_BIG=0 HAVE_C11_GENERIC=0 HAVE_DLSYM=0 HAVE_MEMALIGN=0
            HAVE_PTHREAD_GETAFFINITY_NP=0 HAVE_PTHREAD_NP_H=0
            HAVE_PTHREAD_SETAFFINITY_NP=0 HAVE_PTHREAD_SETNAME_NP=0
            HAVE_PTHREAD_SET_NAME_NP=0 HAVE_SYS_TYPES_H=1 TRIM_DSP_FUNCTIONS=0)
        string(REPLACE "=" " " define "${define}")
        string(APPEND _slash_dav1d_config_h "#define ${define}\n")
    endforeach()
    if(WIN32)
        foreach(define IN ITEMS
                HAVE_ALIGNED_ALLOC=0 HAVE_CLOCK_GETTIME=0 HAVE_IO_H=1
                HAVE_POSIX_MEMALIGN=0 HAVE_UNISTD_H=0 _WIN32_WINNT=0x0601
                UNICODE=1 _UNICODE=1 _CRT_DECLARE_NONSTDC_NAMES=1 __USE_MINGW_ANSI_STDIO=1)
            string(REPLACE "=" " " define "${define}")
            string(APPEND _slash_dav1d_config_h "#define ${define}\n")
        endforeach()
    else()
        foreach(define IN ITEMS
                HAVE_ALIGNED_ALLOC=0 HAVE_CLOCK_GETTIME=1 HAVE_IO_H=0
                HAVE_POSIX_MEMALIGN=1 HAVE_UNISTD_H=1)
            string(REPLACE "=" " " define "${define}")
            string(APPEND _slash_dav1d_config_h "#define ${define}\n")
        endforeach()
    endif()
    string(APPEND _slash_dav1d_config_h
        "#if defined(__aarch64__) || defined(_M_ARM64) || defined(__arm64__)\n"
        "#define ARCH_AARCH64 1\n"
        "#define ARCH_X86 0\n"
        "#define ARCH_X86_32 0\n"
        "#define ARCH_X86_64 0\n"
        "#define HAVE_ASM ${_slash_dav1d_arm64_asm_int}\n"
        "#define HAVE_GETAUXVAL ${_slash_dav1d_have_getauxval}\n"
        "#define HAVE_ELF_AUX_INFO ${_slash_dav1d_have_elf_aux_info}\n")
    if(_slash_dav1d_arm64_asm)
        string(APPEND _slash_dav1d_config_h
            "#define HAVE_AS_FUNC ${_slash_dav1d_have_as_func}\n"
            "#define HAVE_AS_ARCH_DIRECTIVE ${_slash_dav1d_have_as_arch}\n"
            "#define AS_ARCH_LEVEL ${_slash_dav1d_as_arch_level}\n"
            "#define HAVE_AS_ARCHEXT_DOTPROD_DIRECTIVE ${_slash_dav1d_archext_dotprod}\n"
            "#define HAVE_AS_ARCHEXT_I8MM_DIRECTIVE ${_slash_dav1d_archext_i8mm}\n"
            "#define HAVE_AS_ARCHEXT_SVE_DIRECTIVE ${_slash_dav1d_archext_sve}\n"
            "#define HAVE_AS_ARCHEXT_SVE2_DIRECTIVE ${_slash_dav1d_archext_sve2}\n"
            "#define HAVE_DOTPROD ${_slash_dav1d_have_dotprod}\n"
            "#define HAVE_I8MM ${_slash_dav1d_have_i8mm}\n"
            "#define HAVE_SVE ${_slash_dav1d_have_sve}\n"
            "#define HAVE_SVE2 ${_slash_dav1d_have_sve2}\n")
        if(_slash_dav1d_arm_pic)
            string(APPEND _slash_dav1d_config_h "#define PIC ${_slash_dav1d_arm_pic}\n")
        endif()
    endif()
    string(APPEND _slash_dav1d_config_h
        "#if defined(__APPLE__)\n"
        "#define PREFIX 1\n"
        "#endif\n"
        "#elif defined(__x86_64__) || defined(_M_X64)\n"
        "#define ARCH_AARCH64 0\n"
        "#define ARCH_X86 1\n"
        "#define ARCH_X86_32 0\n"
        "#define ARCH_X86_64 1\n"
        "#define HAVE_ASM ${_slash_dav1d_x86_64_asm_int}\n"
        "#define HAVE_GETAUXVAL 0\n"
        "#define HAVE_ELF_AUX_INFO 0\n"
        "#if defined(__APPLE__)\n"
        "#define PREFIX 1\n"
        "#endif\n"
        "#else\n"
        "#define ARCH_AARCH64 0\n"
        "#define ARCH_X86 0\n"
        "#define ARCH_X86_32 0\n"
        "#define ARCH_X86_64 0\n"
        "#define HAVE_ASM 0\n"
        "#define HAVE_GETAUXVAL 0\n"
        "#define HAVE_ELF_AUX_INFO 0\n"
        "#endif\n")
    file(WRITE ${_slash_dav1d_config}/config.h.new "${_slash_dav1d_config_h}")
    file(WRITE ${_slash_dav1d_config}/vcs_version.h.new
        "/* auto-generated, do not edit */\n#define DAV1D_VERSION \"1.5.3\"\n")
    foreach(header IN ITEMS config.h vcs_version.h)
        file(COPY_FILE ${_slash_dav1d_config}/${header}.new ${_slash_dav1d_config}/${header}
            ONLY_IF_DIFFERENT)
    endforeach()

    if(_slash_dav1d_x86_64_asm)
        set(_slash_dav1d_config_asm
            "%define private_prefix dav1d\n"
            "%define ARCH_X86_64 1\n"
            "%define ARCH_X86_32 0\n"
            "%define PIC 1\n"
            "%define STACK_ALIGNMENT 16\n"
            "%define FORCE_VEX_ENCODING 0\n")
        string(JOIN "" _slash_dav1d_config_asm_text ${_slash_dav1d_config_asm})
        if(APPLE)
            string(APPEND _slash_dav1d_config_asm_text "%define PREFIX 1\n")
        endif()
        file(WRITE ${_slash_dav1d_config}/config.asm.new "${_slash_dav1d_config_asm_text}")
        file(COPY_FILE ${_slash_dav1d_config}/config.asm.new ${_slash_dav1d_config}/config.asm
            ONLY_IF_DIFFERENT)
    endif()

    set(_slash_dav1d_sources cdf.c cpu.c ctx.c data.c decode.c dequant_tables.c getbits.c
        intra_edge.c itx_1d.c lf_mask.c lib.c log.c mem.c msac.c obu.c pal.c picture.c qm.c ref.c
        refmvs.c scan.c tables.c thread_task.c warpmv.c wedge.c)
    if(WIN32)
        list(APPEND _slash_dav1d_sources win32/thread.c)
    endif()
    set(_slash_dav1d_bitdepth_sources cdef_apply_tmpl.c cdef_tmpl.c fg_apply_tmpl.c
        filmgrain_tmpl.c ipred_prepare_tmpl.c ipred_tmpl.c itx_tmpl.c lf_apply_tmpl.c
        loopfilter_tmpl.c looprestoration_tmpl.c lr_apply_tmpl.c mc_tmpl.c recon_tmpl.c)
    list(TRANSFORM _slash_dav1d_sources PREPEND ${dav1d_SOURCE_DIR}/src/)
    list(TRANSFORM _slash_dav1d_bitdepth_sources PREPEND ${dav1d_SOURCE_DIR}/src/)

    if(_slash_dav1d_arm64_asm)
        set(_slash_dav1d_arm64_asm_files
            arm/64/itx.S arm/64/looprestoration_common.S arm/64/msac.S arm/64/refmvs.S
            arm/64/cdef.S arm/64/filmgrain.S arm/64/ipred.S arm/64/loopfilter.S
            arm/64/looprestoration.S arm/64/mc.S arm/64/mc_dotprod.S
            arm/64/cdef16.S arm/64/filmgrain16.S arm/64/ipred16.S arm/64/itx16.S
            arm/64/loopfilter16.S arm/64/looprestoration16.S arm/64/mc16.S arm/64/mc16_sve.S)
        if(_slash_dav1d_is_universal)
            set(_slash_dav1d_wrappers ${_slash_dav1d_config}/asm_wrappers)
            file(MAKE_DIRECTORY ${_slash_dav1d_wrappers})
            set(_slash_dav1d_arm_cpu_wrap "${_slash_dav1d_wrappers}/arm_cpu.c")
            file(WRITE "${_slash_dav1d_arm_cpu_wrap}.new"
                "#if defined(__aarch64__) || defined(__arm64__)\n"
                "#include \"${dav1d_SOURCE_DIR}/src/arm/cpu.c\"\n"
                "#endif\n")
            file(COPY_FILE "${_slash_dav1d_arm_cpu_wrap}.new" "${_slash_dav1d_arm_cpu_wrap}"
                ONLY_IF_DIFFERENT)
            list(APPEND _slash_dav1d_sources "${_slash_dav1d_arm_cpu_wrap}")
            foreach(_asm_file IN LISTS _slash_dav1d_arm64_asm_files)
                get_filename_component(_asm_name "${_asm_file}" NAME)
                set(_asm_wrap "${_slash_dav1d_wrappers}/${_asm_name}")
                file(WRITE "${_asm_wrap}.new"
                    "#if defined(__aarch64__) || defined(__arm64__)\n"
                    "#include \"${dav1d_SOURCE_DIR}/src/${_asm_file}\"\n"
                    "#endif\n")
                file(COPY_FILE "${_asm_wrap}.new" "${_asm_wrap}" ONLY_IF_DIFFERENT)
                list(APPEND _slash_dav1d_sources "${_asm_wrap}")
            endforeach()
        else()
            list(APPEND _slash_dav1d_sources "${dav1d_SOURCE_DIR}/src/arm/cpu.c")
            foreach(_asm_file IN LISTS _slash_dav1d_arm64_asm_files)
                list(APPEND _slash_dav1d_sources "${dav1d_SOURCE_DIR}/src/${_asm_file}")
            endforeach()
        endif()
    endif()

    set(_slash_dav1d_includes ${_slash_dav1d_config} ${dav1d_SOURCE_DIR}
        ${dav1d_SOURCE_DIR}/include ${dav1d_SOURCE_DIR}/include/dav1d)
    if(MSVC)
        list(APPEND _slash_dav1d_includes ${dav1d_SOURCE_DIR}/include/compat/msvc)
    endif()
    add_library(slash_dav1d STATIC ${_slash_dav1d_sources})
    if(_slash_dav1d_arm64_asm)
        target_compile_definitions(slash_dav1d INTERFACE SLASH_DAV1D_ASM_ARM64=1)
    endif()
    if(_slash_dav1d_x86_64_asm)
        list(APPEND _slash_dav1d_sources "${dav1d_SOURCE_DIR}/src/x86/cpu.c")
        target_sources(slash_dav1d PRIVATE "${dav1d_SOURCE_DIR}/src/x86/cpu.c")
        set(_slash_dav1d_x86_asm_files
            x86/cpuid.asm x86/msac.asm x86/pal.asm x86/refmvs.asm
            x86/itx_avx512.asm x86/cdef_avx2.asm x86/itx_avx2.asm x86/cdef_sse.asm x86/itx_sse.asm
            x86/cdef_avx512.asm x86/filmgrain_avx512.asm x86/ipred_avx512.asm
            x86/loopfilter_avx512.asm x86/looprestoration_avx512.asm x86/mc_avx512.asm
            x86/filmgrain_avx2.asm x86/ipred_avx2.asm x86/loopfilter_avx2.asm
            x86/looprestoration_avx2.asm x86/mc_avx2.asm
            x86/filmgrain_sse.asm x86/ipred_sse.asm x86/loopfilter_sse.asm
            x86/looprestoration_sse.asm x86/mc_sse.asm
            x86/cdef16_avx512.asm x86/filmgrain16_avx512.asm x86/ipred16_avx512.asm
            x86/itx16_avx512.asm x86/loopfilter16_avx512.asm x86/looprestoration16_avx512.asm
            x86/mc16_avx512.asm
            x86/cdef16_avx2.asm x86/filmgrain16_avx2.asm x86/ipred16_avx2.asm
            x86/itx16_avx2.asm x86/loopfilter16_avx2.asm x86/looprestoration16_avx2.asm
            x86/mc16_avx2.asm
            x86/cdef16_sse.asm x86/filmgrain16_sse.asm x86/ipred16_sse.asm
            x86/itx16_sse.asm x86/loopfilter16_sse.asm x86/looprestoration16_sse.asm
            x86/mc16_sse.asm)
        list(TRANSFORM _slash_dav1d_x86_asm_files PREPEND ${dav1d_SOURCE_DIR}/src/)
        add_library(slash_dav1d_x86_asm OBJECT ${_slash_dav1d_x86_asm_files})
        target_compile_options(slash_dav1d_x86_asm PRIVATE
            -I${_slash_dav1d_config}/ -I${dav1d_SOURCE_DIR}/src/)
        target_sources(slash_dav1d PRIVATE $<TARGET_OBJECTS:slash_dav1d_x86_asm>)
        target_compile_definitions(slash_dav1d INTERFACE SLASH_DAV1D_ASM_X86_64=1)
    endif()
    foreach(bitdepth IN ITEMS 8 16)
        add_library(slash_dav1d_${bitdepth} OBJECT ${_slash_dav1d_bitdepth_sources})
        target_compile_definitions(slash_dav1d_${bitdepth} PRIVATE BITDEPTH=${bitdepth})
        target_include_directories(slash_dav1d_${bitdepth} PRIVATE ${_slash_dav1d_includes})
        target_sources(slash_dav1d PRIVATE $<TARGET_OBJECTS:slash_dav1d_${bitdepth}>)
        set_target_properties(slash_dav1d_${bitdepth} PROPERTIES C_STANDARD 99
            POSITION_INDEPENDENT_CODE ON)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID OR EMSCRIPTEN)
            target_compile_definitions(slash_dav1d_${bitdepth} PRIVATE _GNU_SOURCE)
        endif()
    endforeach()
    target_include_directories(slash_dav1d PRIVATE ${_slash_dav1d_includes})
    target_include_directories(slash_dav1d SYSTEM PUBLIC ${dav1d_SOURCE_DIR}/include)
    set_target_properties(slash_dav1d PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID OR EMSCRIPTEN)
        target_compile_definitions(slash_dav1d PRIVATE _GNU_SOURCE)
    endif()
    if(NOT WIN32 AND NOT EMSCRIPTEN)
        find_package(Threads REQUIRED)
        target_link_libraries(slash_dav1d PRIVATE Threads::Threads)
    endif()
    if(NOT MSVC)
        target_compile_options(slash_dav1d PRIVATE $<$<COMPILE_LANGUAGE:C>:-w>)
        foreach(bitdepth IN ITEMS 8 16)
            target_compile_options(slash_dav1d_${bitdepth} PRIVATE -w)
        endforeach()
    endif()
endif()

slash_add_dependency(opus
    SYSTEM TRUE
    OPTIONS
        "OPUS_BUILD_SHARED_LIBRARY OFF"
        "OPUS_BUILD_TESTING OFF"
        "OPUS_BUILD_PROGRAMS OFF"
        "OPUS_FIXED_POINT ON"
        "OPUS_DISABLE_INTRINSICS ON"
        "OPUS_HARDENING OFF"
        "OPUS_STACK_PROTECTOR OFF"
        "OPUS_FORTIFY_SOURCE OFF"
        "OPUS_DRED OFF"
        "OPUS_OSCE OFF"
        "OPUS_INSTALL_PKG_CONFIG_MODULE OFF"
        "OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF")
if(opus_ADDED)
    set_target_properties(opus PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT MSVC)
        target_compile_options(opus PRIVATE -w)
    endif()
endif()

slash_add_dependency(cgltf DOWNLOAD_ONLY TRUE)
slash_add_dependency(mikktspace DOWNLOAD_ONLY TRUE)
slash_add_dependency(stb DOWNLOAD_ONLY TRUE)
slash_add_dependency(FastNoiseLite DOWNLOAD_ONLY TRUE)
slash_add_dependency(ufbx DOWNLOAD_ONLY TRUE)
slash_add_dependency(xatlas DOWNLOAD_ONLY TRUE)
slash_add_dependency(meshoptimizer DOWNLOAD_ONLY TRUE)
slash_add_dependency(vhacd
    DOWNLOAD_ONLY TRUE
    PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/vhacd-deterministic.cmake)

slash_add_dependency(recastnavigation DOWNLOAD_ONLY TRUE)
if(recastnavigation_ADDED)
    file(GLOB _slash_recast_sources ${recastnavigation_SOURCE_DIR}/Recast/Source/*.cpp)
    add_library(slash_recast STATIC ${_slash_recast_sources})
    target_include_directories(slash_recast SYSTEM PUBLIC
        ${recastnavigation_SOURCE_DIR}/Recast/Include)
    target_compile_options(slash_recast PRIVATE
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
endif()
slash_add_dependency(Clipper2 DOWNLOAD_ONLY TRUE)
if(Clipper2_ADDED)
    file(GLOB _slash_clipper2_sources ${Clipper2_SOURCE_DIR}/CPP/Clipper2Lib/src/*.cpp)
    add_library(slash_clipper2 STATIC ${_slash_clipper2_sources})
    target_include_directories(slash_clipper2 SYSTEM PUBLIC
        ${Clipper2_SOURCE_DIR}/CPP/Clipper2Lib/include)
    target_compile_options(slash_clipper2 PRIVATE
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
    target_compile_options(slash_clipper2 PUBLIC
        "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:SHELL:-include iterator>")
endif()
slash_add_dependency(polypartition DOWNLOAD_ONLY TRUE)
if(polypartition_ADDED)
    add_library(slash_polypartition STATIC ${polypartition_SOURCE_DIR}/src/polypartition.cpp)
    target_include_directories(slash_polypartition SYSTEM PUBLIC ${polypartition_SOURCE_DIR}/src)
    target_compile_options(slash_polypartition PRIVATE
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
endif()

slash_add_dependency(manifold DOWNLOAD_ONLY TRUE)
if(manifold_ADDED)
    add_library(slash_manifold STATIC
        ${manifold_SOURCE_DIR}/src/boolean3.cpp
        ${manifold_SOURCE_DIR}/src/boolean_result.cpp
        ${manifold_SOURCE_DIR}/src/constructors.cpp
        ${manifold_SOURCE_DIR}/src/csg_tree.cpp
        ${manifold_SOURCE_DIR}/src/edge_op.cpp
        ${manifold_SOURCE_DIR}/src/face_op.cpp
        ${manifold_SOURCE_DIR}/src/impl.cpp
        ${manifold_SOURCE_DIR}/src/manifold.cpp
        ${manifold_SOURCE_DIR}/src/polygon.cpp
        ${manifold_SOURCE_DIR}/src/properties.cpp
        ${manifold_SOURCE_DIR}/src/quickhull.cpp
        ${manifold_SOURCE_DIR}/src/sdf.cpp
        ${manifold_SOURCE_DIR}/src/smoothing.cpp
        ${manifold_SOURCE_DIR}/src/sort.cpp
        ${manifold_SOURCE_DIR}/src/subdivision.cpp
        ${manifold_SOURCE_DIR}/src/tree2d.cpp)
    target_include_directories(slash_manifold SYSTEM PUBLIC ${manifold_SOURCE_DIR}/include)
    target_compile_definitions(slash_manifold PRIVATE MANIFOLD_PAR=-1)
    target_compile_options(slash_manifold PRIVATE
        "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>" $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
endif()

slash_add_dependency(bc7enc_rdo DOWNLOAD_ONLY TRUE)
slash_add_dependency(astc-encoder DOWNLOAD_ONLY TRUE)

slash_add_dependency(zstd DOWNLOAD_ONLY TRUE)
if(zstd_ADDED)
    file(GLOB _slash_zstd_sources ${zstd_SOURCE_DIR}/lib/common/*.c
        ${zstd_SOURCE_DIR}/lib/compress/*.c
        ${zstd_SOURCE_DIR}/lib/decompress/*.c)
    list(FILTER _slash_zstd_sources EXCLUDE REGEX "zstdmt_compress\\.c$")
    add_library(slash_zstd STATIC ${_slash_zstd_sources})
    target_include_directories(slash_zstd SYSTEM PUBLIC ${zstd_SOURCE_DIR}/lib)
    target_compile_definitions(slash_zstd PRIVATE ZSTD_DISABLE_ASM)
endif()

if((SLASH_BUILD_TOOLS OR SLASH_BUILD_TESTS) AND NOT EMSCRIPTEN)
    slash_add_dependency(libwebp
        SYSTEM TRUE
        EXCLUDE_FROM_ALL TRUE
        OPTIONS
            "WEBP_BUILD_ANIM_UTILS OFF"
            "WEBP_BUILD_CWEBP OFF"
            "WEBP_BUILD_DWEBP OFF"
            "WEBP_BUILD_GIF2WEBP OFF"
            "WEBP_BUILD_IMG2WEBP OFF"
            "WEBP_BUILD_VWEBP OFF"
            "WEBP_BUILD_WEBPINFO OFF"
            "WEBP_BUILD_LIBWEBPMUX OFF"
            "WEBP_BUILD_WEBPMUX OFF"
            "WEBP_BUILD_EXTRAS OFF"
            "WEBP_BUILD_FUZZTEST OFF"
            "WEBP_USE_THREAD OFF")

    slash_add_dependency(tinyexr DOWNLOAD_ONLY TRUE)
    if(tinyexr_ADDED)
        add_library(slash_tinyexr STATIC ${tinyexr_SOURCE_DIR}/tinyexr.cc
            ${PROJECT_SOURCE_DIR}/cmake/tinyexr_zlib.c)
        target_include_directories(slash_tinyexr SYSTEM PUBLIC ${tinyexr_SOURCE_DIR})
        target_include_directories(slash_tinyexr PRIVATE ${stb_SOURCE_DIR})
        target_compile_definitions(slash_tinyexr PUBLIC TINYEXR_USE_MINIZ=0 TINYEXR_USE_STB_ZLIB=1
            TINYEXR_USE_THREAD=0 TINYEXR_USE_OPENMP=0 TINYEXR_USE_PIZ=1 TINYEXR_USE_ZFP=0)
        set_source_files_properties(${tinyexr_SOURCE_DIR}/tinyexr.cc PROPERTIES
            COMPILE_DEFINITIONS
            "stbi_zlib_decode_buffer=slash_exr_zlib_decode;stbi_zlib_compress=slash_exr_zlib_compress")
    endif()

    slash_add_dependency(brotli DOWNLOAD_ONLY TRUE)
    if(brotli_ADDED)
        file(GLOB _slash_brotli_sources ${brotli_SOURCE_DIR}/c/common/*.c
            ${brotli_SOURCE_DIR}/c/dec/*.c)
        add_library(slash_brotli STATIC ${_slash_brotli_sources})
        target_include_directories(slash_brotli SYSTEM PUBLIC ${brotli_SOURCE_DIR}/c/include)
    endif()

    slash_add_dependency(glslang
        SYSTEM TRUE
        EXCLUDE_FROM_ALL TRUE
        OPTIONS
            "BUILD_EXTERNAL OFF"
            "ENABLE_OPT OFF"
            "ENABLE_HLSL ON"
            "ENABLE_GLSLANG_BINARIES OFF"
            "ENABLE_PCH OFF"
            "GLSLANG_TESTS OFF"
            "GLSLANG_ENABLE_INSTALL OFF")
    slash_add_dependency(SPIRV-Cross
        SYSTEM TRUE
        EXCLUDE_FROM_ALL TRUE
        OPTIONS
            "SPIRV_CROSS_CLI OFF"
            "SPIRV_CROSS_ENABLE_TESTS OFF"
            "SPIRV_CROSS_ENABLE_GLSL ON"
            "SPIRV_CROSS_ENABLE_MSL ON"
            "SPIRV_CROSS_ENABLE_HLSL ON"
            "SPIRV_CROSS_ENABLE_CPP OFF"
            "SPIRV_CROSS_ENABLE_REFLECT OFF"
            "SPIRV_CROSS_ENABLE_C_API OFF"
            "SPIRV_CROSS_ENABLE_UTIL OFF"
            "SPIRV_CROSS_STATIC ON"
            "SPIRV_CROSS_SHARED OFF"
            "SPIRV_CROSS_SKIP_INSTALL ON")

    slash_add_dependency(SPIRV-Headers DOWNLOAD_ONLY TRUE)
    slash_add_dependency(SPIRV-Tools DOWNLOAD_ONLY TRUE)
    slash_add_dependency(abseil-cpp DOWNLOAD_ONLY TRUE)
    foreach(lang C CXX)
        foreach(config DEBUG RELWITHDEBINFO)
            set(slash_flags_${lang}_${config} "${CMAKE_${lang}_FLAGS_${config}}")
            string(REGEX REPLACE "(^| )[-/](g|Zi|Z7)[^ ]*" "" CMAKE_${lang}_FLAGS_${config}
                "${CMAKE_${lang}_FLAGS_${config}}")
        endforeach()
    endforeach()
    slash_add_dependency(dawn
        SYSTEM TRUE
        EXCLUDE_FROM_ALL TRUE
        GIT_SUBMODULES "CMakeLists.txt"
        PATCH_COMMAND ${CMAKE_COMMAND} -P
            ${CMAKE_CURRENT_LIST_DIR}/patches/dawn-overloaded-deduction-guide.cmake
        OPTIONS
            "DAWN_ABSEIL_DIR ${abseil-cpp_SOURCE_DIR}"
            "DAWN_SPIRV_HEADERS_DIR ${SPIRV-Headers_SOURCE_DIR}"
            "DAWN_SPIRV_TOOLS_DIR ${SPIRV-Tools_SOURCE_DIR}"
            "DAWN_FETCH_DEPENDENCIES OFF"
            "DAWN_ENABLE_D3D11 OFF"
            "DAWN_ENABLE_D3D12 OFF"
            "DAWN_ENABLE_METAL OFF"
            "DAWN_ENABLE_NULL OFF"
            "DAWN_ENABLE_WEBGPU_ON_WEBGPU OFF"
            "DAWN_ENABLE_DESKTOP_GL OFF"
            "DAWN_ENABLE_OPENGLES OFF"
            "DAWN_ENABLE_VULKAN OFF"
            "DAWN_ENABLE_SPIRV_VALIDATION OFF"
            "DAWN_USE_WAYLAND OFF"
            "DAWN_USE_X11 OFF"
            "DAWN_USE_GLFW OFF"
            "DAWN_USE_WINDOWS_UI OFF"
            "DAWN_BUILD_SAMPLES OFF"
            "DAWN_BUILD_TESTS OFF"
            "DAWN_BUILD_BENCHMARKS OFF"
            "DAWN_BUILD_FUZZERS OFF"
            "DAWN_BUILD_PROTOBUF OFF"
            "DAWN_BUILD_NODE_BINDINGS OFF"
            "TINT_BUILD_CMD_TOOLS OFF"
            "TINT_BUILD_SPV_READER ON"
            "TINT_BUILD_WGSL_READER ON"
            "TINT_BUILD_WGSL_WRITER ON"
            "TINT_BUILD_GLSL_WRITER OFF"
            "TINT_BUILD_GLSL_VALIDATOR OFF"
            "TINT_BUILD_HLSL_WRITER OFF"
            "TINT_BUILD_MSL_WRITER OFF"
            "TINT_BUILD_SPV_WRITER OFF"
            "TINT_BUILD_NULL_WRITER OFF"
            "TINT_BUILD_IR_BINARY OFF"
            "TINT_BUILD_TESTS OFF"
            "TINT_BUILD_BENCHMARKS OFF"
            "TINT_BUILD_FUZZERS OFF"
            "TINT_BUILD_TINTD OFF")
    foreach(lang C CXX)
        foreach(config DEBUG RELWITHDEBINFO)
            set(CMAKE_${lang}_FLAGS_${config} "${slash_flags_${lang}_${config}}")
        endforeach()
    endforeach()

    slash_add_dependency(TinySoundFont DOWNLOAD_ONLY TRUE)
    slash_add_dependency(libogg DOWNLOAD_ONLY TRUE)
    slash_add_dependency(libvorbis DOWNLOAD_ONLY TRUE)
    if(libogg_ADDED AND libvorbis_ADDED)
        set(_slash_ogg_config ${CMAKE_BINARY_DIR}/_deps/ogg-config)
        file(WRITE ${_slash_ogg_config}/ogg/config_types.h.new
            "#ifndef __CONFIG_TYPES_H__\n#define __CONFIG_TYPES_H__\n#include <stdint.h>\n"
            "typedef int16_t ogg_int16_t;\ntypedef uint16_t ogg_uint16_t;\n"
            "typedef int32_t ogg_int32_t;\ntypedef uint32_t ogg_uint32_t;\n"
            "typedef int64_t ogg_int64_t;\ntypedef uint64_t ogg_uint64_t;\n#endif\n")
        file(COPY_FILE ${_slash_ogg_config}/ogg/config_types.h.new
            ${_slash_ogg_config}/ogg/config_types.h ONLY_IF_DIFFERENT)
        set(_slash_vorbis ${libvorbis_SOURCE_DIR}/lib)
        add_library(slash_vorbis STATIC
            ${libogg_SOURCE_DIR}/src/bitwise.c
            ${libogg_SOURCE_DIR}/src/framing.c
            ${_slash_vorbis}/analysis.c
            ${_slash_vorbis}/bitrate.c
            ${_slash_vorbis}/block.c
            ${_slash_vorbis}/codebook.c
            ${_slash_vorbis}/envelope.c
            ${_slash_vorbis}/floor0.c
            ${_slash_vorbis}/floor1.c
            ${_slash_vorbis}/info.c
            ${_slash_vorbis}/lookup.c
            ${_slash_vorbis}/lpc.c
            ${_slash_vorbis}/lsp.c
            ${_slash_vorbis}/mapping0.c
            ${_slash_vorbis}/mdct.c
            ${_slash_vorbis}/psy.c
            ${_slash_vorbis}/registry.c
            ${_slash_vorbis}/res0.c
            ${_slash_vorbis}/sharedbook.c
            ${_slash_vorbis}/smallft.c
            ${_slash_vorbis}/synthesis.c
            ${_slash_vorbis}/vorbisenc.c
            ${_slash_vorbis}/window.c)
        target_include_directories(slash_vorbis SYSTEM PUBLIC
            ${libogg_SOURCE_DIR}/include ${libvorbis_SOURCE_DIR}/include ${_slash_ogg_config})
        target_include_directories(slash_vorbis PRIVATE ${_slash_vorbis})
        target_compile_definitions(slash_vorbis PRIVATE
            $<$<NOT:$<PLATFORM_ID:Windows>>:HAVE_ALLOCA_H>
            $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS;_USE_MATH_DEFINES>)
        target_compile_options(slash_vorbis PRIVATE
            "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>" "$<$<C_COMPILER_ID:MSVC>:/W0>")
        if(UNIX AND NOT APPLE)
            target_link_libraries(slash_vorbis PRIVATE m)
        endif()
    endif()

    slash_add_dependency(libaom DOWNLOAD_ONLY TRUE)
    if(libaom_ADDED)
        find_program(PERL_EXECUTABLE perl PATHS "$ENV{ProgramFiles}/Git/usr/bin")
        if(NOT PERL_EXECUTABLE)
            message(FATAL_ERROR "libaom's build needs Perl: install it, or Git for Windows")
        endif()
        set(_slash_aom_build ${CMAKE_BINARY_DIR}/_deps/libaom-build)
        set(_slash_aom_library
            ${_slash_aom_build}/${CMAKE_STATIC_LIBRARY_PREFIX}aom${CMAKE_STATIC_LIBRARY_SUFFIX})
        set(_slash_aom_args
            -DCMAKE_BUILD_TYPE=Release
            -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
            -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}
            -DPERL_EXECUTABLE=${PERL_EXECUTABLE}
            -DAOM_TARGET_CPU=generic
            -DCONFIG_AV1_DECODER=0
            -DCONFIG_AV1_HIGHBITDEPTH=0
            -DCONFIG_LIBYUV=0
            -DCONFIG_MULTITHREAD=0
            -DCONFIG_PIC=1
            -DCONFIG_RUNTIME_CPU_DETECT=0
            -DCONFIG_WEBM_IO=0
            -DENABLE_APPS=0
            -DENABLE_DOCS=0
            -DENABLE_EXAMPLES=0
            -DENABLE_TESTDATA=0
            -DENABLE_TESTS=0
            -DENABLE_TOOLS=0)
        foreach(_slash_var IN ITEMS CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER
                CMAKE_OSX_ARCHITECTURES CMAKE_OSX_DEPLOYMENT_TARGET CMAKE_OSX_SYSROOT)
            if(${_slash_var})
                list(APPEND _slash_aom_args "-D${_slash_var}=${${_slash_var}}")
            endif()
        endforeach()
        if(MSVC)
            if(CMAKE_BUILD_TYPE STREQUAL "Debug")
                list(APPEND _slash_aom_args -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebugDLL)
            else()
                list(APPEND _slash_aom_args -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL)
            endif()
        else()
            list(APPEND _slash_aom_args -DCMAKE_C_FLAGS=-ffp-contract=off
                -DCMAKE_CXX_FLAGS=-ffp-contract=off)
        endif()
        add_custom_command(OUTPUT ${_slash_aom_library}
            COMMAND ${CMAKE_COMMAND} -G ${CMAKE_GENERATOR} -S ${libaom_SOURCE_DIR}
                -B ${_slash_aom_build} ${_slash_aom_args}
            COMMAND ${CMAKE_COMMAND} --build ${_slash_aom_build} --target aom
            COMMENT "Building libaom"
            VERBATIM)
        add_custom_target(slash_aom_build DEPENDS ${_slash_aom_library})
        add_library(slash_aom STATIC IMPORTED GLOBAL)
        set_target_properties(slash_aom PROPERTIES IMPORTED_LOCATION ${_slash_aom_library})
        target_include_directories(slash_aom SYSTEM INTERFACE ${libaom_SOURCE_DIR})
        if(UNIX AND NOT APPLE)
            target_link_libraries(slash_aom INTERFACE m)
        endif()
        add_dependencies(slash_aom slash_aom_build)
    endif()
endif()

if((SLASH_BUILD_TOOLS OR SLASH_BUILD_TESTS) AND NOT WIN32 AND NOT EMSCRIPTEN)
    slash_add_dependency(expat DOWNLOAD_ONLY TRUE)
    slash_add_dependency(wayland DOWNLOAD_ONLY TRUE)
    if(expat_ADDED AND wayland_ADDED)
        set(_slash_scanner_config ${CMAKE_BINARY_DIR}/_deps/wayland-scanner-config)
        if(APPLE)
            set(_slash_expat_entropy "#define HAVE_ARC4RANDOM_BUF 1\n")
            set(_slash_expat_random random_arc4random_buf.c)
        else()
            set(_slash_expat_entropy "#define XML_DEV_URANDOM 1\n")
            set(_slash_expat_random random_dev_urandom.c)
        endif()
        file(WRITE ${_slash_scanner_config}/expat_config.h.new
            "#ifndef EXPAT_CONFIG_H\n#define EXPAT_CONFIG_H 1\n"
            "#define BYTEORDER 1234\n#define HAVE_STDINT_H 1\n#define HAVE_STDLIB_H 1\n"
            "#define HAVE_STRING_H 1\n#define HAVE_UNISTD_H 1\n#define HAVE_FCNTL_H 1\n"
            "#define PACKAGE \"expat\"\n#define XML_CONTEXT_BYTES 1024\n#define XML_DTD 1\n"
            "#define XML_GE 1\n#define XML_NS 1\n${_slash_expat_entropy}#endif\n")
        file(WRITE ${_slash_scanner_config}/wayland-version.h.new
            "#ifndef WAYLAND_VERSION_H\n#define WAYLAND_VERSION_H\n"
            "#define WAYLAND_VERSION_MAJOR 1\n#define WAYLAND_VERSION_MINOR 18\n"
            "#define WAYLAND_VERSION_MICRO 0\n#define WAYLAND_VERSION \"1.18.0\"\n#endif\n")
        foreach(_slash_header IN ITEMS expat_config.h wayland-version.h)
            file(COPY_FILE ${_slash_scanner_config}/${_slash_header}.new
                ${_slash_scanner_config}/${_slash_header} ONLY_IF_DIFFERENT)
        endforeach()
        set(_slash_expat ${expat_SOURCE_DIR}/expat/lib)
        add_library(slash_wayland_scanner STATIC
            ${_slash_expat}/xmlparse.c
            ${_slash_expat}/xmlrole.c
            ${_slash_expat}/xmltok.c
            ${_slash_expat}/${_slash_expat_random}
            ${wayland_SOURCE_DIR}/src/scanner.c
            ${wayland_SOURCE_DIR}/src/wayland-util.c)
        target_include_directories(slash_wayland_scanner BEFORE PRIVATE ${_slash_scanner_config}
            ${_slash_expat} ${wayland_SOURCE_DIR}/src)
        target_compile_definitions(slash_wayland_scanner PRIVATE HAVE_EXPAT_CONFIG_H XML_STATIC
            HAVE_LIBXML=0 HAVE_STRNDUP=1 main=slash_wayland_scanner_main)
        target_compile_options(slash_wayland_scanner PRIVATE -w)
    endif()
endif()

option(SLASH_ACCESSKIT "Build AccessKit's screen reader adapters where cargo is installed" ON)
set(SLASH_RUST_MINIMUM 1.87)
if(SLASH_ACCESSKIT AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT IOS AND
   (WIN32 OR APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    set(_slash_cargo_hints "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin"
        "$ENV{USERPROFILE}/.cargo/bin")
    find_program(SLASH_CARGO cargo HINTS ${_slash_cargo_hints})
    find_program(SLASH_RUSTC rustc HINTS ${_slash_cargo_hints})
    set(_slash_accesskit_skip "")
    if(NOT SLASH_CARGO OR NOT SLASH_RUSTC)
        set(_slash_accesskit_skip "cargo isn't installed (https://rustup.rs)")
    else()
        execute_process(COMMAND ${SLASH_RUSTC} --version OUTPUT_VARIABLE _slash_rustc_version
            OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _slash_rustc_failed)
        string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" _slash_rustc_version
            "${_slash_rustc_version}")
        if(_slash_rustc_failed OR _slash_rustc_version VERSION_LESS SLASH_RUST_MINIMUM)
            set(_slash_accesskit_skip
                "Rust ${SLASH_RUST_MINIMUM} or later is needed (rustc ${_slash_rustc_version})")
        endif()
    endif()
    set(_slash_rust_targets "")
    if(APPLE)
        set(_slash_rust_arches ${CMAKE_OSX_ARCHITECTURES})
        if(NOT _slash_rust_arches)
            set(_slash_rust_arches ${CMAKE_SYSTEM_PROCESSOR})
        endif()
    else()
        set(_slash_rust_arches ${CMAKE_SYSTEM_PROCESSOR})
        if(MSVC AND CMAKE_GENERATOR_PLATFORM)
            set(_slash_rust_arches ${CMAKE_GENERATOR_PLATFORM})
        endif()
    endif()
    foreach(_slash_arch IN LISTS _slash_rust_arches)
        string(TOLOWER "${_slash_arch}" _slash_arch)
        if(_slash_arch MATCHES "^(x86_64|amd64|x64)$")
            set(_slash_arch x86_64)
        elseif(_slash_arch MATCHES "^(arm64|aarch64)$")
            set(_slash_arch aarch64)
        else()
            set(_slash_accesskit_skip "Rust targets for ${_slash_arch} aren't set up")
            break()
        endif()
        if(APPLE)
            list(APPEND _slash_rust_targets ${_slash_arch}-apple-darwin)
        elseif(MSVC)
            list(APPEND _slash_rust_targets ${_slash_arch}-pc-windows-msvc)
        elseif(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            list(APPEND _slash_rust_targets ${_slash_arch}-pc-windows-gnullvm)
        elseif(WIN32)
            list(APPEND _slash_rust_targets ${_slash_arch}-pc-windows-gnu)
        else()
            list(APPEND _slash_rust_targets ${_slash_arch}-unknown-linux-gnu)
        endif()
    endforeach()
    if(NOT _slash_accesskit_skip)
        foreach(_slash_target IN LISTS _slash_rust_targets)
            execute_process(COMMAND ${SLASH_RUSTC} --print target-libdir --target ${_slash_target}
                OUTPUT_VARIABLE _slash_libdir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            file(GLOB _slash_std "${_slash_libdir}/libstd-*.rlib")
            if(NOT _slash_std)
                set(_slash_accesskit_skip "Rust's standard library for ${_slash_target} isn't "
                    "installed (rustup target add ${_slash_target})")
                string(CONCAT _slash_accesskit_skip ${_slash_accesskit_skip})
                break()
            endif()
        endforeach()
    endif()
    if(_slash_accesskit_skip)
        message(STATUS "AccessKit is left out, so games serve no screen reader: "
            "${_slash_accesskit_skip}")
    else()
        slash_add_dependency(accesskit-c DOWNLOAD_ONLY TRUE)
    endif()
    if(accesskit-c_ADDED)
        set(_slash_accesskit ${accesskit-c_SOURCE_DIR})
        set(_slash_accesskit_out ${CMAKE_BINARY_DIR}/accesskit)
        file(GLOB _slash_accesskit_rust CONFIGURE_DEPENDS ${_slash_accesskit}/src/*.rs)
        set(_slash_cargo_env CARGO_TARGET_DIR=${_slash_accesskit_out}
            CARGO_PROFILE_RELEASE_DEBUG=false)
        if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND _slash_cargo_env MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
        endif()
        if(MSVC AND NOT CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL$" AND
           DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
            list(APPEND _slash_cargo_env "RUSTFLAGS=-Ctarget-feature=+crt-static")
        endif()
        if(MSVC AND EXISTS "${CMAKE_LINKER}")
            foreach(_slash_msvc_arch IN ITEMS X86_64 AARCH64)
                list(APPEND _slash_cargo_env
                    "CARGO_TARGET_${_slash_msvc_arch}_PC_WINDOWS_MSVC_LINKER=${CMAKE_LINKER}")
            endforeach()
        endif()
        if(MSVC OR CMAKE_SYSTEM_NAME STREQUAL "Windows" AND NOT MINGW AND
           CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            set(_slash_accesskit_name accesskit.lib)
        else()
            set(_slash_accesskit_name libaccesskit.a)
        endif()
        set(_slash_accesskit_libs "")
        foreach(_slash_target IN LISTS _slash_rust_targets)
            set(_slash_lib ${_slash_accesskit_out}/${_slash_target}/release/${_slash_accesskit_name})
            add_custom_command(OUTPUT ${_slash_lib}
                COMMAND ${CMAKE_COMMAND} -E env ${_slash_cargo_env}
                    ${SLASH_CARGO} rustc --locked --release --lib --crate-type staticlib
                    --target ${_slash_target} --manifest-path ${_slash_accesskit}/Cargo.toml
                DEPENDS ${_slash_accesskit}/Cargo.toml ${_slash_accesskit}/Cargo.lock
                    ${_slash_accesskit_rust}
                COMMENT "Building AccessKit for ${_slash_target} with cargo"
                VERBATIM)
            list(APPEND _slash_accesskit_libs ${_slash_lib})
        endforeach()
        list(LENGTH _slash_accesskit_libs _slash_accesskit_count)
        if(_slash_accesskit_count GREATER 1)
            set(_slash_accesskit_lib ${_slash_accesskit_out}/universal/libaccesskit.a)
            add_custom_command(OUTPUT ${_slash_accesskit_lib}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_slash_accesskit_out}/universal
                COMMAND lipo -create ${_slash_accesskit_libs} -output ${_slash_accesskit_lib}
                DEPENDS ${_slash_accesskit_libs}
                VERBATIM)
        else()
            set(_slash_accesskit_lib ${_slash_accesskit_libs})
        endif()
        add_custom_target(slash_accesskit_build DEPENDS ${_slash_accesskit_lib})
        add_library(slash_accesskit INTERFACE)
        add_dependencies(slash_accesskit slash_accesskit_build)
        target_include_directories(slash_accesskit SYSTEM INTERFACE ${_slash_accesskit}/include)
        target_link_libraries(slash_accesskit INTERFACE ${_slash_accesskit_lib})
        if(WIN32)
            target_link_libraries(slash_accesskit INTERFACE kernel32 ntdll userenv ws2_32 dbghelp
                synchronization)
            if(MINGW AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                target_link_libraries(slash_accesskit INTERFACE unwind)
            endif()
            if(MSVC)
                target_link_options(slash_accesskit INTERFACE
                    "$<$<CONFIG:Debug>:/NODEFAULTLIB:libcmt.lib;/NODEFAULTLIB:msvcrt.lib>")
            endif()
        elseif(APPLE)
            target_link_libraries(slash_accesskit INTERFACE "-framework AppKit"
                "-framework Foundation" objc)
        else()
            find_package(Threads REQUIRED)
            target_link_libraries(slash_accesskit INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m
                rt util)
        endif()
    endif()
endif()
