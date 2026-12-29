cmake_minimum_required(VERSION 3.29)
project(BFBC2Remastered LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(src "${CMAKE_CURRENT_SOURCE_DIR}/../../BFBC2-recomp/src")
set(BC2_STARTER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../icon.ico")

set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/bfbc2_starter.rc" PROPERTY OBJECT_DEPENDS "${BC2_STARTER_ICON}")
configure_file("${src}/bfbc2_starter.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/bfbc2_starter.rc" @ONLY)
add_executable(bfbc2_starter WIN32
    "${src}/bfbc2_starter.cpp"
    "${src}/bfbc2_fbrb.cpp"
    "${src}/bfbc2_gzip.cpp"
    "${src}/bfbc2_form.cpp"
    "${src}/bfbc2_menu_stage.cpp"
    "${_bc2_imgui}/imgui.cpp"
    "${_bc2_imgui}/imgui_draw.cpp"
    "${_bc2_imgui}/imgui_tables.cpp"
    "${_bc2_imgui}/imgui_widgets.cpp"
    "${_bc2_imgui}/backends/imgui_impl_win32.cpp"
    "${_bc2_imgui}/backends/imgui_impl_dx11.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/bfbc2_starter.rc"
)
target_include_directories(bfbc2_starter PRIVATE "${src}" "${_bc2_imgui}" "${_bc2_imgui}/backends")
# Keep the standalone build independent of the game's SDK checkout.
target_include_directories(bfbc2_starter PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(bfbc2_starter PRIVATE UNICODE _UNICODE NDEBUG)
target_link_libraries(bfbc2_starter PRIVATE d3d11 d3dcompiler dxgi dwmapi gdi32 ole32 shell32 user32 uuid)
set_target_properties(bfbc2_starter PROPERTIES
    OUTPUT_NAME BFBC2Remastered
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/starter"
    MSVC_RUNTIME_LIBRARY MultiThreaded
)
