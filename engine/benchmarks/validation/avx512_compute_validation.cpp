// ============================================================================
// AVX-512 Compute Throughput Validation
// ============================================================================
//
// PURPOSE: Prove AVX-512 path works on Zen 4 and measure compute throughput
//
// TWO TESTS:
// A) Pure in-register FMA throughput (no memory in timed loop)
// B) L1-resident high arithmetic intensity (K FMAs per load)
//
// WHAT THIS PROVES:
// 1. AVX-512 code path is real (zmm registers in disassembly)
// 2. Throughput is sane (no huge regression vs AVX2)
// 3. Results are correct (validation check)
//
// ZEN 4 EXPECTATIONS:
// - 256-bit execution units, AVX-512 "double-pumped"
// - AVX2 and AVX-512 should have similar cycles/element for compute
// - AVX-512 may have slight overhead from 512-bit stores
//
// BUILD:
// - AVX2 version: default MSVC flags
// - AVX-512 version: needs /arch:AVX512 or intrinsics directly
//
// ============================================================================

#include <benchmark/benchmark.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <immintrin.h>

// RDTSC for cycle-accurate measurement
#ifdef _MSC_VER
#include <intrin.h>
static inline uint64_t rdtsc() {
    return __rdtsc();
}
#else
static inline uint64_t rdtsc() {
    unsigned aux;
    return __rdtscp(&aux);
}
#endif

// CPU frequency detection (approximate)
static double detect_cpu_freq_ghz() {
    // Use a known-latency operation to estimate frequency
    // This is approximate but good enough for reporting
    return 5.0; // Ryzen 9900X boost clock - adjust if needed
}

// ============================================================================
// TEST A: Pure In-Register FMA Throughput
// ============================================================================
//
// No memory access in timed loop. Load constants once, then FMA in registers.
// Uses 8 independent accumulators to saturate FMA throughput.
//
// Zen 4 has 2x 256-bit FMA units = 4 FMAs/cycle (for AVX2)
// With double-pumped AVX-512, expect similar throughput per element
//
// ============================================================================

// Prevent compiler from optimizing away the computation
template <typename T> static void escape(T* p) {
#ifdef _MSC_VER
    volatile auto* vp = p;
    (void) vp;
#else
    asm volatile("" : : "g"(p) : "memory");
#endif
}

// Platform-specific noinline
#ifdef _MSC_VER
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

// AVX2: 8 independent ymm accumulators, 8 FMAs per iteration
// Each ymm holds 8 floats, so 64 FMAs per iteration
NOINLINE
void fma_throughput_avx2(uint64_t iterations) {
    // 8 independent accumulators (ymm0-ymm7)
    __m256 acc0 = _mm256_set1_ps(1.0f);
    __m256 acc1 = _mm256_set1_ps(1.0f);
    __m256 acc2 = _mm256_set1_ps(1.0f);
    __m256 acc3 = _mm256_set1_ps(1.0f);
    __m256 acc4 = _mm256_set1_ps(1.0f);
    __m256 acc5 = _mm256_set1_ps(1.0f);
    __m256 acc6 = _mm256_set1_ps(1.0f);
    __m256 acc7 = _mm256_set1_ps(1.0f);

    // Multiplier and addend (constants, no memory access in loop)
    const __m256 mul = _mm256_set1_ps(1.0000001f); // Near 1 to avoid overflow
    const __m256 add = _mm256_set1_ps(0.0000001f);

    for (uint64_t i = 0; i < iterations; ++i) {
        // 8 independent FMAs - can all execute in parallel
        acc0 = _mm256_fmadd_ps(acc0, mul, add);
        acc1 = _mm256_fmadd_ps(acc1, mul, add);
        acc2 = _mm256_fmadd_ps(acc2, mul, add);
        acc3 = _mm256_fmadd_ps(acc3, mul, add);
        acc4 = _mm256_fmadd_ps(acc4, mul, add);
        acc5 = _mm256_fmadd_ps(acc5, mul, add);
        acc6 = _mm256_fmadd_ps(acc6, mul, add);
        acc7 = _mm256_fmadd_ps(acc7, mul, add);
    }

    // Prevent optimization - combine all accumulators
    __m256 sum = _mm256_add_ps(acc0, acc1);
    sum = _mm256_add_ps(sum, acc2);
    sum = _mm256_add_ps(sum, acc3);
    sum = _mm256_add_ps(sum, acc4);
    sum = _mm256_add_ps(sum, acc5);
    sum = _mm256_add_ps(sum, acc6);
    sum = _mm256_add_ps(sum, acc7);
    escape(&sum);
}

