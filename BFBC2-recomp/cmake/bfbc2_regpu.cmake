# Experimental ReGPU graphics system (docs/Implementation/ReGPUPlan.md).
#
# Included only when BFBC2_ENABLE_REGPU is ON. With the option off nothing in
# this file runs, so normal builds never fetch, compile, or link ReGPU.

if(NOT WIN32
        OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64"
        OR CMAKE_CXX_FLAGS MATCHES "armv8"
        OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR
        "BFBC2_ENABLE_REGPU is supported only on Windows AMD64 with Clang "
        "(win-amd64-* presets). Reconfigure with -DBFBC2_ENABLE_REGPU=OFF.")
endif()

# Pinned standalone ReGPU (MIT). Do not replace with a title-vendored fork.
set(BFBC2_REGPU_REPOSITORY "https://github.com/zer0ducksgiven/ReGPU.git")
set(BFBC2_REGPU_REVISION "3fc857614b9d4db7f5e6e83bb03ce875f95e8b69")

# AMD FidelityFX SDK v2.4.0 (MIT). ReGPU needs only its FSR 1 shader headers,
# even with upscaling off, so only those folders and the license are checked out.
set(BFBC2_FIDELITYFX_REPOSITORY
    "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git")
set(BFBC2_FIDELITYFX_REVISION "7539ae8b6568ad29ed78a753404351daf3b5cca7")

# ReGPU's FSR 1 shader step runs "py -3" and calls fxc by name, at build time.
find_program(BFBC2_PY_LAUNCHER py)
if(NOT BFBC2_PY_LAUNCHER)
    message(FATAL_ERROR
        "BFBC2_ENABLE_REGPU needs the Windows Python launcher (py -3) on PATH.")
endif()
execute_process(COMMAND "${BFBC2_PY_LAUNCHER}" -3 --version
    RESULT_VARIABLE _bfbc2_py_result OUTPUT_QUIET ERROR_QUIET)
if(NOT _bfbc2_py_result EQUAL 0)
    message(FATAL_ERROR "\"py -3\" failed; install Python 3 for the py launcher.")
endif()

# Search PATH only: the build step inherits the build environment, not CMake's
# search hints, so an fxc found elsewhere would not help it.
find_program(BFBC2_REGPU_FXC fxc NO_CACHE
    NO_CMAKE_PATH NO_CMAKE_ENVIRONMENT_PATH NO_CMAKE_SYSTEM_PATH)
if(NOT BFBC2_REGPU_FXC)
    file(GLOB _bfbc2_fxc_candidates
        "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/*/x64/fxc.exe")
    list(SORT _bfbc2_fxc_candidates COMPARE NATURAL ORDER DESCENDING)
    list(GET _bfbc2_fxc_candidates 0 _bfbc2_fxc_hint)
    if(_bfbc2_fxc_hint)
        get_filename_component(_bfbc2_fxc_hint "${_bfbc2_fxc_hint}" DIRECTORY)
        file(TO_NATIVE_PATH "${_bfbc2_fxc_hint}" _bfbc2_fxc_hint)
        set(_bfbc2_fxc_hint "\nFound one in ${_bfbc2_fxc_hint}; add it to PATH.")
    endif()
    message(FATAL_ERROR
        "BFBC2_ENABLE_REGPU needs fxc.exe (Windows SDK) on PATH for configure "
        "and build.${_bfbc2_fxc_hint}")
endif()

# Microsoft's redistributable shader compiler, copied beside bfbc2_recomp.exe
# (ReGPU loads it from there before the system copy).
find_file(BFBC2_REGPU_D3DCOMPILER d3dcompiler_47.dll
    PATHS "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Redist/D3D/x64"
    NO_DEFAULT_PATH)
if(NOT BFBC2_REGPU_D3DCOMPILER)
    message(WARNING
        "No Windows SDK Redist/D3D/x64/d3dcompiler_47.dll; ReGPU falls back to the "
        "system copy. Set BFBC2_REGPU_D3DCOMPILER to the DLL to copy it.")
endif()

find_package(Git REQUIRED)

set(BFBC2_REGPU_FFX "" CACHE PATH
    "Existing FidelityFX SDK Kits/FidelityFX folder; empty fetches the pinned revision")
if(BFBC2_REGPU_FFX)
    set(_bfbc2_ffx_kit "${BFBC2_REGPU_FFX}")
