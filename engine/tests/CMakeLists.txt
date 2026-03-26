# Engine Unit Tests

add_executable(engine_tests
    test_main.cpp
    test_engine_math.cpp
    test_pool.cpp
    test_fixed_queue.cpp
    test_jobs.cpp
    test_assert.cpp
    test_report.cpp
)

target_link_libraries(engine_tests PRIVATE
    engine_core
    doctest::doctest
)

# Discover doctest tests for CTest
include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(engine_tests)
