# ============================================================================
# Validation Benchmarks - Known Algorithms with Theoretical Results
# ============================================================================
#
# This directory contains validation benchmarks that test the profiling
# infrastructure against known algorithms with published results.
#
# Benchmarks:
# - stream_validation: Industry-standard memory bandwidth (STREAM benchmark)
# - daxpy_validation: Cache hierarchy effects (L1, L2, L3, RAM)
# - memory_latency_validation: True latency measurement (pointer-chasing)
# - instruction_latency_validation: Instruction-level validation vs Agner Fog tables
#
# Official References:
# - STREAM: https://www.cs.virginia.edu/stream/
# - Agner Fog: https://www.agner.org/optimize/
# - Intel Optimization Manual
#
# ============================================================================

set(VALIDATION_BENCHMARKS
    stream_validation
    daxpy_validation
    memory_latency_validation
    instruction_latency_validation
    avx512_compute_validation
)

foreach(BENCH_NAME ${VALIDATION_BENCHMARKS})
    add_executable(${BENCH_NAME} ${BENCH_NAME}.cpp)

    target_link_libraries(${BENCH_NAME} PRIVATE
        benchmark::benchmark
        profiler
        hwy
        engine_options
        engine_warnings
        $<$<CONFIG:Release>:engine_optimizations>
    )

    # Set output directory for easier script access
    set_target_properties(${BENCH_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/benchmarks/validation
    )

    # Add to CTest for automated validation
    add_test(
        NAME ${BENCH_NAME}_quick_test
        COMMAND ${BENCH_NAME} --benchmark_min_time=0.1
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    )
endforeach()

# AVX-512 compute validation needs explicit AVX-512 compiler support
# This ensures zmm registers and vfmadd512 instructions are generated
if(MSVC)
    target_compile_options(avx512_compute_validation PRIVATE /arch:AVX512)
else()
    target_compile_options(avx512_compute_validation PRIVATE -mavx512f -mavx512vl -mfma)
endif()

# Install validation scripts to build directory for easy access
file(GLOB VALIDATION_SCRIPTS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/validation/*.py"
)

foreach(SCRIPT ${VALIDATION_SCRIPTS})
    get_filename_component(SCRIPT_NAME ${SCRIPT} NAME)
    configure_file(
        ${SCRIPT}
        ${CMAKE_BINARY_DIR}/scripts/validation/${SCRIPT_NAME}
        COPYONLY
    )
endforeach()

message(STATUS "Validation benchmarks configured: ${VALIDATION_BENCHMARKS}")
message(STATUS "Validation scripts copied to: ${CMAKE_BINARY_DIR}/scripts/validation/")
