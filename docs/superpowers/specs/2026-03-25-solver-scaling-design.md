# Solver Scaling & Resolution Independence Design

## Problem Statement

The MFD prototype's bond yield force scales as `cell_size²` (cross-sectional area), which makes total fracture energy per unit area proportional to `cell_size`. Halving cell size halves fracture toughness. This produces C1-global force_ratio=0.63 and C1-local mass_ratio=0.54 — the same physical block behaves differently at different resolutions.

Additionally, the solver runs a single-threaded sequential Gauss-Seidel loop. At finer resolutions, longer constraint chains need more iterations to converge, but each iteration takes longer. Without parallelism, we can't afford enough iterations for resolution independence.

## Goal

Fix resolution-dependent fracture scaling, make the XPBD solver parallel and SIMD-accelerated, and build a benchmark tracking system to record historical performance data. After this work:

- C1-global force ratio: within 20% (currently 0.63)
- C1-local mass ratio: within 30% (currently 0.54)
- Solver throughput: ~10x faster (enabling 40+ iterations vs 4)
- All 73 existing unit tests: still PASS at cell_size=0.05m
- Benchmark history: recorded and comparable across runs

## Component 1: Peridynamic Fracture Energy Scaling

### Theory

Fracture energy G₀ (J/m²) is the energy required to create one square meter of new crack surface. It is a material constant that must NOT depend on discretization.

For our face-neighbor bond lattice:
- Bond stiffness: `k = E × Δx` where E is Young's modulus (Pa), Δx is cell_size (m)
- Bond yield force: `F = √(2 × G₀ × E × Δx³)` — derived from energy balance
- Energy per bond at failure: `F²/(2k) = G₀ × Δx²`
- Bonds crossing a plane per unit area: `1/Δx²`
- **Total fracture energy/area: G₀ × Δx² × 1/Δx² = G₀** (resolution-independent ✓)

### Dimensional Analysis

| Quantity | Formula | Units |
|----------|---------|-------|
| G₀ | material constant | J/m² = N/m |
| E | stiffness | Pa = N/m² |
| Δx | cell_size | m |
| G₀ × E | - | N²/m³ |
| G₀ × E × Δx³ | - | N² |
| √(2 × G₀ × E × Δx³) | F_yield | N ✓ |

### Backward Compatibility

G₀ is derived from existing material parameters at reference cell_size = 0.05m:

```
G₀ = yield_strength² × ref_cell / (2 × stiffness)
```

This ensures **identical behavior** at 0.05m cell_size. At other sizes, yield scales correctly.

| Material | stiffness (Pa) | yield (Pa) | G₀ (J/m²) | yield@0.05 (N) | yield@0.025 (N) |
|----------|---------------|------------|-----------|----------------|-----------------|
| Stone | 5e7 | 1e7 | 50000 | 25000 | 8839 |
| Wood | 1.2e7 | 5e6 | 52083 | 12500 | 4419 |
| Soil | 5e4 | 1e5 | 5000 | 250 | 88.4 |

Old scaling at 0.025: yield = yield_strength × 0.025² = 25% of 0.05 value
New scaling at 0.025: yield = √(2 × G₀ × E × 0.025³) = 35.4% of 0.05 value

The new scaling is LESS resolution-sensitive because fracture energy is invariant.

### Changes

**`materials.h`** — Add `fracture_energy` field:
```cpp
struct MaterialDef {
    float density;         // kg/m³
    float stiffness;       // Pa (Young's modulus E)
    float yield_strength;  // Pa (kept for reference, not used for bonds)
    float fracture_energy; // J/m² (G₀) — THE resolution-invariant quantity
    float friction;
    float damping;
};
```

G₀ values computed from: `yield_strength² × 0.05 / (2 × stiffness)`

**`bonds.cpp`** — `derive_yield()` uses G₀:
```cpp
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size) {
    float G0 = std::min(get_material(...).fracture_energy, get_material(...).fracture_energy);
    float E  = std::min(get_material(...).stiffness, get_material(...).stiffness);
    return std::sqrt(2.0f * G0 * E * cell_size * cell_size * cell_size);
}
```

