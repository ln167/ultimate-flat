# Generate build_info.cpp from build_info.cpp.in
# Only changes when git hash or build type changes — avoids unnecessary rebuilds.

execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)

if(NOT GIT_HASH)
    set(GIT_HASH "unknown")
endif()

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/build_info.cpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/build_info.cpp
    @ONLY
)