else()
    set(_bfbc2_ffx_root "${CMAKE_BINARY_DIR}/_deps/fidelityfx-src")
    set(_bfbc2_ffx_kit "${_bfbc2_ffx_root}/Kits/FidelityFX")
    set(_bfbc2_ffx_head "")
    if(EXISTS "${_bfbc2_ffx_root}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
            WORKING_DIRECTORY "${_bfbc2_ffx_root}"
            OUTPUT_VARIABLE _bfbc2_ffx_head OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()
    if(NOT _bfbc2_ffx_head STREQUAL BFBC2_FIDELITYFX_REVISION)
        message(STATUS "Fetching FidelityFX SDK ${BFBC2_FIDELITYFX_REVISION} (FSR 1 headers)")
        file(REMOVE_RECURSE "${_bfbc2_ffx_root}")
        function(_bfbc2_ffx_git)
            execute_process(COMMAND "${GIT_EXECUTABLE}" ${ARGN}
                RESULT_VARIABLE _result)
            if(NOT _result EQUAL 0)
                file(REMOVE_RECURSE "${_bfbc2_ffx_root}")
                message(FATAL_ERROR "Fetching the FidelityFX SDK failed (git ${ARGN}).")
            endif()
        endfunction()
        _bfbc2_ffx_git(clone --quiet --filter=blob:none --no-checkout --sparse
            "${BFBC2_FIDELITYFX_REPOSITORY}" "${_bfbc2_ffx_root}")
        _bfbc2_ffx_git(-C "${_bfbc2_ffx_root}" sparse-checkout set --no-cone
            /Kits/FidelityFX/api/internal/gpu/
            /Kits/FidelityFX/upscalers/fsr3/include/gpu/fsr1/
            /Kits/FidelityFX/docs/license.md)
        _bfbc2_ffx_git(-C "${_bfbc2_ffx_root}" -c advice.detachedHead=false
            checkout --quiet "${BFBC2_FIDELITYFX_REVISION}")
    endif()
endif()
if(NOT EXISTS "${_bfbc2_ffx_kit}/upscalers/fsr3/include/gpu/fsr1/ffx_fsr1.h")
    message(FATAL_ERROR "No FSR 1 headers under ${_bfbc2_ffx_kit}.")
endif()

# BFBC2's changes to the pinned ReGPU, applied in name order to the fetched
# checkout by bfbc2_regpu_patch.cmake. Each one is recorded in the plan.
file(GLOB _bfbc2_regpu_patches CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/patches/regpu-*.patch")
list(SORT _bfbc2_regpu_patches)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_bfbc2_regpu_patches})
set(_bfbc2_regpu_patch_stamp "")
set(_bfbc2_regpu_cache_patch_stamp "")
set(_bfbc2_regpu_cache_neutral_patches
    "regpu-zz-shader-cache-optimization.patch"
    "regpu-zzz-stop-lifecycle.patch"
    "regpu-zzzz-resolve-fetch-layout.patch")
foreach(_patch IN LISTS _bfbc2_regpu_patches)
    file(SHA256 "${_patch}" _hash)
    string(APPEND _bfbc2_regpu_patch_stamp "${_hash}")
    get_filename_component(_patch_name "${_patch}" NAME)
    # Storage, lifecycle, and resolved-texture selection patches do not change
    # translated shaders or pipeline compatibility, so preserve the preceding
    # cache namespace.
    if(NOT _patch_name IN_LIST _bfbc2_regpu_cache_neutral_patches)
        string(APPEND _bfbc2_regpu_cache_patch_stamp "${_hash}")
    endif()
endforeach()
string(SHA256 _bfbc2_regpu_patch_stamp "${_bfbc2_regpu_patch_stamp}")
string(SHA256 _bfbc2_regpu_cache_patch_stamp "${_bfbc2_regpu_cache_patch_stamp}")
string(SUBSTRING "${_bfbc2_regpu_cache_patch_stamp}" 0 12 _bfbc2_regpu_patch_id)
set(BFBC2_REGPU_CACHE_REVISION
    "${BFBC2_REGPU_REVISION}-${_bfbc2_regpu_patch_id}")
string(REPLACE ";" "|" _bfbc2_regpu_patch_list "${_bfbc2_regpu_patches}")

include(FetchContent)
FetchContent_Declare(regpu
    GIT_REPOSITORY "${BFBC2_REGPU_REPOSITORY}"
    GIT_TAG "${BFBC2_REGPU_REVISION}"
    PATCH_COMMAND "${CMAKE_COMMAND}"
        "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
        "-DPATCHES=${_bfbc2_regpu_patch_list}"
        "-DSTAMP=${_bfbc2_regpu_patch_stamp}"
        -P "${CMAKE_CURRENT_LIST_DIR}/bfbc2_regpu_patch.cmake"
)

# ReGPU reads these before declaring its own cache entries (CMP0077, CMP0126).
set(REGPU_GUEST_ABI rexglue)
set(REGPU_REXGLUE_DIR "${REXSDK_DIR}")
set(REGPU_FFX "${_bfbc2_ffx_kit}")
set(REGPU_FSR3 OFF)
set(REGPU_DLSS OFF)
FetchContent_MakeAvailable(regpu)

# Headers the pinned SDK lacks under the paths ReGPU expects.
if(NOT EXISTS "${REXSDK_DIR}/include/rex/ppc/func.h")
    target_include_directories(regpu PRIVATE "${CMAKE_CURRENT_LIST_DIR}/regpu_compat")
endif()

message(STATUS "ReGPU ${BFBC2_REGPU_REVISION} enabled (experimental, D3D12 only)")