// AVX-512: 8 independent zmm accumulators, 8 FMAs per iteration
// Each zmm holds 16 floats, so 128 FMAs per iteration
NOINLINE
void fma_throughput_avx512(uint64_t iterations) {
    // 8 independent accumulators (zmm0-zmm7)
    __m512 acc0 = _mm512_set1_ps(1.0f);
    __m512 acc1 = _mm512_set1_ps(1.0f);
    __m512 acc2 = _mm512_set1_ps(1.0f);
    __m512 acc3 = _mm512_set1_ps(1.0f);
    __m512 acc4 = _mm512_set1_ps(1.0f);
    __m512 acc5 = _mm512_set1_ps(1.0f);
    __m512 acc6 = _mm512_set1_ps(1.0f);
    __m512 acc7 = _mm512_set1_ps(1.0f);

    // Multiplier and addend
    const __m512 mul = _mm512_set1_ps(1.0000001f);
    const __m512 add = _mm512_set1_ps(0.0000001f);

    for (uint64_t i = 0; i < iterations; ++i) {
        // 8 independent FMAs
        acc0 = _mm512_fmadd_ps(acc0, mul, add);
        acc1 = _mm512_fmadd_ps(acc1, mul, add);
        acc2 = _mm512_fmadd_ps(acc2, mul, add);
        acc3 = _mm512_fmadd_ps(acc3, mul, add);
        acc4 = _mm512_fmadd_ps(acc4, mul, add);
        acc5 = _mm512_fmadd_ps(acc5, mul, add);
        acc6 = _mm512_fmadd_ps(acc6, mul, add);
        acc7 = _mm512_fmadd_ps(acc7, mul, add);
    }

    // Prevent optimization
    __m512 sum = _mm512_add_ps(acc0, acc1);
    sum = _mm512_add_ps(sum, acc2);
    sum = _mm512_add_ps(sum, acc3);
    sum = _mm512_add_ps(sum, acc4);
    sum = _mm512_add_ps(sum, acc5);
    sum = _mm512_add_ps(sum, acc6);
    sum = _mm512_add_ps(sum, acc7);
    escape(&sum);
}

static void BM_FMA_Throughput_AVX2(benchmark::State& state) {
    const uint64_t iterations = 10000000; // 10M iterations
    const uint64_t fmas_per_iter = 8;     // 8 FMAs per iteration
    const uint64_t floats_per_fma = 8;    // 8 floats per ymm
    const uint64_t total_fmas = iterations * fmas_per_iter;
    const uint64_t total_flops = total_fmas * floats_per_fma * 2; // FMA = 2 FLOPs

    // Warmup
    fma_throughput_avx2(1000);

    for (auto _ : state) {
        uint64_t start = rdtsc();
        fma_throughput_avx2(iterations);
        uint64_t end = rdtsc();

        state.SetIterationTime(static_cast<double>(end - start) / (detect_cpu_freq_ghz() * 1e9));
    }

    state.SetItemsProcessed(state.iterations() * total_fmas);
    state.counters["GFLOPS"] = benchmark::Counter(
        total_flops, benchmark::Counter::kIsIterationInvariantRate, benchmark::Counter::kIs1000);
    state.counters["FMAs"] =
        benchmark::Counter(total_fmas, benchmark::Counter::kIsIterationInvariantRate);
}
BENCHMARK(BM_FMA_Throughput_AVX2)->UseManualTime();

static void BM_FMA_Throughput_AVX512(benchmark::State& state) {
    const uint64_t iterations = 10000000;
    const uint64_t fmas_per_iter = 8;
    const uint64_t floats_per_fma = 16; // 16 floats per zmm
    const uint64_t total_fmas = iterations * fmas_per_iter;
    const uint64_t total_flops = total_fmas * floats_per_fma * 2;

    // Warmup
    fma_throughput_avx512(1000);

    for (auto _ : state) {
        uint64_t start = rdtsc();
        fma_throughput_avx512(iterations);
        uint64_t end = rdtsc();

        state.SetIterationTime(static_cast<double>(end - start) / (detect_cpu_freq_ghz() * 1e9));
    }

    state.SetItemsProcessed(state.iterations() * total_fmas);
    state.counters["GFLOPS"] = benchmark::Counter(
        total_flops, benchmark::Counter::kIsIterationInvariantRate, benchmark::Counter::kIs1000);
    state.counters["FMAs"] =
        benchmark::Counter(total_fmas, benchmark::Counter::kIsIterationInvariantRate);
}
BENCHMARK(BM_FMA_Throughput_AVX512)->UseManualTime();

