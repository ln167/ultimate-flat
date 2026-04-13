# NOTE: doctest is fetched by the engine when ENABLE_TESTS=ON.

# ---- Unit tests (correctness) ----
add_executable(mfd_tests
    test_main.cpp
    test_materials.cpp
    test_voxel_grid.cpp
    test_bonds.cpp
    test_connectivity.cpp
    test_solver.cpp
    test_solver_parallel.cpp
    test_promotion.cpp
    test_mesh_extract.cpp
    test_rigid_body.cpp
    test_damage.cpp
    test_simulation.cpp
    test_calibration.cpp
    test_determinism.cpp
    test_scenes.cpp
    test_tools.cpp
)
target_link_libraries(mfd_tests PRIVATE
    mfd
    engine_core
    doctest::doctest
)
include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(mfd_tests)

# ---- Variant framework tests ----
add_executable(variant_tests
    test_main.cpp
    test_variant.cpp
    test_experiment.cpp
)
target_link_libraries(variant_tests PRIVATE
    variant
    eval
    mfd
    engine_core
    doctest::doctest
)

# ---- Variant benchmarks (Google Benchmark, all solver variants) ----
add_executable(variant_bench
    variant_bench.cpp
)
target_link_libraries(variant_bench PRIVATE
    variant
    eval
    mfd
    benchmark::benchmark
    engine_core
)

# ---- Solver micro-benchmarks (Google Benchmark, iterative optimization) ----
# See: docs/solver-benchmark-methodology.md
add_executable(solver_bench
    solver_bench.cpp
)
target_link_libraries(solver_bench PRIVATE
    mfd
    benchmark::benchmark
    engine_core
)
# Assembly listings + vectorization report for solver analysis
if(MSVC)
    target_compile_options(solver_bench PRIVATE
        $<$<CONFIG:Release>:/FAs /Qvec-report:2>
    )
    target_compile_options(mfd PRIVATE
        $<$<CONFIG:Release>:/FAs /Qvec-report:2>
    )
endif()

# ---- Solver comparison benchmark (fair, fixed-workload) ----
# See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md
add_executable(solver_compare
    solver_compare.cpp
)
target_link_libraries(solver_compare PRIVATE
    variant
    eval
    mfd
    benchmark::benchmark
    engine_core
)

# ---- Solver correctness gate (converged physics agreement) ----
# See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md
add_executable(solver_correctness
    test_main.cpp
    solver_correctness.cpp
)
target_link_libraries(solver_correctness PRIVATE
    variant eval mfd engine_core doctest::doctest
)

# ---- ABD at scale: validates DOF reduction thesis on large blocks ----
add_executable(test_abd_scale
    test_main.cpp
    test_abd_scale.cpp
)
target_link_libraries(test_abd_scale PRIVATE
    variant eval mfd engine_core doctest::doctest
)

# ---- Fracture correctness gate (production settings, rich observables) ----
# Tests at 4 iterations with multi-observable comparison: broken bonds,
# fragment count, largest fragment, bond energy. Not degenerate.
add_executable(solver_fracture_correctness
    test_main.cpp
    solver_fracture_correctness.cpp
)
target_link_libraries(solver_fracture_correctness PRIVATE
    variant eval mfd engine_core doctest::doctest
)

# ---- Solver calibration sweep (force × G0 × solver comparison) ----
add_executable(solver_calibration_sweep
    test_main.cpp
    solver_calibration_sweep.cpp
)
target_link_libraries(solver_calibration_sweep PRIVATE
    variant eval mfd engine_core doctest::doctest
)

# ---- Solver variant audit (targeted correctness tests per engineer review) ----
# Tests: packed_brick anchor handling, chebyshev convergence traces,
# hybrid_rigid angular velocity, multi-fragment fracture gate.
add_executable(solver_variant_audit
    test_main.cpp
    solver_variant_audit.cpp
)
target_link_libraries(solver_variant_audit PRIVATE
    variant eval mfd engine_core doctest::doctest
)
