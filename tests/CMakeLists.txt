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

# ---- Performance benchmarks (timing, separate target) ----
add_executable(mfd_benchmarks
    test_main.cpp
    test_performance.cpp
)
target_link_libraries(mfd_benchmarks PRIVATE
    mfd
    engine_core
    doctest::doctest
)