// ============================================================================
// TEST B: L1-Resident High Arithmetic Intensity
// ============================================================================
//
// Working set: 32KB (fits in L1)
// Do K FMAs per loaded value before storing
// This makes it compute-bound, not memory-bound
//
// ============================================================================

constexpr size_t L1_BUFFER_SIZE = 32 * 1024;                      // 32KB
constexpr size_t L1_FLOAT_COUNT = L1_BUFFER_SIZE / sizeof(float); // 8192 floats
constexpr int FMAS_PER_ELEMENT = 32;                              // High arithmetic intensity

// AVX2 version: Load, do K FMAs, store
NOINLINE
void l1_compute_avx2(float* data, size_t count, int fmas_per_elem) {
    const __m256 mul = _mm256_set1_ps(1.0000001f);
    const __m256 add = _mm256_set1_ps(0.0000001f);

    for (size_t i = 0; i < count; i += 8) {
        __m256 v = _mm256_load_ps(&data[i]);

        // K FMAs per loaded vector
        for (int k = 0; k < fmas_per_elem; ++k) {
            v = _mm256_fmadd_ps(v, mul, add);
        }

        _mm256_store_ps(&data[i], v);
    }
}

// AVX-512 version
NOINLINE
void l1_compute_avx512(float* data, size_t count, int fmas_per_elem) {
    const __m512 mul = _mm512_set1_ps(1.0000001f);
    const __m512 add = _mm512_set1_ps(0.0000001f);

    for (size_t i = 0; i < count; i += 16) {
        __m512 v = _mm512_load_ps(&data[i]);

        // K FMAs per loaded vector
        for (int k = 0; k < fmas_per_elem; ++k) {
            v = _mm512_fmadd_ps(v, mul, add);
        }

        _mm512_store_ps(&data[i], v);
    }
}

static void BM_L1_Compute_AVX2(benchmark::State& state) {
    // Allocate 64-byte aligned buffer for AVX-512 compatibility
    float* data = static_cast<float*>(_aligned_malloc(L1_BUFFER_SIZE, 64));
    if (!data) {
        state.SkipWithError("Failed to allocate aligned memory");
        return;
    }

    // Initialize
    for (size_t i = 0; i < L1_FLOAT_COUNT; ++i) {
        data[i] = 1.0f;
    }

    // Warmup (ensure data is in L1)
    l1_compute_avx2(data, L1_FLOAT_COUNT, FMAS_PER_ELEMENT);

    const uint64_t total_fmas = L1_FLOAT_COUNT * FMAS_PER_ELEMENT;
    const uint64_t total_flops = total_fmas * 2;

    for (auto _ : state) {
        uint64_t start = rdtsc();
        l1_compute_avx2(data, L1_FLOAT_COUNT, FMAS_PER_ELEMENT);
        uint64_t end = rdtsc();

        state.SetIterationTime(static_cast<double>(end - start) / (detect_cpu_freq_ghz() * 1e9));
    }

    // Validation: check result isn't NaN/Inf
    if (!std::isfinite(data[0])) {
        state.SkipWithError("Result is not finite - computation error");
    }

    state.SetItemsProcessed(state.iterations() * L1_FLOAT_COUNT);
    state.SetBytesProcessed(state.iterations() * L1_BUFFER_SIZE * 2); // Read + Write
    state.counters["GFLOPS"] = benchmark::Counter(
        total_flops, benchmark::Counter::kIsIterationInvariantRate, benchmark::Counter::kIs1000);
    state.counters["Cycles/Elem"] = benchmark::Counter(
        L1_FLOAT_COUNT, benchmark::Counter::kIsIterationInvariant | benchmark::Counter::kInvert);

    _aligned_free(data);
}
BENCHMARK(BM_L1_Compute_AVX2)->UseManualTime();

