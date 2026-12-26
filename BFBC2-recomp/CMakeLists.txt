# bfbc2_recomp - ReXGlue Recompiled Project
#
# ReXGlue 0.15 loads the generated module registry through rexglue_project.

cmake_minimum_required(VERSION 3.25)
project(bfbc2_recomp LANGUAGES CXX)

# The linker map of every module (the functions' addresses): bfbc2_profile names samples as module+offset, the
# maps give their functions (no PDBs are written).
if(WIN32)
    add_link_options("LINKER:/MAP")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    add_compile_options(-msse4.1)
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
if(WIN32)
    add_subdirectory(third_party/native_x_renderer)
endif()
# Which multiplayer program the launcher's DLC support step translated (game.xex#<entry point>):
# Multiplayer Update 3's game.xex (83200e28) or Title Update 6's game_03.xex (83201ac8).
set(BC2_DLC_ENTRY "")
if(TARGET bfbc2_recomp_GameDlc)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/module_registry.cpp"
         BC2_DLC_LINES REGEX "game[.]xex#[a-fA-F0-9]+")
    string(REGEX MATCH "game[.]xex#[a-fA-F0-9]+" BC2_DLC_VARIANT "${BC2_DLC_LINES}")
    string(REPLACE "game.xex#" "" BC2_DLC_ENTRY "${BC2_DLC_VARIANT}")
    string(TOLOWER "${BC2_DLC_ENTRY}" BC2_DLC_ENTRY)
endif()
# The DLC program's functions that the C++ names, per program.
if(BC2_DLC_ENTRY STREQUAL "83201ac8")
    set(BC2_DLC_SET_EFFECT_TRANSFORM 82C720A0)
    set(BC2_DLC_DRAW_SUBMIT 82F125C8)
else()
    set(BC2_DLC_SET_EFFECT_TRANSFORM 82C71B28)
    set(BC2_DLC_DRAW_SUBMIT 82F118B8)
endif()

if(TARGET bfbc2_recomp_GameDlc)
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_connect_name.cpp)
endif()
# PS Restored's plugin: its patches of Title Update 6's game_03.xex (config/dlc/83201ac8.toml), and
# the plugin itself when the launcher's DLC support step added it (game/plugins/PsRestored.xex).
if(TARGET bfbc2_recomp_GameDlc AND BC2_DLC_ENTRY STREQUAL "83201ac8")
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_psrestored_hooks.cpp)
    # Particles stepped with the ticks (BF1943 Reborn's bf_effects_tick): Title Update 6's addresses.
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_effects_tick.cpp)
    # Blood on hits: the game's own effects, redder and larger or none.
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_blood.cpp)
    # The search for the next job, which the game asks for all the time.
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_job_scan.cpp)
    target_compile_definitions(bfbc2_recomp_GameDlc PRIVATE BFBC2_TU6_EFFECTS=1)
    # The game's menus with the keyboard and mouse, and what the PC menus read of them.
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_game_ui.cpp src/bfbc2_game_pages.cpp src/bfbc2_game_hud.cpp)
    # The game's own server for hosted matches, and as a program of its own (--bfbc2.server=true).
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_server.cpp)
    # Computer players in those matches; how they find their way is Project Phoenix' (third_party/phoenix).
    enable_language(C)
    add_library(bfbc2_walking STATIC third_party/phoenix/nav.c)
    set_target_properties(bfbc2_walking PROPERTIES C_STANDARD 11)
    target_compile_options(bfbc2_walking PRIVATE -w)
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_bots.cpp)
    target_link_libraries(bfbc2_recomp_GameDlc PRIVATE bfbc2_walking)
    # A player's own server at 60 steps a second.
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_tick_rate.cpp)
    # Ranks and unlocks from the points of hosted matches (host only).
    target_sources(bfbc2_recomp_GameDlc PRIVATE src/bfbc2_progression.cpp)
endif()

# Only the gameplay modules contain the frame timing and soldier aim hooks.
foreach(module IN ITEMS bfbc2_recomp_Game bfbc2_recomp_GameDlc)
    if(TARGET ${module})
        target_sources(${module} PRIVATE
            src/bfbc2_frame_timing.cpp
            src/bfbc2_mouse_look.cpp
            src/bfbc2_smooth_view.cpp
            src/bfbc2_smooth_objects.cpp
            src/bfbc2_ui_clock.cpp
            src/bfbc2_effect_frames.cpp
            src/bfbc2_fov.cpp
            src/bfbc2_camera_shake.cpp
            src/bfbc2_vehicle_input.cpp
            src/bfbc2_weather.cpp
            src/bfbc2_precipitation.cpp
        )
    endif()
endforeach()
# The function that places an effect (bfbc2_smooth_objects.cpp), in each module.
if(TARGET bfbc2_recomp_Game)
    target_compile_definitions(bfbc2_recomp_Game PRIVATE BFBC2_SET_EFFECT_TRANSFORM=82CCF4F0)
