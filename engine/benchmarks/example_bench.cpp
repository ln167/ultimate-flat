#include <algorithm>
#include <array>
#include <benchmark/benchmark.h>
#include <vector>

// ============================================================================
// Google Benchmark Examples - Introduction to Performance Testing
// ============================================================================
//
// DEMONSTRATES:
// - How to use Google Benchmark framework (see benchmarking.md)
// - Empirical testing methodology: Don't guess, measure!
// - Common patterns: comparing implementations, testing across sizes
//
// PRINCIPLES TAUGHT:
// 1. Always measure, never assume
//    - Intuition is often wrong about performance
//    - Benchmarks provide empirical evidence
//    - Example: Is std::vector or std::array faster? Benchmark to know!
//
// 2. Compare alternatives fairly
//    - Same workload, different implementations
//    - Measure apples-to-apples
//    - Example: Manual loop vs STL algorithm
//
// 3. Test across input sizes
//    - Performance characteristics change with scale
//    - Small data: Different bottlenecks than large data
//    - Example: push_back with 8 vs 8192 elements
//
// 4. Use DoNotOptimize to prevent cheating
//    - Compiler might optimize away unused results
//    - benchmark::DoNotOptimize forces computation
//    - Ensures you're measuring real work
//
// EXPECTED RESULTS:
//
// BM_VectorSum         3 ns    // Vector overhead minimal for small size
// BM_ArraySum          3 ns    // Array no faster (both optimized same)
// Lesson: For small collections, no significant difference
//
// BM_ManualLoop        2 ns    // Direct iteration
// BM_STLCountIf        2 ns    // STL algorithm (same after optimization)
// Lesson: STL algorithms compile to same code as manual loops
//
// BM_VectorPushBack/8        20 ns    // Small allocation overhead
// BM_VectorPushBack/64       40 ns    // Linear scaling
// BM_VectorPushBack/512     200 ns    // Linear scaling
// BM_VectorPushBack/8192   2500 ns    // Linear scaling
// Lesson: push_back is O(n) with pre-reserve
//
// HOW TO USE THESE EXAMPLES:
// 1. Run: `build/release/benchmarks/example_bench.exe`
// 2. See how to structure benchmark functions
// 3. Learn benchmark::State loop pattern
// 4. Understand DoNotOptimize usage
// 5. See how to test across sizes with ->Range()
//
// REFERENCES:
// - benchmarking.md: Full Google Benchmark tutorial
// - CLAUDE.md: "Performance Measurement"
// - Google Benchmark docs: https://github.com/google/benchmark
//
// BEST PRACTICES DEMONSTRATED:
// ✅ Setup outside loop (doesn't get timed)
// ✅ for (auto _ : state) pattern for iterations
// ✅ DoNotOptimize to prevent optimization
// ✅ Comparing similar implementations
// ✅ Testing across input sizes with ->Range()
//
// COMMON MISTAKES AVOIDED:
// ❌ Setup inside loop (would be timed)
// ❌ Not using DoNotOptimize (compiler optimizes away)
// ❌ Comparing incomparable things
// ❌ Testing only one size
//
// ============================================================================

// Example 1: Compare std::vector vs std::array for small collections
static void BM_VectorSum(benchmark::State& state) {
    std::vector<int> vec = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    for (auto _ : state) {
        int sum = 0;
        for (int x : vec) {
            sum += x;
        }
        benchmark::DoNotOptimize(sum); // Prevent compiler from optimizing away
    }
    state.SetItemsProcessed(state.iterations() * vec.size());
    state.SetBytesProcessed(state.iterations() * vec.size() * sizeof(int));
}
BENCHMARK(BM_VectorSum);

static void BM_ArraySum(benchmark::State& state) {
    std::array<int, 10> arr = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    for (auto _ : state) {
        int sum = 0;
        for (int x : arr) {
            sum += x;
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(state.iterations() * arr.size());
    state.SetBytesProcessed(state.iterations() * arr.size() * sizeof(int));
}
BENCHMARK(BM_ArraySum);

// Example 2: Compare different algorithms
static void BM_ManualLoop(benchmark::State& state) {
    std::vector<int> data(1000);
    for (auto _ : state) {
        int count = 0;
        for (size_t i = 0; i < data.size(); i++) {
            if (data[i] > 500)
                count++;
        }
        benchmark::DoNotOptimize(count);
    }
    state.SetItemsProcessed(state.iterations() * data.size());
    state.SetBytesProcessed(state.iterations() * data.size() * sizeof(int));
}
BENCHMARK(BM_ManualLoop);

static void BM_STLCountIf(benchmark::State& state) {
    std::vector<int> data(1000);
    for (auto _ : state) {
        auto count = std::count_if(data.begin(), data.end(), [](int x) { return x > 500; });
        benchmark::DoNotOptimize(count);
    }
    state.SetItemsProcessed(state.iterations() * data.size());
    state.SetBytesProcessed(state.iterations() * data.size() * sizeof(int));
}
BENCHMARK(BM_STLCountIf);

// Example 3: Benchmark with different sizes
static void BM_VectorPushBack(benchmark::State& state) {
    for (auto _ : state) {
        std::vector<int> vec;
        vec.reserve(state.range(0)); // Pre-allocate
        for (int i = 0; i < state.range(0); i++) {
            vec.push_back(i);
        }
        benchmark::DoNotOptimize(vec);
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
    state.SetBytesProcessed(state.iterations() * state.range(0) * sizeof(int));
}
BENCHMARK(BM_VectorPushBack)->Range(8, 8 << 10); // Test from 8 to 8192 elements

BENCHMARK_MAIN();
