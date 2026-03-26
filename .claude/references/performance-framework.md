# Performance Framework — The Five Multipliers

Detailed reference for Casey Muratori's systematic performance optimization approach.
For the compact optimization order, see `.claude/rules/performance-philosophy.md`.

## The Five Multipliers

Performance-aware programming follows Casey Muratori's systematic approach. There are **five fundamental ways** to make code faster, and **the order you apply them matters**.

### 1. WASTE (Instruction Reduction) - Up to 100x gains

**Goal:** Do less work by choosing better algorithms and eliminating unnecessary operations.

**Why it matters:** Going from O(n^2) to O(n) gives 100x speedup with 10,000 items. No amount of micro-optimization can fix a bad algorithm.

**Game-specific examples:**
- **Spatial partitioning** — O(n) collision detection vs O(n^2) brute force
- **Bond coloring** — 6-color scheme enables parallel solve without atomics
- **Skip broken bonds** — branch early instead of computing unused corrections
- **Connectivity scan gating** — only run flood fill when bonds actually broke

**Example:**
```cpp
// WRONG: O(n^2) collision detection with 1000 units = 500,000 checks
for (int i = 0; i < count; ++i)
    for (int j = i+1; j < count; ++j)
        check_collision(units[i], units[j]);

// CORRECT: O(n) with spatial grid = ~10 checks per unit
SpatialGrid grid(CELL_SIZE);
update_grid(&grid, units);
for (auto& [cell, ids] : grid.cells)
    check_collisions_in_cell(ids);
```

### 2. IPC/ILP (Instruction-Level Parallelism) - 2-4x gains

**Goal:** Make instructions execute faster by breaking dependency chains.

**How:** Modern CPUs can execute multiple instructions per cycle IF they're independent. Dependency chains force sequential execution.

**Technique:** Multiple accumulators, loop unrolling, interleaved operations.

**Example:**
```cpp
// BAD: Dependency chain (each add waits for previous)
float sum = 0.0f;
for (int i = 0; i < count; i++)
    sum += data[i];  // ~0.33 adds/cycle (CPU starved)

// GOOD: Multiple accumulators (all independent)
float sum0 = 0.0f, sum1 = 0.0f, sum2 = 0.0f, sum3 = 0.0f;
for (int i = 0; i < count; i += 4) {
    sum0 += data[i+0]; sum1 += data[i+1];
    sum2 += data[i+2]; sum3 += data[i+3];
}
float sum = sum0 + sum1 + sum2 + sum3;  // ~2.0 adds/cycle (4x better!)
```

**WARNING:** Loop unrolling WITHOUT breaking dependency chains is useless. Unrolling 4x but still using a single accumulator gives zero IPC benefit — the dependency chain length is unchanged. Casey measured this: Unroll4Scalar performed identically to Unroll2Scalar. Unrolling only helps when combined with independent operations.

**When to use:** Hot loops (>10% of frame), simple arithmetic, CPU-bound code.
**When NOT to use:** Already using SIMD, memory-bound code, complex branching.

**Understanding the hardware:** Modern x86 CPUs have ~100-300 physical registers behind 16 named registers, mapped by the Register Alias Table (RAT). This eliminates false dependencies from register name reuse. Register-to-register MOV is effectively free (pointer redirect). This is why multiple accumulators work: the CPU maps them to independent physical registers.

### 3. SIMD (Data-Level Parallelism) - 4-8x gains

**Goal:** Process multiple data elements with one instruction.

**This project:** SSE4 minimum (4 floats per instruction). AVX2 available via explicit intrinsics (8 floats).

**Key insight:** SIMD's primary benefit is reducing front-end overhead (instruction fetch, decode, micro-op generation), not arithmetic time. One SIMD add replaces 4-8 scalar adds worth of decode/dispatch overhead. This is why real SIMD gains are often 3x from 4-wide rather than the theoretical 4x.

SIMD multiplies IPC gains (2x IPC + 4x SIMD = up to 8x), but real-world performance is capped by cache behavior and memory bandwidth.

**IMPORTANT:** A single SIMD accumulator has the SAME dependency chain problem as a single scalar accumulator. You need multiple SIMD accumulators to saturate execution units. Casey measured: single SSE ~3x, quad SSE accumulators ~6-8x over scalar.

See `.claude/references/simd-patterns.md` for full SIMD reference.

### 4. CACHING (Memory Hierarchy Optimization) - 10-50x gains

**Goal:** Keep data in fast memory (L1/L2/L3) instead of slow RAM.

