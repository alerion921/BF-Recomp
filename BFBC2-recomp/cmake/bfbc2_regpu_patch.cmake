# Applies BFBC2's ReGPU patches to the fetched checkout (cmake -P script).
#
# Run as ReGPU's FetchContent PATCH_COMMAND, in the checkout under
# <build>/_deps/regpu-src. The checkout belongs to the build, so tracked and
# untracked patch outputs are removed first: the step can then run again,
# after a patch is added or changed, without applying anything twice.
#
#   -DGIT_EXECUTABLE=<git> -DPATCHES=<patch|patch...> -DSTAMP=<hash>
# STAMP is unused here; it is on the command line so that CMake reruns the
# step when a patch changes.

if(NOT GIT_EXECUTABLE)
    message(FATAL_ERROR "bfbc2_regpu_patch.cmake: GIT_EXECUTABLE is not set.")
endif()

execute_process(COMMAND "${GIT_EXECUTABLE}" reset --hard --quiet
    RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Resetting the ReGPU checkout failed.")
endif()
execute_process(COMMAND "${GIT_EXECUTABLE}" clean -fd --quiet
    RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Cleaning the ReGPU checkout failed.")
endif()

string(REPLACE "|" ";" _patches "${PATCHES}")
foreach(_patch IN LISTS _patches)
    message(STATUS "Applying ${_patch}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${_patch}"
        RESULT_VARIABLE _result)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "Applying ${_patch} to ReGPU failed.")
    endif()
endforeach()