endif()
if(TARGET bfbc2_recomp_GameDlc)
    target_compile_definitions(bfbc2_recomp_GameDlc PRIVATE BFBC2_SET_EFFECT_TRANSFORM=${BC2_DLC_SET_EFFECT_TRANSFORM})
endif()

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
    src/bfbc2_bink.cpp
    src/bfbc2_crosshair.cpp
    src/bfbc2_form.cpp
    src/bfbc2_fps_view.cpp
    src/bfbc2_frontend_settings.cpp
    src/bfbc2_game_font.cpp
    src/bfbc2_game_images.cpp
    src/bfbc2_level_movie.cpp
    src/bfbc2_game_text.cpp
    src/bfbc2_host.cpp
    src/bfbc2_armory.cpp
    src/bfbc2_hud_view.cpp
    src/bfbc2_icon_atlas.cpp
    src/bfbc2_compass.cpp
    src/bfbc2_icons.cpp
    src/bfbc2_install.cpp
    src/bfbc2_standard_settings.cpp
    src/bfbc2_keybinds.cpp
    src/bfbc2_live_settings.cpp
    src/bfbc2_net_list.cpp
    src/bfbc2_news.cpp
    src/bfbc2_online.cpp
    src/bfbc2_map_packs.cpp
    src/bfbc2_menu_stage.cpp
    src/bfbc2_options_screen.cpp
    src/bfbc2_page_view.cpp
    src/bfbc2_package_manifest.cpp
    src/bfbc2_pc_pages.cpp
    src/bfbc2_pc_text.cpp
    src/bfbc2_pc_ui.cpp
    src/bfbc2_regpu_settings.cpp
    src/bfbc2_sharp_text.cpp
    src/bfbc2_sight_atlas.cpp
    src/bfbc2_profiler.cpp
    src/bfbc2_settings_dialog.cpp
    src/bfbc2_shader_archives.cpp
    src/bfbc2_start_menu.cpp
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
if(WIN32)
    # The icon (made from BFBC2.png). SDL gives the window the program's first icon.
    configure_file(src/bfbc2.rc.in "${CMAKE_CURRENT_BINARY_DIR}/bfbc2.rc" @ONLY)
    target_sources(bfbc2_recomp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/bfbc2.rc")
    target_link_libraries(bfbc2_recomp PRIVATE windowscodecs ole32)
endif()

# The game's files' page (bfbc2_install.cpp) tells by these whether a player's programs are the ones that this build was
# made from: the section digests that the translated code has with it.
foreach(_bc2_program IN ITEMS default game splash gamedlc psrestored)
    set(_bc2_init "${CMAKE_CURRENT_SOURCE_DIR}/generated/${_bc2_program}/bfbc2_recomp_init.cpp")
    if(NOT EXISTS "${_bc2_init}")
        continue()
    endif()
    file(STRINGS "${_bc2_init}" _bc2_digest REGEX "section_digest = " LIMIT_COUNT 1)
    string(REGEX MATCHALL "0x[0-9A-Fa-f][0-9A-Fa-f]" _bc2_digest "${_bc2_digest}")
    list(JOIN _bc2_digest "" _bc2_digest)
    string(REPLACE "0x" "" _bc2_digest "${_bc2_digest}")
    string(TOUPPER "${_bc2_digest}" _bc2_digest)
    string(TOUPPER "${_bc2_program}" _bc2_name)
    if(_bc2_name STREQUAL "GAMEDLC")
        set(_bc2_name "DLC")
    elseif(_bc2_name STREQUAL "PSRESTORED")
        set(_bc2_name "PLUGIN")
    endif()
    set_property(SOURCE src/bfbc2_install.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "BFBC2_DIGEST_${_bc2_name}=\"${_bc2_digest}\"")
endforeach()
if(TARGET native_x_renderer)
    target_sources(bfbc2_recomp PRIVATE src/native_x_renderer_bfbc2.cpp)
    set_source_files_properties(src/native_x_renderer_bfbc2.cpp PROPERTIES OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/454108A8.pipelines.list")
    target_compile_definitions(bfbc2_recomp PRIVATE BFBC2_HAS_NATIVE_X_RENDERER=1)
    target_link_libraries(bfbc2_recomp PRIVATE native_x_renderer)
    if(TARGET bfbc2_recomp_Game)
        target_sources(bfbc2_recomp_Game PRIVATE
            src/native_x_renderer_bfbc2_hooks.cpp
            src/native_x_renderer_bfbc2_engine.cpp
        )
        target_include_directories(bfbc2_recomp_Game PRIVATE src)
        target_compile_definitions(bfbc2_recomp_Game PRIVATE BFBC2_HAS_NATIVE_X_RENDERER=1)
    endif()
    foreach(_bc2_module IN ITEMS bfbc2_recomp_Game bfbc2_recomp_GameDlc bfbc2_recomp_Splash)
        if(TARGET ${_bc2_module})
            target_link_libraries(${_bc2_module} PRIVATE native_x_renderer)
        endif()
    endforeach()
    if(TARGET bfbc2_recomp_GameDlc)
        target_sources(bfbc2_recomp_GameDlc PRIVATE
            src/native_x_renderer_bfbc2_dlc_hooks.cpp
            src/native_x_renderer_bfbc2_dlc_engine.cpp
        )
        target_compile_definitions(bfbc2_recomp_GameDlc PRIVATE BFBC2_DLC_DRAW_SUBMIT=${BC2_DLC_DRAW_SUBMIT})
    endif()
    if(TARGET bfbc2_recomp_Splash)
        target_sources(bfbc2_recomp_Splash PRIVATE src/native_x_renderer_bfbc2_splash_hooks.cpp)
    endif()
    native_x_renderer_copy_runtime(bfbc2_recomp)
    add_custom_command(TARGET bfbc2_recomp POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:native_x_renderer>" "$<TARGET_FILE_DIR:bfbc2_recomp>"
        COMMENT "Copying native_x_renderer.dll beside bfbc2_recomp"
        VERBATIM
    )
endif()
if(TARGET bfbc2_recomp_GameDlc)
    target_compile_definitions(bfbc2_recomp PRIVATE BFBC2_DLC_ENTRY="${BC2_DLC_ENTRY}")
endif()
# The main program loads PS Restored's plugin only when this build translated it.
if(TARGET bfbc2_recomp_PsRestored)
    target_compile_definitions(bfbc2_recomp PRIVATE BFBC2_HAS_PSRESTORED=1)
    # The plugin's own hooks: instructions the runtime does not implement (config/plugins/psrestored.toml).
    target_sources(bfbc2_recomp_PsRestored PRIVATE src/bfbc2_psrestored_plugin.cpp)
endif()

# The launcher links "game" to the selected disc and keeps extracted DLC
# alongside userdata. Index those packages at install time, never on Play.
set(BFBC2_INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Games/bfbc2" CACHE PATH
    "BC2 installation containing dlc and userdata")
if(WIN32 AND TARGET rexgpu-xenos-d3d12 AND IS_DIRECTORY "${BFBC2_INSTALL_DIR}" AND IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/game/dist/xenon")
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

include(cmake/bc2_graphics.cmake)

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
    target_link_libraries(bfbc2_recomp PRIVATE dxgi ws2_32 winhttp bcrypt dbghelp gdi32 user32 winmm ole32 shell32 uuid)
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

    # starter/BFBC2Remastered.exe: what others get in place of the game (src/bfbc2_starter.cpp, Make-Release.bat). Nothing
    # that is generated from the game's programs may be linked into it. It runs on its own: a static C++ runtime.
    set(_bc2_imgui "${REXSDK_DIR}/thirdparty/imgui")
    if(EXISTS "${_bc2_imgui}/backends/imgui_impl_dx11.cpp")
        set(BC2_STARTER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/bfbc2.ico")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../Launcher/icon.ico")
            set(BC2_STARTER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../Launcher/icon.ico")
        endif()
        configure_file(src/bfbc2_starter.rc.in "${CMAKE_CURRENT_BINARY_DIR}/bfbc2_starter.rc" @ONLY)
        add_executable(bfbc2_starter WIN32
            src/bfbc2_starter.cpp
            src/bfbc2_form.cpp
            src/bfbc2_menu_stage.cpp
            "${_bc2_imgui}/imgui.cpp"
            "${_bc2_imgui}/imgui_draw.cpp"
            "${_bc2_imgui}/imgui_tables.cpp"
            "${_bc2_imgui}/imgui_widgets.cpp"
            "${_bc2_imgui}/backends/imgui_impl_win32.cpp"
            "${_bc2_imgui}/backends/imgui_impl_dx11.cpp"
            "${CMAKE_CURRENT_BINARY_DIR}/bfbc2_starter.rc"
        )
        target_include_directories(bfbc2_starter PRIVATE src "${_bc2_imgui}" "${_bc2_imgui}/backends")
        target_compile_definitions(bfbc2_starter PRIVATE UNICODE _UNICODE NDEBUG)
        target_link_libraries(bfbc2_starter PRIVATE d3d11 d3dcompiler dxgi dwmapi gdi32 ole32 shell32 user32 uuid)
        set_target_properties(bfbc2_starter PROPERTIES
            OUTPUT_NAME BFBC2Remastered
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/starter"
            MSVC_RUNTIME_LIBRARY MultiThreaded
        )
    endif()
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