**Memory hierarchy (typical modern x86 CPU):**
```
L1 Cache:  32-48 KB   - Per core, ~4 cycle latency
L2 Cache:  256KB-1MB  - Per core, ~12 cycle latency
L3 Cache:  16-64 MB   - Shared, ~40-50 cycle latency
Main RAM:  DDR4/DDR5  - ~80-100ns (~400+ cycles)

Cache miss penalty: ~100x slower than L1 hit!
```

**Critical patterns:**
- **Hot/Cold splitting** — Separate frequently-accessed data from rarely-accessed
- **SoA layout** — Better cache line utilization for batch processing
- **Working set** — Keep active data smaller than L3 when possible

**Working set analysis (MFD solver):**
```cpp
// 64^3 grid = 262,144 cells
// SolverState = 10 floats/cell (px,py,pz,prev_px,prev_py,prev_pz,vx,vy,vz,inv_mass)
size_t solver_data = 262144 * 10 * sizeof(float);  // ~10 MB
// Fits comfortably in L3 (16-64 MB typical)
// With 32^3 grid (~32K cells) = ~1.3 MB, fits in L2!

// BondSystem: ~7 floats + 2 uint32 per bond, ~3 bonds/cell
size_t bond_data = 262144 * 3 * (7*4 + 2*4);  // ~28 MB
// Still fits in L3 for most CPUs
```

See `.claude/references/data-layout.md` for full cache and data layout reference.

### 5. MULTITHREADING (Core-Level Parallelism) - Nx gains (N = core count)

**Goal:** Use all CPU cores to parallelize work.

**This project:** SolverWorkers spin-wait pool for solver dispatch + engine jobs.h for coarse tasks.

**Super-linear scaling:** With multithreading + caching, you can get >4x speedup on 4 cores!
Casey measured: 4 threads on L2-bound data gave **7x** speedup (not 4x) — each thread's quarter-share fit in L1, upgrading from L2-speed to L1-speed access. Super-linear scaling occurs when threading moves data *up* the cache hierarchy.

**CAVEAT:** Main memory bandwidth is shared across all cores and does NOT scale linearly. Casey measured: 4 cores barely doubled bandwidth vs 1 core on RAM-bound workloads. Memory-bound workloads see diminishing returns from threading. Ensure data fits in per-core caches (L1/L2) for threading to deliver near-linear speedup.

## The Optimization Order (CRITICAL!)

**ALWAYS optimize in this order:**

1. **WASTE first** — Biggest gains (10-100x possible)
   - Profile to find bottleneck
   - Check algorithm: Can we do less work?
   - Fix O(n^2) -> O(n) before micro-optimizing

2. **CACHING second** — Large gains (10-50x possible)
   - Is data layout cache-friendly?
   - Hot/cold separation needed?
   - Can we reduce working set?

3. **SIMD/ILP third** — Moderate gains (2-8x possible)
   - Can we vectorize (SIMD)?
   - Can we break dependency chains (ILP)?
   - Only worth it if cache-friendly already

4. **MULTITHREADING last** — Multiplies everything (Nx, N=core count, potentially super-linear)
   - Can work be split across cores?
   - Is there enough work to justify overhead?
   - Parallelism multiplies all previous gains
   - Consumer: 4-16x typical. Server: up to 96x+. Single-threaded on 96 cores = using 1% of compute.

**Why this order?**
- Waste reduction has highest ROI (100x beats 4x)
- No point vectorizing cache misses (SIMD needs cache-friendly data)
- No point parallelizing slow algorithms (fix algorithm first)
- Multithreading multiplies whatever you already have (make "whatever" fast first)

**Practical workflow:**
```cpp
// 1. WASTE - Profile: solver is 60% of frame time
// 2. WASTE - Gate connectivity scan: only run if bonds broke -> skip 80% of frames
// 3. CACHING - SoA layout for SolverState (px/py/pz arrays) -> 2x faster
// 4. SIMD - SSE4 4-wide bond processing -> 1.5-2x faster
// 5. MULTITHREADING - 6-color parallel GS across cores -> 5-7x faster
// Total: significant multiplicative improvement
```

**Common mistake:** Starting with SIMD/multithreading before fixing algorithms.
- "My O(n^2) code is slow, let me add SIMD!" = Still O(n^2), just 4x faster O(n^2)
- **Fix the algorithm FIRST**, then apply multipliers

## Estimation Before Coding

Before optimizing, estimate theoretical throughput: `bytes_processed / cache_bandwidth = minimum possible time`. Compare measured time against this estimate.

