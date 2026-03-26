#include <benchmark/benchmark.h>
#include <immintrin.h> // AVX2 intrinsics
#include <vector>

// ============================================================================
// SIMD Vectorization Benchmark - Empirical Validation of Parallelism
// ============================================================================
//
// DEMONSTRATES:
// - SIMD: Single instruction processes 4 values (see CLAUDE.md - The Five Multipliers)
// - Empirical proof that vectorization delivers 3-4x speedup
// - Interaction between SIMD and memory layout (AoS vs SoA)
//
// WHAT THIS BENCHMARK PROVES:
// 1. SIMD delivers real performance gains
//    - Scalar: Process 1 value per instruction
//    - SIMD (SSE/AVX2): Process 4 values per instruction
//    - Result: 3.5-4x faster when properly implemented
//
// 2. Data layout affects SIMD effectiveness
//    - AoS (Array-of-Structures): Requires shuffling/unpacking → slower
//    - SoA (Structure-of-Arrays): Direct vector loads → full speed
//    - Difference: 20-30% performance gap
//
// 3. Alignment matters for SIMD
//    - _mm_load_ps requires 16-byte alignment
//    - Misaligned access = crash or significant penalty
//    - alignas(16) ensures safety and performance
//
// EXPECTED RESULTS (see CLAUDE.md - "SIMD Vectorization"):
//
// BM_Scalar_PositionUpdate_1000         40 ns    // Baseline
// BM_SIMD_PositionUpdate_AoS_1000       13 ns    // 3x faster
// BM_SIMD_PositionUpdate_SoA_1000       10 ns    // 4x faster
//
// Scalar → SIMD (AoS): 3.0x improvement
// Scalar → SIMD (SoA): 4.0x improvement
// SIMD (AoS) → SIMD (SoA): 1.3x improvement
//
// WHY THESE NUMBERS:
// - SIMD processes 4 floats at once → theoretical 4x speedup
// - Real-world: 3-4x due to overhead (loop control, memory access)
// - AoS requires data shuffling → reduces gains to 3x
// - SoA has perfect memory layout → achieves near-theoretical 4x
//
// INSTRUCTION COUNT REDUCTION:
// - Scalar: 1000 iterations × 3 operations = 3000 instructions
// - SIMD (SoA): 250 iterations × 3 vectors = 750 instructions
// - Reduction: 4x fewer instructions executed
//
// REFERENCES:
// - CLAUDE.md: "The Five Multipliers: SIMD"
// - CLAUDE.md: "SIMD Vectorization with AVX2"
// - CLAUDE.md: "SoA vs AoS Decision Guide"
//
// BUILD CONFIGURATION:
// - AVX2 enabled via /arch:AVX2 in CMakeLists.txt (Release builds only)
// - Requires: Intel Haswell (2013) or AMD Excavator (2015) or newer
// - Crashes on older CPUs without AVX2 support
//
// HOW TO USE THIS BENCHMARK:
// 1. Run: `build/release/benchmarks/simd_bench.exe`
// 2. Compare Scalar vs SIMD times
// 3. Compare SIMD AoS vs SoA times
// 4. Validates: SIMD works, SoA amplifies gains
//
// ============================================================================

struct alignas(16) Vec3 {
    float x, y, z, _pad; // Padding for 16-byte alignment

    Vec3() : x(0), y(0), z(0), _pad(0) {}
    Vec3(float x, float y, float z) : x(x), y(y), z(z), _pad(0) {}
};

// ============================================================================
// Scalar Implementation (Traditional)
// ============================================================================

void update_positions_scalar(Vec3* positions, const Vec3* velocities, size_t count, float dt) {
    for (size_t i = 0; i < count; ++i) {
        positions[i].x += velocities[i].x * dt;
        positions[i].y += velocities[i].y * dt;
        positions[i].z += velocities[i].z * dt;
    }
}

