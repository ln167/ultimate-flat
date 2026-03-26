#include <benchmark/benchmark.h>
#include <vector>

// ============================================================================
// Instruction Latency Benchmark - Agner Fog Table Validation
// ============================================================================
//
// DEMONSTRATES:
// - Empirical validation of instruction latencies
// - Comparison against Agner Fog's authoritative instruction tables
// - Dependency chain pattern to measure latency (not throughput)
//
// METHODOLOGY:
// - Create dependency chain: x = x + 1 (each operation depends on previous)
// - Forces CPU to execute sequentially (cannot parallelize)
// - Measures latency: cycles from input ready to output available
//
// CONTRAST WITH THROUGHPUT:
// - Latency: How many cycles ONE instruction takes (dependency chain)
// - Throughput: How many instructions/cycle (independent operations)
//
// OFFICIAL REFERENCE:
// - Agner Fog: Instruction Tables (www.agner.org/optimize/instruction_tables.pdf)
// - Intel Optimization Manual: Instruction Latency and Throughput
//
// EXPECTED LATENCIES (Intel Skylake / AMD Zen 2+):
// - Integer ADD: 1 cycle
// - Integer MUL: 3 cycles
// - Float ADD: 4 cycles
// - Float MUL: 4 cycles
// - Float DIV: 10-13 cycles
//
// ============================================================================

// ============================================================================
// Integer ADD Latency: Expected 1 cycle (Skylake/Zen)
// ============================================================================
// Operation: x = x + 1
// Dependency chain ensures sequential execution
// Expected: 1000 iterations * 1 cycle/iteration = 1000 cycles total

static void BM_Instruction_ADD(benchmark::State& state) {
    volatile int x = 1;

    for (auto _ : state) {
        // Dependency chain: each add depends on previous result
        // Compiler cannot optimize this away due to volatile
        for (int i = 0; i < 1000; i++) {
            x = x + 1;
        }
        benchmark::DoNotOptimize(x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Instruction_ADD);

// ============================================================================
// Integer MUL Latency: Expected 3 cycles (Skylake)
// ============================================================================
// Operation: x = x * 3
// Expected: 1000 iterations * 3 cycles/iteration = 3000 cycles total

static void BM_Instruction_MUL(benchmark::State& state) {
    volatile int x = 2;

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            x = x * 3;
        }
        benchmark::DoNotOptimize(x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Instruction_MUL);

// ============================================================================
// Floating-Point ADD Latency: Expected 4 cycles (Skylake)
// ============================================================================
// Operation: x = x + 1.0f
// Expected: 1000 iterations * 4 cycles/iteration = 4000 cycles total

static void BM_Instruction_FADD(benchmark::State& state) {
    volatile float x = 1.0f;

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            x = x + 1.0f;
        }
        benchmark::DoNotOptimize(x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Instruction_FADD);

// ============================================================================
// Floating-Point MUL Latency: Expected 4 cycles (Skylake)
// ============================================================================
// Operation: x = x * 1.1f
// Expected: 1000 iterations * 4 cycles/iteration = 4000 cycles total

static void BM_Instruction_FMUL(benchmark::State& state) {
    volatile float x = 1.1f;

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            x = x * 1.1f;
        }
        benchmark::DoNotOptimize(x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Instruction_FMUL);

// ============================================================================
// Floating-Point DIV Latency: Expected 10-13 cycles (Skylake)
// ============================================================================
// Operation: x = x / 1.1f
// Division is much slower than add/mul
// Expected: 1000 iterations * ~13 cycles/iteration = 13000 cycles total

static void BM_Instruction_FDIV(benchmark::State& state) {
    volatile float x = 1000.0f;

    for (auto _ : state) {
        for (int i = 0; i < 1000; i++) {
            x = x / 1.1f;
        }
        benchmark::DoNotOptimize(x);
    }

    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Instruction_FDIV);

// ============================================================================
// VALIDATION CRITERIA:
// ============================================================================
//
// Compare measured latency against Agner Fog tables:
//
// | Instruction | Expected (Skylake) | Measured | Error % | Status |
// |-------------|--------------------|----------|---------|--------|
// | ADD         | 1 cycle            | ?        | <10%    | ?      |
// | MUL         | 3 cycles           | ?        | <10%    | ?      |
// | FADD        | 4 cycles           | ?        | <10%    | ?      |
// | FMUL        | 4 cycles           | ?        | <10%    | ?      |
// | FDIV        | 10-13 cycles       | ?        | <15%    | ?      |
//
// To calculate latency from benchmark output:
// 1. Get time/iteration from benchmark (ns)
// 2. Convert to cycles: cycles = time_ns * (CPU_freq_GHz)
// 3. Divide by number of iterations (1000)
// 4. Result = cycles per operation
//
// Example @ 4GHz:
// - BM_Instruction_ADD: 250 ns/iteration
//   → 250 * 4 = 1000 cycles
//   → 1000 / 1000 = 1.0 cycle/operation ✅ Matches expected!
//
// - BM_Instruction_MUL: 750 ns/iteration
//   → 750 * 4 = 3000 cycles
//   → 3000 / 1000 = 3.0 cycles/operation ✅ Matches expected!
//
// - BM_Instruction_FDIV: 3250 ns/iteration
//   → 3250 * 4 = 13000 cycles
//   → 13000 / 1000 = 13.0 cycles/operation ✅ Matches expected!
//
// VARIANCE TOLERANCE:
// - <10% error: PASS - instruction latency validated
// - 10-20% error: ACCEPTABLE - some measurement noise
// - >20% error: FAIL - investigate (compiler optimization, turbo boost, etc.)
//
// TROUBLESHOOTING:
// - If latency is too low: Compiler optimized away the loop
//   → Ensure 'volatile' keyword is used
//   → Use benchmark::DoNotOptimize
//
// - If variance is high (>20%): Thermal throttling or background processes
//   → Run in Release mode with /Ox optimization
//   → Close background applications
//   → Check CPU frequency is stable (disable turbo boost)
//
// REFERENCES:
// - Agner Fog: www.agner.org/optimize/instruction_tables.pdf (Table 10)
// - Intel Optimization Manual: Appendix C (Instruction Latency and Throughput)
// - uops.info: https://www.uops.info/ (empirical instruction data)
//
// ============================================================================

BENCHMARK_MAIN();
