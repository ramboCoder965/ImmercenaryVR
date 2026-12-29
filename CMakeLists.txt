cmake_minimum_required(VERSION 3.22)
project(immercenary_vr LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IM_ENABLE_VR "Build with OpenXR VR support" ON)
option(IM_USE_FETCHCONTENT "Fetch missing dependencies (OpenXR, GLM, SDL3) automatically" ON)
option(IM_ENABLE_SANITIZERS "Enable AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(IM_STRICT_WARNINGS "Enable compiler warnings (-Wall -Wextra / /W4)" ON)

include(FetchContent)

# ---------------------------------------------------------------------------
# 1. 3dokit C99 Disc & Media Readers (zero ARM/Portfolio emulation)
# ---------------------------------------------------------------------------
add_library(tdk_media STATIC
    3dokit/runtime/tdk_opera.c
    3dokit/runtime/tdk_cel.c
    3dokit/runtime/tdk_stream.c
)
target_include_directories(tdk_media PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/3dokit/runtime
)

# ---------------------------------------------------------------------------
# 2. Graphics & Math Dependencies (Vulkan + GLM)
# ---------------------------------------------------------------------------
find_package(Vulkan REQUIRED)

find_package(glm CONFIG QUIET)
if(NOT glm_FOUND AND IM_USE_FETCHCONTENT)
    FetchContent_Declare(
        glm
        GIT_REPOSITORY https://github.com/g-truc/glm.git
        GIT_TAG 1.0.1
        GIT_SHALLOW TRUE
    )
    set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(glm)
endif()

# ---------------------------------------------------------------------------
# 3. OpenXR Dependency (Prefab AAR on Android, System or FetchContent on Desktop/Steam Frame)
# ---------------------------------------------------------------------------
if(IM_ENABLE_VR)
    if(ANDROID)
        find_package(OpenXR REQUIRED CONFIG)
        set(IM_OPENXR_TARGET OpenXR::openxr_loader)
    else()
        find_package(OpenXR CONFIG QUIET)
        if(OpenXR_FOUND)
            set(IM_OPENXR_TARGET OpenXR::openxr_loader)
        elseif(IM_USE_FETCHCONTENT)
            set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
            set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
            set(BUILD_WITH_STD_FILESYSTEM ON CACHE BOOL "" FORCE)
            set(BUILD_WITH_XCB_HEADERS OFF CACHE BOOL "" FORCE)
            set(DYNAMIC_LOADER ON CACHE BOOL "" FORCE)
            FetchContent_Declare(
                openxr_sdk
                GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
                GIT_TAG release-1.1.45
                GIT_SHALLOW TRUE
            )
            FetchContent_MakeAvailable(openxr_sdk)
            set(IM_OPENXR_TARGET openxr_loader)
        else()
            message(FATAL_ERROR "OpenXR not found and IM_USE_FETCHCONTENT is OFF")
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# 4. Core Native Engine Library (shared across Linux, Windows, Quest 3, Steam Frame)
# ---------------------------------------------------------------------------
set(IM_CORE_SOURCES
    src/core/localization.cpp
    src/core/settings.cpp
    src/assets/opera_vfs.cpp
    src/assets/b3d_loader.cpp
    src/assets/cel_assets.cpp
    src/assets/char_model.cpp
    src/assets/font_loader.cpp
    src/assets/radar_maps.cpp
    src/audio/audio_engine.cpp
    src/media/cinepak_player.cpp
    src/game/save_state.cpp
    src/game/combat.cpp
    src/game/shell.cpp
    src/game/doasys.cpp
    src/game/encounters.cpp
    src/game/final_encounter.cpp
    src/game/world_sim.cpp
    src/game/overworld_app.cpp
    src/render/texture_atlas.cpp
    src/render/vk_context.cpp
    src/render/vk_world_renderer.cpp
    src/render/vk_hud.cpp
    src/render/vk_frontend.cpp
)
if(IM_ENABLE_VR)
    list(APPEND IM_CORE_SOURCES src/xr/xr_context.cpp)
endif()

add_library(immercenary_core STATIC ${IM_CORE_SOURCES})
target_include_directories(immercenary_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(immercenary_core PUBLIC
    tdk_media
    Vulkan::Vulkan
)
if(WIN32)
    target_compile_definitions(immercenary_core PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    if(MSVC)
        target_compile_options(immercenary_core PUBLIC /utf-8)
    endif()
endif()
if(IM_STRICT_WARNINGS)
    if(MSVC)
        target_compile_options(immercenary_core PRIVATE /W4 /wd4100 /wd4244 /wd4267)
    else()
        target_compile_options(immercenary_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    endif()
endif()
if(IM_ENABLE_SANITIZERS AND NOT MSVC AND NOT ANDROID)
    target_compile_options(immercenary_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(immercenary_core PUBLIC -fsanitize=address,undefined)
endif()
if(TARGET glm::glm)
    target_link_libraries(immercenary_core PUBLIC glm::glm)
endif()
if(IM_ENABLE_VR)
    target_compile_definitions(immercenary_core PUBLIC IM_ENABLE_VR=1)
    target_link_libraries(immercenary_core PUBLIC ${IM_OPENXR_TARGET})
endif()

# ---------------------------------------------------------------------------
# 5. Platform Targets
# ---------------------------------------------------------------------------
if(ANDROID)
    # Android NativeActivity shared library (Quest 3 + Steam Frame Lepton)
    add_library(native_app_glue STATIC
        ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c
    )
    target_include_directories(native_app_glue PUBLIC
        ${ANDROID_NDK}/sources/android/native_app_glue
    )

    add_library(immercenary_vr SHARED
        src/platform/main_android.cpp
    )
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")
    target_link_libraries(immercenary_vr PRIVATE
        immercenary_core
        native_app_glue
        android
        aaudio
        log
    )
else()
    # Desktop & Steam Frame Native Linux Target (SDL3 + Vulkan + OpenXR)
    find_package(SDL3 CONFIG QUIET)
    if(NOT SDL3_FOUND)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(SDL3_PKG IMPORTED_TARGET sdl3)
        endif()
    endif()

    if(SDL3_FOUND)
        set(IM_SDL3_TARGET SDL3::SDL3)
    elseif(TARGET PkgConfig::SDL3_PKG)
        set(IM_SDL3_TARGET PkgConfig::SDL3_PKG)
    elseif(IM_USE_FETCHCONTENT)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            sdl3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-3.2.8
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(sdl3)
        set(IM_SDL3_TARGET SDL3::SDL3)
    else()
        message(FATAL_ERROR "SDL3 not found and IM_USE_FETCHCONTENT is OFF")
    endif()

    target_compile_definitions(immercenary_core PUBLIC IM_HAS_SDL3_AUDIO=1)
    target_link_libraries(immercenary_core PUBLIC ${IM_SDL3_TARGET})

    add_executable(immercenary
        src/platform/main_desktop.cpp
    )
    target_link_libraries(immercenary PRIVATE
        immercenary_core
        ${IM_SDL3_TARGET}
    )

    add_executable(immercenary_tests
        tests/phase1_tests.cpp
    )
    target_link_libraries(immercenary_tests PRIVATE
        immercenary_core
    )

    add_executable(immercenary_phase2_tests
        tests/phase2_tests.cpp
    )
    target_link_libraries(immercenary_phase2_tests PRIVATE
        immercenary_core
    )

    add_executable(immercenary_phase3_tests
        tests/phase3_tests.cpp
    )
    target_link_libraries(immercenary_phase3_tests PRIVATE
        immercenary_core
    )

    add_executable(immercenary_phase4_tests
        tests/phase4_tests.cpp
    )
    target_link_libraries(immercenary_phase4_tests PRIVATE
        immercenary_core
    )

    add_executable(immercenary_phase5_tests
        tests/phase5_tests.cpp
    )
    target_link_libraries(immercenary_phase5_tests PRIVATE
        immercenary_core
    )
endif()
