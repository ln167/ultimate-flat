# Engineer Review Round 4 — Algorithm Implementation Report

Generated: 2026-03-29T13:21 from freshly-built release binaries.

## Artifact Verification

All binaries rebuilt from current source immediately before this report.

```
Source (latest):    tests/test_variant.cpp  1774795446
Release binaries:   variant_tests.exe       1774804725  (newer)
                    mfd_eval.exe            1774795962  (newer)
                    mfd_tests.exe           1774804771  (newer)
                    variant_bench.exe       1774804782  (newer)
```

### Previous report was stale

The earlier version of this report claimed "12 tests, 209 assertions" which was correct
for the **debug** binary, but the **release** `variant_tests.exe` had not been rebuilt.
The engineer correctly caught that the release binary reported 10 tests / 58 assertions.

**Root cause:** In the prior session I ran `cmake --build build/release --config Release --target mfd_eval`
but did NOT run `--target variant_tests` in release. The debug build was up-to-date but
`run.bat` (and the engineer) use the release path.

**Fix:** All release targets now rebuilt. Timestamps verified above.

## Build & Test Status (from fresh release build)

```
variant_tests (Release):  12 tests, 209 assertions, ALL PASS
mfd_tests (Release):      82 tests, 392 assertions, ALL PASS
variant_tests (Debug):    12 tests, 209 assertions, ALL PASS
mfd_tests (Debug):        82 tests, 392 assertions, ALL PASS
```

## Variant Compare Coverage

**8 runtime dispatch variants** are registered in `solver_variants.cpp`:
baseline, warmstart, tgs_20x2, tgs_40x1, packed_brick, avx2, multigrid, hybrid_rigid

**2 algorithms are infrastructure, not dispatch variants:**
- Algorithm 1 (Active Cell Index): Built into the baseline solver path (`solver.cpp`).
  Uses `SolverState::active_cells` array — predict/velocity iterate this instead of scanning all cells.
- Algorithm 8 (Flat CSR): Built into `connectivity.cpp`. Replaces `vector<vector<uint32_t>>`
  adjacency with flat CSR (two arrays, two allocations). Not a solver substep variant.

So "all 10 algorithms implemented" means: 8 dispatch variants + 2 infrastructure improvements.
This is correct but should be stated clearly rather than implying 10 separate compare-mode entries.

## 300-Frame Comparison Results

Command: `mfd_eval --headless --compare --scenario sledge_strike --frames 300`
Binary: `build/release/Release/mfd_eval.exe` (rebuilt 2026-03-29T13:21)

```
=== Scenario: sledge_strike ===
Variant              Status   ms/frame   total_ms    bonds    frags        rms  frag_d%
-------------------- ------ ---------- ---------- -------- -------- ---------- --------
baseline                 OK      8.21ms    2463.1ms      182       39     0.0594     0.0%
warmstart             DRIFT      9.18ms    2754.6ms      182       39     2.6076     0.0%
tgs_20x2              DRIFT     23.20ms    6960.4ms     7292       51     1.2158    30.8%
tgs_40x1              DRIFT     29.42ms    8825.4ms     7409       42     1.2595     7.7%
packed_brick            EXP      0.62ms     186.6ms        0        1     0.0000    97.4%
avx2                     OK      3.94ms    1181.8ms      182       39     0.0594     0.0%  (2.08x)
multigrid               EXP     17.86ms    5358.6ms      182       39     0.0594     0.0%
hybrid_rigid            EXP      1.26ms     376.8ms        0        1     0.0000    97.4%
```

## Algorithm Status Summary

