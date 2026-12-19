
# Keep game-specific implementations outside the SDK. Each driver gets
# private sources and dependencies. Only the narrow call sites are patched.
if(NOT WIN32 OR NOT TARGET rexgpu-xenos-d3d12 AND NOT TARGET rexgpu-xenos-vulkan)
    return()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(BC2_REFERENCE "${CMAKE_CURRENT_SOURCE_DIR}/../bf1943-recomp")
set(BC2_GRAPHICS "${CMAKE_CURRENT_SOURCE_DIR}/src/graphics")
set(BC2_NGX "${BC2_REFERENCE}/thirdparty/dlss")
set(BC2_FG_DIR "${CMAKE_CURRENT_BINARY_DIR}/bc2_ngx")
set(bc2_temporal_dlls "")
if(NOT EXISTS "${BC2_NGX}/lib/nvsdk_ngx_d.lib" OR NOT EXISTS "${BC2_NGX}/bin/nvngx_dlss.dll")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${BC2_REFERENCE}/tools/fetch_dlss.py"
                    --to "${BC2_NGX}" RESULT_VARIABLE bc2_ngx_result)
    if(NOT bc2_ngx_result EQUAL 0)
        message(WARNING "NVIDIA SDK unavailable. Building with DLSS disabled.")
        set(BC2_NGX "")
    endif()
endif()
if(BC2_NGX)
    list(APPEND bc2_temporal_dlls "${BC2_NGX}/bin/nvngx_dlss.dll")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fetch_bc2_dlssg.py"
                    --to "${BC2_FG_DIR}" RESULT_VARIABLE bc2_fg_result)
    if(bc2_fg_result EQUAL 0 AND EXISTS "${BC2_FG_DIR}/bin/nvngx_dlssg.dll")
        list(APPEND bc2_temporal_dlls "${BC2_FG_DIR}/bin/nvngx_dlssg.dll")
    else()
        message(WARNING "DLSS-G unavailable. DLSS can still present real frames.")
    endif()
endif()

function(bc2_driver target api)
    target_include_directories(${target} PRIVATE "${BC2_GRAPHICS}" "${BC2_GRAPHICS}/${api}"
                               "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}")
    if(BC2_NGX)
        target_include_directories(${target} SYSTEM PRIVATE "${BC2_NGX}/include")
        target_link_libraries(${target} PRIVATE "${BC2_NGX}/lib/nvsdk_ngx_d.lib")
    endif()
endfunction()

if(TARGET rexgpu-xenos-d3d12)
    bc2_driver(rexgpu-xenos-d3d12 dx12)
endif()
if(TARGET rexgpu-xenos-d3d12 AND BC2_NGX)
    set(dx_source "${BC2_GRAPHICS}/dx12")
    set(dx_header "${CMAKE_CURRENT_BINARY_DIR}/bc2_dx_shaders.h")
    add_custom_command(OUTPUT "${dx_header}"
        COMMAND "${Python3_EXECUTABLE}" -I "${dx_source}/bc2_compile.py"
            "${dx_source}/bc2_temporal.hlsl" "${dx_header}"
        DEPENDS "${dx_source}/bc2_compile.py" "${dx_source}/bc2_temporal.hlsl"
        COMMENT "Compiling BC2 Direct3D 12 depth, motion and composite shaders"
        VERBATIM)
    add_custom_target(bc2_dx_shaders DEPENDS "${dx_header}")
    add_dependencies(rexgpu-xenos-d3d12 bc2_dx_shaders)
    target_sources(rexgpu-xenos-d3d12 PRIVATE "${dx_source}/bc2_temporal.cpp")
    target_compile_definitions(rexgpu-xenos-d3d12 PRIVATE BC2_DX_NGX=1)
    target_compile_definitions(bfbc2_recomp PRIVATE BC2_DX_NGX=1)
endif()

if(TARGET rexgpu-xenos-vulkan)
    bc2_driver(rexgpu-xenos-vulkan vulkan)
    set(vk_source "${BC2_GRAPHICS}/vulkan")
    set(vk_headers "${CMAKE_CURRENT_BINARY_DIR}/bc2_vk_shaders")
    set(vk_compiler "${BC2_REFERENCE}/tools/build_xenia_shaders.py")
    set(vk_outputs "")
    set(vk_inputs "")
    foreach(name IN ITEMS depth depth_ms scene composite)
        list(APPEND vk_outputs "${vk_headers}/xenia/gpu/shaders/bytecode/vulkan_spirv/bc2_${name}_cs.h")
        list(APPEND vk_inputs "${vk_source}/shaders/xenia/gpu/shaders/bc2_${name}.cs.glsl")
    endforeach()
    add_custom_command(OUTPUT ${vk_outputs}
        COMMAND "${Python3_EXECUTABLE}" -I "${vk_compiler}" "${vk_source}/shaders" "${vk_headers}"
        DEPENDS "${vk_compiler}" ${vk_inputs}
        COMMENT "Compiling BC2 Vulkan shaders to SPIR-V headers"
        VERBATIM)
    add_custom_target(bc2_vk_shaders DEPENDS ${vk_outputs})
    add_dependencies(rexgpu-xenos-vulkan bc2_vk_shaders)
    set(ffx "${BC2_REFERENCE}/thirdparty/fidelityfx")
    set(ffx_fg "${BC2_REFERENCE}/thirdparty/fidelityfx_fg")
    target_sources(rexgpu-xenos-vulkan PRIVATE "${vk_source}/scene_fx.cpp"
        "${vk_source}/bf_dlss.cpp" "${vk_source}/bf_fsr3.cpp" "${vk_source}/bf_fsr3fg.cpp")
    target_include_directories(rexgpu-xenos-vulkan PRIVATE "${vk_headers}")
    target_include_directories(rexgpu-xenos-vulkan SYSTEM PRIVATE "${ffx}/include")
    target_compile_definitions(rexgpu-xenos-vulkan PRIVATE BC2_VK_TEMPORAL=1 _WINDOWS=1)
    target_compile_definitions(bfbc2_recomp PRIVATE BC2_VK_TEMPORAL=1)
    if(BC2_NGX)
        target_compile_definitions(rexgpu-xenos-vulkan PRIVATE BC2_VK_NGX=1)
        target_compile_definitions(bfbc2_recomp PRIVATE BC2_VK_NGX=1)
    endif()
    list(APPEND bc2_temporal_dlls "${ffx}/bin/amd_fidelityfx_loader_vk.dll"
        "${ffx}/bin/amd_fidelityfx_upscaler_vk.dll")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${BC2_REFERENCE}/tools/fetch_fsr3fg.py"
        --to "${ffx_fg}" RESULT_VARIABLE bc2_fsr_fg_result)
    if(bc2_fsr_fg_result EQUAL 0 AND EXISTS "${ffx_fg}/bin/amd_fidelityfx_framegeneration_vk.dll")
        target_include_directories(rexgpu-xenos-vulkan SYSTEM PRIVATE "${ffx_fg}")
        list(APPEND bc2_temporal_dlls "${ffx_fg}/bin/amd_fidelityfx_framegeneration_vk.dll")
    else()
        message(WARNING "FSR 3 frame generation unavailable. Using the ordinary swapchain.")
    endif()
endif()

if(bc2_temporal_dlls)
    add_custom_target(bfbc2_temporal_runtime
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:bfbc2_recomp>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${bc2_temporal_dlls} "$<TARGET_FILE_DIR:bfbc2_recomp>"
        VERBATIM)
    add_dependencies(bfbc2_recomp bfbc2_temporal_runtime)
endif()
