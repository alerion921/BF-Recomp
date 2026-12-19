# bfbc2_recomp - ReXGlue Recompiled Project
#
# ReXGlue 0.15 loads the generated module registry through rexglue_project.

cmake_minimum_required(VERSION 3.25)
project(bfbc2_recomp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    add_compile_options(-msse4.1)
endif()

# ReXGlue ships compiled CAS and FSR 1 shaders. Its public presenter types
# depend on this define, so set it for the SDK and all its consumers.
if(REXSDK_DIR AND EXISTS "${REXSDK_DIR}/src/ui/shaders/bytecode/d3d12_5_1/guest_output_ffx_fsr_easu_ps.h")
    add_compile_definitions(REX_HAS_FIDELITYFX_SDK=1)
endif()
if(WIN32 AND REXSDK_DIR AND EXISTS "${REXSDK_DIR}/src/graphics/vulkan/scene_fx.cpp")
    set(BC2_REFERENCE "${CMAKE_CURRENT_SOURCE_DIR}/../bf1943-recomp")
    set(BC2_FFX "${BC2_REFERENCE}/thirdparty/fidelityfx")
    set(BC2_NGX "${BC2_REFERENCE}/thirdparty/dlss")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(BC2_FFX_FG "${BC2_REFERENCE}/thirdparty/fidelityfx_fg")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${BC2_REFERENCE}/tools/fetch_fsr3fg.py"
        --to "${BC2_FFX_FG}" RESULT_VARIABLE bc2_fsr_fg_result)
    if(NOT bc2_fsr_fg_result EQUAL 0)
        message(WARNING "FSR 3 frame generation SDK unavailable. Continuing with ordinary presentation.")
        set(BC2_FFX_FG "")
    endif()
    if(NOT BC2_VK_HEADERS)
        # Standalone builds use the same offline compiler as Install & Build.
        set(BC2_VK_HEADERS "${CMAKE_CURRENT_BINARY_DIR}/bc2_vk_shaders")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${BC2_REFERENCE}/tools/build_xenia_shaders.py"
            "${REXSDK_DIR}/src/graphics/vulkan/bc2" "${BC2_VK_HEADERS}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
    if(NOT EXISTS "${BC2_NGX}/lib/nvsdk_ngx_d.lib" OR NOT EXISTS "${BC2_NGX}/bin/nvngx_dlss.dll"
       OR NOT EXISTS "${BC2_NGX}/include/nvsdk_ngx_helpers_vk.h"
       OR NOT EXISTS "${BC2_NGX}/include/nvsdk_ngx_helpers_dlssg_vk.h"
       OR NOT EXISTS "${BC2_NGX}/include/nvsdk_ngx_helpers_dlssg_d3d.h"
       OR NOT EXISTS "${BC2_NGX}/include/nvsdk_ngx_helpers_d3d.h")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${BC2_REFERENCE}/tools/fetch_dlss.py"
            RESULT_VARIABLE bc2_ngx_result)
        if(NOT bc2_ngx_result EQUAL 0)
            message(WARNING "NVIDIA SDK download failed. Continuing without DLSS.")
            set(BC2_NGX "")
        endif()
    endif()
    if(BC2_NGX)
        # Use the pinned Streamline archive only for the NGX DLSS-G
        # feature DLL for both APIs. ReXGlue owns presentation and needs no interposer.
        set(BC2_FG_DIR "${CMAKE_CURRENT_BINARY_DIR}/bc2_ngx")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fetch_bc2_dlssg.py"
            --to "${BC2_FG_DIR}" RESULT_VARIABLE bc2_fg_result)
        if(NOT bc2_fg_result EQUAL 0)
            message(WARNING "DLSS Frame Generation runtime unavailable. Real frames remain available.")
            set(BC2_FG_DIR "")
        endif()
    endif()
endif()
# ReXGlue 0.15 SDK integration
set(REXSDK_VERSION "" CACHE STRING "Override SDK version")
set(REXSDK_DIR "" CACHE PATH "Path to rexglue-sdk source tree")

if(REXSDK_DIR)
    add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else()
    if(REXSDK_VERSION)
        find_package(rexglue ${REXSDK_VERSION} EXACT REQUIRED CONFIG)
    else()
        find_package(rexglue 0.15.0 REQUIRED CONFIG)
    endif()
endif()

