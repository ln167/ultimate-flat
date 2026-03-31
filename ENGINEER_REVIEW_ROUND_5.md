# Engineer Review Round 5 — Chebyshev, Brittle Yield, Large Scenario

Generated: 2026-03-29T18:21 from freshly-built release binaries.

## Build & Test Status

```
variant_tests (Release):  12 tests, 209 assertions, ALL PASS
mfd_tests (Release):      82 tests, 392 assertions, ALL PASS
```

## Changes This Round

### 1. Brittle Yield Mode for Rock
**Files:** `materials.h`, `simulation.cpp`, `test_damage.cpp`

Added `YieldMode` enum: BRITTLE, DIRECTIONAL, PLASTIC, DUCTILE.
Stone/shale/sandstone = BRITTLE (instant break, no damage ramp).
Wood = DIRECTIONAL (damage accumulates along grain).
Soil = PLASTIC (future MPM).

The simulation damage loop now checks yield_mode:
- BRITTLE: `force > yield → break. Period.` No `accumulate_damage_f()`.
- DIRECTIONAL/DUCTILE: original gradual damage behavior preserved.

Damage-weakening test updated to use WOOD (correct material for that test).

### 2. Chebyshev Semi-Iterative Acceleration (Wang 2015)
**Files:** `solver_chebyshev.cpp`, `solver_variants.h/.cpp`, `CMakeLists.txt`

Implemented the Chebyshev semi-iterative method from Wang 2015:
- Omega recurrence: `omega_(k+1) = 4 / (4 - rho^2 * omega_k)`
- Under-relaxation gamma for stability
- Skip first S=1 iterations
- Two cached position buffers for blend (no per-substep allocation)

**Tuning log:**
| rho | gamma | Result |
|-----|-------|--------|
| 0.96 | 0.95 | All bonds break — catastrophic overshoot |
| 0.80 | 0.50 | 13.9% frag delta, 2.16x speed — close |
| 0.70 | 0.40 | 13.9% frag delta, 2.16x speed — stable but still DRIFT |

**Conclusion: Chebyshev does NOT help at 4 iterations per substep.**

The theoretical issue: Chebyshev acceleration needs ~10+ iterations to amortize the spectral
radius estimation and avoid overshooting. With only 4 iterations, the acceleration produces
a different iteration trajectory that changes which bonds break (13.9% frag delta). Even
with very conservative parameters (rho=0.70, gamma=0.40), the fracture pattern differs.

On the large boulder scenario, Chebyshev is actually SLOWER than baseline (11.31ms vs 10.97ms)
because the position buffer overhead exceeds the convergence benefit.

**Recommendation:** Chebyshev is the wrong tool for XPBD with few iterations. It's designed
for 100+ iteration Jacobi solves (per Wang 2015 Table 1). For our 4-iteration GS, the better
path is MGPBD (AMG preconditioner fixes low-frequency stalling directly) or ABD (reduce DOFs
so fewer iterations are needed).

### 3. Large Boulder Scenario
**Files:** `tool_material.cpp`

New scenario `boulder_strike`: 40x40x40 stone block in 64^3 grid (64K cells).
Two sledgehammer strikes at different angles. Zone activation radius 16 (~30K bonds).
This tests solver convergence on long constraint chains where algorithmic improvements
should matter.

### 4. Variant Rename (AVX2 → baseline_avx2)
Renamed to reflect the 3-axis model: formulation × layout × backend.

## Comparison Results

### Small Scenario: sledge_strike (300 frames)

```
Variant              Status   ms/frame    frags     rms   frag_d%
baseline                 OK      9.79ms       36   0.0739     0.0%
warmstart                OK     10.39ms       36   0.0895     0.0%  (0.94x)
baseline_avx2            OK      4.75ms       36   0.0739     0.0%  (1.90x)
chebyshev             DRIFT      4.49ms       41   0.0685    13.9%
multigrid               EXP     26.00ms       36   0.0739     0.0%
```

### Large Scenario: boulder_strike (120 frames)

```
Variant              Status   ms/frame    frags     rms   frag_d%
baseline                 OK     10.97ms       18   0.0000     0.0%
warmstart                OK     10.94ms       18   0.0000     0.0%  (1.00x)
baseline_avx2            OK     10.29ms       18   0.0000     0.0%  (1.07x)
chebyshev             DRIFT     11.31ms       16   0.0000    11.1%
multigrid               EXP     46.93ms       18   0.0000     0.0%
```

## Key Observations

1. **AVX2 gain shrinks on large scenarios** (1.90x small → 1.07x large). On the large grid,
   the solver spends more time on non-bond work (predict, velocity update, zone management)
   that AVX2 doesn't accelerate.

2. **Chebyshev is a dead end at 4 iterations.** Consistently changes fracture pattern (13.9% delta).
   On large grids it's actually slower. The technique needs 10+ iterations to pay off.

3. **Warmstart is now physics-equivalent** (same frags, RMS within 2x gate) thanks to beta scaling +
   topology invalidation. But no speed gain — 4 iterations with warmstart isn't enough to reduce
   iteration count.

4. **Multigrid produces correct physics on both scenarios** (matching frags and RMS) but is 2.5-4.3x
   slower. The V-cycle overhead dominates at these grid sizes.

5. **The bottleneck is NOT the bond solve.** On the large boulder, baseline is 10.97ms with 30K+ bonds.
   AVX2 only saves 0.68ms (6.2%). The time is spent on per-substep overhead: predict, velocity update,
   force recovery, damage accumulation, connectivity scan. This is O(active_cells), not O(bonds).

## Updated Priority

Given these findings, the solver-theory.md roadmap priorities shift:

1. **ABD for intact regions** — most impactful. Eliminates per-cell predict/velocity overhead for
   non-deforming bulk. This is the biggest time sink, not the bond solve.
2. **MGPBD (AMG)** — still needed for large grids, but less urgent now that the bottleneck is
   identified as per-cell overhead rather than convergence speed.
3. ~~Chebyshev~~ — **deprioritized**. Doesn't work at low iteration counts.

## Files Modified/Created

- `src/mfd/materials.h` — YieldMode enum, yield_mode field in MaterialDef, updated material table
- `src/mfd/simulation.cpp` — yield-mode-aware damage loop (brittle skips accumulation)
- `src/variant/domains/solver_chebyshev.cpp` — NEW: Chebyshev semi-iterative variant
- `src/variant/domains/solver_variants.h` — added chebyshev declaration
- `src/variant/domains/solver_variants.cpp` — registered chebyshev + warmstart_chebyshev
- `src/eval/scenarios/tool_material.cpp` — NEW: boulder_strike scenario (64^3 grid)
- `CMakeLists.txt` — added solver_chebyshev.cpp
- `tests/variant_bench.cpp` — added chebyshev + warmstart_chebyshev benchmarks
- `tests/test_damage.cpp` — damage test uses WOOD (brittle stone doesn't accumulate damage)