**`damage.cpp`** — `effective_bond_yield_f()` uses same formula:
```cpp
float effective_bond_yield_f(float damage, const MaterialDef& mat, float cell_size) {
    float base = std::sqrt(2.0f * mat.fracture_energy * mat.stiffness * cell_size * cell_size * cell_size);
    return base * damage_factor_f(damage);
}
```

## Component 2: 6-Color Parallel Gauss-Seidel

### Theory

In a 3D face-neighbor lattice, each bond connects two cells along one axis (x, y, or z). Bonds can be partitioned into 6 independent sets ("colors") by axis and parity:

| Color | Axis | Parity | Example bonds |
|-------|------|--------|---------------|
| 0 | X | even | (0,y,z)→(1,y,z), (2,y,z)→(3,y,z), ... |
| 1 | X | odd  | (1,y,z)→(2,y,z), (3,y,z)→(4,y,z), ... |
| 2 | Y | even | (x,0,z)→(x,1,z), (x,2,z)→(x,3,z), ... |
| 3 | Y | odd  | (x,1,z)→(x,2,z), (x,3,z)→(x,4,z), ... |
| 4 | Z | even | (x,y,0)→(x,y,1), (x,y,2)→(x,y,3), ... |
| 5 | Z | odd  | (x,y,1)→(x,y,2), (x,y,3)→(x,y,4), ... |

**Within each color, no two bonds share a cell.** This is provably safe for parallel processing — no data races, no atomics needed.

**Between colors, cells ARE shared.** Colors must be processed sequentially. This is a genuine serial dependency, not laziness — processing two colors that share cells simultaneously produces undefined behavior.

### Speedup Analysis

- Total bonds: N
- Bonds per color: ~N/6
- With P threads: each color takes N/(6×P) time
- Total: 6 × N/(6×P) = N/P
- Theoretical speedup: P (number of threads)
- Practical (cache, sync): 0.6×P to 0.9×P
- **8 threads → 5-7x speedup**

### Implementation

**Bond coloring** — During `generate_bonds()`, assign colors and sort:
```cpp
// In generate_bonds():
// Axis 0=x, 1=y, 2=z; parity = cell_a coordinate on that axis mod 2
// color = axis * 2 + parity
bonds.color[b] = axis * 2 + (coord_on_axis % 2);

// After generation: sort bonds by color, record offsets
// bonds.color_offsets[7] marks the boundary of each color group
```

**SolverWorkers** — Persistent thread pool with spin-wait barrier:
```cpp
struct SolverWorkers {
    void init(int num_threads);
    void shutdown();
    void dispatch(void(*fn)(void*, uint32_t, uint32_t), void* ctx, uint32_t count);
    int thread_count() const;
};
```

Workers spin on an atomic phase counter. Main thread increments phase to signal work. Workers grab their chunk by index, process, increment done counter. Main thread also processes chunk 0 and spin-waits on done counter.

Dispatch latency: <1μs (just an atomic store + spin).

**Solver integration:**
```cpp
void solver_substep(...) {
    // Predict (can also be parallelized)
    predict_positions(state, dt);

    // Reset lambdas
    reset_lambdas(bonds);

    // GS iterations
    for (int iter = 0; iter < num_iterations; iter++) {
        for (int color = 0; color < 6; color++) {
            uint32_t start = bonds.color_offsets[color];
            uint32_t end   = bonds.color_offsets[color + 1];
            workers.dispatch(solve_bonds_range, &ctx, end - start);
        }
    }

    // Force recovery + velocity update
    recover_forces(bonds, dt);
    update_velocities(state, dt);
}
```

## Component 3: SIMD Inner Loop (SSE4)

### SoA Conversion

Convert SolverState from AoS to SoA for cache-friendly sequential access:

```cpp
struct SolverState {
    std::vector<float> px, py, pz;             // current position
    std::vector<float> prev_px, prev_py, prev_pz; // before predict
    std::vector<float> vx, vy, vz;             // velocity
    std::vector<float> inv_mass;
    uint32_t count = 0;

    // Convenience (for code that still needs Vec3)
    Vec3 get_pos(uint32_t i) const;
    void set_pos(uint32_t i, Vec3 v);
    Vec3 get_vel(uint32_t i) const;
    void set_vel(uint32_t i, Vec3 v);
};
```

Benefits beyond SIMD:
- Predict pass: sequential float reads, perfect for auto-vectorization
- Velocity update: same
- Bond solve: 3 independent axis reads instead of Vec3 struct loads