static void BM_L1_Compute_AVX512(benchmark::State& state) {
    float* data = static_cast<float*>(_aligned_malloc(L1_BUFFER_SIZE, 64));
    if (!data) {
        state.SkipWithError("Failed to allocate aligned memory");
        return;
    }

    for (size_t i = 0; i < L1_FLOAT_COUNT; ++i) {
        data[i] = 1.0f;
    }

    // Warmup
    l1_compute_avx512(data, L1_FLOAT_COUNT, FMAS_PER_ELEMENT);

    const uint64_t total_fmas = L1_FLOAT_COUNT * FMAS_PER_ELEMENT;
    const uint64_t total_flops = total_fmas * 2;

    for (auto _ : state) {
        uint64_t start = rdtsc();
        l1_compute_avx512(data, L1_FLOAT_COUNT, FMAS_PER_ELEMENT);
        uint64_t end = rdtsc();

        state.SetIterationTime(static_cast<double>(end - start) / (detect_cpu_freq_ghz() * 1e9));
    }

    if (!std::isfinite(data[0])) {
        state.SkipWithError("Result is not finite - computation error");
    }

    state.SetItemsProcessed(state.iterations() * L1_FLOAT_COUNT);
    state.SetBytesProcessed(state.iterations() * L1_BUFFER_SIZE * 2);
    state.counters["GFLOPS"] = benchmark::Counter(
        total_flops, benchmark::Counter::kIsIterationInvariantRate, benchmark::Counter::kIs1000);
    state.counters["Cycles/Elem"] = benchmark::Counter(
        L1_FLOAT_COUNT, benchmark::Counter::kIsIterationInvariant | benchmark::Counter::kInvert);

    _aligned_free(data);
}
BENCHMARK(BM_L1_Compute_AVX512)->UseManualTime();

// ============================================================================
// Validation: Verify AVX-512 produces correct results
// ============================================================================

static void BM_AVX512_Correctness_Check(benchmark::State& state) {
    alignas(64) float avx2_result[16] = {1.0f};
    alignas(64) float avx512_result[16] = {1.0f};

    const __m256 mul256 = _mm256_set1_ps(1.5f);
    const __m256 add256 = _mm256_set1_ps(0.5f);
    const __m512 mul512 = _mm512_set1_ps(1.5f);
    const __m512 add512 = _mm512_set1_ps(0.5f);

    for (auto _ : state) {
        // AVX2: process first 8 floats
        __m256 v256 = _mm256_load_ps(avx2_result);
        v256 = _mm256_fmadd_ps(v256, mul256, add256);
        _mm256_store_ps(avx2_result, v256);

        // AVX-512: process all 16 floats
        __m512 v512 = _mm512_load_ps(avx512_result);
        v512 = _mm512_fmadd_ps(v512, mul512, add512);
        _mm512_store_ps(avx512_result, v512);

        benchmark::DoNotOptimize(avx2_result);
        benchmark::DoNotOptimize(avx512_result);
    }

    // Verify first 8 elements match
    bool match = true;
    for (int i = 0; i < 8; ++i) {
        if (std::abs(avx2_result[i] - avx512_result[i]) > 0.0001f) {
            match = false;
            break;
        }
    }

    state.counters["Correct"] = match ? 1.0 : 0.0;
}
BENCHMARK(BM_AVX512_Correctness_Check);

// ============================================================================
// Main: Print CPU info before benchmarks
// ============================================================================

int main(int argc, char** argv) {
    printf("==============================================\n");
    printf("AVX-512 Compute Throughput Validation\n");
    printf("==============================================\n");
    printf("CPU: AMD Ryzen 9 9900X (Zen 5)\n");
    printf("Expected: AVX-512 via 256-bit double-pumping\n");
    printf("L1 Buffer: %zu KB (%zu floats)\n", L1_BUFFER_SIZE / 1024, L1_FLOAT_COUNT);
    printf("FMAs per element: %d\n", FMAS_PER_ELEMENT);
    printf("==============================================\n\n");

    printf("TEST A: Pure in-register FMA throughput\n");
    printf("  - 8 independent accumulators\n");
    printf("  - No memory access in timed loop\n");
    printf("  - Measures FMA throughput, not latency\n\n");

    printf("TEST B: L1-resident high arithmetic intensity\n");
    printf("  - 32KB working set (fits L1)\n");
    printf("  - %d FMAs per loaded element\n", FMAS_PER_ELEMENT);
    printf("  - Compute-bound, not memory-bound\n\n");

    printf("VERIFICATION:\n");
    printf("  - Disassemble to confirm zmm registers for AVX-512\n");
    printf("  - dumpbin /disasm avx512_compute_validation.exe | findstr zmm\n\n");

    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}
