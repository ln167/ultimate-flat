cmake_minimum_required(VERSION 3.21)
project(UltimateEngine VERSION 0.1.0 LANGUAGES CXX)

# ============================================================================
# Project-Wide Compiler Settings (INTERFACE Libraries)
# ============================================================================

# --- Common Options ---
add_library(engine_options INTERFACE)

target_compile_features(engine_options INTERFACE cxx_std_23)

target_compile_options(engine_options INTERFACE
    # MSVC
    $<$<CXX_COMPILER_ID:MSVC>:
        /utf-8
        /permissive-
    >
    # GCC/Clang
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:
        -finput-charset=UTF-8
        -fexec-charset=UTF-8
    >
)

# --- Warnings ---
add_library(engine_warnings INTERFACE)

target_compile_options(engine_warnings INTERFACE
    # MSVC warnings
    $<$<CXX_COMPILER_ID:MSVC>:
        /W4
        /w14640  # thread-unsafe static init
        /w14242  # narrowing conversion
        /w14254  # narrowing operator conversion
        /w14263  # member function hides base virtual
        /w14265  # class has virtual functions but no virtual destructor
        /w14287  # unsigned/negative constant mismatch
        /w14296  # expression always false
        /w14311  # pointer truncation
        /w14826  # signed/unsigned conversion
    >
    # GCC/Clang warnings
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:
        -Wall
        -Wextra
        -Wshadow
        -Wnon-virtual-dtor
        -Wold-style-cast
        -Wcast-align
        -Wunused
        -Woverloaded-virtual
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        -Wdouble-promotion
    >
)

# Use ccache if available
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "" FORCE)

# --- Release Optimizations ---
add_library(engine_optimizations INTERFACE)

target_compile_options(engine_optimizations INTERFACE
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:
        /O2
        /fp:fast
    >
    $<$<AND:$<NOT:$<CXX_COMPILER_ID:MSVC>>,$<CONFIG:Release>>:
        -O3
        -ffast-math
    >
)

target_link_options(engine_optimizations INTERFACE
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:/OPT:REF /OPT:ICF>
    $<$<AND:$<NOT:$<CXX_COMPILER_ID:MSVC>>,$<PLATFORM_ID:Linux>,$<CONFIG:Release>>:-Wl,--gc-sections>
)

# Link-Time Optimization
option(ENABLE_LTO "Enable Link-Time Optimization" ON)
if(ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
    if(ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
        message(STATUS "LTO enabled for Release builds")
    endif()
endif()

# --- Debug Features ---
add_library(engine_debug INTERFACE)

option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
if(ENABLE_ASAN)
    target_compile_options(engine_debug INTERFACE
        $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Debug>>:/fsanitize=address>
        $<$<AND:$<NOT:$<CXX_COMPILER_ID:MSVC>>,$<CONFIG:Debug>>:
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        >
    )
    target_link_options(engine_debug INTERFACE
        $<$<AND:$<NOT:$<CXX_COMPILER_ID:MSVC>>,$<CONFIG:Debug>>:-fsanitize=address,undefined>
    )
endif()

# ============================================================================
# Third-Party Libraries (Engine Dependencies)
# ============================================================================

include(FetchContent)

# {fmt} - Fast formatting (foundation for spdlog)
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG 10.2.1
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(fmt)

# spdlog - Structured logging (used via LOG_* macros in log.h)
FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.13.0
    GIT_SHALLOW TRUE
)
set(SPDLOG_FMT_EXTERNAL ON CACHE BOOL "Use external fmt library" FORCE)
FetchContent_MakeAvailable(spdlog)

# Google Highway - Portable SIMD
FetchContent_Declare(
    highway
    GIT_REPOSITORY https://github.com/google/highway.git
    GIT_TAG 1.2.0
    GIT_SHALLOW TRUE
)
set(HWY_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_CONTRIB OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(highway)

# Realtime Math (RTM) - SIMD math library
FetchContent_Declare(
    rtm
    GIT_REPOSITORY https://github.com/nfrechette/rtm.git
    GIT_TAG v2.3.0
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(rtm)
if(NOT rtm_POPULATED)
    FetchContent_Populate(rtm)
    add_library(rtm INTERFACE)
    target_include_directories(rtm INTERFACE ${rtm_SOURCE_DIR}/includes)
    add_library(rtm::rtm ALIAS rtm)
endif()

# Google Benchmark
option(ENABLE_BENCHMARKS "Build benchmarks" ON)
if(ENABLE_BENCHMARKS)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG v1.9.4
    )
    FetchContent_MakeAvailable(benchmark)
endif()

# doctest - Unit Testing
option(ENABLE_TESTS "Build unit tests" OFF)
if(ENABLE_TESTS)
    FetchContent_Declare(
        doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG v2.4.11
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(doctest)
    enable_testing()
endif()

# ============================================================================
# RDTSC Profiler Library
# ============================================================================

option(ENABLE_PROFILING "Enable RDTSC cycle-accurate profiling" ON)

add_library(profiler STATIC
    src/profiler.cpp
    src/profiler.h
)

target_include_directories(profiler PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(ENABLE_PROFILING)
    target_compile_definitions(profiler PUBLIC ENABLE_PROFILING=1)
else()
    target_compile_definitions(profiler PUBLIC ENABLE_PROFILING=0)
endif()

target_link_libraries(profiler PRIVATE
    engine_options
    engine_warnings
    $<$<CONFIG:Release>:engine_optimizations>
)

# ============================================================================
# Build Info (git hash, build type)
# ============================================================================

include(cmake/build_info.cmake)

# ============================================================================
# Engine Core Library
# ============================================================================
# Bundles all reusable engine code: jobs, math, logging, data structures,
# assert macros, test report framework, build info.
# Games link engine_core to get everything.

add_library(engine_core STATIC
    src/jobs.cpp
    src/test_report.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/build_info.cpp
)

target_include_directories(engine_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(engine_core PUBLIC
    engine_options
    engine_warnings
    $<$<CONFIG:Release>:engine_optimizations>
    $<$<CONFIG:Debug>:engine_debug>
    profiler
    spdlog::spdlog
    fmt::fmt
)

# NOMINMAX on Windows to prevent min/max macro conflicts
# _CRT_SECURE_NO_WARNINGS to allow portable fopen/gmtime
target_compile_definitions(engine_core PUBLIC
    $<$<CXX_COMPILER_ID:MSVC>:NOMINMAX _CRT_SECURE_NO_WARNINGS>
)

# ============================================================================
# Subdirectories
# ============================================================================

if(ENABLE_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

# Only build examples when engine is the top-level project
option(ENABLE_ENGINE_EXAMPLES "Build engine examples" OFF)
if(ENABLE_ENGINE_EXAMPLES OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_subdirectory(examples)
endif()

if(ENABLE_TESTS)
    add_subdirectory(tests)
endif()

# ============================================================================
# Export Targets for Consumers
# ============================================================================

# When used as subtree: add_subdirectory(engine)
# Then: target_link_libraries(game PRIVATE engine_core)
# engine_core transitively provides: profiler, math, jobs, pool, queue, logging, fmt, spdlog

message(STATUS "")
message(STATUS "=== Ultimate Engine v${PROJECT_VERSION} ===")
message(STATUS "  Profiler: ${ENABLE_PROFILING}")
message(STATUS "  Benchmarks: ${ENABLE_BENCHMARKS}")
message(STATUS "  Tests: ${ENABLE_TESTS}")
message(STATUS "  LTO: ${ENABLE_LTO}")
message(STATUS "")