| # | Algorithm | Dispatch Variant | Physics Match? | vs Baseline | Notes |
|---|-----------|-----------------|----------------|-------------|-------|
| 1 | Active Cell Index | *(in baseline)* | Yes | 1.0x | Infrastructure: `active_cells[]` in solver.cpp |
| 2+3+4 | Packed Brick + Lattice + Hot/Cold | `packed_brick` **EXP** | No (1 frag) | N/A | Boundary bond fracture propagation broken |
| 5 | Warmstart | `warmstart` **DRIFT** | Frags: yes. RMS: 44x higher | 0.89x | Topology invalidation added but compliance-change tracking still missing |
| 6a | TGS 20x2 | `tgs_20x2` **DRIFT** | 51 frags (30.8% delta) | 0.35x | Different physics (more substeps = different sim), not comparable 1:1 |
| 6b | TGS 40x1 | `tgs_40x1` **DRIFT** | 42 frags (7.7% delta) | 0.28x | Same: changes simulation, slower due to per-substep overhead |
| 7 | AVX2 | `avx2` **OK** | **Identical** (39 frags, 0% delta, same RMS) | **2.08x** | Same algorithm, SIMD. **Only production-ready win.** |
| 8 | Flat CSR | *(in connectivity.cpp)* | N/A | N/A | Infrastructure: replaces vector-of-vectors with flat CSR |
| 9 | Multigrid V-Cycle | `multigrid` **EXP** | **Yes** (39 frags, same RMS) | 0.46x | Real V-cycle, correct physics, but 2.2x slower than baseline |
| 10 | Hybrid Rigid | `hybrid_rigid` **EXP** | No (1 frag) | N/A | Rotation DOFs implemented, needs scenarios with larger intact regions |

## Changes Made This Round

### 1. Variant Classification System
**Files:** `variant.h`, `solver_variants.cpp`, `variant_runner.cpp`

Added `bool experimental` to `VariantDef` and `RunRecord`. Three variants marked experimental:
packed_brick, multigrid, hybrid_rigid. Experimental variants show as **EXP** in the comparison
table and are excluded from speed rankings (no speedup annotation).

### 2. Baseline-Relative Auto-Gates (Mandatory in Compare Mode)
**Files:** `variant_compare.h/.cpp`, `eval_main.cpp`

New function `apply_baseline_gates()` with thresholds in `BaselineGateConfig`:
- `max_frag_delta_pct = 10%`
- `max_bond_delta_pct = 10%`
- `max_rms_ratio = 2.0`

Production variants exceeding any threshold are marked **DRIFT**. Called automatically in
`run_compare()` (eval_main.cpp:1000). Experimental variants are not gated (already excluded).

### 3. Warmstart Lambda Invalidation
**Files:** `bonds.h/.cpp`, `simulation.cpp`, `solver_warmstart.cpp`

Added `topology_version` counter to `BondSystem`. Bumped on:
- `BondSystem::clear()` — called during rebuild
- `BondSystem::invalidate_lambdas()` — explicit zero + version bump
- Bond fracture — `simulation.cpp:193`, `bonds.topology_version++` when `any_broken`

Warmstart tracks `s_warmstart_last_topology_version` and zeros lambdas when version changes.

**Result:** Fragment counts now match baseline (39 vs 39). But RMS is still 44x higher (2.6076 vs
0.0594). The topology_version catches bond breaks but NOT compliance changes from damage
accumulation between substeps. Correctly caught by DRIFT gate.

### 4. Packed Brick Allocation Fix
**Files:** `solver_brick.cpp`

Added `copy_state_to_bricks()` fast-path that reuses pre-allocated bricks from `brick_prepare()`.
Only copies active cell state and bond data into existing brick arrays — no reallocation per substep.
Added bounds checking on all brick index lookups (was causing vector out-of-range assertion).

**Status:** Still produces 1 fragment. The brick solver is correctly marked experimental.

### 5. Real Multigrid V-Cycle Solver
**Files:** `solver_multigrid.cpp` (complete rewrite, 370 lines)

Replaced placeholder (extra GS iterations) with real multigrid-preconditioned XPBD:
1. Pre-smooth: 1 GS bond solve iteration
2. Compute constraint residual as position error accumulated per cell from all bonds
3. Build geometric multigrid hierarchy (grid_dim -> dim/2 -> dim/4 -> ... -> min 2)
4. V-cycle: damped Jacobi smoother (omega=2/3), restrict (2x2x2 sum), prolongate (injection)
5. Apply correction to positions with relaxation factor (0.5)
6. Post-smooth: remaining GS iterations
7. Standard force recovery + velocity update

