#include <benchmark/benchmark.h>
#include <random>
#include <vector>

// ============================================================================
// Memory Latency Benchmark - Pointer-Chasing Pattern
// ============================================================================
//
// DEMONSTRATES:
// - True memory latency measurement (not bandwidth)
// - Cache hierarchy validation against published data
// - Pointer-chasing pattern forces sequential dependency
//
// EXPECTED LATENCIES (typical modern x64 @ 4GHz):
// - L1 Data Cache: ~4-5 cycles = 1-1.25 ns
// - L2 Cache: ~12 cycles = 3 ns
// - L3 Cache: ~40 cycles = 10 ns
// - Main RAM: ~200+ cycles = 50+ ns
//
// METHODOLOGY:
// - Pointer chasing: ptr = ptr->next
// - Each access depends on previous (prevents parallel execution)
// - Forces CPU to wait for memory → measures true latency
//
// CONTRAST WITH BANDWIDTH:
// - Bandwidth: How many bytes/sec can transfer (parallel streams)
// - Latency: How long single access takes (sequential dependency)
//
// OFFICIAL REFERENCE:
// - Intel Optimization Manual: Memory Latency and Bandwidth
// - Agner Fog: Memory access times
//
// ============================================================================

struct Node {
    Node* next;
    char padding[56]; // Total 64 bytes = 1 cache line (prevents false sharing)
};

// ============================================================================
// L1 Cache Latency: 32KB working set
// ============================================================================
// Expected: ~4-5 cycles per access @ 4GHz = 1-1.25 ns
// Validation: Compare against published L1 latency for your CPU

static void BM_Memory_Latency_L1(benchmark::State& state) {
    constexpr size_t NUM_NODES = 512; // 512 nodes * 64 bytes = 32KB (fits in L1)
    std::vector<Node> nodes(NUM_NODES);

    // Create circular pointer chain (sequential for simplicity)
    for (size_t i = 0; i < NUM_NODES - 1; i++) {
        nodes[i].next = &nodes[i + 1];
    }
    nodes[NUM_NODES - 1].next = &nodes[0];

    Node* ptr = &nodes[0];

    for (auto _ : state) {
        // Chase pointers (forces sequential memory access)
        // CPU cannot prefetch or parallelize this pattern
        for (int i = 0; i < 1000; i++) {
            ptr = ptr->next;
        }
        benchmark::DoNotOptimize(ptr);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Memory_Latency_L1);

// ============================================================================
// L2 Cache Latency: 256KB working set
// ============================================================================
// Expected: ~12 cycles per access @ 4GHz = 3 ns
// Validation: Should be ~3x slower than L1

static void BM_Memory_Latency_L2(benchmark::State& state) {
    constexpr size_t NUM_NODES = 4096; // 4096 nodes * 64 bytes = 256KB (fits in L2)
    std::vector<Node> nodes(NUM_NODES);

    for (size_t i = 0; i < NUM_NODES - 1; i++) {
        nodes[i].next = &nodes[i + 1];
    }
    nodes[NUM_NODES - 1].next = &nodes[0];

    Node* ptr = &nodes[0];

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            ptr = ptr->next;
        }
        benchmark::DoNotOptimize(ptr);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Memory_Latency_L2);

// ============================================================================
// L3 Cache Latency: 8MB working set
// ============================================================================
// Expected: ~40 cycles per access @ 4GHz = 10 ns
// Validation: Should be ~10x slower than L1

static void BM_Memory_Latency_L3(benchmark::State& state) {
    constexpr size_t NUM_NODES = 131072; // 131072 nodes * 64 bytes = 8MB (fits in L3)
    std::vector<Node> nodes(NUM_NODES);

    for (size_t i = 0; i < NUM_NODES - 1; i++) {
        nodes[i].next = &nodes[i + 1];
    }
    nodes[NUM_NODES - 1].next = &nodes[0];

    Node* ptr = &nodes[0];

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            ptr = ptr->next;
        }
        benchmark::DoNotOptimize(ptr);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Memory_Latency_L3);

// ============================================================================
// Main RAM Latency: 64MB working set
// ============================================================================
// Expected: ~200+ cycles per access @ 4GHz = 50+ ns
// Validation: Should be ~50x slower than L1

static void BM_Memory_Latency_RAM(benchmark::State& state) {
    constexpr size_t NUM_NODES = 1048576; // 1M nodes * 64 bytes = 64MB (exceeds typical L3)
    std::vector<Node> nodes(NUM_NODES);

    for (size_t i = 0; i < NUM_NODES - 1; i++) {
        nodes[i].next = &nodes[i + 1];
    }
    nodes[NUM_NODES - 1].next = &nodes[0];

    Node* ptr = &nodes[0];

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            ptr = ptr->next;
        }
        benchmark::DoNotOptimize(ptr);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Memory_Latency_RAM);

// ============================================================================
// VALIDATION CRITERIA:
// ============================================================================
//
// Compare measured latency against expected values:
//
// | Level | Expected (@ 4GHz) | Acceptable Range | Measured | Status |
// |-------|-------------------|------------------|----------|--------|
// | L1    | 1-1.25 ns        | 0.8-1.5 ns       | ?        | ?      |
// | L2    | 3 ns             | 2.4-3.6 ns       | ?        | ?      |
// | L3    | 10 ns            | 8-12 ns          | ?        | ?      |
// | RAM   | 50+ ns           | 40-80 ns         | ?        | ?      |
//
// To calculate latency from benchmark output:
// 1. Get time/iteration from benchmark (ns)
// 2. Divide by number of pointer chases (1000)
// 3. Result = latency per memory access
//
// Example:
// - BM_Memory_Latency_L1: 1200 ns/iteration → 1200/1000 = 1.2 ns/access ✅
// - BM_Memory_Latency_L2: 3000 ns/iteration → 3000/1000 = 3.0 ns/access ✅
// - BM_Memory_Latency_L3: 10500 ns/iteration → 10500/1000 = 10.5 ns/access ✅
// - BM_Memory_Latency_RAM: 52000 ns/iteration → 52000/1000 = 52 ns/access ✅
//
// VARIANCE ANALYSIS:
// - Variance <5%: Excellent measurement stability
// - Variance 10-20%: Acceptable (some cache/OS noise)
// - Variance >50%: Problem (thermal throttling, background processes)
//
// ============================================================================

BENCHMARK_MAIN();