rexglue_project(bfbc2_recomp OUTPUT_DIR generated/default)
if(WIN32 AND TARGET rexgraphics AND BC2_FFX AND BC2_VK_HEADERS)
    # FidelityFX's loader checks _WINDOWS, which clang++ doesn't define
    # automatically. Without it ffxLoadFunctions compiles to an empty body.
    set_property(SOURCE "${REXSDK_DIR}/src/graphics/vulkan/bf_fsr3.cpp"
        TARGET_DIRECTORY rexgraphics APPEND PROPERTY COMPILE_DEFINITIONS _WINDOWS=1)
endif()

if(TARGET bfbc2_recomp_GameDlc)
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_connect_name.cpp)
endif()

# Only the gameplay modules contain the frame timing and soldier aim hooks.
foreach(module IN ITEMS bfbc2_recomp_Game bfbc2_recomp_GameDlc)
    if(TARGET ${module})
        if(WIN32 AND BC2_FFX AND BC2_VK_HEADERS AND REXGLUE_USE_VULKAN
           AND EXISTS "${REXSDK_DIR}/include/rex/ui/bc2_video.h")
            target_compile_definitions(${module} PRIVATE BFBC2_VULKAN_PACING=1)
            if(REXGLUE_USE_D3D12 AND BC2_NGX AND EXISTS "${BC2_NGX}/include/nvsdk_ngx_helpers_dlssg_d3d.h"
               AND EXISTS "${REXSDK_DIR}/src/graphics/d3d12/bc2_temporal.cpp")
                target_compile_definitions(${module} PRIVATE BFBC2_DX_PACING=1)
            endif()
        endif()
        target_sources(${module} PRIVATE
            src/bfbc2_frame_timing.cpp
            src/bfbc2_mouse_look.cpp
        )
    endif()
endforeach()

# Older launcher builds and their CMake caches explicitly select ReGPU.
# Keep its sources available, but exclude it from BC2's ReXGlue build.
set(BFBC2_ENABLE_REGPU OFF)
option(BFBC2_GRAPHICS_PACK "Include legacy ReGPU graphics effects when building ReGPU" OFF)
if(BFBC2_ENABLE_REGPU)
    include(cmake/bfbc2_regpu.cmake)
endif()

add_library(bfbc2_formats STATIC
    src/bfbc2_dbx.cpp
    src/bfbc2_fbrb.cpp
    src/bfbc2_gzip.cpp
    src/bfbc2_mesh_data.cpp
    src/bfbc2_shader_database.cpp
    src/bfbc2_xenon_texture.cpp
)
target_include_directories(bfbc2_formats PUBLIC src)
# miniz comes from the SDK's SDL copy; REXSDK_DIR may point outside the project (the launcher's SDK folder).
if(REXSDK_DIR)
    set(BFBC2_MINIZ_DIR "${REXSDK_DIR}/thirdparty/sdl3/src/video")
else()
    set(BFBC2_MINIZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rexglue-sdk/thirdparty/sdl3/src/video")
endif()
set_source_files_properties(src/bfbc2_gzip.cpp PROPERTIES INCLUDE_DIRECTORIES "${BFBC2_MINIZ_DIR}")

# ReXGlue 0.15 owns the guest GPU. The 0.8-only native renderer,
# survey/capture observers and synthetic gameplay-test hooks require a
# separate port. None are used by the normal guest renderer.
set(BFBC2_RECOMP_SOURCES
    src/bfbc2_frontend_settings.cpp
    src/bfbc2_live_settings.cpp
    src/bfbc2_online.cpp
    src/bfbc2_package_manifest.cpp
    src/bfbc2_regpu_settings.cpp
    src/bfbc2_settings_dialog.cpp
    src/main.cpp
)
if(WIN32)
    list(APPEND BFBC2_RECOMP_SOURCES src/bfbc2_host_diagnostics.cpp)
endif()

if(WIN32)
    add_executable(bfbc2_recomp WIN32 ${BFBC2_RECOMP_SOURCES})
else()
    add_executable(bfbc2_recomp ${BFBC2_RECOMP_SOURCES})
endif()

rexglue_setup_target(bfbc2_recomp)
target_link_libraries(bfbc2_recomp PRIVATE bfbc2_formats)
if(TARGET bfbc2_recomp_GameDlc)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/module_registry.cpp"
         BC2_DLC_LINES REGEX "game[.]xex#[a-fA-F0-9]+")
    string(REGEX MATCH "game[.]xex#[a-fA-F0-9]+" BC2_DLC_VARIANT "${BC2_DLC_LINES}")
    string(REPLACE "game.xex#" "" BC2_DLC_ENTRY "${BC2_DLC_VARIANT}")
    target_compile_definitions(bfbc2_recomp PRIVATE BFBC2_DLC_ENTRY="${BC2_DLC_ENTRY}")
