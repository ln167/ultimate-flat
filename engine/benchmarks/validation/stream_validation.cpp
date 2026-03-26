// ============================================================================
// STREAM Benchmark - Industry Standard Memory Bandwidth Validation
// ============================================================================
//
// DEMONSTRATES:
// - Empirical memory bandwidth measurement with Highway SIMD dispatch
// - Comparison against theoretical peak (45-65% expected for STREAM)
// - Portable SIMD: Same binary uses AVX-512, AVX2, or SSE depending on CPU
//
// HIGHWAY DYNAMIC DISPATCH:
// This file uses Highway's foreach_target.h to compile multiple SIMD versions.
// At runtime, HWY_DYNAMIC_DISPATCH selects the best available (AVX-512, AVX2, etc.)
//
// ============================================================================

// Highway foreach_target setup - must come before any includes
// Dynamic dispatch: compiles multiple SIMD versions, selects best at runtime
#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "stream_validation.cpp"
#include "hwy/foreach_target.h"
#include "hwy/highway.h"

// These headers are safe to include multiple times
#include <benchmark/benchmark.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

// Constants defined only once (HWY_ONCE is defined only on first pass)
#if HWY_ONCE
namespace {
constexpr size_t STREAM_ARRAY_SIZE = 8 * 1024 * 1024; // 8M elements = 32MB per array
}
#else
namespace {
// Forward declaration for subsequent passes
extern const size_t STREAM_ARRAY_SIZE;
} // namespace
#endif

// ============================================================================
// Highway SIMD Kernels - compiled once per target (SSE2, AVX2, AVX-512, etc.)
// ============================================================================

HWY_BEFORE_NAMESPACE();
namespace stream_validation {
namespace HWY_NAMESPACE {

namespace hn = hwy::HWY_NAMESPACE;

// STREAM Copy: c[i] = a[i]
void StreamCopy(float* HWY_RESTRICT c, const float* HWY_RESTRICT a, size_t n) {
    const hn::ScalableTag<float> d;
    const size_t N = hn::Lanes(d);

    size_t i = 0;
    for (; i + N <= n; i += N) {
        const auto va = hn::Load(d, a + i);
        hn::Store(va, d, c + i);
    }
    // Handle remainder
    for (; i < n; ++i) {
        c[i] = a[i];
    }
}

// STREAM Scale: b[i] = scalar * c[i]
void StreamScale(float* HWY_RESTRICT b, const float* HWY_RESTRICT c, float scalar, size_t n) {
    const hn::ScalableTag<float> d;
    const size_t N = hn::Lanes(d);
    const auto vscalar = hn::Set(d, scalar);

    size_t i = 0;
    for (; i + N <= n; i += N) {
        const auto vc = hn::Load(d, c + i);
        hn::Store(hn::Mul(vscalar, vc), d, b + i);
    }
    for (; i < n; ++i) {
        b[i] = scalar * c[i];
    }
}

// STREAM Add: c[i] = a[i] + b[i]
void StreamAdd(float* HWY_RESTRICT c, const float* HWY_RESTRICT a, const float* HWY_RESTRICT b,
               size_t n) {
    const hn::ScalableTag<float> d;
    const size_t N = hn::Lanes(d);

    size_t i = 0;
    for (; i + N <= n; i += N) {
        const auto va = hn::Load(d, a + i);
        const auto vb = hn::Load(d, b + i);
        hn::Store(hn::Add(va, vb), d, c + i);
    }
    for (; i < n; ++i) {
        c[i] = a[i] + b[i];
    }
}

// STREAM Triad: a[i] = b[i] + scalar * c[i]  (PRIMARY BENCHMARK)
void StreamTriad(float* HWY_RESTRICT a, const float* HWY_RESTRICT b, const float* HWY_RESTRICT c,
                 float scalar, size_t n) {
    const hn::ScalableTag<float> d;
    const size_t N = hn::Lanes(d);
    const auto vscalar = hn::Set(d, scalar);

    size_t i = 0;
    for (; i + N <= n; i += N) {
        const auto vb = hn::Load(d, b + i);
        const auto vc = hn::Load(d, c + i);
        // a[i] = b[i] + scalar * c[i]  =>  MulAdd(scalar, c, b)
        hn::Store(hn::MulAdd(vscalar, vc, vb), d, a + i);
    }
    for (; i < n; ++i) {
        a[i] = b[i] + scalar * c[i];
    }
}

} // namespace HWY_NAMESPACE
} // namespace stream_validation
HWY_AFTER_NAMESPACE();

// ============================================================================
// Dynamic dispatch exports - only compiled once (HWY_ONCE)
// ============================================================================

