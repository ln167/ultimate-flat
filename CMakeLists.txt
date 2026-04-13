cmake_minimum_required(VERSION 3.21)
project(UltimateFlat VERSION 0.1.0 LANGUAGES CXX)

# ============================================================================
# Engine (git subtree from ultimate-engine)
# ============================================================================
# Provides: engine_core (jobs, math, pool, queue, logging, asserts, test report)
# Also provides: profiler, engine_options, engine_warnings, engine_optimizations

# Enable benchmarks so Google Benchmark is available for solver micro-benchmarks
set(ENABLE_BENCHMARKS ON CACHE BOOL "" FORCE)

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
# Variant Testing Framework
# ============================================================================

add_library(variant STATIC
    src/variant/variant_registry.cpp
    src/variant/variant_runner.cpp
    src/variant/variant_capture.cpp
    src/variant/variant_compare.cpp
    src/variant/domains/solver_variants.cpp
    src/variant/domains/solver_warmstart.cpp
    src/variant/domains/solver_brick.cpp
    src/variant/domains/solver_avx2.cpp
    src/variant/domains/solver_multigrid.cpp
    src/variant/domains/solver_hybrid.cpp
    src/variant/domains/solver_chebyshev.cpp
    src/variant/domains/solver_abd.cpp
    src/variant/domains/solver_pcg_jacobi.cpp
    src/variant/domains/solver_pcg_amg.cpp
    src/variant/domains/solver_pcg_geomg.cpp
    src/variant/domains/solver_mgpbd.cpp
    src/variant/domains/solver_csr.cpp
    src/variant/domains/solver_metrics.cpp
    src/variant/viewer/replay_grid.cpp
)
target_include_directories(variant PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(variant PUBLIC mfd eval imgui SDL3::SDL3)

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
    src/render/imgui_gpu_backend.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(imgui PUBLIC SDL3::SDL3 engine_core)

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
# GPU Renderer Library
# ============================================================================

add_library(gpu_render STATIC
    src/render/gpu_renderer.cpp
)
target_include_directories(gpu_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gpu_render PUBLIC mfd SDL3::SDL3)

# ============================================================================
# Deferred Renderer Library
# ============================================================================

add_library(deferred_render STATIC
    src/render/deferred_renderer.cpp
)
target_include_directories(deferred_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(deferred_render PUBLIC mfd SDL3::SDL3)

# ============================================================================
# Shader Compilation (HLSL → SPIR-V via DXC)
# ============================================================================

find_program(DXC_EXECUTABLE dxc
    HINTS "C:/Users/user1/dev/tools/dxc_spirv/bin/x64"
          "$ENV{VULKAN_SDK}/Bin"
)

if(DXC_EXECUTABLE)
    set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders/source)
    set(SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    file(MAKE_DIRECTORY ${SHADER_OUT_DIR})

    # Shader include library files (noise primitives, material functions)
    # These are dependencies for shaders that #include them.
    set(SHADER_INCLUDES
        ${SHADER_SRC_DIR}/noise/noise3d.hlsl
        ${SHADER_SRC_DIR}/noise/fbm.hlsl
        ${SHADER_SRC_DIR}/noise/voronoi.hlsl
        ${SHADER_SRC_DIR}/noise/domain_warp.hlsl
        ${SHADER_SRC_DIR}/materials/rock_material.hlsl
    )
    # Minimal noise includes for PBR G-buffer shader (triplanar + tiling breakup only)
    set(SHADER_NOISE_INCLUDES
        ${SHADER_SRC_DIR}/noise/noise3d.hlsl
        ${SHADER_SRC_DIR}/noise/fbm.hlsl
    )

    set(COMPILED_SHADERS "")
    # compile_hlsl: compile HLSL to SPIR-V. EXTRA_DEPS is a list of additional file dependencies.
    macro(compile_hlsl SOURCE PROFILE)
        get_filename_component(NAME ${SOURCE} NAME)
        string(REGEX REPLACE "\\.hlsl$" ".spv" SPV_NAME ${NAME})
        add_custom_command(
            OUTPUT ${SHADER_OUT_DIR}/${SPV_NAME}
            COMMAND ${DXC_EXECUTABLE} -spirv -T ${PROFILE} -E main
                    -I ${SHADER_SRC_DIR}
                    ${SOURCE} -Fo ${SHADER_OUT_DIR}/${SPV_NAME}
            DEPENDS ${SOURCE} ${ARGN}
            COMMENT "Compiling ${NAME} -> ${SPV_NAME}"
        )
        list(APPEND COMPILED_SHADERS ${SHADER_OUT_DIR}/${SPV_NAME})
    endmacro()

    compile_hlsl(${SHADER_SRC_DIR}/voxel_instanced.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/voxel_instanced.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/voxel_static.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/voxel_static.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/imgui.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/imgui.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/debug_lines.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/debug_lines.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/deferred_gbuffer.vert.hlsl vs_6_0)
    # G-buffer fragment shader depends on noise library (FBM for tiling breakup)
    compile_hlsl(${SHADER_SRC_DIR}/deferred_gbuffer.frag.hlsl ps_6_0 ${SHADER_NOISE_INCLUDES})
    compile_hlsl(${SHADER_SRC_DIR}/deferred_lighting.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/deferred_lighting.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/shadow_depth.vert.hlsl vs_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/shadow_depth.frag.hlsl ps_6_0)
    compile_hlsl(${SHADER_SRC_DIR}/ssao.frag.hlsl ps_6_0)

    add_custom_target(compile_shaders ALL DEPENDS ${COMPILED_SHADERS})
    message(STATUS "  DXC: ${DXC_EXECUTABLE}")
    message(STATUS "  Shaders: ${SHADER_SRC_DIR} -> ${SHADER_OUT_DIR}")
else()
    message(WARNING "DXC not found — shaders will NOT be compiled. Use pre-compiled .spv files.")
endif()

# ============================================================================
# Eval Runner (headless + visual mode with ImGui)
# ============================================================================

add_executable(mfd_eval
    src/eval/eval_main.cpp
)
target_link_libraries(mfd_eval PRIVATE variant eval gpu_render imgui SDL3::SDL3)
if(TARGET compile_shaders)
    add_dependencies(mfd_eval compile_shaders)
endif()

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
# Boulder Demo (deferred renderer test)
# ============================================================================

add_executable(boulder_demo
    src/render/boulder_demo.cpp
)
target_link_libraries(boulder_demo PRIVATE deferred_render mfd SDL3::SDL3)
if(TARGET compile_shaders)
    add_dependencies(boulder_demo compile_shaders)
endif()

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
