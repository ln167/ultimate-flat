cmake_minimum_required(VERSION 3.21)
project(UltimateFlat VERSION 0.1.0 LANGUAGES CXX)

# ============================================================================
# Engine (git subtree from ultimate-engine)
# ============================================================================
# Provides: engine_core (jobs, math, pool, queue, logging, asserts, test report)
# Also provides: profiler, engine_options, engine_warnings, engine_optimizations

# Don't build engine examples/benchmarks when used as subtree
set(ENABLE_BENCHMARKS OFF CACHE BOOL "" FORCE)

# Enable tests so doctest is available for game-side tests
set(ENABLE_TESTS ON CACHE BOOL "" FORCE)

add_subdirectory(engine)

# ============================================================================
# Game Dependencies
# ============================================================================

include(FetchContent)

# SDL3 - Window/Input/Graphics
FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.0
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
)
set(SDL_SHARED ON CACHE BOOL "Build SDL3 as shared library" FORCE)
set(SDL_STATIC OFF CACHE BOOL "Don't build static library" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "Don't build SDL3 test library" FORCE)
FetchContent_MakeAvailable(SDL3)

# ============================================================================
# MFD Library (Material Field Dynamics)
# ============================================================================

add_library(mfd STATIC
    src/mfd/mfd.cpp
    src/mfd/voxel_grid.cpp
    src/mfd/bonds.cpp
    src/mfd/connectivity.cpp
    src/mfd/solver.cpp
    src/mfd/solver_parallel.cpp
    src/mfd/bench_tracker.cpp
    src/mfd/promotion.cpp
    src/mfd/mesh_extract.cpp
    src/mfd/rigid_body.cpp
    src/mfd/damage.cpp
    src/mfd/simulation.cpp
    src/mfd/tool.cpp
)
target_include_directories(mfd PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mfd PUBLIC engine_core)

# ============================================================================
# ImGui (immediate-mode GUI for eval runner)
# ============================================================================

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.8
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui PUBLIC SDL3::SDL3)

# ============================================================================
# Eval Library (Visual Evaluation System)
# ============================================================================

add_library(eval STATIC
    src/eval/scenario.cpp
    src/eval/scenario_blocks.cpp
    src/eval/session_log.cpp
    src/eval/scenarios/tool_material.cpp
)
target_include_directories(eval PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(eval PUBLIC mfd)

# ============================================================================
# Eval Runner (headless + visual mode with ImGui)
# ============================================================================

add_executable(mfd_eval
    src/eval/eval_main.cpp
)
target_link_libraries(mfd_eval PRIVATE eval imgui SDL3::SDL3)

# ============================================================================
# Game Executable
# ============================================================================

add_executable(game
    src/main.cpp
    src/scene/scene_setup.cpp
)
target_link_libraries(game PRIVATE
    mfd
    SDL3::SDL3
)

# ============================================================================
# Tests (if enabled in engine)
# ============================================================================

if(ENABLE_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ============================================================================
# Summary
# ============================================================================

message(STATUS "")
message(STATUS "=== Ultimate Flat v${PROJECT_VERSION} ===")
message(STATUS "  Engine: engine/ (git subtree)")
message(STATUS "")