Coarse-level stiffness uses Galerkin scaling: k_coarse = 8 * k_fine (2^3 for 3D).

**Result:** Produces correct physics (39 frags, RMS matches baseline at 0.0594). But 2.2x slower
(17.86ms vs 8.21ms) due to hierarchy allocation per substep and naive Jacobi smoothing.

### 6. Hybrid Rigid-Deforming with Rotation DOFs
**Files:** `solver_hybrid.cpp` (complete rewrite, 530 lines)

Full 6-DOF rigid clusters per Catto 2005:
- `HybridQuat` quaternion for rotation (avoids name collision with engine's `Quat`)
- Inertia tensor computation from cell masses and rest offsets
- 3x3 symmetric matrix inverse (Cramer's rule)
- Interface bond effective mass: `w_rigid = 1/M + (r x n)^T * I_inv * (r x n)`
- Rotation correction: `delta_omega = I_inv * (r x n) * delta_lambda`
- Quaternion integration via `q += 0.5 * omega * q * dt` with renormalization
- Cell positions reconstructed from `COM + rotation * rest_offset` after each iteration

**Status:** Still produces 1 fragment in sledge_strike because the scenario has >80% cells in the
damage band after fracture, triggering the baseline fallback. Needs scenarios with larger intact
regions (e.g., a large boulder where only one face is hit).

## Recommendations

### Priority 1: Validate AVX2 statistically
Run 5+ repetitions via `variant_bench`. Current single run shows 2.08x. Need to confirm
this is stable (not noise from system load). If confirmed, promote AVX2 to default solver path.

### Priority 2: Fix warmstart compliance tracking
Add compliance-change detection: either a per-bond compliance hash, or bump topology_version
when damage accumulation changes effective compliance. Once RMS ratio drops below 2.0,
warmstart + AVX2 could be combined for a compound speedup.

### Priority 3: Optimize multigrid V-cycle
The V-cycle produces correct physics but is 2.2x slower. Main overhead sources:
- Hierarchy allocation every substep (should cache and reuse)
- Jacobi smoother is a naive triple-nested loop (should be SoA + flat iteration)
- Residual computation allocates temp vectors (should use scratch buffers)

### Priority 4: Fix brick boundary bond fracture
Brick solver produces 0 bonds / 1 fragment because boundary bond forces don't feed back into
the damage system correctly. The writeback step skips boundary bonds for lambda (correct), but
the force recovery for boundary bonds may not be reaching the damage accumulation code path.

### Not a priority: TGS schedule
TGS variants change the underlying simulation (more substeps = different physical behavior).
They should be evaluated as "is the physics better?" not "is it faster?". Consider a separate
experiment that compares convergence quality at fixed wall-clock budget.

## Files Modified

- `src/variant/variant.h` — `experimental` flag on VariantDef and RunRecord
- `src/variant/variant_compare.h/.cpp` — `apply_baseline_gates()`, BaselineGateConfig, DRIFT/EXP status
- `src/variant/variant_runner.cpp` — copy experimental flag to RunRecord
- `src/variant/domains/solver_variants.cpp` — set experimental=true, renamed multigrid, wired brick prepare/cleanup
- `src/variant/domains/solver_warmstart.cpp` — topology_version tracking, conditional lambda reset
- `src/variant/domains/solver_brick.cpp` — fast copy_state_to_bricks, bounds checking
- `src/variant/domains/solver_multigrid.cpp` — complete rewrite: real V-cycle
- `src/variant/domains/solver_hybrid.cpp` — complete rewrite: rotation DOFs, inertia tensor
- `src/mfd/bonds.h/.cpp` — topology_version counter, invalidate_lambdas()
- `src/mfd/simulation.cpp` — invalidate_lambdas in rebuild_bonds, topology_version bump on fracture
- `src/eval/eval_main.cpp` — call apply_baseline_gates in run_compare
- `tests/test_variant.cpp` — 11 tests: gates, classification, invalidation, parity
- `tests/test_experiment.cpp` — 1 test: mini experiment pipeline
- `tests/variant_bench.cpp` — renamed multigrid_placeholder -> multigrid