endif()

# The launcher links "game" to the selected disc and keeps extracted DLC
# alongside userdata. Index those packages at install time, never on Play.
set(BFBC2_INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Games/bfbc2" CACHE PATH
    "BC2 installation containing dlc and userdata")
if(WIN32 AND TARGET rexgraphics AND IS_DIRECTORY "${BFBC2_INSTALL_DIR}" AND IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/game/dist/xenon")
    add_executable(bfbc2_dx_index tools/bfbc2_dx_index.cpp)
    set_target_properties(bfbc2_dx_index PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
    target_link_libraries(bfbc2_dx_index PRIVATE bfbc2_formats)
    if(REXSDK_DIR)
        target_include_directories(bfbc2_dx_index PRIVATE "${REXSDK_DIR}/thirdparty/xxHash")
    else()
        target_include_directories(bfbc2_dx_index PRIVATE third_party/rexglue-sdk/thirdparty/xxHash)
    endif()
    add_custom_target(bfbc2_dx_map_index ALL
        COMMAND bfbc2_dx_index "${CMAKE_CURRENT_SOURCE_DIR}/game/dist/xenon"
                "${BFBC2_INSTALL_DIR}/dlc" "${BFBC2_INSTALL_DIR}/userdata/cache/shaders"
        COMMENT "Indexing BC2 campaign, multiplayer and DLC shader pairs for DX12"
        VERBATIM)
endif()

if(TARGET rexgraphics AND BC2_VK_HEADERS AND BC2_FFX)
    if(BC2_NGX)
        target_link_libraries(rexruntime PRIVATE "${BC2_NGX}/lib/nvsdk_ngx_d.lib")
    endif()
    set(bc2_temporal_dlls "")
    foreach(runtime IN ITEMS "${BC2_NGX}/bin/nvngx_dlss.dll"
            "${BC2_FG_DIR}/bin/nvngx_dlssg.dll"
            "${BC2_FFX_FG}/bin/amd_fidelityfx_framegeneration_vk.dll"
            "${BC2_FFX}/bin/amd_fidelityfx_loader_vk.dll" "${BC2_FFX}/bin/amd_fidelityfx_upscaler_vk.dll")
        if(NOT runtime MATCHES "^/bin/" AND EXISTS "${runtime}")
            list(APPEND bc2_temporal_dlls "${runtime}")
        endif()
    endforeach()
    # Retry missing runtime copies even when the executable is up to date.
    if(bc2_temporal_dlls)
        add_custom_target(bfbc2_temporal_runtime
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:bfbc2_recomp>"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${bc2_temporal_dlls} "$<TARGET_FILE_DIR:bfbc2_recomp>"
            VERBATIM)
        add_dependencies(bfbc2_recomp bfbc2_temporal_runtime)
    endif()
endif()

# RecompLauncher reads recomplauncher.json from beside the executable, so every
# build folder (and any release packaged from it) carries the current copy.
add_custom_target(bfbc2_recomplauncher_manifest ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/recomplauncher.json"
        "$<TARGET_FILE_DIR:bfbc2_recomp>/recomplauncher.json"
    COMMENT "Copying recomplauncher.json beside bfbc2_recomp"
    VERBATIM
)
if(WIN32)
    target_link_libraries(bfbc2_recomp PRIVATE dxgi ws2_32 winhttp bcrypt dbghelp)
endif()

if(BFBC2_ENABLE_REGPU)
    target_sources(bfbc2_recomp PRIVATE src/bfbc2_regpu_graphics_system.cpp
        src/bfbc2_regpu_menu.cpp
        src/bfbc2_regpu_boot.cpp
        "${REXSDK_DIR}/thirdparty/imgui/backends/imgui_impl_win32.cpp"
        "${REXSDK_DIR}/thirdparty/imgui/backends/imgui_impl_dx11.cpp")
    target_link_libraries(bfbc2_recomp PRIVATE regpu d3d11 d3dcompiler comctl32 dwmapi imm32 gdi32)
    if(BFBC2_GRAPHICS_PACK)
        target_compile_definitions(bfbc2_recomp PRIVATE BFBC2_GRAPHICS_PACK=1)
        add_custom_command(TARGET bfbc2_recomp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${BFBC2_GRAPHICS_DLLS} "$<TARGET_FILE_DIR:bfbc2_recomp>"
            VERBATIM)
    endif()
    target_compile_definitions(bfbc2_recomp PRIVATE
        BFBC2_HAS_REGPU=1
        BFBC2_REGPU_REVISION="${BFBC2_REGPU_REVISION}"
        BFBC2_REGPU_CACHE_REVISION="${BFBC2_REGPU_CACHE_REVISION}"
    )
    # ReGPU loads d3dcompiler_47.dll from beside the executable first (its
    # REGPU_D3DCOMPILER cache path). Packaging is decided in R10.
    if(BFBC2_REGPU_D3DCOMPILER)
        add_custom_command(TARGET bfbc2_recomp POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${BFBC2_REGPU_D3DCOMPILER}" "$<TARGET_FILE_DIR:bfbc2_recomp>"
        )
    endif()
endif()

if(WIN32)
    add_executable(bfbc2_launcher WIN32
        src/bfbc2_launcher.cpp
        src/bfbc2_launcher_config.cpp
    )
    target_include_directories(bfbc2_launcher PRIVATE src)
    target_link_libraries(bfbc2_launcher PRIVATE
        tomlplusplus
        comctl32
        ole32
        shell32
    )
    target_compile_definitions(bfbc2_launcher PRIVATE UNICODE _UNICODE)
endif()

if(WIN32 AND TARGET xxHash::xxhash)
    target_link_libraries(bfbc2_recomp PRIVATE xxHash::xxhash)
endif()

if(WIN32 AND TARGET rexruntime)
    set_property(TARGET bfbc2_recomp APPEND PROPERTY
        LINK_DEPENDS "$<TARGET_FILE:rexruntime>"
    )
endif()

add_executable(bfbc2_survey_test EXCLUDE_FROM_ALL tests/bfbc2_survey_test.cpp)
target_include_directories(bfbc2_survey_test PRIVATE src)

add_executable(bfbc2_regpu_settings_test EXCLUDE_FROM_ALL
    tests/bfbc2_regpu_settings_test.cpp
    src/bfbc2_regpu_settings.cpp
)
target_include_directories(bfbc2_regpu_settings_test PRIVATE src)

add_executable(bfbc2_measurement_digest_test EXCLUDE_FROM_ALL
    tests/bfbc2_measurement_digest_test.cpp
    src/bfbc2_measurement_digest.cpp
    src/bfbc2_measurement_report.cpp
)
target_include_directories(bfbc2_measurement_digest_test PRIVATE src)
target_link_libraries(bfbc2_measurement_digest_test PRIVATE rex::sdk)
if(WIN32)
    target_sources(bfbc2_measurement_digest_test PRIVATE src/bfbc2_host_diagnostics.cpp)
    target_link_libraries(bfbc2_measurement_digest_test PRIVATE dxgi)
endif()

add_executable(bfbc2_intro_skip_test EXCLUDE_FROM_ALL tests/bfbc2_intro_skip_test.cpp)
target_include_directories(bfbc2_intro_skip_test PRIVATE src)

add_executable(bfbc2_checkpoint_save_gate_test EXCLUDE_FROM_ALL
    tests/bfbc2_checkpoint_save_gate_test.cpp
)
target_include_directories(bfbc2_checkpoint_save_gate_test PRIVATE src)

add_executable(bfbc2_normal_menu_gate_test EXCLUDE_FROM_ALL
    tests/bfbc2_normal_menu_gate_test.cpp
)
target_include_directories(bfbc2_normal_menu_gate_test PRIVATE src)

add_executable(bfbc2_frontend_settings_test EXCLUDE_FROM_ALL
    tests/bfbc2_frontend_settings_test.cpp
    src/bfbc2_frontend_settings.cpp
)
target_include_directories(bfbc2_frontend_settings_test PRIVATE src)
target_link_libraries(bfbc2_frontend_settings_test PRIVATE rex::sdk)

add_executable(bfbc2_native_renderer_test EXCLUDE_FROM_ALL tests/bfbc2_native_renderer_test.cpp)
target_include_directories(bfbc2_native_renderer_test PRIVATE src)

add_executable(bfbc2_scene_snapshot_test EXCLUDE_FROM_ALL
    tests/bfbc2_scene_snapshot_test.cpp
    src/bfbc2_scene_snapshot.cpp
)
target_include_directories(bfbc2_scene_snapshot_test PRIVATE src)

add_executable(bfbc2_xenos_camera_test EXCLUDE_FROM_ALL
    tests/bfbc2_xenos_camera_test.cpp
    src/bfbc2_xenos_camera.cpp
)
target_include_directories(bfbc2_xenos_camera_test PRIVATE src)

add_executable(bfbc2_pass_census_test EXCLUDE_FROM_ALL
    tests/bfbc2_pass_census_test.cpp
    src/bfbc2_pass_census.cpp
)
target_include_directories(bfbc2_pass_census_test PRIVATE src)

add_executable(bfbc2_draw_coverage_test EXCLUDE_FROM_ALL
    tests/bfbc2_draw_coverage_test.cpp
    src/bfbc2_draw_coverage.cpp
)
target_include_directories(bfbc2_draw_coverage_test PRIVATE src)

add_executable(bfbc2_native_content_test EXCLUDE_FROM_ALL
    tests/bfbc2_native_content_test.cpp
    src/bfbc2_native_content.cpp
)
target_link_libraries(bfbc2_native_content_test PRIVATE bfbc2_formats)
target_include_directories(bfbc2_native_content_test PRIVATE src)

add_executable(bfbc2_static_scene_test EXCLUDE_FROM_ALL
    tests/bfbc2_static_scene_test.cpp
    src/bfbc2_static_scene.cpp
)
target_link_libraries(bfbc2_static_scene_test PRIVATE bfbc2_formats)
target_include_directories(bfbc2_static_scene_test PRIVATE src)

add_executable(bfbc2_fbrb_test EXCLUDE_FROM_ALL tests/bfbc2_fbrb_test.cpp)
target_link_libraries(bfbc2_fbrb_test PRIVATE bfbc2_formats)

add_executable(bfbc2_dbx_test EXCLUDE_FROM_ALL tests/bfbc2_dbx_test.cpp)
target_link_libraries(bfbc2_dbx_test PRIVATE bfbc2_formats)

add_executable(bfbc2_mesh_data_test EXCLUDE_FROM_ALL tests/bfbc2_mesh_data_test.cpp)
target_link_libraries(bfbc2_mesh_data_test PRIVATE bfbc2_formats)

add_executable(bfbc2_shader_database_test EXCLUDE_FROM_ALL
    tests/bfbc2_shader_database_test.cpp
)
target_link_libraries(bfbc2_shader_database_test PRIVATE bfbc2_formats)

add_executable(bfbc2_xenon_texture_test EXCLUDE_FROM_ALL tests/bfbc2_xenon_texture_test.cpp)
target_link_libraries(bfbc2_xenon_texture_test PRIVATE bfbc2_formats)

add_executable(bfbc2_guest_memory_test EXCLUDE_FROM_ALL tests/bfbc2_guest_memory_test.cpp)
target_include_directories(bfbc2_guest_memory_test PRIVATE src)

add_executable(bfbc2_synthetic_input_test EXCLUDE_FROM_ALL tests/bfbc2_synthetic_input_test.cpp)
target_link_libraries(bfbc2_synthetic_input_test PRIVATE rex::sdk)
target_include_directories(bfbc2_synthetic_input_test PRIVATE src)

add_executable(bfbc2_mnk_input_test EXCLUDE_FROM_ALL tests/bfbc2_mnk_input_test.cpp)
target_link_libraries(bfbc2_mnk_input_test PRIVATE rex::sdk)

add_executable(bfbc2_launcher_config_test EXCLUDE_FROM_ALL
    tests/bfbc2_launcher_config_test.cpp
    src/bfbc2_launcher_config.cpp
)
target_include_directories(bfbc2_launcher_config_test PRIVATE src)
target_link_libraries(bfbc2_launcher_config_test PRIVATE tomlplusplus)

add_executable(bfbc2_live_settings_test EXCLUDE_FROM_ALL
    tests/bfbc2_live_settings_test.cpp
    src/bfbc2_live_settings.cpp
)
target_include_directories(bfbc2_live_settings_test PRIVATE src)
target_link_libraries(bfbc2_live_settings_test PRIVATE rex::sdk)

add_executable(bfbc2_storage_result_lookup_test EXCLUDE_FROM_ALL
    tests/bfbc2_storage_result_lookup_test.cpp
)
target_include_directories(bfbc2_storage_result_lookup_test PRIVATE src)

add_executable(bfbc2_ppc_fpscr_test EXCLUDE_FROM_ALL tests/bfbc2_ppc_fpscr_test.cpp)
target_link_libraries(bfbc2_ppc_fpscr_test PRIVATE rex::sdk)

add_executable(bfbc2_thread_fpscr_test EXCLUDE_FROM_ALL tests/bfbc2_thread_fpscr_test.cpp)
target_link_libraries(bfbc2_thread_fpscr_test PRIVATE rex::sdk)

add_executable(bfbc2_shared_memory_test EXCLUDE_FROM_ALL tests/bfbc2_shared_memory_test.cpp)
target_link_libraries(bfbc2_shared_memory_test PRIVATE rex::sdk)
if(WIN32)

add_custom_command(TARGET bfbc2_shared_memory_test POST_BUILD
        COMMAND "$<$<BOOL:$<TARGET_RUNTIME_DLLS:bfbc2_shared_memory_test>>:${CMAKE_COMMAND};-E;copy_if_different;$<TARGET_RUNTIME_DLLS:bfbc2_shared_memory_test>;$<TARGET_FILE_DIR:bfbc2_shared_memory_test>>"
        COMMAND_EXPAND_LISTS
    )
endif()

add_executable(bfbc2_readback_policy_test EXCLUDE_FROM_ALL tests/bfbc2_readback_policy_test.cpp)
target_link_libraries(bfbc2_readback_policy_test PRIVATE rex::sdk)

add_executable(bfbc2_texture_override_test EXCLUDE_FROM_ALL tests/bfbc2_texture_override_test.cpp)
target_link_libraries(bfbc2_texture_override_test PRIVATE rex::sdk)
if(WIN32)

add_custom_command(TARGET bfbc2_texture_override_test POST_BUILD
        COMMAND "$<$<BOOL:$<TARGET_RUNTIME_DLLS:bfbc2_texture_override_test>>:${CMAKE_COMMAND};-E;copy_if_different;$<TARGET_RUNTIME_DLLS:bfbc2_texture_override_test>;$<TARGET_FILE_DIR:bfbc2_texture_override_test>>"
        COMMAND_EXPAND_LISTS
    )
endif()

add_executable(bfbc2_texture_invalidation_test EXCLUDE_FROM_ALL tests/bfbc2_texture_invalidation_test.cpp)
target_link_libraries(bfbc2_texture_invalidation_test PRIVATE rex::sdk)
if(TARGET xxHash::xxhash)
    target_link_libraries(bfbc2_texture_invalidation_test PRIVATE xxHash::xxhash)
endif()
if(WIN32)

add_custom_command(TARGET bfbc2_texture_invalidation_test POST_BUILD
        COMMAND "$<$<BOOL:$<TARGET_RUNTIME_DLLS:bfbc2_texture_invalidation_test>>:${CMAKE_COMMAND};-E;copy_if_different;$<TARGET_RUNTIME_DLLS:bfbc2_texture_invalidation_test>;$<TARGET_FILE_DIR:bfbc2_texture_invalidation_test>>"
        COMMAND_EXPAND_LISTS
    )
endif()

if(WIN32)
    add_executable(bfbc2_d3d12_fence_test EXCLUDE_FROM_ALL tests/bfbc2_d3d12_fence_test.cpp)
    target_link_libraries(bfbc2_d3d12_fence_test PRIVATE rex::sdk d3d12 dxgi)

    add_executable(bfbc2_d3d12_texture_override_test EXCLUDE_FROM_ALL tests/bfbc2_d3d12_texture_override_test.cpp)
    target_link_libraries(bfbc2_d3d12_texture_override_test PRIVATE rex::sdk d3d12 dxgi d3dcompiler)

add_custom_command(TARGET bfbc2_d3d12_texture_override_test POST_BUILD
        COMMAND "$<$<BOOL:$<TARGET_RUNTIME_DLLS:bfbc2_d3d12_texture_override_test>>:${CMAKE_COMMAND};-E;copy_if_different;$<TARGET_RUNTIME_DLLS:bfbc2_d3d12_texture_override_test>;$<TARGET_FILE_DIR:bfbc2_d3d12_texture_override_test>>"
        COMMAND_EXPAND_LISTS
    )
endif()