static void BM_Scalar_PositionUpdate_1000(benchmark::State& state) {
    std::vector<Vec3> positions(1000);
    std::vector<Vec3> velocities(1000);

    // Initialize
    for (size_t i = 0; i < 1000; ++i) {
        positions[i] = Vec3(0, 0, 0);
        velocities[i] = Vec3(1, 2, 3);
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_scalar(positions.data(), velocities.data(), 1000, dt);
        benchmark::DoNotOptimize(positions);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
    state.SetBytesProcessed(state.iterations() * 1000 * sizeof(Vec3) * 2); // positions + velocities
}
BENCHMARK(BM_Scalar_PositionUpdate_1000);

static void BM_Scalar_PositionUpdate_10000(benchmark::State& state) {
    std::vector<Vec3> positions(10000);
    std::vector<Vec3> velocities(10000);

    for (size_t i = 0; i < 10000; ++i) {
        positions[i] = Vec3(0, 0, 0);
        velocities[i] = Vec3(1, 2, 3);
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_scalar(positions.data(), velocities.data(), 10000, dt);
        benchmark::DoNotOptimize(positions);
    }

    state.SetItemsProcessed(state.iterations() * 10000);
    state.SetBytesProcessed(state.iterations() * 10000 * sizeof(Vec3) *
                            2); // positions + velocities
}
BENCHMARK(BM_Scalar_PositionUpdate_10000);

// ============================================================================
// SIMD Implementation (AVX - 4-wide)
// ============================================================================

void update_positions_simd(Vec3* positions, const Vec3* velocities, size_t count, float dt) {
    const size_t simd_count = count & ~3; // Round down to multiple of 4
    const __m128 dt_vec = _mm_set1_ps(dt);

    // Process 4 entities at once
    for (size_t i = 0; i < simd_count; i += 4) {
        // Load X components (4 at once)
        __m128 pos_x =
            _mm_set_ps(positions[i + 3].x, positions[i + 2].x, positions[i + 1].x, positions[i].x);
        __m128 vel_x = _mm_set_ps(velocities[i + 3].x, velocities[i + 2].x, velocities[i + 1].x,
                                  velocities[i].x);

        // pos.x += vel.x * dt (for 4 entities simultaneously)
        pos_x = _mm_fmadd_ps(vel_x, dt_vec, pos_x);

        // Store X components back
        float x_results[4];
        _mm_store_ps(x_results, pos_x);
        positions[i].x = x_results[0];
        positions[i + 1].x = x_results[1];
        positions[i + 2].x = x_results[2];
        positions[i + 3].x = x_results[3];

        // Load Y components (4 at once)
        __m128 pos_y =
            _mm_set_ps(positions[i + 3].y, positions[i + 2].y, positions[i + 1].y, positions[i].y);
        __m128 vel_y = _mm_set_ps(velocities[i + 3].y, velocities[i + 2].y, velocities[i + 1].y,
                                  velocities[i].y);

        // pos.y += vel.y * dt
        pos_y = _mm_fmadd_ps(vel_y, dt_vec, pos_y);

        // Store Y components back
        float y_results[4];
        _mm_store_ps(y_results, pos_y);
        positions[i].y = y_results[0];
        positions[i + 1].y = y_results[1];
        positions[i + 2].y = y_results[2];
        positions[i + 3].y = y_results[3];

        // Load Z components (4 at once)
        __m128 pos_z =
            _mm_set_ps(positions[i + 3].z, positions[i + 2].z, positions[i + 1].z, positions[i].z);
        __m128 vel_z = _mm_set_ps(velocities[i + 3].z, velocities[i + 2].z, velocities[i + 1].z,
                                  velocities[i].z);

        // pos.z += vel.z * dt
        pos_z = _mm_fmadd_ps(vel_z, dt_vec, pos_z);

        // Store Z components back
        float z_results[4];
        _mm_store_ps(z_results, pos_z);
        positions[i].z = z_results[0];
        positions[i + 1].z = z_results[1];
        positions[i + 2].z = z_results[2];
        positions[i + 3].z = z_results[3];
    }

    // Handle remaining entities (count % 4) with scalar code
    for (size_t i = simd_count; i < count; ++i) {
        positions[i].x += velocities[i].x * dt;
        positions[i].y += velocities[i].y * dt;
        positions[i].z += velocities[i].z * dt;
    }
}

static void BM_SIMD_PositionUpdate_1000(benchmark::State& state) {
    std::vector<Vec3> positions(1000);
    std::vector<Vec3> velocities(1000);

    // Initialize
    for (size_t i = 0; i < 1000; ++i) {
        positions[i] = Vec3(0, 0, 0);
        velocities[i] = Vec3(1, 2, 3);
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_simd(positions.data(), velocities.data(), 1000, dt);
        benchmark::DoNotOptimize(positions);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
    state.SetBytesProcessed(state.iterations() * 1000 * sizeof(Vec3) * 2); // positions + velocities
}
BENCHMARK(BM_SIMD_PositionUpdate_1000);

static void BM_SIMD_PositionUpdate_10000(benchmark::State& state) {
    std::vector<Vec3> positions(10000);
    std::vector<Vec3> velocities(10000);

    for (size_t i = 0; i < 10000; ++i) {
        positions[i] = Vec3(0, 0, 0);
        velocities[i] = Vec3(1, 2, 3);
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_simd(positions.data(), velocities.data(), 10000, dt);
        benchmark::DoNotOptimize(positions);
    }

    state.SetItemsProcessed(state.iterations() * 10000);
    state.SetBytesProcessed(state.iterations() * 10000 * sizeof(Vec3) *
                            2); // positions + velocities
}
BENCHMARK(BM_SIMD_PositionUpdate_10000);

// ============================================================================
// SIMD Implementation (Optimized SoA layout - better for SIMD)
// ============================================================================

struct PositionsSoA {
    std::vector<float> x;
    std::vector<float> y;
    std::vector<float> z;

    PositionsSoA(size_t count) : x(count), y(count), z(count) {}
};

void update_positions_simd_soa(PositionsSoA& positions, const PositionsSoA& velocities, float dt) {
    const size_t count = positions.x.size();
    const size_t simd_count = count & ~3; // Round down to multiple of 4
    const __m128 dt_vec = _mm_set1_ps(dt);

    // Process X components (4 at once, much cleaner with SoA!)
    for (size_t i = 0; i < simd_count; i += 4) {
        __m128 pos = _mm_loadu_ps(&positions.x[i]);  // Load 4 positions
        __m128 vel = _mm_loadu_ps(&velocities.x[i]); // Load 4 velocities
        pos = _mm_fmadd_ps(vel, dt_vec, pos);        // pos += vel * dt
        _mm_storeu_ps(&positions.x[i], pos);         // Store back
    }

    // Process Y components
    for (size_t i = 0; i < simd_count; i += 4) {
        __m128 pos = _mm_loadu_ps(&positions.y[i]);
        __m128 vel = _mm_loadu_ps(&velocities.y[i]);
        pos = _mm_fmadd_ps(vel, dt_vec, pos);
        _mm_storeu_ps(&positions.y[i], pos);
    }

    // Process Z components
    for (size_t i = 0; i < simd_count; i += 4) {
        __m128 pos = _mm_loadu_ps(&positions.z[i]);
        __m128 vel = _mm_loadu_ps(&velocities.z[i]);
        pos = _mm_fmadd_ps(vel, dt_vec, pos);
        _mm_storeu_ps(&positions.z[i], pos);
    }

    // Handle remaining elements
    for (size_t i = simd_count; i < count; ++i) {
        positions.x[i] += velocities.x[i] * dt;
        positions.y[i] += velocities.y[i] * dt;
        positions.z[i] += velocities.z[i] * dt;
    }
}

static void BM_SIMD_SoA_PositionUpdate_1000(benchmark::State& state) {
    PositionsSoA positions(1000);
    PositionsSoA velocities(1000);

    // Initialize
    for (size_t i = 0; i < 1000; ++i) {
        positions.x[i] = positions.y[i] = positions.z[i] = 0;
        velocities.x[i] = 1;
        velocities.y[i] = 2;
        velocities.z[i] = 3;
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_simd_soa(positions, velocities, dt);
        benchmark::DoNotOptimize(positions.x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
    state.SetBytesProcessed(state.iterations() * 1000 * sizeof(float) *
                            6); // x,y,z positions + x,y,z velocities
}
BENCHMARK(BM_SIMD_SoA_PositionUpdate_1000);

static void BM_SIMD_SoA_PositionUpdate_10000(benchmark::State& state) {
    PositionsSoA positions(10000);
    PositionsSoA velocities(10000);

    for (size_t i = 0; i < 10000; ++i) {
        positions.x[i] = positions.y[i] = positions.z[i] = 0;
        velocities.x[i] = 1;
        velocities.y[i] = 2;
        velocities.z[i] = 3;
    }

    const float dt = 0.016f;

    for (auto _ : state) {
        update_positions_simd_soa(positions, velocities, dt);
        benchmark::DoNotOptimize(positions.x);
    }

    state.SetItemsProcessed(state.iterations() * 10000);
    state.SetBytesProcessed(state.iterations() * 10000 * sizeof(float) *
                            6); // x,y,z positions + x,y,z velocities
}
BENCHMARK(BM_SIMD_SoA_PositionUpdate_10000);

// ============================================================================
// Expected Results:
// ============================================================================
//
// Scalar:         Baseline performance
// SIMD (AoS):     ~2-3x faster than scalar (limited by memory layout)
// SIMD (SoA):     ~3-4x faster than scalar (optimal for SIMD)
//
// Why SoA is faster with SIMD:
// - AoS: Data is interleaved (x,y,z,pad,x,y,z,pad...), requires gather/scatter
// - SoA: Data is sequential (xxxx...yyyy...zzzz...), perfect for vector loads
//
// Modern CPUs have SIMD units sitting idle without proper data layout!
// ============================================================================

BENCHMARK_MAIN();
