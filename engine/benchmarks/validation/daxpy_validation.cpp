#include <benchmark/benchmark.h>
#include <vector>

// ============================================================================
// DAXPY Benchmark - Cache-Level Performance Validation
// ============================================================================
//
// DAXPY: Double-precision A times X Plus Y
// Formula: y[i] = a * x[i] + y[i]
//
// DEMONSTRATES:
// - Cache hierarchy effects on performance (L1 vs L2 vs L3 vs RAM)
// - Known cycle counts from academic research
// - Validation of cycle-accurate profiling
//
// IMPORTANT: Uses separate kernel functions with __restrict__ pointers
// to enable auto-vectorization. Without this, the compiler can't prove
// arrays don't overlap and won't generate AVX2/AVX-512 SIMD instructions.
//
// KNOWN CYCLE COUNTS FROM RESEARCH:
// - L1 cache (32KB): ~4 cycles/element
// - L2 cache (256KB): ~10 cycles/element
// - L3 cache (8MB): ~16 cycles/element
// - Main memory: ~29 cycles/element
//
// REFERENCE: ECM Model for DAXPY on Intel Sandy Bridge
// Source:
// https://www.researchgate.net/figure/Single-core-ECM-model-for-the-DAXPY-loop-kernel-on-Intel-SNB
//
// ============================================================================

// Hot loop kernel - separate function with restrict pointers for vectorization
#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void daxpy_kernel(float* __restrict y, const float* __restrict x, float a, size_t n) {
    for (size_t i = 0; i < n; i++) {
        y[i] = a * x[i] + y[i];
    }
}

// ============================================================================
// DAXPY L1: Array fits in L1 cache (32KB)
// ============================================================================

static void BM_DAXPY_L1(benchmark::State& state) {
    constexpr size_t N = 4096; // 4096 * 4 bytes * 2 arrays = 32KB (fits in L1)
    std::vector<float> x_vec(N, 1.0f);
    std::vector<float> y_vec(N, 2.0f);
    const float a = 3.0f;

    float* x = x_vec.data();
    float* y = y_vec.data();

    for (auto _ : state) {
        daxpy_kernel(y, x, a, N);
        benchmark::DoNotOptimize(y);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(N));
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(N * sizeof(float) * 3));
}
BENCHMARK(BM_DAXPY_L1);

// ============================================================================
// DAXPY L2: Array fits in L2 cache (256KB)
// ============================================================================

static void BM_DAXPY_L2(benchmark::State& state) {
    constexpr size_t N = 32 * 1024; // 32K floats = 256KB total (fits in L2)
    std::vector<float> x_vec(N, 1.0f);
    std::vector<float> y_vec(N, 2.0f);
    const float a = 3.0f;

    float* x = x_vec.data();
    float* y = y_vec.data();

    for (auto _ : state) {
        daxpy_kernel(y, x, a, N);
        benchmark::DoNotOptimize(y);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(N));
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(N * sizeof(float) * 3));
}
BENCHMARK(BM_DAXPY_L2);

// ============================================================================
// DAXPY L3: Array fits in L3 cache (8MB)
// ============================================================================

static void BM_DAXPY_L3(benchmark::State& state) {
    constexpr size_t N = 1024 * 1024; // 1M floats = 8MB total (fits in L3)
    std::vector<float> x_vec(N, 1.0f);
    std::vector<float> y_vec(N, 2.0f);
    const float a = 3.0f;

    float* x = x_vec.data();
    float* y = y_vec.data();

    for (auto _ : state) {
        daxpy_kernel(y, x, a, N);
        benchmark::DoNotOptimize(y);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(N));
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(N * sizeof(float) * 3));
}
BENCHMARK(BM_DAXPY_L3);

// ============================================================================
// DAXPY RAM: Array exceeds L3 cache
// ============================================================================

static void BM_DAXPY_RAM(benchmark::State& state) {
    constexpr size_t N = 16 * 1024 * 1024; // 16M floats = 128MB total (RAM access)
    std::vector<float> x_vec(N, 1.0f);
    std::vector<float> y_vec(N, 2.0f);
    const float a = 3.0f;

    float* x = x_vec.data();
    float* y = y_vec.data();

    for (auto _ : state) {
        daxpy_kernel(y, x, a, N);
        benchmark::DoNotOptimize(y);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(N));
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(N * sizeof(float) * 3));
}
BENCHMARK(BM_DAXPY_RAM);

BENCHMARK_MAIN();