### 4-Wide Bond Processing

Process 4 bonds simultaneously using SSE intrinsics. Key operations:

1. **Gather** (manual — SSE4 has no gather instruction):
   ```cpp
   __m128 pax = _mm_set_ps(px[ia3], px[ia2], px[ia1], px[ia0]);
   ```

2. **Distance computation** with rsqrt + Newton-Raphson:
   ```cpp
   __m128 dist_sq = dx*dx + dy*dy + dz*dz;
   __m128 inv_dist = _mm_rsqrt_ps(dist_sq);  // approximate
   // Newton-Raphson: inv_dist *= (3 - dist_sq * inv_dist²) / 2
   inv_dist = _mm_mul_ps(_mm_mul_ps(half, inv_dist),
       _mm_sub_ps(three, _mm_mul_ps(dist_sq, _mm_mul_ps(inv_dist, inv_dist))));
   ```

3. **Constraint solve**: all 4 bonds computed in parallel (sub, mul, div all 4-wide)

4. **Scatter** (manual):
   ```cpp
   float results[4]; _mm_storeu_ps(results, px_updated);
   px[ia0] = results[0]; px[ia1] = results[1]; ...
   ```

### Skip mask for broken bonds

```cpp
// Load 4 broken flags, create skip mask
__m128i broken4 = _mm_set_epi32(broken[b+3], broken[b+2], broken[b+1], broken[b+0]);
__m128 skip_mask = _mm_castsi128_ps(_mm_cmpeq_epi32(broken4, _mm_setzero_si128()));
// Apply mask to corrections (zero out corrections for broken bonds)
correction_x = _mm_and_ps(correction_x, skip_mask);
```

### Toggleable

The SIMD path exists alongside the scalar path. A runtime flag selects which to use, enabling A/B benchmarking in the same binary.

## Component 4: Benchmark Tracking System

### C++ API

```cpp
// bench_tracker.h
struct BenchmarkRun {
    void begin(const char* run_name);
    void set_config(const char* key, double value);
    void set_config(const char* key, const char* value);
    void record(const char* metric, double value);
    void save();  // writes to test_results/benchmarks/{timestamp}_{hash}.json
};
```

### JSON format

```json
{
    "run_name": "solver_scaling_v2",
    "timestamp": "2026-03-25T14:30:00Z",
    "git_hash": "abc1234",
    "build_type": "Release",
    "config": {
        "grid_dim": 32,
        "cell_size": 0.05,
        "solver_iterations": 40,
        "parallel_threads": 8,
        "simd_enabled": true
    },
    "metrics": {
        "c1_global_force_ratio": 0.95,
        "frame_avg_ms": 2.1,
        "frame_p99_ms": 3.5,
        "parallel_speedup_8t": 6.2,
        "simd_speedup": 1.7
    }
}
```

### Comparison tool

`tools/bench_compare.py` reads all JSON files from `test_results/benchmarks/`, displays them as a markdown table sorted by timestamp. Optionally filters by metric name.

```
$ python tools/bench_compare.py
| Run | Date | Hash | c1_force_ratio | frame_p99_ms | parallel_speedup |
|-----|------|------|----------------|--------------|------------------|
| baseline | 03-25 14:00 | abc1234 | 0.63 | 9.95 | 1.0 |
| peridynamic | 03-25 15:00 | def5678 | 0.82 | 9.95 | 1.0 |
| +parallel | 03-25 16:00 | ghi9012 | 0.95 | 2.10 | 6.2 |
| +simd | 03-25 17:00 | jkl3456 | 0.95 | 1.50 | 6.2×1.7 |
```

## Test Battery

