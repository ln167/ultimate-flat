# Benchmarks

# Find all benchmark files
file(GLOB BENCHMARK_FILES "${CMAKE_CURRENT_SOURCE_DIR}/*_bench.cpp")

# Create a benchmark executable for each file
foreach(BENCH_FILE ${BENCHMARK_FILES})
    get_filename_component(BENCH_NAME ${BENCH_FILE} NAME_WE)

    add_executable(${BENCH_NAME} ${BENCH_FILE})
    target_link_libraries(${BENCH_NAME} PRIVATE
        benchmark::benchmark
        profiler
        engine_options
        engine_warnings
        $<$<CONFIG:Release>:engine_optimizations>
    )

    # Disable sanitizers for benchmarks (they add overhead)
    if(MSVC)
        target_compile_options(${BENCH_NAME} PRIVATE /fsanitize-address-)
        target_link_options(${BENCH_NAME} PRIVATE /INFERASANLIBS:NO)
    endif()
endforeach()

# Validation benchmarks (known algorithms with theoretical results)
add_subdirectory(validation)