#if HWY_ONCE
namespace stream_validation {

// Export function pointers for dynamic dispatch
HWY_EXPORT(StreamCopy);
HWY_EXPORT(StreamScale);
HWY_EXPORT(StreamAdd);
HWY_EXPORT(StreamTriad);

// Dispatch functions - select best SIMD at runtime
void StreamCopyDispatch(float* c, const float* a, size_t n) {
    HWY_DYNAMIC_DISPATCH(StreamCopy)(c, a, n);
}

void StreamScaleDispatch(float* b, const float* c, float scalar, size_t n) {
    HWY_DYNAMIC_DISPATCH(StreamScale)(b, c, scalar, n);
}

void StreamAddDispatch(float* c, const float* a, const float* b, size_t n) {
    HWY_DYNAMIC_DISPATCH(StreamAdd)(c, a, b, n);
}

void StreamTriadDispatch(float* a, const float* b, const float* c, float scalar, size_t n) {
    HWY_DYNAMIC_DISPATCH(StreamTriad)(a, b, c, scalar, n);
}

} // namespace stream_validation

// ============================================================================
// Benchmarks - using dispatch functions
// ============================================================================

static void BM_STREAM_Copy(benchmark::State& state) {
    std::vector<float> a_vec(STREAM_ARRAY_SIZE, 1.0f);
    std::vector<float> c_vec(STREAM_ARRAY_SIZE, 0.0f);

    float* a = a_vec.data();
    float* c = c_vec.data();

    for (auto _ : state) {
        stream_validation::StreamCopyDispatch(c, a, STREAM_ARRAY_SIZE);
        benchmark::DoNotOptimize(c);
        benchmark::ClobberMemory();
    }

    size_t bytes = STREAM_ARRAY_SIZE * sizeof(float) * 2;
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(bytes));
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(STREAM_ARRAY_SIZE));
}
BENCHMARK(BM_STREAM_Copy);

static void BM_STREAM_Scale(benchmark::State& state) {
    std::vector<float> b_vec(STREAM_ARRAY_SIZE, 0.0f);
    std::vector<float> c_vec(STREAM_ARRAY_SIZE, 1.0f);
    const float scalar = 3.0f;

    float* b = b_vec.data();
    float* c = c_vec.data();

    for (auto _ : state) {
        stream_validation::StreamScaleDispatch(b, c, scalar, STREAM_ARRAY_SIZE);
        benchmark::DoNotOptimize(b);
        benchmark::ClobberMemory();
    }

    size_t bytes = STREAM_ARRAY_SIZE * sizeof(float) * 2;
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(bytes));
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(STREAM_ARRAY_SIZE));
}
BENCHMARK(BM_STREAM_Scale);

static void BM_STREAM_Add(benchmark::State& state) {
    std::vector<float> a_vec(STREAM_ARRAY_SIZE, 1.0f);
    std::vector<float> b_vec(STREAM_ARRAY_SIZE, 2.0f);
    std::vector<float> c_vec(STREAM_ARRAY_SIZE, 0.0f);

    float* a = a_vec.data();
    float* b = b_vec.data();
    float* c = c_vec.data();

    for (auto _ : state) {
        stream_validation::StreamAddDispatch(c, a, b, STREAM_ARRAY_SIZE);
        benchmark::DoNotOptimize(c);
        benchmark::ClobberMemory();
    }

    size_t bytes = STREAM_ARRAY_SIZE * sizeof(float) * 3;
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(bytes));
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(STREAM_ARRAY_SIZE));
}
BENCHMARK(BM_STREAM_Add);

static void BM_STREAM_Triad(benchmark::State& state) {
    std::vector<float> a_vec(STREAM_ARRAY_SIZE, 0.0f);
    std::vector<float> b_vec(STREAM_ARRAY_SIZE, 1.0f);
    std::vector<float> c_vec(STREAM_ARRAY_SIZE, 2.0f);
    const float scalar = 3.0f;

    float* a = a_vec.data();
    float* b = b_vec.data();
    float* c = c_vec.data();

    for (auto _ : state) {
        stream_validation::StreamTriadDispatch(a, b, c, scalar, STREAM_ARRAY_SIZE);
        benchmark::DoNotOptimize(a);
        benchmark::ClobberMemory();
    }

    size_t bytes = STREAM_ARRAY_SIZE * sizeof(float) * 3;
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(bytes));
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) *
                            static_cast<int64_t>(STREAM_ARRAY_SIZE));
}
BENCHMARK(BM_STREAM_Triad);

// Custom main to log Highway target before benchmarks
int main(int argc, char** argv) {
    // Pre-cache CPU detection (avoids first-call overhead)
    hwy::GetChosenTarget().Update(hwy::SupportedTargets());

    // Log chosen SIMD target
    printf("=== STREAM Benchmark with Highway SIMD ===\n");
    printf("Highway target: %s\n", hwy::TargetName(HWY_STATIC_TARGET));
    printf("Supported targets: 0x%llx\n", static_cast<unsigned long long>(hwy::SupportedTargets()));
    printf("Array size: %zu elements (%.1f MB per array)\n", STREAM_ARRAY_SIZE,
           static_cast<double>(STREAM_ARRAY_SIZE * sizeof(float)) / (1024.0 * 1024.0));
    printf("Working set: %.1f MB (3 arrays)\n",
           static_cast<double>(STREAM_ARRAY_SIZE * sizeof(float) * 3) / (1024.0 * 1024.0));
    printf("==========================================\n\n");

    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}

#endif // HWY_ONCE