| # | Test | Type | Gate | Purpose |
|---|------|------|------|---------|
| 1 | C1-global with G₀ scaling | Calibration | force_ratio 0.8-1.2 | Prove resolution independence |
| 2 | C1-local with G₀ scaling | Calibration | mass_ratio 0.7-1.3 | Prove chipping independence |
| 3 | G₀ energy invariant | Property | Energy within 5% at 3 resolutions | Prove G₀ derivation is correct |
| 4 | Backward compatibility | Regression | All 73 tests PASS | No breakage at ref cell_size |
| 5 | Parallel == serial | Correctness | Identical positions (bitwise) | Parallel solver is correct |
| 6 | Thread scaling | Performance | Monotonic speedup 1→8 threads | Parallelism is effective |
| 7 | SIMD == scalar | Correctness | Positions match within 1e-5 | SIMD is numerically equivalent |
| 8 | SIMD speedup | Performance | SIMD faster than scalar | SIMD is worth the complexity |
| 9 | Frame budget (parallel+SIMD) | Performance | p99 < 16ms Release | Total system meets target |
| 10 | Iteration vs C1 convergence | Property | C1 improves with more iters | More iterations help |

### Test 3: G₀ Energy Invariant (Key Test)

This is the mathematical proof that our scaling is correct:

```
For cell_sizes [0.1, 0.05, 0.025]:
  1. Create identical block (same physical size)
  2. Find break force via binary search
  3. Compute: energy_per_bond = F²/(2k)
  4. Compute: bonds_per_area = 1/cell_size²
  5. Compute: G_measured = energy_per_bond × bonds_per_area
  6. Assert: G_measured ≈ G₀_material (within 5%)
```

### Test 5: Parallel == Serial (Critical Correctness Test)

The 6-color GS scheme with identical iteration order within each color must produce **bitwise identical** results to the serial solver. This proves the coloring is correct and no bonds share cells within a color.

```
1. Create test scenario (grounded block under load)
2. Run with parallel=false, record all positions
3. Run with parallel=true, record all positions
4. Assert: bitwise identical
```

### Test 10: Iteration Scaling (Most Important Data)

```
For iterations [4, 8, 16, 32, 64]:
  Measure C1-global force_ratio at each

Expected: ratio converges toward 1.0 as iterations increase
This data proves that the remaining C1 gap (after G₀ fix) is purely
solver convergence, not material scaling.
```

## Implementation Order

1. **Peridynamic scaling** — Fix the physics first. Smallest change, biggest correctness impact.
2. **SoA conversion** — Required for SIMD, also improves cache performance.
3. **6-color bond coloring** — Required for parallel solver.
4. **Parallel solver** — Biggest performance win.
5. **SIMD inner loop** — Additional speedup on top of parallel.
6. **Benchmark tracking** — Can be built in parallel with solver work.
7. **Test battery** — Validate everything, collect data.

## Serial Dependencies (What CANNOT Be Parallelized)

Per the user's requirement: "Unless we can do formal proof with math that something must be serially computed, then we need that parallel gain."

**Must be serial:**
- Colors 0-5 processed sequentially (bonds in different colors share cells — concurrent writes = data race)
- Predict pass before constraint solve (positions must be predicted before solving)
- Constraint solve before force recovery (lambdas must be computed before force extraction)
- Force recovery before velocity update (forces determine velocity correction)

**Can be parallel:**
- All bonds within one color (no shared cells — proven by construction)
- Predict pass across all cells (independent per cell)
- Velocity update across all cells (independent per cell)
- Force recovery across all bonds (read-only on positions)
- Damage accumulation across all bonds (if each cell has its own accumulator)

## Risk Analysis

| Risk | Impact | Mitigation |
|------|--------|------------|
| G₀ changes break existing tests at 0.05m | High | Derived from existing params — identical at ref size |
| Parallel solver has subtle data race | High | Test 5 (bitwise comparison) catches immediately |
| SIMD doesn't provide measurable speedup | Medium | Keep scalar fallback, measure with tracking system |
| SoA conversion breaks external code | Medium | Provide get_pos/set_pos convenience accessors |
| Thread pool spin-wait burns CPU when idle | Low | Solver only runs during simulation step |

## Success Criteria

1. C1-global force_ratio > 0.8 (PASS, not WARN)
2. C1-local mass_ratio > 0.7 (PASS, not WARN)
3. All 73 existing tests PASS (zero regressions)
4. Parallel solver speedup > 4x on 8 threads
5. At least 3 benchmark runs recorded with historical comparison
6. Proof ledger updated: all 3 WARNs resolved

## Non-Goals

- AVX2/AVX-512 paths (future enhancement)
- GPU compute (future — different architecture)
- Multi-grid solver (future — would improve convergence further)
- Sleep system for idle workers (future — spin is fine for prototype)
