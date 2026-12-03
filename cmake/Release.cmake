cmake_minimum_required(VERSION 3.29)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT DEFINED PICOPE)
    set(PICOPE "${root}/build/release-x64/PicoPE.exe")
endif()
if(NOT EXISTS "${PICOPE}")
    message(FATAL_ERROR "Build the PicoPE target or pass -DPICOPE=<path to PicoPE.exe>.")
endif()

find_package(Git REQUIRED)
execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${root}" rev-parse --verify HEAD
    OUTPUT_VARIABLE commit
    OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY
)

set(args)
if(INCLUDE_EXPERIMENTAL)
    list(APPEND args --experimental)
endif()
if(INCLUDE_LEGACY)
    list(APPEND args --legacy)
endif()
if(INCLUDE_EXTREME)
    list(APPEND args --extreme)
endif()
if(VERIFICATION_REPORT)
    list(APPEND args --verification-report "${VERIFICATION_REPORT}")
endif()
execute_process(
    COMMAND "${PICOPE}" pack-release --source-commit "${commit}" --root "${root}" ${args}
    COMMAND_ERROR_IS_FATAL ANY
)