```
MFD solver example:
  800K bonds * 36 bytes/bond = 28 MB per substep
  L3 bandwidth ~40 GB/s = 0.7 ms minimum per substep
  If measured substep = 1.4 ms → you're 2x from theoretical (good, diminishing returns ahead)
  If measured substep = 35 ms → you're 50x off (major algorithmic or cache problem to find)
```

Without estimation, you have zero situational awareness. You don't know if optimization effort targets a 2x gap or a 50x gap.

## Performance Measurement is Mandatory

**You cannot optimize without measuring.**

### Tools (use the right one)
- **RDTSC** (engine's `PROFILE_SCOPE`): cycle-accurate, ~20 cycle overhead. Use for micro-benchmarks. See `engine/guides/development/profiling.md`
- **Google Benchmark**: empirical comparison testing. See `engine/guides/development/benchmarking.md`
- **Do NOT use `std::chrono` or QueryPerformanceCounter for micro-benchmarks**: QPC has ~microsecond resolution, throwing away 2 orders of magnitude of precision vs RDTSC. Use QPC/chrono only for frame-level or user-facing timing.

### Take MINIMUM, Not Average
Take the *minimum* time across many runs, not the average. The minimum represents your code's true best-case throughput, uncontaminated by OS scheduling, context switches, and interrupts. The average conflates your code's performance with external noise.

**Repetition testing:** Run repeatedly, track minimum, reset trial timer whenever a new minimum is found, stop when the minimum stabilizes.

### Always Measure Throughput (GB/s), Not Just Time
"It runs in 9 seconds" is meaningless. Express as: `data_processed / elapsed = throughput`. Compare against hardware limits (L1 ~100 GB/s/core, L2 ~50 GB/s/core, RAM ~40-90 GB/s system).

### Compare Profiled vs Unprofiled
Profiling instrumentation can cause 2-3x slowdown if applied indiscriminately (Casey measured 3x from profiling every recursive function). Only instrument suspected bottlenecks. The engine's `PROFILE_SCOPE` has a compile-time kill switch; verify it's disabled in final measurement builds.

**The rule:** Profile -> Optimize -> Measure -> Verify improvement

## Budgets and Backpressure (Mandatory)

Every system that can generate unbounded work must have:
- a **per-frame budget** (time or count)
- a **queue limit**
- **backpressure behavior** (drop, defer, LOD, stub)

| System | Budget | Backpressure |
|--------|--------|--------------|
| Bond solve iterations | num_iterations (4-40) | Increase if parallel solver has budget |
| Entity promotions | MAX_PROMOTIONS_PER_FRAME | Queue, prioritize by detachment size |
| Connectivity scans | 1 per substep | Defer if no bonds broke this substep |
| Debug draw | Max lines/verts | Drop oldest, increment counter |

**Rule:** If a system can generate unbounded work, it will eventually blow your frame budget. Define limits upfront.

## Mental Models for Diagnosing Bottlenecks

### Latency vs Throughput
Latency = time for ONE item through the pipeline. Throughput = items per unit time. They are independent.
- A float add has ~4 cycle latency but 1/cycle throughput
- With one dependency chain: latency-bound at ~0.25 adds/cycle
- With 4 independent chains: throughput-bound at ~4 adds/cycle
- **Bottleneck = max(longest dependency chain latency, highest execution unit utilization)**

### Front End vs Back End
When a hot loop is slow, determine whether the bottleneck is:
- **Front end** (not enough micro-ops flowing): branch misprediction (~14 cycle penalty), instruction cache misses, decode stalls, code misalignment. **Fixes:** reduce branches, align loops, simplify decode.
- **Back end** (not enough execution throughput): dependency chains, execution port contention, cache misses. **Fixes:** break dependency chains, use multiple accumulators, reduce memory latency, use SIMD.

### Bandwidth vs Compute Bound
A loop doing very little work per element (simple add) is bandwidth-bound: CPU starved waiting for data. A loop doing heavy math per element is compute-bound. The ratio determines which optimizations (caching vs IPC/SIMD) have the most impact.

## Quick Reference Checklist

When implementing a new system:

- [ ] Does this system process many items (100+)? -> Use SoA
- [ ] Is data accessed randomly? -> Use AoS
- [ ] Can operations be batched? -> Consider SIMD (SSE4/AVX2 available)
- [ ] Is data temporary (frame lifetime)? -> Use arena allocator
- [ ] Are components >64 bytes? -> Split into hot/cold data
- [ ] Is alignment correct for SIMD? -> Use unaligned loads by default, aligned when proven
- [ ] Can work be parallelized? -> Consider SolverWorkers or engine jobs.h
